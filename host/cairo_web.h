// =============================================================================
// Eyescire Engine - the part of Cairo's interface the engine draws with, for
// web builds. The Linux drawing code (engine_linux_2d.inl, text_linux.inl) is
// used unchanged on top of it, and a web game stays small.
//
// Only what the engine calls is here. Shapes are filled with exact coverage,
// lines are round, and pictures are ARGB32 (premultiplied), RGB24 or A8.
// =============================================================================

#pragma once

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_TRUETYPE_TABLES_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <emscripten/emscripten.h>

enum cairo_format_t { CAIRO_FORMAT_ARGB32, CAIRO_FORMAT_RGB24, CAIRO_FORMAT_A8 };
enum cairo_status_t { CAIRO_STATUS_SUCCESS, CAIRO_STATUS_NO_MEMORY };
enum cairo_antialias_t { CAIRO_ANTIALIAS_DEFAULT, CAIRO_ANTIALIAS_NONE, CAIRO_ANTIALIAS_GRAY, CAIRO_ANTIALIAS_GOOD };
enum cairo_line_cap_t { CAIRO_LINE_CAP_BUTT, CAIRO_LINE_CAP_ROUND };
enum cairo_line_join_t { CAIRO_LINE_JOIN_MITER, CAIRO_LINE_JOIN_ROUND };
enum cairo_operator_t { CAIRO_OPERATOR_OVER, CAIRO_OPERATOR_SOURCE };
enum cairo_extend_t { CAIRO_EXTEND_NONE, CAIRO_EXTEND_PAD };
enum cairo_filter_t { CAIRO_FILTER_GOOD, CAIRO_FILTER_NEAREST, CAIRO_FILTER_BILINEAR };

struct cairo_matrix_t { double xx = 1, yx = 0, xy = 0, yy = 1, x0 = 0, y0 = 0; };
inline void cairo_matrix_init(cairo_matrix_t* m, double xx, double yx, double xy, double yy, double x0, double y0) { *m = { xx, yx, xy, yy, x0, y0 }; }
inline void cairo_matrix_init_identity(cairo_matrix_t* m) { *m = cairo_matrix_t{}; }

/* ---- pictures ------------------------------------------------------------- */

struct cairo_surface_t {
    int refs = 1;
    cairo_format_t fmt = CAIRO_FORMAT_ARGB32;
    int w = 0, h = 0, stride = 0;
    unsigned char* data = nullptr;
    bool own = false;
    cairo_surface_t* whole = nullptr;   /* this is a part of that one */
};

inline int cairo_format_stride_for_width(cairo_format_t f, int w) { return f == CAIRO_FORMAT_A8 ? (w + 3) & ~3 : w * 4; }
inline cairo_surface_t* cairo_image_surface_create_for_data(unsigned char* data, cairo_format_t f, int w, int h, int stride) {
    auto* s = new cairo_surface_t;
    s->fmt = f; s->w = w; s->h = h; s->stride = stride; s->data = data;
    return s;
}
inline cairo_surface_t* cairo_image_surface_create(cairo_format_t f, int w, int h) {
    const int stride = cairo_format_stride_for_width(f, std::max(w, 0));
    auto* px = w > 0 && h > 0 ? (unsigned char*)std::calloc((size_t)stride * h, 1) : nullptr;
    auto* s = cairo_image_surface_create_for_data(px, f, w, h, stride);
    s->own = true;
    return s;
}
inline cairo_surface_t* cairo_surface_create_for_rectangle(cairo_surface_t* of, double x, double y, double w, double h) {
    int x0 = std::clamp((int)x, 0, of->w), y0 = std::clamp((int)y, 0, of->h);
    int x1 = std::clamp((int)(x + w), x0, of->w), y1 = std::clamp((int)(y + h), y0, of->h);
    auto* s = cairo_image_surface_create_for_data(of->data + (size_t)y0 * of->stride + (size_t)x0 * (of->fmt == CAIRO_FORMAT_A8 ? 1 : 4),
                                                  of->fmt, x1 - x0, y1 - y0, of->stride);
    s->whole = of;
    ++of->refs;
    return s;
}
inline void cairo_surface_destroy(cairo_surface_t* s) {
    if (!s || --s->refs > 0) return;
    if (s->own) std::free(s->data);
    cairo_surface_destroy(s->whole);
    delete s;
}
inline cairo_status_t cairo_surface_status(cairo_surface_t* s) { return s && s->data ? CAIRO_STATUS_SUCCESS : CAIRO_STATUS_NO_MEMORY; }
inline void cairo_surface_flush(cairo_surface_t*) {}
inline void cairo_surface_mark_dirty(cairo_surface_t*) {}
inline unsigned char* cairo_image_surface_get_data(cairo_surface_t* s) { return s->data; }
inline int cairo_image_surface_get_stride(cairo_surface_t* s) { return s->stride; }
inline int cairo_image_surface_get_width(cairo_surface_t* s) { return s->w; }
inline int cairo_image_surface_get_height(cairo_surface_t* s) { return s->h; }
inline cairo_status_t cairo_surface_write_to_png(cairo_surface_t*, const char*) { return CAIRO_STATUS_NO_MEMORY; }

/* ---- what is drawn with --------------------------------------------------- */

struct cairo_pattern_t {
    int refs = 1;
    int kind = 0;                       /* 0 one color, 1 a picture, 2 along a line, 3 around a point */
    double c[4] = { 0, 0, 0, 1 };
    cairo_surface_t* pic = nullptr;
    double g[6]{};                      /* line: x0 y0 x1 y1, point: cx cy r0 r1 */
    struct Stop { double at, c[4]; };
    std::vector<Stop> stops;
    cairo_extend_t extend = CAIRO_EXTEND_NONE;
    cairo_filter_t filter = CAIRO_FILTER_GOOD;
    cairo_matrix_t back;                /* from the target's pixels to the pattern */
};
inline void cairo_pattern_destroy(cairo_pattern_t* p) {
    if (!p || --p->refs > 0) return;
    cairo_surface_destroy(p->pic);
    delete p;
}
inline cairo_pattern_t* cairo_pattern_create_linear(double x0, double y0, double x1, double y1) {
    auto* p = new cairo_pattern_t;
    p->kind = 2; p->extend = CAIRO_EXTEND_PAD;
    p->g[0] = x0; p->g[1] = y0; p->g[2] = x1; p->g[3] = y1;
    return p;
}
inline cairo_pattern_t* cairo_pattern_create_radial(double, double, double r0, double cx, double cy, double r1) {
    auto* p = new cairo_pattern_t;
    p->kind = 3; p->extend = CAIRO_EXTEND_PAD;
    p->g[0] = cx; p->g[1] = cy; p->g[2] = r0; p->g[3] = r1;
    return p;
}
inline void cairo_pattern_add_color_stop_rgba(cairo_pattern_t* p, double at, double r, double g, double b, double a) { p->stops.push_back({ at, { r, g, b, a } }); }
inline void cairo_pattern_add_color_stop_rgb(cairo_pattern_t* p, double at, double r, double g, double b) { cairo_pattern_add_color_stop_rgba(p, at, r, g, b, 1); }
inline void cairo_pattern_set_extend(cairo_pattern_t* p, cairo_extend_t e) { p->extend = e; }
inline void cairo_pattern_set_filter(cairo_pattern_t* p, cairo_filter_t f) { p->filter = f; }

/* ---- drawing -------------------------------------------------------------- */

struct cairo_scaled_font_t;
struct cairo_glyph_t { unsigned long index; double x, y; };

namespace cairo_web {

struct Pt { float x, y; };
struct Box { int x0, y0, x1, y1; bool empty() const { return x0 >= x1 || y0 >= y1; } };
struct Mask { Box at{}; std::vector<float> a; };

struct State {
    cairo_matrix_t m;
    cairo_pattern_t* src = nullptr;
    double width = 2;
    cairo_operator_t op = CAIRO_OPERATOR_OVER;
    Box clip{};
    std::shared_ptr<Mask> mask;          /* a clip that is not a plain box */
    cairo_scaled_font_t* font = nullptr;
};

inline cairo_matrix_t mul(const cairo_matrix_t& a, const cairo_matrix_t& b) {   /* a first, then b */
    return { a.xx * b.xx + a.yx * b.xy, a.xx * b.yx + a.yx * b.yy, a.xy * b.xx + a.yy * b.xy, a.xy * b.yx + a.yy * b.yy,
             a.x0 * b.xx + a.y0 * b.xy + b.x0, a.x0 * b.yx + a.y0 * b.yy + b.y0 };
}
inline cairo_matrix_t inverse(const cairo_matrix_t& m) {
    const double d = m.xx * m.yy - m.yx * m.xy;
    if (std::fabs(d) < 1e-12) return {};
    const double k = 1 / d;
    return { m.yy * k, -m.yx * k, -m.xy * k, m.xx * k, (m.xy * m.y0 - m.yy * m.x0) * k, (m.yx * m.x0 - m.xx * m.y0) * k };
}

} // namespace cairo_web

struct cairo_t {
    cairo_surface_t* to = nullptr;
    cairo_web::State s;
    std::vector<cairo_web::State> saved;
    std::vector<std::vector<cairo_web::Pt>> path;   /* already in the target's pixels */
    std::vector<bool> closed;
    double atX = 0, atY = 0;
};

namespace cairo_web {

inline Pt map(const cairo_t* cr, double x, double y) {
    const cairo_matrix_t& m = cr->s.m;
    return { (float)(m.xx * x + m.xy * y + m.x0), (float)(m.yx * x + m.yy * y + m.y0) };
}
inline void set_source(cairo_t* cr, cairo_pattern_t* p) {   /* takes over one reference */
    p->back = inverse(cr->s.m);
    cairo_pattern_destroy(cr->s.src);
    cr->s.src = p;
}

/* How much of each pixel in `box` the path covers. */
inline void fill_cover(const std::vector<std::vector<Pt>>& path, const Box& box, std::vector<float>& cover) {
    const int w = box.x1 - box.x0, h = box.y1 - box.y0;
    cover.assign((size_t)w * h, 0.f);
    std::vector<float> acc((size_t)(w + 2) * h, 0.f);
    auto edge = [&](Pt p0, Pt p1) {
        if (p0.y == p1.y) return;
        float dir = 1.f;
        if (p0.y > p1.y) { dir = -1.f; std::swap(p0, p1); }
        const float dxdy = (p1.x - p0.x) / (p1.y - p0.y);
        float x = p0.x;
        if (p0.y < 0) { x -= p0.y * dxdy; }
        for (int y = (int)std::max(p0.y, 0.f), e = std::min(h, (int)std::ceil(p1.y)); y < e; ++y) {
            float* row = &acc[(size_t)y * (w + 2)];
            const float dy = std::min((float)(y + 1), p1.y) - std::max((float)y, p0.y);
            if (dy <= 0) continue;
            const float xn = x + dxdy * dy, d = dy * dir;
            float a = std::min(x, xn), b = std::max(x, xn);
            x = xn;
            a = std::clamp(a, 0.f, (float)w); b = std::clamp(b, 0.f, (float)w);
            const int ia = (int)a, ib = (int)std::ceil(b);
            if (ib <= ia + 1) {
                const float mid = 0.5f * (a + b) - ia;
                row[ia] += d * (1 - mid);
                row[ia + 1] += d * mid;
            } else {
                const float s = 1 / (b - a), af = a - ia, a0 = 0.5f * s * (1 - af) * (1 - af), bf = b - ib + 1, am = 0.5f * s * bf * bf;
                row[ia] += d * a0;
                if (ib == ia + 2) row[ia + 1] += d * (1 - a0 - am);
                else {
                    const float a1 = s * (1.5f - af);
                    row[ia + 1] += d * (a1 - a0);
                    for (int xi = ia + 2; xi < ib - 1; ++xi) row[xi] += d * s;
                    row[ib - 1] += d * (1 - (a1 + (ib - ia - 3) * s) - am);
                }
                row[ib] += d * am;
            }
        }
    };
    for (const auto& c : path) {
        if (c.size() < 2) continue;
        for (size_t i = 0; i < c.size(); ++i) {
            Pt a = c[i], b = c[(i + 1) % c.size()];
            a.x -= box.x0; b.x -= box.x0; a.y -= box.y0; b.y -= box.y0;
            edge(a, b);
        }
    }
    for (int y = 0; y < h; ++y) {
        float sum = 0;
        for (int x = 0; x < w; ++x) {
            sum += acc[(size_t)y * (w + 2) + x];
            cover[(size_t)y * w + x] = std::min(1.f, std::fabs(sum));
        }
    }
}

/* The same for the path's line, with round ends and corners. */
inline void line_cover(const cairo_t* cr, const Box& box, float half, std::vector<float>& cover) {
    const int w = box.x1 - box.x0;
    cover.assign((size_t)w * (box.y1 - box.y0), 0.f);
    auto part = [&](Pt a, Pt b) {
        const int x0 = std::max(box.x0, (int)std::floor(std::min(a.x, b.x) - half - 1)), x1 = std::min(box.x1, (int)std::ceil(std::max(a.x, b.x) + half + 1));
        const int y0 = std::max(box.y0, (int)std::floor(std::min(a.y, b.y) - half - 1)), y1 = std::min(box.y1, (int)std::ceil(std::max(a.y, b.y) + half + 1));
        const float dx = b.x - a.x, dy = b.y - a.y, len2 = dx * dx + dy * dy;
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                const float px = x + 0.5f - a.x, py = y + 0.5f - a.y;
                const float t = len2 > 0 ? std::clamp((px * dx + py * dy) / len2, 0.f, 1.f) : 0.f;
                const float d = std::hypot(px - t * dx, py - t * dy);
                float& c = cover[(size_t)(y - box.y0) * w + (x - box.x0)];
                c = std::max(c, std::clamp(half + 0.5f - d, 0.f, std::min(1.f, 2 * half)));
            }
    };
    for (size_t k = 0; k < cr->path.size(); ++k) {
        const auto& c = cr->path[k];
        for (size_t i = 0; i + 1 < c.size(); ++i) part(c[i], c[i + 1]);
        if (cr->closed[k] && c.size() > 2) part(c.back(), c.front());
    }
}

/* A color as it is in a picture: blue, green, red, opacity, 0..255, the first
   three times the last. The compiler makes one instruction of each line. */
typedef float Color __attribute__((vector_size(16)));
typedef unsigned char Bytes __attribute__((vector_size(4)));
inline Color all(float v) { return Color{ v, v, v, v }; }
inline Color load(uint32_t p) { Bytes b; std::memcpy(&b, &p, 4); return __builtin_convertvector(b, Color); }
inline uint32_t store(Color c) {
    typedef int Ints __attribute__((vector_size(16)));
    const Ints i = __builtin_convertvector(c + all(0.5f), Ints);
    const Bytes b = __builtin_convertvector(__builtin_elementwise_min(__builtin_elementwise_max(i, Ints{ 0, 0, 0, 0 }), Ints{ 255, 255, 255, 255 }), Bytes);
    uint32_t p;
    std::memcpy(&p, &b, 4);
    return p;
}
inline Color color(const double* c) { const float k = (float)c[3] * 255.f; return Color{ (float)c[2] * k, (float)c[1] * k, (float)c[0] * k, k }; }

inline Color pixel(const cairo_surface_t* s, int x, int y, bool pad) {
    if (pad) { x = std::clamp(x, 0, s->w - 1); y = std::clamp(y, 0, s->h - 1); }
    else if (x < 0 || y < 0 || x >= s->w || y >= s->h) return all(0);
    const unsigned char* row = s->data + (size_t)y * s->stride;
    if (s->fmt == CAIRO_FORMAT_A8) return Color{ 0, 0, 0, (float)row[x] };
    const uint32_t p = ((const uint32_t*)row)[x];
    return load(s->fmt == CAIRO_FORMAT_RGB24 ? p | 0xFF000000u : p);
}
inline Color between(const cairo_surface_t* s, double x, double y, bool pad) {
    x -= 0.5; y -= 0.5;
    const int ix = (int)std::floor(x), iy = (int)std::floor(y);
    const float fx = (float)(x - ix), fy = (float)(y - iy);
    const Color a = pixel(s, ix, iy, pad), b = pixel(s, ix + 1, iy, pad), c = pixel(s, ix, iy + 1, pad), d = pixel(s, ix + 1, iy + 1, pad);
    const Color top = a + (b - a) * all(fx), low = c + (d - c) * all(fx);
    return top + (low - top) * all(fy);
}

/* A gradient's colors at 1024 steps. */
inline void ramp(const cairo_pattern_t& p, std::vector<Color>& out) {
    out.assign(1025, all(0));
    if (p.stops.empty()) return;
    size_t i = 0;
    for (int n = 0; n <= 1024; ++n) {
        const double t = n / 1024.0;
        while (i + 1 < p.stops.size() && p.stops[i + 1].at < t) ++i;
        const auto& a = p.stops[i];
        const auto& b = p.stops[std::min(i + 1, p.stops.size() - 1)];
        const double f = b.at > a.at ? std::clamp((t - a.at) / (b.at - a.at), 0.0, 1.0) : 0;
        double c[4];
        for (int k = 0; k < 4; ++k) c[k] = a.c[k] + (b.c[k] - a.c[k]) * f;
        out[(size_t)n] = color(c);
    }
}

/* What a pattern shows on the target's pixels x0 <= x < x1 of row y. */
struct Source {
    const cairo_pattern_t& p;
    std::vector<Color> steps;
    int small = 1;          /* a picture made this many times smaller: every pixel that falls into one counts */
    bool level = false;     /* a gradient that is one color along a row */
    bool same = false;      /* a picture pixel for pixel */
    double offX = 0, offY = 0;
    explicit Source(const cairo_pattern_t& of) : p(of) {
        const cairo_matrix_t& m = p.back;
        if (p.kind > 1) ramp(p, steps);
        if (p.kind == 2) level = std::fabs(m.xx * (p.g[2] - p.g[0]) + m.yx * (p.g[3] - p.g[1])) < 1e-9;
        if (p.kind != 1) return;
        offX = m.x0 - p.g[0]; offY = m.y0 - p.g[1];
        small = std::clamp((int)std::ceil(std::max(std::hypot(m.xx, m.yx), std::hypot(m.xy, m.yy)) - 0.01), 1, 8);
        auto whole = [](double v) { return std::fabs(v - std::round(v)) < 1e-4; };
        same = std::fabs(m.xx - 1) < 1e-7 && std::fabs(m.yy - 1) < 1e-7 && m.xy == 0 && m.yx == 0 && whole(offX) && whole(offY);
    }
    void row(int y, int x0, int x1, Color* out) const {
        const cairo_matrix_t& m = p.back;
        const int n = x1 - x0;
        if (p.kind == 0) { std::fill(out, out + n, color(p.c)); return; }
        if (p.kind > 1) {
            const double u = m.xx * (x0 + 0.5) + m.xy * (y + 0.5) + m.x0 - p.g[0], v = m.yx * (x0 + 0.5) + m.yy * (y + 0.5) + m.y0 - p.g[1];
            if (p.kind == 2) {
                const double dx = p.g[2] - p.g[0], dy = p.g[3] - p.g[1], l = dx * dx + dy * dy, k = l > 0 ? 1024 / l : 0;
                const float t = (float)((u * dx + v * dy) * k), dt = (float)((m.xx * dx + m.yx * dy) * k);
                if (level) { std::fill(out, out + n, steps[(size_t)std::clamp(t + 0.5f, 0.f, 1024.f)]); return; }
                for (int i = 0; i < n; ++i) out[i] = steps[(size_t)std::clamp(t + dt * i + 0.5f, 0.f, 1024.f)];
            } else {
                const float k = (float)(1024 / std::max(1e-9, p.g[3] - p.g[2])), r0 = (float)p.g[2], fu = (float)u, fv = (float)v, du = (float)m.xx, dv = (float)m.yx;
                for (int i = 0; i < n; ++i) {
                    const float a = fu + du * i, b = fv + dv * i;
                    out[i] = steps[(size_t)std::clamp((std::sqrt(a * a + b * b) - r0) * k + 0.5f, 0.f, 1024.f)];
                }
            }
            return;
        }
        const cairo_surface_t* s = p.pic;
        if (!s->data || s->w < 1 || s->h < 1) { std::fill(out, out + n, all(0)); return; }
        const bool pad = p.extend == CAIRO_EXTEND_PAD;
        if (same) {
            const int sx = (int)std::lround(offX) + x0, sy = (int)std::lround(offY) + y;
            if (s->fmt == CAIRO_FORMAT_ARGB32 && sy >= 0 && sy < s->h && sx >= 0 && sx + n <= s->w) {
                const uint32_t* from = (const uint32_t*)(s->data + (size_t)sy * s->stride) + sx;
                for (int i = 0; i < n; ++i) out[i] = load(from[i]);
            } else for (int i = 0; i < n; ++i) out[i] = pixel(s, sx + i, sy, pad);
            return;
        }
        if (small > 1 && p.filter != CAIRO_FILTER_NEAREST && m.xy == 0 && m.yx == 0 && m.xx > 0 && m.yy > 0) {
            /* a picture made smaller and not turned: the mean of the pixels in each */
            const int v0 = (int)std::floor(m.yy * y + offY + 0.5), v1 = std::max(v0 + 1, (int)std::floor(m.yy * (y + 1) + offY + 0.5));
            for (int i = 0; i < n; ++i) {
                const int u0 = (int)std::floor(m.xx * (x0 + i) + offX + 0.5), u1 = std::max(u0 + 1, (int)std::floor(m.xx * (x0 + i + 1) + offX + 0.5));
                Color sum = all(0);
                if (s->fmt != CAIRO_FORMAT_A8 && u0 >= 0 && v0 >= 0 && u1 <= s->w && v1 <= s->h) {
                    const uint32_t lid = s->fmt == CAIRO_FORMAT_RGB24 ? 0xFF000000u : 0;
                    for (int v = v0; v < v1; ++v) {
                        const uint32_t* from = (const uint32_t*)(s->data + (size_t)v * s->stride);
                        for (int u = u0; u < u1; ++u) sum += load(from[u] | lid);
                    }
                } else for (int v = v0; v < v1; ++v)
                    for (int u = u0; u < u1; ++u) sum += pixel(s, u, v, pad);
                out[i] = sum * all(1.f / ((u1 - u0) * (v1 - v0)));
            }
            return;
        }
        for (int i = 0; i < n; ++i) {
            const int x = x0 + i;
            if (p.filter == CAIRO_FILTER_NEAREST || small == 1) {
                const double u = m.xx * (x + 0.5) + m.xy * (y + 0.5) + offX, v = m.yx * (x + 0.5) + m.yy * (y + 0.5) + offY;
                out[i] = p.filter == CAIRO_FILTER_NEAREST ? pixel(s, (int)std::floor(u), (int)std::floor(v), pad) : between(s, u, v, pad);
                continue;
            }
            Color sum = all(0);
            for (int j = 0; j < small; ++j)
                for (int k = 0; k < small; ++k) {
                    const double a = x + (k + 0.5) / small, b = y + (j + 0.5) / small;
                    sum += between(s, m.xx * a + m.xy * b + offX, m.yx * a + m.yy * b + offY, pad);
                }
            out[i] = sum * all(1.f / (small * small));
        }
    }
};

/* The part of a box where a picture is at all. */
inline Box shown(const cairo_t* cr, Box b) {
    const cairo_pattern_t& p = *cr->s.src;
    if (p.kind != 1 || p.extend == CAIRO_EXTEND_PAD || cr->s.op != CAIRO_OPERATOR_OVER) return b;
    const cairo_matrix_t m = inverse(p.back);
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    for (int i = 0; i < 4; ++i) {
        const double u = p.g[0] + (i & 1 ? p.pic->w : 0), v = p.g[1] + (i & 2 ? p.pic->h : 0);
        const double x = m.xx * u + m.xy * v + m.x0, y = m.yx * u + m.yy * v + m.y0;
        x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y);
    }
    /* smooth edges reach half a picture pixel further */
    const double g = 1 + std::max(std::hypot(m.xx, m.yx), std::hypot(m.xy, m.yy));
    auto lim = [](double v) { return (int)std::clamp(v, -1e6, 1e6); };
    return { std::max(b.x0, lim(std::floor(x0 - g))), std::max(b.y0, lim(std::floor(y0 - g))), std::min(b.x1, lim(std::ceil(x1 + g))), std::min(b.y1, lim(std::ceil(y1 + g))) };
}

/* One see-through color over a row: eight numbers at once. */
inline void tint(uint32_t* d, int n, Color s, float keep, uint32_t lid) {
    typedef unsigned char B8 __attribute__((vector_size(8)));
    typedef unsigned short S8 __attribute__((vector_size(16)));
    S8 add, k;
    for (int i = 0; i < 8; ++i) { add[i] = (unsigned short)(s[i & 3] * 256 + 128); k[i] = (unsigned short)std::lround(keep * 256); }
    int x = 0;
    for (; x + 2 <= n; x += 2) {
        B8 b;
        std::memcpy(&b, d + x, 8);
        b = __builtin_convertvector((__builtin_convertvector(b, S8) * k + add) >> 8, B8);
        std::memcpy(d + x, &b, 8);
        d[x] &= lid; d[x + 1] &= lid;
    }
    for (; x < n; ++x) d[x] = store(s + load(d[x]) * all(keep)) & lid;
}

/* Puts the source on the target where `cover` (or everywhere in the box) says. */
inline void put(cairo_t* cr, Box box, const std::vector<float>* cover, double alpha = 1) {
    const cairo_surface_t* t = cr->to;
    if (!t->data || !cr->s.src) return;
    if (!cover) box = shown(cr, box);
    if (box.empty()) return;
    const bool over = cr->s.op == CAIRO_OPERATOR_OVER, flat = cr->s.src->kind == 0;
    const Mask* mask = cr->s.mask.get();
    const Source src(*cr->s.src);
    const int w = box.x1 - box.x0;
    static std::vector<Color> line;
    if ((int)line.size() < w) line.resize((size_t)w);
    Color* c = line.data();
    if (flat) src.row(0, 0, w, c);
    const float al = (float)alpha;
    const bool plain = !cover && !mask && al >= 1.f, even = flat || src.level;
    const uint32_t lid = t->fmt == CAIRO_FORMAT_ARGB32 ? 0xFFFFFFFFu : 0x00FFFFFFu;
    for (int y = box.y0; y < box.y1; ++y) {
        unsigned char* row = t->data + (size_t)y * t->stride;
        const float* cov = cover ? cover->data() + (size_t)(y - box.y0) * w : nullptr;
        const float* msk = mask ? mask->a.data() + (size_t)(y - mask->at.y0) * (mask->at.x1 - mask->at.x0) + (box.x0 - mask->at.x0) : nullptr;
        /* only the part of the row that changes */
        int from = 0, to = w;
        if (cov) {
            while (from < to && cov[from] <= 0.002f) ++from;
            while (to > from && cov[to - 1] <= 0.002f) --to;
            if (from == to) continue;
        }
        if (!flat) src.row(y, box.x0 + from, box.x0 + to, c + from);
        const bool solid = even && c[from][3] >= 254.99f;
        if (t->fmt == CAIRO_FORMAT_A8) {
            unsigned char* d = row + box.x0;
            for (int x = from; x < to; ++x) {
                const float k = al * (cov ? cov[x] : 1.f) * (msk ? msk[x] : 1.f);
                if (k <= 0.002f) continue;
                const float a = c[x][3] * k;
                d[x] = (unsigned char)std::min(255.f, a + d[x] * (over ? 1 - a / 255.f : 1 - k) + 0.5f);
            }
            continue;
        }
        uint32_t* d = (uint32_t*)row + box.x0;
        if (plain && (solid || !over)) {
            if (even) std::fill(d, d + w, store(c[0]) & lid);
            else for (int x = 0; x < w; ++x) d[x] = store(c[x]) & lid;
            continue;
        }
        if (!cov && !msk && even && over) {
            const Color s = c[0] * all(al);
            tint(d, w, s, 1 - s[3] * (1 / 255.f), lid);
            continue;
        }
        const uint32_t whole = solid ? store(c[from]) & lid : 0;
        for (int x = from; x < to; ++x) {
            const float k = al * (cov ? cov[x] : 1.f) * (msk ? msk[x] : 1.f);
            if (k <= 0.002f) continue;
            if (solid && k >= 0.999f) { d[x] = whole; continue; }
            const Color s = c[x] * all(k);
            if (over && s[3] <= 0.f) continue;
            d[x] = store(s + load(d[x]) * all(over ? 1 - s[3] * (1 / 255.f) : 1 - k)) & lid;
        }
    }
}

/* A box of whole pixels: nothing to work out about its edges. */
inline bool whole_box(const std::vector<std::vector<Pt>>& path) {
    if (path.size() != 1 || path[0].size() != 4) return false;
    const auto& p = path[0];
    for (const Pt& q : p) if (q.x != std::floor(q.x) || q.y != std::floor(q.y)) return false;
    return p[0].x == p[3].x && p[1].x == p[2].x && p[0].y == p[1].y && p[2].y == p[3].y;
}

inline Box bounds(const cairo_t* cr, float grow) {
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (const auto& c : cr->path)
        for (const Pt& p : c) { x0 = std::min(x0, p.x); y0 = std::min(y0, p.y); x1 = std::max(x1, p.x); y1 = std::max(y1, p.y); }
    if (x1 < x0) return { 0, 0, 0, 0 };
    const Box& k = cr->s.clip;
    auto lim = [](float v) { return (int)std::clamp(v, -1e6f, 1e6f); };
    return { std::max(k.x0, lim(std::floor(x0 - grow))), std::max(k.y0, lim(std::floor(y0 - grow))),
             std::min(k.x1, lim(std::ceil(x1 + grow))), std::min(k.y1, lim(std::ceil(y1 + grow))) };
}

} // namespace cairo_web

inline cairo_t* cairo_create(cairo_surface_t* s) {
    auto* cr = new cairo_t;
    cr->to = s;
    ++s->refs;
    cr->s.src = new cairo_pattern_t;
    cr->s.clip = { 0, 0, s->w, s->h };
    return cr;
}
inline void cairo_save(cairo_t* cr) { cr->saved.push_back(cr->s); ++cr->s.src->refs; }
inline void cairo_restore(cairo_t* cr) {
    if (cr->saved.empty()) return;
    cairo_pattern_destroy(cr->s.src);
    cr->s = std::move(cr->saved.back());
    cr->saved.pop_back();
}
inline void cairo_destroy(cairo_t* cr) {
    if (!cr) return;
    while (!cr->saved.empty()) cairo_restore(cr);
    cairo_pattern_destroy(cr->s.src);
    cairo_surface_destroy(cr->to);
    delete cr;
}
inline void cairo_translate(cairo_t* cr, double x, double y) { cr->s.m = cairo_web::mul({ 1, 0, 0, 1, x, y }, cr->s.m); }
inline void cairo_scale(cairo_t* cr, double x, double y) { cr->s.m = cairo_web::mul({ x, 0, 0, y, 0, 0 }, cr->s.m); }
inline void cairo_rotate(cairo_t* cr, double a) { cr->s.m = cairo_web::mul({ std::cos(a), std::sin(a), -std::sin(a), std::cos(a), 0, 0 }, cr->s.m); }
inline void cairo_set_antialias(cairo_t*, cairo_antialias_t) {}
inline void cairo_set_operator(cairo_t* cr, cairo_operator_t op) { cr->s.op = op; }
inline void cairo_set_line_width(cairo_t* cr, double w) { cr->s.width = w; }
inline void cairo_set_line_cap(cairo_t*, cairo_line_cap_t) {}
inline void cairo_set_line_join(cairo_t*, cairo_line_join_t) {}
inline void cairo_set_source_rgba(cairo_t* cr, double r, double g, double b, double a) {
    auto* p = new cairo_pattern_t;
    p->c[0] = r; p->c[1] = g; p->c[2] = b; p->c[3] = a;
    cairo_web::set_source(cr, p);
}
inline void cairo_set_source_surface(cairo_t* cr, cairo_surface_t* s, double x, double y) {
    auto* p = new cairo_pattern_t;
    p->kind = 1; p->pic = s; p->g[0] = x; p->g[1] = y;
    ++s->refs;
    cairo_web::set_source(cr, p);
}
inline void cairo_set_source(cairo_t* cr, cairo_pattern_t* p) { ++p->refs; cairo_web::set_source(cr, p); }
inline cairo_pattern_t* cairo_get_source(cairo_t* cr) { return cr->s.src; }

inline void cairo_new_path(cairo_t* cr) { cr->path.clear(); cr->closed.clear(); }
inline void cairo_move_to(cairo_t* cr, double x, double y) {
    cr->path.push_back({ cairo_web::map(cr, x, y) });
    cr->closed.push_back(false);
    cr->atX = x; cr->atY = y;
}
inline void cairo_line_to(cairo_t* cr, double x, double y) {
    if (cr->path.empty() || cr->closed.back()) { cairo_move_to(cr, x, y); return; }
    cr->path.back().push_back(cairo_web::map(cr, x, y));
    cr->atX = x; cr->atY = y;
}
inline void cairo_close_path(cairo_t* cr) { if (!cr->path.empty()) cr->closed.back() = true; }
inline void cairo_rectangle(cairo_t* cr, double x, double y, double w, double h) {
    cairo_move_to(cr, x, y); cairo_line_to(cr, x + w, y); cairo_line_to(cr, x + w, y + h); cairo_line_to(cr, x, y + h);
    cairo_close_path(cr);
}
inline void cairo_arc(cairo_t* cr, double x, double y, double r, double a0, double a1) {
    while (a1 < a0) a1 += 2 * 3.14159265358979323846;
    const double scale = std::sqrt(std::fabs(cr->s.m.xx * cr->s.m.yy - cr->s.m.yx * cr->s.m.xy));
    const int n = std::clamp((int)std::ceil((a1 - a0) * std::sqrt(std::max(1.0, r * scale)) * 1.5), 2, 400);
    for (int i = 0; i <= n; ++i) { const double a = a0 + (a1 - a0) * i / n; cairo_line_to(cr, x + r * std::cos(a), y + r * std::sin(a)); }
}
inline void cairo_arc_negative(cairo_t* cr, double x, double y, double r, double a0, double a1) {
    while (a1 > a0) a1 -= 2 * 3.14159265358979323846;
    const int n = std::clamp((int)std::ceil((a0 - a1) * std::sqrt(std::max(1.0, r)) * 1.5), 2, 400);
    for (int i = 0; i <= n; ++i) { const double a = a0 + (a1 - a0) * i / n; cairo_line_to(cr, x + r * std::cos(a), y + r * std::sin(a)); }
}
inline void cairo_curve_to(cairo_t* cr, double x1, double y1, double x2, double y2, double x3, double y3) {
    const double x0 = cr->atX, y0 = cr->atY;
    const double len = std::hypot(x1 - x0, y1 - y0) + std::hypot(x2 - x1, y2 - y1) + std::hypot(x3 - x2, y3 - y2);
    const int n = std::clamp((int)(len / 6), 4, 200);
    for (int i = 1; i <= n; ++i) {
        const double t = (double)i / n, u = 1 - t;
        cairo_line_to(cr, u * u * u * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3,
                          u * u * u * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3);
    }
}
inline void cairo_fill(cairo_t* cr) {
    const cairo_web::Box box = cairo_web::bounds(cr, 0);
    if (!box.empty()) {
        static std::vector<float> cover;
        const bool whole = cairo_web::whole_box(cr->path);
        if (!whole) cairo_web::fill_cover(cr->path, box, cover);
        cairo_web::put(cr, box, whole ? nullptr : &cover);
    }
    cairo_new_path(cr);
}
inline void cairo_stroke(cairo_t* cr) {
    const cairo_matrix_t& m = cr->s.m;
    const float half = (float)(cr->s.width * std::sqrt(std::fabs(m.xx * m.yy - m.yx * m.xy)) / 2);
    const cairo_web::Box box = cairo_web::bounds(cr, half + 1);
    if (!box.empty()) {
        static std::vector<float> cover;
        cairo_web::line_cover(cr, box, half, cover);
        cairo_web::put(cr, box, &cover);
    }
    cairo_new_path(cr);
}
inline void cairo_clip(cairo_t* cr) {
    using namespace cairo_web;
    const Box box = bounds(cr, 0);
    if (!whole_box(cr->path) && !box.empty()) {
        auto m = std::make_shared<Mask>();
        m->at = box;
        fill_cover(cr->path, box, m->a);
        if (const Mask* old = cr->s.mask.get())
            for (int y = box.y0; y < box.y1; ++y)
                for (int x = box.x0; x < box.x1; ++x)
                    m->a[(size_t)(y - box.y0) * (box.x1 - box.x0) + (x - box.x0)] *= old->a[(size_t)(y - old->at.y0) * (old->at.x1 - old->at.x0) + (x - old->at.x0)];
        cr->s.mask = m;
    }
    cr->s.clip = box.empty() ? Box{ 0, 0, 0, 0 } : box;
    cairo_new_path(cr);
}
inline void cairo_paint_with_alpha(cairo_t* cr, double a) { cairo_web::put(cr, cr->s.clip, nullptr, a); }
inline void cairo_paint(cairo_t* cr) { cairo_paint_with_alpha(cr, 1); }

/* The source where the A8 picture m is, placed at x, y. */
inline void cairo_mask_surface(cairo_t* cr, cairo_surface_t* m, double x, double y) {
    using namespace cairo_web;
    cairo_pattern_t where;
    where.kind = 1; where.pic = m; where.g[0] = x; where.g[1] = y;
    where.back = inverse(cr->s.m);
    cairo_rectangle(cr, x - 1, y - 1, m->w + 2, m->h + 2);
    const Box box = bounds(cr, 0);
    cairo_new_path(cr);
    if (box.empty()) return;
    std::vector<float> cover((size_t)(box.x1 - box.x0) * (box.y1 - box.y0));
    const Source of(where);
    std::vector<Color> line((size_t)(box.x1 - box.x0));
    for (int py = box.y0, i = 0; py < box.y1; ++py) {
        of.row(py, box.x0, box.x1, line.data());
        for (const Color& c : line) cover[(size_t)i++] = c[3] * (1 / 255.f);
    }
    put(cr, box, &cover);
}

/* ---- letters -------------------------------------------------------------- */

/* A font file's letters (face), or a font the browser has (css, with %g for
   the size), each letter squeeze times as wide. */
struct cairo_scaled_font_t { FT_Face face = nullptr; std::string css; double size = 0, squeeze = 1; };
struct cairo_font_extents_t { double ascent, descent, height, max_x_advance, max_y_advance; };
struct cairo_text_extents_t { double x_bearing, y_bearing, width, height, x_advance, y_advance; };

/* data has to stay where it is as long as the font is used. */
inline cairo_scaled_font_t* cairo_web_font(const void* data, size_t bytes, double wide, double high, double lean) {
    static FT_Library lib = nullptr;
    if (!lib && FT_Init_FreeType(&lib)) return nullptr;
    FT_Face face = nullptr;
    if (FT_New_Memory_Face(lib, (const FT_Byte*)data, (FT_Long)bytes, 0, &face)) return nullptr;
    FT_Set_Char_Size(face, (FT_F26Dot6)std::lround(wide * 64), (FT_F26Dot6)std::lround(high * 64), 72, 72);
    if (lean != 0) { FT_Matrix m{ 0x10000, (FT_Fixed)(lean * 0x10000), 0, 0x10000 }; FT_Set_Transform(face, &m, nullptr); }
    return new cairo_scaled_font_t{ face };
}
inline cairo_scaled_font_t* cairo_web_page_font(const std::string& css, double size) {
    EM_ASM({ if (!Module.eyesLetters) Module.eyesLetters = document.createElement('canvas').getContext('2d', { willReadFrequently: true }); });
    char buf[512];
    std::snprintf(buf, sizeof buf, css.c_str(), size);
    return new cairo_scaled_font_t{ nullptr, buf, size, 1 };
}
inline double cairo_web_letter_width(const cairo_scaled_font_t* f, uint32_t c) {
    return f->squeeze * EM_ASM_DOUBLE({
        const k = Module.eyesLetters;
        k.font = UTF8ToString($0);
        return k.measureText(String.fromCodePoint($1)).width;
    }, f->css.c_str(), c);
}
/* How opaque each pixel of a letter is, its origin at ox, oy of w x h. */
inline void cairo_web_letter(const cairo_scaled_font_t* f, uint32_t c, int w, int h, int ox, int oy, unsigned char* out) {
    EM_ASM({
        const k = Module.eyesLetters;
        const w = $2;
        const h = $3;
        if (k.canvas.width < w || k.canvas.height < h) { k.canvas.width = Math.max(w, k.canvas.width); k.canvas.height = Math.max(h, k.canvas.height); }
        k.setTransform(1, 0, 0, 1, 0, 0);
        k.clearRect(0, 0, w, h);
        k.font = UTF8ToString($0);
        k.setTransform($7, 0, 0, 1, $4, $5);
        k.fillText(String.fromCodePoint($1), 0, 0);
        k.setTransform(1, 0, 0, 1, 0, 0);
        const px = k.getImageData(0, 0, w, h).data;
        for (let i = 0; i < w * h; ++i) HEAPU8[$6 + i] = px[i * 4 + 3];
    }, f->css.c_str(), c, w, h, ox, oy, out, f->squeeze);
}
inline void cairo_scaled_font_destroy(cairo_scaled_font_t* f) { if (f) { if (f->face) FT_Done_Face(f->face); delete f; } }
inline FT_Face cairo_ft_scaled_font_lock_face(cairo_scaled_font_t* f) { return f->face; }
inline void cairo_ft_scaled_font_unlock_face(cairo_scaled_font_t*) {}
inline void cairo_scaled_font_extents(cairo_scaled_font_t* f, cairo_font_extents_t* e) {
    if (!f->face) {
        double m[2];
        EM_ASM({
            const c = Module.eyesLetters;
            c.font = UTF8ToString($0);
            const t = c.measureText('Mg');
            HEAPF64[$1 >> 3] = t.fontBoundingBoxAscent;
            HEAPF64[($1 >> 3) + 1] = t.fontBoundingBoxDescent;
        }, f->css.c_str(), m);
        *e = { m[0], m[1], m[0] + m[1], f->size, 0 };
        return;
    }
    const FT_Size_Metrics& m = f->face->size->metrics;
    *e = { m.ascender / 64.0, -m.descender / 64.0, m.height / 64.0, m.max_advance / 64.0, 0 };
}
inline void cairo_set_scaled_font(cairo_t* cr, cairo_scaled_font_t* f) { cr->s.font = f; }
/* Letters one after another on an A8 picture or any other target. */
inline void cairo_show_glyphs(cairo_t* cr, const cairo_glyph_t* g, int n) {
    using namespace cairo_web;
    if (!cr->s.font) return;
    FT_Face face = cr->s.font->face;
    std::vector<float> cover;
    std::vector<unsigned char> page;
    for (int i = 0; i < n; ++i) {
        if (!face) {
            const int m = (int)std::ceil(cr->s.font->size), w = m * 3, h = m * 3;
            page.resize((size_t)w * h);
            cairo_web_letter(cr->s.font, (uint32_t)g[i].index, w, h, m, m * 2, page.data());
            cairo_surface_t* s = cairo_image_surface_create_for_data(page.data(), CAIRO_FORMAT_A8, w, h, w);
            cairo_mask_surface(cr, s, std::lround(g[i].x) - m, std::lround(g[i].y) - m * 2);
            cairo_surface_destroy(s);
            continue;
        }
        if (FT_Load_Glyph(face, (FT_UInt)g[i].index, FT_LOAD_TARGET_LIGHT | FT_LOAD_NO_BITMAP) || FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL)) continue;
        const FT_Bitmap& b = face->glyph->bitmap;
        const int x = (int)std::lround(g[i].x) + face->glyph->bitmap_left, y = (int)std::lround(g[i].y) - face->glyph->bitmap_top;
        const Box& k = cr->s.clip;
        const Box box{ std::max(k.x0, x), std::max(k.y0, y), std::min(k.x1, x + (int)b.width), std::min(k.y1, y + (int)b.rows) };
        if (box.empty()) continue;
        cover.resize((size_t)(box.x1 - box.x0) * (box.y1 - box.y0));
        size_t at = 0;
        for (int py = box.y0; py < box.y1; ++py)
            for (int px = box.x0; px < box.x1; ++px) cover[at++] = b.buffer[(py - y) * b.pitch + (px - x)] / 255.f;
        put(cr, box, &cover);
    }
}
