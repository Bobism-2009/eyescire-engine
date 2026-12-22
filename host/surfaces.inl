/* Built-in surfaces (Filament): brick, stone, cobblestone, concrete,
   plaster, wood, tiles, metal, rusty metal, rock, fabric and gravel. Each
   is drawn once by the engine into a seamless 512 x 512 set of maps: color,
   normal, roughness, metal, height and ambient occlusion. Wear adds dirt in
   the cracks, chips, stains and more variation. A set is kept for each
   surface and wear step, shared by every object that uses it.

   Included from render3d.inl (namespace r3d), after EntMapSet. */

namespace surf {

static const int N = 512;

static inline uint32_t hash3(int x, int y, int s) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + (uint32_t)s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
static inline float h01(int x, int y, int s) { return (hash3(x, y, s) & 0xffffff) / 16777215.f; }
static inline int wrap(int i, int p) { i %= p; return i < 0 ? i + p : i; }
static inline float fract(float v) { return v - std::floor(v); }
static inline float smooth(float a, float b, float x) {
    float t = std::clamp((x - a) / (b - a), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}
static inline float mixf(float a, float b, float t) { return a + (b - a) * t; }

/* Value noise over the tile, px cells across and py down, wrapping, so the
   picture repeats with no seam. u, v in 0..1. */
static float vnoise(float u, float v, int px, int py, int seed) {
    float x = u * px, y = v * py;
    int xi = (int)std::floor(x), yi = (int)std::floor(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3.f - 2.f * fx);
    fy = fy * fy * (3.f - 2.f * fy);
    int x0 = wrap(xi, px), x1 = wrap(xi + 1, px), y0 = wrap(yi, py), y1 = wrap(yi + 1, py);
    float a = h01(x0, y0, seed), b = h01(x1, y0, seed), c = h01(x0, y1, seed), d = h01(x1, y1, seed);
    return mixf(mixf(a, b, fx), mixf(c, d, fx), fy);
}
static float fbm(float u, float v, int px, int py, int oct, int seed) {
    float sum = 0.f, amp = 0.5f, tot = 0.f;
    for (int i = 0; i < oct; ++i) {
        sum += amp * vnoise(u, v, px, py, seed + i * 131);
        tot += amp;
        amp *= 0.5f;
        px *= 2; py *= 2;
    }
    return sum / tot;
}
static float fbm(float u, float v, int p, int oct, int seed) { return fbm(u, v, p, p, oct, seed); }

/* Cells (stones, pebbles): distance to the nearest and second nearest
   point in cell units, and which cell. p cells across, wrapping. */
struct Vor { float f1, f2; int cx, cy; };
static Vor voronoi(float u, float v, int p, int seed, float jitter) {
    float x = u * p, y = v * p;
    int xi = (int)std::floor(x), yi = (int)std::floor(y);
    Vor r{ 9.f, 9.f, 0, 0 };
    for (int j = -2; j <= 2; ++j)
        for (int i = -2; i <= 2; ++i) {
            int cx = xi + i, cy = yi + j;
            int wx = wrap(cx, p), wy = wrap(cy, p);
            float px = cx + 0.5f + (h01(wx, wy, seed) - 0.5f) * jitter;
            float py = cy + 0.5f + (h01(wx, wy, seed + 7) - 0.5f) * jitter;
            float dx = px - x, dy = py - y;
            float d = std::sqrt(dx * dx + dy * dy);
            if (d < r.f1) { r.f2 = r.f1; r.f1 = d; r.cx = wx; r.cy = wy; }
            else if (d < r.f2) r.f2 = d;
        }
    return r;
}

struct Px { float r, g, b, h, rough, metal; };

static inline void col(Px& o, float r, float g, float b) { o.r = r; o.g = g; o.b = b; }
static inline void shade(Px& o, float k) { o.r *= k; o.g *= k; o.b *= k; }
static inline void blend(Px& o, float r, float g, float b, float t) {
    o.r = mixf(o.r, r, t); o.g = mixf(o.g, g, t); o.b = mixf(o.b, b, t);
}

/* One pixel of a surface. w is wear 0..1. Colors are sRGB 0..1, height
   0..1 (1 is the top). */
static Px sample(int kind, float u, float v, float w) {
    Px o{ 0.5f, 0.5f, 0.5f, 0.5f, 0.8f, 0.f };
    switch (kind) {
    case 1: {   /* brick: running bond, 8 courses of 4 */
        int row = (int)std::floor(v * 8.f);
        float bx = u * 4.f + ((row & 1) ? 0.5f : 0.f);
        int colI = wrap((int)std::floor(bx), 4);
        float fx = fract(bx), fy = fract(v * 8.f);
        float edge = std::min(std::min(fx, 1.f - fx) * 2.f, std::min(fy, 1.f - fy));
        edge += (fbm(u, v, 24, 3, 11) - 0.5f) * (0.05f + 0.12f * w);
        const float mw = 0.07f;
        float hb = h01(colI, wrap(row, 8), 3), hb2 = h01(colI, wrap(row, 8), 5);
        float mott = fbm(u, v, 16, 4, 21);
        if (edge < mw) {
            col(o, 0.58f, 0.56f, 0.52f);
            shade(o, 0.85f + 0.2f * fbm(u, v, 64, 2, 31) - 0.25f * w);
            o.h = 0.12f + 0.08f * fbm(u, v, 96, 2, 33);
            o.rough = 0.95f;
        } else {
            col(o, 0.47f, 0.22f, 0.16f);
            blend(o, 0.56f, 0.36f, 0.27f, hb * 0.7f);
            blend(o, 0.3f, 0.16f, 0.13f, hb2 * hb2 * 0.6f);
            shade(o, 0.78f + 0.3f * hb2);
            shade(o, 0.85f + 0.3f * mott);
            /* soot and stains, more with wear */
            float soot = smooth(0.55f, 0.8f, fbm(u, v, 3, 4, 41)) * w;
            shade(o, 1.f - 0.45f * soot);
            o.h = 0.45f + 0.4f * smooth(mw, mw + 0.12f, edge) + 0.1f * fbm(u, v, 48, 3, 51);
            /* pits */
            Vor pv = voronoi(u, v, 48, 61, 1.f);
            if (pv.f1 < 0.14f && h01(pv.cx, pv.cy, 63) > 0.9f - 0.25f * w) {
                o.h -= 0.1f * (1.f - pv.f1 / 0.14f);
                shade(o, 0.88f);
            }
            o.rough = 0.82f;
        }
        break;
    }
    case 2:     /* stone wall: irregular blocks set in mortar */
    case 3: {   /* cobblestone: rounder stones, dark gaps */
        bool cob = kind == 3;
        Vor c = voronoi(u, v, cob ? 7 : 5, cob ? 71 : 81, cob ? 0.75f : 0.95f);
        float edge = (c.f2 - c.f1) * 0.5f + (fbm(u, v, 20, 3, 83) - 0.5f) * 0.05f;
        float gap = cob ? 0.045f : 0.05f;
        float hs = h01(c.cx, c.cy, 85), hs2 = h01(c.cx, c.cy, 87);
        if (edge < gap) {
            if (cob) { col(o, 0.2f, 0.17f, 0.14f); o.rough = 1.f; }
            else { col(o, 0.44f, 0.42f, 0.38f); o.rough = 0.95f; }
            shade(o, 0.8f + 0.3f * fbm(u, v, 64, 2, 89) - 0.2f * w);
            o.h = 0.05f + 0.08f * fbm(u, v, 64, 2, 91);
        } else {
            if (cob) col(o, 0.42f, 0.43f, 0.45f);
            else col(o, 0.5f, 0.48f, 0.45f);
            blend(o, 0.58f, 0.52f, 0.43f, hs * (cob ? 0.5f : 0.8f));
            shade(o, 0.7f + 0.45f * hs2);
            shade(o, 0.82f + 0.3f * fbm(u, v, 24, 4, 93));
            float dome = smooth(gap, gap + (cob ? 0.3f : 0.18f), edge);
            o.h = 0.25f + (cob ? 0.65f * std::sqrt(dome) : 0.55f * dome)
                + 0.12f * fbm(u, v, 32, 4, 95);
            o.rough = cob ? 0.55f + 0.3f * (1.f - dome) : 0.8f;
            /* moss and dirt toward the gaps */
            float moss = (1.f - smooth(gap, gap + 0.12f, edge)) * smooth(0.45f, 0.7f, fbm(u, v, 6, 3, 97)) * w;
            blend(o, 0.3f, 0.36f, 0.16f, moss * 0.8f);
        }
        break;
    }
    case 4: {   /* concrete: stains, pores, hairline cracks */
        float big = fbm(u, v, 3, 5, 101);
        col(o, 0.56f, 0.56f, 0.54f);
        shade(o, 0.82f + 0.3f * big);
        float streak = fbm(u, v, 12, 2, 4, 103);
        shade(o, 1.f - 0.25f * w * smooth(0.5f, 0.8f, streak));
        o.h = 0.55f + 0.12f * fbm(u, v, 6, 4, 105) + 0.05f * fbm(u, v, 96, 2, 107);
        Vor pv = voronoi(u, v, 40, 109, 1.f);
        if (pv.f1 < 0.16f && h01(pv.cx, pv.cy, 111) > 0.55f) {
            o.h -= 0.25f * (1.f - pv.f1 / 0.16f);
            shade(o, 0.8f);
        }
        Vor cr = voronoi(u, v, 3, 113, 1.f);
        float ce = cr.f2 - cr.f1;
        if (ce < 0.012f && fbm(u, v, 4, 2, 115) > 0.74f - 0.22f * w) {
            o.h -= 0.25f * (1.f - ce / 0.012f);
            shade(o, 0.7f);
        }
        o.rough = 0.88f + 0.08f * big;
        break;
    }
    case 5: {   /* plaster: trowel swirls, fine grain */
        float t = fbm(u, v, 5, 5, 121);
        float sw = 1.f - std::fabs(t * 2.f - 1.f);
        col(o, 0.84f, 0.82f, 0.77f);
        shade(o, 0.93f + 0.08f * sw);
        float stain = smooth(0.55f, 0.85f, fbm(u, v, 2, 4, 123)) * w;
        blend(o, 0.62f, 0.56f, 0.45f, stain * 0.5f);
        o.h = 0.45f + 0.35f * sw + 0.06f * fbm(u, v, 128, 2, 125);
        Vor cr = voronoi(u, v, 4, 127, 1.f);
        if (cr.f2 - cr.f1 < 0.015f && fbm(u, v, 3, 2, 129) > 0.75f - 0.3f * w) {
            o.h -= 0.3f;
            shade(o, 0.7f);
        }
        o.rough = 0.9f;
        break;
    }
    case 6: {   /* wood planks: 6 rows, two boards to a row */
        int row = (int)std::floor(v * 6.f);
        float fy = fract(v * 6.f);
        float off = h01(wrap(row, 6), 0, 131);
        float bx = fract(u + off) * 2.f;
        int board = (int)std::floor(bx);
        float fx = fract(bx);
        int id = wrap(row, 6) * 2 + board;
        /* distance to the board's ends and sides, in tile widths */
        float ex = std::min(fx, 1.f - fx) * 0.5f;
        float ey = std::min(fy, 1.f - fy) / 6.f;
        float seam = std::min(ex, ey);
        float hb = h01(id, 1, 133), hb2 = h01(id, 2, 135);
        float grainN = vnoise(u, v, 3, 18, 137 + id) * 2.f + vnoise(u, v, 8, 48, 139) * 0.6f;
        float rings = 0.5f + 0.5f * std::sin(6.2831853f * (fy * (6.f + 6.f * hb) + grainN + hb2 * 4.f));
        float fine = vnoise(u, v, 4, 256, 141);
        col(o, 0.6f, 0.42f, 0.25f);
        blend(o, 0.42f, 0.27f, 0.15f, hb * 0.8f);
        shade(o, 0.78f + 0.22f * rings + 0.08f * fine);
        o.h = 0.7f + 0.08f * rings + 0.04f * fine - 0.08f * std::pow(std::fabs(fy * 2.f - 1.f), 4.f);
        o.rough = 0.5f + 0.15f * rings + 0.25f * w * fbm(u, v, 6, 3, 143);
        if (seam < 0.0035f) {
            o.h = 0.1f;
            shade(o, 0.35f);
            o.rough = 0.95f;
        }
        float scuff = smooth(0.6f, 0.85f, fbm(u, v, 8, 4, 145)) * w;
        blend(o, 0.66f, 0.58f, 0.48f, scuff * 0.35f);
        break;
    }
    case 7: {   /* ceramic tiles, 4 x 4, glossy, grout lines */
        float tx = u * 4.f, ty = v * 4.f;
        int ix = wrap((int)std::floor(tx), 4), iy = wrap((int)std::floor(ty), 4);
        float fx = fract(tx), fy = fract(ty);
        float edge = std::min(std::min(fx, 1.f - fx), std::min(fy, 1.f - fy));
        const float gw = 0.035f;
        if (edge < gw) {
            col(o, 0.62f, 0.6f, 0.56f);
            shade(o, 0.9f + 0.15f * fbm(u, v, 64, 2, 151) - 0.4f * w);
            o.h = 0.15f;
            o.rough = 0.9f;
        } else {
            float ht = h01(ix, iy, 153);
            col(o, 0.88f, 0.88f, 0.86f);
            shade(o, 0.95f + 0.06f * ht);
            o.h = 0.55f + 0.4f * smooth(gw, gw + 0.07f, edge) + 0.02f * fbm(u, v, 32, 2, 155);
            o.rough = 0.1f + 0.08f * fbm(u, v, 16, 2, 157) + 0.25f * w * fbm(u, v, 8, 3, 159);
            Vor cr = voronoi(u, v, 6, 161, 1.f);
            if (cr.f2 - cr.f1 < 0.02f && h01(ix, iy, 163) > 1.f - 0.25f * w) {
                o.h -= 0.15f;
                shade(o, 0.55f);
                o.rough = 0.8f;
            }
        }
        break;
    }
    case 8:     /* metal plates with rivets */
    case 9: {   /* rusty metal: the same plates, rusting */
        float tx = u * 2.f, ty = v * 2.f;
        int ix = wrap((int)std::floor(tx), 2), iy = wrap((int)std::floor(ty), 2);
        float fx = fract(tx), fy = fract(ty);
        float edge = std::min(std::min(fx, 1.f - fx), std::min(fy, 1.f - fy));
        float brushed = vnoise(u, v, 2, 384, 171 + ix + iy * 2) * 0.7f + vnoise(u, v, 4, 768, 173) * 0.3f;
        float hp = h01(ix, iy, 175);
        col(o, 0.6f, 0.61f, 0.63f);
        shade(o, 0.88f + 0.12f * hp + 0.08f * brushed);
        o.metal = 1.f;
        o.rough = 0.28f + 0.12f * brushed;
        o.h = 0.65f - 0.05f * (1.f - smooth(0.f, 0.5f, edge));
        if (edge < 0.008f) {
            o.h = 0.15f;
            shade(o, 0.4f);
            o.rough = 0.7f;
        }
        /* rivets along each plate's edges */
        float rx = (fx < 0.5f ? fx : 1.f - fx), ry = (fy < 0.5f ? fy : 1.f - fy);
        float inset = 0.045f;
        float along = 0.f, across = 0.f;
        if (std::fabs(rx - inset) < 0.03f) { across = rx - inset; along = fy; }
        else if (std::fabs(ry - inset) < 0.03f) { across = ry - inset; along = fx; }
        if (along > 0.f) {
            /* eight rivets to an edge; distances in plate widths */
            float k = (fract(along * 8.f) - 0.5f) / 8.f;
            float d = std::sqrt(across * across + k * k);
            float rr = 0.016f;
            if (d < rr && along > 0.04f && along < 0.96f) {
                float dome = std::sqrt(std::max(0.f, 1.f - (d / rr) * (d / rr)));
                o.h = std::max(o.h, 0.65f + 0.35f * dome);
                o.rough = 0.35f;
            }
        }
        /* grime in the seams and smudges */
        float grime = smooth(0.5f, 0.85f, fbm(u, v, 6, 4, 177)) * w;
        shade(o, 1.f - 0.3f * grime);
        o.rough = mixf(o.rough, 0.7f, grime * 0.6f);
        if (kind == 9) {
            float rn = fbm(u, v, 4, 5, 179);
            float amt = 0.74f - 0.42f * w - 0.1f * (1.f - smooth(0.f, 0.1f, edge));
            float rust = smooth(amt, amt + 0.08f, rn);
            if (rust > 0.f) {
                float rc = fbm(u, v, 24, 3, 181);
                Px r{};
                col(r, 0.33f, 0.16f, 0.08f);
                blend(r, 0.5f, 0.27f, 0.12f, rc);
                shade(r, 0.75f + 0.35f * fbm(u, v, 64, 2, 183));
                o.r = mixf(o.r, r.r, rust); o.g = mixf(o.g, r.g, rust); o.b = mixf(o.b, r.b, rust);
                o.metal = mixf(o.metal, 0.f, rust);
                o.rough = mixf(o.rough, 0.92f, rust);
                o.h += rust * (0.05f + 0.1f * fbm(u, v, 48, 3, 185));
            }
        }
        break;
    }
    case 10: {  /* rock: ridged, cracked, banded */
        float rdg = 0.f, amp = 0.5f, tot = 0.f;
        int p = 3;
        for (int i = 0; i < 6; ++i) {
            float n = 1.f - std::fabs(vnoise(u, v, p, p, 191 + i * 17) * 2.f - 1.f);
            rdg += n * n * amp; tot += amp; amp *= 0.5f; p *= 2;
        }
        rdg /= tot;
        float band = 0.5f + 0.5f * std::sin(6.2831853f * (v * 5.f + fbm(u, v, 4, 3, 193) * 1.5f));
        col(o, 0.5f, 0.47f, 0.43f);
        blend(o, 0.42f, 0.38f, 0.34f, band * 0.6f);
        shade(o, 0.7f + 0.45f * rdg);
        o.h = 0.2f + 0.7f * rdg;
        Vor cr = voronoi(u, v, 4, 195, 1.f);
        float ce = cr.f2 - cr.f1;
        if (ce < 0.03f) {
            float k = 1.f - ce / 0.03f;
            o.h -= 0.35f * k;
            shade(o, 1.f - 0.45f * k);
        }
        float lichen = smooth(0.6f, 0.75f, fbm(u, v, 8, 4, 197)) * w * smooth(0.4f, 0.7f, rdg);
        blend(o, 0.6f, 0.62f, 0.38f, lichen * 0.7f);
        o.rough = 0.82f;
        break;
    }
    case 11: {  /* fabric: plain weave */
        const float T = 96.f;
        float x = u * T, y = v * T;
        int ix = (int)std::floor(x), iy = (int)std::floor(y);
        float fx = fract(x), fy = fract(y);
        bool warpTop = ((ix + iy) & 1) == 0;
        float warp = std::sin(3.14159f * fx), weft = std::sin(3.14159f * fy);
        float hw = warpTop ? 0.55f + 0.45f * warp * (0.6f + 0.4f * weft) : 0.35f * warp;
        float hf = warpTop ? 0.35f * weft : 0.55f + 0.45f * weft * (0.6f + 0.4f * warp);
        float th = std::max(hw, hf);
        float fib = vnoise(u, v, 512, 64, 201);
        col(o, 0.72f, 0.71f, 0.69f);
        shade(o, 0.75f + 0.25f * th + 0.06f * fib + 0.05f * (h01(wrap(ix, (int)T), 0, 203) - 0.5f));
        float soil = smooth(0.55f, 0.85f, fbm(u, v, 4, 4, 205)) * w;
        shade(o, 1.f - 0.3f * soil);
        o.h = 0.2f + 0.7f * th;
        o.rough = 0.95f;
        break;
    }
    case 12: {  /* gravel: small mixed pebbles */
        Vor c = voronoi(u, v, 18, 211, 0.9f);
        float edge = (c.f2 - c.f1) * 0.5f;
        float hs = h01(c.cx, c.cy, 213), hs2 = h01(c.cx, c.cy, 215);
        static const float pal[5][3] = { { 0.55f, 0.53f, 0.5f }, { 0.62f, 0.56f, 0.46f },
                                         { 0.4f, 0.38f, 0.36f }, { 0.5f, 0.42f, 0.34f },
                                         { 0.68f, 0.66f, 0.62f } };
        const float* pc = pal[(int)(hs * 4.999f)];
        col(o, pc[0], pc[1], pc[2]);
        shade(o, 0.75f + 0.35f * hs2);
        shade(o, 0.88f + 0.2f * fbm(u, v, 64, 2, 217));
        float dome = smooth(0.02f, 0.22f, edge);
        o.h = 0.1f + 0.85f * std::sqrt(dome) * (0.75f + 0.25f * hs2);
        o.rough = 0.7f;
        if (edge < 0.02f) {
            col(o, 0.18f, 0.16f, 0.14f);
            o.rough = 1.f;
        }
        float dust = (1.f - dome) * w;
        blend(o, 0.5f, 0.45f, 0.38f, dust * 0.5f);
        break;
    }
    default: break;
    }
    o.h = std::clamp(o.h, 0.f, 1.f);
    return o;
}

/* How steep each surface's bumps are in its normal map. */
static float bump_of(int kind) {
    static const float k[13] = { 0.f, 7.f, 7.f, 7.f, 4.f, 4.f, 4.f, 6.f, 5.f, 6.f, 7.f, 3.f, 7.f };
    return (kind >= 0 && kind < 13) ? k[kind] : 5.f;
}

/* Box blur that wraps, for the AO. */
static void blur(const std::vector<float>& in, std::vector<float>& out, int r) {
    std::vector<float> tmp(in.size());
    float inv = 1.f / (2 * r + 1);
    for (int y = 0; y < N; ++y) {
        float acc = 0.f;
        for (int i = -r; i <= r; ++i) acc += in[(size_t)y * N + wrap(i, N)];
        for (int x = 0; x < N; ++x) {
            tmp[(size_t)y * N + x] = acc * inv;
            acc += in[(size_t)y * N + wrap(x + r + 1, N)] - in[(size_t)y * N + wrap(x - r, N)];
        }
    }
    out.assign(in.size(), 0.f);
    for (int x = 0; x < N; ++x) {
        float acc = 0.f;
        for (int i = -r; i <= r; ++i) acc += tmp[(size_t)wrap(i, N) * N + x];
        for (int y = 0; y < N; ++y) {
            out[(size_t)y * N + x] = acc * inv;
            acc += tmp[(size_t)wrap(y + r + 1, N) * N + x] - tmp[(size_t)wrap(y - r, N) * N + x];
        }
    }
}

static inline unsigned char to8(float v) {
    return (unsigned char)std::clamp((int)(v * 255.f + 0.5f), 0, 255);
}

static void gray(MapImg& m, const std::vector<float>& v) {
    m.w = m.h = N;
    m.rgb.resize((size_t)N * N * 3);
    for (size_t i = 0; i < v.size(); ++i) m.rgb[i * 3] = m.rgb[i * 3 + 1] = m.rgb[i * 3 + 2] = to8(v[i]);
}

/* Draws one surface into out. Rows run bottom to top like the other maps. */
static void build(int kind, float wear, EntMapSet& out) {
    const size_t n = (size_t)N * N;
    std::vector<float> R(n), G(n), B(n), H(n), Ro(n), Me(n);
    /* rows split over the cores: a surface is ready in a fraction of a second */
    auto rows = [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < N; ++x) {
                Px p = sample(kind, (x + 0.5f) / N, (y + 0.5f) / N, wear);
                size_t i = (size_t)y * N + x;
                R[i] = p.r; G[i] = p.g; B[i] = p.b; H[i] = p.h; Ro[i] = p.rough; Me[i] = p.metal;
            }
    };
    int nt = (int)std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
    std::vector<std::thread> pool;
    for (int t = 1; t < nt; ++t) pool.emplace_back(rows, N * t / nt, N * (t + 1) / nt);
    rows(0, N / nt);
    for (std::thread& th : pool) th.join();
    /* AO from how far each spot sits below what is around it */
    std::vector<float> b1, b2, ao(n);
    blur(H, b1, 3);
    blur(H, b2, 12);
    for (size_t i = 0; i < n; ++i) {
        float c = std::max(0.f, b1[i] - H[i]) * 2.2f + std::max(0.f, b2[i] - H[i]) * 1.4f;
        ao[i] = std::clamp(1.f - c, 0.25f, 1.f);
        /* dirt settles where it is low, more with wear */
        float dirt = std::clamp(c * (0.4f + 1.2f * wear), 0.f, 0.6f);
        R[i] *= 1.f - dirt * 0.6f; G[i] *= 1.f - dirt * 0.62f; B[i] *= 1.f - dirt * 0.66f;
    }
    out = {};
    out.base.w = out.base.h = N;
    out.base.rgb.resize(n * 3);
    for (size_t i = 0; i < n; ++i) {
        out.base.rgb[i * 3] = to8(R[i]);
        out.base.rgb[i * 3 + 1] = to8(G[i]);
        out.base.rgb[i * 3 + 2] = to8(B[i]);
    }
    float k = bump_of(kind);
    out.nrm.w = out.nrm.h = N;
    out.nrm.rgb.resize(n * 3);
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            float dx = (H[(size_t)y * N + wrap(x + 1, N)] - H[(size_t)y * N + wrap(x - 1, N)]) * 0.5f * N / 64.f;
            float dy = (H[(size_t)wrap(y + 1, N) * N + x] - H[(size_t)wrap(y - 1, N) * N + x]) * 0.5f * N / 64.f;
            float nx = -dx * k, ny = -dy * k, nz = 1.f;
            float l = 1.f / std::sqrt(nx * nx + ny * ny + nz * nz);
            size_t o = ((size_t)y * N + x) * 3;
            out.nrm.rgb[o] = to8(nx * l * 0.5f + 0.5f);
            out.nrm.rgb[o + 1] = to8(ny * l * 0.5f + 0.5f);
            out.nrm.rgb[o + 2] = to8(nz * l * 0.5f + 0.5f);
        }
    gray(out.rough, Ro);
    gray(out.metal, Me);
    gray(out.height, H);
    gray(out.ao, ao);
}

}  /* namespace surf */

/* The maps for a surface at a wear (rounded to tenths). Made on first use
   and kept: every object with the same surface and wear shares them, and
   the renderer keys its copies by these buffers. */
static const EntMapSet* surface_maps(int kind, int wear) {
    if (kind <= 0 || kind >= 13) return nullptr;
    int wq = std::clamp((wear + 5) / 10, 0, 10);
    static std::unordered_map<int, std::unique_ptr<EntMapSet>> cache;
    std::unique_ptr<EntMapSet>& slot = cache[kind * 16 + wq];
    if (!slot) {
        slot = std::make_unique<EntMapSet>();
        surf::build(kind, wq / 10.f, *slot);
    }
    return slot.get();
}
