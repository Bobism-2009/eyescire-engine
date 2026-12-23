// =============================================================================
// Navigation: Nav Areas, paths and agents that walk them.
//
// A Nav Area (kind "nav_area") is a box. Everything solid inside it (static
// and kinematic rigidbodies, terrains, tree trunks, unbroken glass) is
// sampled on a grid of navCell cm columns. In 3D each column keeps every
// surface you can stand on (so a bridge over a floor is two levels): the top
// of something solid with at least navHeight cm free above it, no steeper
// than navSlope degrees. Neighbouring surfaces join when the step between
// them is at most navStep cm. Surfaces closer than navRadius cm to an edge
// or wall are left out, so an agent's middle can go anywhere that is left.
// In 2D (top-down) a cell is walkable when no static or kinematic body
// covers it.
//
// Paths are A* over the walkable cells (8 ways, no corner cutting), then
// pulled straight wherever a straight line stays walkable.
//
// An agent (navAgent 1 on any object) walks a path at navSpeed cm/s,
// turning at navTurn deg/s, and steers round other agents and moving
// rigidbodies. It stops within navStop cm of its goal. Goals: a point
// (engine_nav_move_to), an object it keeps following (engine_nav_follow),
// or a route of waypoints (navRoute: names, comma separated) walked as a
// loop, back and forth or once (navRouteMode), waiting navWait ms at each.
// navAuto 1 starts following navFollow, else the route, when Play starts.
//
// Dynamic rigidbody agents are steered by velocity (gravity still pulls);
// anything else is placed on the ground directly.
//
// Scene fields 192..207 (ints) and 208..209 (route, follow). Runtime state
// lives in g_navRun and g_nav and is never saved.
// =============================================================================

namespace {

struct NavSpan {
    float y = 0.f;      /* surface, scene px (y down); 2D: 0 */
    float ceil = 0.f;   /* what is overhead, scene px; -1e30 none */
    int   nb[4] = { -1, -1, -1, -1 };   /* +i, +k, -i, -k */
    float dist = 0.f;   /* cells to the nearest edge */
    int   island = -1;  /* -1 when not walkable */
    int   colIdx = 0;
    uint8_t ok = 0;
};

static const int kNavDI[4] = { 1, 0, -1, 0 };
static const int kNavDK[4] = { 0, 1, 0, -1 };

struct NavGrid {
    int areaId = 0;
    int slot = -1;
    bool flat = false;          /* 2D */
    int ni = 0, nk = 0;
    float u0 = 0.f, v0 = 0.f, cell = 1.f;
    float yTop = 0.f, yBot = 0.f;
    float radius = 0.f, height = 0.f, step = 0.f, slopeCos = 0.f;
    std::vector<int> col;       /* ni * nk + 1 starts into spans */
    std::vector<NavSpan> spans;
    unsigned long long key = 0, candKey = 0;
    int candFrames = 0;
    int walkable = 0, islands = 0, rev = 0;
    bool baked = false;
    /* A* scratch */
    std::vector<float> gcost;
    std::vector<int> parent, seen, closed;
    int stamp = 0;
};

static std::unordered_map<int, NavGrid> g_nav;   /* by area entity id */
static int g_navRevSeq = 0;
static bool g_navPlaying = false;
static float g_navLiveT = 0.f;

struct NavRun {
    int mode = 0;       /* 0 idle, 1 point, 2 follow, 3 route */
    int status = 0;     /* 0 idle, 1 moving, 2 arrived, 3 partial, 4 failed */
    float gx = 0, gy = 0, gz = 0;
    int targetId = 0;
    std::vector<float> path;    /* x, y, z per point (3D: y = feet) */
    int idx = 0;
    int areaId = 0, gridRev = -1;
    float repathT = 0.f;
    float px = 0, py = 0, pz = 0;
    int lx = 0, ly = 0, lz = 0;
    bool posInit = false;
    float vx = 0, vz = 0;
    float yaw = 0.f;
    bool yawInit = false;
    int routeIdx = 0, routeDir = 1;
    float waitT = 0.f;
    int event = 0;              /* 1 arrived, 2 failed; read once */
    float stuckT = 0.f, bestD = 1e30f;
    int stuckCount = 0;
    bool partial = false;
    float lastTx = 0, lastTy = 0, lastTz = 0;
};
static std::unordered_map<int, NavRun> g_navRun;   /* by entity id */

static float nav_ppm() {
    float ppm = g.pixelsPerMeter;
    return ppm < 1.f ? 50.f : ppm;
}
static float nav_cm(int cm) { return cm * 0.01f * nav_ppm(); }

static int nav_depth(const Entity& e) {
    int d = solid_depth(e);
    if (d < 1) d = e.w;
    return d;
}

static bool nav_is_area(const Entity& e) { return e.active && e.kind == "nav_area"; }

/* Feet (3D) or centre (2D) of an object, in the plane (u, v) plus height. */
static void nav_foot(const Entity& e, bool flat, float& u, float& h, float& v) {
    if (flat) {
        u = e.x + e.w * 0.5f;
        v = e.y + e.h * 0.5f;
        h = 0.f;
        return;
    }
    u = e.x + e.w * 0.5f;
    v = e.z + nav_depth(e) * 0.5f;
    h = (float)(e.y + e.h);
}

static bool nav_solid(const Entity& e) {
    if (!e.active) return false;
    if (e.kind == "nav_area" || e.kind == "waypoint" || e.kind == "water" || e.kind == "empty") return false;
    if (e.kind == "fog_volume" || e.kind == "light_probe_volume" || e.kind == "trail3d") return false;
    if (e.navAgent) return false;
    if (e.kind == "terrain") return terr_ok(e);
    if (e.kind == "tree" && e.treeSpecies >= 3) return false;
    if (e.hasBody) return e.bodyType != 1;
    return glass_wants_body(e);
}

/* ---- what the area depends on, as one number ---- */

static void nav_mix(unsigned long long& k, const void* d, size_t n) {
    const unsigned char* c = (const unsigned char*)d;
    for (size_t i = 0; i < n; ++i) { k ^= c[i]; k *= 1099511628211ull; }
}

static unsigned long long nav_key(const Entity& a) {
    unsigned long long k = 1469598103934665603ull;
    int head[16] = { a.x, a.y, a.z, a.w, a.h, a.depth, a.navCell, a.navRadius, a.navHeight, a.navStep,
                     a.navSlope, g.render3d ? 1 : 0, (int)(g.pixelsPerMeter * 100.f), 0, 0, 0 };
    nav_mix(k, head, sizeof(head));
    for (const Entity& e : g.entities) {
        if (!nav_solid(e)) {
            if (e.active && e.scatterOn && e.forestTrees > 0) {
                int f[6] = { e.id, e.x, e.y, e.z, e.scatterRev, e.forestTrees };
                nav_mix(k, f, sizeof(f));
            }
            continue;
        }
        int f[16] = { e.id, e.x, e.y, e.z, e.w, e.h, e.depth, e.rotX, e.rotY, e.rotDeg,
                      e.bodyType, e.hitbox, e.terrRev, e.treeSpecies, e.scatterRev, e.forestTrees };
        nav_mix(k, f, sizeof(f));
        nav_mix(k, e.kind.data(), e.kind.size());
        if (e.kind == "model") nav_mix(k, e.model.data(), e.model.size());
    }
    return k;
}

/* ---- building ---- */

struct NavIv { float lo, hi, ny; };   /* world up (U = -scene y) */

/* Line along world +Y through (X, 0, Z) against a shape in its own frame.
   o: the line's origin in the shape frame, d: world +Y in the shape frame.
   type 0 box (hx, hy, hz), 1 cylinder up local y (r, hy), 2 sphere (r).
   Gives the stretch of world Y inside, and the up part of the top's normal. */
static bool nav_line_shape(int type, float hx, float hy, float hz, float r,
                           const float o[3], const float d[3], float& t0, float& t1, float& ny) {
    const float inf = 1e30f;
    if (type == 0) {
        float h[3] = { hx, hy, hz };
        float tmin = -inf, tmax = inf;
        int ax = 1;
        for (int a = 0; a < 3; ++a) {
            if (std::fabs(d[a]) < 1e-7f) {
                if (std::fabs(o[a]) > h[a]) return false;
                continue;
            }
            float ta = (-h[a] - o[a]) / d[a], tb = (h[a] - o[a]) / d[a];
            if (ta > tb) std::swap(ta, tb);
            if (ta > tmin) tmin = ta;
            if (tb < tmax) { tmax = tb; ax = a; }
            if (tmin > tmax) return false;
        }
        t0 = tmin; t1 = tmax;
        ny = std::fabs(d[ax]);
        return true;
    }
    if (type == 1) {
        float rmin = -inf, rmax = inf;
        float qa = d[0] * d[0] + d[2] * d[2];
        float qb = 2.f * (o[0] * d[0] + o[2] * d[2]);
        float qc = o[0] * o[0] + o[2] * o[2] - r * r;
        if (qa < 1e-9f) {
            if (qc > 0.f) return false;
        } else {
            float disc = qb * qb - 4.f * qa * qc;
            if (disc < 0.f) return false;
            float s = std::sqrt(disc);
            rmin = (-qb - s) / (2.f * qa);
            rmax = (-qb + s) / (2.f * qa);
        }
        float cmin = -inf, cmax = inf;
        if (std::fabs(d[1]) < 1e-7f) {
            if (std::fabs(o[1]) > hy) return false;
        } else {
            cmin = (-hy - o[1]) / d[1];
            cmax = (hy - o[1]) / d[1];
            if (cmin > cmax) std::swap(cmin, cmax);
        }
        t0 = std::max(rmin, cmin);
        t1 = std::min(rmax, cmax);
        if (t0 > t1) return false;
        if (cmax <= rmax) ny = std::fabs(d[1]);
        else {
            float px = (o[0] + d[0] * t1) / r, pz = (o[2] + d[2] * t1) / r;
            ny = d[0] * px + d[2] * pz;
        }
        return true;
    }
    float b = o[0] * d[0] + o[1] * d[1] + o[2] * d[2];
    float c = o[0] * o[0] + o[1] * o[1] + o[2] * o[2] - r * r;
    float disc = b * b - c;
    if (disc < 0.f) return false;
    float s = std::sqrt(disc);
    t0 = -b - s; t1 = -b + s;
    float p[3] = { o[0] + d[0] * t1, o[1] + d[1] * t1, o[2] + d[2] * t1 };
    ny = (p[0] * d[0] + p[1] * d[1] + p[2] * d[2]) / std::max(r, 1e-3f);
    return true;
}

struct NavPart { int type; float hx, hy, hz, r; float off[3]; };

static void nav_add_iv(std::vector<NavIv>& c, float lo, float hi, float ny) {
    if (hi < lo) std::swap(lo, hi);
    c.push_back({ lo, hi, ny });
}

/* Rasterize one solid into the columns of G. */
static void nav_raster(NavGrid& G, std::vector<std::vector<NavIv>>& cols, const Entity& e) {
    const float c = G.cell;
    auto col_range = [&](float x0, float x1, float z0, float z1, int& i0, int& i1, int& k0, int& k1) {
        i0 = std::max(0, (int)std::floor((x0 - G.u0) / c));
        i1 = std::min(G.ni - 1, (int)std::floor((x1 - G.u0) / c));
        k0 = std::max(0, (int)std::floor((z0 - G.v0) / c));
        k1 = std::min(G.nk - 1, (int)std::floor((z1 - G.v0) / c));
    };
    if (e.kind == "terrain") {
        float d = (float)terr_depth(e);
        int i0, i1, k0, k1;
        col_range((float)e.x, (float)(e.x + e.w), (float)e.z, e.z + d, i0, i1, k0, k1);
        float du = c / std::max(1, e.w), dv = c / std::max(1.f, d);
        for (int k = k0; k <= k1; ++k)
            for (int i = i0; i <= i1; ++i) {
                float sx = G.u0 + (i + 0.5f) * c, sz = G.v0 + (k + 0.5f) * c;
                float u = (sx - e.x) / (float)e.w, v = (sz - e.z) / d;
                if (u < 0.f || u > 1.f || v < 0.f || v > 1.f) continue;
                float y = (float)(e.y + e.h) - terr_h01(e, u, v) * (float)e.h;
                float gx = (terr_h01(e, u + du, v) - terr_h01(e, u - du, v)) * e.h / (2.f * c);
                float gz = (terr_h01(e, u, v + dv) - terr_h01(e, u, v - dv)) * e.h / (2.f * c);
                float ny = 1.f / std::sqrt(1.f + gx * gx + gz * gz);
                nav_add_iv(cols[(size_t)k * G.ni + i], -(float)(e.y + e.h) - 4.f, -y, ny);
            }
        return;
    }

    int w = e.w < 4 ? 4 : e.w;
    int h = e.h < 4 ? 4 : e.h;
    int dd = solid_depth(e);
    if (dd < 4) dd = w;
    float C[3] = { e.x + w * 0.5f, -(e.y + h * 0.5f), -(e.z + dd * 0.5f) };
    float m[16];
    orient_matrix(m, e.rotX, e.rotY, e.rotDeg);
    float ax[3][3] = { { m[0], m[1], m[2] }, { m[4], m[5], m[6] }, { m[8], m[9], m[10] } };
    float dl[3] = { ax[0][1], ax[1][1], ax[2][1] };

    std::vector<NavPart> parts;
    std::vector<float> tris;   /* local up coords, 9 per triangle */
    if (e.kind == "model" && e.hitbox > 0) {
        const HitCache& hc = hitbox_cache(e);
        if (!hc.pieces.empty()) {
            for (const HitPiece& p : hc.pieces)
                parts.push_back({ 0, std::max(p.hw, 1.f), std::max(p.hh, 1.f), dd * 0.5f, 0.f, { p.cx, -p.cy, 0.f } });
        } else if (!hc.skin.empty() && e.bodyType == 0) {
            for (size_t i = 0; i + 2 < hc.skin.size() - (hc.skin.size() % 9); i += 3) {
                tris.push_back(hc.skin[i]);
                tris.push_back(-hc.skin[i + 1]);
                tris.push_back(-hc.skin[i + 2]);
            }
        }
    }
    if (parts.empty() && tris.empty()) {
        if (e.kind == "sphere") parts.push_back({ 2, 0, 0, 0, std::min(w, h) * 0.5f, { 0, 0, 0 } });
        else if (e.kind == "cylinder" || e.kind == "capsule") parts.push_back({ 1, 0, h * 0.5f, 0, w * 0.5f, { 0, 0, 0 } });
        else if (e.kind == "tree") {
            static const float kTrunk[5] = { 0.048f, 0.026f, 0.022f, 0.f, 0.f };
            float rad = std::max((float)h * kTrunk[std::clamp(e.treeSpecies, 0, 4)], 4.f);
            float hh = (float)h * 0.35f;
            parts.push_back({ 1, 0, hh, 0, rad, { 0, -(h * 0.5f - hh), 0 } });
        } else parts.push_back({ 0, w * 0.5f, h * 0.5f, dd * 0.5f, 0.f, { 0, 0, 0 } });
    }

    if (!tris.empty()) {
        /* each triangle, sampled finely: in every column it passes through,
           the height range it covers there. Walls (seen edge on from above)
           still block that way, and floors give their top. */
        const float stepS = c * 0.5f;
        std::unordered_map<int, std::pair<float, float>> span;
        for (size_t t = 0; t + 8 < tris.size(); t += 9) {
            float wv[9];
            for (int vtx = 0; vtx < 3; ++vtx)
                for (int a = 0; a < 3; ++a)
                    wv[vtx * 3 + a] = C[a] + ax[0][a] * tris[t + vtx * 3] + ax[1][a] * tris[t + vtx * 3 + 1] + ax[2][a] * tris[t + vtx * 3 + 2];
            float ux = wv[3] - wv[0], uy = wv[4] - wv[1], uz = wv[5] - wv[2];
            float vx = wv[6] - wv[0], vy = wv[7] - wv[1], vz = wv[8] - wv[2];
            float nx = uy * vz - uz * vy, nyv = uz * vx - ux * vz, nz = ux * vy - uy * vx;
            float nl = std::sqrt(nx * nx + nyv * nyv + nz * nz);
            if (nl < 1e-6f) continue;
            float ny = std::fabs(nyv) / nl;
            float le = std::max({ std::sqrt(ux * ux + uy * uy + uz * uz), std::sqrt(vx * vx + vy * vy + vz * vz),
                                  std::sqrt((wv[6] - wv[3]) * (wv[6] - wv[3]) + (wv[7] - wv[4]) * (wv[7] - wv[4]) + (wv[8] - wv[5]) * (wv[8] - wv[5])) });
            int n = std::clamp((int)std::ceil(le / stepS), 1, 1024);
            span.clear();
            for (int a = 0; a <= n; ++a)
                for (int b = 0; a + b <= n; ++b) {
                    float fa = (float)a / n, fb = (float)b / n;
                    float X = wv[0] + ux * fa + vx * fb, Y = wv[1] + uy * fa + vy * fb, Zs = -(wv[2] + uz * fa + vz * fb);
                    int i = (int)std::floor((X - G.u0) / c), k = (int)std::floor((Zs - G.v0) / c);
                    if (i < 0 || k < 0 || i >= G.ni || k >= G.nk) continue;
                    auto it = span.find(k * G.ni + i);
                    if (it == span.end()) span[k * G.ni + i] = { Y, Y };
                    else { it->second.first = std::min(it->second.first, Y); it->second.second = std::max(it->second.second, Y); }
                }
            for (auto& kv : span) {
                float lo = kv.second.first, hi = kv.second.second;
                /* a floor is a thin sheet; give it a little body */
                nav_add_iv(cols[kv.first], std::min(lo, hi - 2.f), hi, ny < 0.3f ? 0.f : ny);
            }
        }
        return;
    }

    /* world extent of the shape, for the columns it can touch */
    float ext[3] = { 0, 0, 0 };
    for (const NavPart& p : parts) {
        float hh[3] = { p.type == 0 ? p.hx : p.r, p.type == 2 ? p.r : p.hy, p.type == 0 ? p.hz : p.r };
        for (int a = 0; a < 3; ++a) {
            float o = std::fabs(ax[0][a] * p.off[0] + ax[1][a] * p.off[1] + ax[2][a] * p.off[2]);
            float s = std::fabs(ax[0][a]) * hh[0] + std::fabs(ax[1][a]) * hh[1] + std::fabs(ax[2][a]) * hh[2];
            ext[a] = std::max(ext[a], o + s);
        }
    }
    float sx = C[0], sz = -C[2];
    int i0, i1, k0, k1;
    col_range(sx - ext[0] - c * 0.5f, sx + ext[0] + c * 0.5f, sz - ext[2] - c * 0.5f, sz + ext[2] + c * 0.5f, i0, i1, k0, k1);
    /* five lines per column, so thin walls between column centres still count */
    static const float kOff[5][2] = { { 0, 0 }, { -0.45f, -0.45f }, { 0.45f, -0.45f }, { -0.45f, 0.45f }, { 0.45f, 0.45f } };
    for (int k = k0; k <= k1; ++k)
        for (int i = i0; i <= i1; ++i) {
            float lo = 1e30f, hi = -1e30f, ny = 0.f;
            float sTop[5], sNy[5];
            bool any = false;
            for (int sIdx = 0; sIdx < 5; ++sIdx) {
                sTop[sIdx] = -1e30f; sNy[sIdx] = 0.f;
                float X = G.u0 + (i + 0.5f + kOff[sIdx][0]) * c;
                float Zs = G.v0 + (k + 0.5f + kOff[sIdx][1]) * c;
                float P[3] = { X - C[0], -C[1], -Zs - C[2] };
                for (const NavPart& p : parts) {
                    float o[3];
                    for (int a = 0; a < 3; ++a) o[a] = ax[a][0] * P[0] + ax[a][1] * P[1] + ax[a][2] * P[2] - p.off[a];
                    float t0, t1, n;
                    if (!nav_line_shape(p.type, p.hx, p.hy, p.hz, p.r, o, dl, t0, t1, n)) continue;
                    any = true;
                    lo = std::min(lo, t0);
                    hi = std::max(hi, t1);
                    if (t1 > sTop[sIdx]) { sTop[sIdx] = t1; sNy[sIdx] = n; }
                }
            }
            if (!any) continue;
            /* the flattest face near the top: a sample that clips a box's
               end face must not make a ramp's or floor's edge "too steep" */
            for (int sIdx = 0; sIdx < 5; ++sIdx)
                if (sTop[sIdx] >= hi - G.step * 0.5f) ny = std::max(ny, sNy[sIdx]);
            nav_add_iv(cols[(size_t)k * G.ni + i], lo, hi, ny);
        }
}

/* 2D: cells a static or kinematic body covers. */
static void nav_raster_flat(NavGrid& G, std::vector<uint8_t>& blocked, const Entity& e) {
    const float c = G.cell;
    int w = e.w < 4 ? 4 : e.w, h = e.h < 4 ? 4 : e.h;
    float cx = e.x + w * 0.5f, cy = e.y + h * 0.5f;
    bool circle = e.kind == "sphere";
    float rad = std::min(w, h) * 0.5f;
    float a = e.rotDeg * 0.017453292f, ca = std::cos(a), sa = std::sin(a);
    float ex = circle ? rad : std::fabs(ca) * w * 0.5f + std::fabs(sa) * h * 0.5f;
    float ey = circle ? rad : std::fabs(sa) * w * 0.5f + std::fabs(ca) * h * 0.5f;
    int i0 = std::max(0, (int)std::floor((cx - ex - G.u0) / c));
    int i1 = std::min(G.ni - 1, (int)std::floor((cx + ex - G.u0) / c));
    int k0 = std::max(0, (int)std::floor((cy - ey - G.v0) / c));
    int k1 = std::min(G.nk - 1, (int)std::floor((cy + ey - G.v0) / c));
    static const float kOff[5][2] = { { 0, 0 }, { -0.45f, -0.45f }, { 0.45f, -0.45f }, { -0.45f, 0.45f }, { 0.45f, 0.45f } };
    for (int k = k0; k <= k1; ++k)
        for (int i = i0; i <= i1; ++i) {
            for (int s = 0; s < 5; ++s) {
                float dx = G.u0 + (i + 0.5f + kOff[s][0]) * c - cx, dy = G.v0 + (k + 0.5f + kOff[s][1]) * c - cy;
                bool in;
                if (circle) in = dx * dx + dy * dy <= rad * rad;
                else {
                    float lx = dx * ca + dy * sa, ly = -dx * sa + dy * ca;
                    in = std::fabs(lx) <= w * 0.5f && std::fabs(ly) <= h * 0.5f;
                }
                if (in) { blocked[(size_t)k * G.ni + i] = 1; break; }
            }
        }
}

static void nav_bake(NavGrid& G, const Entity& a) {
    G.flat = !g.render3d;
    G.slot = -1;
    for (int s = 0; s < (int)g.entities.size(); ++s)
        if (g.entities[s].active && g.entities[s].id == a.id) G.slot = s;
    float aw = (float)std::max(a.w, 1);
    float ad = G.flat ? (float)std::max(a.h, 1) : (float)std::max(a.depth > 0 ? a.depth : a.w, 1);
    float cell = std::max(nav_cm(a.navCell), 2.f);
    while ((aw / cell) * (ad / cell) > 512.f * 512.f) cell *= 1.25f;
    G.cell = cell;
    G.ni = std::max(1, (int)std::ceil(aw / cell));
    G.nk = std::max(1, (int)std::ceil(ad / cell));
    G.u0 = (float)a.x;
    G.v0 = G.flat ? (float)a.y : (float)a.z;
    G.yTop = (float)a.y;
    G.yBot = (float)(a.y + a.h);
    G.radius = nav_cm(a.navRadius);
    G.height = nav_cm(a.navHeight);
    G.step = nav_cm(a.navStep);
    G.slopeCos = std::cos(std::clamp(a.navSlope, 0, 89) * 0.017453292f);
    const int ncol = G.ni * G.nk;
    G.col.assign((size_t)ncol + 1, 0);
    G.spans.clear();

    if (G.flat) {
        std::vector<uint8_t> blocked((size_t)ncol, 0);
        for (const Entity& e : g.entities)
            if (nav_solid(e) && e.kind != "terrain") nav_raster_flat(G, blocked, e);
        for (int c = 0; c < ncol; ++c) {
            G.col[c] = (int)G.spans.size();
            if (blocked[c]) continue;
            NavSpan sp;
            sp.y = 0.f;
            sp.ceil = -1e30f;
            sp.colIdx = c;
            G.spans.push_back(sp);
        }
        G.col[ncol] = (int)G.spans.size();
    } else {
        std::vector<std::vector<NavIv>> cols((size_t)ncol);
        float bx0 = G.u0, bx1 = G.u0 + aw, bz0 = G.v0, bz1 = G.v0 + ad;
        for (const Entity& e : g.entities) {
            if (!nav_solid(e)) continue;
            /* quick reject: nothing of it near the area */
            float r = (float)std::max({ e.w, e.h, nav_depth(e) }) * 1.8f;
            float ex = e.x + e.w * 0.5f, ez = e.z + nav_depth(e) * 0.5f;
            if (e.kind == "terrain") { r = 0; ex = 0; ez = 0; }
            else if (ex + r < bx0 || ex - r > bx1 || ez + r < bz0 || ez - r > bz1) continue;
            nav_raster(G, cols, e);
        }
        std::vector<float> tr;
        eyescire_forest_trunks(tr);
        for (size_t t = 0; t + 4 < tr.size(); t += 5) {
            float cx = tr[t], cy = tr[t + 1], cz = tr[t + 2], rad = tr[t + 3], hh = tr[t + 4];
            float rr = rad + cell * 0.45f;
            int i0 = std::max(0, (int)std::floor((cx - rr - G.u0) / cell)), i1 = std::min(G.ni - 1, (int)std::floor((cx + rr - G.u0) / cell));
            int k0 = std::max(0, (int)std::floor((cz - rr - G.v0) / cell)), k1 = std::min(G.nk - 1, (int)std::floor((cz + rr - G.v0) / cell));
            for (int k = k0; k <= k1; ++k)
                for (int i = i0; i <= i1; ++i) {
                    float dx = G.u0 + (i + 0.5f) * cell - cx, dz = G.v0 + (k + 0.5f) * cell - cz;
                    if (dx * dx + dz * dz > rr * rr) continue;
                    nav_add_iv(cols[(size_t)k * G.ni + i], -(cy + hh), -(cy - hh), 1.f);
                }
        }
        float topU = -G.yTop, botU = -G.yBot;
        for (int c = 0; c < ncol; ++c) {
            G.col[c] = (int)G.spans.size();
            auto& v = cols[c];
            if (v.empty()) continue;
            std::sort(v.begin(), v.end(), [](const NavIv& p, const NavIv& q) { return p.lo < q.lo; });
            std::vector<NavIv> mg;
            for (const NavIv& iv : v) {
                if (!mg.empty() && iv.lo <= mg.back().hi + 0.5f) {
                    if (iv.hi > mg.back().hi) {
                        /* a small lip (a ramp's end resting on a floor) keeps the flatter face */
                        float ny2 = iv.hi - mg.back().hi < G.step * 0.5f ? std::max(iv.ny, mg.back().ny) : iv.ny;
                        mg.back().hi = iv.hi;
                        mg.back().ny = ny2;
                    } else if (mg.back().hi - iv.hi < G.step * 0.5f) mg.back().ny = std::max(mg.back().ny, iv.ny);
                } else mg.push_back(iv);
            }
            for (size_t k = 0; k < mg.size(); ++k) {
                float top = mg[k].hi;
                if (top < botU - G.step || top > topU) continue;
                float ceilU = k + 1 < mg.size() ? mg[k + 1].lo : 1e30f;
                if (ceilU - top < G.height) continue;
                if (mg[k].ny < G.slopeCos - 1e-4f) continue;
                NavSpan sp;
                sp.y = -top;
                sp.ceil = ceilU > 1e29f ? -1e30f : -ceilU;
                sp.colIdx = c;
                G.spans.push_back(sp);
            }
        }
        G.col[ncol] = (int)G.spans.size();
    }

    /* links */
    for (int s = 0; s < (int)G.spans.size(); ++s) {
        NavSpan& A = G.spans[s];
        int i = A.colIdx % G.ni, k = A.colIdx / G.ni;
        for (int d = 0; d < 4; ++d) {
            int ni = i + kNavDI[d], nk = k + kNavDK[d];
            A.nb[d] = -1;
            if (ni < 0 || nk < 0 || ni >= G.ni || nk >= G.nk) continue;
            int c = nk * G.ni + ni;
            float best = 1e30f;
            for (int b = G.col[c]; b < G.col[c + 1]; ++b) {
                const NavSpan& B = G.spans[b];
                float dy = std::fabs(A.y - B.y);
                if (!G.flat) {
                    if (dy > G.step) continue;
                    float gap = std::min(A.y, B.y) - std::max(A.ceil, B.ceil);
                    if (gap < G.height) continue;
                }
                if (dy < best) { best = dy; A.nb[d] = b; }
            }
        }
    }

    /* keep away from edges by the agent radius */
    const int ns = (int)G.spans.size();
    std::priority_queue<std::pair<float, int>, std::vector<std::pair<float, int>>, std::greater<std::pair<float, int>>> pq;
    for (int s = 0; s < ns; ++s) {
        NavSpan& A = G.spans[s];
        bool edge = false;
        for (int d = 0; d < 4; ++d) if (A.nb[d] < 0) edge = true;
        A.dist = edge ? 0.f : 1e30f;
        if (edge) pq.push({ 0.f, s });
    }
    while (!pq.empty()) {
        auto [dcur, s] = pq.top();
        pq.pop();
        if (dcur > G.spans[s].dist) continue;
        for (int d = 0; d < 4; ++d) {
            int b = G.spans[s].nb[d];
            if (b < 0) continue;
            if (dcur + 1.f < G.spans[b].dist) { G.spans[b].dist = dcur + 1.f; pq.push({ dcur + 1.f, b }); }
            int c2 = G.spans[b].nb[(d + 1) & 3];
            if (c2 >= 0 && dcur + 1.4142f < G.spans[c2].dist) { G.spans[c2].dist = dcur + 1.4142f; pq.push({ dcur + 1.4142f, c2 }); }
        }
    }
    float need = std::max(0.f, G.radius / G.cell - 0.5f);
    G.walkable = 0;
    for (NavSpan& A : G.spans) {
        A.ok = A.dist + 1e-3f >= need ? 1 : 0;
        A.island = -1;
        if (A.ok) ++G.walkable;
    }
    /* islands: walkable pieces that join up */
    G.islands = 0;
    std::vector<int> stack;
    for (int s = 0; s < ns; ++s) {
        if (!G.spans[s].ok || G.spans[s].island >= 0) continue;
        int id = G.islands++;
        stack.clear();
        stack.push_back(s);
        G.spans[s].island = id;
        while (!stack.empty()) {
            int t = stack.back();
            stack.pop_back();
            for (int d = 0; d < 4; ++d) {
                int b = G.spans[t].nb[d];
                if (b >= 0 && G.spans[b].ok && G.spans[b].island < 0) { G.spans[b].island = id; stack.push_back(b); }
            }
        }
    }
    G.gcost.assign(ns, 0.f);
    G.parent.assign(ns, -1);
    G.seen.assign(ns, 0);
    G.closed.assign(ns, 0);
    G.stamp = 0;
    G.baked = true;
    G.rev = ++g_navRevSeq;
}

/* The area's grid, baked if anything it depends on changed. In the editor a
   change must hold for a few frames first, so dragging a wall stays smooth. */
static NavGrid* nav_grid_for(int areaSlot, bool now) {
    if (!active_slot(areaSlot) || !nav_is_area(g.entities[areaSlot])) return nullptr;
    const Entity& a = g.entities[areaSlot];
    NavGrid& G = g_nav[a.id];
    G.areaId = a.id;
    G.slot = areaSlot;
    if (g_navPlaying && G.baked && !a.navLive) return &G;
    unsigned long long k = nav_key(a);
    if (G.baked && k == G.key) { G.candFrames = 0; return &G; }
    if (!G.baked || now) {
        nav_bake(G, a);
        G.key = k;
        return &G;
    }
    if (k != G.candKey) { G.candKey = k; G.candFrames = 0; }
    if (++G.candFrames >= 12) { nav_bake(G, a); G.key = k; G.candFrames = 0; }
    return &G;
}

/* ---- queries ---- */

static int nav_col_of(const NavGrid& G, float u, float v) {
    int i = (int)std::floor((u - G.u0) / G.cell), k = (int)std::floor((v - G.v0) / G.cell);
    if (i < 0 || k < 0 || i >= G.ni || k >= G.nk) return -1;
    return k * G.ni + i;
}
static float nav_cu(const NavGrid& G, int s) { return G.u0 + (G.spans[s].colIdx % G.ni + 0.5f) * G.cell; }
static float nav_cv(const NavGrid& G, int s) { return G.v0 + (G.spans[s].colIdx / G.ni + 0.5f) * G.cell; }

/* Walkable surface in the column under (u, v) nearest height h, within reach. */
static int nav_span_at(const NavGrid& G, float u, float h, float v, float reach) {
    int c = nav_col_of(G, u, v);
    if (c < 0) return -1;
    int best = -1;
    float bd = 1e30f;
    for (int s = G.col[c]; s < G.col[c + 1]; ++s) {
        if (!G.spans[s].ok) continue;
        float d = G.flat ? 0.f : std::fabs(G.spans[s].y - h);
        if (d <= reach && d < bd) { bd = d; best = s; }
    }
    return best;
}

/* Nearest walkable surface to a point, searching outward up to maxR px.
   island >= 0 keeps to that island. */
static int nav_nearest(const NavGrid& G, float u, float h, float v, float maxR, int island) {
    int ci = (int)std::floor((u - G.u0) / G.cell), ck = (int)std::floor((v - G.v0) / G.cell);
    int rings = (int)std::ceil(maxR / G.cell) + 1;
    int best = -1;
    float bd = 1e30f;
    for (int r = 0; r <= rings; ++r) {
        if (best >= 0 && (r - 1) * G.cell > std::sqrt(bd)) break;
        for (int k = ck - r; k <= ck + r; ++k)
            for (int i = ci - r; i <= ci + r; ++i) {
                if (std::max(std::abs(i - ci), std::abs(k - ck)) != r) continue;
                if (i < 0 || k < 0 || i >= G.ni || k >= G.nk) continue;
                int c = k * G.ni + i;
                for (int s = G.col[c]; s < G.col[c + 1]; ++s) {
                    const NavSpan& S = G.spans[s];
                    if (!S.ok || (island >= 0 && S.island != island)) continue;
                    float du = nav_cu(G, s) - u, dv = nav_cv(G, s) - v, dh = G.flat ? 0.f : (S.y - h);
                    float d = du * du + dv * dv + dh * dh * 4.f;
                    if (d < bd) { bd = d; best = s; }
                }
            }
    }
    return best;
}

/* Can you walk in a straight line from (au, av) on span sa to (bu, bv) on sb? */
static bool nav_los(const NavGrid& G, int sa, float au, float av, int sb, float bu, float bv) {
    float fu = (au - G.u0) / G.cell, fv = (av - G.v0) / G.cell;
    float tu = (bu - G.u0) / G.cell, tv = (bv - G.v0) / G.cell;
    int i = (int)std::floor(fu), k = (int)std::floor(fv);
    int ei = (int)std::floor(tu), ek = (int)std::floor(tv);
    float du = tu - fu, dv = tv - fv;
    int si = du > 0 ? 1 : -1, sk = dv > 0 ? 1 : -1;
    float tdu = std::fabs(du) > 1e-9f ? std::fabs(1.f / du) : 1e30f;
    float tdv = std::fabs(dv) > 1e-9f ? std::fabs(1.f / dv) : 1e30f;
    float tmu = std::fabs(du) > 1e-9f ? ((si > 0 ? (i + 1 - fu) : (fu - i)) * tdu) : 1e30f;
    float tmv = std::fabs(dv) > 1e-9f ? ((sk > 0 ? (k + 1 - fv) : (fv - k)) * tdv) : 1e30f;
    int cur = sa;
    int guard = std::abs(ei - i) + std::abs(ek - k) + 2;
    while ((i != ei || k != ek) && guard-- > 0) {
        int d;
        if (tmu < tmv) { tmu += tdu; i += si; d = si > 0 ? 0 : 2; }
        else { tmv += tdv; k += sk; d = sk > 0 ? 1 : 3; }
        int nb = G.spans[cur].nb[d];
        if (nb < 0 || !G.spans[nb].ok) return false;
        cur = nb;
    }
    return cur == sb;
}

/* A* from span s to span t; out gets spans from s to t. */
static bool nav_astar(NavGrid& G, int s, int t, std::vector<int>& out) {
    out.clear();
    if (s < 0 || t < 0) return false;
    if (s == t) { out.push_back(s); return true; }
    if (++G.stamp == 0x7fffffff) { std::fill(G.seen.begin(), G.seen.end(), 0); std::fill(G.closed.begin(), G.closed.end(), 0); G.stamp = 1; }
    const int st = G.stamp;
    const float c = G.cell;
    float tu = nav_cu(G, t), tv = nav_cv(G, t);
    auto heur = [&](int n) {
        float dx = std::fabs(nav_cu(G, n) - tu), dz = std::fabs(nav_cv(G, n) - tv);
        return std::max(dx, dz) + 0.4142f * std::min(dx, dz);
    };
    std::priority_queue<std::pair<float, int>, std::vector<std::pair<float, int>>, std::greater<std::pair<float, int>>> open;
    G.seen[s] = st;
    G.gcost[s] = 0.f;
    G.parent[s] = -1;
    open.push({ heur(s), s });
    auto relax = [&](int from, int to, float step) {
        if (to < 0 || !G.spans[to].ok || G.closed[to] == st) return;
        float dy = G.flat ? 0.f : (G.spans[to].y - G.spans[from].y);
        /* a little extra for walking near walls keeps paths off them */
        float wall = G.spans[to].dist < 2.f ? 0.15f * c : 0.f;
        float ng = G.gcost[from] + std::sqrt(step * step + dy * dy) + wall;
        if (G.seen[to] != st || ng < G.gcost[to]) {
            G.seen[to] = st;
            G.gcost[to] = ng;
            G.parent[to] = from;
            open.push({ ng + heur(to), to });
        }
    };
    bool found = false;
    while (!open.empty()) {
        int n = open.top().second;
        open.pop();
        if (G.closed[n] == st) continue;
        G.closed[n] = st;
        if (n == t) { found = true; break; }
        const NavSpan& N = G.spans[n];
        for (int d = 0; d < 4; ++d) {
            relax(n, N.nb[d], c);
            int a1 = N.nb[d], a2 = N.nb[(d + 1) & 3];
            if (a1 < 0 || a2 < 0 || !G.spans[a1].ok || !G.spans[a2].ok) continue;
            int b1 = G.spans[a1].nb[(d + 1) & 3], b2 = G.spans[a2].nb[d];
            if (b1 >= 0 && b1 == b2) relax(n, b1, c * 1.41421f);
        }
    }
    if (!found) return false;
    for (int n = t; n >= 0; n = G.parent[n]) out.push_back(n);
    std::reverse(out.begin(), out.end());
    return true;
}

/* Full path between two points: (u, h, v) triples, the plane position and
   the height (3D: x, feet y, z; 2D: x, 0, y). partial is set when the goal could not be reached and the path
   ends at the nearest reachable place instead. */
static bool nav_path(NavGrid& G, float su, float sh, float sv, float tu, float th, float tv,
                     std::vector<float>& pts, bool& partial) {
    pts.clear();
    partial = false;
    float reach = G.step + G.cell * 2.f + G.height * 0.25f;
    int s = nav_span_at(G, su, sh, sv, reach);
    if (s < 0) s = nav_nearest(G, su, sh, sv, G.radius * 2.f + G.cell * 3.f, -1);
    if (s < 0) return false;
    int t = nav_span_at(G, tu, th, tv, reach);
    if (t < 0 || G.spans[t].island != G.spans[s].island) {
        int t2 = nav_nearest(G, tu, th, tv, G.radius * 2.f + G.cell * 3.f, G.spans[s].island);
        if (t2 < 0) t2 = nav_nearest(G, tu, th, tv, 1e6f, G.spans[s].island);
        if (t2 < 0) return false;
        float du = nav_cu(G, t2) - tu, dv = nav_cv(G, t2) - tv;
        if (t < 0 && du * du + dv * dv <= (G.radius + G.cell) * (G.radius + G.cell)) {
            /* only pushed off by the edge margin: not partial */
        } else partial = true;
        t = t2;
        tu = nav_cu(G, t); tv = nav_cv(G, t);
    }
    std::vector<int> ids;
    if (!nav_astar(G, s, t, ids)) return false;
    /* points: start, cell centres, goal */
    struct P { float u, v; int s; };
    std::vector<P> raw;
    raw.push_back({ su, sv, s });
    for (size_t i = 1; i + 1 < ids.size(); ++i) raw.push_back({ nav_cu(G, ids[i]), nav_cv(G, ids[i]), ids[i] });
    if (nav_col_of(G, tu, tv) != G.spans[t].colIdx) { tu = nav_cu(G, t); tv = nav_cv(G, t); }
    raw.push_back({ tu, tv, t });
    if (nav_col_of(G, su, sv) != G.spans[s].colIdx) { raw[0].u = nav_cu(G, s); raw[0].v = nav_cv(G, s); }
    /* pull straight */
    std::vector<P> out;
    out.push_back(raw[0]);
    size_t a = 0;
    while (a + 1 < raw.size()) {
        size_t b = a + 1;
        for (size_t j = a + 2; j < raw.size(); ++j) {
            if (nav_los(G, raw[a].s, raw[a].u, raw[a].v, raw[j].s, raw[j].u, raw[j].v)) b = j;
            else if (j > b + 12) break;
        }
        out.push_back(raw[b]);
        a = b;
    }
    for (const P& p : out) {
        pts.push_back(p.u);
        pts.push_back(G.flat ? 0.f : G.spans[p.s].y);
        pts.push_back(p.v);
    }
    return true;
}

/* Ground height under (u, v) near h, smoothed between cells. */
static bool nav_ground(const NavGrid& G, float u, float h, float v, float& y) {
    int s = nav_span_at(G, u, h, v, G.step * 1.5f + G.cell);
    if (s < 0) return false;
    if (G.flat) { y = 0.f; return true; }
    float fu = (u - G.u0) / G.cell - (G.spans[s].colIdx % G.ni) - 0.5f;
    float fv = (v - G.v0) / G.cell - (G.spans[s].colIdx / G.ni) - 0.5f;
    int du = fu >= 0 ? 0 : 2, dv = fv >= 0 ? 1 : 3;
    float wu = std::fabs(fu), wv = std::fabs(fv);
    float y00 = G.spans[s].y;
    int su = G.spans[s].nb[du], sv = G.spans[s].nb[dv];
    float y10 = su >= 0 ? G.spans[su].y : y00;
    float y01 = sv >= 0 ? G.spans[sv].y : y00;
    int suv = su >= 0 ? G.spans[su].nb[dv] : (sv >= 0 ? G.spans[sv].nb[du] : -1);
    float y11 = suv >= 0 ? G.spans[suv].y : (y10 + y01) * 0.5f;
    y = (y00 * (1 - wu) + y10 * wu) * (1 - wv) + (y01 * (1 - wu) + y11 * wu) * wv;
    return true;
}

/* The area an object stands in (smallest box that holds it), or -1. */
static int nav_area_for(float u, float h, float v, bool flat) {
    int best = -1;
    float bestA = 1e30f;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& a = g.entities[s];
        if (!nav_is_area(a)) continue;
        float ad = flat ? (float)a.h : (float)(a.depth > 0 ? a.depth : a.w);
        float av0 = flat ? (float)a.y : (float)a.z;
        if (u < a.x || u > a.x + a.w || v < av0 || v > av0 + ad) continue;
        if (!flat) {
            float slack = nav_cm(a.navStep) + nav_cm(a.navHeight) * 0.5f;
            if (h < a.y - slack || h > a.y + a.h + slack) continue;
        }
        float area = (float)a.w * ad;
        if (area < bestA) { bestA = area; best = s; }
    }
    return best;
}

static int nav_slot_by_id(int id) {
    if (id <= 0) return -1;
    for (int s = 0; s < (int)g.entities.size(); ++s)
        if (g.entities[s].active && g.entities[s].id == id) return s;
    return -1;
}

static int nav_slot_by_name(const std::string& n) {
    if (n.empty()) return -1;
    for (int s = 0; s < (int)g.entities.size(); ++s)
        if (g.entities[s].active && g.entities[s].name == n) return s;
    return -1;
}

static std::vector<std::string> nav_route_names(const std::string& r) {
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&]() {
        size_t a = cur.find_first_not_of(" \t"), b = cur.find_last_not_of(" \t");
        if (a != std::string::npos) out.push_back(cur.substr(a, b - a + 1));
        cur.clear();
    };
    for (char ch : r) {
        if (ch == ',' || ch == ';' || ch == '\n') flush();
        else cur += ch;
    }
    flush();
    return out;
}

/* ---- agents ---- */

static NavRun& nav_run(const Entity& e) { return g_navRun[e.id]; }

static void nav_sync_pos(const Entity& e, NavRun& r, bool flat) {
    if (r.posInit && e.x == r.lx && e.y == r.ly && e.z == r.lz && !(e.hasBody && e.bodyType == 1)) return;
    nav_foot(e, flat, r.px, r.py, r.pz);
    r.lx = e.x; r.ly = e.y; r.lz = e.z;
    r.posInit = true;
}

static void nav_place(int slot, NavRun& r, bool flat) {
    Entity& e = g.entities[slot];
    int nx = (int)std::lround(r.px - e.w * 0.5f), ny, nz = e.z;
    if (flat) ny = (int)std::lround(r.pz - e.h * 0.5f);
    else {
        ny = (int)std::lround(r.py - e.h);
        nz = (int)std::lround(r.pz - nav_depth(e) * 0.5f);
    }
    int dx = nx - e.x, dy = ny - e.y, dz = nz - e.z;
    if (dx || dy || dz) {
        e.x = nx; e.y = ny; e.z = nz;
        if (dx || dy) entity_propagate_delta(slot, dx, dy);
        if (dz) entity_propagate_dz(slot, dz);
        if (e.hasBody) {
            if (jolt_active() && jolt_has(e) && e.bodyType == 2) {
                float w = (float)(e.w < 4 ? 4 : e.w), h = (float)(e.h < 4 ? 4 : e.h);
                int d = solid_depth(e);
                if (d < 4) d = (int)w;
                g_jolt.system->GetBodyInterface().MoveKinematic(jolt_id(e),
                    scene_to_jolt(e.x + w * 0.5f, e.y + h * 0.5f, e.z + d * 0.5f, nav_ppm()),
                    scene_orient_to_jolt(e.rotX, e.rotY, e.rotDeg), 1.f / 60.f);
            } else physics_apply_entity(e);
        }
    }
    r.lx = e.x; r.ly = e.y; r.lz = e.z;
}

static void nav_event(NavRun& r, int ev) { r.event = ev; }

static void nav_reset_motion(NavRun& r) {
    r.path.clear();
    r.idx = 0;
    r.stuckT = 0.f;
    r.bestD = 1e30f;
    r.stuckCount = 0;
    r.repathT = 0.f;
    r.gridRev = -1;
}

/* Where the goal is now (a follow target moves). */
static bool nav_goal_now(const NavRun& r, bool flat, float& u, float& h, float& v) {
    if (r.mode == 2) {
        int t = nav_slot_by_id(r.targetId);
        if (t < 0) return false;
        nav_foot(g.entities[t], flat, u, h, v);
        if (g.entities[t].w <= 0 && !flat) h = (float)g.entities[t].y;
        return true;
    }
    u = r.gx; h = r.gy; v = r.gz;
    return true;
}

static void nav_route_goal(const Entity& e, NavRun& r, bool flat) {
    std::vector<std::string> names = nav_route_names(e.navRoute);
    if (names.empty()) { r.mode = 0; r.status = 4; nav_event(r, 2); return; }
    if (r.routeIdx < 0 || r.routeIdx >= (int)names.size()) r.routeIdx = 0;
    int wp = nav_slot_by_name(names[r.routeIdx]);
    if (wp < 0) { r.mode = 0; r.status = 4; nav_event(r, 2); return; }
    const Entity& w = g.entities[wp];
    if (flat) { r.gx = w.x + w.w * 0.5f; r.gy = 0.f; r.gz = w.y + w.h * 0.5f; }
    else {
        r.gx = w.x + w.w * 0.5f;
        r.gz = w.z + nav_depth(w) * 0.5f;
        r.gy = w.w <= 0 ? (float)w.y : (float)(w.y + w.h);
    }
    nav_reset_motion(r);
    r.status = 1;
}

static void nav_route_next(const Entity& e, NavRun& r, bool flat) {
    int n = (int)nav_route_names(e.navRoute).size();
    if (n <= 0) { r.mode = 0; return; }
    if (e.navRouteMode == 2) {
        if (r.routeIdx + 1 >= n) { r.mode = 0; r.status = 2; return; }
        r.routeIdx++;
    } else if (e.navRouteMode == 1) {
        if (n == 1) r.routeIdx = 0;
        else {
            if (r.routeIdx + r.routeDir >= n || r.routeIdx + r.routeDir < 0) r.routeDir = -r.routeDir;
            r.routeIdx += r.routeDir;
        }
    } else r.routeIdx = (r.routeIdx + 1) % n;
    nav_route_goal(e, r, flat);
}

struct NavNb { float u, v, vx, vz, r; bool agent; };

static void nav_agent_step(int slot, float dt, const std::vector<NavNb>& nbs, const std::vector<int>& nbSlot) {
    Entity& e = g.entities[slot];
    const bool flat = !g.render3d;
    NavRun& r = nav_run(e);
    nav_sync_pos(e, r, flat);
    if (!r.yawInit) { r.yaw = flat ? (float)e.rotDeg : (float)e.rotY; r.yawInit = true; }
    const bool dyn = e.hasBody && e.bodyType == 1 && ((jolt_active() && jolt_has(e)) || e.body);
    auto halt = [&]() {
        r.vx = r.vz = 0.f;
        if (dyn) {
            if (jolt_active()) {
                float vx, vy, vz;
                jolt_get_velocity(e, vx, vy, vz);
                jolt_set_velocity(e, 0.f, vy, 0.f);
            } else if (e.body) {
                b2Vec2 v = e.body->GetLinearVelocity();
                e.body->SetLinearVelocity(b2Vec2(0.f, flat && g.gravityY != 0.f ? v.y : 0.f));
            }
        }
    };
    if (r.mode == 0) { if (r.status == 1) r.status = 0; halt(); return; }
    if (r.waitT > 0.f) {
        r.waitT -= dt;
        halt();
        if (r.waitT <= 0.f && r.mode == 3) nav_route_next(e, r, flat);
        return;
    }

    float gu, gh, gv;
    if (!nav_goal_now(r, flat, gu, gh, gv)) { r.mode = 0; r.status = 4; nav_event(r, 2); halt(); return; }
    int areaSlot = nav_area_for(r.px, r.py, r.pz, flat);
    NavGrid* G = areaSlot >= 0 ? nav_grid_for(areaSlot, true) : nullptr;
    if (!G || !G->baked) { r.status = 4; nav_event(r, 2); r.mode = 0; halt(); return; }

    float stopD = std::max(nav_cm(e.navStop), G->cell * 0.5f);
    float du = gu - r.px, dv = gv - r.pz;
    float distGoal = std::sqrt(du * du + dv * dv);
    bool vertOk = flat || std::fabs(gh - r.py) <= G->height;

    /* follow: wait at the stop distance, move on when it walks away */
    if (r.mode == 2) {
        if (r.status == 2) {
            if (distGoal <= stopD + std::max(G->cell, nav_cm(30)) && vertOk) { halt(); goto face; }
            r.status = 1;
            nav_reset_motion(r);
        }
        float mdu = gu - r.lastTx, mdv = gv - r.lastTz;
        r.repathT -= dt;
        if (!r.path.empty() && r.repathT <= 0.f && mdu * mdu + mdv * mdv > G->cell * G->cell * 4.f) r.path.clear();
    }
    if (distGoal <= stopD && vertOk) {
        halt();
        if (r.mode == 3) {
            r.status = 2;
            nav_event(r, 1);
            r.waitT = e.navWait / 1000.f;
            if (r.waitT <= 0.f) nav_route_next(e, r, flat);
            else r.waitT = std::max(r.waitT, 1e-3f);
        } else if (r.mode == 2) {
            r.status = 2;
            nav_event(r, 1);
            nav_reset_motion(r);
        } else {
            r.status = 2;
            r.mode = 0;
            nav_event(r, 1);
            nav_reset_motion(r);
        }
        goto face;
    }
    if (r.gridRev != G->rev && !r.path.empty()) r.path.clear();
    if (r.path.empty()) {
        if (r.repathT > 0.f && r.mode != 2) { r.repathT -= dt; halt(); return; }
        bool partial = false;
        if (!nav_path(*G, r.px, r.py, r.pz, gu, gh, gv, r.path, partial)) {
            r.status = 4;
            r.mode = 0;
            nav_event(r, 2);
            halt();
            return;
        }
        r.partial = partial;
        r.idx = 1;
        r.gridRev = G->rev;
        r.areaId = G->areaId;
        r.lastTx = gu; r.lastTy = gh; r.lastTz = gv;
        r.repathT = 0.3f;
        r.status = partial ? 3 : 1;
    }
    {
        int np = (int)r.path.size() / 3;
        auto pu = [&](int i) { return r.path[i * 3]; };
        auto pv = [&](int i) { return r.path[i * 3 + 2]; };
        /* corners: move on once close */
        while (r.idx < np - 1) {
            float cu = pu(r.idx) - r.px, cv = pv(r.idx) - r.pz;
            if (cu * cu + cv * cv > G->cell * G->cell * 0.8f) break;
            r.idx++;
        }
        if (r.idx >= np) r.idx = np - 1;
        float tu = pu(r.idx), tv = pv(r.idx);
        bool last = r.idx == np - 1;
        if (last && !r.partial) { tu = gu; tv = gv; }
        float ddu = tu - r.px, ddv = tv - r.pz;
        float dl = std::sqrt(ddu * ddu + ddv * ddv);
        /* partial path ended: as near as it gets */
        if (last && r.partial && dl < G->cell * 0.6f) {
            halt();
            if (r.mode == 3) { r.status = 3; nav_event(r, 2); r.waitT = std::max(e.navWait / 1000.f, 1e-3f); }
            else if (r.mode == 2) { r.status = 3; }
            else { r.status = 3; r.mode = 0; nav_event(r, 2); }
            goto face;
        }
        float speed = nav_cm(e.navSpeed);
        float remain = dl;
        for (int i = r.idx; i + 1 < np; ++i) {
            float a = pu(i + 1) - pu(i), b = pv(i + 1) - pv(i);
            remain += std::sqrt(a * a + b * b);
        }
        if (last || r.idx + 1 >= np) remain = std::max(0.f, (r.partial ? dl : distGoal) - stopD * 0.5f);
        float want = std::min(speed, std::sqrt(2.f * speed * 3.f * std::max(remain, 0.f)) + speed * 0.05f);
        float pvx = dl > 1e-3f ? ddu / dl * want : 0.f, pvz = dl > 1e-3f ? ddv / dl * want : 0.f;

        /* steer round others: try velocities near the wanted one, keep the
           one that stays clear longest without straying far from it */
        float bvx = pvx, bvz = pvz;
        float myR = std::max({ e.w * 0.5f, (flat ? e.h : nav_depth(e)) * 0.5f, G->radius * 0.6f });
        auto on_mesh = [&](float vx, float vz) {
            float t = 0.25f;
            float qu = r.px + vx * t, qv = r.pz + vz * t;
            return nav_span_at(*G, qu, r.py, qv, G->step * 1.5f + G->cell) >= 0;
        };
        if (e.navAvoid && !nbs.empty() && want > 1e-3f) {
            static const float kAng[] = { 0.f, 15.f, -15.f, 30.f, -30.f, 50.f, -50.f, 75.f, -75.f, 105.f, -105.f, 140.f, -140.f };
            static const float kMul[] = { 1.f, 0.6f, 0.25f };
            float bestC = 1e30f;
            int targetSlot = r.mode == 2 ? nav_slot_by_id(r.targetId) : -1;
            for (float mul : kMul)
                for (float ang : kAng) {
                    float a = ang * 0.017453292f, ca = std::cos(a), sa = std::sin(a);
                    float vx = (pvx * ca - pvz * sa) * mul, vz = (pvx * sa + pvz * ca) * mul;
                    float cost = ((vx - pvx) * (vx - pvx) + (vz - pvz) * (vz - pvz)) / (want * want);
                    if (!on_mesh(vx, vz)) cost += 50.f;
                    for (size_t n = 0; n < nbs.size(); ++n) {
                        if (nbSlot[n] == slot || nbSlot[n] == targetSlot) continue;
                        const NavNb& o = nbs[n];
                        float px = o.u - r.px, pz = o.v - r.pz;
                        float R = myR + o.r;
                        float evx = o.agent ? 2.f * vx - r.vx : vx, evz = o.agent ? 2.f * vz - r.vz : vz;
                        float rvx = evx - o.vx, rvz = evz - o.vz;
                        float pp = px * px + pz * pz;
                        if (pp > (R + speed * 2.5f) * (R + speed * 2.5f) + 1.f) continue;
                        if (pp < R * R) {
                            if (rvx * px + rvz * pz > 0.f) cost += 6.f;
                            continue;
                        }
                        float A = rvx * rvx + rvz * rvz;
                        if (A < 1e-6f) continue;
                        float B = rvx * px + rvz * pz;
                        if (B <= 0.f) continue;
                        float disc = B * B - A * (pp - R * R);
                        if (disc < 0.f) continue;
                        float ttc = (B - std::sqrt(disc)) / A;
                        if (ttc < 2.5f) cost += 1.2f / std::max(ttc, 0.05f) - 0.48f;
                    }
                    if (cost < bestC) { bestC = cost; bvx = vx; bvz = vz; }
                }
            if (bestC >= 50.f && !on_mesh(bvx, bvz)) { bvx = 0.f; bvz = 0.f; }
        }
        float k = std::min(1.f, dt * 10.f);
        r.vx += (bvx - r.vx) * k;
        r.vz += (bvz - r.vz) * k;

        /* stuck: little progress for a while, so look again */
        float progD = remain;
        if (progD < r.bestD - G->cell * 0.25f) { r.bestD = progD; r.stuckT = 0.f; }
        else r.stuckT += dt;
        if (r.stuckT > 1.5f) {
            r.stuckT = 0.f;
            r.bestD = 1e30f;
            r.path.clear();
            if (++r.stuckCount >= 4) {
                r.status = 4;
                nav_event(r, 2);
                if (r.mode == 3) { r.waitT = 0.5f; r.stuckCount = 0; }
                else if (r.mode != 2) r.mode = 0;
                halt();
                return;
            }
        }

        if (dyn) {
            if (jolt_active()) {
                float vx, vy, vz;
                jolt_get_velocity(e, vx, vy, vz);
                /* step up: a body only slides, so a stair as tall as it
                   would stop it. When the walkable ground just ahead is a
                   step higher, hop just enough to land on it. */
                float sp = std::sqrt(r.vx * r.vx + r.vz * r.vz);
                if (!flat && sp > 1.f && std::fabs(vy) < 40.f) {
                    float reachA = myR + G->cell * 0.6f;
                    float ya;
                    if (nav_ground(*G, r.px + r.vx / sp * reachA, r.py - G->step, r.pz + r.vz / sp * reachA, ya)) {
                        float rise = r.py - ya;
                        float grav = std::max(std::fabs(g.gravityY), 100.f);
                        if (rise > 3.f && rise <= G->step * 1.5f)
                            vy = -std::sqrt(2.f * grav * (rise + 6.f));
                    }
                }
                jolt_set_velocity(e, r.vx, vy, r.vz);
                g_jolt.system->GetBodyInterface().SetAngularVelocity(jolt_id(e), Vec3::sZero());
            } else if (e.body) {
                float ppm = nav_ppm();
                e.body->SetLinearVelocity(b2Vec2(r.vx / ppm, r.vz / ppm));
                e.body->SetAngularVelocity(0.f);
                e.body->SetAwake(true);
            }
        } else {
            float nu = r.px + r.vx * dt, nv = r.pz + r.vz * dt;
            float reach = G->step * 1.5f + G->cell;
            if (nav_span_at(*G, nu, r.py, nv, reach) < 0) {
                if (nav_span_at(*G, nu, r.py, r.pz, reach) >= 0) nv = r.pz;
                else if (nav_span_at(*G, r.px, r.py, nv, reach) >= 0) nu = r.px;
                else { nu = r.px; nv = r.pz; }
            }
            r.px = nu; r.pz = nv;
            if (!flat) {
                float y;
                if (nav_ground(*G, r.px, r.py, r.pz, y)) {
                    float maxDy = std::max(speed * dt * 2.f, G->step * 0.5f);
                    r.py += std::clamp(y - r.py, -maxDy, maxDy);
                }
            }
            nav_place(slot, r, flat);
        }
    }
face:
    if (e.navFace) {
        float sp2 = r.vx * r.vx + r.vz * r.vz;
        float spd = nav_cm(e.navSpeed);
        float fx = r.vx, fz = r.vz;
        if (sp2 < spd * spd * 0.0025f && r.mode == 2 && r.status == 2) {
            float tu, th, tv;
            if (nav_goal_now(r, flat, tu, th, tv)) { fx = tu - r.px; fz = tv - r.pz; sp2 = 1.f; }
        }
        if (sp2 >= spd * spd * 0.0025f || (r.mode == 2 && r.status == 2 && sp2 > 0.f)) {
            float want = flat ? std::atan2(fz, fx) * 57.29578f : std::atan2(fx, -fz) * 57.29578f;
            float diff = std::fmod(want - r.yaw + 540.f, 360.f) - 180.f;
            float stepA = e.navTurn * dt;
            r.yaw += std::clamp(diff, -stepA, stepA);
            r.yaw = std::fmod(r.yaw + 360.f, 360.f);
            int iy = ((int)std::lround(r.yaw) % 360 + 360) % 360;
            if (flat) {
                if (e.rotDeg != iy) {
                    e.rotDeg = iy;
                    if (e.body) e.body->SetTransform(e.body->GetPosition(), iy * 0.017453292f);
                }
            } else if (e.rotY != iy) {
                e.rotY = iy;
                e.lookFine = false;
                if (jolt_active() && jolt_has(e) && e.hasBody && e.bodyType == 1)
                    g_jolt.system->GetBodyInterface().SetRotation(jolt_id(e), scene_orient_to_jolt(e.rotX, e.rotY, e.rotDeg), EActivation::Activate);
            }
        }
    }
}

static void nav_start_auto(int slot) {
    Entity& e = g.entities[slot];
    NavRun& r = nav_run(e);
    if (!e.navAuto || r.mode != 0) return;
    if (!e.navFollow.empty()) {
        int t = nav_slot_by_name(e.navFollow);
        if (t >= 0 && t != slot) {
            r.mode = 2;
            r.targetId = g.entities[t].id;
            r.status = 1;
            nav_reset_motion(r);
            return;
        }
    }
    if (!nav_route_names(e.navRoute).empty()) {
        r.mode = 3;
        r.routeIdx = 0;
        r.routeDir = 1;
        nav_route_goal(e, r, !g.render3d);
    }
}

static bool g_navStarted = false;

static void nav_step(float dt) {
    if (!g_navPlaying) return;
    bool any = false;
    for (const Entity& e : g.entities) if (e.active && e.navAgent) { any = true; break; }
    if (!any) return;
    /* live areas: rebake now and then while things move */
    g_navLiveT -= dt;
    if (g_navLiveT <= 0.f) {
        g_navLiveT = 0.5f;
        for (int s = 0; s < (int)g.entities.size(); ++s) {
            const Entity& a = g.entities[s];
            if (nav_is_area(a) && a.navLive) {
                NavGrid& G = g_nav[a.id];
                unsigned long long k = nav_key(a);
                if (!G.baked || k != G.key) { nav_bake(G, a); G.key = k; }
            }
        }
    }
    if (!g_navStarted) {
        g_navStarted = true;
        for (int s = 0; s < (int)g.entities.size(); ++s)
            if (g.entities[s].active && g.entities[s].navAgent) nav_start_auto(s);
    }
    const bool flat = !g.render3d;
    std::vector<NavNb> nbs;
    std::vector<int> nbSlot;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active) continue;
        bool agent = e.navAgent != 0;
        bool body = e.hasBody && e.bodyType == 1 && (jolt_has(e) || e.body);
        if (!agent && !body) continue;
        if (e.kind == "nav_area" || e.kind == "waypoint") continue;
        NavNb n;
        nav_foot(e, flat, n.u, n.r, n.v);
        n.r = std::max(e.w * 0.5f, (flat ? e.h : nav_depth(e)) * 0.5f);
        n.vx = n.vz = 0.f;
        n.agent = agent;
        if (agent) {
            auto it = g_navRun.find(e.id);
            if (it != g_navRun.end()) { n.vx = it->second.vx; n.vz = it->second.vz; }
        } else if (jolt_active()) {
            float vx, vy, vz;
            jolt_get_velocity(e, vx, vy, vz);
            n.vx = vx; n.vz = vz;
        } else if (e.body) {
            b2Vec2 v = e.body->GetLinearVelocity();
            n.vx = v.x * nav_ppm(); n.vz = v.y * nav_ppm();
        }
        nbs.push_back(n);
        nbSlot.push_back(s);
    }
    for (int s = 0; s < (int)g.entities.size(); ++s)
        if (g.entities[s].active && g.entities[s].navAgent) nav_agent_step(s, dt, nbs, nbSlot);
}

static void nav_play_begin() {
    /* scripts' Init may run first and already have given orders: keep those,
       drop anything else left over */
    for (auto it = g_navRun.begin(); it != g_navRun.end();)
        it = it->second.mode != 0 ? std::next(it) : g_navRun.erase(it);
    for (auto& kv : g_nav) kv.second.baked = false;
    g_navPlaying = true;
    g_navStarted = false;
    g_navLiveT = 0.f;
    for (int s = 0; s < (int)g.entities.size(); ++s)
        if (nav_is_area(g.entities[s])) nav_grid_for(s, true);
}

static void nav_play_end() {
    /* physics_begin ends any old run first; that must not drop orders
       scripts' Init just gave */
    if (!g_navPlaying) return;
    g_navPlaying = false;
    g_navStarted = false;
    g_navRun.clear();
    for (auto& kv : g_nav) kv.second.baked = false;
}

static std::vector<float> g_navQuery;
static float g_navPt[3] = { 0, 0, 0 };

static int nav_find_slot_area(float u, float h, float v) { return nav_area_for(u, h, v, !g.render3d); }

static void nav_step_hook(float dt) { nav_step(dt); }
static void nav_begin_hook() { nav_play_begin(); }
static void nav_end_hook() { nav_play_end(); }

/* ---- script / MCP API ---- */

static int* nav_field(int s, int which, int* lo, int* hi) {
    if (!active_slot(s)) return nullptr;
    Entity& e = g.entities[s];
    struct F { int Entity::*m; int lo, hi; };
    static const F f[] = {
        { &Entity::navCell, 5, 200 },   { &Entity::navRadius, 5, 500 },  { &Entity::navHeight, 20, 1000 },
        { &Entity::navStep, 0, 300 },   { &Entity::navSlope, 0, 85 },    { &Entity::navShow, 0, 1 },
        { &Entity::navLive, 0, 1 },     { &Entity::navAgent, 0, 1 },     { &Entity::navSpeed, 10, 5000 },
        { &Entity::navTurn, 30, 3000 }, { &Entity::navStop, 0, 2000 },   { &Entity::navAvoid, 0, 1 },
        { &Entity::navFace, 0, 1 },     { &Entity::navRouteMode, 0, 2 }, { &Entity::navWait, 0, 60000 },
        { &Entity::navAuto, 0, 1 },
    };
    if (which < 0 || which >= (int)(sizeof(f) / sizeof(f[0]))) return nullptr;
    if (lo) *lo = f[which].lo;
    if (hi) *hi = f[which].hi;
    return &(e.*(f[which].m));
}

}  // namespace

extern "C" int engine_entity_nav(int s, int which) {
    int* f = nav_field(s, which, nullptr, nullptr);
    return f ? *f : 0;
}
extern "C" void engine_entity_set_nav(int s, int which, int v) {
    int lo = 0, hi = 0;
    int* f = nav_field(s, which, &lo, &hi);
    if (!f) return;
    *f = std::clamp(v, lo, hi);
    if (which == 7 && !*f) g_navRun.erase(g.entities[s].id);
}
extern "C" const char* engine_entity_nav_route(int s) { return active_slot(s) ? g.entities[s].navRoute.c_str() : ""; }
extern "C" void engine_entity_set_nav_route(int s, const char* v) { if (active_slot(s)) g.entities[s].navRoute = v ? v : ""; }
extern "C" const char* engine_entity_nav_follow(int s) { return active_slot(s) ? g.entities[s].navFollow.c_str() : ""; }
extern "C" void engine_entity_set_nav_follow(int s, const char* v) { if (active_slot(s)) g.entities[s].navFollow = v ? v : ""; }

/* Walk to a point (scene px; in 3D y is where to stand, the ground under it
   is found). Turns the object into an agent if it was not one. */
/* A blueprint's Init runs once with no object (eng_self is -1). A nav order
   given there with no entity goes to every object that runs that script. */
static std::vector<int> nav_script_slots() {
    std::vector<int> out;
    if (g.selfSlot >= 0 || g_bpRunHandle == 0) return out;
    std::string stem;
    for (const auto& kv : g.dllByPath)
        if (kv.second == g_bpRunHandle) stem = fs::path(kv.first).stem().string();
    if (stem.empty()) return out;
    for (int t = 0; t < (int)g.entities.size(); ++t) {
        const Entity& e = g.entities[t];
        if (e.active && !e.script.empty() && eq_i(fs::path(e.script).stem().string(), stem)) out.push_back(t);
    }
    return out;
}

extern "C" int engine_nav_move_to(int s, float x, float y, float z) {
    if (s < 0) { int n = 0; for (int t : nav_script_slots()) n += engine_nav_move_to(t, x, y, z); return n > 0; }
    if (!active_slot(s)) return 0;
    Entity& e = g.entities[s];
    e.navAgent = 1;
    NavRun& r = nav_run(e);
    r.mode = 1;
    r.gx = x;
    r.gy = g.render3d ? y : 0.f;
    r.gz = g.render3d ? z : y;
    r.status = 1;
    r.waitT = 0.f;
    nav_reset_motion(r);
    return 1;
}
extern "C" int engine_nav_follow(int s, int target) {
    if (s < 0) { int n = 0; for (int t : nav_script_slots()) n += engine_nav_follow(t, target); return n > 0; }
    if (!active_slot(s) || !active_slot(target) || s == target) return 0;
    Entity& e = g.entities[s];
    e.navAgent = 1;
    NavRun& r = nav_run(e);
    r.mode = 2;
    r.targetId = g.entities[target].id;
    r.status = 1;
    r.waitT = 0.f;
    nav_reset_motion(r);
    return 1;
}
extern "C" int engine_nav_patrol(int s) {
    if (s < 0) { int n = 0; for (int t : nav_script_slots()) n += engine_nav_patrol(t); return n > 0; }
    if (!active_slot(s)) return 0;
    Entity& e = g.entities[s];
    if (nav_route_names(e.navRoute).empty()) return 0;
    e.navAgent = 1;
    NavRun& r = nav_run(e);
    r.mode = 3;
    r.routeIdx = 0;
    r.routeDir = 1;
    r.waitT = 0.f;
    nav_route_goal(e, r, !g.render3d);
    return r.mode == 3 ? 1 : 0;
}
extern "C" void engine_nav_stop(int s) {
    if (s < 0) { for (int t : nav_script_slots()) engine_nav_stop(t); return; }
    if (!active_slot(s)) return;
    auto it = g_navRun.find(g.entities[s].id);
    if (it == g_navRun.end()) return;
    NavRun& r = it->second;
    r.mode = 0;
    r.status = 0;
    r.waitT = 0.f;
    nav_reset_motion(r);
    Entity& e = g.entities[s];
    if (e.hasBody && e.bodyType == 1) {
        if (jolt_active() && jolt_has(e)) {
            float vx, vy, vz;
            jolt_get_velocity(e, vx, vy, vz);
            jolt_set_velocity(e, 0.f, vy, 0.f);
        } else if (e.body) e.body->SetLinearVelocity(b2Vec2(0.f, 0.f));
    }
    r.vx = r.vz = 0.f;
}
/* 0 idle, 1 moving, 2 arrived, 3 got as near as it can, 4 no way there */
extern "C" int engine_nav_status(int s) {
    if (!active_slot(s)) return 0;
    auto it = g_navRun.find(g.entities[s].id);
    return it == g_navRun.end() ? 0 : it->second.status;
}
/* 1 arrived (or reached a waypoint), 2 could not get there; then 0 until the next. */
extern "C" int engine_nav_take_event(int s) {
    if (!active_slot(s)) return 0;
    auto it = g_navRun.find(g.entities[s].id);
    if (it == g_navRun.end()) return 0;
    int ev = it->second.event;
    it->second.event = 0;
    return ev;
}
/* How far it still has to walk along its path, scene px (0 when idle). */
extern "C" float engine_nav_remaining(int s) {
    if (!active_slot(s)) return 0.f;
    auto it = g_navRun.find(g.entities[s].id);
    if (it == g_navRun.end() || it->second.path.empty() || it->second.mode == 0) return 0.f;
    const NavRun& r = it->second;
    int np = (int)r.path.size() / 3;
    float d = 0.f, lu = r.px, lv = r.pz;
    for (int i = std::max(r.idx, 0); i < np; ++i) {
        float u = r.path[i * 3], v = r.path[i * 3 + 2];
        d += std::sqrt((u - lu) * (u - lu) + (v - lv) * (v - lv));
        lu = u; lv = v;
    }
    return d;
}
/* Route waypoint the agent is walking to (0-based), -1 when not patrolling. */
extern "C" int engine_nav_route_index(int s) {
    if (!active_slot(s)) return -1;
    auto it = g_navRun.find(g.entities[s].id);
    if (it == g_navRun.end() || it->second.mode != 3) return -1;
    return it->second.routeIdx;
}

/* A path between two points (scene px). Returns the number of points; read
   them with engine_nav_path_point. 0: no walkable way, or no Nav Area. */
extern "C" int engine_nav_find_path(float x0, float y0, float z0, float x1, float y1, float z1) {
    g_navQuery.clear();
    bool flat = !g.render3d;
    float su = x0, sh = flat ? 0.f : y0, sv = flat ? y0 : z0;
    float tu = x1, th = flat ? 0.f : y1, tv = flat ? y1 : z1;
    int a = nav_area_for(su, sh, sv, flat);
    if (a < 0) return 0;
    NavGrid* G = nav_grid_for(a, true);
    if (!G) return 0;
    bool partial = false;
    if (!nav_path(*G, su, sh, sv, tu, th, tv, g_navQuery, partial)) { g_navQuery.clear(); return 0; }
    return (int)g_navQuery.size() / 3;
}
/* axis 0 x, 1 y, 2 z of path point i (2D: x, y). */
extern "C" float engine_nav_path_point(int i, int axis) {
    if (i < 0 || (size_t)i * 3 + 2 >= g_navQuery.size() || axis < 0 || axis > 2) return 0.f;
    if (!g.render3d) {
        if (axis == 0) return g_navQuery[i * 3];
        if (axis == 1) return g_navQuery[i * 3 + 2];
        return 0.f;
    }
    return g_navQuery[i * 3 + axis];
}
/* The walkable point nearest (x, y, z); read it with engine_nav_point. */
extern "C" int engine_nav_nearest_point(float x, float y, float z) {
    bool flat = !g.render3d;
    float u = x, h = flat ? 0.f : y, v = flat ? y : z;
    int a = nav_area_for(u, h, v, flat);
    if (a < 0) return 0;
    NavGrid* G = nav_grid_for(a, true);
    if (!G) return 0;
    int s = nav_nearest(*G, u, h, v, 1e6f, -1);
    if (s < 0) return 0;
    g_navPt[0] = nav_cu(*G, s);
    g_navPt[1] = flat ? nav_cv(*G, s) : G->spans[s].y;
    g_navPt[2] = flat ? 0.f : nav_cv(*G, s);
    return 1;
}
/* A random walkable point within radius px of (x, y, z) that can be reached
   from it; read it with engine_nav_point. */
extern "C" int engine_nav_random_point(float x, float y, float z, float radius) {
    bool flat = !g.render3d;
    float u = x, h = flat ? 0.f : y, v = flat ? y : z;
    int a = nav_area_for(u, h, v, flat);
    if (a < 0) return 0;
    NavGrid* G = nav_grid_for(a, true);
    if (!G) return 0;
    int from = nav_nearest(*G, u, h, v, std::max(radius, G->cell * 4.f), -1);
    if (from < 0) return 0;
    int isl = G->spans[from].island;
    static uint32_t seed = 0x9e3779b9u;
    auto rnd = [&]() { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return (seed & 0xFFFFFF) / 16777216.f; };
    for (int tries = 0; tries < 96; ++tries) {
        float ang = rnd() * 6.2831853f, rr = std::sqrt(rnd()) * radius;
        float qu = u + std::cos(ang) * rr, qv = v + std::sin(ang) * rr;
        int c = nav_col_of(*G, qu, qv);
        if (c < 0) continue;
        int cnt = G->col[c + 1] - G->col[c];
        if (cnt <= 0) continue;
        int sp = G->col[c] + std::min(cnt - 1, (int)(rnd() * cnt));
        if (!G->spans[sp].ok || G->spans[sp].island != isl) continue;
        g_navPt[0] = qu;
        g_navPt[1] = flat ? qv : G->spans[sp].y;
        g_navPt[2] = flat ? 0.f : qv;
        return 1;
    }
    g_navPt[0] = nav_cu(*G, from);
    g_navPt[1] = flat ? nav_cv(*G, from) : G->spans[from].y;
    g_navPt[2] = flat ? 0.f : nav_cv(*G, from);
    return 1;
}
extern "C" float engine_nav_point(int axis) {
    if (axis < 0 || axis > 2) return 0.f;
    if (!g.render3d && axis == 1) return g_navPt[1];
    return g_navPt[axis];
}
/* Bake every Nav Area again now. */
extern "C" void engine_nav_rebuild() {
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (!nav_is_area(g.entities[s])) continue;
        NavGrid& G = g_nav[g.entities[s].id];
        G.baked = false;
        nav_grid_for(s, true);
    }
    for (auto& kv : g_navRun) kv.second.path.clear();
}
/* About a Nav Area (baked if needed): 0 walkable cells, 1 islands,
   2 columns across, 3 columns deep, 4 cell size px, 5 bake count,
   6 1 when it waits to bake a change. */
extern "C" int engine_nav_area_info(int s, int which) {
    if (!active_slot(s) || !nav_is_area(g.entities[s])) return 0;
    NavGrid* G = nav_grid_for(s, which == 6 ? false : !g_navPlaying);
    if (!G) return 0;
    switch (which) {
    case 0: return G->walkable;
    case 1: return G->islands;
    case 2: return G->ni;
    case 3: return G->nk;
    case 4: return (int)std::lround(G->cell);
    case 5: return G->rev;
    case 6: return G->candFrames > 0 ? 1 : 0;
    default: return 0;
    }
}

/* ---- editor drawing ---- */

/* 2D editor: the walkable cells of an area as rectangles (runs along rows).
   engine_nav2d_runs bakes if needed and returns the count; run i, which
   0 x, 1 y, 2 w, 3 h in scene px. */
static std::vector<int> g_nav2dRuns;
extern "C" int engine_nav2d_runs(int s) {
    g_nav2dRuns.clear();
    if (!active_slot(s) || !nav_is_area(g.entities[s]) || g.render3d) return 0;
    NavGrid* G = nav_grid_for(s, false);
    if (!G || !G->baked || !G->flat) return 0;
    std::vector<uint8_t> okc((size_t)G->ni * G->nk, 0);
    for (const NavSpan& sp : G->spans) if (sp.ok) okc[sp.colIdx] = 1;
    for (int k = 0; k < G->nk; ++k) {
        int i = 0;
        while (i < G->ni) {
            if (!okc[(size_t)k * G->ni + i]) { ++i; continue; }
            int j = i;
            while (j < G->ni && okc[(size_t)k * G->ni + j]) ++j;
            float x0 = G->u0 + i * G->cell, y0 = G->v0 + k * G->cell;
            g_nav2dRuns.push_back((int)std::lround(x0));
            g_nav2dRuns.push_back((int)std::lround(y0));
            g_nav2dRuns.push_back((int)std::lround(G->u0 + j * G->cell) - (int)std::lround(x0));
            g_nav2dRuns.push_back((int)std::lround(G->v0 + (k + 1) * G->cell) - (int)std::lround(y0));
            i = j;
        }
    }
    return (int)g_nav2dRuns.size() / 4;
}
extern "C" int engine_nav2d_run(int i, int which) {
    if (i < 0 || which < 0 || which > 3 || (size_t)i * 4 + which >= g_nav2dRuns.size()) return 0;
    return g_nav2dRuns[(size_t)i * 4 + which];
}

struct NavSheet {
    int rev = -1;
    const NavGrid* grid = nullptr;
    size_t spans = 0;
    std::vector<float> pos, nrm, lines;
};
static std::unordered_map<int, NavSheet> g_navSheets;

/* 3D (Filament): the walkable surface of every shown Nav Area as a green
   sheet, the routes of selected agents, and while playing the paths agents
   are walking. Editor only. */
extern "C" void engine_nav_draw(int playing) {
    using namespace r3d;
    if (!g.render3d || !g_useFilament || !p_fb_tris || !p_fb_line) return;
    const float U = kUnit;
    static const float ident[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    if (!playing) {
        for (int s = 0; s < (int)g.entities.size(); ++s) {
            const Entity& a = g.entities[s];
            if (!nav_is_area(a) || !a.navShow || !entity_shown(s)) continue;
            NavGrid* G = nav_grid_for(s, false);
            if (!G || !G->baked || G->flat) continue;
            /* The sheet and its outline only change when the area bakes again,
               so they are built once per bake and drawn from the cache. */
            NavSheet& C = g_navSheets[a.id];
            const float lift = std::max(2.f, G->cell * 0.06f);
            if (C.rev != G->rev || C.grid != G || C.spans != G->spans.size()) {
            C.rev = G->rev; C.grid = G; C.spans = G->spans.size();
            std::vector<float>& pos = C.pos;
            std::vector<float>& nrm = C.nrm;
            pos.clear(); nrm.clear(); C.lines.clear();
            pos.reserve(G->walkable * 18 + 64);
            nrm.reserve(G->walkable * 18 + 64);
            auto corner = [&](int sp, int du, int dv) {
                /* average with the neighbours that share the corner */
                const NavSpan& S = G->spans[sp];
                int a1 = S.nb[du], a2 = S.nb[dv];
                float sum = S.y;
                int n = 1;
                if (a1 >= 0) { sum += G->spans[a1].y; ++n; }
                if (a2 >= 0) { sum += G->spans[a2].y; ++n; }
                int d1 = a1 >= 0 ? G->spans[a1].nb[dv] : (a2 >= 0 ? G->spans[a2].nb[du] : -1);
                if (d1 >= 0) { sum += G->spans[d1].y; ++n; }
                return sum / n;
            };
            for (int sp = 0; sp < (int)G->spans.size(); ++sp) {
                const NavSpan& S = G->spans[sp];
                if (!S.ok) continue;
                int i = S.colIdx % G->ni, k = S.colIdx / G->ni;
                float x0 = G->u0 + i * G->cell, x1 = x0 + G->cell;
                float z0 = G->v0 + k * G->cell, z1 = z0 + G->cell;
                float y00 = corner(sp, 2, 3) - lift, y10 = corner(sp, 0, 3) - lift;
                float y01 = corner(sp, 2, 1) - lift, y11 = corner(sp, 0, 1) - lift;
                float q[4][3] = { { x0 * U, -y00 * U, -z0 * U }, { x1 * U, -y10 * U, -z0 * U },
                                  { x1 * U, -y11 * U, -z1 * U }, { x0 * U, -y01 * U, -z1 * U } };
                static const int tri[6] = { 0, 2, 1, 0, 3, 2 };
                for (int t : tri) {
                    pos.push_back(q[t][0]); pos.push_back(q[t][1]); pos.push_back(q[t][2]);
                    nrm.push_back(0.f); nrm.push_back(1.f); nrm.push_back(0.f);
                }
            }
            /* outline of the walkable part: edges where the neighbour is not walkable */
            int lines = 0;
            for (int sp = 0; sp < (int)G->spans.size() && lines < 40000; ++sp) {
                const NavSpan& S = G->spans[sp];
                if (!S.ok) continue;
                int i = S.colIdx % G->ni, k = S.colIdx / G->ni;
                float x0 = G->u0 + i * G->cell, z0 = G->v0 + k * G->cell, y = S.y - lift;
                for (int d = 0; d < 4; ++d) {
                    int b = S.nb[d];
                    if (b >= 0 && G->spans[b].ok) continue;
                    float ax0, az0, ax1, az1;
                    if (d == 0) { ax0 = x0 + G->cell; az0 = z0; ax1 = ax0; az1 = z0 + G->cell; }
                    else if (d == 2) { ax0 = x0; az0 = z0; ax1 = x0; az1 = z0 + G->cell; }
                    else if (d == 1) { ax0 = x0; az0 = z0 + G->cell; ax1 = x0 + G->cell; az1 = az0; }
                    else { ax0 = x0; az0 = z0; ax1 = x0 + G->cell; az1 = z0; }
                    const float seg[6] = { ax0 * U, -y * U, -az0 * U, ax1 * U, -y * U, -az1 * U };
                    C.lines.insert(C.lines.end(), seg, seg + 6);
                    ++lines;
                }
            }
            }
            if (C.pos.size() >= 9)
                p_fb_tris(C.pos.data(), C.nrm.data(), (int)C.pos.size() / 3, ident, 64, 220, 96, a.selected ? 120 : 92, 0, 1, 0, 0);
            for (size_t L = 0; L + 6 <= C.lines.size(); L += 6) {
                const float* q = &C.lines[L];
                p_fb_line(q[0], q[1], q[2], q[3], q[4], q[5], 40, 160, 70, 220, 1);
            }
        }
        /* selected agents: their route through the waypoints */
        for (int s = 0; s < (int)g.entities.size(); ++s) {
            const Entity& e = g.entities[s];
            if (!e.active || !e.navAgent || !e.selected || e.navRoute.empty()) continue;
            std::vector<std::string> names = nav_route_names(e.navRoute);
            float lu = 0, lh = 0, lv = 0;
            bool have = false;
            float fu = 0, fh = 0, fv = 0;
            nav_foot(e, false, lu, lh, lv);
            have = true;
            int n = 0;
            for (const std::string& nm : names) {
                int w = nav_slot_by_name(nm);
                if (w < 0) continue;
                const Entity& W = g.entities[w];
                float u = W.x + W.w * 0.5f, v = W.z + nav_depth(W) * 0.5f, h = W.w <= 0 ? (float)W.y : (float)(W.y + W.h);
                if (n == 0) { fu = u; fh = h; fv = v; }
                if (have) p_fb_line(lu * U, -(lh - 8) * U, -lv * U, u * U, -(h - 8) * U, -v * U, 255, 214, 120, n == 0 ? 120 : 230, 0);
                lu = u; lh = h; lv = v;
                ++n;
            }
            if (n > 1 && e.navRouteMode == 0)
                p_fb_line(lu * U, -(lh - 8) * U, -lv * U, fu * U, -(fh - 8) * U, -fv * U, 255, 214, 120, 230, 0);
        }
        return;
    }
    /* playing: each agent's path from where it is */
    for (auto& kv : g_navRun) {
        const NavRun& r = kv.second;
        if (r.mode == 0 || r.path.empty()) continue;
        int np = (int)r.path.size() / 3;
        float lu = r.px, lh = r.py, lv = r.pz;
        for (int i = std::max(r.idx, 0); i < np; ++i) {
            float u = r.path[i * 3], h = r.path[i * 3 + 1], v = r.path[i * 3 + 2];
            p_fb_line(lu * U, -(lh - 6) * U, -lv * U, u * U, -(h - 6) * U, -v * U, 90, 230, 255, 230, 0);
            lu = u; lh = h; lv = v;
        }
    }
}

/* 2D editor while playing: agent path point i of the agent in slot s
   (which 0 x, 1 y); count with which = -1. */
extern "C" float engine_nav_agent_path(int s, int i, int which) {
    if (!active_slot(s)) return 0.f;
    auto it = g_navRun.find(g.entities[s].id);
    if (it == g_navRun.end() || it->second.mode == 0) return 0.f;
    const NavRun& r = it->second;
    int np = (int)r.path.size() / 3;
    int from = std::max(r.idx, 0);
    if (which < 0) return (float)std::max(0, np - from);
    int k = from + i;
    if (k < 0 || k >= np) return 0.f;
    return r.path[k * 3 + (which == 0 ? 0 : 2)];
}

/* Size a Nav Area to hold everything solid in the scene (a little over), so
   one area covers the level. Returns 1 when there was something to hold. */
extern "C" int engine_nav_fit(int s) {
    if (!active_slot(s) || !nav_is_area(g.entities[s])) return 0;
    Entity& a = g.entities[s];
    bool flat = !g.render3d;
    float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
    bool any = false;
    for (const Entity& e : g.entities) {
        if (!nav_solid(e)) continue;
        float w = (float)std::max(e.w, 1), h = (float)std::max(e.h, 1);
        float d = (float)(e.kind == "terrain" ? terr_depth(e) : std::max(nav_depth(e), 1));
        float cx = e.x + w * 0.5f, cy = e.y + h * 0.5f, cz = e.z + d * 0.5f;
        float ex = w * 0.5f, ey = h * 0.5f, ez = d * 0.5f;
        if (e.kind != "terrain" && (e.rotX || e.rotY || e.rotDeg)) {
            float m[16];
            orient_matrix(m, e.rotX, e.rotY, e.rotDeg);
            float hh[3] = { w * 0.5f, h * 0.5f, d * 0.5f };
            float out[3] = { 0, 0, 0 };
            for (int ax = 0; ax < 3; ++ax)
                out[ax] = std::fabs(m[ax]) * hh[0] + std::fabs(m[4 + ax]) * hh[1] + std::fabs(m[8 + ax]) * hh[2];
            ex = out[0]; ey = out[1]; ez = out[2];
        }
        if (flat) { ez = 0; cz = 0; }
        x0 = std::min(x0, cx - ex); x1 = std::max(x1, cx + ex);
        y0 = std::min(y0, cy - ey); y1 = std::max(y1, cy + ey);
        z0 = std::min(z0, cz - ez); z1 = std::max(z1, cz + ez);
        any = true;
    }
    if (!any) return 0;
    float pad = nav_cm(50);
    if (flat) {
        a.x = (int)std::floor(x0 - pad); a.y = (int)std::floor(y0 - pad);
        a.w = (int)std::ceil(x1 - x0 + pad * 2); a.h = (int)std::ceil(y1 - y0 + pad * 2);
        return 1;
    }
    float head = nav_cm(a.navHeight) + nav_cm(50);
    a.x = (int)std::floor(x0 - pad);
    a.w = (int)std::ceil(x1 - x0 + pad * 2);
    a.z = (int)std::floor(z0 - pad);
    a.depth = (int)std::ceil(z1 - z0 + pad * 2);
    a.y = (int)std::floor(y0 - head);
    a.h = (int)std::ceil(y1 - y0 + head);
    return 1;
}

/* The point on whatever solid is under a back-buffer pixel of the 3D view
   (scene px, read with engine_nav_point); 0 when the ray hits nothing. */
extern "C" int engine_nav_screen_point(int x, int y) {
    using namespace r3d;
    if (!C.valid) return 0;
    auto cast = [&](V3 o, V3 d) {
        float best_t = 1e30f;
        for (int s : g_drawn) {
            if (!active_slot(s)) continue;
            const Entity& e = g.entities[s];
            if (e.kind == "light_probe_volume" || e.kind == "fog_volume" || e.kind == "trail3d"
                || e.kind == "nav_area" || e.kind == "waypoint" || e.navAgent) continue;
            float t = ray_entity(e, o, d);
            if (t >= 0 && t < best_t) best_t = t;
        }
        return best_t;
    };
    V3 dir = pixel_ray(x, y);
    V3 o = C.eye;
    float best_t = cast(o, dir);
    if (best_t > 1e29f) {
        /* over the sky: straight down from the point level with the view's
           focus, along the cursor's direction */
        V3 f = C.target - C.eye;
        float fd = std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z);
        o = C.eye + dir * fd;
        o.y = std::max(o.y, C.eye.y);
        dir = V3{ 0.f, -1.f, 0.f };
        best_t = cast(o, dir);
        if (best_t > 1e29f) return 0;
    }
    V3 p = o + dir * best_t;
    g_navPt[0] = p.x / kUnit;
    g_navPt[1] = -p.y / kUnit;
    g_navPt[2] = -p.z / kUnit;
    return 1;
}

/* Walk to a random reachable spot within radius_m meters of where it stands. */
extern "C" int engine_nav_wander(int s, float radius_m) {
    if (s < 0) { int n = 0; for (int t : nav_script_slots()) n += engine_nav_wander(t, radius_m); return n > 0; }
    if (!active_slot(s)) return 0;
    const Entity& e = g.entities[s];
    bool flat = !g.render3d;
    float u, h, v;
    nav_foot(e, flat, u, h, v);
    float r = std::max(radius_m, 0.5f) * nav_ppm();
    if (!engine_nav_random_point(u, flat ? v : h, flat ? 0.f : v, r)) return 0;
    return engine_nav_move_to(s, g_navPt[0], g_navPt[1], g_navPt[2]);
}
