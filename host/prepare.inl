/* The "Preparing shaders" screen. The first time a scene is drawn, the
   materials are built and the graphics driver turns each of them into a
   program for the card, which can take many seconds. Meanwhile the 3D view
   window stays hidden and this screen is in its place.

   In the editor the rest of the window keeps working: the scene is simply not
   sent to the renderer while it is behind. A running game waits here instead,
   so nothing in it happens unseen.

   filament_bridge says how many programs were started and how far behind its
   drawing thread is (fb_prepare). Included by render3d.inl, inside r3d. */

using PrepClock = std::chrono::steady_clock;

struct Prep {
    bool on = true;          /* the 3D window is hidden; true until the first picture is ready */
    bool words = false;      /* the wait is long enough to say something */
    bool drawn = false;      /* a frame was sent; started0: the programs started before it */
    int started0 = 0;
    int quiet = 0;           /* frames in a row that needed nothing new, and how many are enough */
    int enough = 2;
    int known = 0;           /* programs started by the last time nothing was waiting */
    int base = 0;            /* programs started when the screen came up */
    int built = 0;           /* materials built from source since then */
    int expect = 25;         /* about how many programs a scene needs */
    bool begun = false;
    PrepClock::time_point since, painted, step;
    int done = -1;
    double bar = 0;
};
static Prep g_prep;
static bool g_prepHeld = false;    /* this frame's 3D was left out */
static bool g_prepDraw = false;    /* this frame's 3D is drawn, but not shown yet */
static bool g_prepMine = false;    /* this frame has the screen on it */
static bool g_prepUp = false;      /* the last frame had it */
static bool g_prepWaiting = false; /* a game stands still in prep_wait */
#ifdef __EMSCRIPTEN__
static bool prep_web_wait();
#endif

static double prep_secs(PrepClock::time_point from) {
    return std::chrono::duration<double>(PrepClock::now() - from).count();
}

/* frames the drawing thread still has; ms: how long it is on this one */
static int prep_status(int& programs, int& ms) {
    programs = ms = 0;
    return p_fb_prepare ? p_fb_prepare(&programs, &ms) : 0;
}

/* Is what holds the frames up new shaders? Some drivers (Linux inside Windows)
   give no count; there a long wait has to do as the sign. */
static bool prep_shaders(int programs, int ms) {
    return programs != g_prep.known || (programs == 0 && ms > 700);
}

static void prep_start(int programs, int expect) {
    g_prep = Prep{};
    g_prep.words = true;
    g_prep.begun = true;
    g_prep.since = PrepClock::now();
    g_prep.base = g_prep.known = programs;
    g_prep.expect = expect;
    g_prep.enough = 1;
}

static void prep_paint() {
    Prep& p = g_prep;
    const int x = C.sx, y = C.sy, w = T.w, h = T.h;
    /* in a game: on the scene's own background, in greys that show on it, and
       nothing but the background while the wait is short */
    const bool game = engine_ui_playing() != 0;
    const bool light = game && g.clearR * 3 + g.clearG * 6 + g.clearB > 1280;
    if (game) engine_fill_rect(x, y, w, h, g.clearR, g.clearG, g.clearB);
    else engine_fill_rect(x, y, w, h, 21, 21, 21);
    if (!p.words && p.built == 0 && prep_secs(p.since) > 1.5) p.words = true;
    if (!p.words || w < 220 || h < 90) return;
    if (game && prep_secs(p.since) < 0.8) return;

    int programs, ms;
    prep_status(programs, ms);
    const int done = p.built + 3 * std::max(0, programs - p.base);   /* a program takes longer than a material */
    const auto now = PrepClock::now();
    if (done != p.done) { p.done = done; p.step = now; }
    /* a slow one still creeps toward its own end */
    const int total = std::max(3 * p.expect + (p.built ? 16 : 0), done + 4);
    double want = std::min(1.0, (done + 2.7 * (1.0 - std::exp(-prep_secs(p.step) / 1.5))) / total);
    if (programs == 0) want = std::max(want, 0.95 - 0.8 * std::exp(-prep_secs(p.since) / 8.0));   /* no count */
    const double dt = std::clamp(prep_secs(p.painted), 0.0, 0.25);
    p.painted = now;
    p.bar = std::max(p.bar, p.bar + (want - p.bar) * std::min(1.0, dt * 6.0));

    const std::string face = g.fontFace;
    const int size = g.fontSize, bold = g.fontBold;
    const int cx = x + w / 2, cy = y + h / 2;
    const char* title = "Preparing shaders";
    const char* note = "The first time takes a moment";
    splash_use_face("Segoe UI", 20);
    /* a grey so far from the background toward white, or toward black on a light one */
    auto grey = [&](int part, int& r, int& gr, int& b) {
        const int to = light ? 0 : 255;
        r = g.clearR + (to - g.clearR) * part / 100;
        gr = g.clearG + (to - g.clearG) * part / 100;
        b = g.clearB + (to - g.clearB) * part / 100;
    };
    int r = 225, gr = 225, b = 225;
    if (game) grey(75, r, gr, b);
    engine_text(cx - engine_text_width(title) / 2, cy - 42, title, r, gr, b);
    const int bw = std::min(280, w - 60), bh = game ? 2 : 4;
    r = gr = b = 56;
    if (game) grey(15, r, gr, b);
    engine_fill_rect(cx - bw / 2, cy, bw, bh, r, gr, b);
    r = 0; gr = 112; b = 224;
    if (game) grey(75, r, gr, b);
    engine_fill_rect(cx - bw / 2, cy, std::max(2, (int)(bw * p.bar)), bh, r, gr, b);
    splash_use_face("Segoe UI", 14);
    r = gr = b = 140;
    if (game) grey(45, r, gr, b);
    engine_text(cx - engine_text_width(note) / 2, cy + 18, note, r, gr, b);
    splash_restore_face(face, size, bold);
}

/* fb_build_note: a material is about to be built from source, on this thread
   and in the middle of a frame, so only the view's own place is repainted */
static void prep_building() {
    if (!g_prep.on || !g.hwnd || !g.backBits || T.w < 8 || T.h < 8) return;
    ++g_prep.built;
    g_prep.words = true;
    if (g.letterboxEnabled || g.clientW != g.width || g.clientH != g.height) return;
    if (C.sx < 0 || C.sy < 0 || C.sx + T.w > g.backW || C.sy + T.h > g.backH) return;
    engine_clear_clip();
    prep_paint();
    if (!win_put_begin()) return;
    win_put(C.sx, C.sy, T.w, T.h);
    win_put_end();
    g_shownOk = false;
}

/* At the start of a frame. True: leave its 3D out, the renderer is behind. */
static bool prep_hold() {
    Prep& p = g_prep;
    if (!p_fb_prepare) { p.on = false; return false; }
    int programs, ms;
    const int behind = prep_status(programs, ms);
    if (glb::g_armCapture) { p.on = false; p.known = programs; return false; }   /* a screenshot waits for the real picture */
    if (!p.on) {
        if (behind == 0 || ms < 100) p.known = programs;
        else if (ms > 600 && prep_shaders(programs, ms) && !engine_ui_playing()) prep_start(p.known, 6);
        if (!p.on) return false;
    }
    if (behind > 0) {
        if (ms < 60000) return true;
        p.on = false;   /* no news for a minute: whatever this is, it is not shaders */
        return false;
    }
    if (p.drawn) p.quiet = programs == p.started0 ? p.quiet + 1 : 0;
    p.drawn = true;
    p.started0 = programs;
    if (p.quiet >= p.enough) { p.on = false; p.known = programs; }
    return false;
}

static bool prep_first_due() { return !g_prep.begun && g_wantFilament; }

/* True for the first 3D frame of all. */
static bool prep_first() {
    if (g_prep.begun) return false;
    g_prep.begun = true;
    g_prep.since = PrepClock::now();
    return g_wantFilament != 0;
}

/* A game stands still here until the renderer has caught up. */
static void prep_wait() {
    int programs, ms;
    g_prepWaited = g_prepWaiting = true;
#ifdef __EMSCRIPTEN__
    prep_web_wait();
    return;   /* a page cannot be kept waiting: web_tick asks again before each frame */
#endif
    do {
        engine_clear_clip();
        prep_paint();
        if (!present_changes()) {
            compose_frame();
#ifdef _WIN32
            if (g.frontDC) {
                HDC to = GetDC(g.hwnd);
                BitBlt(to, 0, 0, g.clientW, g.clientH, g.frontDC, 0, 0, SRCCOPY);
                ReleaseDC(g.hwnd, to);
            }
#endif
        }
        if (prep_status(programs, ms) == 0) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
        if (!engine_pump()) break;
    } while (prep_status(programs, ms) > 0 && ms < 60000);
    g_prepWaiting = false;
}

#ifdef __EMSCRIPTEN__
/* True: the game still stands still, and the screen for it was painted. */
static bool prep_web_wait() {
    int programs, ms;
    if (!g_prepWaiting) return false;
    if (prep_status(programs, ms) == 0) { g_prepWaiting = false; g_prepWaited = true; return false; }
    engine_clear_clip();
    prep_paint();
    if (!present_changes()) compose_frame();
    return true;
}
#endif

/* After a frame of a running game was sent: when new shaders hold it up for
   longer than a hitch, the screen comes up. */
static bool prep_game_behind() {
    int programs, ms;
    if (!p_fb_prepare || g_prep.on || !engine_ui_playing() || glb::g_armCapture) return false;
#ifdef __EMSCRIPTEN__
    if (prep_status(programs, ms) == 0) return false;
    prep_start(g_prep.known, 6);
    return true;
#endif
    for (;;) {
        const int behind = prep_status(programs, ms);
        if (behind == 0 || (behind == 1 && ms < 100) || !prep_shaders(programs, ms)) return false;
        /* once the scene has been up, a short stop is better than the whole
           picture going away and coming back */
        if (ms > (prep_secs(g_prep.since) > 20.0 ? 2500 : 400)) { prep_start(g_prep.known, 6); return true; }
        g_prepWaited = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
}
