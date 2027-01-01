// =============================================================================
// Eyescire Engine - the window, 2D drawing, text and pictures on Linux.
// Included inside host/engine.cpp when !defined(_WIN32).
//
// Rectangles, rounded shapes, pictures and letters are written straight into
// the back buffer's pixels by the same code as on Windows (soft_draw.inl).
// Cairo draws what is turned or curved, and makes the letters.
// =============================================================================

#pragma once
#if !defined(_WIN32)

#ifndef __EMSCRIPTEN__
#include <cairo/cairo-ft.h>
#endif

static float g_spinDeg = 0.f;
static int   g_spinCx  = 0;
static int   g_spinCy  = 0;
static bool  g_mouseLocked = false;
static int   g_mouseLockDx = 0;
static int   g_mouseLockDy = 0;
static int   g_clipDepth = 0;

/* Cairo and this file draw into the same memory at once: nothing is held back */
static void gdip_flush() {}
static inline void GdiFlush() {}
static void clip_hold() {}
static void round_gfx_drop() {}
static void clip_stack_reset() { g_clipDepth = 0; }

#include "soft_draw.inl"

extern "C" void engine_spin_set(int cx, int cy, float deg) {
    if (deg > 360.f || deg < -360.f) deg = fmodf(deg, 360.f);
    g_spinCx = cx; g_spinCy = cy; g_spinDeg = deg;
}
static bool lx_turned() { return fabsf(g_spinDeg) >= 0.05f; }

/* A Cairo context on the back buffer with the current clip and spin; ends
   with cairo_restore. Null when there is no back buffer. */
static cairo_t* lx_begin() {
    cairo_t* cr = eyescire_linux::g_lx.cr;
    if (!cr) return nullptr;
    cairo_save(cr);
    if (g_clipBox.on) {
        cairo_rectangle(cr, g_clipBox.x0, g_clipBox.y0, std::max(0, g_clipBox.x1 - g_clipBox.x0), std::max(0, g_clipBox.y1 - g_clipBox.y0));
        cairo_clip(cr);
    }
    if (lx_turned()) {
        cairo_translate(cr, g_spinCx, g_spinCy);
        cairo_rotate(cr, g_spinDeg * 3.14159265358979323846 / 180.0);
        cairo_translate(cr, -g_spinCx, -g_spinCy);
    }
    return cr;
}
static void lx_color(cairo_t* cr, int r, int g_, int b, int a = 255) {
    cairo_set_source_rgba(cr, std::clamp(r, 0, 255) / 255.0, std::clamp(g_, 0, 255) / 255.0,
                          std::clamp(b, 0, 255) / 255.0, std::clamp(a, 0, 255) / 255.0);
}

/* ============================================================ */
/*  The window                                                  */
/* ============================================================ */

/* The window shows the back buffer 1:1, or this scaled copy of it. */
static eyescire_linux::Buffer g_lxFront;
static void release_front_buffer() { if (g_lxFront.px) eyescire_linux::buffer_free(g_lxFront); }

static bool win_put_begin() { return eyescire_linux::g_lx.win != 0; }
static void win_put(int x, int y, int w, int h) { eyescire_linux::buffer_put(eyescire_linux::g_lx.back, x, y, w, h); }
/* wait until the server has read the shared pixels: the next frame overwrites them */
static void win_put_end() { XSync(eyescire_linux::g_lx.dpy, 0); }

static void sfx_tick();
static void sfx_on_scene_loaded();
static void sfx_shutdown();
static void part_tick();
static void part_reset();
static void env_step(float dt);
static void env_save_header(std::ostream& f);
static void env_reset();
static int env_try_load_line(const std::string& line);
static void env_apply_day();
static void glass_on_scene_load();
static std::string g_settingsBase;   /* scene settings as last seen by undo */
static bool g_settingsBaseOk = false;
static std::string scene_settings_text();
static void scene_settings_apply(const std::string& text);
static std::string ui_theme_text();                       /* ui_style.inl */
static void ui_theme_apply_text(const std::string& text);
static void mcp_tick();
static void mcp_shutdown();
namespace r3d { void overlay_present(); void ent_maps_invalidate(); }
extern "C" void engine_tilemap_destroy();
extern "C" void engine_music_stop();

#include "present.inl"

static void lx_back(int w, int h) {
    using namespace eyescire_linux;
    back_make(w, h);
    g.width = w;
    g.height = h;
    g.backDC = g_lx.cr;
    g.bitsDC = g_lx.cr;
    g.backBits = g_lx.back.px;
    g.backW = g_lx.back.w;
    g.backH = g_lx.back.h;
    g_shownOk = false;
}

/* No window and no back buffer: for hosts that draw with something else. */
extern "C" int engine_init_headless(int w, int h) {
    if (g.entities.empty()) g.entities.assign(kEntityMax, Entity{});
    g.width = w > 0 ? w : 640;
    g.height = h > 0 ? h : 480;
    g.quit = false;
    update_display_layout();
    return 1;
}

/* Runs a command line without waiting for it. The program is not this one's
   child, so nothing is left behind when it ends. */
extern "C" int engine_launch(const char* cmd_line, const char* cwd) {
    if (ext_block("engine_launch")) return 0;
    if (!cmd_line || !*cmd_line) return 0;
#ifdef __EMSCRIPTEN__
    return 0;   /* a page starts no programs */
#else
    const std::string cmd = std::string("exec ") + cmd_line;
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() != 0) _exit(0);
        setsid();
        for (int fd = 3; fd < 256; ++fd) close(fd);
        if (cwd && *cwd && chdir(cwd) != 0) _exit(127);
        execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)nullptr);
        _exit(127);
    }
    if (pid > 0) waitpid(pid, nullptr, 0);
    return pid > 0 ? 1 : 0;
#endif
}

/* A window bigger than the desktop is shrunk to fit, keeping its shape. */
static void clamp_window_to_work(int& w, int& h) {
    int maxW = 0, maxH = 0;
    eyescire_linux::work_area(maxW, maxH);
    if (eyescire_linux::g_lx.wm && !eyescire_linux::g_lx.ownCaption) maxH -= 38;   /* its title bar */
    if (maxW < 640 || maxH < 360 || (w <= maxW && h <= maxH)) return;
    const double s = std::min((double)maxW / w, (double)maxH / h);
    w = std::max(640, (int)(w * s));
    h = std::max(360, (int)(h * s));
}

extern "C" int engine_init(int w, int h, const char* title) {
    if (g.hwnd) return 1;
    if (!eyescire_linux::init(w, h, title)) {
        std::fprintf(stderr, "[eyescire] cannot open a window: no X display (DISPLAY is %s)\n",
                     std::getenv("DISPLAY") ? std::getenv("DISPLAY") : "not set");
        return 0;
    }
    int cw = w, ch = h;
    clamp_window_to_work(cw, ch);
    if (cw != w || ch != h) {
        w = cw; h = ch;
        XResizeWindow(eyescire_linux::g_lx.dpy, eyescire_linux::g_lx.win, (unsigned)w, (unsigned)h);
        eyescire_linux::g_lx.width = w;
        eyescire_linux::g_lx.height = h;
    }
    g.entities.assign(kEntityMax, Entity{});
    g.quit = false;
    g.hwnd = (HWND)(uintptr_t)eyescire_linux::g_lx.win;
    lx_back(w, h);
    std::fill_n(g.backBits, (size_t)g.backW * g.backH, 0x181A20u);
    update_display_layout();
    return 1;
}

static void lx_images_clear();
static void lx_fonts_clear();

extern "C" void engine_shutdown() {
    save_quit_hook();
    mcp_shutdown();
    engine_music_stop();
    sfx_shutdown();
    engine_tilemap_destroy();
    engine_physics_end();
    for (auto& kv : g.dlls) dll_entry_free(kv.second);
    g.dlls.clear();
    g.dllByPath.clear();
    g.dllIsExt.clear();
    g.dllExtFull.clear();
    content_temps_cleanup();
    lx_images_clear();
    lx_fonts_clear();
    release_front_buffer();
    eyescire_linux::shutdown();
    g.backDC = g.bitsDC = nullptr;
    g.backBits = nullptr;
    g.backW = g.backH = 0;
    g.hwnd = nullptr;
    g.quit = true;
}

extern "C" int engine_pump() {
    using namespace eyescire_linux;
    if (!g_lx.dpy) {
        mcp_tick();
        players_tick();
        action_tick();
        return g.quit ? 0 : 1;
    }
    if (!eyescire_linux::poll()) {
        g_lx.closed = false;
        ask_to_close();
    }
    if (g.clientW != g_lx.width || g.clientH != g_lx.height) { g_shownOk = false; release_front_buffer(); }
    if (g_lx.exposed) { g_lx.exposed = false; g_shownOk = false; }
    g.fullscreen = g_lx.fullscreen;
    g_mouseLocked = g_lx.locked;   /* another window taking over lets go of it */
    update_display_layout();

    std::memcpy(g.mousePressed, g_lx.mousePressed, sizeof g_lx.mousePressed);
    std::memcpy(g.mouseReleased, g_lx.mouseReleased, sizeof g_lx.mouseReleased);
    std::memcpy(g.mouseDown, g_lx.mouseDown, sizeof g_lx.mouseDown);
    std::memcpy(g.keyPressed, g_lx.keyPressed, sizeof g_lx.keyPressed);
    std::memcpy(g.keyReleased, g_lx.keyReleased, sizeof g_lx.keyReleased);
    std::memcpy(g.keyDown, g_lx.keyDown, sizeof g_lx.keyDown);
    map_client_mouse(g_lx.mouseX, g_lx.mouseY);
    g.mouseWheelAccum = g_lx.wheel;
    for (unsigned char c : g_lx.text) {
        int next = (g.typedTail + 1) % kTypedCap;
        if (next != g.typedHead) { g.typed[g.typedTail] = (int)c; g.typedTail = next; }
    }
    if (!g_lx.dropped.empty()) {
        g_dropPaths = std::move(g_lx.dropped);
        g_lx.dropped.clear();
        g_dropX = g.mouseX;
        g_dropY = g.mouseY;
    }
    pad_poll();
    if (!g.quit) mcp_tick();
    players_tick();
    action_tick();
    return g.quit ? 0 : 1;
}

/* Frames a second the monitor shows, from libXrandr when it is there. */
static double lx_refresh() {
#ifdef __EMSCRIPTEN__
    return 60;
#else
    static double hz = 0;
    if (hz > 0) return hz;
    hz = 60;
    if (void* lib = dlopen("libXrandr.so.2", RTLD_LAZY)) {
        auto info = (void* (*)(Display*, Window))dlsym(lib, "XRRGetScreenInfo");
        auto rate = (short (*)(void*))dlsym(lib, "XRRConfigCurrentRate");
        auto done = (void (*)(void*))dlsym(lib, "XRRFreeScreenConfigInfo");
        void* c = info && rate && done ? info(eyescire_linux::g_lx.dpy, eyescire_linux::g_lx.root) : nullptr;
        if (c) {
            const int r = rate(c);
            if (r >= 30 && r <= 500) hz = r;
            done(c);
        }
    }
    return hz;
#endif
}

/* The back buffer stretched to the window (nearest pixel), or centered with
   black bars. */
static void compose_frame() {
    using namespace eyescire_linux;
    update_display_layout();
    Buffer& f = g_lxFront;
    if (f.w != g.clientW || f.h != g.clientH || !f.px) buffer_make(f, g.clientW, g.clientH);
    if (!f.px || !g.backBits) return;
    static std::vector<int> col;
    col.resize((size_t)f.w);
    for (int x = 0; x < f.w; ++x) {
        const int k = x - g.displayX;
        col[(size_t)x] = k < 0 || k >= g.displayW ? -1 : std::min(g.backW - 1, (int)((int64_t)k * g.backW / g.displayW));
    }
    par_rows(f.h, [&](int a, int e) {
        for (int y = a; y < e; ++y) {
            uint32_t* d = f.px + (size_t)y * f.w;
            const int k = y - g.displayY;
            if (k < 0 || k >= g.displayH) { std::fill_n(d, f.w, 0u); continue; }
            const uint32_t* s = g.backBits + (size_t)std::min(g.backH - 1, (int)((int64_t)k * g.backH / g.displayH)) * g.backW;
            for (int x = 0; x < f.w; ++x) d[x] = col[(size_t)x] < 0 ? 0u : s[col[(size_t)x]];
        }
    });
    buffer_put(f, 0, 0, f.w, f.h);
    XSync(g_lx.dpy, 0);
}

extern "C" void engine_present() {
    if (!g.hwnd || !g.backBits) return;
    anim_tick();
    sfx_tick();
    part_tick();
    r3d::overlay_present();
    const int glWaited = g_glPresented;
    g_glPresented = 0;
    if (!present_changes()) compose_frame();
    /* X has no swap that waits for the monitor, so with VSync on a 2D frame
       is held to the monitor's rate here. The deadline advances by whole
       frames so the pace stays even; after a long frame it restarts. */
#ifndef __EMSCRIPTEN__   /* the browser asks for each frame when it is due */
    if (g_vsync && !glWaited) {
        using clk = std::chrono::steady_clock;
        static clk::time_point next = clk::now();
        const auto frame = std::chrono::microseconds((long long)(1000000.0 / lx_refresh()));
        auto now = clk::now();
        next += frame;
        if (next < now - frame) next = now;
        else if (next > now) std::this_thread::sleep_until(next);
    }
#endif
}

extern "C" int engine_window_w() { return g.width; }
extern "C" int engine_window_h() { return g.height; }
extern "C" void engine_set_title(const char* title) { eyescire_linux::set_title(title); }

extern "C" int engine_resize(int w, int h) {
    using namespace eyescire_linux;
    if (!g.hwnd || w < 320 || h < 240) return 0;
    if (!g.fullscreen) clamp_window_to_work(w, h);
    if (g.width == w && g.height == h) return 1;
    lx_back(w, h);
    if (!g.fullscreen) {
        XResizeWindow(g_lx.dpy, g_lx.win, (unsigned)w, (unsigned)h);
        XFlush(g_lx.dpy);
    }
    update_display_layout();
    return 1;
}

extern "C" void engine_mouse_lock(int on) {
    if ((on != 0) == g_mouseLocked || (on && g_inputHeld)) return;
    g_mouseLocked = on != 0;
    g_mouseLockDx = g_mouseLockDy = 0;
    eyescire_linux::lock_mouse(g_mouseLocked);
}
extern "C" int  engine_mouse_locked() { return g_mouseLocked ? 1 : 0; }
extern "C" void engine_mouse_lock_poll() {
    if (!input_mouse()) return;   /* another player's */
    using eyescire_linux::g_lx;
    eyescire_linux::held_edges();
    g_mouseLockDx = g_lx.moveDx;
    g_mouseLockDy = g_lx.moveDy;
    g_lx.moveDx = g_lx.moveDy = 0;
}
extern "C" int engine_mouse_lock_dx() { return input_mouse() ? g_mouseLockDx : 0; }
extern "C" int engine_mouse_lock_dy() { return input_mouse() ? g_mouseLockDy : 0; }

extern "C" void engine_window_own_caption(int on) {
    if (eyescire_linux::g_lx.ownCaption != (on != 0)) eyescire_linux::own_caption(on != 0);
}
extern "C" void engine_window_drag_area(int x, int y, int w, int h) {
    using eyescire_linux::g_lx;
    const double sx = g.width > 0 ? (double)g.clientW / g.width : 1, sy = g.height > 0 ? (double)g.clientH / g.height : 1;
    g_lx.dragX0 = (int)(x * sx); g_lx.dragX1 = (int)((x + w) * sx);
    g_lx.dragY0 = (int)(y * sy); g_lx.dragY1 = (int)((y + h) * sy);
}
extern "C" int engine_window_maximized() { return eyescire_linux::g_lx.maximized ? 1 : 0; }
/* 0 minimize, 1 maximize or restore */
extern "C" void engine_window_command(int what) {
    using namespace eyescire_linux;
    if (!g_lx.win) return;
    if (what == 0) { if (g_lx.wm) XIconifyWindow(g_lx.dpy, g_lx.win, g_lx.screen); }
    else set_maximized(!g_lx.maximized);
}
/* 0 arrow, 1 left-right, 2 up-down, 3 text, 4 hand */
extern "C" void engine_cursor(int kind) { eyescire_linux::g_lx.cursor = std::clamp(kind, 0, 4); }
extern "C" int engine_client_w() { return g.clientW; }
extern "C" int engine_client_h() { return g.clientH; }
extern "C" int engine_fit_buffer(int w, int h) {
    if (!g.hwnd || w < 320 || h < 240) return 0;
    if (g.width == w && g.height == h) return 1;
    lx_back(w, h);
    update_display_layout();
    return 1;
}
extern "C" void engine_set_fullscreen(int on) {
    eyescire_linux::set_fullscreen(on != 0);
    g.fullscreen = eyescire_linux::g_lx.fullscreen;
}
extern "C" int  engine_fullscreen() { return g.fullscreen ? 1 : 0; }
extern "C" void engine_set_letterbox(int on) {
    g.letterboxEnabled = on != 0;
    g_shownOk = false;
    update_display_layout();
}
extern "C" int  engine_letterbox() { return g.letterboxEnabled ? 1 : 0; }
extern "C" void engine_enable_letterbox()  { engine_set_letterbox(1); }
extern "C" void engine_disable_letterbox() { engine_set_letterbox(0); }
extern "C" void engine_quit() { g.quit = true; }

/* ============================================================ */
/*  Drawing                                                     */
/* ============================================================ */

extern "C" void engine_clear(int r, int g_, int b) {
    g_frameClearR = r;
    g_frameClearG = g_;
    g_frameClearB = b;
    soft_rect(0, 0, g.width, g.height, r, g_, b);
}

extern "C" void engine_fill_rect(int x, int y, int w, int h, int r, int g_, int b) {
    if (w > 0 && h > 0) soft_rect(x, y, w, h, r, g_, b);
}

extern "C" void engine_outline_rect(int x, int y, int w, int h, int t, int r, int g_, int b) {
    if (w <= 0 || h <= 0 || t <= 0) return;
    t = std::min({ t, w / 2 + 1, h / 2 + 1 });
    soft_rect(x, y, w, t, r, g_, b);
    soft_rect(x, y + h - t, w, t, r, g_, b);
    soft_rect(x, y + t, t, h - 2 * t, r, g_, b);
    soft_rect(x + w - t, y + t, t, h - 2 * t, r, g_, b);
}

extern "C" void engine_pixel(int x, int y, int r, int g_, int b) { soft_rect(x, y, 1, 1, r, g_, b); }

/* One pixel wide, no soft edges, both ends drawn. */
extern "C" void engine_line(int x0, int y0, int x1, int y1, int r, int g_, int b) {
    if (!g.backBits) return;
    if (x0 == x1 || y0 == y1) {
        soft_rect(std::min(x0, x1), std::min(y0, y1), std::abs(x1 - x0) + 1, std::abs(y1 - y0) + 1, r, g_, b);
        return;
    }
    int cx0 = 0, cy0 = 0, cx1 = g.backW, cy1 = g.backH;
    if (g_clipBox.on) {
        cx0 = std::max(cx0, g_clipBox.x0); cy0 = std::max(cy0, g_clipBox.y0);
        cx1 = std::min(cx1, g_clipBox.x1); cy1 = std::min(cy1, g_clipBox.y1);
    }
    if (cx0 >= cx1 || cy0 >= cy1) return;
    /* walk the long side; skip the steps outside the clip */
    const uint32_t col = ((uint32_t)(r & 255) << 16) | ((uint32_t)(g_ & 255) << 8) | (uint32_t)(b & 255);
    const bool wide = std::llabs((long long)x1 - x0) >= std::llabs((long long)y1 - y0);
    if (wide ? x0 > x1 : y0 > y1) { std::swap(x0, x1); std::swap(y0, y1); }
    const long long len = wide ? (long long)x1 - x0 : (long long)y1 - y0;
    const double step = (wide ? (double)y1 - y0 : (double)x1 - x0) / (double)len;
    const long long from = std::max(0ll, (long long)(wide ? cx0 - x0 : cy0 - y0));
    const long long to = std::min(len, (long long)(wide ? cx1 - 1 - x0 : cy1 - 1 - y0));
    for (long long i = from; i <= to; ++i) {
        const int px = wide ? x0 + (int)i : (int)std::floor(x0 + i * step + 0.5);
        const int py = wide ? (int)std::floor(y0 + i * step + 0.5) : y0 + (int)i;
        if (px >= cx0 && px < cx1 && py >= cy0 && py < cy1) g.backBits[(size_t)py * g.backW + px] = col;
    }
}

extern "C" void engine_fill_rect_a(int x, int y, int w, int h, int r, int g_, int b, int a) {
    a = std::clamp(a, 0, 255);
    if (!g.backBits || w <= 0 || h <= 0 || a == 0) return;
    if (a == 255) { soft_rect(x, y, w, h, r, g_, b); return; }
    int x0 = std::max(x, 0), y0 = std::max(y, 0), x1 = std::min(x + w, g.backW), y1 = std::min(y + h, g.backH);
    if (g_clipBox.on) {
        x0 = std::max(x0, g_clipBox.x0); y0 = std::max(y0, g_clipBox.y0);
        x1 = std::min(x1, g_clipBox.x1); y1 = std::min(y1, g_clipBox.y1);
    }
    const uint32_t col = ((uint32_t)(r & 255) << 16) | ((uint32_t)(g_ & 255) << 8) | (uint32_t)(b & 255), k = 255u - (uint32_t)a;
    const uint32_t crb = (col & 0xFF00FFu) * (uint32_t)a + 0x800080u, cg = (col & 0x00FF00u) * (uint32_t)a + 0x008000u;
    for (int yy = y0; yy < y1; ++yy) {
        uint32_t* d = g.backBits + (size_t)yy * g.backW;
        for (int xx = x0; xx < x1; ++xx)
            d[xx] = (((crb + (d[xx] & 0xFF00FFu) * k) >> 8) & 0xFF00FFu) | (((cg + (d[xx] & 0x00FF00u) * k) >> 8) & 0x00FF00u);
    }
}

static void lx_round_path(cairo_t* cr, double x, double y, double w, double h, double rad) {
    rad = std::clamp(rad, 0.0, std::min(w, h) / 2);
    cairo_new_path(cr);
    if (rad <= 0) { cairo_rectangle(cr, x, y, w, h); return; }
    const double q = 3.14159265358979323846 / 2;
    cairo_arc(cr, x + w - rad, y + rad, rad, -q, 0);
    cairo_arc(cr, x + w - rad, y + h - rad, rad, 0, q);
    cairo_arc(cr, x + rad, y + h - rad, rad, q, 2 * q);
    cairo_arc(cr, x + rad, y + rad, rad, 2 * q, 3 * q);
    cairo_close_path(cr);
}

extern "C" void engine_fill_round_a(int x, int y, int w, int h, int radius, int r, int g_, int b, int a) {
    if (w <= 0 || h <= 0) return;
    a = std::clamp(a, 0, 255);
    if (soft_round(x, y, w, h, radius, a >= 250 ? 0.5f : 0.f, 0.f, r, g_, b, a)) return;
    cairo_t* cr = lx_begin(); if (!cr) return;
    lx_round_path(cr, x, y, w, h, radius);
    lx_color(cr, r, g_, b, a);
    cairo_fill(cr);
    cairo_restore(cr);
}

extern "C" void engine_outline_round_a(int x, int y, int w, int h, int radius, int thickness, int r, int g_, int b, int a) {
    if (w <= 0 || h <= 0 || thickness <= 0) return;
    a = std::clamp(a, 0, 255);
    if (soft_round(x, y, w, h, radius, 0.f, (float)thickness, r, g_, b, a)) return;
    cairo_t* cr = lx_begin(); if (!cr) return;
    lx_round_path(cr, x + 0.5, y + 0.5, w, h, radius);
    lx_color(cr, r, g_, b, a);
    cairo_set_line_width(cr, thickness);
    cairo_stroke(cr);
    cairo_restore(cr);
}

/* A wedge of a ring: radii r0..r1, angles a0..a1 in degrees (0 up, clockwise). */
extern "C" void engine_fill_ring_a(int cx, int cy, int r0, int r1, float a0, float a1, int r, int g_, int b, int a) {
    if (r1 <= 0 || a <= 0) return;
    a = std::min(a, 255);
    r0 = std::max(r0, 0);
    if (a1 < a0) std::swap(a0, a1);
    if (soft_ring(cx, cy, r0, r1, a0, a1, r, g_, b, a)) return;
    cairo_t* cr = lx_begin(); if (!cr) return;
    const double k = 3.14159265358979 / 180.0;
    const double s0 = (a0 - 90.0) * k, s1 = (a1 - 90.0) * k;
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, r1, s0, s1);
    if (r0 > 0) cairo_arc_negative(cr, cx, cy, r0, s1, s0);
    else cairo_line_to(cr, cx, cy);
    cairo_close_path(cr);
    lx_color(cr, r, g_, b, a);
    cairo_fill(cr);
    cairo_restore(cr);
}

extern "C" void engine_bezier_aa(int x0, int y0, int cx0, int cy0, int cx1, int cy1, int x1, int y1, int thickness, int r, int g_, int b, int a) {
    if (thickness <= 0) return;
    cairo_t* cr = lx_begin(); if (!cr) return;
    lx_color(cr, r, g_, b, a);
    cairo_set_line_width(cr, thickness);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_new_path(cr);
    cairo_move_to(cr, x0 + 0.5, y0 + 0.5);
    cairo_curve_to(cr, cx0 + 0.5, cy0 + 0.5, cx1 + 0.5, cy1 + 0.5, x1 + 0.5, y1 + 0.5);
    cairo_stroke(cr);
    cairo_restore(cr);
}

extern "C" void engine_fill_rect_rot_a(int x, int y, int w, int h, int r, int g_, int b, int a, int deg) {
    if (w <= 0 || h <= 0) return;
    cairo_t* cr = lx_begin(); if (!cr) return;
    cairo_translate(cr, x + w * 0.5, y + h * 0.5);
    cairo_rotate(cr, deg * 3.14159265358979323846 / 180.0);
    lx_color(cr, r, g_, b, a);
    cairo_rectangle(cr, -w * 0.5, -h * 0.5, w, h);
    cairo_fill(cr);
    cairo_restore(cr);
}
extern "C" void engine_fill_rect_rot(int x, int y, int w, int h, int r, int g_, int b, int deg) {
    engine_fill_rect_rot_a(x, y, w, h, r, g_, b, 255, deg);
}

/* Clipping: always one rectangle, kept in g_clipBox */
extern "C" void engine_set_clip(int x, int y, int w, int h) {
    clip_stack_reset();
    g_clipBox = { x, y, x + w, y + h, true };
}
extern "C" void engine_clip_push_rect(int x, int y, int w, int h) {
    if (w < 1 || h < 1 || g_clipDepth >= 8) return;
    g_clipBoxSaved[g_clipDepth++] = g_clipBox;
    if (g_clipBox.on)
        g_clipBox = { std::max(g_clipBox.x0, x), std::max(g_clipBox.y0, y),
                      std::min(g_clipBox.x1, x + w), std::min(g_clipBox.y1, y + h), true };
    else g_clipBox = { x, y, x + w, y + h, true };
}
extern "C" void engine_clip_pop() {
    if (g_clipDepth > 0) g_clipBox = g_clipBoxSaved[--g_clipDepth];
}
extern "C" void engine_clear_clip() {
    clip_stack_reset();
    g_clipBox.on = false;
}

#include "text_linux.inl"

/* ============================================================ */
/*  Pictures                                                    */
/* ============================================================ */

static std::string asset_resolve(const std::string& s);
static std::string proj_relativise(const std::string& s);

/* A picture file (png, jpg, bmp, gif, tga) as a Cairo surface, or null. */
static cairo_surface_t* lx_picture(const std::string& path) {
    auto bytes = content_read_bytes(path);
    int w = 0, h = 0, n = 0;
    stbi_uc* px = bytes.empty() ? nullptr : stbi_load_from_memory((const stbi_uc*)bytes.data(), (int)bytes.size(), &w, &h, &n, 4);
    if (!px) return nullptr;
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); stbi_image_free(px); return nullptr; }
    unsigned char* data = cairo_image_surface_get_data(s);
    const int stride = cairo_image_surface_get_stride(s);
    for (int y = 0; y < h; ++y) {
        const stbi_uc* p = px + (size_t)y * w * 4;
        uint32_t* d = (uint32_t*)(data + (size_t)y * stride);
        for (int x = 0; x < w; ++x, p += 4) {
            const uint32_t a = p[3];
            auto m = [&](uint32_t c) { return (c * a + 127) / 255; };
            d[x] = (a << 24) | (m(p[0]) << 16) | (m(p[1]) << 8) | m(p[2]);
        }
    }
    cairo_surface_mark_dirty(s);
    stbi_image_free(px);
    return s;
}

/* The same picture at another size. */
static cairo_surface_t* lx_resized(cairo_surface_t* src, int w, int h) {
    const int sw = cairo_image_surface_get_width(src), sh = cairo_image_surface_get_height(src);
    cairo_surface_t* out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    if (cairo_surface_status(out) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(out); return nullptr; }
    cairo_t* c = cairo_create(out);
    cairo_scale(c, (double)w / sw, (double)h / sh);
    cairo_set_source_surface(c, src, 0, 0);
    cairo_pattern_set_extend(cairo_get_source(c), CAIRO_EXTEND_PAD);
    cairo_pattern_set_filter(cairo_get_source(c), CAIRO_FILTER_GOOD);
    cairo_set_operator(c, CAIRO_OPERATOR_SOURCE);
    cairo_paint(c);
    cairo_destroy(c);
    cairo_surface_flush(out);
    return out;
}

static int lx_image_add(cairo_surface_t* s) {
    if (!s) return 0;
    int id = g.nextImageId++;
    Image img;
    img.bmp = s;
    img.w = cairo_image_surface_get_width(s);
    img.h = cairo_image_surface_get_height(s);
    g.images[id] = img;
    return id;
}
static Image* lx_image(int id) {
    auto it = g.images.find(id);
    return it == g.images.end() || !it->second.bmp ? nullptr : &it->second;
}

extern "C" int engine_image_load(const char* path) {
    return path && *path ? lx_image_add(lx_picture(asset_resolve(path))) : 0;
}
extern "C" int engine_image_w(int id) { auto it = g.images.find(id); return it == g.images.end() ? 0 : it->second.w; }
extern "C" int engine_image_h(int id) { auto it = g.images.find(id); return it == g.images.end() ? 0 : it->second.h; }

/* A picture at the size it is drawn. mode: -1 smooth, -2 nearest pixel, else
   a tint 0xRRGGBB. Shrinking averages every pixel that falls into one. */
static const PixImage* lx_scaled(int id, const Image& im, int w, int h, int mode) {
    TintKey key{ id, w, h, mode };
    auto found = g_pixCache.find(key);
    if (found != g_pixCache.end()) return &found->second;
    if (w <= 0 || h <= 0 || (size_t)w * h > (size_t)4096 * 4096) return nullptr;
    if (g_pixBytes > ((size_t)96 << 20)) pix_cache_clear();
    const int sw = im.w, sh = im.h;
    const unsigned char* data = cairo_image_surface_get_data(im.bmp);
    const int stride = cairo_image_surface_get_stride(im.bmp);
    auto row = [&](int y) { return (const uint32_t*)(data + (size_t)y * stride); };
    PixImage out;
    out.w = w; out.h = h;
    out.px.resize((size_t)w * h);
    if (mode == -2 || (w == sw && h == sh)) {
        for (int y = 0; y < h; ++y) {
            const uint32_t* s = row((int)((int64_t)y * sh / h));
            for (int x = 0; x < w; ++x) out.px[(size_t)y * w + x] = s[(int64_t)x * sw / w];
        }
    } else if (w < sw && h < sh) {
        for (int y = 0; y < h; ++y) {
            const int y0 = (int)((int64_t)y * sh / h), y1 = std::max(y0 + 1, (int)((int64_t)(y + 1) * sh / h));
            for (int x = 0; x < w; ++x) {
                const int x0 = (int)((int64_t)x * sw / w), x1 = std::max(x0 + 1, (int)((int64_t)(x + 1) * sw / w));
                uint64_t a = 0, r = 0, gg = 0, b = 0, n = (uint64_t)(x1 - x0) * (y1 - y0);
                for (int yy = y0; yy < y1; ++yy) {
                    const uint32_t* s = row(yy);
                    for (int xx = x0; xx < x1; ++xx) { a += s[xx] >> 24; r += (s[xx] >> 16) & 255; gg += (s[xx] >> 8) & 255; b += s[xx] & 255; }
                }
                out.px[(size_t)y * w + x] = (uint32_t)((a / n) << 24 | (r / n) << 16 | (gg / n) << 8 | (b / n));
            }
        }
    } else {
        cairo_surface_t* s = lx_resized(im.bmp, w, h);
        if (!s) return nullptr;
        for (int y = 0; y < h; ++y)
            std::memcpy(&out.px[(size_t)y * w], cairo_image_surface_get_data(s) + (size_t)y * cairo_image_surface_get_stride(s), (size_t)w * 4);
        cairo_surface_destroy(s);
    }
    if (mode >= 0) {
        const uint32_t tr = (mode >> 16) & 255, tg = (mode >> 8) & 255, tb = mode & 255;
        for (uint32_t& p : out.px)
            p = (p & 0xFF000000u) | (((p >> 16) & 255) * tr / 255) << 16 | (((p >> 8) & 255) * tg / 255) << 8 | (p & 255) * tb / 255;
    }
    g_pixBytes += out.px.size() * 4;
    return &(g_pixCache[key] = std::move(out));
}

/* A part of a picture drawn through Cairo: turned, see-through, smoothed. */
static void image_blit_rot(cairo_surface_t* bmp, int bw, int bh,
                           int x, int y, int w, int h, int deg, int a, int nearest,
                           int srcX = 0, int srcY = 0, int srcW = 0, int srcH = 0) {
    if (!bmp || w <= 0 || h <= 0 || bw <= 0 || bh <= 0 || a <= 0) return;
    if (srcW <= 0 || srcH <= 0) { srcX = 0; srcY = 0; srcW = bw; srcH = bh; }
    cairo_t* cr = lx_begin(); if (!cr) return;
    cairo_translate(cr, x + w * 0.5, y + h * 0.5);
    if (deg != 0) cairo_rotate(cr, deg * 3.14159265358979323846 / 180.0);
    cairo_translate(cr, -w * 0.5, -h * 0.5);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_clip(cr);
    cairo_scale(cr, (double)w / srcW, (double)h / srcH);
    cairo_surface_t* part = nullptr;
    if (srcX != 0 || srcY != 0 || srcW != bw || srcH != bh) {
        /* only this part: smoothing must not pull in its neighbours */
        part = cairo_surface_create_for_rectangle(bmp, srcX, srcY, srcW, srcH);
        cairo_set_source_surface(cr, part, 0, 0);
    } else cairo_set_source_surface(cr, bmp, 0, 0);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_pattern_set_filter(cairo_get_source(cr), nearest ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_GOOD);
    if (a >= 255) cairo_paint(cr);
    else cairo_paint_with_alpha(cr, a / 255.0);
    cairo_restore(cr);
    if (part) cairo_surface_destroy(part);
}

/* A part of a picture at the nearest pixel, recolored and faded. */
static void lx_blit_sub(cairo_surface_t* bmp, int bw, int bh, int sx, int sy, int sw, int sh,
                        int x, int y, int w, int h, int r, int g_, int b, int a) {
    if (!bmp || !g.backBits || sw <= 0 || sh <= 0 || w <= 0 || h <= 0 || a <= 0) return;
    int x0 = std::max(x, 0), y0 = std::max(y, 0), x1 = std::min(x + w, g.backW), y1 = std::min(y + h, g.backH);
    if (g_clipBox.on) {
        x0 = std::max(x0, g_clipBox.x0); y0 = std::max(y0, g_clipBox.y0);
        x1 = std::min(x1, g_clipBox.x1); y1 = std::min(y1, g_clipBox.y1);
    }
    if (x0 >= x1 || y0 >= y1) return;
    const unsigned char* data = cairo_image_surface_get_data(bmp);
    const int stride = cairo_image_surface_get_stride(bmp);
    const bool plain = r >= 255 && g_ >= 255 && b >= 255 && a >= 255;
    r = std::clamp(r, 0, 255); g_ = std::clamp(g_, 0, 255); b = std::clamp(b, 0, 255); a = std::min(a, 255);
    static std::vector<int> col;
    col.resize((size_t)(x1 - x0));
    for (int xx = x0; xx < x1; ++xx) {
        const int c = sx + (int)((int64_t)(xx - x) * sw / w);
        col[(size_t)(xx - x0)] = c < 0 || c >= bw ? -1 : c;
    }
    for (int yy = y0; yy < y1; ++yy) {
        const int sr = sy + (int)((int64_t)(yy - y) * sh / h);
        if (sr < 0 || sr >= bh) continue;
        const uint32_t* s = (const uint32_t*)(data + (size_t)sr * stride);
        uint32_t* d = g.backBits + (size_t)yy * g.backW + x0;
        for (int i = 0; i < x1 - x0; ++i) {
            if (col[(size_t)i] < 0) continue;
            uint32_t p = s[col[(size_t)i]];
            if (!plain) {
                p = ((p >> 24) * a / 255) << 24 | (((p >> 16) & 255) * r / 255 * a / 255) << 16 |
                    (((p >> 8) & 255) * g_ / 255 * a / 255) << 8 | ((p & 255) * b / 255 * a / 255);
            }
            const uint32_t pa = p >> 24;
            if (pa == 0) continue;
            if (pa == 255) { d[i] = p & 0x00FFFFFFu; continue; }
            const uint32_t k = 255 - pa;
            const uint32_t rb = (p & 0xFF00FFu) + ((((d[i] & 0xFF00FFu) * k + 0x800080u) >> 8) & 0xFF00FFu);
            const uint32_t gg = (p & 0x00FF00u) + ((((d[i] & 0x00FF00u) * k + 0x008000u) >> 8) & 0x00FF00u);
            d[i] = (rb & 0xFF00FFu) | (gg & 0x00FF00u);
        }
    }
}

static void lx_image_draw(int id, int x, int y, int w, int h, int mode) {
    Image* im = lx_image(id);
    if (!im || w <= 0 || h <= 0) return;
    if (lx_turned()) { image_blit_rot(im->bmp, im->w, im->h, x, y, w, h, 0, 255, mode == -2); return; }
    pix_draw(lx_scaled(id, *im, w, h, mode), x, y);
}
extern "C" void engine_image_blit(int id, int x, int y) {
    if (Image* im = lx_image(id)) lx_image_draw(id, x, y, im->w, im->h, -2);
}
extern "C" void engine_image_blit_scaled(int id, int x, int y, int w, int h) { lx_image_draw(id, x, y, w, h, -1); }
extern "C" void engine_image_blit_scaled_nn(int id, int x, int y, int w, int h) { lx_image_draw(id, x, y, w, h, -2); }

extern "C" void engine_image_blit_scaled_tint(int id, int x, int y, int w, int h, int r, int g_, int b) {
    Image* im = lx_image(id);
    if (!im || w <= 0 || h <= 0) return;
    const int rgb = (std::clamp(r, 0, 255) << 16) | (std::clamp(g_, 0, 255) << 8) | std::clamp(b, 0, 255);
    const PixImage* p = lx_scaled(id, *im, w, h, rgb);
    if (!p) return;
    if (!lx_turned()) { pix_draw(p, x, y); return; }
    cairo_surface_t* s = cairo_image_surface_create_for_data((unsigned char*)p->px.data(), CAIRO_FORMAT_ARGB32, w, h, w * 4);
    image_blit_rot(s, w, h, x, y, w, h, 0, 255, 0);
    cairo_surface_destroy(s);
}

extern "C" void engine_image_blit_sub_nn_tint(int id, int src_x, int src_y, int src_w, int src_h,
                                              int dst_x, int dst_y, int dst_w, int dst_h, int r, int g_, int b) {
    Image* im = lx_image(id);
    if (!im) return;
    if (lx_turned()) image_blit_rot(im->bmp, im->w, im->h, dst_x, dst_y, dst_w, dst_h, 0, 255, 1, src_x, src_y, src_w, src_h);
    else lx_blit_sub(im->bmp, im->w, im->h, src_x, src_y, src_w, src_h, dst_x, dst_y, dst_w, dst_h, r, g_, b, 255);
}
extern "C" void engine_image_blit_sub_nn(int id, int src_x, int src_y, int src_w, int src_h,
                                         int dst_x, int dst_y, int dst_w, int dst_h) {
    engine_image_blit_sub_nn_tint(id, src_x, src_y, src_w, src_h, dst_x, dst_y, dst_w, dst_h, 255, 255, 255);
}

/* A wide picture scrolling sideways, over and over. */
extern "C" void engine_image_blit_pan_nn(int id, double scroll_x, int view_w, int view_h) {
    Image* im = lx_image(id);
    if (!im || !g.backBits || view_w <= 0 || view_h <= 0) return;
    view_h = std::min(view_h, im->h);
    int off = (int)scroll_x % im->w;
    if (off < 0) off += im->w;
    for (int x = -off; x < view_w; x += im->w) {
        const int from = std::max(0, -x), n = std::min(im->w - from, view_w - std::max(x, 0));
        lx_blit_sub(im->bmp, im->w, im->h, from, 0, n, view_h, x + from, 0, n, view_h, 255, 255, 255, 255);
    }
}

extern "C" void engine_image_blit_scaled_rot_px(int id, int x, int y, int w, int h, int deg, int a, int nearest) {
    Image* im = lx_image(id);
    if (!im) return;
    if (deg == 0 && a >= 255) { lx_image_draw(id, x, y, w, h, nearest ? -2 : -1); return; }
    image_blit_rot(im->bmp, im->w, im->h, x, y, w, h, deg, a, nearest);
}
extern "C" void engine_image_blit_scaled_rot(int id, int x, int y, int w, int h, int deg) {
    engine_image_blit_scaled_rot_px(id, x, y, w, h, deg, 255, 0);
}
extern "C" void engine_image_blit_scaled_rot_a(int id, int x, int y, int w, int h, int deg, int a) {
    engine_image_blit_scaled_rot_px(id, x, y, w, h, deg, a, 0);
}

extern "C" void engine_image_free(int id) {
    auto it = g.images.find(id);
    if (it == g.images.end()) return;
    for (auto pi = g.imageByPath.begin(); pi != g.imageByPath.end();) {
        if (pi->second == id) pi = g.imageByPath.erase(pi);
        else ++pi;
    }
    if (it->second.bmp) cairo_surface_destroy(it->second.bmp);
    g.images.erase(it);
    pix_cache_drop_id(id);
}

extern "C" int engine_image_load_cached(const char* path) {
    if (!path || !*path) return 0;
    auto it = g.imageByPath.find(path);
    if (it != g.imageByPath.end()) {
        if (g.images.count(it->second)) return it->second;
        g.imageByPath.erase(it);
    }
    int id = engine_image_load(path);
    if (id != 0) g.imageByPath[path] = id;
    return id;
}

/* A small copy for the assets dock. */
extern "C" int engine_image_load_thumb(const char* path, int max_side) {
    if (!path || !*path) return 0;
    max_side = std::clamp(max_side, 32, 256);
    const std::string key = std::string(path) + "#thumb" + std::to_string(max_side);
    auto it = g.imageByPath.find(key);
    if (it != g.imageByPath.end() && g.images.count(it->second)) return it->second;
    cairo_surface_t* s = lx_picture(asset_resolve(path));
    if (!s) return 0;
    const int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s), side = std::max(w, h);
    if (side > max_side) {
        cairo_surface_t* t = lx_resized(s, std::max(1, w * max_side / side), std::max(1, h * max_side / side));
        cairo_surface_destroy(s);
        s = t;
    }
    const int id = lx_image_add(s);
    if (id) g.imageByPath[key] = id;
    return id;
}

extern "C" void engine_image_cache_clear() {
    for (auto& kv : g.imageByPath) {
        auto it = g.images.find(kv.second);
        if (it == g.images.end()) continue;
        if (it->second.bmp) cairo_surface_destroy(it->second.bmp);
        g.images.erase(it);
    }
    g.imageByPath.clear();
    pix_cache_clear();
}

static void lx_images_clear() {
    for (auto& kv : g.images) if (kv.second.bmp) cairo_surface_destroy(kv.second.bmp);
    g.images.clear();
    g.imageByPath.clear();
    pix_cache_clear();
}

/* Solid pixels copied in, inside the clip. */
static void blit_bgra(int x, int y, int w, int h, const uint32_t* px) {
    if (!g.backBits || !px) return;
    int x0 = std::max(x, 0), y0 = std::max(y, 0), x1 = std::min(x + w, g.backW), y1 = std::min(y + h, g.backH);
    if (g_clipBox.on) {
        x0 = std::max(x0, g_clipBox.x0); y0 = std::max(y0, g_clipBox.y0);
        x1 = std::min(x1, g_clipBox.x1); y1 = std::min(y1, g_clipBox.y1);
    }
    for (int yy = y0; yy < y1; ++yy) {
        const uint32_t* s = px + (size_t)(yy - y) * w + (x0 - x);
        uint32_t* d = g.backBits + (size_t)yy * g.backW + x0;
        for (int i = 0; i < x1 - x0; ++i) d[i] = s[i] & 0x00FFFFFFu;
    }
}

#endif // !defined(_WIN32)
