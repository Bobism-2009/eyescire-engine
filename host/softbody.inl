/* Soft bodies: objects that squash, wobble and bounce like jelly (3D scenes).
   Included from physics_jolt.inl, inside its namespace.

   The object is filled with a small grid of points ("nodes") bent to its
   shape. Jolt simulates them: springs along the edges, and little pyramids
   between them that keep their volume. What is drawn is the object's own
   mesh; filament_draw.inl hangs each of its corners on the four nodes around
   it, the way a character hangs on its bones.

   Nodes are in metres here. `rest` is where they sit in the object before it
   is placed and turned; `cur` and `prev` are in the world, now and one
   physics step ago. */

struct SoftLive {
    std::vector<Vec3> rest, cur, prev;
    std::vector<std::array<int, 4>> tets;
    std::vector<std::array<int, 3>> faces;   /* the outside, facing out */
    std::vector<std::vector<int>> links;     /* nodes each one takes its turn and stretch from */
    std::vector<Mat44> inv;                  /* of the spread of those at rest */
    std::vector<char> outer;
    Vec3 mid = Vec3::sZero();                /* middle of rest */
    Quat turn = Quat::sIdentity();           /* how far it has turned as a whole */
    float mass = 1.f;                        /* all of it, kg */
    int rot[3] = { 0, 0, 0 };                /* what jolt_step last wrote to the object */
    float feet = 9.f;                        /* nodes that share its weight when it stands */
    float cell = 0.1f;                       /* about how far apart the nodes are */
    Ref<SoftBodySharedSettings> set;
    BodyID shell;                            /* what other soft bodies touch, see soft_shell */
    Vec3 shellV = Vec3::sZero();
    int check = 0;                           /* steps until it is looked over for stuck corners */
    uint32_t stamp = 0;                      /* tells the renderer when to start over */
};
static std::unordered_map<int, std::unique_ptr<SoftLive>> g_soft;
static uint32_t g_softStamp = 0;

static bool soft_kind(const Entity& e) {
    return e.kind == "cube" || e.kind == "sphere" || e.kind == "cylinder" || e.kind == "capsule" || e.kind == "model";
}
static bool soft_wants(const Entity& e) {
    return e.softOn && e.hasBody && e.bodyType == 1 && !e.glass && soft_kind(e);
}
static SoftLive* soft_at(int slot) {
    if (g_soft.empty()) return nullptr;
    auto it = g_soft.find(slot);
    return it == g_soft.end() ? nullptr : it->second.get();
}
static int soft_slot(const Entity& e) { return (int)(&e - g.entities.data()); }
static SoftLive* soft_of(const Entity& e) { return g_soft.empty() ? nullptr : soft_at(soft_slot(e)); }

static float soft_vol6(Vec3Arg a, Vec3Arg b, Vec3Arg c, Vec3Arg d) { return (b - a).Cross(c - a).Dot(d - a); }

/* ---- building the grid ---- */

/* A corner of the -1..1 cube, moved to where it belongs in the shape. half is
   half the object's size. */
static Vec3 soft_bend(const std::string& kind, Vec3 c, Vec3 half) {
    auto round2 = [](float& a, float& b) {      /* square to disc */
        float m = std::max(std::fabs(a), std::fabs(b)), l = std::sqrt(a * a + b * b);
        if (l > 1e-6f) { a *= m / l; b *= m / l; }
    };
    float x = c.GetX(), y = c.GetY(), z = c.GetZ();
    if (kind == "cylinder") { round2(x, z); return Vec3(x, y, z) * half; }
    if (kind == "sphere" || kind == "capsule") {
        float m = std::max(std::fabs(x), std::max(std::fabs(y), std::fabs(z)));
        float l = c.Length();
        Vec3 s = l > 1e-6f ? c * (m / l) : c;
        float rad = half.GetX();
        if (kind == "sphere") return s * rad;
        /* onto a capsule: straight in the middle, round at both ends */
        float line = std::max(half.GetY() - rad, 0.f);
        Vec3 p(s.GetX() * rad, y * half.GetY(), s.GetZ() * rad);
        if (m < 1e-6f) return p;
        Vec3 core(0.f, std::clamp(p.GetY(), -line, line) , 0.f);
        Vec3 out = p - core;
        float ol = out.Length();
        if (ol < 1e-6f) return p;
        if (std::fabs(p.GetY()) <= line) return core + out * (rad * m / ol);
        return core * m + out * (rad * m / ol);
    }
    return c * half;
}

static void soft_grid(SoftLive& b, const int n[3], const std::vector<char>& fill, const std::string& kind, Vec3 lo, Vec3 hi) {
    std::vector<int> id((size_t)(n[0] + 1) * (n[1] + 1) * (n[2] + 1), -1);
    const Vec3 half = (hi - lo) * 0.5f, mid = (hi + lo) * 0.5f;
    auto node = [&](int i, int j, int k) {
        int& at = id[(size_t)((k * (n[1] + 1) + j) * (n[0] + 1) + i)];
        if (at < 0) {
            at = (int)b.rest.size();
            Vec3 c(2.f * i / n[0] - 1.f, 2.f * j / n[1] - 1.f, 2.f * k / n[2] - 1.f);
            b.rest.push_back(mid + soft_bend(kind, c, half));
            b.links.emplace_back();
        }
        return at;
    };
    for (int k = 0; k < n[2]; ++k) for (int j = 0; j < n[1]; ++j) for (int i = 0; i < n[0]; ++i) {
        if (!fill.empty() && !fill[(size_t)((k * n[1] + j) * n[0] + i)]) continue;
        int v[8];
        for (int c = 0; c < 8; ++c) v[c] = node(i + (c & 1), j + ((c >> 1) & 1), k + ((c >> 2) & 1));
        for (int p = 0; p < 8; ++p) for (int q = 0; q < 8; ++q) if (p != q) b.links[(size_t)v[p]].push_back(v[q]);
        /* five pyramids a cell, mirrored in every other one so they meet */
        static const int kA[5][4] = { { 0, 1, 2, 4 }, { 3, 1, 2, 7 }, { 5, 1, 4, 7 }, { 6, 2, 4, 7 }, { 1, 2, 4, 7 } };
        static const int kB[5][4] = { { 1, 0, 3, 5 }, { 2, 0, 3, 6 }, { 4, 0, 5, 6 }, { 7, 3, 5, 6 }, { 0, 3, 5, 6 } };
        for (int t = 0; t < 5; ++t) {
            const int* f = ((i + j + k) & 1) ? kB[t] : kA[t];
            std::array<int, 4> q{ v[f[0]], v[f[1]], v[f[2]], v[f[3]] };
            /* Jolt's volume springs push the wrong way on a mirrored one */
            if (soft_vol6(b.rest[q[0]], b.rest[q[1]], b.rest[q[2]], b.rest[q[3]]) < 0.f) std::swap(q[2], q[3]);
            b.tets.push_back(q);
        }
    }
    for (auto& l : b.links) { std::sort(l.begin(), l.end()); l.erase(std::unique(l.begin(), l.end()), l.end()); }
}

/* Which cells of a grid over a model it touches or holds inside. */
static std::vector<char> soft_model_cells(const std::vector<float>& pts, const int n[3], Vec3 lo, Vec3 hi) {
    std::vector<char> c((size_t)n[0] * n[1] * n[2], 0);
    const Vec3 size = hi - lo;
    auto at = [&](int i, int j, int k) -> char& { return c[(size_t)((k * n[1] + j) * n[0] + i)]; };
    for (size_t p = 0; p + 2 < pts.size(); p += 3) {
        int g3[3];
        for (int a = 0; a < 3; ++a)
            g3[a] = std::clamp((int)((pts[p + a] - lo[a]) / std::max(size[a], 1e-6f) * n[a]), 0, n[a] - 1);
        at(g3[0], g3[1], g3[2]) = 1;
    }
    /* what the outside cannot reach is inside: 2 marks air */
    std::vector<std::array<int, 3>> todo;
    auto air = [&](int i, int j, int k) {
        if (i < 0 || j < 0 || k < 0 || i >= n[0] || j >= n[1] || k >= n[2] || at(i, j, k)) return;
        at(i, j, k) = 2;
        todo.push_back({ i, j, k });
    };
    for (int k = 0; k < n[2]; ++k) for (int j = 0; j < n[1]; ++j) for (int i = 0; i < n[0]; ++i)
        if (i == 0 || j == 0 || k == 0 || i == n[0] - 1 || j == n[1] - 1 || k == n[2] - 1) air(i, j, k);
    while (!todo.empty()) {
        auto t = todo.back();
        todo.pop_back();
        for (int a = 0; a < 3; ++a) for (int d = -1; d <= 1; d += 2) {
            auto q = t;
            q[a] += d;
            air(q[0], q[1], q[2]);
        }
    }
    int full = 0, first = -1;
    for (size_t i = 0; i < c.size(); ++i) { c[i] = c[i] != 2; full += c[i]; if (c[i] && first < 0) first = (int)i; }
    /* in one piece, cell side to cell side, or it would come apart */
    std::vector<char> seen(c.size(), 0);
    std::vector<int> stack;
    int got = 0;
    if (first >= 0) { stack.push_back(first); seen[(size_t)first] = 1; }
    while (!stack.empty()) {
        int q = stack.back();
        stack.pop_back();
        ++got;
        int p[3] = { q % n[0], q / n[0] % n[1], q / n[0] / n[1] };
        for (int a = 0; a < 3; ++a) for (int d = -1; d <= 1; d += 2) {
            int o[3] = { p[0], p[1], p[2] };
            o[a] += d;
            if (o[a] < 0 || o[a] >= n[a]) continue;
            int r = (o[2] * n[1] + o[1]) * n[0] + o[0];
            if (c[(size_t)r] && !seen[(size_t)r]) { seen[(size_t)r] = 1; stack.push_back(r); }
        }
    }
    if (got != full || full == 0) c.assign(c.size(), 1);
    return c;
}

/* Outside faces: the sides of pyramids that no other one shares. */
static void soft_skin(SoftLive& b) {
    static const int kSide[4][4] = { { 1, 2, 3, 0 }, { 0, 2, 3, 1 }, { 0, 1, 3, 2 }, { 0, 1, 2, 3 } };
    std::map<std::array<int, 3>, std::pair<int, std::array<int, 4>>> seen;
    for (const auto& t : b.tets)
        for (const auto& s : kSide) {
            std::array<int, 3> key{ t[s[0]], t[s[1]], t[s[2]] };
            std::sort(key.begin(), key.end());
            auto& it = seen[key];
            it.first++;
            it.second = { t[s[0]], t[s[1]], t[s[2]], t[s[3]] };
        }
    b.faces.clear();
    b.outer.assign(b.rest.size(), 0);
    for (const auto& kv : seen) {
        if (kv.second.first != 1) continue;
        auto f = kv.second.second;
        if (soft_vol6(b.rest[f[0]], b.rest[f[1]], b.rest[f[2]], b.rest[f[3]]) > 0.f) std::swap(f[1], f[2]);
        b.faces.push_back({ f[0], f[1], f[2] });
        for (int k = 0; k < 3; ++k) b.outer[(size_t)f[k]] = 1;
    }
}

/* Pull the outside of a model's grid in to the model, as far as the cells allow. */
static void soft_shrink(SoftLive& b, const std::vector<float>& pts, float cell) {
    std::vector<std::vector<int>> of(b.rest.size());
    std::vector<float> was(b.tets.size());
    for (size_t t = 0; t < b.tets.size(); ++t) {
        const auto& q = b.tets[t];
        was[t] = soft_vol6(b.rest[q[0]], b.rest[q[1]], b.rest[q[2]], b.rest[q[3]]);
        for (int v : q) of[(size_t)v].push_back((int)t);
    }
    const size_t step = std::max<size_t>(1, pts.size() / 3 / 20000) * 3;
    for (size_t i = 0; i < b.rest.size(); ++i) {
        if (!b.outer[i]) continue;
        const Vec3 from = b.rest[i];
        float best = cell * cell;
        Vec3 to = from;
        for (size_t p = 0; p + 2 < pts.size(); p += step) {
            Vec3 q(pts[p], pts[p + 1], pts[p + 2]);
            float d = (q - from).LengthSq();
            if (d < best) { best = d; to = q; }
        }
        for (float k = 1.f; k > 0.1f; k *= 0.5f) {
            b.rest[i] = from + (to - from) * k;
            bool ok = true;
            for (int t : of[i]) {
                const auto& q = b.tets[(size_t)t];
                if (soft_vol6(b.rest[q[0]], b.rest[q[1]], b.rest[q[2]], b.rest[q[3]]) / was[(size_t)t] < 0.25f) { ok = false; break; }
            }
            if (ok) break;
            b.rest[i] = from;
        }
    }
}

/* The turn in m (a matrix that may also stretch), starting from q. */
static Quat soft_turn(const Mat44& m, Quat q) {
    for (int i = 0; i < 12; ++i) {
        Mat44 r = Mat44::sRotation(q);
        Vec3 w = r.GetAxisX().Cross(m.GetAxisX()) + r.GetAxisY().Cross(m.GetAxisY()) + r.GetAxisZ().Cross(m.GetAxisZ());
        float s = std::fabs(r.GetAxisX().Dot(m.GetAxisX()) + r.GetAxisY().Dot(m.GetAxisY()) + r.GetAxisZ().Dot(m.GetAxisZ()));
        w /= s + 1e-9f;
        float a = w.Length();
        if (a < 1e-6f) break;
        q = (Quat::sRotation(w / a, a) * q).Normalized();
    }
    return q;
}

static Mat44 soft_outer(Vec3Arg a, Vec3Arg b) {     /* a times b across */
    return Mat44(Vec4(a * b.GetX(), 0.f), Vec4(a * b.GetY(), 0.f), Vec4(a * b.GetZ(), 0.f), Vec4(0.f, 0.f, 0.f, 1.f));
}

static Vec3 soft_middle(const std::vector<Vec3>& p) {
    Vec3 s = Vec3::sZero();
    for (Vec3Arg v : p) s += v;
    return s / (float)std::max<size_t>(p.size(), 1);
}

/* How far the whole body has turned, from where its nodes are. */
static Quat soft_whole_turn(const SoftLive& b, const std::vector<Vec3>& at, Quat start) {
    const Vec3 c = soft_middle(at);
    Mat44 m = Mat44::sZero();
    for (size_t i = 0; i < at.size(); ++i) m += soft_outer(at[i] - c, b.rest[i] - b.mid);
    return soft_turn(m, start);
}

/* ---- the live body ---- */

struct SoftLock {
    BodyLockWrite lock;
    SoftBodyMotionProperties* mp = nullptr;
    RMat44 com;
    explicit SoftLock(const Entity& e) : SoftLock(jolt_id(e)) {}
    explicit SoftLock(BodyID id) : lock(g_jolt.system->GetBodyLockInterfaceNoLock(), id) {
        if (!lock.Succeeded() || !lock.GetBody().IsSoftBody()) return;
        mp = static_cast<SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties());
        com = lock.GetBody().GetCenterOfMassTransform();
    }
    Vec3 out(Vec3Arg p) const { return Vec3(com * p); }
    Vec3 in(Vec3Arg p) const { return Vec3(com.InversedRotationTranslation() * RVec3(p)); }
    Vec3 out_dir(Vec3Arg v) const { return com.Multiply3x3(v); }
    Vec3 in_dir(Vec3Arg v) const { return com.Multiply3x3Transposed(v); }
};

static void soft_read(const Entity& e, SoftLive& b) {
    SoftLock l(e);
    if (!l.mp) return;
    const auto& v = l.mp->GetVertices();
    b.cur.resize(v.size());
    for (size_t i = 0; i < v.size(); ++i) b.cur[i] = l.out(v[i].mPosition);
}

static float soft_gravity() {
    float a = g_jolt.system->GetGravity().Length();
    return a > 0.5f ? a : 10.f;
}

/* Keeps a soft body and its own shell (see soft_shell) apart. */
struct SoftOwn : GroupFilter {
    bool CanCollide(const CollisionGroup& a, const CollisionGroup& b) const override { return a.GetGroupID() != b.GetGroupID(); }
};
static const Ref<GroupFilter>& soft_own() { static Ref<GroupFilter> f = new SoftOwn(); return f; }

/* How springy, for an edge one metre long. At rest on the ground the body sinks
   in by about a quarter of this much of its height, whatever its size and
   weight: 0 % is firm rubber, 100 % barely set jelly. */
static float soft_give(const Entity& e, const SoftLive& b) {
    const float sag = 0.02f * std::pow(50.f, std::clamp(e.softness, 0, 100) / 100.f);
    return sag * b.feet / (b.mass * soft_gravity());
}

/* The springs by how soft it is now. */
static void soft_springs(const Entity& e, SoftLive& b) {
    const float give = soft_give(e, b);
    for (auto& q : b.set->mEdgeConstraints) q.mCompliance = give * q.mRestLength;
    /* its volume gives a little too, or the small cells would hold each other stiff */
    for (auto& q : b.set->mVolumeConstraints) q.mCompliance = 0.1f * give * std::pow(q.mSixRestVolume, 5.f / 3.f);
}

static bool soft_create(int slot) {
    Entity& e = g.entities[slot];
    float ppm = g.pixelsPerMeter;
    if (ppm < 1.f) ppm = 50.f;
    const float w = (float)std::max(e.w, 4) / ppm, h = (float)std::max(e.h, 4) / ppm;
    const float d = (float)std::max(solid_depth(e), 4) / ppm;

    auto own = std::make_unique<SoftLive>();
    SoftLive& b = *own;
    Vec3 hi(w * 0.5f, h * 0.5f, d * 0.5f), lo;
    std::string kind = e.kind;
    std::vector<float> pts;
    if (kind == "sphere") hi = Vec3::sReplicate(std::min(w, h) * 0.5f);
    else if (kind == "cylinder") hi = Vec3(w * 0.5f, h * 0.5f, w * 0.5f);
    else if (kind == "capsule") hi = Vec3(w * 0.5f, std::max(h, w) * 0.5f, w * 0.5f);
    lo = -hi;
    if (kind == "model" && r3d::soft_model_points(e, pts) && pts.size() >= 9) {
        for (float& v : pts) v *= std::max(w, h);
        lo = hi = Vec3(pts[0], pts[1], pts[2]);
        for (size_t i = 0; i + 2 < pts.size(); i += 3) {
            Vec3 p(pts[i], pts[i + 1], pts[i + 2]);
            lo = Vec3::sMin(lo, p);
            hi = Vec3::sMax(hi, p);
        }
        /* paper-thin models still need an inside */
        const float least = std::max(w, h) * 0.02f;
        for (int a = 0; a < 3; ++a)
            if (hi[a] - lo[a] < least) { float m = (hi[a] + lo[a]) * 0.5f; lo.SetComponent(a, m - least * 0.5f); hi.SetComponent(a, m + least * 0.5f); }
    } else if (kind == "model") kind = "cube";

    /* the finest grid of about square cells that stays under the limit
       (the graphics card takes 255 bones) */
    const Vec3 size = hi - lo;
    const float longest = size.ReduceMax();
    int n[3] = { 1, 1, 1 };
    std::vector<char> cells;
    for (int r = kind == "model" ? 12 : 9; r >= 1; --r) {
        int t[3];
        for (int a = 0; a < 3; ++a) t[a] = std::clamp((int)std::lround(size[a] / longest * r), 1, r);
        std::vector<char> c;
        if (kind == "model") c = soft_model_cells(pts, t, lo, hi);
        b.rest.clear(); b.links.clear(); b.tets.clear();
        if (kind != "model" && (t[0] + 1) * (t[1] + 1) * (t[2] + 1) > 220) continue;
        soft_grid(b, t, c, kind, lo, hi);
        if (b.rest.size() > 240) continue;
        n[0] = t[0]; n[1] = t[1]; n[2] = t[2];
        break;
    }
    if (b.rest.size() < 8) return false;
    soft_skin(b);
    const float cell = longest / (float)std::max(n[0], std::max(n[1], n[2]));
    if (kind == "model") soft_shrink(b, pts, cell);
    b.mid = soft_middle(b.rest);
    b.cell = cell;

    const size_t count = b.rest.size();
    b.inv.resize(count);
    for (size_t i = 0; i < count; ++i) {
        Mat44 m = Mat44::sZero();
        for (int q : b.links[i]) m += soft_outer(b.rest[(size_t)q] - b.rest[i], b.rest[(size_t)q] - b.rest[i]);
        m.SetColumn4(3, Vec4(0.f, 0.f, 0.f, 1.f));
        b.inv[i] = m.Inversed3x3();
    }

    float vol6 = 0.f;
    for (const auto& t : b.tets) vol6 += std::fabs(soft_vol6(b.rest[t[0]], b.rest[t[1]], b.rest[t[2]], b.rest[t[3]]));
    b.mass = std::max((e.density > 0.f ? e.density : 1.f) * vol6 / 6.f, 0.01f);

    b.feet = std::max((float)(n[0] + 1) * (n[2] + 1), 4.f);

    b.set = new SoftBodySharedSettings();
    SoftBodySharedSettings* set = b.set;
    for (size_t i = 0; i < count; ++i) {
        Float3 p;
        b.rest[i].StoreFloat3(&p);
        set->mVertices.push_back(SoftBodySharedSettings::Vertex(p, Float3(0, 0, 0), (float)count / b.mass));
    }
    std::set<std::pair<int, int>> edges;
    for (const auto& t : b.tets) {
        for (int p = 0; p < 4; ++p) for (int q = p + 1; q < 4; ++q)
            edges.insert({ std::min(t[p], t[q]), std::max(t[p], t[q]) });
        set->mVolumeConstraints.push_back(SoftBodySharedSettings::Volume((uint32)t[0], (uint32)t[1], (uint32)t[2], (uint32)t[3], 0.f));
    }
    for (const auto& q : edges)
        set->mEdgeConstraints.push_back(SoftBodySharedSettings::Edge((uint32)q.first, (uint32)q.second));
    for (const auto& f : b.faces) set->AddFace(SoftBodySharedSettings::Face((uint32)f[0], (uint32)f[1], (uint32)f[2]));
    set->CalculateEdgeLengths();
    set->CalculateVolumeConstraintVolumes();
    soft_springs(e, b);
    set->mVertexRadius = std::min(longest * 0.004f, 0.02f);
    set->Optimize();

    b.turn = scene_orient_to_jolt(e.rotX, e.rotY, e.rotDeg);
    b.rot[0] = e.rotX; b.rot[1] = e.rotY; b.rot[2] = e.rotDeg;
    const float cx = e.x + std::max(e.w, 4) * 0.5f, cy = e.y + std::max(e.h, 4) * 0.5f, cz = e.z + std::max(solid_depth(e), 4) * 0.5f;
    SoftBodyCreationSettings cs(set, scene_to_jolt(cx, cy, cz, ppm), b.turn, JoltLayers::SOFT);
    cs.mCollisionGroup = CollisionGroup(soft_own(), (CollisionGroup::GroupID)slot, 0);
    cs.mUserData = (uint64)(slot + 1);
    cs.mNumIterations = 8;
    cs.mLinearDamping = 0.05f;
    cs.mFriction = e.friction;
    cs.mRestitution = e.restitution;
    cs.mGravityFactor = e.gravityScale;
    BodyID id = g_jolt.system->GetBodyInterface().CreateAndAddSoftBody(cs, EActivation::Activate);
    if (id.IsInvalid()) return false;
    e.joltBody = id.GetIndexAndSequenceNumber();
    e.physFX = e.physFY = e.physFZ = e.physJX = e.physJY = e.physJZ = 0.f;
    e.physLive = true;
    e.physKin = false;
    b.stamp = ++g_softStamp;
    soft_read(e, b);
    b.prev = b.cur;
    g_soft[slot] = std::move(own);
    return true;
}

static void jolt_set_softness(Entity& e) {
    SoftLive* b = g_jolt.system && jolt_has(e) ? soft_of(e) : nullptr;
    if (!b) return;
    soft_springs(e, *b);
    g_jolt.system->GetBodyInterface().ActivateBody(jolt_id(e));
}

static void soft_push(Entity& e, Vec3Arg dv) {
    SoftLock l(e);
    if (!l.mp) return;
    const Vec3 v = l.in_dir(dv);
    for (auto& p : l.mp->GetVertices()) p.mVelocity += v;
    l.mp->SetLinearVelocity(l.mp->GetLinearVelocity() + dv);
}

static void soft_velocity(Entity& e, Vec3Arg want) {
    Vec3 mean = Vec3::sZero();
    {
        SoftLock l(e);
        if (!l.mp) return;
        const auto& v = l.mp->GetVertices();
        for (const auto& p : v) mean += p.mVelocity;
        mean = l.out_dir(mean / (float)std::max<size_t>(v.size(), 1));
    }
    soft_push(e, want - mean);
}

/* Move it all by a step and turn it about its middle; still afterwards if asked. */
static void soft_move(Entity& e, SoftLive& b, Vec3Arg by, QuatArg turn, bool stop) {
    {
        SoftLock l(e);
        if (!l.mp) return;
        const Vec3 c = soft_middle(b.cur);
        for (size_t i = 0; i < b.cur.size(); ++i) {
            auto& v = l.mp->GetVertices()[i];
            b.cur[i] = c + by + turn * (b.cur[i] - c);
            v.mPosition = l.in(b.cur[i]);
            v.mVelocity = stop ? Vec3::sZero() : l.in_dir(turn * l.out_dir(v.mVelocity));
        }
        if (stop) l.mp->SetLinearVelocity(Vec3::sZero());
    }
    b.prev = b.cur;
    b.check = 0;
    b.turn = (turn * b.turn).Normalized();
    e.physLive = true;
    /* set the body's own position too, so it is looked for in the right place */
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    BodyID id = jolt_id(e);
    SoftLock l(e);
    if (!l.mp) return;
    AABox box;
    for (const auto& v : l.mp->GetVertices()) box.Encapsulate(v.mPosition);
    const Vec3 mid = box.GetCenter();
    for (auto& v : l.mp->GetVertices()) v.mPosition -= mid;
    bi.SetPosition(id, l.com * mid, EActivation::Activate);
}

/* The object was put somewhere by a script: the body goes along. */
static void soft_follow(Entity& e, SoftLive& b, RVec3Arg p, bool stop) {
    const Vec3 at = soft_middle(b.cur) - b.turn * b.mid;
    Quat by = Quat::sIdentity();
    if (e.rotX != b.rot[0] || e.rotY != b.rot[1] || e.rotDeg != b.rot[2]) {
        by = scene_orient_to_jolt(e.rotX, e.rotY, e.rotDeg) * b.turn.Conjugated();
        b.rot[0] = e.rotX; b.rot[1] = e.rotY; b.rot[2] = e.rotDeg;
    }
    soft_move(e, b, Vec3(p) - at, by.Normalized(), stop);
}

static void soft_floats(Entity& e, SoftLive& b, float ppm, float dt) {
    float cx, cy, cz;
    const Vec3 mid = soft_middle(b.cur);
    jolt_to_scene(RVec3(mid), ppm, cx, cy, cz);
    double wy;
    float vel[3];
    if (!eyescire_water_probe(cx, cz, &wy, vel)) return;
    const float top = -(float)wy / ppm;
    const Vec3 up = -g_jolt.system->GetGravity();
    const Vec3 fluid(vel[0] / ppm, -vel[1] / ppm, -vel[2] / ppm);
    const float lift = 2.f * (e.buoyancy / 100.f) / std::max(e.density > 0.f ? e.density : 1.f, 0.05f);
    const float drag = 2.f + 30.f * e.waterDrag / 100.f;
    SoftLock l(e);
    if (!l.mp) return;
    for (size_t i = 0; i < b.cur.size(); ++i) {
        if (b.cur[i].GetY() >= top) continue;
        auto& p = l.mp->GetVertices()[i];
        Vec3 v = l.out_dir(p.mVelocity);
        Vec3 rel = v - fluid;
        v += up * (lift * dt) - rel * std::min((0.3f + drag * 0.25f * rel.Length()) * dt, 0.9f);
        p.mVelocity = l.in_dir(v);
    }
}

/* Jolt does not make soft bodies feel each other. So when two come close, each
   one gets a shell: a solid body in the shape it has right now, which only the
   other one can touch. What pushes the shell is then passed on to the body. */
static void soft_shell_drop(SoftLive& b) {
    if (b.shell.IsInvalid()) return;
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    bi.RemoveBody(b.shell);
    bi.DestroyBody(b.shell);
    b.shell = BodyID();
}

static void soft_shell(int slot, const Entity& e, SoftLive& b, Vec3Arg v) {
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    const Vec3 c = soft_middle(b.cur);
    Array<Vec3> pts;
    /* the farthest node each way is enough of an outline, and quick to wrap */
    std::set<size_t> ends;
    for (int q = 0; q < 27; ++q) {
        const Vec3 to = b.turn * Vec3((float)(q % 3 - 1), (float)(q / 3 % 3 - 1), (float)(q / 9 - 1));
        size_t at = 0;
        float most = -1e30f;
        for (size_t i = 0; i < b.cur.size(); ++i) {
            if (!b.outer[i]) continue;
            const float d = to.Dot(b.cur[i] - c);
            if (d > most) { most = d; at = i; }
        }
        if (q != 13) ends.insert(at);
    }
    for (size_t i : ends) pts.push_back(b.cur[i] - c);
    ConvexHullShapeSettings hs(pts, 0.f);
    hs.mHullTolerance = std::max(0.02f * b.cell, 1.0e-4f);
    hs.SetEmbedded();
    ShapeSettings::ShapeResult r = hs.Create();
    if (!r.IsValid()) { soft_shell_drop(b); return; }
    ConvexHullShape* hull = const_cast<ConvexHullShape*>(static_cast<const ConvexHullShape*>(r.Get().GetPtr()));
    hull->SetDensity(b.mass / std::max(hull->GetVolume(), 1.0e-9f));
    if (b.shell.IsInvalid()) {
        BodyCreationSettings bs(hull, RVec3(c), Quat::sIdentity(), EMotionType::Dynamic, JoltLayers::SHELL);
        bs.mCollisionGroup = CollisionGroup(soft_own(), (CollisionGroup::GroupID)slot, 0);
        bs.mGravityFactor = 0.f;
        bs.mLinearDamping = bs.mAngularDamping = 0.f;
        bs.mFriction = e.friction;
        bs.mRestitution = e.restitution;
        b.shell = bi.CreateAndAddBody(bs, EActivation::Activate);
        if (b.shell.IsInvalid()) return;
    } else {
        bi.SetShape(b.shell, hull, true, EActivation::Activate);
        bi.SetPositionAndRotation(b.shell, RVec3(c), Quat::sIdentity(), EActivation::Activate);
    }
    b.shellV = v;
    bi.SetLinearAndAngularVelocity(b.shell, v, Vec3::sZero());
}

static void soft_shells(float dt) {
    struct Row { int slot; Entity* e; SoftLive* b; AABox box; Vec3 v; bool on, need; };
    std::vector<Row> rows;
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    for (auto& kv : g_soft) {
        Entity& e = g.entities[kv.first];
        SoftLive& b = *kv.second;
        if (!e.active || !jolt_has(e)) continue;
        Row r{ kv.first, &e, &b, AABox(), Vec3::sZero(), bi.IsActive(jolt_id(e)), false };
        for (Vec3Arg p : b.cur) r.box.Encapsulate(p);
        {
            SoftLock l(e);
            if (l.mp) for (const auto& p : l.mp->GetVertices()) r.v += p.mVelocity;
            r.v = l.mp ? l.out_dir(r.v / (float)b.cur.size()) : r.v;
        }
        r.box.ExpandBy(Vec3::sReplicate(0.05f + b.cell * 0.25f + r.v.Length() * dt * 2.f));
        rows.push_back(r);
    }
    for (size_t i = 0; i < rows.size(); ++i)
        for (size_t j = i + 1; j < rows.size(); ++j)
            if ((rows[i].on || rows[j].on) && rows[i].box.Overlaps(rows[j].box)) rows[i].need = rows[j].need = true;
    for (Row& r : rows) {
        if (!r.need) soft_shell_drop(*r.b);
        else soft_shell(r.slot, *r.e, *r.b, r.v);
    }
}

/* After the step: what the others did to its shell happens to the body. */
static void soft_shell_push(Entity& e, SoftLive& b) {
    if (b.shell.IsInvalid()) return;
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    Vec3 v, w;
    bi.GetLinearAndAngularVelocity(b.shell, v, w);
    v -= b.shellV;
    if (v.LengthSq() < 1.0e-8f && w.LengthSq() < 1.0e-8f) return;
    if (!bi.IsActive(jolt_id(e))) {
        if (v.LengthSq() < 0.0025f) return;
        bi.ActivateBody(jolt_id(e));
    }
    SoftLock l(e);
    if (!l.mp) return;
    v = l.in_dir(v);
    w = l.in_dir(w);
    Vec3 c = Vec3::sZero();
    for (const auto& p : l.mp->GetVertices()) c += p.mPosition;
    c /= (float)l.mp->GetVertices().size();
    for (auto& p : l.mp->GetVertices()) p.mVelocity += v + w.Cross(p.mPosition - c);
}

/* A corner that was put, or squeezed, through a floor comes out below it and
   hangs there. Such a node cannot be reached from the middle of the body
   without crossing the floor (one that only drapes over an edge can): pull it
   back to the side the middle is on. */
static void soft_unstick(Entity& e, SoftLive& b) {
    SoftLock l(e);
    if (!l.mp) return;
    const Vec3 c = soft_middle(b.cur);
    const SpecifiedObjectLayerFilter solid(JoltLayers::NON_MOVING);
    const NarrowPhaseQuery& world = g_jolt.system->GetNarrowPhaseQueryNoLock();
    AABox box;
    for (Vec3Arg p : b.cur) box.Encapsulate(p);
    AnyHitCollisionCollector<CollideShapeBodyCollector> close;
    g_jolt.system->GetBroadPhaseQuery().CollideAABox(box, close, {}, solid);
    if (!close.HadHit()) return;
    auto blocked = [&](Vec3Arg from, Vec3Arg to, float& at) {
        RayCastResult hit;
        if (!world.CastRay(RRayCast(RVec3(from), to - from), hit, {}, solid) || hit.mFraction <= 0.f) return false;
        at = hit.mFraction;
        return true;
    };
    size_t first = 0;
    for (size_t i = 1; i < b.cur.size(); ++i)
        if ((b.cur[i] - c).LengthSq() < (b.cur[first] - c).LengthSq()) first = i;
    std::vector<char> seen(b.cur.size(), 0);
    std::vector<int> todo{ (int)first };
    seen[first] = 1;
    float at;
    while (!todo.empty()) {
        const int i = todo.back();
        todo.pop_back();
        for (int q : b.links[(size_t)i]) {
            if (seen[(size_t)q] || blocked(b.cur[(size_t)i], b.cur[(size_t)q], at)) continue;
            seen[(size_t)q] = 1;
            todo.push_back(q);
        }
    }
    for (size_t i = 0; i < b.cur.size(); ++i) {
        if (seen[i] || !blocked(c, b.cur[i], at)) continue;
        b.cur[i] = c + (b.cur[i] - c) * (at * 0.99f);
        auto& v = l.mp->GetVertices()[i];
        v.mPosition = l.in(b.cur[i]);
        v.mVelocity = Vec3::sZero();
    }
}

/* Before a step: the pushes scripts gave it, floating, and where it was. */
static void soft_before(float dt, int steps) {
    if (g_soft.empty()) return;
    float ppm = g.pixelsPerMeter;
    if (ppm < 1.f) ppm = 50.f;
    bool water = false;
    for (const Entity& w : g.entities) if (w.active && w.kind == "water") { water = true; break; }
    for (auto& kv : g_soft) {
        Entity& e = g.entities[kv.first];
        SoftLive& b = *kv.second;
        if (!e.active || !jolt_has(e)) continue;
        if (--b.check < 0 && g_jolt.system->GetBodyInterfaceNoLock().IsActive(jolt_id(e))) {
            soft_unstick(e, b);
            b.check = 12 + kv.first % 5;   /* not all in the same step */
        }
        b.prev = b.cur;
        if (e.physJX != 0.f || e.physJY != 0.f || e.physJZ != 0.f)
            soft_push(e, Vec3(e.physJX, e.physJY, e.physJZ) / (b.mass * steps));
        if (water && e.buoyancy > 0 && g_jolt.system->GetBodyInterfaceNoLock().IsActive(jolt_id(e))) soft_floats(e, b, ppm, dt);
    }
    if (g_soft.size() > 1) soft_shells(dt);
    else soft_shell_drop(*g_soft.begin()->second);
}

/* Wobble dies down: slow what each node does on top of the body's own flight and spin. */
static void soft_calm(Entity& e, SoftLive& b, float dt) {
    SoftLock l(e);
    if (!l.mp) return;
    auto& vs = l.mp->GetVertices();
    const float inv = 1.f / std::max<size_t>(vs.size(), 1);
    Vec3 c = Vec3::sZero(), v = Vec3::sZero(), spin = Vec3::sZero();
    for (const auto& p : vs) { c += p.mPosition; v += p.mVelocity; }
    c *= inv; v *= inv;
    Mat44 in = Mat44::sZero();
    for (const auto& p : vs) {
        const Vec3 r = p.mPosition - c;
        spin += r.Cross(p.mVelocity - v);
        in += Mat44::sScale(r.LengthSq()) - soft_outer(r, r);
    }
    in.SetColumn4(3, Vec4(0.f, 0.f, 0.f, 1.f));
    const Vec3 w = in.Inversed3x3().Multiply3x3(spin);
    const float still = 1.f - std::clamp(e.softWobble, 0, 100) / 100.f;
    const float k = 1.f - std::exp(-(0.3f + 24.f * still * still) * dt);
    for (auto& p : vs) p.mVelocity += (v + w.Cross(p.mPosition - c) - p.mVelocity) * k;
}

static void soft_after(float dt) {
    if (g_soft.empty()) return;
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    for (auto& kv : g_soft) {
        Entity& e = g.entities[kv.first];
        if (!e.active || !jolt_has(e)) continue;
        soft_shell_push(e, *kv.second);
        if (!bi.IsActive(jolt_id(e))) continue;
        soft_calm(e, *kv.second, dt);
        soft_read(e, *kv.second);
    }
}

/* Where the object itself is: the middle of the soft body, turned as a whole. */
static void soft_pose(SoftLive& b, RVec3& p, Quat& q) {
    std::vector<Vec3> at(b.cur.size());
    for (size_t i = 0; i < at.size(); ++i) at[i] = b.prev[i] + (b.cur[i] - b.prev[i]) * g_physAlpha;
    b.turn = soft_whole_turn(b, at, b.turn);
    q = b.turn;
    p = RVec3(soft_middle(at) - q * b.mid);
}

/* ---- for the renderer ---- */

struct SoftView {
    uint32_t stamp = 0;
    std::vector<Vec3>* rest = nullptr;
    std::vector<std::array<int, 4>>* tets = nullptr;
    float ppm = 50.f;
};
static bool soft_view(int slot, SoftView& v) {
    SoftLive* b = soft_at(slot);
    if (!b) return false;
    v.stamp = b->stamp;
    v.rest = &b->rest;
    v.tets = &b->tets;
    v.ppm = g.pixelsPerMeter < 1.f ? 50.f : g.pixelsPerMeter;
    return true;
}

/* 16 numbers a node: takes a point of the object at rest (scaled by unit from
   metres) to the world. */
static void soft_bones(int slot, float unit, std::vector<float>& out) {
    SoftLive& b = *soft_at(slot);
    const size_t count = b.rest.size();
    std::vector<Vec3> at(count);
    for (size_t i = 0; i < count; ++i) at[i] = b.prev[i] + (b.cur[i] - b.prev[i]) * g_physAlpha;
    out.resize(count * 16);
    for (size_t i = 0; i < count; ++i) {
        Mat44 m = Mat44::sZero();
        for (int q : b.links[i]) m += soft_outer(at[(size_t)q] - at[i], b.rest[(size_t)q] - b.rest[i]);
        Mat44 f = m.Multiply3x3(b.inv[i]);
        /* squashed flat or inside out for a moment: just turn */
        if (f.GetAxisX().Cross(f.GetAxisY()).Dot(f.GetAxisZ()) < 0.08f) f = Mat44::sRotation(b.turn);
        const Vec3 t = (at[i] - f.Multiply3x3(b.rest[i])) * unit;
        const Vec3 ax[4] = { f.GetAxisX(), f.GetAxisY(), f.GetAxisZ(), t };
        for (int c = 0; c < 4; ++c) {
            for (int k = 0; k < 3; ++k) out[i * 16 + (size_t)c * 4 + k] = ax[c][k];
            out[i * 16 + (size_t)c * 4 + 3] = c == 3 ? 1.f : 0.f;
        }
    }
}
