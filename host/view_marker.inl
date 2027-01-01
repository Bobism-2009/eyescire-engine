// =============================================================================
// The X Y Z marker in the corner of a 3D view: six thick arms with a ball at the
// end, lit like a real object, turned the way the camera looks.
//
//   engine_view_marker(x, y, yaw, pitch, lit)   draws it around (x, y)
//   engine_view_marker_at(x, y)                 the arm at a pixel, 0 none
//   engine_view_marker_x / _y / _front(arm)     a ball's middle, and if it shows
// Arms: 1 2 3 are X Y Z, 4 5 6 are -X -Y -Z. Each pixel follows a ray to the
// shape; the picture is kept and only made again when something changes.
// =============================================================================

namespace {
struct VmPart { float ax, ay, az, dx, dy, dz, inv, r; float col[3]; int arm; };      /* from a along d, this thick */
constexpr int VM_R = 50, VM_W = VM_R * 2;     /* half its size in pixels */
constexpr float VM_ARM = 34.f, VM_BLEND = 3.7f;
struct VmState {
    bool made = false;
    float yaw = 0, pitch = 0;
    int lit = 0, cx = 0, cy = 0;
    uint32_t px[VM_W * VM_W];            /* color, and how much it covers on top */
    unsigned char arm[VM_W * VM_W];
    float bx[7], by[7];
} g_vm;

float vm_dist(const VmPart& q, float x, float y, float z) {
    const float wx = x - q.ax, wy = y - q.ay, wz = z - q.az;
    const float t = std::min(1.f, std::max(0.f, (wx * q.dx + wy * q.dy + wz * q.dz) * q.inv));
    const float ex = wx - t * q.dx, ey = wy - t * q.dy, ez = wz - t * q.dz;
    return std::sqrt(ex * ex + ey * ey + ez * ez) - q.r;
}
/* Distance to all of the parts, with a little roundness where they meet. */
float vm_all(const VmPart* const* p, int n, float x, float y, float z) {
    float a = 1e9f, b = 1e9f;      /* the two closest */
    for (int i = 0; i < n; ++i) {
        const float d = vm_dist(*p[i], x, y, z);
        if (d < a) { b = a; a = d; } else if (d < b) b = d;
    }
    const float h = 1.f - (b - a) / VM_BLEND;
    return h > 0 ? a - h * h * h * VM_BLEND / 6.f : a;
}

/* What one ray meets. */
struct VmHit { float c[3] = { 0, 0, 0 }; float diffuse = 0, nx = 0, ny = 0, nz = 0, z = 0; int arm = -1; };
struct VmNear { const VmPart* p[16]; int n = 0; float top = -60.f; };
/* Only what rays through this pixel can touch, and where that begins. */
VmNear vm_near(const VmPart* part, const VmPart* flat, int n, float x, float y) {
    VmNear o;
    for (int i = 0; i < n; ++i) {
        if (vm_dist(flat[i], x, y, 0) >= 2.5f) continue;
        o.p[o.n++] = &part[i];
        o.top = std::max(o.top, part[i].az + std::max(0.f, part[i].dz) + part[i].r + .5f);
    }
    return o;
}
VmHit vm_ray(const VmNear& o, const float* l, float x, float y) {
    VmHit h;
    const VmPart* const* near_ = o.p;
    const int m = o.n;
    float z = o.top;
    float d = 1;
    for (int k = 0; k < 40 && m && z > -48.f; ++k) {
        d = vm_all(near_, m, x, y, z);
        if (d < .05f) break;
        z -= d;
    }
    if (d >= .2f) return h;
    float ws = 0, best = 1e9f;
    for (int i = 0; i < m; ++i) {
        const VmPart& q = *near_[i];
        const float di = std::max(0.f, vm_dist(q, x, y, z));
        if (di < best) { best = di; h.arm = q.arm; }
        const float u = std::max(0.f, 1.f - di / VM_BLEND), w = m == 1 ? 1.f : u * u * u;
        if (w <= 0) continue;
        ws += w;
        /* each part pulls the surface its own way */
        const float wx = x - q.ax, wy = y - q.ay, wz = z - q.az, t = std::min(1.f, std::max(0.f, (wx * q.dx + wy * q.dy + wz * q.dz) * q.inv));
        const float k = w / (di + q.r);
        h.nx += (wx - t * q.dx) * k; h.ny += (wy - t * q.dy) * k; h.nz += (wz - t * q.dz) * k;
        for (int c = 0; c < 3; ++c) h.c[c] += q.col[c] * w;
    }
    const float nl = 1.f / (std::sqrt(h.nx * h.nx + h.ny * h.ny + h.nz * h.nz) + 1e-9f);
    h.nx *= nl; h.ny *= nl; h.nz *= nl; h.z = z;
    for (float& c : h.c) c /= ws;
    h.diffuse = .45f * std::max(0.f, h.nx * l[0] + h.ny * l[1] + h.nz * l[2]);
    return h;
}

void vm_make(float yaw, float pitch, int lit) {
    const float rad = 0.017453292f, cy = std::cos(yaw * rad), sy = std::sin(yaw * rad), cp = std::cos(pitch * rad), sp = std::sin(pitch * rad);
    /* the axes as the camera sees them: right, up, toward it */
    const float ax[3][3] = { { cy, -sp * sy, sy * cp }, { 0, cp, sp }, { -sy, -sp * cy, cy * cp } };
    static const float base[3][3] = { { 238, 70, 72 }, { 112, 196, 64 }, { 66, 140, 250 } };
    static const float hot[3] = { 255, 206, 54 }, back[3] = { 40, 44, 52 };
    VmPart part[16];
    int n = 0;
    auto add = [&](float k0, float k1, const float* a, float r, const float* c, float dark, int arm) {
        VmPart& q = part[n++];
        const float s = k1 - k0;
        q = { a[0] * k0, a[1] * k0, a[2] * k0, a[0] * s, a[1] * s, a[2] * s, s != 0 ? 1 / (s * s) : 0.f, r, {}, arm };
        for (int k = 0; k < 3; ++k) q.col[k] = std::pow((c[k] * (1 - dark) + back[k] * dark) / 255.f, 2.2f);
    };
    static const float pale[3] = { 236, 238, 242 };
    add(0, 0, ax[0], 6.5f, pale, 0, 0);
    for (int i = 0; i < 3; ++i) {
        const bool on = lit == i + 1, off = lit == i + 4;
        add(0, VM_ARM, ax[i], 4.6f, on ? hot : base[i], 0, i + 1);
        add(VM_ARM, VM_ARM, ax[i], 10.5f, on ? hot : base[i], 0, i + 1);
        add(0, -VM_ARM, ax[i], 4.0f, off ? hot : base[i], off ? 0.f : 0.42f, i + 4);
        add(-VM_ARM, -VM_ARM, ax[i], 8.5f, off ? hot : base[i], off ? 0.f : 0.42f, i + 4);
        g_vm.bx[i + 1] = ax[i][0] * VM_ARM;  g_vm.by[i + 1] = -ax[i][1] * VM_ARM;
        g_vm.bx[i + 4] = -ax[i][0] * VM_ARM; g_vm.by[i + 4] = ax[i][1] * VM_ARM;
    }
    VmPart flat[16];
    for (int i = 0; i < n; ++i) { VmPart& f = flat[i] = part[i]; f.az = f.dz = 0; const float ll = f.dx * f.dx + f.dy * f.dy; f.inv = ll > 1e-6f ? 1 / ll : 0.f; }
    const float ln = std::sqrt(.45f * .45f + .75f * .75f + .6f * .6f), lx = -.45f / ln, ly = .75f / ln, lz = .6f / ln;
    const float l[3] = { lx, ly, lz };
    auto nearest = [&](float x, float y, float z) {
        float m = 1e9f;
        for (int i = 0; i < n; ++i) m = std::min(m, vm_dist(part[i], x, y, z));
        return m;
    };
    /* how dark the corners are and how much light the other parts take away */
    auto shade = [&](const VmHit& h, float x, float y, float& ao, float& sh) {
        ao = sh = 1;
        for (float t : { 3.f, 7.f }) ao -= std::max(0.f, t - nearest(x + h.nx * t, y + h.ny * t, h.z + h.nz * t)) / t * .15f;
        if (h.diffuse > 0) for (float t : { 4.f, 9.f, 18.f })
            sh = std::min(sh, std::max(0.f, nearest(x + h.nx * .6f + lx * t, y + h.ny * .6f + ly * t, h.z + h.nz * .6f + lz * t) / (t * .5f) + .62f));
    };
    static VmHit hit[VM_W * VM_W];
    static float soft[VM_W * VM_W][2];
    static VmNear nears[VM_W * VM_W];
    par_rows(3, [&](int from, int to) {      /* every third row each: most of the work is in the middle */
    for (int part_ = from; part_ < to; ++part_) for (int py = part_; py < VM_W; py += 3) for (int px = 0; px < VM_W; ++px) {
        const int at = py * VM_W + px;
        const float x = px - VM_R + .5f, y = VM_R - py - .5f;
        nears[at] = x * x + y * y < 2200.f ? vm_near(part, flat, n, x, y) : VmNear();
        hit[at] = nears[at].n ? vm_ray(nears[at], l, x, y) : VmHit();
        soft[at][0] = soft[at][1] = 1;
        if (hit[at].arm >= 0) shade(hit[at], x, y, soft[at][0], soft[at][1]);
    }
    });
    par_rows(3, [&](int from, int to) {      /* every third row each: most of the work is in the middle */
    for (int part_ = from; part_ < to; ++part_) for (int py = part_; py < VM_W; py += 3) for (int px = 0; px < VM_W; ++px) {
        const int at = py * VM_W + px;
        const VmHit& h = hit[at];
        float sum[3] = { 0, 0, 0 };
        int cover = 0, rays = 1;
        auto put = [&](const VmHit& q, float ao, float sh) {
            const float light = (.78f * (.825f + .175f * q.ny) * std::max(.3f, ao) + q.diffuse * sh) * 1.35f;
            for (int k = 0; k < 3; ++k) sum[k] += std::min(1.f, q.c[k] * light);
            ++cover;
        };
        /* smooth where one part ends and another, or nothing, begins */
        bool edge = false;
        if (px && py && px < VM_W - 1 && py < VM_W - 1)
            for (int o : { -1, 1, -VM_W, VM_W }) edge = edge || hit[at + o].arm != h.arm;
        if (edge) {
            rays = 4;
            for (int s = 0; s < rays; ++s) {
                const float x = px - VM_R + (s % 2 + .5f) / 2, y = VM_R - py - (s / 2 + .5f) / 2;
                const VmHit q = vm_ray(nears[at], l, x, y);
                if (q.arm < 0) continue;
                float ao = soft[at][0], sh = soft[at][1];
                if (q.arm != h.arm) for (int o : { -1, 1, -VM_W, VM_W }) if (hit[at + o].arm == q.arm) { ao = soft[at + o][0]; sh = soft[at + o][1]; }
                put(q, ao, sh);
            }
        } else if (h.arm >= 0) put(h, soft[at][0], soft[at][1]);
        uint32_t v = 0;
        if (cover > 0) {
            v = (uint32_t)std::lround(cover * 255.f / rays) << 24;
            for (int k = 0; k < 3; ++k) v |= (uint32_t)std::lround(std::pow(sum[k] / cover, 1 / 2.2f) * 255.f) << (16 - 8 * k);
        }
        g_vm.px[at] = v;
        g_vm.arm[at] = (unsigned char)std::max(0, h.arm);
    }
    });
    g_vm.yaw = yaw; g_vm.pitch = pitch; g_vm.lit = lit; g_vm.made = true;
}
} // namespace

extern "C" void engine_view_marker(int cx, int cy, double yaw, double pitch, int lit) {
    if (!std::isfinite(yaw) || !std::isfinite(pitch)) return;
    if (!g_vm.made || std::fabs(g_vm.yaw - (float)yaw) > .05f || std::fabs(g_vm.pitch - (float)pitch) > .05f || g_vm.lit != lit)
        vm_make((float)yaw, (float)pitch, lit);
    g_vm.cx = cx; g_vm.cy = cy;
    if (!g.backBits) return;
    gdip_flush();
    GdiFlush();
    int x0 = 0, y0 = 0, x1 = g.backW, y1 = g.backH;
    if (g_clipBox.on) {
        x0 = std::max(x0, g_clipBox.x0); y0 = std::max(y0, g_clipBox.y0);
        x1 = std::min(x1, g_clipBox.x1); y1 = std::min(y1, g_clipBox.y1);
    }
    const bool ov = ov_shapes_on();
    for (int j = 0; j < VM_W; ++j) for (int i = 0; i < VM_W; ++i) {
        const int x = cx - VM_R + i, y = cy - VM_R + j;
        const uint32_t v = g_vm.px[j * VM_W + i], col = v & 0xFFFFFFu;
        const int k = (int)(v >> 24);
        if (!k || x < x0 || y < y0 || x >= x1 || y >= y1) continue;
        uint32_t* p = g.backBits + (size_t)y * g.backW + x;
        if (k == 255) { *p = col; continue; }
        if (ov && ov_shape_px(x, y, p, col, k)) continue;
        const uint32_t d = *p, rb = ((col & 0xFF00FFu) * k + (d & 0xFF00FFu) * (255 - k) + 0x800080u) >> 8;
        const uint32_t gg = ((col & 0x00FF00u) * k + (d & 0x00FF00u) * (255 - k) + 0x008000u) >> 8;
        *p = (rb & 0xFF00FFu) | (gg & 0x00FF00u);
    }
}
extern "C" int engine_view_marker_at(int x, int y) {
    const int i = x - g_vm.cx + VM_R, j = y - g_vm.cy + VM_R;
    return g_vm.made && i >= 0 && j >= 0 && i < VM_W && j < VM_W ? g_vm.arm[j * VM_W + i] : 0;
}
extern "C" int engine_view_marker_x(int arm) { return arm >= 1 && arm <= 6 ? g_vm.cx + (int)std::lround(g_vm.bx[arm]) : 0; }
extern "C" int engine_view_marker_y(int arm) { return arm >= 1 && arm <= 6 ? g_vm.cy + (int)std::lround(g_vm.by[arm]) : 0; }
extern "C" int engine_view_marker_front(int arm) {
    return arm >= 1 && arm <= 6 && engine_view_marker_at(engine_view_marker_x(arm), engine_view_marker_y(arm)) == arm ? 1 : 0;
}
