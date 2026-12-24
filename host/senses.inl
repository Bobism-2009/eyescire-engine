// =============================================================================
// Senses: sight and hearing for objects while playing (2D and 3D).
//
// An object with senseOn watches for objects named in senseWatch (a name
// also matches names starting with it). It sees one when it is inside the
// view cone (senseView degrees, senseRange cm) with nothing solid between;
// the longer and closer, the surer it gets (senseNotice ms to be sure from
// mid range). It hears noises: watched objects moving (faster is louder),
// sounds that start playing, and noises made from scripts (make_noise);
// walls muffle them. senseHear scales how far it hears (100 = normal).
//
// State: 0 calm, 1 suspicious (seen a little, or heard something), 2 alert
// (sees its target), 3 searching (lost it, or checking a noise).
// Events, read once each: 1 seen, 2 lost, 3 heard.
//
// senseReact makes it act by itself (it becomes a nav agent): 1 chase (go
// after what it sees, check where it lost it or heard something, look
// around, then go back to what it was doing), 2 flee (run from what it
// sees or hears, then go back). 0 only raises the events.
//
// Scene fields 210..216 (ints) and 217 (watch names). Runtime state lives
// in g_senseRun and is never saved.
// =============================================================================

namespace {

struct SenseRun {
    int state = 0;
    float aware = 0.f;         /* 0..1: how sure it is */
    int targetId = 0;          /* what it sees or last saw */
    bool sees = false;
    float unseenT = 0.f;       /* seconds since it last saw its target */
    float lx = 0, lh = 0, lv = 0;   /* last known place (nav plane: u, height, v) */
    bool lastValid = false;
    float searchT = 0.f;
    float checkT = 0.f;        /* time to the next sight check */
    float face = 0.f;          /* where it looks, nav yaw (3D) or angle (2D), degrees */
    bool faceInit = false;
    std::vector<int> events;
    float heardCool = 0.f;
    /* reactions */
    int phase = 0;             /* chase: 1 chasing, 2 going to the last place, 3 looking round, 4 facing; flee: 5 fleeing */
    float phaseT = 0.f;
    float lookBase = 0.f;
    bool tookOver = false;
    int savedMode = 0, savedRoute = 0, savedTarget = 0;
    float savedGx = 0, savedGy = 0, savedGz = 0;
    float homeU = 0, homeH = 0, homeV = 0;
};
static std::unordered_map<int, SenseRun> g_senseRun;   /* by entity id */

struct SenseNoise { float u, h, v, radius; int srcId; };
static std::vector<SenseNoise> g_senseNoises;          /* waiting for the next step */
static std::unordered_map<int, std::array<float, 4>> g_senseLastPos;   /* movement noise: u, h, v, seconds since */
static bool g_sensePlaying = false;
#ifdef _WIN32
static int g_senseSfxSeen[16] = { 0 };   /* which sound slots were already heard starting */
static std::string g_senseSfxPath[16];
#endif

static int* sense_field(int s, int which, int* lo, int* hi) {
    if (!active_slot(s)) return nullptr;
    Entity& e = g.entities[s];
    struct F { int Entity::*m; int lo, hi; };
    static const F f[] = {
        { &Entity::senseOn, 0, 1 },       { &Entity::senseView, 10, 360 },   { &Entity::senseRange, 50, 50000 },
        { &Entity::senseHear, 0, 400 },   { &Entity::senseReact, 0, 2 },     { &Entity::senseNotice, 0, 10000 },
        { &Entity::senseSearch, 0, 120 },
    };
    if (which < 0 || which >= (int)(sizeof(f) / sizeof(f[0]))) return nullptr;
    if (lo) *lo = f[which].lo;
    if (hi) *hi = f[which].hi;
    return &(e.*(f[which].m));
}

static SenseRun& sense_run(const Entity& e) { return g_senseRun[e.id]; }

static void sense_event(SenseRun& r, int ev) {
    if (r.events.size() < 8) r.events.push_back(ev);
}

/* "Player, Enemy" -> does this name match one of them (whole name or its start)? */
static bool sense_watches(const Entity& viewer, const Entity& t) {
    if (t.name.empty()) return false;
    std::string lname = t.name;
    for (char& c : lname) c = (char)std::tolower((unsigned char)c);
    for (const std::string& raw : nav_route_names(viewer.senseWatch)) {
        std::string w = raw;
        for (char& c : w) c = (char)std::tolower((unsigned char)c);
        if (w.empty()) continue;
        if (lname.compare(0, w.size(), w) == 0) return true;
    }
    return false;
}

static bool sense_is_child_of(int slot, int parent) {
    int guard = 0;
    while (active_slot(slot) && guard++ < 64) {
        if (slot == parent) return true;
        slot = g.entities[slot].parentSlot;
    }
    return false;
}

/* Eye: near the top of the object (3D), its middle (2D). nav plane coords. */
static void sense_eye(const Entity& e, bool flat, float& u, float& h, float& v) {
    if (flat) { u = e.x + e.w * 0.5f; v = e.y + e.h * 0.5f; h = 0.f; return; }
    u = e.x + e.w * 0.5f;
    v = e.z + nav_depth(e) * 0.5f;
    h = e.y + e.h * 0.12f;
}

/* ---- line of sight ---- */

/* 3D: does the segment A..B (scene px, y down) pass through this object? */
static bool sense_seg_hits3d(const Entity& e, const float A[3], const float B[3]) {
    if (e.kind == "terrain") {
        if (!terr_ok(e)) return false;
        float d = (float)terr_depth(e);
        for (int i = 1; i < 24; ++i) {
            float t = i / 24.f;
            float x = A[0] + (B[0] - A[0]) * t, y = A[1] + (B[1] - A[1]) * t, z = A[2] + (B[2] - A[2]) * t;
            float u = (x - e.x) / (float)std::max(1, e.w), vv = (z - e.z) / std::max(1.f, d);
            if (u < 0.f || u > 1.f || vv < 0.f || vv > 1.f) continue;
            float top = (float)(e.y + e.h) - terr_h01(e, u, vv) * (float)e.h;
            if (y > top + 2.f) return true;
        }
        return false;
    }
    int w = e.w < 4 ? 4 : e.w, h = e.h < 4 ? 4 : e.h;
    int dd = solid_depth(e);
    if (dd < 4) dd = w;
    /* quick reject: segment vs a sphere round the object */
    float cx = e.x + w * 0.5f, cy = e.y + h * 0.5f, cz = e.z + dd * 0.5f;
    float rad = 0.5f * std::sqrt((float)w * w + (float)h * h + (float)dd * dd);
    {
        float dx = B[0] - A[0], dy = B[1] - A[1], dz = B[2] - A[2];
        float L2 = dx * dx + dy * dy + dz * dz;
        float t = L2 > 1e-6f ? ((cx - A[0]) * dx + (cy - A[1]) * dy + (cz - A[2]) * dz) / L2 : 0.f;
        t = std::clamp(t, 0.f, 1.f);
        float px = A[0] + dx * t - cx, py = A[1] + dy * t - cy, pz = A[2] + dz * t - cz;
        if (px * px + py * py + pz * pz > rad * rad) return false;
    }
    float C[3] = { cx, -cy, -cz };
    float m[16];
    orient_matrix(m, e.rotX, e.rotY, e.rotDeg);
    float ax[3][3] = { { m[0], m[1], m[2] }, { m[4], m[5], m[6] }, { m[8], m[9], m[10] } };
    std::vector<NavPart> parts;
    if (e.kind == "model" && e.hitbox > 0) {
        const HitCache& hc = hitbox_cache(e);
        for (const HitPiece& p : hc.pieces)
            parts.push_back({ 0, std::max(p.hw, 1.f), std::max(p.hh, 1.f), dd * 0.5f, 0.f, { p.cx, -p.cy, 0.f } });
    }
    if (parts.empty()) {
        if (e.kind == "sphere") parts.push_back({ 2, 0, 0, 0, std::min(w, h) * 0.5f, { 0, 0, 0 } });
        else if (e.kind == "cylinder" || e.kind == "capsule") parts.push_back({ 1, 0, h * 0.5f, 0, w * 0.5f, { 0, 0, 0 } });
        else if (e.kind == "tree") {
            static const float kTrunk[5] = { 0.048f, 0.026f, 0.022f, 0.f, 0.f };
            float r = std::max((float)h * kTrunk[std::clamp(e.treeSpecies, 0, 4)], 4.f);
            float hh = (float)h * 0.35f;
            parts.push_back({ 1, 0, hh, 0, r, { 0, -(h * 0.5f - hh), 0 } });
        } else parts.push_back({ 0, w * 0.5f, h * 0.5f, dd * 0.5f, 0.f, { 0, 0, 0 } });
    }
    /* into the object's frame (y up) */
    float PA[3] = { A[0] - C[0], -A[1] - C[1], -A[2] - C[2] };
    float D[3] = { B[0] - A[0], -(B[1] - A[1]), -(B[2] - A[2]) };
    float dl[3], ol[3];
    for (int a = 0; a < 3; ++a) {
        dl[a] = ax[a][0] * D[0] + ax[a][1] * D[1] + ax[a][2] * D[2];
        ol[a] = ax[a][0] * PA[0] + ax[a][1] * PA[1] + ax[a][2] * PA[2];
    }
    for (const NavPart& p : parts) {
        float o[3] = { ol[0] - p.off[0], ol[1] - p.off[1], ol[2] - p.off[2] };
        float t0, t1, n;
        if (!nav_line_shape(p.type, p.hx, p.hy, p.hz, p.r, o, dl, t0, t1, n)) continue;
        if (t1 >= 0.02f && t0 <= 0.98f) return true;
    }
    return false;
}

/* 2D: segment vs a rotated box or a circle. */
static bool sense_seg_hits2d(const Entity& e, float ax0, float ay0, float bx, float by) {
    int w = e.w < 4 ? 4 : e.w, h = e.h < 4 ? 4 : e.h;
    float cx = e.x + w * 0.5f, cy = e.y + h * 0.5f;
    float dx = bx - ax0, dy = by - ay0;
    if (e.kind == "sphere" || e.kind == "circle") {
        float rad = std::min(w, h) * 0.5f;
        float L2 = dx * dx + dy * dy;
        float t = L2 > 1e-6f ? ((cx - ax0) * dx + (cy - ay0) * dy) / L2 : 0.f;
        t = std::clamp(t, 0.f, 1.f);
        float px = ax0 + dx * t - cx, py = ay0 + dy * t - cy;
        return px * px + py * py < rad * rad;
    }
    float a = e.rotDeg * 0.017453292f, ca = std::cos(a), sa = std::sin(a);
    /* into box space */
    float ox = (ax0 - cx) * ca + (ay0 - cy) * sa, oy = -(ax0 - cx) * sa + (ay0 - cy) * ca;
    float lx = dx * ca + dy * sa, ly = -dx * sa + dy * ca;
    float hx = w * 0.5f, hy = h * 0.5f;
    float tmin = 0.f, tmax = 1.f;
    const float o2[2] = { ox, oy }, d2[2] = { lx, ly }, h2[2] = { hx, hy };
    for (int k = 0; k < 2; ++k) {
        if (std::fabs(d2[k]) < 1e-7f) {
            if (std::fabs(o2[k]) > h2[k]) return false;
            continue;
        }
        float ta = (-h2[k] - o2[k]) / d2[k], tb = (h2[k] - o2[k]) / d2[k];
        if (ta > tb) std::swap(ta, tb);
        tmin = std::max(tmin, ta);
        tmax = std::min(tmax, tb);
        if (tmin > tmax) return false;
    }
    return true;
}

static bool sense_blocks_sight(const Entity& e, bool flat) {
    if (!e.active || !e.visible) return false;
    if (e.navAgent) return false;          /* people do not hide each other here */
    if (e.glass) return false;             /* you can see through glass */
    if (flat) return e.hasBody && e.bodyType != 1;
    if (e.kind == "terrain") return true;
    if (e.kind == "tree") return e.treeSpecies < 3;
    if (e.kind != "cube" && e.kind != "cylinder" && e.kind != "sphere" && e.kind != "capsule" && e.kind != "model")
        return false;
    if (e.hasBody && e.bodyType == 1) return false;   /* loose props */
    return true;
}

/* Clear line between two points (nav plane coords). ignoreA/B and their
   children do not block. */
static bool sense_clear(float au, float ah, float av, float bu, float bh, float bv, bool flat, int ignoreA, int ignoreB) {
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!sense_blocks_sight(e, flat)) continue;
        if (sense_is_child_of(s, ignoreA) || sense_is_child_of(s, ignoreB)) continue;
        if (flat) {
            if (sense_seg_hits2d(e, au, av, bu, bv)) return false;
        } else {
            float A[3] = { au, ah, av }, B[3] = { bu, bh, bv };
            if (sense_seg_hits3d(e, A, B)) return false;
        }
    }
    if (!flat) {
        /* forest tree trunks */
        std::vector<float> tr;
        eyescire_forest_trunks(tr);
        for (size_t t = 0; t + 4 < tr.size(); t += 5) {
            float cx = tr[t], cy = tr[t + 1], cz = tr[t + 2], rad = tr[t + 3], hh = tr[t + 4];
            float dx = bu - au, dz = bv - av;
            float L2 = dx * dx + dz * dz;
            float k = L2 > 1e-6f ? ((cx - au) * dx + (cz - av) * dz) / L2 : 0.f;
            if (k < 0.f || k > 1.f) continue;
            float px = au + dx * k - cx, pz = av + dz * k - cz;
            if (px * px + pz * pz > rad * rad) continue;
            float y = ah + (bh - ah) * k;
            if (y > cy - hh && y < cy + hh) return false;
        }
    }
    return true;
}

/* ---- facing ---- */

static void sense_dir(float face, bool flat, float& du, float& dv) {
    float a = face * 0.017453292f;
    if (flat) { du = std::cos(a); dv = std::sin(a); }
    else { du = std::sin(a); dv = -std::cos(a); }
}
static float sense_angle_of(float du, float dv, bool flat) {
    return flat ? std::atan2(dv, du) * 57.29578f : std::atan2(du, -dv) * 57.29578f;
}

/* Turn the object (and where it looks) toward an angle, at its turn rate. */
static void sense_turn(int slot, SenseRun& sr, float want, float dt) {
    Entity& e = g.entities[slot];
    const bool flat = !g.render3d;
    float diff = std::fmod(want - sr.face + 540.f, 360.f) - 180.f;
    float stepA = std::max(90, e.navTurn) * dt;
    sr.face += std::clamp(diff, -stepA, stepA);
    sr.face = std::fmod(sr.face + 360.f, 360.f);
    if (!e.navAgent || !e.navFace) return;
    NavRun& r = nav_run(e);
    r.yaw = sr.face;
    r.yawInit = true;
    int iy = ((int)std::lround(sr.face) % 360 + 360) % 360;
    if (flat) {
        if (e.rotDeg != iy) {
            e.rotDeg = iy;
            if (e.body) { e.body->SetTransform(e.body->GetPosition(), iy * 0.017453292f); e.physPA = e.body->GetAngle(); }
        }
    } else if (e.rotY != iy) {
        e.rotY = iy;
        e.lookFine = false;
        if (jolt_active() && jolt_has(e) && e.hasBody && e.bodyType == 1) {
            g_jolt.system->GetBodyInterface().SetRotation(jolt_id(e), scene_orient_to_jolt(e.rotX, e.rotY, e.rotDeg), EActivation::Activate);
            jolt_snap_rotation(e);
        }
    }
}

/* ---- reactions ---- */

static void sense_take_over(int slot, SenseRun& sr) {
    Entity& e = g.entities[slot];
    if (sr.tookOver) return;
    NavRun& r = nav_run(e);
    sr.tookOver = true;
    sr.savedMode = r.mode;
    sr.savedRoute = r.routeIdx;
    sr.savedTarget = r.targetId;
    sr.savedGx = r.gx; sr.savedGy = r.gy; sr.savedGz = r.gz;
    nav_foot(e, !g.render3d, sr.homeU, sr.homeH, sr.homeV);
    e.navAgent = 1;
}

/* Back to what it was doing before it noticed anything. */
static void sense_resume(int slot, SenseRun& sr) {
    if (!sr.tookOver) return;
    sr.tookOver = false;
    sr.phase = 0;
    Entity& e = g.entities[slot];
    NavRun& r = nav_run(e);
    const bool flat = !g.render3d;
    if (sr.savedMode == 3 && !nav_route_names(e.navRoute).empty()) {
        r.mode = 3;
        r.routeIdx = sr.savedRoute;
        r.waitT = 0.f;
        nav_route_goal(e, r, flat);
    } else if (sr.savedMode == 2 && nav_slot_by_id(sr.savedTarget) >= 0) {
        r.mode = 2;
        r.targetId = sr.savedTarget;
        r.status = 1;
        r.waitT = 0.f;
        nav_reset_motion(r);
    } else {
        /* back to where it was (or where it was going) */
        r.mode = 1;
        if (sr.savedMode == 1) { r.gx = sr.savedGx; r.gy = sr.savedGy; r.gz = sr.savedGz; }
        else { r.gx = sr.homeU; r.gy = flat ? 0.f : sr.homeH; r.gz = sr.homeV; }
        r.status = 1;
        r.waitT = 0.f;
        nav_reset_motion(r);
    }
}

static void sense_go(Entity& e, float u, float h, float v) {
    NavRun& r = nav_run(e);
    const bool flat = !g.render3d;
    r.mode = 1;
    r.gx = u; r.gy = flat ? 0.f : h; r.gz = v;
    r.status = 1;
    r.waitT = 0.f;
    nav_reset_motion(r);
}

static void sense_chase(int slot, SenseRun& sr, int target) {
    Entity& e = g.entities[slot];
    NavRun& r = nav_run(e);
    if (r.mode == 2 && r.targetId == g.entities[target].id) return;
    r.mode = 2;
    r.targetId = g.entities[target].id;
    r.status = 1;
    r.waitT = 0.f;
    nav_reset_motion(r);
    sr.phase = 1;
}

/* A reachable spot away from the threat, or false. */
static bool sense_flee_spot(const Entity& e, float tu, float tv, float& ou, float& oh, float& ov) {
    const bool flat = !g.render3d;
    float u, h, v;
    nav_foot(e, flat, u, h, v);
    float best = -1e30f;
    bool found = false;
    float reach = 10.f * nav_ppm();
    float au = u - tu, av = v - tv;
    float al = std::sqrt(au * au + av * av);
    if (al > 1e-3f) { au /= al; av /= al; }
    for (int i = 0; i < 14; ++i) {
        if (!engine_nav_random_point(u, flat ? v : h, flat ? 0.f : v, reach)) continue;
        float pu = g_navPt[0], ph = flat ? 0.f : g_navPt[1], pv = flat ? g_navPt[1] : g_navPt[2];
        float du = pu - tu, dv = pv - tv;
        float score = std::sqrt(du * du + dv * dv) + ((pu - u) * au + (pv - v) * av) * 0.5f;
        if (score > best) { best = score; ou = pu; oh = ph; ov = pv; found = true; }
    }
    return found;
}

static void sense_react(int slot, SenseRun& sr, float dt) {
    Entity& e = g.entities[slot];
    if (e.senseReact == 0) return;
    const bool flat = !g.render3d;
    NavRun& r = nav_run(e);
    int target = nav_slot_by_id(sr.targetId);
    float myU, myH, myV;
    nav_foot(e, flat, myU, myH, myV);
    if (e.senseReact == 1) {
        if (sr.state == 2 && target >= 0) {
            sense_take_over(slot, sr);
            sense_chase(slot, sr, target);
        } else if (sr.state == 1 && sr.lastValid) {
            /* not sure yet: stop and look that way */
            if (sr.aware > 0.15f) {
                sense_take_over(slot, sr);
                if (r.mode != 0) { r.mode = 0; r.status = 0; }
                sr.phase = 4;
                sense_turn(slot, sr, sense_angle_of(sr.lx - myU, sr.lv - myV, flat), dt);
            }
        } else if (sr.state == 3 && sr.lastValid) {
            sense_take_over(slot, sr);
            if (sr.phase != 2 && sr.phase != 3) {
                sense_go(e, sr.lx, sr.lh, sr.lv);
                sr.phase = 2;
            }
            if (sr.phase == 2) {
                float du = sr.lx - myU, dv = sr.lv - myV;
                bool there = du * du + dv * dv < std::pow(std::max(nav_cm(e.navStop), nav_cm(60)), 2.f);
                if (there || r.status == 2 || r.status == 3 || r.status == 4 || r.mode == 0) {
                    r.mode = 0;
                    r.status = 0;
                    sr.phase = 3;
                    sr.phaseT = 0.f;
                    sr.lookBase = sr.face;
                }
            } else if (sr.phase == 3) {
                sr.phaseT += dt;
                sense_turn(slot, sr, sr.lookBase + 75.f * std::sin(sr.phaseT * 1.3f), dt);
            }
        } else if (sr.state == 0 && sr.tookOver) {
            sense_resume(slot, sr);
        }
        return;
    }
    /* flee */
    if ((sr.state == 2 || sr.state == 3) && sr.lastValid) {
        sense_take_over(slot, sr);
        sr.phaseT -= dt;
        bool arrived = r.mode == 0 || r.status == 2 || r.status == 3 || r.status == 4;
        if (sr.phase != 5 || sr.phaseT <= 0.f || arrived) {
            float tu = sr.lx, tv = sr.lv;
            if (target >= 0 && sr.state == 2) {
                float th;
                nav_foot(g.entities[target], flat, tu, th, tv);
            }
            float ou, oh, ov;
            if ((sr.phase != 5 || arrived || sr.phaseT <= 0.f) && sense_flee_spot(e, tu, tv, ou, oh, ov)) {
                sense_go(e, ou, oh, ov);
                sr.phase = 5;
                sr.phaseT = 2.f;
            }
        }
    } else if (sr.state == 1 && sr.lastValid && sr.aware > 0.15f) {
        sense_take_over(slot, sr);
        if (r.mode != 0) { r.mode = 0; r.status = 0; }
        sense_turn(slot, sr, sense_angle_of(sr.lx - myU, sr.lv - myV, flat), dt);
    } else if (sr.state == 0 && sr.tookOver) {
        sense_resume(slot, sr);
    }
}

/* ---- the step ---- */

static void sense_collect_noises(float dt, bool flat) {
    /* watched things moving: louder the faster */
    float ppm = nav_ppm();
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& t = g.entities[s];
        if (!t.active) continue;
        bool watched = false;
        for (const Entity& v : g.entities)
            if (v.active && v.senseOn && v.id != t.id && sense_watches(v, t)) { watched = true; break; }
        if (!watched) continue;
        float u, h, v;
        nav_foot(t, flat, u, h, v);
        auto it = g_senseLastPos.find(t.id);
        if (it == g_senseLastPos.end()) { g_senseLastPos[t.id] = { u, h, v, 0.f }; continue; }
        /* speed over a quarter second, so jumpy movers are not loud */
        it->second[3] += dt;
        if (it->second[3] < 0.25f) continue;
        float du = u - it->second[0], dv = v - it->second[2];
        float span = it->second[3];
        it->second = { u, h, v, 0.f };
        float speed = std::sqrt(du * du + dv * dv) / span / ppm;   /* m/s across the ground */
        if (speed > 30.f) continue;   /* teleported, not walking */
        if (speed < 0.6f) continue;
        float radius = std::min(speed * 1.6f, 20.f) * ppm;
        g_senseNoises.push_back({ u, flat ? 0.f : h - t.h * 0.5f, v, radius, t.id });
    }
#ifdef _WIN32
    /* sounds starting */
    for (int i = 0; i < kSfxMax && i < 16; ++i) {
        const SfxSlot& sl = g_sfxSlot[i];
        bool on = sl.used && !sl.done.load() && sl.spatial;
        if (!on) { g_senseSfxSeen[i] = 0; continue; }
        if (g_senseSfxSeen[i] && g_senseSfxPath[i] == sl.path) continue;
        g_senseSfxSeen[i] = 1;
        g_senseSfxPath[i] = sl.path;
        int src = sl.entity >= 0 && active_slot(sl.entity) ? g.entities[sl.entity].id : 0;
        if (flat) g_senseNoises.push_back({ sl.x, 0.f, sl.y, (float)std::max(50, sl.range), src });
        else g_senseNoises.push_back({ sl.x, sl.y, sl.z, (float)std::max(50, sl.range), src });
    }
#endif
}

static void sense_agent_step(int slot, float dt) {
    Entity& e = g.entities[slot];
    const bool flat = !g.render3d;
    SenseRun& sr = sense_run(e);
    /* where it looks: where it walks, or how it is turned */
    {
        auto it = g_navRun.find(e.id);
        bool moving = false;
        if (e.navAgent && it != g_navRun.end()) {
            float sp2 = it->second.vx * it->second.vx + it->second.vz * it->second.vz;
            if (sp2 > nav_cm(20) * nav_cm(20)) {
                float want = sense_angle_of(it->second.vx, it->second.vz, flat);
                if (sr.phase != 3 && sr.phase != 4) { sr.face = want; moving = true; }
            } else if (e.navFace && it->second.yawInit && sr.phase != 3 && sr.phase != 4) sr.face = it->second.yaw;
        }
        if (!sr.faceInit) { sr.face = flat ? (float)e.rotDeg : (float)e.rotY; sr.faceInit = true; }
        else if (!e.navAgent && !moving) sr.face = flat ? (float)e.rotDeg : (float)e.rotY;
    }
    float eu, eh, ev;
    sense_eye(e, flat, eu, eh, ev);
    float fu, fv;
    sense_dir(sr.face, flat, fu, fv);
    const float range = nav_cm(e.senseRange);
    const float half = e.senseView * 0.5f;
    const float nearR = nav_cm(100);

    /* sight, ten times a second */
    sr.checkT -= dt;
    if (sr.checkT <= 0.f) {
        sr.checkT = 0.1f;
        int bestSlot = -1;
        float bestD = 1e30f, bestU = 0, bestH = 0, bestV = 0;
        for (int s = 0; s < (int)g.entities.size(); ++s) {
            const Entity& t = g.entities[s];
            if (!t.active || s == slot || !t.visible || !sense_watches(e, t)) continue;
            if (sense_is_child_of(s, slot)) continue;
            float tu = t.x + t.w * 0.5f, tv = flat ? t.y + t.h * 0.5f : t.z + nav_depth(t) * 0.5f;
            float du = tu - eu, dv = tv - ev;
            float dist2d = std::sqrt(du * du + dv * dv);
            float pts[2] = { flat ? 0.f : t.y + t.h * 0.35f, flat ? 0.f : t.y + t.h * 0.1f };
            float dh = flat ? 0.f : pts[0] - eh;
            float dist = std::sqrt(dist2d * dist2d + dh * dh);
            if (dist > range) continue;
            if (dist > nearR && half < 180.f) {
                float c = dist2d > 1e-3f ? (du * fu + dv * fv) / dist2d : 1.f;
                if (c < std::cos(half * 0.017453292f)) continue;
            }
            bool vis = false;
            for (int k = 0; k < (flat ? 1 : 2) && !vis; ++k)
                vis = sense_clear(eu, eh, ev, tu, pts[k], tv, flat, slot, s);
            if (!vis) continue;
            if (dist < bestD) { bestD = dist; bestSlot = s; bestU = tu; bestV = tv; bestH = flat ? 0.f : t.y + t.h; }
        }
        bool prevSees = sr.sees;
        sr.sees = bestSlot >= 0;
        if (sr.sees) {
            /* surer, faster up close */
            float closeK = 1.75f - 1.5f * std::clamp(bestD / std::max(range, 1.f), 0.f, 1.f);
            float rate = e.senseNotice <= 0 ? 1000.f : closeK / (e.senseNotice / 1000.f);
            if (sr.state == 2 || sr.state == 3) rate *= 4.f;   /* already looking for it */
            sr.aware = std::min(1.f, sr.aware + rate * 0.1f);
            sr.targetId = g.entities[bestSlot].id;
            sr.lx = bestU; sr.lh = bestH; sr.lv = bestV;
            sr.lastValid = true;
            sr.unseenT = 0.f;
            if (sr.aware >= 1.f && sr.state != 2) {
                sr.state = 2;
                sense_event(sr, 1);
            } else if (sr.state == 0) sr.state = 1;
        } else if (prevSees) {
            sr.unseenT = 0.f;
        }
    }
    if (!sr.sees) {
        sr.unseenT += dt;
        if (sr.state == 2) {
            /* keep track of it for a moment after it slips out of view */
            int t = nav_slot_by_id(sr.targetId);
            if (t >= 0 && sr.unseenT < 0.6f) {
                const Entity& T = g.entities[t];
                sr.lx = T.x + T.w * 0.5f;
                sr.lv = flat ? T.y + T.h * 0.5f : T.z + nav_depth(T) * 0.5f;
                sr.lh = flat ? 0.f : (float)(T.y + T.h);
            }
            if (sr.unseenT > 0.6f) {
                sr.state = 3;
                sr.searchT = (float)e.senseSearch;
                sr.phase = 0;
                sense_event(sr, 2);
            }
        } else if (sr.state == 1) {
            sr.aware = std::max(0.f, sr.aware - 0.35f * dt);
            if (sr.aware <= 0.f) { sr.state = 0; }
        }
    }

    /* hearing */
    sr.heardCool -= dt;
    for (const SenseNoise& n : g_senseNoises) {
        if (n.srcId == e.id) continue;
        float du = n.u - eu, dv = n.v - ev, dh = flat ? 0.f : n.h - eh;
        float dist = std::sqrt(du * du + dv * dv + dh * dh);
        float reach = n.radius * e.senseHear / 100.f;
        if (dist > reach) continue;
        if (!sense_clear(eu, eh, ev, n.u, n.h, n.v, flat, slot, nav_slot_by_id(n.srcId)) && dist > reach * 0.5f) continue;
        if (sr.state == 2) continue;          /* busy with what it sees */
        sr.lx = n.u; sr.lh = flat ? 0.f : n.h; sr.lv = n.v;
        sr.lastValid = true;
        if (n.srcId) sr.targetId = n.srcId;
        if (sr.state != 3 || sr.phase == 3) {
            sr.state = 3;
            sr.searchT = (float)e.senseSearch;
            sr.phase = 0;
        }
        if (sr.heardCool <= 0.f) { sense_event(sr, 3); sr.heardCool = 1.f; }
    }

    /* searching runs out (for chasers, once they have looked round) */
    if (sr.state == 3) {
        bool counting = e.senseReact != 1 || sr.phase == 3;
        if (counting) sr.searchT -= dt;
        if (sr.searchT <= 0.f) {
            sr.state = 0;
            sr.aware = 0.f;
            sr.phase = 0;
        }
    }
    sense_react(slot, sr, dt);
}

static void sense_step(float dt) {
    if (!g_sensePlaying) return;
    const bool flat = !g.render3d;
    bool any = false;
    for (const Entity& e : g.entities) if (e.active && e.senseOn) { any = true; break; }
    if (!any) { g_senseNoises.clear(); return; }
    sense_collect_noises(dt, flat);
    for (int s = 0; s < (int)g.entities.size(); ++s)
        if (g.entities[s].active && g.entities[s].senseOn) sense_agent_step(s, dt);
    g_senseNoises.clear();
}

static void sense_step_hook(float dt) { sense_step(dt); }
static void sense_begin_hook() {
    g_senseRun.clear();
    /* noises are kept: Init (which runs just before) may have made some */
    g_senseLastPos.clear();
#ifdef _WIN32
    for (int i = 0; i < 16; ++i) { g_senseSfxSeen[i] = 0; g_senseSfxPath[i].clear(); }
#endif
    g_sensePlaying = true;
}
static void sense_end_hook() {
    if (!g_sensePlaying) return;
    g_sensePlaying = false;
    g_senseRun.clear();
    g_senseNoises.clear();
    g_senseLastPos.clear();
}

}  // namespace

/* ---- script / MCP API ---- */

extern "C" int engine_entity_sense(int s, int which) {
    int* f = sense_field(s, which, nullptr, nullptr);
    return f ? *f : 0;
}
extern "C" void engine_entity_set_sense(int s, int which, int v) {
    int lo = 0, hi = 0;
    int* f = sense_field(s, which, &lo, &hi);
    if (!f) return;
    *f = std::clamp(v, lo, hi);
    if (which == 0 && !*f) g_senseRun.erase(g.entities[s].id);
}
extern "C" const char* engine_entity_sense_watch(int s) { return active_slot(s) ? g.entities[s].senseWatch.c_str() : ""; }
extern "C" void engine_entity_set_sense_watch(int s, const char* v) { if (active_slot(s)) g.entities[s].senseWatch = v ? v : ""; }

static SenseRun* sense_run_of(int s) {
    if (!active_slot(s)) return nullptr;
    auto it = g_senseRun.find(g.entities[s].id);
    return it == g_senseRun.end() ? nullptr : &it->second;
}
/* 0 calm, 1 suspicious, 2 alert (sees its target), 3 searching */
extern "C" int engine_sense_state(int s) { SenseRun* r = sense_run_of(s); return r ? r->state : 0; }
extern "C" int engine_sense_sees(int s) { SenseRun* r = sense_run_of(s); return r && r->sees ? 1 : 0; }
extern "C" int engine_sense_awareness(int s) { SenseRun* r = sense_run_of(s); return r ? (int)std::lround(r->aware * 100.f) : 0; }
/* What it sees or last noticed (slot), or -1. */
extern "C" int engine_sense_target(int s) { SenseRun* r = sense_run_of(s); return r && r->targetId ? nav_slot_by_id(r->targetId) : -1; }
/* Last known place of what it noticed: axis 0 x, 1 y, 2 z (scene px; 3D y is the ground there). */
extern "C" float engine_sense_last(int s, int axis) {
    SenseRun* r = sense_run_of(s);
    if (!r || !r->lastValid) return 0.f;
    bool flat = !g.render3d;
    if (axis == 0) return r->lx;
    if (axis == 1) return flat ? r->lv : r->lh;
    return flat ? 0.f : r->lv;
}
/* 1 seen, 2 lost, 3 heard; 0 when nothing new. */
extern "C" int engine_sense_take_event(int s) {
    SenseRun* r = sense_run_of(s);
    if (!r || r->events.empty()) return 0;
    int ev = r->events.front();
    r->events.erase(r->events.begin());
    return ev;
}
/* A noise at a point (scene px; 2D: x, y) heard within radius_m meters by
   an average listener. */
extern "C" void engine_make_noise(float x, float y, float z, float radius_m) {
    bool flat = !g.render3d;
    float r = std::max(radius_m, 0.1f) * nav_ppm();
    if (g_senseNoises.size() >= 64) g_senseNoises.erase(g_senseNoises.begin());
    if (flat) g_senseNoises.push_back({ x, 0.f, y, r, 0 });
    else g_senseNoises.push_back({ x, y, z, r, 0 });
}

/* Editor (3D, Filament): the view cone and hearing range of selected objects
   with senses. */
extern "C" void engine_sense_draw() {
    using namespace r3d;
    if (!g.render3d || !g_useFilament || !p_fb_tris || !p_fb_line) return;
    const float U = kUnit;
    static const float ident[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || !e.senseOn || !e.selected) continue;
        float eu, eh, ev;
        sense_eye(e, false, eu, eh, ev);
        float face = (float)e.rotY;
        float range = nav_cm(e.senseRange), half = e.senseView * 0.5f;
        float fh = (float)(e.y + e.h) - 4.f;   /* drawn at the feet, on the ground */
        int segs = std::max(8, (int)(e.senseView / 6));
        std::vector<float> pos, nrm;
        float pu = 0, pv = 0;
        for (int i = 0; i <= segs; ++i) {
            float a = face - half + e.senseView * (float)i / segs;
            float du, dv;
            sense_dir(a, false, du, dv);
            float qu = eu + du * range, qv = ev + dv * range;
            if (i > 0) {
                float tri[9] = { eu * U, -fh * U, -ev * U, pu * U, -fh * U, -pv * U, qu * U, -fh * U, -qv * U };
                pos.insert(pos.end(), tri, tri + 9);
                for (int k = 0; k < 3; ++k) nrm.insert(nrm.end(), { 0.f, 1.f, 0.f });
                p_fb_line(pu * U, -fh * U, -pv * U, qu * U, -fh * U, -qv * U, 255, 200, 70, 230, 0);
            }
            if (i == 0 || i == segs)
                p_fb_line(eu * U, -fh * U, -ev * U, qu * U, -fh * U, -qv * U, 255, 200, 70, 230, 0);
            pu = qu; pv = qv;
        }
        if (pos.size() >= 9)
            p_fb_tris(pos.data(), nrm.data(), (int)pos.size() / 3, ident, 255, 196, 60, 60, 0, 1, 0, 0);
        /* hearing: how far it hears someone walk (about 5.6 m for a normal ear) */
        float hr = 5.6f * nav_ppm() * e.senseHear / 100.f;
        if (hr > 1.f) {
            float lu = eu + hr, lv = ev;
            for (int i = 1; i <= 48; ++i) {
                float a = i / 48.f * 6.2831853f;
                float qu = eu + std::cos(a) * hr, qv = ev + std::sin(a) * hr;
                p_fb_line(lu * U, -fh * U, -lv * U, qu * U, -fh * U, -qv * U, 120, 190, 255, 200, 0);
                lu = qu; lv = qv;
            }
        }
    }
}
