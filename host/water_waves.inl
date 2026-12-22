/* Water waves on the CPU (included in namespace r3d after filament_draw.inl).

   The engine owns the waves: it picks the ocean's wave trains, measures how
   deep the water is under each part of the surface, and keeps the clock, then
   hands all three to the renderer. engine_water_height_at runs the very same
   sums, so a script asking where the surface is gets what is on screen.

   Units are Filament world units (1 m = 32 scene px). Everything on the
   surface is measured along its own axes from the centre of the top face:
   x across, y into the scene. */

static const int kOceanWaves = 10;
static const int kShoreN = 96;          /* depth map cells per side */

struct OceanWave { float dx, dy, k, w, a, q, L; };

/* Seconds on the water clock, wrapped the way the renderer wraps them. */
static double water_clock_raw() {
    static const auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}
static float water_clock() { return (float)std::fmod(water_clock_raw(), 3600.0); }

/* The top face of a water box: centre, unit axes and half sizes. */
struct WaterFrame { V3 o, x, y, n; float hx = 0, hy = 0; };

static bool water_frame(const Entity& e, WaterFrame& f) {
    float shape[16];
    int kind = 1;
    const Model* model = nullptr;
    if (!fil_shape(e, shape, &kind, &model)) return false;
    V3 X = v3(shape[0] * 0.5f, shape[1] * 0.5f, shape[2] * 0.5f);
    V3 Y = v3(-shape[8] * 0.5f, -shape[9] * 0.5f, -shape[10] * 0.5f);
    V3 U = v3(shape[4], shape[5], shape[6]);
    float c1 = std::sqrt(dot(U, U));
    f.hx = std::sqrt(dot(X, X));
    f.hy = std::sqrt(dot(Y, Y));
    if (f.hx < 1e-5f || f.hy < 1e-5f || c1 < 1e-5f) return false;
    f.x = X * (1.f / f.hx);
    f.y = Y * (1.f / f.hy);
    f.n = U * (1.f / c1);
    f.o = v3(shape[12], shape[13], shape[14]) + U * 0.5f;
    return true;
}

/* The ocean's wave trains: the longest (Lp between crests) runs with the
   wind, shorter ones fan out to either side, each lower than the last.
   Waves 0..100 sets how steep; qTot how sharp the crests get together. */
static void ocean_waves(const Entity& e, OceanWave* out, float& Lp, float& qTot) {
    /* uneven steps in length and direction, so no two trains line up */
    static const float len[kOceanWaves] = { 1.f, 0.81f, 0.66f, 0.53f, 0.41f, 0.33f, 0.25f, 0.19f, 0.145f, 0.11f };
    static const float spread[kOceanWaves] = { 0.f, -0.62f, 0.48f, -0.95f, 0.85f, -0.3f, 1.25f, -1.15f, 0.2f, 0.7f };
    static const float height[kOceanWaves] = { 1.f, 0.85f, 0.8f, 0.6f, 0.55f, 0.45f, 0.4f, 0.32f, 0.3f, 0.25f };
    float S = std::clamp(e.waterWave / 100.f, 0.f, 1.f);
    float size = std::clamp(e.waterSize / 100.f, 0.f, 1.f);
    Lp = 4.f + 116.f * std::pow(size, 1.6f);
    qTot = 0.35f + 0.55f * S;
    float speed = 0.4f + 1.2f * std::clamp(e.waterSpeed / 100.f, 0.f, 1.f);
    float wind = e.waterWind * 0.017453293f;
    for (int i = 0; i < kOceanWaves; ++i) {
        OceanWave& w = out[i];
        w.L = Lp * len[i];
        w.k = 6.2831853f / w.L;
        float ang = wind + spread[i];
        w.dx = std::cos(ang);
        w.dy = std::sin(ang);
        w.w = std::sqrt(9.8f * w.k) * speed;
        w.a = 0.04f * S * w.L * height[i];
        float ka = w.k * w.a;
        w.q = ka > 1e-6f ? std::min(1.f, qTot / (ka * kOceanWaves)) : 0.f;
    }
}

/* How deep the water is under each cell of the surface, and how far behind
   the open sea the swell runs there (it slows in the shallows), as RGBA8:
   r = sqrt(depth / 64 m), g = lag / (4 Lp). The box's own floor does not
   count: only terrain and solid things standing in the water do, so a thin
   box makes an open sea. Measured again twice a second. */
struct ShoreGrid {
    std::vector<unsigned char> px;
    double t = -1;
    unsigned rev = 0;
    float key[9] = {};
};
static std::unordered_map<int, ShoreGrid> g_shore;
static unsigned g_shoreRev = 0;

static bool shore_solid(const Entity& o) {
    return o.active && (o.kind == "cube" || o.kind == "cylinder" || o.kind == "sphere" ||
                        o.kind == "capsule" || o.kind == "model");
}

static const ShoreGrid& shore_grid(const Entity& e, const WaterFrame& f, float Lp) {
    ShoreGrid& sg = g_shore[e.id];
    float key[9] = { (float)e.x, (float)e.y, (float)e.z, (float)e.w, (float)e.h,
                     (float)depth_of(e), (float)e.rotX, (float)e.rotY, Lp };
    key[6] += (float)e.rotDeg * 1000.f;
    double now = water_clock_raw();
    if (sg.t >= 0 && now - sg.t < 0.5 && std::memcmp(key, sg.key, sizeof(key)) == 0) return sg;
    std::memcpy(sg.key, key, sizeof(key));
    sg.t = now;
    const int N = kShoreN;
    /* things that could stand in the water */
    float x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
    for (int c = 0; c < 4; ++c) {
        V3 p = f.o + f.x * ((c & 1) ? f.hx : -f.hx) + f.y * ((c & 2) ? f.hy : -f.hy);
        x0 = std::min(x0, p.x / kUnit); x1 = std::max(x1, p.x / kUnit);
        z0 = std::min(z0, -p.z / kUnit); z1 = std::max(z1, -p.z / kUnit);
    }
    std::vector<int> wet;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& o = g.entities[s];
        if (&o == &e || !shore_solid(o)) continue;
        float d = (float)depth_of(o);
        if (o.x > x1 || o.x + o.w < x0 || o.z > z1 || o.z + d < z0) continue;
        wet.push_back(s);
    }
    std::vector<float> depth((size_t)N * N);
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            float px = ((i + 0.5f) / N * 2.f - 1.f) * f.hx;
            float py = ((j + 0.5f) / N * 2.f - 1.f) * f.hy;
            V3 w = f.o + f.x * px + f.y * py;
            double sx = w.x / kUnit, sz = -w.z / kUnit, sy = -w.y / kUnit;
            double ground = 1e30;
            double ty;
            if (::engine_terrain_find(sx, sz, &ty) >= 0) ground = ty;
            for (int s : wet) {
                const Entity& o = g.entities[s];
                if (sx < o.x || sx > o.x + o.w || sz < o.z || sz > o.z + depth_of(o)) continue;
                if (o.y + o.h <= sy) continue;              /* above the water */
                ground = std::min(ground, (double)o.y);
            }
            depth[(size_t)j * N + i] = ground > 1e29 ? 64.f : (float)std::max((ground - sy) * kUnit, 0.0);
        }
    /* lag: extra distance the swell travels, out from where it is deep */
    float kref = 6.2831853f / Lp;
    std::vector<float> slow((size_t)N * N), lag((size_t)N * N, 1e30f);
    using QI = std::pair<float, int>;
    std::vector<QI> heap;
    for (int c = 0; c < N * N; ++c) {
        float d = depth[c];
        slow[c] = d <= 0.02f ? -1.f : std::min(3.f, 1.f / std::sqrt(std::tanh(kref * d)) - 1.f);
        if (slow[c] >= 0.f && slow[c] < 0.02f) { lag[c] = 0.f; heap.push_back({ 0.f, c }); }
    }
    auto cmp = [](const QI& a, const QI& b) { return a.first > b.first; };
    std::make_heap(heap.begin(), heap.end(), cmp);
    float cx = 2.f * f.hx / N, cy = 2.f * f.hy / N;
    while (!heap.empty()) {
        std::pop_heap(heap.begin(), heap.end(), cmp);
        QI cur = heap.back();
        heap.pop_back();
        int c = cur.second;
        if (cur.first > lag[c]) continue;
        int i = c % N, j = c / N;
        for (int dj = -1; dj <= 1; ++dj)
            for (int di = -1; di <= 1; ++di) {
                if (!di && !dj) continue;
                int ni = i + di, nj = j + dj;
                if (ni < 0 || nj < 0 || ni >= N || nj >= N) continue;
                int nc = nj * N + ni;
                if (slow[nc] < 0.f) continue;
                float dist = std::sqrt((di * cx) * (di * cx) + (dj * cy) * (dj * cy));
                float v = lag[c] + dist * 0.5f * (slow[c] + slow[nc]);
                if (v < lag[nc]) { lag[nc] = v; heap.push_back({ v, nc }); std::push_heap(heap.begin(), heap.end(), cmp); }
            }
    }
    std::vector<unsigned char> px((size_t)N * N * 4);
    for (int c = 0; c < N * N; ++c) {
        float r = std::sqrt(std::clamp(depth[c] / 64.f, 0.f, 1.f));
        float l = lag[c] > 1e29f ? 0.f : std::clamp(lag[c] / (4.f * Lp), 0.f, 1.f);
        px[c * 4 + 0] = (unsigned char)std::lround(r * 255.f);
        px[c * 4 + 1] = (unsigned char)std::lround(l * 255.f);
        px[c * 4 + 2] = 0;
        px[c * 4 + 3] = 255;
    }
    if (px != sg.px) {
        sg.px.swap(px);
        sg.rev = ++g_shoreRev;
    }
    return sg;
}

/* Depth (m) and lag (m) at a surface point, filtered like the GPU's
   linear sampler reads the map. */
static void shore_at(const ShoreGrid& g, const WaterFrame& f, float Lp, float px, float py,
                     float& depth, float& lag) {
    depth = 64.f; lag = 0.f;
    const int N = kShoreN;
    if ((int)g.px.size() != N * N * 4) return;
    float u = std::clamp((px / f.hx * 0.5f + 0.5f) * N - 0.5f, 0.f, N - 1.f);
    float v = std::clamp((py / f.hy * 0.5f + 0.5f) * N - 0.5f, 0.f, N - 1.f);
    int i0 = (int)u, j0 = (int)v;
    int i1 = std::min(i0 + 1, N - 1), j1 = std::min(j0 + 1, N - 1);
    float fu = u - i0, fv = v - j0;
    auto tap = [&](int ch) {
        auto at = [&](int i, int j) { return g.px[((size_t)j * N + i) * 4 + ch] / 255.f; };
        return (at(i0, j0) * (1 - fu) + at(i1, j0) * fu) * (1 - fv) + (at(i0, j1) * (1 - fu) + at(i1, j1) * fu) * fv;
    };
    float r = tap(0);
    depth = r * r * 64.f;
    lag = tap(1) * 4.f * Lp;
}

/* Ocean sums at surface point p: sideways shift (x, y) and height (z). */
static V3 ocean_at(const OceanWave* wv, float Lp, float t, float px, float py, float depth, float lag) {
    V3 r = v3(0, 0, 0);
    float lagPh = 6.2831853f * lag / Lp;
    for (int i = 0; i < kOceanWaves; ++i) {
        const OceanWave& w = wv[i];
        float sh = std::clamp(depth / w.L / 0.3f, 0.f, 1.f);
        sh = sh * sh * (3.f - 2.f * sh);
        float a = w.a * sh;
        float ph = w.k * (w.dx * px + w.dy * py) - w.w * t + i * 1.7f + lagPh;
        float c = std::cos(ph), s = std::sin(ph);
        r.x += w.q * a * c * w.dx;
        r.y += w.q * a * c * w.dy;
        r.z += a * s;
    }
    return r;
}

/* The pond swells (filament_bridge.cpp, eyescireSwell): height at p. */
static float pond_at(const Entity& e, const WaterFrame& f, float t, float px, float py) {
    float amp = e.waterWave / 100.f * 0.6f;
    float speed = 0.2f + 1.6f * e.waterSpeed / 100.f;
    float cell = 2.f * std::max(f.hx, f.hy) / 128.f;
    float fr = e.waterFlowDir * 0.017453293f;
    float base = std::atan2(std::sin(fr), std::cos(fr));
    float h = 0.f;
    for (int i = 0; i < 4; ++i) {
        float ang = base + (i - 1.5f) * 0.55f;
        float L = 14.f / (1.f + i * 0.65f);
        float q = std::clamp((L / std::max(cell, 1e-3f) - 3.f) / 3.f, 0.f, 1.f);
        float keep = q * q * (3.f - 2.f * q);
        float k = 6.2831853f / L;
        float w = std::sqrt(9.8f * k) * speed;
        float a = amp * keep / (1.f + i * 0.6f);
        h += a * std::sin(k * (std::cos(ang) * px + std::sin(ang) * py) - w * t + i * 1.7f);
    }
    return h;
}

/* Scene y of the moving surface under scene x, z; false off the water.
   vel, when given, gets how the water there moves (scene px/s): the flow,
   a slow drift with an ocean's wind, and the to-and-fro of the waves. */
static bool water_height(const Entity& e, double sx, double sz, double& sy, float* vel = nullptr) {
    WaterFrame f;
    if (e.kind != "water" || !water_frame(e, f)) return false;
    float wx = (float)sx * kUnit, wz = -(float)sz * kUnit;
    float dx = wx - f.o.x, dz = wz - f.o.z;
    float det = f.x.x * f.y.z - f.x.z * f.y.x;
    if (std::fabs(det) < 1e-6f) return false;
    float px = (dx * f.y.z - dz * f.y.x) / det;
    float py = (f.x.x * dz - f.x.z * dx) / det;
    if (std::fabs(px) > f.hx || std::fabs(py) > f.hy) return false;
    float t = water_clock();
    float h;
    float vx = 0.f, vy = 0.f;   /* along the surface's axes, m/s */
    if (e.waterFlow > 0) {
        float fr = e.waterFlowDir * 0.017453293f;
        float sp = e.waterFlow / 100.f * 1.5f;
        vx += std::cos(fr) * sp;
        vy += std::sin(fr) * sp;
    }
    if (e.waterOcean) {
        OceanWave wv[kOceanWaves];
        float Lp, qTot;
        ocean_waves(e, wv, Lp, qTot);
        const ShoreGrid& sg = shore_grid(e, f, Lp);
        /* the water at p came from p0, pushed sideways by the waves */
        float ax = px, ay = py;
        V3 o = v3(0, 0, 0);
        float d = 64.f, l = 0.f;
        for (int it = 0; it < 6; ++it) {
            shore_at(sg, f, Lp, ax, ay, d, l);
            o = ocean_at(wv, Lp, t, ax, ay, d, l);
            ax = std::clamp(px - o.x, -f.hx, f.hx);
            ay = std::clamp(py - o.y, -f.hy, f.hy);
        }
        h = o.z;
        if (vel) {
            /* wind drift, and each wave carrying the water to and fro */
            float S = e.waterWave / 100.f;
            float wind = e.waterWind * 0.017453293f;
            vx += std::cos(wind) * 0.35f * S;
            vy += std::sin(wind) * 0.35f * S;
            float lagPh = 6.2831853f * l / Lp;
            for (int i = 0; i < kOceanWaves; ++i) {
                const OceanWave& w = wv[i];
                float q = std::clamp(d / w.L / 0.3f, 0.f, 1.f);
                float a = w.a * q * q * (3.f - 2.f * q);
                float ph = w.k * (w.dx * ax + w.dy * ay) - w.w * t + i * 1.7f + lagPh;
                float u = w.q * a * w.w * std::sin(ph);
                vx += u * w.dx;
                vy += u * w.dy;
            }
        }
    } else {
        h = pond_at(e, f, t, px, py);
    }
    V3 w = f.o + f.x * px + f.y * py + f.n * h;
    sy = -w.y / kUnit;
    if (vel) {
        V3 v = f.x * vx + f.y * vy;   /* render world, m/s */
        vel[0] = v.x / kUnit;
        vel[1] = -v.y / kUnit;
        vel[2] = -v.z / kUnit;
    }
    return true;
}

/* Splashes and ripples. Each water keeps its latest rings (where on the
   surface, when on the water clock, how strong and how big, and whether a
   splash or a wake ring); the renderer draws them as spreading rings with
   foam. A splash also throws a crown of droplets that fall back in. */
struct Ripple { float px, py, t0, str, size; int kind; };
static const int kRipMax = 24;
static std::unordered_map<int, std::vector<Ripple>> g_ripples;

/* Surface point (along the water's axes, m) under scene x, z. */
static bool water_local(const WaterFrame& f, double sx, double sz, float& px, float& py) {
    float wx = (float)sx * kUnit, wz = -(float)sz * kUnit;
    float dx = wx - f.o.x, dz = wz - f.o.z;
    float det = f.x.x * f.y.z - f.x.z * f.y.x;
    if (std::fabs(det) < 1e-6f) return false;
    px = (dx * f.y.z - dz * f.y.x) / det;
    py = (f.x.x * dz - f.x.z * dx) / det;
    return std::fabs(px) <= f.hx && std::fabs(py) <= f.hy;
}

static void ripple_add(const Entity& w, double sx, double sz, float str, float sizeM, int kind) {
    if (w.waterRipple <= 0 && w.waterSplash <= 0) return;
    WaterFrame f;
    float px, py;
    if (!water_frame(w, f) || !water_local(f, sx, sz, px, py)) return;
    auto& v = g_ripples[w.id];
    if ((int)v.size() >= kRipMax) v.erase(v.begin());
    v.push_back({ px, py, water_clock(), str, std::clamp(sizeM, 0.1f, 12.f), kind });
}

/* A soft round droplet for the spray. */
static int g_dropImg = 0;
static int drop_image() {
    if (g_dropImg && g.images.count(g_dropImg)) return g_dropImg;
    const int n = 16;
    std::vector<unsigned char> px((size_t)n * n * 4, 0);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            float dx = (x + 0.5f) / n * 2.f - 1.f, dy = (y + 0.5f) / n * 2.f - 1.f;
            float r = std::sqrt(dx * dx + dy * dy);
            float a = std::clamp(1.f - r, 0.f, 1.f);
            a = a * a * (3.f - 2.f * a);
            size_t i = ((size_t)y * n + x) * 4;
            px[i] = 235; px[i + 1] = 244; px[i + 2] = 250; px[i + 3] = (unsigned char)(a * 255.f);
        }
    g_dropImg = env_make_rgba_image(n, n, px);
    return g_dropImg;
}

/* A crown of droplets at scene x, surface y, z: thrown up and out by how
   hard and how big the hit was, gone once they fall back in. */
static void splash_spray(const Entity& w, double x, double wy, double z, float str, float sizePx) {
    if (!g.render3d || w.waterSplash <= 0) return;
    int img = drop_image();
    if (!img) return;
    float amt = w.waterSplash / 100.f;
    float big = std::clamp(sizePx / 64.f, 0.5f, 3.f);
    int n = std::clamp((int)((6.f + 44.f * str) * amt * std::sqrt(big)), 0, 70);
    float s = std::sqrt(std::clamp(str, 0.f, 2.f));
    for (int i = 0; i < n; ++i) {
        float ang = part_rnd() * 6.2831853f;
        float rr = sizePx * 0.35f * (0.6f + 0.5f * part_rnd());
        float out = (40.f + 110.f * part_rnd()) * s * (0.7f + 0.3f * big);
        float up = (90.f + 170.f * part_rnd()) * s * (0.7f + 0.3f * big);
        int before = part_slot();
        if (before < 0) break;
        part_spawn_vel(img, -4, (float)x + std::cos(ang) * rr, (float)wy - 2.f, (float)z + std::sin(ang) * rr,
                       (4.f + 8.f * part_rnd()) * std::clamp(big, 0.7f, 2.f),
                       std::cos(ang) * out, -up, std::sin(ang) * out, 1.6f,
                       225, 238, 248, 230, 0, 1, 0);
        g_part[before].killY = (float)wy + 3.f;
    }
}

/* Hands this water's rings, and the rain on it, to the renderer. */
static void ripples_send(const Entity& e) {
    if (!p_fb_water_ripples) return;
    float info[4] = { 0.f, 0.f, e.waterRipple / 100.f, e.waterSplash / 100.f };
    if (g_env.weather == 1) info[1] = std::clamp(g_env.weatherIntensity / 100.f, 0.f, 1.f);
    float v[kRipMax * 8];
    int n = 0;
    auto it = g_ripples.find(e.id);
    if (it != g_ripples.end()) {
        float now = water_clock();
        auto& rv = it->second;
        rv.erase(std::remove_if(rv.begin(), rv.end(), [&](const Ripple& r) {
            return now - r.t0 > 5.f || now < r.t0; }), rv.end());
        for (const Ripple& r : rv) {
            float* o = v + n * 8;
            o[0] = r.px; o[1] = r.py; o[2] = r.t0; o[3] = r.str;
            o[4] = r.size; o[5] = (float)r.kind; o[6] = 0.f; o[7] = 0.f;
            if (++n >= kRipMax) break;
        }
    }
    info[0] = (float)n;
    p_fb_water_ripples(v, n, info, 4);
}

/* Hands this water's waves to the renderer (after fb_water / fb_water_look). */
static void water_waves_send(const Entity& e) {
    ripples_send(e);
    if (!p_fb_water_waves) return;
    float hdr[4] = { water_clock(), 0.f, 0.f, 0.f };
    if (!e.waterOcean) { p_fb_water_waves(hdr, 4, nullptr, 0, nullptr, 0, 0); return; }
    WaterFrame f;
    if (!water_frame(e, f)) { p_fb_water_waves(hdr, 4, nullptr, 0, nullptr, 0, 0); return; }
    OceanWave wv[kOceanWaves];
    float Lp, qTot;
    ocean_waves(e, wv, Lp, qTot);
    const ShoreGrid& sg = shore_grid(e, f, Lp);
    float v[kOceanWaves * 8];
    for (int i = 0; i < kOceanWaves; ++i) {
        float* o = v + i * 8;
        o[0] = wv[i].dx; o[1] = wv[i].dy; o[2] = wv[i].k; o[3] = wv[i].w;
        o[4] = wv[i].a; o[5] = wv[i].q; o[6] = wv[i].L; o[7] = 0.f;
    }
    hdr[1] = 1.f; hdr[2] = Lp; hdr[3] = qTot;
    p_fb_water_waves(hdr, 4, v, kOceanWaves, sg.px.data(), kShoreN, sg.rev);
}
