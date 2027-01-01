/* Terrain (kind "terrain"): a height grid over the entity's box, and what
   the ground is made of.

   The box is the terrain's footprint (x .. x + w across, z .. z + depth into
   the scene) and its height range: a height of 0 is the bottom of the box
   (y + h), 1 is the top (y). Heights are a square grid of N x N samples
   (N = 65, 129, 257 or 513 by detail), corner to corner, stored as 16-bit
   values. Row j runs along +z, column i along +x.

   The ground has five layers: 0 grass, 1 dirt, 2 rock, 3 sand, 4 snow. Where
   nothing is painted the layers come from rules (rock on steep slopes, sand
   low down, snow high up, patches of dirt); painted weights (N x N x 5, 0..255
   each, summing to at most 255) cover the rules by how much is painted.

   Everything here works in scene px; render3d / Filament turn it into world
   units. Included by engine.cpp after the Entity definition. */

constexpr int kTerrLayers = 5;
static const int kTerrRes[4] = { 65, 129, 257, 513 };
static int g_terrRevSeq = 0;

static int terr_res_for(int detail) { return kTerrRes[std::clamp(detail, 0, 3)]; }
static int terr_depth(const Entity& e) { return e.depth > 0 ? e.depth : (e.w > 0 ? e.w : 1); }
static bool terr_ok(const Entity& e) {
    return e.kind == "terrain" && e.terrN >= 2 && e.terrH.size() == (size_t)e.terrN * e.terrN;
}
/* What changed since the layer weights were last worked out, by entity id:
   a rectangle of grid points, or everything. A brush marks only its circle,
   so a big terrain stays quick to sculpt. */
struct TerrDirty { bool all = true; int i0 = 0, j0 = 0, i1 = -1, j1 = -1, rev = -1; };   /* clean: !all, i1 < i0 */
static std::unordered_map<int, TerrDirty> g_terrDirty;

static void terr_touch(Entity& e, bool heights) {
    if (heights) e.terrRev = ++g_terrRevSeq;
    e.terrSplatRev = ++g_terrRevSeq;
    g_terrDirty[e.id].all = true;
}

/* As terr_touch, for a change inside grid points i0..i1, j0..j1. Slopes
   reach one point further, so the rectangle grows by one. */
static void terr_touch_rect(Entity& e, bool heights, int i0, int j0, int i1, int j1) {
    TerrDirty& d = g_terrDirty[e.id];
    if (heights) e.terrRev = ++g_terrRevSeq;
    e.terrSplatRev = ++g_terrRevSeq;
    if (d.all) return;   /* everything is due anyway */
    d.rev = e.terrSplatRev;   /* an undo in between brings back another rev: then all of it */
    bool fresh = d.i1 < d.i0;
    i0 -= 1; j0 -= 1; i1 += 1; j1 += 1;
    if (fresh) { d.i0 = i0; d.j0 = j0; d.i1 = i1; d.j1 = j1; }
    else { d.i0 = std::min(d.i0, i0); d.j0 = std::min(d.j0, j0); d.i1 = std::max(d.i1, i1); d.j1 = std::max(d.j1, j1); }
}

/* ---- sampling ---- */

static float terr_at(const Entity& e, int i, int j) {
    int N = e.terrN;
    i = std::clamp(i, 0, N - 1);
    j = std::clamp(j, 0, N - 1);
    return e.terrH[(size_t)j * N + i] * (1.f / 65535.f);
}

/* Height 0..1 at u, v in 0..1 (bilinear). */
static float terr_h01(const Entity& e, float u, float v) {
    if (!terr_ok(e)) return 0.f;
    int N = e.terrN;
    float x = std::clamp(u, 0.f, 1.f) * (N - 1), y = std::clamp(v, 0.f, 1.f) * (N - 1);
    int x0 = std::min((int)x, N - 2), y0 = std::min((int)y, N - 2);
    float fx = x - x0, fy = y - y0;
    float a = terr_at(e, x0, y0), b = terr_at(e, x0 + 1, y0);
    float c = terr_at(e, x0, y0 + 1), d = terr_at(e, x0 + 1, y0 + 1);
    return (a + (b - a) * fx) * (1 - fy) + (c + (d - c) * fx) * fy;
}

/* Surface y (scene px, y down) under scene x, z; false outside the footprint. */
static bool terr_surface_y(const Entity& e, float sx, float sz, float& y) {
    if (e.kind != "terrain" || e.w <= 0) return false;
    float u = (sx - e.x) / (float)e.w, v = (sz - e.z) / (float)terr_depth(e);
    if (u < 0.f || u > 1.f || v < 0.f || v > 1.f) return false;
    y = (float)(e.y + e.h) - terr_h01(e, u, v) * (float)e.h;
    return true;
}

/* Slope in degrees at grid point i, j. */
static float terr_slope_deg(const Entity& e, int i, int j) {
    int N = e.terrN;
    float cx = (float)e.w / (N - 1), cz = (float)terr_depth(e) / (N - 1);
    float gx = (terr_at(e, i + 1, j) - terr_at(e, i - 1, j)) * e.h / (2.f * cx);
    float gz = (terr_at(e, i, j + 1) - terr_at(e, i, j - 1)) * e.h / (2.f * cz);
    return std::atan(std::sqrt(gx * gx + gz * gz)) * 57.29578f;
}

/* ---- noise ---- */

static float terr_hash(int x, int y, int s) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + (uint32_t)s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return ((h ^ (h >> 16)) & 0xFFFFFF) / 16777216.f;
}
/* Gradient noise, about -1..1. */
static float terr_noise(float x, float y, int s) {
    int xi = (int)std::floor(x), yi = (int)std::floor(y);
    float fx = x - xi, fy = y - yi;
    auto grad = [&](int i, int j, float dx, float dy) {
        float a = terr_hash(i, j, s) * 6.2831853f;
        return std::cos(a) * dx + std::sin(a) * dy;
    };
    float ux = fx * fx * fx * (fx * (fx * 6 - 15) + 10), uy = fy * fy * fy * (fy * (fy * 6 - 15) + 10);
    float a = grad(xi, yi, fx, fy), b = grad(xi + 1, yi, fx - 1, fy);
    float c = grad(xi, yi + 1, fx, fy - 1), d = grad(xi + 1, yi + 1, fx - 1, fy - 1);
    return ((a + (b - a) * ux) * (1 - uy) + (c + (d - c) * ux) * uy) * 1.41f;
}
static float terr_fbm(float x, float y, int s, int oct, float gain) {
    float sum = 0.f, amp = 1.f, norm = 0.f;
    for (int o = 0; o < oct; ++o) {
        sum += amp * terr_noise(x, y, s + o * 31);
        norm += amp;
        amp *= gain;
        x = x * 2.03f + 17.1f;
        y = y * 2.03f + 3.7f;
    }
    return sum / norm;
}
static float terr_ridged(float x, float y, int s, int oct, float gain) {
    float sum = 0.f, amp = 1.f, norm = 0.f, w = 1.f;
    for (int o = 0; o < oct; ++o) {
        float n = 1.f - std::fabs(terr_noise(x, y, s + o * 31));
        n *= n;
        n *= w;
        w = std::clamp(n * 1.6f, 0.f, 1.f);
        sum += amp * n;
        norm += amp;
        amp *= gain;
        x = x * 2.03f + 17.1f;
        y = y * 2.03f + 3.7f;
    }
    return sum / norm;
}

/* ---- erosion ---- */

/* Rain drops that run downhill, picking up soil where they speed up and
   dropping it where they slow down, which carves gullies and fans out
   valley floors. h is N x N in px. Drops start in the cell box i0..i1,
   j0..j1 (all of it when i1 < i0). */
static void terr_erode(std::vector<float>& h, int N, float cellPx, int drops, uint32_t seed,
                       int i0 = 0, int j0 = 0, int i1 = -1, int j1 = -1) {
    if (i1 < i0) { i0 = 0; j0 = 0; i1 = N - 2; j1 = N - 2; }
    i0 = std::clamp(i0, 0, N - 2); i1 = std::clamp(i1, 0, N - 2);
    j0 = std::clamp(j0, 0, N - 2); j1 = std::clamp(j1, 0, N - 2);
    const float inertia = 0.05f, capK = 4.f, depositK = 0.3f, erodeK = 0.3f, evap = 0.02f, minSlope = 0.01f;
    const int life = 40;
    uint32_t st = seed * 2654435761u + 1u;
    auto rnd = [&]() { st ^= st << 13; st ^= st >> 17; st ^= st << 5; return (st & 0xFFFFFF) / 16777216.f; };
    auto H = [&](int i, int j) -> float& { return h[(size_t)j * N + i]; };
    for (int d = 0; d < drops; ++d) {
        float px = i0 + rnd() * (i1 - i0 + 1), py = j0 + rnd() * (j1 - j0 + 1);
        float dx = 0, dy = 0, speed = 1.f, water = 1.f, sed = 0.f;
        for (int step = 0; step < life; ++step) {
            int xi = (int)px, yi = (int)py;
            if (xi < 0 || yi < 0 || xi >= N - 1 || yi >= N - 1) break;
            float fx = px - xi, fy = py - yi;
            float a = H(xi, yi), b = H(xi + 1, yi), c = H(xi, yi + 1), e = H(xi + 1, yi + 1);
            float gx = (b - a) * (1 - fy) + (e - c) * fy, gy = (c - a) * (1 - fx) + (e - b) * fx;
            float hOld = (a + (b - a) * fx) * (1 - fy) + (c + (e - c) * fx) * fy;
            dx = dx * inertia - gx * (1 - inertia);
            dy = dy * inertia - gy * (1 - inertia);
            float len = std::sqrt(dx * dx + dy * dy);
            if (len < 1e-6f) break;
            dx /= len; dy /= len;
            float nx = px + dx, ny = py + dy;
            if (nx < 0 || ny < 0 || nx >= N - 1 || ny >= N - 1) break;
            int nxi = (int)nx, nyi = (int)ny;
            float nfx = nx - nxi, nfy = ny - nyi;
            float hNew = (H(nxi, nyi) * (1 - nfx) + H(nxi + 1, nyi) * nfx) * (1 - nfy)
                       + (H(nxi, nyi + 1) * (1 - nfx) + H(nxi + 1, nyi + 1) * nfx) * nfy;
            float dh = hNew - hOld;   /* height in px; slope per cell */
            float cap = std::max(-dh / cellPx, minSlope) * speed * water * capK * cellPx;
            auto spread = [&](float amt) {   /* + adds soil, - removes it */
                H(xi, yi) += amt * (1 - fx) * (1 - fy);
                H(xi + 1, yi) += amt * fx * (1 - fy);
                H(xi, yi + 1) += amt * (1 - fx) * fy;
                H(xi + 1, yi + 1) += amt * fx * fy;
            };
            if (sed > cap || dh > 0) {
                float drop = dh > 0 ? std::min(dh, sed) : (sed - cap) * depositK;
                sed -= drop;
                spread(drop);
            } else {
                float take = std::min((cap - sed) * erodeK, -dh);
                sed += take;
                spread(-take);
            }
            speed = std::sqrt(std::max(speed * speed + (-dh / cellPx) * 4.f, 0.01f));
            water *= 1.f - evap;
            px = nx; py = ny;
        }
    }
}

/* ---- heights in and out ---- */

static void terr_from_floats(Entity& e, const std::vector<float>& h01) {
    size_t n = (size_t)e.terrN * e.terrN;
    e.terrH.resize(n);
    for (size_t k = 0; k < n; ++k)
        e.terrH[k] = (uint16_t)std::lround(std::clamp(h01[k], 0.f, 1.f) * 65535.f);
}
static std::vector<float> terr_to_floats(const Entity& e) {
    std::vector<float> f(e.terrH.size());
    for (size_t k = 0; k < f.size(); ++k) f[k] = e.terrH[k] * (1.f / 65535.f);
    return f;
}

/* Hills from the generator settings: style 0 hills, 1 mountains, 2 plateaus,
   3 valleys, 4 island, 5 flat; rough 0..100 how much small detail; scale
   0..100 how big the features are; erode 0..100 how much rain has carved it. */
static void terr_generate(Entity& e) {
    int N = terr_res_for(e.terrDetail);
    e.terrN = N;
    std::vector<float> h((size_t)N * N, 0.f);
    int seed = e.terrSeed;
    float rough = e.terrRough / 100.f, scale = e.terrScale / 100.f;
    float freq = 5.5f - 4.5f * scale;   /* features across the whole terrain */
    float gain = 0.3f + 0.28f * rough;
    int oct = 4 + (int)std::lround(rough * 3.f);
    int style = std::clamp(e.terrStyle, 0, 5);
    if (style != 5) {
        for (int j = 0; j < N; ++j)
            for (int i = 0; i < N; ++i) {
                float x = (float)i / (N - 1), z = (float)j / (N - 1);
                float wx = terr_fbm(x * freq * 0.7f + 5.2f, z * freq * 0.7f + 1.3f, seed + 900, 3, 0.5f);
                float wz = terr_fbm(x * freq * 0.7f + 9.7f, z * freq * 0.7f + 2.8f, seed + 901, 3, 0.5f);
                float qx = x * freq + wx * 0.8f, qz = z * freq + wz * 0.8f;
                float v;
                if (style == 1) {
                    /* a few broad ridges, rounded by plain noise; peaks are
                       wide rather than needles */
                    float r = terr_ridged(qx * 0.55f, qz * 0.55f, seed, std::min(oct, 5), gain * 0.85f);
                    float b = terr_fbm(qx * 0.5f, qz * 0.5f, seed + 11, 3, 0.45f) * 0.5f + 0.5f;
                    v = r * 0.7f + b * 0.3f;
                    v = std::pow(std::max(v, 0.f), 1.25f);
                } else if (style == 3) {
                    /* rolling ground cut by winding river valleys (where a
                       broad noise crosses zero) */
                    float base = terr_fbm(qx * 0.6f, qz * 0.6f, seed, 4, gain) * 0.5f + 0.5f;
                    float d = std::fabs(terr_fbm(qx * 0.32f, qz * 0.32f, seed + 5, 2, 0.4f));
                    float ch = std::clamp(d / 0.28f, 0.f, 1.f);
                    ch = ch * ch * (3.f - 2.f * ch);
                    v = base * 0.35f + 0.65f * ch * (0.55f + 0.45f * base);
                } else if (style == 2) {
                    /* flat-topped mesas: a smooth base cut into a few steps
                       with steep risers, a little grain on top */
                    float b = terr_fbm(qx * 0.7f, qz * 0.7f, seed, 3, 0.45f) * 0.5f + 0.5f;
                    float s = b * 3.5f, fl = std::floor(s), f = s - fl;
                    f = std::clamp((f - 0.72f) / 0.28f, 0.f, 1.f);
                    f = f * f * (3.f - 2.f * f);
                    v = (fl + f) / 3.5f + 0.02f * terr_fbm(qx * 4.f, qz * 4.f, seed + 9, 3, 0.5f);
                } else {
                    /* hills: few octaves, so slopes stay walkable */
                    v = terr_fbm(qx * 0.75f, qz * 0.75f, seed, std::min(oct, 4), gain * 0.85f) * 0.5f + 0.5f;
                    if (style == 0) v = 0.5f * v + 0.5f * v * v * (3.f - 2.f * v);   /* rounder tops, wider bottoms */
                }
                if (style == 4) {
                    float dx = x - 0.5f, dz = z - 0.5f;
                    float r = std::sqrt(dx * dx + dz * dz) * 2.f + 0.2f * terr_fbm(x * 3.f, z * 3.f, seed + 3, 3, 0.5f);
                    float fall = 1.f - std::clamp((r - 0.35f) / 0.6f, 0.f, 1.f);
                    v = v * (0.35f + 0.65f * fall) * fall;
                }
                h[(size_t)j * N + i] = v;
            }
        float lo = 1e9f, hi = -1e9f;
        for (float v : h) { lo = std::min(lo, v); hi = std::max(hi, v); }
        float span = std::max(hi - lo, 1e-6f);
        for (float& v : h) v = style == 4 ? std::max(v, 0.f) / std::max(hi, 1e-6f) : (v - lo) / span;
        if (e.terrErode > 0) {
            float cell = (float)e.w / (N - 1);
            std::vector<float> px(h.size());
            for (size_t k = 0; k < h.size(); ++k) px[k] = h[k] * e.h;
            int drops = (int)((float)N * N * 1.2f * e.terrErode / 100.f);
            terr_erode(px, N, cell, drops, (uint32_t)seed + 77u);
            for (size_t k = 0; k < h.size(); ++k) h[k] = std::clamp(px[k] / std::max(e.h, 1), 0.f, 1.f);
        }
    }
    terr_from_floats(e, h);
    e.terrPaint.assign((size_t)N * N * kTerrLayers, 0);
    terr_touch(e, true);
}

/* A new detail level: heights and paint are resampled onto the new grid. */
static void terr_resample(Entity& e, int detail) {
    int N2 = terr_res_for(detail);
    e.terrDetail = std::clamp(detail, 0, 3);
    if (!terr_ok(e)) { terr_generate(e); return; }
    if (N2 == e.terrN) return;
    std::vector<uint16_t> h2((size_t)N2 * N2);
    std::vector<uint8_t> p2((size_t)N2 * N2 * kTerrLayers, 0);
    int N = e.terrN;
    bool paint = e.terrPaint.size() == (size_t)N * N * kTerrLayers;
    for (int j = 0; j < N2; ++j)
        for (int i = 0; i < N2; ++i) {
            float u = (float)i / (N2 - 1), v = (float)j / (N2 - 1);
            h2[(size_t)j * N2 + i] = (uint16_t)std::lround(terr_h01(e, u, v) * 65535.f);
            if (paint) {
                int si = std::clamp((int)std::lround(u * (N - 1)), 0, N - 1);
                int sj = std::clamp((int)std::lround(v * (N - 1)), 0, N - 1);
                for (int l = 0; l < kTerrLayers; ++l)
                    p2[((size_t)j * N2 + i) * kTerrLayers + l] = e.terrPaint[((size_t)sj * N + si) * kTerrLayers + l];
            }
        }
    e.terrN = N2;
    e.terrH.swap(h2);
    e.terrPaint.swap(p2);
    terr_touch(e, true);
}

/* ---- height map pictures ---- */

/* A gray picture of the land: white high, black low, 16-bit values. */
struct TerrMap {
    int w = 0, h = 0;
    bool coarse = false;   /* only 256 steps of height */
    std::vector<uint16_t> px;
};

/* Reads a picture file, or the square .raw / .r16 / .r8 files terrain
   programs write (no header, 16-bit low byte first, or 8-bit). "" when it
   went well, else what was wrong. */
static std::string terr_map_read(const std::vector<uint8_t>& file, const std::string& ext, TerrMap& m) {
    if (file.empty()) return "the file is missing or empty";
    if (ext == ".raw" || ext == ".r16" || ext == ".r8") {
        size_t n = file.size();
        auto side = [](size_t k) { size_t s = (size_t)std::llround(std::sqrt((double)k)); return s * s == k ? s : (size_t)0; };
        size_t wide = n % 2 == 0 ? side(n / 2) : 0, s = wide ? wide : side(n);
        if (s < 2 || s > 16384) return "a .raw height map has to be square, with 8 or 16 bits a point and no header";
        m.w = m.h = (int)s;
        m.coarse = !wide;
        m.px.resize(s * s);
        for (size_t k = 0; k < s * s; ++k)
            m.px[k] = wide ? (uint16_t)(file[k * 2] | (file[k * 2 + 1] << 8)) : (uint16_t)(file[k] * 257);
        return "";
    }
    int w = 0, h = 0, n = 0;
    if (file.size() > 0x7fffffff || !stbi_info_from_memory(file.data(), (int)file.size(), &w, &h, &n))
        return "this kind of file can not be read (use PNG, JPG, BMP, TGA, or a square .raw / .r16)";
    if (w < 2 || h < 2 || w > 16384 || h > 16384) return "the picture has to be 2 to 16384 pixels a side";
    stbi_us* px = stbi_load_16_from_memory(file.data(), (int)file.size(), &w, &h, &n, 1);
    if (!px) return "the picture is damaged";
    m.w = w; m.h = h;
    m.px.assign(px, px + (size_t)w * h);
    stbi_image_free(px);
    /* a 16-bit file can still hold only 8-bit heights */
    bool same = true, low0 = true;
    for (uint16_t v : m.px) {
        if ((v >> 8) != (v & 255)) same = false;
        if (v & 255) low0 = false;
        if (!same && !low0) break;
    }
    m.coarse = same || low0;
    return "";
}

/* One line of n values onto N points, corner to corner. Shrinking averages
   everything a point covers; growing draws a smooth curve through. */
struct TerrTap { int at; float k; };
static std::vector<std::vector<TerrTap>> terr_taps(int n, int N) {
    std::vector<std::vector<TerrTap>> out((size_t)N);
    double step = (double)(n - 1) / (N - 1);
    for (int i = 0; i < N; ++i) {
        double c = i * step;
        auto& t = out[(size_t)i];
        if (step > 1.0) {
            double sum = 0;
            for (int p = std::max(0, (int)std::ceil(c - step)); p <= std::min(n - 1, (int)std::floor(c + step)); ++p) {
                double k = 1.0 - std::fabs(p - c) / step;
                if (k > 0) { t.push_back({ p, (float)k }); sum += k; }
            }
            for (TerrTap& q : t) q.k = (float)(q.k / sum);
        } else {
            int p = std::min((int)c, n - 2);
            float f = (float)(c - p), f2 = f * f, f3 = f2 * f;
            const float k[4] = { -0.5f * f3 + f2 - 0.5f * f, 1.5f * f3 - 2.5f * f2 + 1.f,
                                 -1.5f * f3 + 2.f * f2 + 0.5f * f, 0.5f * f3 - 0.5f * f2 };
            for (int q = 0; q < 4; ++q) t.push_back({ std::clamp(p - 1 + q, 0, n - 1), k[q] });
        }
    }
    return out;
}

/* A little blur over the grid, `passes` times. With hold > 0 no point moves
   further than that from where it started. */
static void terr_soften(std::vector<float>& h, int N, int passes, float hold) {
    std::vector<float> was, t(h.size());
    if (hold > 0.f) was = h;
    for (int p = 0; p < passes; ++p) {
        for (int j = 0; j < N; ++j) {
            const float* a = &h[(size_t)j * N];
            float* o = &t[(size_t)j * N];
            o[0] = a[0]; o[N - 1] = a[N - 1];
            for (int i = 1; i < N - 1; ++i) o[i] = (a[i - 1] + 2.f * a[i] + a[i + 1]) * 0.25f;
        }
        for (int j = 0; j < N; ++j) {
            const float* b = &t[(size_t)j * N];
            const float* a = j > 0 ? b - N : b;
            const float* c = j < N - 1 ? b + N : b;
            float* o = &h[(size_t)j * N];
            if (j == 0 || j == N - 1) std::copy(b, b + N, o);
            else for (int i = 0; i < N; ++i) o[i] = (a[i] + 2.f * b[i] + c[i]) * 0.25f;
        }
        if (hold > 0.f)
            for (size_t k = 0; k < h.size(); ++k) h[k] = std::clamp(h[k], was[k] - hold, was[k] + hold);
    }
}

/* The hills become the picture's: its top edge is the far side, its left
   edge the left. full stretches the heights so the darkest point is the
   bottom of the box and the brightest the top; smooth 0..20 rounds the
   ground. The grid gets finer when the picture holds more than it can show.
   Clears the paint. */
static void terr_from_map(Entity& e, const TerrMap& m, bool full, int smooth) {
    int side = std::max(m.w, m.h), d = std::clamp(e.terrDetail, 0, 3);
    while (d < 3 && terr_res_for(d) < side && side >= terr_res_for(d + 1) * 3 / 4) ++d;
    e.terrDetail = d;
    int N = e.terrN = terr_res_for(d);
    auto tx = terr_taps(m.w, N), ty = terr_taps(m.h, N);
    std::vector<float> rows((size_t)m.h * N), h((size_t)N * N);
    for (int y = 0; y < m.h; ++y) {
        const uint16_t* src = &m.px[(size_t)y * m.w];
        for (int i = 0; i < N; ++i) {
            float v = 0.f;
            for (const TerrTap& t : tx[(size_t)i]) v += src[t.at] * t.k;
            rows[(size_t)y * N + i] = v * (1.f / 65535.f);
        }
    }
    for (int j = 0; j < N; ++j) {
        float* o = &h[(size_t)(N - 1 - j) * N];
        for (const TerrTap& t : ty[(size_t)j])
            for (int i = 0; i < N; ++i) o[i] += rows[(size_t)t.at * N + i] * t.k;
    }
    /* 256 heights make a staircase of a gentle slope: round it off without
       moving any point by more than half a step */
    if (m.coarse) terr_soften(h, N, 120, 0.5f / 255.f);
    terr_soften(h, N, std::clamp(smooth, 0, 20), 0.f);
    if (full) {
        auto r = std::minmax_element(h.begin(), h.end());
        float lo = *r.first, span = *r.second - lo;
        for (float& v : h) v = span > 1e-5f ? (v - lo) / span : 0.f;
    }
    terr_from_floats(e, h);
    e.terrPaint.assign((size_t)N * N * kTerrLayers, 0);
    terr_touch(e, true);
}

/* ---- what the ground is made of ---- */

/* Final weights of the five layers at every grid point, 0..255 each, as
   N x N x 8 bytes (grass, dirt, rock, sand / snow, 0, 0, 0). */
static void terr_splat(const Entity& e, std::vector<uint8_t>& out, int ri0 = 0, int rj0 = 0, int ri1 = 1 << 30, int rj1 = 1 << 30) {
    int N = e.terrN;
    bool part = ri0 > 0 || rj0 > 0 || ri1 < N - 1 || rj1 < N - 1;
    if (!part || out.size() != (size_t)N * N * 8) {
        out.assign((size_t)N * N * 8, 0);
        ri0 = rj0 = 0; ri1 = rj1 = N - 1;
    }
    ri0 = std::max(ri0, 0); rj0 = std::max(rj0, 0);
    ri1 = std::min(ri1, N - 1); rj1 = std::min(rj1, N - 1);
    if (!terr_ok(e)) return;
    bool paint = e.terrPaint.size() == (size_t)N * N * kTerrLayers;
    float rockS = (float)e.terrRockSlope, sandL = e.terrSandLevel / 100.f, snowL = e.terrSnowLevel / 100.f;
    float dirtK = e.terrDirt / 100.f;
    float px = (float)e.w / (N - 1);
    for (int j = rj0; j <= rj1; ++j)
        for (int i = ri0; i <= ri1; ++i) {
            float hn = terr_at(e, i, j);
            float sl = terr_slope_deg(e, i, j);
            float wx = (e.x + i * px) / 32.f, wz = (e.z + j * (float)terr_depth(e) / (N - 1)) / 32.f;   /* meters */
            float n1 = terr_noise(wx * 0.11f, wz * 0.11f, 5) * 0.5f + 0.5f;
            float n2 = terr_noise(wx * 0.4f, wz * 0.4f, 6);
            auto ss = [](float a, float b, float x) { float t = std::clamp((x - a) / (b - a), 0.f, 1.f); return t * t * (3 - 2 * t); };
            float w[kTerrLayers] = {};
            float left = 1.f;
            float rock = ss(rockS - 7.f + n2 * 4.f, rockS + 5.f + n2 * 4.f, sl);
            w[2] = rock * left; left -= w[2];
            if (snowL < 0.999f) {
                float sn = ss(snowL - 0.03f, snowL + 0.03f, hn + n2 * 0.025f) * (1.f - ss(rockS + 5.f, rockS + 25.f, sl));
                float take = sn * left; w[4] = take; left -= take;
            }
            if (sandL > 0.001f) {
                float sa = 1.f - ss(sandL - 0.015f, sandL + 0.015f, hn + n2 * 0.01f);
                float take = sa * left; w[3] = take; left -= take;
            }
            float dirt = dirtK * ss(0.55f, 0.72f, n1 + 0.15f * ss(rockS * 0.5f, rockS, sl));
            float take = std::min(dirt, 1.f) * left; w[1] = take; left -= take;
            w[0] = std::max(left, 0.f);
            size_t k = (size_t)j * N + i;
            float P = 0.f, pw[kTerrLayers] = {};
            if (paint) {
                for (int l = 0; l < kTerrLayers; ++l) { pw[l] = e.terrPaint[k * kTerrLayers + l] / 255.f; P += pw[l]; }
                P = std::min(P, 1.f);
            }
            for (int l = 0; l < kTerrLayers; ++l) {
                float f = w[l] * (1.f - P) + pw[l];
                out[k * 8 + l] = (uint8_t)std::lround(std::clamp(f, 0.f, 1.f) * 255.f);
            }
        }
}

/* How well grass grows at u, v (0..1): full on grass, thin on dirt, none on
   rock, sand or snow. */
static float terr_grass_at(const Entity& e, const std::vector<uint8_t>& splat, float u, float v) {
    int N = e.terrN;
    if (splat.size() != (size_t)N * N * 8) return 1.f;
    int i = std::clamp((int)std::lround(u * (N - 1)), 0, N - 1), j = std::clamp((int)std::lround(v * (N - 1)), 0, N - 1);
    const uint8_t* s = &splat[((size_t)j * N + i) * 8];
    return std::clamp((s[0] + 0.35f * s[1]) / 255.f, 0.f, 1.f);
}

/* ---- brushes ---- */

/* One dab at u, v (0..1). tool: 0 raise, 1 lower, 2 smooth, 3 flatten,
   4 noise, 5 erode, 6 path; 10..14 paint a layer, 15 paint back to the
   rules. radius in px, strength 0..100. target: the flatten / path height
   0..1 (updated for path). */
static void terr_brush(Entity& e, float u, float v, int tool, float radiusPx, float strength, float& target) {
    if (!terr_ok(e)) return;
    int N = e.terrN;
    float cu = u * (N - 1), cv = v * (N - 1);
    float ru = std::max(radiusPx / (float)e.w * (N - 1), 0.75f);
    float rv = std::max(radiusPx / (float)terr_depth(e) * (N - 1), 0.75f);
    int i0 = std::max(0, (int)std::floor(cu - ru)), i1 = std::min(N - 1, (int)std::ceil(cu + ru));
    int j0 = std::max(0, (int)std::floor(cv - rv)), j1 = std::min(N - 1, (int)std::ceil(cv + rv));
    float k = std::clamp(strength, 0.f, 100.f) / 100.f;
    auto fall = [&](int i, int j) {
        float du = (i - cu) / ru, dv = (j - cv) / rv;
        float d = std::sqrt(du * du + dv * dv);
        if (d >= 1.f) return 0.f;
        return 1.f - d * d * (3.f - 2.f * d);
    };
    if (tool >= 10) {
        if (e.terrPaint.size() != (size_t)N * N * kTerrLayers) e.terrPaint.assign((size_t)N * N * kTerrLayers, 0);
        int L = tool - 10;
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i) {
                float f = fall(i, j) * k * 0.35f;
                if (f <= 0.f) continue;
                uint8_t* p = &e.terrPaint[((size_t)j * N + i) * kTerrLayers];
                float w[kTerrLayers], sum = 0.f;
                for (int l = 0; l < kTerrLayers; ++l) w[l] = p[l] / 255.f;
                if (L >= kTerrLayers) {
                    for (int l = 0; l < kTerrLayers; ++l) w[l] *= 1.f - f;
                } else {
                    for (int l = 0; l < kTerrLayers; ++l) sum += w[l];
                    float add = (1.f - w[L]) * f;
                    w[L] += add;
                    /* the rest makes room, rules first */
                    float others = sum - p[L] / 255.f;
                    float room = std::max(w[L] + others - 1.f, 0.f);
                    if (others > 1e-5f && room > 0.f)
                        for (int l = 0; l < kTerrLayers; ++l) if (l != L) w[l] *= std::max(1.f - room / others, 0.f);
                }
                for (int l = 0; l < kTerrLayers; ++l) p[l] = (uint8_t)std::lround(std::clamp(w[l], 0.f, 1.f) * 255.f);
            }
        terr_touch_rect(e, false, i0, j0, i1, j1);
        return;
    }
    /* heights, in 0..1 */
    if (tool == 6 || tool == 3) {
        float c = terr_h01(e, u, v);
        if (target < 0.f) target = c;
        else if (tool == 6) target += (c - target) * 0.12f;   /* a path follows the land gently */
    }
    if (tool == 5) {
        std::vector<float> px = terr_to_floats(e);
        for (float& x : px) x *= e.h;
        int drops = std::max(1, (int)((i1 - i0 + 1) * (j1 - j0 + 1) * 0.6f * k));
        std::vector<float> before(px.begin(), px.end());
        terr_erode(px, N, (float)e.w / (N - 1), drops, (uint32_t)(g_terrRevSeq + 13), i0, j0, i1, j1);
        for (int j = 0; j < N; ++j)
            for (int i = 0; i < N; ++i) {
                size_t q = (size_t)j * N + i;
                if (px[q] == before[q]) continue;
                /* keep the change inside the brush, fading out at its edge */
                float f = std::max(fall(i, j), 0.f);
                float nv = before[q] + (px[q] - before[q]) * (0.35f + 0.65f * f);
                e.terrH[q] = (uint16_t)std::lround(std::clamp(nv / std::max(e.h, 1), 0.f, 1.f) * 65535.f);
            }
        terr_touch(e, true);
        return;
    }
    const float step = 0.006f;   /* raise / lower per dab at full strength, of the height range */
    std::vector<float> src;
    if (tool == 2) {
        src.resize((size_t)N * N);
        for (int j = std::max(0, j0 - 1); j <= std::min(N - 1, j1 + 1); ++j)
            for (int i = std::max(0, i0 - 1); i <= std::min(N - 1, i1 + 1); ++i) src[(size_t)j * N + i] = terr_at(e, i, j);
    }
    for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
            float f = fall(i, j);
            if (f <= 0.f) continue;
            float h = terr_at(e, i, j), nh = h;
            if (tool == 0) nh = h + step * k * f;
            else if (tool == 1) nh = h - step * k * f;
            else if (tool == 2) {
                float s = 0.f, wsum = 0.f;
                for (int dj = -1; dj <= 1; ++dj)
                    for (int di = -1; di <= 1; ++di) {
                        int a = std::clamp(i + di, 0, N - 1), b = std::clamp(j + dj, 0, N - 1);
                        float ww = (di == 0 && dj == 0) ? 4.f : (di == 0 || dj == 0 ? 2.f : 1.f);
                        s += src[(size_t)b * N + a] * ww;
                        wsum += ww;
                    }
                nh = h + (s / wsum - h) * std::min(1.f, 0.5f * k * f + 0.05f);
            } else if (tool == 3) nh = h + (target - h) * std::min(1.f, 0.3f * k * f);
            else if (tool == 6) {
                float fp = std::sqrt(f);   /* a flat bed with a soft edge */
                nh = h + (target - h) * std::min(1.f, 0.45f * k * fp);
            } else if (tool == 4) {
                float wx = (float)i * e.w / (N - 1) / 32.f, wz = (float)j * terr_depth(e) / (N - 1) / 32.f;
                float n = terr_fbm(wx * 0.5f, wz * 0.5f, 41 + e.terrSeed, 4, 0.5f);
                nh = h + n * step * 0.8f * k * f;
            }
            e.terrH[(size_t)j * N + i] = (uint16_t)std::lround(std::clamp(nh, 0.f, 1.f) * 65535.f);
        }
    terr_touch_rect(e, true, i0, j0, i1, j1);
}

/* ---- saving ---- */

static const char* kTerrB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
static std::string terr_b64(const std::vector<uint8_t>& b) {
    std::string s;
    s.reserve(b.size() * 4 / 3 + 4);
    size_t i = 0;
    for (; i + 2 < b.size(); i += 3) {
        uint32_t v = (b[i] << 16) | (b[i + 1] << 8) | b[i + 2];
        s += kTerrB64[v >> 18]; s += kTerrB64[(v >> 12) & 63]; s += kTerrB64[(v >> 6) & 63]; s += kTerrB64[v & 63];
    }
    if (i < b.size()) {
        uint32_t v = b[i] << 16;
        if (i + 1 < b.size()) v |= b[i + 1] << 8;
        s += kTerrB64[v >> 18]; s += kTerrB64[(v >> 12) & 63];
        if (i + 1 < b.size()) s += kTerrB64[(v >> 6) & 63];
    }
    return s;
}
static std::vector<uint8_t> terr_unb64(const std::string& s) {
    int map[256];
    for (int& m : map) m = -1;
    for (int k = 0; k < 64; ++k) map[(unsigned char)kTerrB64[k]] = k;
    std::vector<uint8_t> out;
    out.reserve(s.size() * 3 / 4);
    uint32_t acc = 0;
    int bits = 0;
    for (char c : s) {
        int v = map[(unsigned char)c];
        if (v < 0) continue;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back((uint8_t)((acc >> bits) & 255)); }
    }
    return out;
}
static void terr_put_var(std::vector<uint8_t>& b, uint32_t v) {
    while (v >= 128) { b.push_back((uint8_t)(v | 128)); v >>= 7; }
    b.push_back((uint8_t)v);
}
static bool terr_get_var(const std::vector<uint8_t>& b, size_t& p, uint32_t& v) {
    v = 0;
    for (int sh = 0; sh < 35; sh += 7) {
        if (p >= b.size()) return false;
        uint8_t c = b[p++];
        v |= (uint32_t)(c & 127) << sh;
        if (!(c & 128)) return true;
    }
    return false;
}

/* Heights: N, then each sample as the zigzag difference from the one before
   it (left, or above at a row start), which is small on smooth land. */
static std::string terr_encode_heights(const Entity& e) {
    if (!terr_ok(e)) return "";
    int N = e.terrN;
    std::vector<uint8_t> b;
    terr_put_var(b, (uint32_t)N);
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            int cur = e.terrH[(size_t)j * N + i];
            int pred = i > 0 ? e.terrH[(size_t)j * N + i - 1] : (j > 0 ? e.terrH[(size_t)(j - 1) * N] : 0);
            int d = (int16_t)(uint16_t)(cur - pred);
            terr_put_var(b, (uint32_t)((d << 1) ^ (d >> 31)));
        }
    return terr_b64(b);
}
static bool terr_decode_heights(Entity& e, const std::string& s) {
    std::vector<uint8_t> b = terr_unb64(s);
    size_t p = 0;
    uint32_t N = 0;
    if (!terr_get_var(b, p, N) || (N != 65 && N != 129 && N != 257 && N != 513)) return false;
    std::vector<uint16_t> h((size_t)N * N);
    for (uint32_t j = 0; j < N; ++j)
        for (uint32_t i = 0; i < N; ++i) {
            uint32_t z;
            if (!terr_get_var(b, p, z)) return false;
            int d = (int)(z >> 1) ^ -(int)(z & 1);
            int pred = i > 0 ? h[(size_t)j * N + i - 1] : (j > 0 ? h[(size_t)(j - 1) * N] : 0);
            h[(size_t)j * N + i] = (uint16_t)(pred + d);
        }
    e.terrN = (int)N;
    e.terrH.swap(h);
    for (int d = 0; d < 4; ++d) if (kTerrRes[d] == (int)N) e.terrDetail = d;
    return true;
}
/* Paint: each layer as runs of (value, length). Empty when nothing is painted. */
static std::string terr_encode_paint(const Entity& e) {
    size_t n = (size_t)e.terrN * e.terrN;
    if (e.terrPaint.size() != n * kTerrLayers) return "";
    bool any = false;
    for (uint8_t v : e.terrPaint) if (v) { any = true; break; }
    if (!any) return "";
    std::vector<uint8_t> b;
    for (int l = 0; l < kTerrLayers; ++l) {
        size_t i = 0;
        while (i < n) {
            uint8_t v = e.terrPaint[i * kTerrLayers + l];
            size_t run = 1;
            while (i + run < n && e.terrPaint[(i + run) * kTerrLayers + l] == v) ++run;
            b.push_back(v);
            terr_put_var(b, (uint32_t)run);
            i += run;
        }
    }
    return terr_b64(b);
}
static void terr_decode_paint(Entity& e, const std::string& s) {
    size_t n = (size_t)e.terrN * e.terrN;
    e.terrPaint.assign(n * kTerrLayers, 0);
    if (s.empty()) return;
    std::vector<uint8_t> b = terr_unb64(s);
    size_t p = 0;
    for (int l = 0; l < kTerrLayers; ++l) {
        size_t i = 0;
        while (i < n && p < b.size()) {
            uint8_t v = b[p++];
            uint32_t run;
            if (!terr_get_var(b, p, run)) return;
            for (uint32_t r = 0; r < run && i < n; ++r, ++i) e.terrPaint[i * kTerrLayers + l] = v;
        }
    }
}

/* The layer weights of a terrain, worked out once per change. */
struct TerrSplatCache { int rev = -1; int n = 0; int w = 0, h = 0, depth = 0; std::vector<uint8_t> data; };
static std::unordered_map<int, TerrSplatCache> g_terrSplat;
static const std::vector<uint8_t>& terr_splat_cached(const Entity& e) {
    TerrSplatCache& c = g_terrSplat[e.id];
    bool sized = c.w != e.w || c.h != e.h || c.depth != e.depth;   /* other slopes, so rock elsewhere */
    if (c.rev != e.terrSplatRev || c.n != e.terrN || sized) {
        TerrDirty& d = g_terrDirty[e.id];
        if (sized) d.all = true;
        if (!d.all && c.n == e.terrN && c.rev >= 0 && d.i1 >= d.i0 && d.rev == e.terrSplatRev) terr_splat(e, c.data, d.i0, d.j0, d.i1, d.j1);
        else terr_splat(e, c.data);
        d.all = false; d.i0 = 0; d.i1 = -1;   /* clean */
        c.rev = e.terrSplatRev;
        c.n = e.terrN;
        c.w = e.w; c.h = e.h; c.depth = e.depth;
    }
    return c.data;
}
