/* Cloth: flags, capes, curtains and sheets (3D scenes).
   Included from physics_jolt.inl, inside its namespace, after softbody.inl.

   A cloth is a sheet of nodes, the first row along the top edge. Jolt
   simulates it as one of its soft bodies; here it gets its pins, the wind and
   its settings. It has no rigid body: e.joltBody stays unset, so nothing that
   works on rigid bodies touches it. filament_draw.inl draws the sheet.

   Nodes are in metres. `hang` is where they start in the object before it is
   placed and turned (gathered in folds, if it has more cloth than width); `cur` and `prev` are in the world, now and one physics
   step ago. */

enum { CLOTH_TOP = 0, CLOTH_TOP_CORNERS, CLOTH_LEFT, CLOTH_CORNERS, CLOTH_LOOSE, CLOTH_PINS };

struct ClothAt {
    Vec3 p = Vec3::sZero();
    Quat q = Quat::sIdentity();
    Vec3 out(Vec3Arg v) const { return p + q * v; }
    static ClothAt mix(const ClothAt& a, const ClothAt& b, float t) {
        return { a.p + (b.p - a.p) * t, a.q.SLERP(b.q, t).Normalized() };
    }
    /* what takes a to b */
    static ClothAt from_to(const ClothAt& a, const ClothAt& b) {
        const Quat q = (b.q * a.q.Conjugated()).Normalized();
        return { b.p - q * a.p, q };
    }
};

struct ClothLive {
    BodyID body;
    int id = 0;                      /* of the object; slots are used again */
    int nx = 0, ny = 0;              /* cells across and down */
    float w = 0, h = 0;              /* metres */
    int pin = 0, weight = 0, stiff = 0, folds = 0;
    std::vector<Vec3> hang, cur, prev;
    std::vector<char> held;
    std::vector<int> holders;        /* slots of its parents: it must not push those */
    ClothAt last, was, now;          /* the object: at the latest frame, and at the last two steps */
    int put[6] = { 0 };              /* place and turn last written to a loose one's object */
    float air = 1.f;                 /* how strongly air moves it */
    float pull = 15.f;               /* fastest its pins go, metres a second */
};
static std::unordered_map<int, std::unique_ptr<ClothLive>> g_cloth;
static double g_clothClock = 0;

static float cloth_ppm() { return g.pixelsPerMeter < 1.f ? 50.f : g.pixelsPerMeter; }

static ClothAt cloth_where(const Entity& e) {
    float m[16];
    ClothAt a;
    if (!r3d::cloth_frame(e, cloth_ppm(), m)) return a;
    a.p = Vec3(m[12], m[13], m[14]);
    const Mat44 r(Vec4(m[0], m[1], m[2], 0.f), Vec4(m[4], m[5], m[6], 0.f), Vec4(m[8], m[9], m[10], 0.f), Vec4(0.f, 0.f, 0.f, 1.f));
    a.q = r.GetQuaternion().Normalized();
    return a;
}

static bool cloth_holds(int pin, int i, int j, int nx, int ny) {
    const bool side = i == 0 || i == nx;
    switch (pin) {
    case CLOTH_TOP:         return j == 0;
    case CLOTH_TOP_CORNERS: return j == 0 && side;
    case CLOTH_LEFT:        return i == 0;
    case CLOTH_CORNERS:     return side && (j == 0 || j == ny);
    default:                return false;
    }
}

static void cloth_drop(ClothLive& c) {
    if (c.body.IsInvalid()) return;
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    bi.RemoveBody(c.body);
    bi.DestroyBody(c.body);
    c.body = BodyID();
}

static void cloth_note_put(ClothLive& c, const Entity& e) {
    const int v[6] = { e.x, e.y, e.z, e.rotX, e.rotY, e.rotDeg };
    std::copy(v, v + 6, c.put);
}

/* A sheet as it hangs before Play: nx by ny cells over w by h metres, with
   some percent more cloth than the width, gathered in waves. */
static void cloth_lay(const Entity& e, float ppm, int& nx, int& ny, std::vector<Vec3>& hang) {
    const float w = std::max(e.w, 4) / ppm, h = std::max(e.h, 4) / ppm;
    const float more = e.clothPin == CLOTH_LEFT ? 1.f /* a flag has none */ : 1.f + e.clothFolds / 100.f;
    const float wide = w * more, longest = std::max(wide, h);
    const int fine = std::clamp((int)std::lround(longest / 0.075f), 16, 32);
    nx = std::clamp((int)std::lround(wide / longest * fine), 3, fine);
    ny = std::clamp((int)std::lround(h / longest * fine), 3, fine);

    /* the wave along the top: how deep it must be to be `wide` long, then
       places on it an even length of cloth apart */
    std::vector<Vec3> row((size_t)nx + 1);
    const float waves = more > 1.02f ? (float)std::clamp((int)std::lround(nx / 6.f), 1, 8) : 0.f;
    const int kSteps = 512;
    auto wave = [&](float t, float deep) { return Vec3((t - 0.5f) * w, 0.f, deep * std::sin(t * waves * 6.2831853f)); };
    float lo = 0.f, hi = waves > 0.f ? wide : 0.f;
    for (int k = 0; k < 24 && hi > 0.f; ++k) {
        const float mid = (lo + hi) * 0.5f;
        float len = 0.f;
        for (int i = 0; i < kSteps; ++i) len += (wave((i + 1.f) / kSteps, mid) - wave((float)i / kSteps, mid)).Length();
        (len < wide ? lo : hi) = mid;
    }
    float gone = 0.f;
    int at = 0;
    row[0] = wave(0.f, lo);
    row[(size_t)nx] = wave(1.f, lo);
    for (int i = 0; i < kSteps && at + 1 < nx; ++i) {
        const Vec3 a = wave((float)i / kSteps, lo), b = wave((i + 1.f) / kSteps, lo);
        const float piece = (b - a).Length();
        while (at + 1 < nx && gone + piece >= wide * (at + 1) / nx) {
            ++at;
            row[(size_t)at] = a + (b - a) * ((wide * at / nx - gone) / std::max(piece, 1.0e-9f));
        }
        gone += piece;
    }
    hang.resize((size_t)(nx + 1) * (ny + 1));
    for (int j = 0; j <= ny; ++j) for (int i = 0; i <= nx; ++i)
        hang[(size_t)(j * (nx + 1) + i)] = row[(size_t)i] + Vec3(0.f, (0.5f - (float)j / ny) * h, 0.f);
}

/* Make the body, flat where the object is, or where the nodes already were. */
static bool cloth_make(int slot, ClothLive& c) {
    const Entity& e = g.entities[slot];
    const float ppm = cloth_ppm();
    const float w = std::max(e.w, 4) / ppm, h = std::max(e.h, 4) / ppm;
    int nx, ny;
    std::vector<Vec3> hang;
    cloth_lay(e, ppm, nx, ny, hang);
    const size_t count = (size_t)(nx + 1) * (ny + 1);

    /* a setting changed while it hangs: it goes on from where it is */
    std::vector<Vec3> speed;
    const bool on = !c.body.IsInvalid() && c.nx == nx && c.ny == ny && c.w == w && c.h == h && c.folds == e.clothFolds && c.cur.size() == count;
    if (on) {
        SoftLock l(c.body);
        if (l.mp) for (const auto& v : l.mp->GetVertices()) speed.push_back(l.out_dir(v.mVelocity));
    }
    cloth_drop(c);
    c.nx = nx; c.ny = ny; c.w = w; c.h = h;
    c.pin = e.clothPin; c.weight = e.clothWeight; c.stiff = e.clothStiff; c.folds = e.clothFolds;
    c.id = e.id;
    c.holders.clear();
    for (int p = e.parentSlot, n = 0; p >= 0 && active_slot(p) && n < 64; p = g.entities[p].parentSlot, ++n) c.holders.push_back(p);

    c.hang = std::move(hang);
    c.held.assign(count, 0);
    auto at = [&](int i, int j) { return (uint32)(j * (nx + 1) + i); };
    for (int j = 0; j <= ny; ++j) for (int i = 0; i <= nx; ++i) c.held[at(i, j)] = cloth_holds(c.pin, i, j, nx, ny);
    if (!on) {
        c.last = c.was = c.now = cloth_where(e);
        c.cur.resize(count);
        for (size_t i = 0; i < count; ++i) c.cur[i] = c.now.out(c.hang[i]);
        c.prev = c.cur;
        cloth_note_put(c, e);
    }

    /* thin silk to heavy canvas, kg a square metre: 50 % is a cotton sheet */
    const float weight = 0.08f * std::pow(16.f, c.weight / 100.f);
    const float mass = std::max(weight * w * h, 1.0e-4f);
    c.air = 0.75f / weight;

    Ref<SoftBodySharedSettings> set = new SoftBodySharedSettings();
    for (size_t i = 0; i < count; ++i) {
        Float3 p;
        c.hang[i].StoreFloat3(&p);      /* sewn this way: the folds come back */
        set->mVertices.push_back(SoftBodySharedSettings::Vertex(p, Float3(0, 0, 0), c.held[i] ? 0.f : (float)count / mass));
    }
    for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i) {
        const uint32 a = at(i, j), b = at(i + 1, j), d = at(i, j + 1), f = at(i + 1, j + 1);
        if ((i + j) & 1) {
            set->AddFace(SoftBodySharedSettings::Face(a, d, b));
            set->AddFace(SoftBodySharedSettings::Face(b, d, f));
        } else {
            set->AddFace(SoftBodySharedSettings::Face(a, d, f));
            set->AddFace(SoftBodySharedSettings::Face(a, f, b));
        }
    }
    const float s = c.stiff / 100.f;
    /* how hard it is to bend, in newton metres a radian: folds like silk to
       holds itself up a little */
    const float bend = 2.0e-6f * std::pow(1.0e5f, s) * (c.folds > 0 ? 25.f : 1.f);
    SoftBodySharedSettings::VertexAttributes a(1.0e-6f, 1.0e-3f * std::pow(0.003f, s), 1.f / bend,
                                               c.pin == CLOTH_LOOSE ? SoftBodySharedSettings::ELRAType::None
                                                                    : SoftBodySharedSettings::ELRAType::GeodesicDistance, 1.02f);
    set->CreateConstraints(&a, 1, SoftBodySharedSettings::EBendType::Dihedral);
    set->mVertexRadius = std::clamp(h / ny * 0.3f, 0.01f, 0.035f);
    set->Optimize();

    SoftBodyCreationSettings cs(set, RVec3(c.now.p), c.now.q, JoltLayers::CLOTH);
    cs.mUserData = (uint64)(slot + 1);
    cs.mNumIterations = 8;
    cs.mLinearDamping = 0.1f;
    cs.mFriction = 3.f;                      /* it takes the middle of this and the other side's */
    cs.mRestitution = 0.f;
    c.body = g_jolt.system->GetBodyInterface().CreateAndAddSoftBody(cs, EActivation::Activate);
    if (c.body.IsInvalid()) return false;
    {
        SoftLock l(c.body);
        if (l.mp) for (size_t i = 0; i < count; ++i) {
            auto& v = l.mp->GetVertices()[i];
            v.mPosition = l.in(c.cur[i]);
            v.mVelocity = c.held[i] || i >= speed.size() ? Vec3::sZero() : l.in_dir(speed[i]);
        }
    }
    return true;
}

/* Move the whole sheet as it is. */
static void cloth_carry(ClothLive& c, const ClothAt& by) {
    SoftLock l(c.body);
    if (!l.mp) return;
    for (size_t i = 0; i < c.cur.size(); ++i) {
        c.cur[i] = by.out(c.cur[i]);
        c.prev[i] = by.out(c.prev[i]);
        auto& v = l.mp->GetVertices()[i];
        v.mPosition = l.in(c.cur[i]);
        v.mVelocity = l.in_dir(by.q * l.out_dir(v.mVelocity));
    }
}

/* A script put a loose cloth's object somewhere: the sheet goes along. (One
   that is pinned hangs from its object anyway.) */
static void cloth_put(Entity& e) {
    if (!g_jolt.system) return;
    auto it = g_cloth.find((int)(&e - g.entities.data()));
    if (it == g_cloth.end() || it->second->id != e.id || it->second->body.IsInvalid()) return;
    ClothLive& c = *it->second;
    if (c.pin != CLOTH_LOOSE) return;
    const float ppm = cloth_ppm();
    ClothAt a, b;
    a.p = Vec3(scene_to_jolt(c.put[0] + c.w * ppm * 0.5f, c.put[1] + c.h * ppm * 0.5f, (float)c.put[2], ppm));
    b.p = Vec3(scene_to_jolt(e.x + c.w * ppm * 0.5f, e.y + c.h * ppm * 0.5f, (float)e.z, ppm));
    a.q = scene_orient_to_jolt(c.put[3], c.put[4], c.put[5]);
    b.q = scene_orient_to_jolt(e.rotX, e.rotY, e.rotDeg);
    cloth_carry(c, ClothAt::from_to(a, b));
    cloth_note_put(c, e);
    g_jolt.system->GetBodyInterface().ActivateBody(c.body);
}

/* Every cloth in the scene has a body, with the settings it has now. */
static void cloth_sync() {
    for (auto it = g_cloth.begin(); it != g_cloth.end();) {
        const int s = it->first;
        if (active_slot(s) && g.entities[s].id == it->second->id && g.entities[s].kind == "cloth") { ++it; continue; }
        cloth_drop(*it->second);
        it = g_cloth.erase(it);
    }
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        Entity& e = g.entities[s];
        if (!e.active || e.kind != "cloth") continue;
        std::unique_ptr<ClothLive>& c = g_cloth[s];
        const float ppm = cloth_ppm();
        if (c && c->pin == e.clothPin && c->weight == e.clothWeight && c->stiff == e.clothStiff && c->folds == e.clothFolds
            && c->w == std::max(e.w, 4) / ppm && c->h == std::max(e.h, 4) / ppm) continue;
        if (!c) c = std::make_unique<ClothLive>();
        cloth_make(s, *c);
    }
}

/* Moving air at a place, metres a second. */
static Vec3 cloth_wind_at(Vec3Arg p, Vec3Arg wind, Vec3Arg side, float t) {
    /* gusts travel with the wind, so ripples run down a flag */
    const float speed = wind.Length();
    const float along = p.Dot(wind) / std::max(speed, 0.01f), across = p.Dot(side), up = p.GetY();
    const float run = t * (0.8f + speed * 0.8f);
    const float a = std::sin(run * 2.1f - along * 2.6f + up * 1.3f) + 0.6f * std::sin(run * 3.7f - along * 4.9f - across * 1.7f + 1.f);
    const float b = std::sin(run * 1.7f - along * 2.2f + across * 2.4f + 2.f) + 0.5f * std::sin(run * 4.3f - along * 5.3f + up * 2.1f);
    const float gust = 1.f + 0.22f * std::sin(t * 0.9f - along * 0.3f) + 0.15f * std::sin(t * 2.3f + across * 0.5f + 1.7f);
    return wind * gust + side * (0.26f * speed * a) + Vec3(0.f, 0.16f * speed * b, 0.f);
}

static void cloth_before(float dt, int step, int steps) {
    if (g_cloth.empty()) return;
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    if (step == 0) g_clothClock = std::fmod(g_clothClock, 3600.0);
    g_clothClock += dt;
    float air[3];
    r3d::cloth_wind(air);
    const float ppm = cloth_ppm();
    const Vec3 down = g_jolt.system->GetGravity();
    /* worlds are not all to scale; what a breeze lifts goes by the gravity */
    const float scale = down.Length() > 0.5f ? down.Length() / 9.81f : 1.f;
    bool water = false;
    for (const Entity& w : g.entities) if (w.active && w.kind == "water") { water = true; break; }
    for (auto& kv : g_cloth) {
        Entity& e = g.entities[kv.first];
        ClothLive& c = *kv.second;
        if (c.body.IsInvalid()) continue;
        /* what lies loose is near the ground, where the wind is weaker */
        const Vec3 wind = Vec3(air[0], air[1], air[2]) * (e.clothWind / 100.f * (c.pin == CLOTH_LOOSE ? 0.45f : 1.f));
        const bool blows = wind.LengthSq() > 0.0025f;

        /* the pins go where the object goes, a part of the way each step */
        c.was = c.now;
        if (c.pin != CLOTH_LOOSE) {
            const ClothAt to = cloth_where(e);
            if (step == 0) {
                float far_ = 0.f;
                for (size_t i = 0; i < c.hang.size(); ++i)
                    if (c.held[i]) far_ = std::max(far_, (to.out(c.hang[i]) - c.now.out(c.hang[i])).Length());
                if (far_ > 0.5f && far_ > 45.f * dt * steps) {     /* put there, not moved there */
                    cloth_carry(c, ClothAt::from_to(c.now, to));
                    c.was = c.now = to;
                }
                /* pinned while it lay elsewhere: drawn in, not snatched */
                c.pull = std::max(15.f, 1.5f * far_ / (dt * steps));
            }
            const bool moves = (to.p - c.now.p).LengthSq() > 1.0e-10f || std::fabs(to.q.Dot(c.now.q)) < 1.f - 1.0e-7f;
            c.now = ClothAt::mix(c.now, to, 1.f / (steps - step));
            if (moves) bi.ActivateBody(c.body);
        }
        if (blows) bi.ActivateBody(c.body);
        c.prev = c.cur;
        if (!bi.IsActive(c.body)) continue;

        Vec3 side = wind.Cross(Vec3::sAxisY());
        side = side.LengthSq() > 1.0e-8f ? side.Normalized() : Vec3::sAxisX();
        double wy = 0;
        float flow[3], cx, cy, cz;
        jolt_to_scene(RVec3(soft_middle(c.cur)), ppm, cx, cy, cz);
        const bool wet = water && eyescire_water_probe(cx, cz, &wy, flow);
        const float top = -(float)wy / ppm;

        SoftLock l(c.body);
        if (!l.mp) continue;
        auto& vs = l.mp->GetVertices();
        const int row = c.nx + 1;
        for (int j = 0; j <= c.ny; ++j) for (int i = 0; i <= c.nx; ++i) {
            const size_t k = (size_t)(j * row + i);
            auto& p = vs[k];
            if (c.held[k]) {
                Vec3 v = (c.now.out(c.hang[k]) - c.cur[k]) / dt;
                const float s = v.Length();
                if (s > c.pull) v *= c.pull / s;
                p.mVelocity = l.in_dir(v);
                continue;
            }
            const Vec3 across = c.cur[k + (i < c.nx)] - c.cur[k - (i > 0)];
            const Vec3 along = c.cur[k + (j < c.ny ? row : 0)] - c.cur[k - (j > 0 ? row : 0)];
            const Vec3 n = across.Cross(along).NormalizedOr(Vec3::sAxisZ());
            Vec3 v = l.out_dir(p.mVelocity);
            if (wet && c.cur[k].GetY() < top) {
                v += -down * (1.05f * dt);
                v += (Vec3(flow[0] / ppm, -flow[1] / ppm, -flow[2] / ppm) - v) * (1.f - std::exp(-6.f * dt));
            } else {
                /* air pushes a sheet square to its face, and barely drags along it */
                const Vec3 rel = (blows ? cloth_wind_at(c.cur[k], wind, side, (float)g_clothClock) : Vec3::sZero()) - v;
                const float a = c.air * scale * rel.Length() * dt;
                v += n * (rel.Dot(n) * (1.f - std::exp(-a))) + rel * (1.f - std::exp(-0.03f * a));
            }
            p.mVelocity = l.in_dir(v);
        }
    }
}

static void cloth_after() {
    if (g_cloth.empty()) return;
    BodyInterface& bi = g_jolt.system->GetBodyInterfaceNoLock();
    for (auto& kv : g_cloth) {
        ClothLive& c = *kv.second;
        if (c.body.IsInvalid() || !bi.IsActive(c.body)) continue;
        SoftLock l(c.body);
        if (!l.mp) continue;
        const auto& vs = l.mp->GetVertices();
        for (size_t i = 0; i < vs.size(); ++i) c.cur[i] = l.out(vs[i].mPosition);
    }
}

/* A loose one's object goes where the sheet is. */
static void cloth_write_back() {
    const float ppm = cloth_ppm();
    for (auto& kv : g_cloth) {
        ClothLive& c = *kv.second;
        if (c.pin != CLOTH_LOOSE || c.body.IsInvalid()) continue;
        Entity& e = g.entities[kv.first];
        float x, y, z;
        jolt_to_scene(RVec3(soft_middle(c.prev) + (soft_middle(c.cur) - soft_middle(c.prev)) * g_physAlpha), ppm, x, y, z);
        const int nx = (int)std::lround(x - e.w * 0.5f), ny = (int)std::lround(y - e.h * 0.5f), nz = (int)std::lround(z - solid_depth(e) * 0.5f);
        const int dx = nx - e.x, dy = ny - e.y, dz = nz - e.z;
        e.x = nx; e.y = ny; e.z = nz;
        if (dx || dy) entity_propagate_delta(kv.first, dx, dy);
        if (dz) entity_propagate_dz(kv.first, dz);
        cloth_note_put(c, e);
    }
}

static void cloth_end() {
    for (auto& kv : g_cloth) cloth_drop(*kv.second);
    g_cloth.clear();
}

/* A cape leans on its wearer but does not push them about. */
class ClothContacts final : public SoftBodyContactListener {
public:
    SoftBodyValidateResult OnSoftBodyContactValidate(const Body& cloth, const Body& other, SoftBodyContactSettings& io) override {
        if (cloth.GetObjectLayer() != JoltLayers::CLOTH || !other.GetUserData()) return SoftBodyValidateResult::AcceptContact;
        auto it = g_cloth.find((int)cloth.GetUserData() - 1);
        const int slot = (int)other.GetUserData() - 1;
        if (it != g_cloth.end() && std::find(it->second->holders.begin(), it->second->holders.end(), slot) != it->second->holders.end())
            io.mInvMassScale2 = io.mInvInertiaScale2 = 0.f;
        return SoftBodyValidateResult::AcceptContact;
    }
};
static ClothContacts g_clothContacts;

/* ---- for the renderer ---- */

/* The nodes in the world, in `unit`s a metre, top row first. In the editor it
   just hangs. */
static void cloth_view(int slot, const Entity& e, float unit, std::vector<float>& out, int& cols, int& rows) {
    auto it = g_cloth.find(slot);
    if (it == g_cloth.end() || it->second->id != e.id || it->second->cur.empty()) {
        std::vector<Vec3> hang;
        cloth_lay(e, cloth_ppm(), cols, rows, hang);
        const ClothAt at = cloth_where(e);
        ++cols;
        ++rows;
        out.resize(hang.size() * 3);
        for (size_t i = 0; i < hang.size(); ++i) {
            const Vec3 p = at.out(hang[i]);
            for (int k = 0; k < 3; ++k) out[i * 3 + k] = p[k] * unit;
        }
        return;
    }
    const ClothLive& c = *it->second;
    /* what it hangs from may have moved on since the last step */
    ClothAt by;
    const bool lag = c.pin != CLOTH_LOOSE;
    if (lag) by = ClothAt::from_to(ClothAt::mix(c.was, c.now, g_physAlpha), cloth_where(e));
    cols = c.nx + 1;
    rows = c.ny + 1;
    out.resize(c.cur.size() * 3);
    for (size_t i = 0; i < c.cur.size(); ++i) {
        Vec3 p = c.prev[i] + (c.cur[i] - c.prev[i]) * g_physAlpha;
        if (lag) p = by.out(p);
        for (int k = 0; k < 3; ++k) out[i * 3 + k] = p[k] * unit;
    }
}
