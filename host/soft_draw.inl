/* 2D drawing done by writing the back buffer's pixels (g.backBits), the same
   on Windows and Linux. The host defines gdip_flush() and GdiFlush(), which
   finish whatever its own drawing library still holds back. */

static int g_frameClearR = 21, g_frameClearG = 22, g_frameClearB = 25;

/* A solid rectangle written straight into the back buffer's pixels (inside
   the clip). FillRect goes through the kernel for each call. */
static bool soft_rect(int x, int y, int w, int h, int r, int g_, int b) {
    if (!g.backBits) return false;
    int x0 = std::max(x, 0), y0 = std::max(y, 0);
    int x1 = std::min(x + w, g.backW), y1 = std::min(y + h, g.backH);
    if (g_clipBox.on) {
        x0 = std::max(x0, g_clipBox.x0); y0 = std::max(y0, g_clipBox.y0);
        x1 = std::min(x1, g_clipBox.x1); y1 = std::min(y1, g_clipBox.y1);
    }
    if (x0 >= x1 || y0 >= y1) return true;
    gdip_flush();
    GdiFlush();
    const uint32_t col = ((uint32_t)(r & 255) << 16) | ((uint32_t)(g_ & 255) << 8) | (uint32_t)(b & 255);
    auto rows = [&](int a, int e) {
        for (int yy = y0 + a; yy < y0 + e; ++yy)
            std::fill_n(g.backBits + (size_t)yy * g.backW + x0, x1 - x0, col);
    };
    if ((size_t)(x1 - x0) * (y1 - y0) > 200000) par_rows(y1 - y0, rows);
    else rows(0, y1 - y0);
    return true;
}

/* Rounded rectangles drawn straight into the back buffer's pixels, with
   antialiased edges. GDI+ paths and GDI regions cost far more per call, and
   the editor draws hundreds of these a frame. Pixel centers sit on whole
   numbers, as in GDI+, so the shape covers [x, x+w] like the path did.
   grow widens the shape on every side (0.5 makes edge pixels solid).
   ring > 0 draws only an outline that wide, centered on the edge. */
/* render3d.inl: a partly covered pixel of a shape over the 3D view, blended
   with the picture behind instead of the see-through key color. */
static bool ov_shape_px(int x, int y, uint32_t* p, uint32_t col, int k);
static bool ov_shapes_on();

static bool soft_round(int x, int y, int w, int h, int rad, float grow, float ring,
                       int r, int g_, int b, int a) {
    if (!g.backBits || fabsf(g_spinDeg) >= 0.05f || a <= 0) return g.backBits != nullptr && a <= 0;
    if (rad < 0) rad = 0;
    if (rad * 2 > w) rad = w / 2;
    if (rad * 2 > h) rad = h / 2;
    const float hx = w * 0.5f + grow, hy = h * 0.5f + grow;
    const float cx = x + w * 0.5f, cy = y + h * 0.5f;
    const float R = rad > 0 ? rad + grow : 0.f;
    const float half = ring * 0.5f;
    const float pad = (ring > 0 ? half : 0.f) + 1.f;
    int x0 = (int)floorf(cx - hx - pad), x1 = (int)ceilf(cx + hx + pad);
    int y0 = (int)floorf(cy - hy - pad), y1 = (int)ceilf(cy + hy + pad);
    int bx0 = 0, by0 = 0, bx1 = g.backW, by1 = g.backH;
    if (g_clipBox.on) {
        bx0 = std::max(bx0, g_clipBox.x0); by0 = std::max(by0, g_clipBox.y0);
        bx1 = std::min(bx1, g_clipBox.x1); by1 = std::min(by1, g_clipBox.y1);
    }
    x0 = std::max(x0, bx0); y0 = std::max(y0, by0);
    x1 = std::min(x1, bx1); y1 = std::min(y1, by1);
    if (x0 >= x1 || y0 >= y1) return true;
    gdip_flush();
    GdiFlush();
    const uint32_t col = ((uint32_t)r << 16) | ((uint32_t)g_ << 8) | (uint32_t)b;
    const int ia = a;
    const bool ov = ov_shapes_on();
    auto put = [&](uint32_t* p, int px, int py, float cov) {
        if (cov <= 0.f) return;
        int k = (int)(cov * ia + 0.5f);
        if (k >= 255) { *p = col; return; }
        if (k <= 0) return;
        if (ov && ov_shape_px(px, py, p, col, k)) return;
        uint32_t d = *p;
        uint32_t rb = ((col & 0xFF00FFu) * k + (d & 0xFF00FFu) * (255 - k) + 0x800080u) >> 8;
        uint32_t gg = ((col & 0x00FF00u) * k + (d & 0x00FF00u) * (255 - k) + 0x008000u) >> 8;
        *p = (rb & 0xFF00FFu) | (gg & 0x00FF00u);
    };
    /* signed distance to the edge: negative inside */
    const float ex = hx - R, ey = hy - R;
    auto dist = [&](float px, float py) {
        float qx = fabsf(px - cx) - ex, qy = fabsf(py - cy) - ey;
        float ox = qx > 0 ? qx : 0.f, oy = qy > 0 ? qy : 0.f;
        float in = qx > qy ? qx : qy;
        return sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0.f) - R;
    };
    auto cover = [&](float d) {
        float c = ring > 0 ? half + 0.5f - fabsf(d) : 0.5f - d;
        return c < 0 ? 0.f : (c > 1 ? 1.f : c);
    };
    const int stride = g.backW;
    const bool solid = ia >= 255;
    /* Per row, the pixels within w of the center column where the distance
       is at most t, or -1 if none (closed form of dist() along a row). */
    auto span = [&](float qy, float t) -> float {
        if (qy > R + t) return -1.f;
        if (qy <= 0.f) return hx + t;
        float rr = R + t;
        return ex + sqrtf(std::max(0.f, rr * rr - qy * qy));
    };
    /* constant-alpha blend for the inside of a translucent fill */
    const uint32_t ka = (uint32_t)ia, kb = 255u - ka;
    const uint32_t crb = (col & 0xFF00FFu) * ka, cg = (col & 0x00FF00u) * ka;
    for (int py = y0; py < y1; ++py) {
        uint32_t* row = g.backBits + (size_t)py * stride;
        const float qy = fabsf(py - cy) - ey;
        /* pixels outside [lo, hi] get nothing; inside [ilo, ihi] all the same */
        const float wOut = span(qy, ring > 0 ? half + 0.5f : 0.5f);
        if (wOut < 0.f) continue;
        int lo = std::max(x0, (int)ceilf(cx - wOut - 1.f)), hi = std::min(x1 - 1, (int)floorf(cx + wOut + 1.f));
        const float wIn = span(qy, ring > 0 ? -(half + 0.5f) : -0.5f);
        int ilo = hi + 1, ihi = hi;   /* empty */
        if (wIn >= 0.f) {
            ilo = std::max(lo, (int)ceilf(cx - wIn));
            ihi = std::min(hi, (int)floorf(cx + wIn));
            if (ilo > ihi) { ilo = hi + 1; ihi = hi; }
        }
        const int edgeEnd = std::min(ilo, hi + 1);
        for (int px = lo; px < edgeEnd; ++px) put(row + px, px, py, cover(dist((float)px, (float)py)));
        if (ilo <= ihi && ring <= 0) {
            if (solid) std::fill_n(row + ilo, ihi - ilo + 1, col);
            else
                for (int px = ilo; px <= ihi; ++px) {
                    if (ov && ov_shape_px(px, py, row + px, col, ia)) continue;
                    uint32_t d = row[px];
                    uint32_t rb = (crb + (d & 0xFF00FFu) * kb + 0x800080u) >> 8;
                    uint32_t gg = (cg + (d & 0x00FF00u) * kb + 0x008000u) >> 8;
                    row[px] = (rb & 0xFF00FFu) | (gg & 0x00FF00u);
                }
        }
        for (int px = std::max(ihi + 1, lo); px <= hi; ++px) put(row + px, px, py, cover(dist((float)px, (float)py)));
    }
    return true;
}

/* A wedge of a ring; false when it has to be drawn another way (turned). */
static bool soft_ring(int cx, int cy, int r0, int r1, float a0, float a1, int r, int g_, int b, int a) {
    if (!g.backBits || fabsf(g_spinDeg) >= 0.05f) return false;
    const bool full = a1 - a0 >= 359.9f;
    const float kPi = 3.14159265f;
    int x0 = cx - r1 - 1, x1 = cx + r1 + 2, y0 = cy - r1 - 1, y1 = cy + r1 + 2;
    int bx0 = 0, by0 = 0, bx1 = g.backW, by1 = g.backH;
    if (g_clipBox.on) {
        bx0 = std::max(bx0, g_clipBox.x0); by0 = std::max(by0, g_clipBox.y0);
        bx1 = std::min(bx1, g_clipBox.x1); by1 = std::min(by1, g_clipBox.y1);
    }
    x0 = std::max(x0, bx0); y0 = std::max(y0, by0);
    x1 = std::min(x1, bx1); y1 = std::min(y1, by1);
    if (x0 >= x1 || y0 >= y1) return true;
    gdip_flush();
    GdiFlush();
    const uint32_t col = ((uint32_t)r << 16) | ((uint32_t)g_ << 8) | (uint32_t)b;
    const float mid = (a0 + a1) * 0.5f * kPi / 180.f, half = (a1 - a0) * 0.5f * kPi / 180.f;
    const float mx = sinf(mid), my = -cosf(mid);
    const bool ov = ov_shapes_on();
    for (int py = y0; py < y1; ++py) {
        uint32_t* row = (uint32_t*)g.backBits + (size_t)py * g.backW;
        for (int px = x0; px < x1; ++px) {
            const float dx = px + 0.5f - cx, dy = py + 0.5f - cy;
            const float dist = sqrtf(dx * dx + dy * dy);
            float d = std::max((float)r0 - dist, dist - (float)r1);
            if (!full && dist > 0.001f) {
                /* how far past the slice's side lines */
                float c = (dx * mx + dy * my) / dist;
                c = std::clamp(c, -1.f, 1.f);
                const float ang = acosf(c);
                if (ang > half) {
                    const float over = ang - half;
                    d = std::max(d, over < kPi * 0.5f ? dist * sinf(over) : dist);
                }
            }
            float cov = 0.5f - d;
            if (cov <= 0.f) continue;
            if (cov > 1.f) cov = 1.f;
            const int k = (int)(cov * a + 0.5f);
            uint32_t* p = row + px;
            if (k >= 255) { *p = col; continue; }
            if (k <= 0) continue;
            if (ov && ov_shape_px(px, py, p, col, k)) continue;
            const uint32_t dd = *p;
            const uint32_t rb = ((col & 0xFF00FFu) * k + (dd & 0xFF00FFu) * (255 - k) + 0x800080u) >> 8;
            const uint32_t gg = ((col & 0x00FF00u) * k + (dd & 0x00FF00u) * (255 - k) + 0x008000u) >> 8;
            *p = (rb & 0xFF00FFu) | (gg & 0x00FF00u);
        }
    }
    return true;
}

/* Column-major 5x7, bit 0 at the top. Copied from std/gfx so a 3D export
   and the editor draw the same letters. Advance is 6 px, a line is 8. */
static const unsigned char kFont5x7[95][5] = {
    {0x00,0x00,0x00,0x00,0x00}, {0x00,0x00,0x5F,0x00,0x00}, {0x00,0x07,0x00,0x07,0x00},
    {0x14,0x7F,0x14,0x7F,0x14}, {0x24,0x2A,0x7F,0x2A,0x12}, {0x23,0x13,0x08,0x64,0x62},
    {0x36,0x49,0x56,0x20,0x50}, {0x00,0x08,0x07,0x03,0x00}, {0x00,0x1C,0x22,0x41,0x00},
    {0x00,0x41,0x22,0x1C,0x00}, {0x2A,0x1C,0x7F,0x1C,0x2A}, {0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x80,0x70,0x30,0x00}, {0x08,0x08,0x08,0x08,0x08}, {0x00,0x00,0x60,0x60,0x00},
    {0x20,0x10,0x08,0x04,0x02}, {0x3E,0x51,0x49,0x45,0x3E}, {0x00,0x42,0x7F,0x40,0x00},
    {0x72,0x49,0x49,0x49,0x46}, {0x21,0x41,0x49,0x4D,0x33}, {0x18,0x14,0x12,0x7F,0x10},
    {0x27,0x45,0x45,0x45,0x39}, {0x3C,0x4A,0x49,0x49,0x31}, {0x41,0x21,0x11,0x09,0x07},
    {0x36,0x49,0x49,0x49,0x36}, {0x46,0x49,0x49,0x29,0x1E}, {0x00,0x00,0x14,0x00,0x00},
    {0x00,0x40,0x34,0x00,0x00}, {0x00,0x08,0x14,0x22,0x41}, {0x14,0x14,0x14,0x14,0x14},
    {0x00,0x41,0x22,0x14,0x08}, {0x02,0x01,0x59,0x09,0x06}, {0x3E,0x41,0x5D,0x59,0x4E},
    {0x7C,0x12,0x11,0x12,0x7C}, {0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41}, {0x7F,0x09,0x09,0x09,0x01},
    {0x3E,0x41,0x41,0x51,0x73}, {0x7F,0x08,0x08,0x08,0x7F}, {0x00,0x41,0x7F,0x41,0x00},
    {0x20,0x40,0x41,0x3F,0x01}, {0x7F,0x08,0x14,0x22,0x41}, {0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x1C,0x02,0x7F}, {0x7F,0x04,0x08,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06}, {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,0x09,0x19,0x29,0x46},
    {0x26,0x49,0x49,0x49,0x32}, {0x01,0x01,0x7F,0x01,0x01}, {0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F}, {0x3F,0x40,0x38,0x40,0x3F}, {0x63,0x14,0x08,0x14,0x63},
    {0x03,0x04,0x78,0x04,0x03}, {0x61,0x51,0x49,0x45,0x43}, {0x00,0x7F,0x41,0x41,0x41},
    {0x02,0x04,0x08,0x10,0x20}, {0x00,0x41,0x41,0x41,0x7F}, {0x04,0x02,0x01,0x02,0x04},
    {0x40,0x40,0x40,0x40,0x40}, {0x00,0x03,0x07,0x08,0x00}, {0x20,0x54,0x54,0x54,0x78},
    {0x7F,0x48,0x44,0x44,0x38}, {0x38,0x44,0x44,0x44,0x20}, {0x38,0x44,0x44,0x48,0x7F},
    {0x38,0x54,0x54,0x54,0x18}, {0x08,0x7E,0x09,0x01,0x02}, {0x18,0xA4,0xA4,0xA4,0x7C},
    {0x7F,0x08,0x04,0x04,0x78}, {0x00,0x44,0x7D,0x40,0x00}, {0x40,0x80,0x84,0x7D,0x00},
    {0x7F,0x10,0x28,0x44,0x00}, {0x00,0x41,0x7F,0x40,0x00}, {0x7C,0x04,0x78,0x04,0x78},
    {0x7C,0x08,0x04,0x04,0x78}, {0x38,0x44,0x44,0x44,0x38}, {0xFC,0x18,0x24,0x24,0x18},
    {0x18,0x24,0x24,0x18,0xFC}, {0x7C,0x08,0x04,0x04,0x08}, {0x48,0x54,0x54,0x54,0x24},
    {0x04,0x3F,0x44,0x40,0x20}, {0x3C,0x40,0x40,0x20,0x7C}, {0x1C,0x20,0x40,0x20,0x1C},
    {0x3C,0x40,0x30,0x40,0x3C}, {0x44,0x28,0x10,0x28,0x44}, {0x1C,0xA0,0xA0,0xA0,0x7C},
    {0x44,0x64,0x54,0x4C,0x44}, {0x00,0x08,0x36,0x41,0x00}, {0x00,0x00,0x77,0x00,0x00},
    {0x00,0x41,0x36,0x08,0x00}, {0x08,0x04,0x08,0x10,0x08}
};

/* Walks the 5x7 pixel font and calls fill(px, py, size) for every lit cell.
   Shared by the plain GDI path and the rotated (hover-tilt) GDI+ path so the
   two stay identical in layout. */
template <typename Fill>
static void pixel_font_walk(int x, int y, const char* s, int scale, Fill&& fill) {
    static const unsigned char kGlyphMidDot[5] = {0x00, 0x00, 0x18, 0x18, 0x00}; /* U+00B7 · */
    static const unsigned char kGlyphBullet[5] = {0x00, 0x1C, 0x1C, 0x1C, 0x00}; /* U+2022 • */
    int cx = x, cy = y;
    const int adv = 6 * scale;
    const int lh = 8 * scale;
    const int tab = 24 * scale;
    const unsigned char* p = (const unsigned char*)s;
    while (*p) {
        uint32_t cp = *p++;
        if (cp >= 0x80) {
            /* Decode UTF-8 multi-byte codepoint so non-ASCII chars never emit "??". */
            if ((cp & 0xE0) == 0xC0 && (p[0] & 0xC0) == 0x80) {
                cp = ((cp & 0x1Fu) << 6) | (p[0] & 0x3Fu);
                p += 1;
            } else if ((cp & 0xF0) == 0xE0 && (p[0] & 0xC0) == 0x80 && (p[1] & 0xC0) == 0x80) {
                cp = ((cp & 0x0Fu) << 12) | ((p[0] & 0x3Fu) << 6) | (p[1] & 0x3Fu);
                p += 2;
            } else if ((cp & 0xF8) == 0xF0 && (p[0] & 0xC0) == 0x80 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
                cp = ((cp & 0x07u) << 18) | ((p[0] & 0x3Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu);
                p += 3;
            } else {
                cp = '?';
            }
        }
        if (cp == '\n') { cx = x; cy += lh; continue; }
        if (cp == '\t') {
            int cell = cx - x;
            if (cell < 0) cell = 0;
            cx = x + ((cell / tab) + 1) * tab;
            continue;
        }
        const unsigned char* col = nullptr;
        if (cp == 0x00B7) {
            col = kGlyphMidDot;
        } else if (cp == 0x2022) {
            col = kGlyphBullet;
        } else {
            int glyph = (int)cp;
            if (cp == 0x00A0) glyph = ' ';
            else if (cp == 0x2013 || cp == 0x2014 || cp == 0x2212) glyph = '-';
            else if (cp == 0x2018 || cp == 0x2019) glyph = '\'';
            else if (cp == 0x201C || cp == 0x201D) glyph = '"';
            else if (cp == 0x00D7) glyph = 'x';
            else if (cp < 32 || cp > 126) glyph = '?';
            col = kFont5x7[glyph - 32];
        }
        for (int i = 0; i < 5; ++i) {
            unsigned char bits = col[i];
            for (int j = 0; j < 8; ++j) {
                if (!(bits & (1u << j))) continue;
                fill(cx + i * scale, cy + j * scale, scale);
            }
        }
        cx += adv;
    }
}

struct TintKey {
    int id, w, h, rgb;
    bool operator==(const TintKey& o) const {
        return id == o.id && w == o.w && h == o.h && rgb == o.rgb;
    }
};
struct TintHash {
    size_t operator()(const TintKey& k) const {
        size_t h = (size_t)k.id * 1315423911u;
        h ^= ((size_t)k.w << 16) ^ (size_t)k.h;
        h ^= (size_t)k.rgb + 0x9e3779b9u + (h << 6) + (h >> 2);
        return h;
    }
};
/* Pictures at the size they are drawn, premultiplied BGRA, blended
   straight into the back buffer. GDI+ DrawImage scaled (and for a file
   picture, asked the WIC decoder about it) on every draw of every frame.
   rgb: the tint, or -1 untinted bilinear, -2 nearest neighbour. */
struct PixImage { int w = 0, h = 0; std::vector<uint32_t> px; };
static std::unordered_map<TintKey, PixImage, TintHash> g_pixCache;
static size_t g_pixBytes = 0;

static void pix_cache_clear() {
    g_pixCache.clear();
    g_pixBytes = 0;
}

static void pix_cache_drop_id(int id) {
    for (auto it = g_pixCache.begin(); it != g_pixCache.end(); ) {
        if (it->first.id == id) {
            g_pixBytes -= it->second.px.size() * 4;
            it = g_pixCache.erase(it);
        } else ++it;
    }
}

/* premultiplied over, inside the clip */
static bool pix_draw(const PixImage* img, int x, int y) {
    if (!img || !g.backBits) return false;
    int x0 = std::max(x, 0), y0 = std::max(y, 0);
    int x1 = std::min(x + img->w, g.backW), y1 = std::min(y + img->h, g.backH);
    if (g_clipBox.on) {
        x0 = std::max(x0, g_clipBox.x0); y0 = std::max(y0, g_clipBox.y0);
        x1 = std::min(x1, g_clipBox.x1); y1 = std::min(y1, g_clipBox.y1);
    }
    if (x0 >= x1 || y0 >= y1) return true;
    gdip_flush();
    GdiFlush();
    for (int yy = y0; yy < y1; ++yy) {
        const uint32_t* sp = &img->px[(size_t)(yy - y) * img->w + (x0 - x)];
        uint32_t* dp = g.backBits + (size_t)yy * g.backW + x0;
        for (int n = x1 - x0; n > 0; --n, ++sp, ++dp) {
            uint32_t s = *sp, a = s >> 24;
            if (a == 0) continue;
            if (a == 255) { *dp = s & 0x00FFFFFFu; continue; }
            uint32_t d = *dp, k = 255 - a;
            uint32_t rb = (s & 0xFF00FFu) + ((((d & 0xFF00FFu) * k + 0x800080u) >> 8) & 0xFF00FFu);
            uint32_t gg = (s & 0x00FF00u) + ((((d & 0x00FF00u) * k + 0x008000u) >> 8) & 0x00FF00u);
            *dp = (rb & 0xFF00FFu) | (gg & 0x00FF00u);
        }
    }
    return true;
}

static bool pix_ok() { return g.backBits && fabsf(g_spinDeg) < 0.05f; }
