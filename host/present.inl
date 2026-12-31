/* What Windows and Linux share of showing a frame: the view settings, the
   animation clock and sending only the changed parts of the back buffer. The
   host defines win_put_begin / win_put / win_put_end (back buffer to window,
   same place) and release_front_buffer before this. */

static int g_viewHole = 0, g_viewX = 0, g_viewY = 0, g_viewW = 0, g_viewH = 0;

static void view_hole(int on, int x, int y, int w, int h) {
    g_viewHole = on;
    g_viewX = x;
    g_viewY = y;
    g_viewW = w;
    g_viewH = h;
}

/* 1 waits for the monitor. The 3D view uses the GL swap interval. A 2D frame
   has no GL swap, so present waits with DwmFlush instead. */
static int g_vsync = 1;
static int g_hd = 0;          /* 1: the 3D picture is drawn at twice the resolution */
static int g_aa = 1;          /* 1: smooth the edges of the 3D picture */
static int g_shadows = 1;     /* 1: directional light casts a soft-edged shadow map */
static int g_fog = 0;         /* 1: far objects fade into g_fogR/G/B */
static int g_fogR = 168, g_fogG = 186, g_fogB = 206;
static int g_fogDist = 4800;  /* scene pixels until an object is fully the fog color */
static int g_fogQuality = 1;  /* volumetric fog: 0 low, 1 medium, 2 high */
static int g_shadowQuality = 1; /* Filament shadows: 0 low (hard edge), 1 medium, 2 high */
static int g_glPresented = 0;

extern "C" int engine_vsync() { return g_vsync ? 1 : 0; }
extern "C" int engine_aa() { return g_aa ? 1 : 0; }

static void anim_tick() {
    float dt = (float)g.dtSeconds;
    if (dt < 0.f) dt = 0.f;
    if (dt > 0.1f) dt = 0.1f;
    if (dt == 0.f) return;
    for (Entity& e : g.entities) {
        if (!e.active || e.animHold || e.animFps <= 0) continue;
        if (e.animMotion.empty()) e.animTime += dt;
        else if (e.motionOn || !e.motionWait) {
            e.animTime += dt * e.motionRate;
            const double span = engine_entity_anim_span((int)(&e - g.entities.data())) / 1000.0;
            if (e.motionRate < 0 && e.animTime <= 0) {
                e.animTime = 0;
                e.motionOn = 0;
                if (e.motionWait == 0) e.animHold = 1;
            } else if (e.motionOn && !e.animLoop && e.animTime >= span) { e.animTime = span; e.motionOn = 0; }
        }
        if (e.animTime > 100000.0) e.animTime = 0;
    }
}


/* When the window shows the back buffer 1:1, only the pixels that differ from
   the last frame go to it: a 1080p window is 8 MB, and copying all of it (into
   the front buffer, then to the window) took longer than drawing the scene.
   A repaint, a resize or a moved 3D view sends everything again. */
static std::vector<uint32_t> g_shown;      /* what the window holds */
static bool g_shownOk = false;

static bool present_changes() {
    if (!g.backBits || g.letterboxEnabled || g.clientW != g.width || g.clientH != g.height ||
        g.backW != g.width || g.backH != g.height) { g_shownOk = false; return false; }
    release_front_buffer();   /* a repaint copies the back buffer meanwhile */
    const int W = g.backW, H = g.backH;
    static int hx0 = 0, hy0 = 0, hx1 = 0, hy1 = 0;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;      /* the 3D child window: left uncovered */
    if (g_viewHole && g_viewW > 0 && g_viewH > 0) {
        x0 = std::clamp(g_viewX, 0, W); y0 = std::clamp(g_viewY, 0, H);
        x1 = std::clamp(g_viewX + g_viewW, x0, W); y1 = std::clamp(g_viewY + g_viewH, y0, H);
    }
    if (g_shown.size() != (size_t)W * H) { g_shown.assign((size_t)W * H, 0); g_shownOk = false; }
    if (x0 != hx0 || y0 != hy0 || x1 != hx1 || y1 != hy1) g_shownOk = false;
    hx0 = x0; hy0 = y0; hx1 = x1; hy1 = y1;
    const bool all = !g_shownOk;
    if (!win_put_begin()) return true;
    const int band = 16, cell = 64;
    /* one strip of the window, sent as runs of changed cells */
    struct Strip { int x0, x1, y0, y1; std::vector<uint8_t> diff; };
    static std::vector<Strip> strips;
    size_t used = 0;
    auto strip = [&](int sx0, int sx1, int sy0, int sy1) {
        if (sx0 >= sx1 || sy0 >= sy1) return;
        if (used == strips.size()) strips.emplace_back();
        Strip& s = strips[used++];
        s.x0 = sx0; s.x1 = sx1; s.y0 = sy0; s.y1 = sy1;
        s.diff.assign((size_t)(sx1 - sx0 + cell - 1) / cell, 0);
    };
    auto compare = [&](Strip& s) {
        for (int x = s.x0, c = 0; x < s.x1; x += cell, ++c) {
            const size_t n = (size_t)(std::min(x + cell, s.x1) - x) * 4;
            for (int y = s.y0; y < s.y1; ++y) {
                const uint32_t* a = g.backBits + (size_t)y * W + x;
                uint32_t* b = g_shown.data() + (size_t)y * W + x;
                if (std::memcmp(a, b, n) != 0) { s.diff[(size_t)c] = 1; std::memcpy(b, a, n); }
            }
        }
    };
    auto send = [&](const Strip& s) {
        const int sx0 = s.x0, sx1 = s.x1, sy0 = s.y0, sy1 = s.y1;
        for (int x = sx0, run = -1, c = 0; x <= sx1; x += cell, ++c) {
            const int xe = std::min(x + cell, sx1);
            const bool diff = x < sx1 && (all || s.diff[(size_t)c]);
            if (diff && run < 0) run = x;
            if (run >= 0 && (!diff || xe >= sx1)) {
                const int end = diff ? xe : x;
                win_put(run, sy0, end - run, sy1 - sy0);
                run = -1;
            }
        }
    };
    for (int y = 0; y < H;) {
        int ye = std::min(y + band, H);
        const bool inHole = y >= y0 && y < y1;
        if (y < y0) ye = std::min(ye, y0);
        else if (inHole) ye = std::min(ye, y1);
        if (inHole) { strip(0, x0, y, ye); strip(x1, W, y, ye); }
        else strip(0, W, y, ye);
        y = ye;
    }
    /* comparing is most of the work; the helper threads share it */
    par_rows((int)used, [&](int a, int e) { for (int i = a; i < e; ++i) compare(strips[(size_t)i]); });
    for (size_t i = 0; i < used; ++i) send(strips[i]);
    win_put_end();
    g_shownOk = true;
    return true;
}
