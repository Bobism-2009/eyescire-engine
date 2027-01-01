// =============================================================================
// Smooth shapes from points: lines of any width and filled outlines, with soft
// edges, on the 2D layer. Over a 3D view they blend with the picture behind.
// The editor's move, rotate and scale handles are drawn with them.
//
//   engine_shape_begin()                 a new shape
//   engine_shape_point(x, y)             its next point, parts of a pixel count
//   engine_shape_hull()                  keeps only the outline around all points
//   engine_shape_stroke(width, color)    a line along the points
//   engine_shape_fill(color)             the area inside them
// The points stay, so one shape can be filled and then stroked.
// =============================================================================

namespace {
struct ShapePt { float x, y; };
std::vector<ShapePt> g_shape;
std::vector<float> g_shapeCov;

/* The pixels a shape can touch, inside the window and the clip. */
struct ShapeBox { int x0, y0, x1, y1; };
bool shape_box(float pad, ShapeBox& b) {
    if (g_shape.empty() || !g.backBits) return false;
    float lx = 1e9f, ly = 1e9f, hx = -1e9f, hy = -1e9f;
    for (const ShapePt& p : g_shape) {
        lx = std::min(lx, p.x); ly = std::min(ly, p.y);
        hx = std::max(hx, p.x); hy = std::max(hy, p.y);
    }
    int cx0 = 0, cy0 = 0, cx1 = g.backW, cy1 = g.backH;
    if (g_clipBox.on) {
        cx0 = std::max(cx0, g_clipBox.x0); cy0 = std::max(cy0, g_clipBox.y0);
        cx1 = std::min(cx1, g_clipBox.x1); cy1 = std::min(cy1, g_clipBox.y1);
    }
    b.x0 = std::max(cx0, (int)std::floor(std::max(lx - pad, -1e6f)));
    b.y0 = std::max(cy0, (int)std::floor(std::max(ly - pad, -1e6f)));
    b.x1 = std::min(cx1, (int)std::ceil(std::min(hx + pad, 1e6f)) + 1);
    b.y1 = std::min(cy1, (int)std::ceil(std::min(hy + pad, 1e6f)) + 1);
    return b.x0 < b.x1 && b.y0 < b.y1;
}

/* Puts the color on the pixels, as strong as each is covered. */
void shape_put(const ShapeBox& b, int r, int g_, int bl, int a) {
    gdip_flush();
    GdiFlush();
    const uint32_t col = ((uint32_t)(r & 255) << 16) | ((uint32_t)(g_ & 255) << 8) | (uint32_t)(bl & 255);
    const bool ov = ov_shapes_on();
    const int w = b.x1 - b.x0;
    for (int y = b.y0; y < b.y1; ++y) {
        const float* c = &g_shapeCov[(size_t)(y - b.y0) * w];
        uint32_t* row = g.backBits + (size_t)y * g.backW;
        for (int x = b.x0; x < b.x1; ++x, ++c) {
            const int k = (int)(std::min(*c, 1.f) * a + 0.5f);
            if (k <= 0) continue;
            if (k >= 255) { row[x] = col; continue; }
            if (ov && ov_shape_px(x, y, row + x, col, k)) continue;
            const uint32_t d = row[x];
            const uint32_t rb = ((col & 0xFF00FFu) * k + (d & 0xFF00FFu) * (255 - k) + 0x800080u) >> 8;
            const uint32_t gg = ((col & 0x00FF00u) * k + (d & 0x00FF00u) * (255 - k) + 0x008000u) >> 8;
            row[x] = (rb & 0xFF00FFu) | (gg & 0x00FF00u);
        }
    }
}
} // namespace

extern "C" void engine_shape_begin() { g_shape.clear(); }
extern "C" void engine_shape_point(double x, double y) {
    if (std::isfinite(x) && std::isfinite(y) && g_shape.size() < 65536) g_shape.push_back({ (float)x, (float)y });
}

extern "C" void engine_shape_hull() {
    std::vector<ShapePt>& p = g_shape;
    if (p.size() < 3) return;
    std::sort(p.begin(), p.end(), [](const ShapePt& a, const ShapePt& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    std::vector<ShapePt> h(p.size() * 2);
    size_t n = 0;
    auto add = [&](const ShapePt& q, size_t keep) {
        while (n >= keep && (h[n - 1].x - h[n - 2].x) * (q.y - h[n - 2].y) - (h[n - 1].y - h[n - 2].y) * (q.x - h[n - 2].x) <= 0) --n;
        h[n++] = q;
    };
    for (const ShapePt& q : p) add(q, 2);
    const size_t low = n + 1;
    for (size_t i = p.size() - 1; i-- > 0;) add(p[i], low);
    h.resize(n > 1 ? n - 1 : n);
    p = h;
}

extern "C" void engine_shape_stroke(double width, int r, int g_, int b, int a) {
    const float half = (float)std::max(width, 0.1) * 0.5f;
    ShapeBox bx;
    if (a <= 0 || !shape_box(half + 1.f, bx)) return;
    const int w = bx.x1 - bx.x0;
    g_shapeCov.assign((size_t)w * (bx.y1 - bx.y0), 0.f);
    const size_t n = g_shape.size();
    for (size_t i = 0; i < std::max<size_t>(1, n - 1); ++i) {
        const ShapePt p = g_shape[i], q = g_shape[std::min(i + 1, n - 1)];
        const float vx = q.x - p.x, vy = q.y - p.y, l2 = vx * vx + vy * vy, pad = half + 1.f;
        const int y0 = std::max(bx.y0, (int)std::floor(std::min(p.y, q.y) - pad)), y1 = std::min(bx.y1 - 1, (int)std::ceil(std::max(p.y, q.y) + pad));
        const int x0 = std::max(bx.x0, (int)std::floor(std::min(p.x, q.x) - pad)), x1 = std::min(bx.x1 - 1, (int)std::ceil(std::max(p.x, q.x) + pad));
        for (int y = y0; y <= y1; ++y) {
            float* c = &g_shapeCov[(size_t)(y - bx.y0) * w] - bx.x0;
            for (int x = x0; x <= x1; ++x) {
                const float wx = x - p.x, wy = y - p.y;
                const float t = l2 > 0 ? std::min(1.f, std::max(0.f, (wx * vx + wy * vy) / l2)) : 0.f;
                const float ex = wx - vx * t, ey = wy - vy * t, d2 = ex * ex + ey * ey;
                if (d2 >= (half + 0.5f) * (half + 0.5f)) continue;
                const float k = half + 0.5f - std::sqrt(d2);
                if (k > c[x]) c[x] = std::min(k, 1.f);
            }
        }
    }
    shape_put(bx, r, g_, b, a);
}

/* Each edge adds the area to its right, pixel by pixel; summed along a row that
   is how much of each pixel lies inside. */
extern "C" void engine_shape_fill(int r, int g_, int b, int a) {
    ShapeBox bx;
    if (a <= 0 || g_shape.size() < 3 || !shape_box(1.f, bx)) return;
    const int w = bx.x1 - bx.x0, h = bx.y1 - bx.y0;
    g_shapeCov.assign((size_t)w * h, 0.f);
    for (size_t i = 0; i < g_shape.size(); ++i) {
        ShapePt p = g_shape[i], q = g_shape[(i + 1) % g_shape.size()];
        p.x += 0.5f - bx.x0; p.y += 0.5f - bx.y0; q.x += 0.5f - bx.x0; q.y += 0.5f - bx.y0;
        if (p.y == q.y) continue;
        float dir = 1.f;
        if (p.y > q.y) { std::swap(p, q); dir = -1.f; }
        const float slope = (q.x - p.x) / (q.y - p.y);
        for (int y = std::max(0, (int)std::floor(p.y)); y < std::min(h, (int)std::ceil(q.y)); ++y) {
            const float ya = std::max(p.y, (float)y), yb = std::min(q.y, (float)y + 1.f);
            if (yb <= ya) continue;
            float xa = p.x + (ya - p.y) * slope, xb = p.x + (yb - p.y) * slope;
            if (xa > xb) std::swap(xa, xb);
            const float dy = (yb - ya) * dir;
            float* c = &g_shapeCov[(size_t)y * w];
            float before = 0.f;
            for (int x = std::max(0, (int)std::floor(std::min(xa, (float)w))); x < w; ++x) {
                /* how much of the edge's height is left of this pixel's middle, on average */
                float in;
                const float l = (float)x, rr = l + 1.f;
                if (xb <= l) in = 1.f;
                else if (xa >= rr) in = 0.f;
                else if (xb - xa < 1e-4f) in = rr - xa;
                else {
                    auto area = [&](float t) { const float u = std::min(std::max(t - xa, 0.f), xb - xa); return u * u / (2.f * (xb - xa)) + std::max(t - xb, 0.f); };
                    in = area(rr) - area(l);
                }
                in = std::min(1.f, std::max(0.f, in));
                c[x] += (in - before) * dy;
                before = in;
                if (in >= 1.f) break;
            }
        }
    }
    for (int y = 0; y < h; ++y) {
        float* c = &g_shapeCov[(size_t)y * w], sum = 0.f;
        for (int x = 0; x < w; ++x) { sum += c[x]; c[x] = std::fabs(sum); }
    }
    shape_put(bx, r, g_, b, a);
}
