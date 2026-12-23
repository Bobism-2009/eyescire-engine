// =============================================================================
// Eyescire Engine - Linux X11 + Cairo implementation of the window, 2D drawing,
// text, PNG/tint image blitting, and timing C ABI functions.
// Included inside host/engine.cpp when !defined(_WIN32).
// =============================================================================

#pragma once
#if !defined(_WIN32)

static float g_spinDeg = 0.f;
static int   g_spinCx  = 0;
static int   g_spinCy  = 0;
static int   g_vsync   = 1;
static int   g_hd      = 0;
static int   g_aa      = 1;
static int   g_shadows = 1;
static int   g_fog     = 0;
static int   g_fogR = 168, g_fogG = 186, g_fogB = 206;
static int   g_fogDist = 4800;
static int   g_glPresented = 0;
static bool  g_mouseLocked = false;
static int   g_mouseLockDx = 0;
static int   g_mouseLockDy = 0;

static void clip_stack_reset() {}
static void gdip_flush() {}
static void clip_hold() {}
static void round_gfx_drop() {}
static void release_fonts() {}
static void release_front_buffer() {}
static void view_hole(int, int, int, int, int) {}
static void update_display_layout() {
    g.displayW = g.clientW > 0 ? g.clientW : g.width;
    g.displayH = g.clientH > 0 ? g.clientH : g.height;
    g.displayX = 0;
    g.displayY = 0;
}
static void select_font() {
    using namespace eyescire_linux;
    if (!g_lx.cr) return;
    cairo_select_font_face(g_lx.cr,
        g.fontFace.empty() ? "Sans" : g.fontFace.c_str(),
        CAIRO_FONT_SLANT_NORMAL,
        g.fontBold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(g_lx.cr, (double)(g.fontSize > 0 ? g.fontSize : 14));
}

extern "C" void engine_spin_set(int cx, int cy, float deg) {
    g_spinCx = cx; g_spinCy = cy; g_spinDeg = deg;
}

extern "C" int engine_init_headless(int w, int h) {
    if (g.entities.empty()) g.entities.assign(kEntityMax, Entity{});
    g.width = w > 0 ? w : 640;
    g.height = h > 0 ? h : 480;
    g.clientW = g.width;
    g.clientH = g.height;
    g.quit = false;
    eyescire_linux::backbuffer_resize(g.width, g.height);
    g.backDC = eyescire_linux::g_lx.cr;
    update_display_layout();
    return 1;
}

extern "C" int engine_launch(const char* cmd_line, const char* cwd) {
    if (!cmd_line || !*cmd_line) return 0;
    pid_t pid = fork();
    if (pid == 0) {
        if (cwd && *cwd) (void)chdir(cwd);
        execl("/bin/sh", "sh", "-c", cmd_line, (char*)nullptr);
        _exit(127);
    }
    return pid > 0 ? 1 : 0;
}

static void sfx_tick();
static void sfx_on_scene_loaded();
static void sfx_shutdown();
static void env_step(float dt);
static void env_save_header(std::ostream& f);
static void env_reset();
static int env_try_load_line(const std::string& line);
static void env_apply_day();
static void part_reset();
static void mcp_tick();
static void mcp_shutdown();
namespace r3d { void overlay_present(); void ent_maps_invalidate(); }
extern "C" void engine_tilemap_destroy();
extern "C" void engine_music_stop();

extern "C" int engine_init(int w, int h, const char* title) {
    if (!eyescire_linux::init(w, h, title)) return 0;
    if (g.entities.empty()) g.entities.assign(kEntityMax, Entity{});
    g.width = w;
    g.height = h;
    g.clientW = w;
    g.clientH = h;
    g.quit = false;
    g.hwnd = (HWND)(uintptr_t)eyescire_linux::g_lx.win;
    g.backDC = eyescire_linux::g_lx.cr;
    update_display_layout();
    select_font();
    return 1;
}

extern "C" void engine_shutdown() {
    mcp_shutdown();
    sfx_shutdown();
    engine_music_stop();
    engine_tilemap_destroy();
    for (auto& kv : g.images) {
        if (kv.second.bmp) cairo_surface_destroy(kv.second.bmp);
    }
    g.images.clear();
    g.imageByPath.clear();
    eyescire_linux::shutdown();
    g.backDC = nullptr;
    g.hwnd = nullptr;
    g.quit = true;
}

extern "C" int engine_pump() {
    if (!eyescire_linux::g_lx.dpy) {
        mcp_tick();
        return g.quit ? 0 : 1;
    }
    if (!eyescire_linux::poll()) {
        g.quit = true;
        return 0;
    }
    using namespace eyescire_linux;
    g.width = g_lx.width;
    g.height = g_lx.height;
    g.clientW = g_lx.width;
    g.clientH = g_lx.height;
    g.backDC = g_lx.cr;
    update_display_layout();

    for (int i = 0; i < 3; ++i) {
        g.mousePressed[i]  = g_lx.mouseDown[i] && !g_lx.mousePrev[i];
        g.mouseReleased[i] = !g_lx.mouseDown[i] && g_lx.mousePrev[i];
        g.mouseDown[i]     = g_lx.mouseDown[i];
    }
    for (int i = 0; i < 256; ++i) {
        g.keyPressed[i]  = g_lx.keyDown[i] && !g_lx.keyPrev[i];
        g.keyReleased[i] = !g_lx.keyDown[i] && g_lx.keyPrev[i];
        g.keyDown[i]     = g_lx.keyDown[i];
    }
    g.mouseX = g_lx.mouseX;
    g.mouseY = g_lx.mouseY;
    g.mouseWheelAccum = g_lx.wheelDelta / 120;
    g_rawDx += g_lx.rawDx;
    g_rawDy += g_lx.rawDy;
    for (unsigned char c : g_lx.textInput) {
        int next = (g.typedTail + 1) % kTypedCap;
        if (next != g.typedHead) {
            g.typed[g.typedTail] = (int)c;
            g.typedTail = next;
        }
    }
    mcp_tick();
    return g.quit ? 0 : 1;
}

extern "C" int engine_vsync() { return g_vsync ? 1 : 0; }
extern "C" int engine_aa()    { return g_aa ? 1 : 0; }

extern "C" void engine_present() {
    sfx_tick();
    eyescire_linux::present();
}

extern "C" int engine_window_w() { return g.width; }
extern "C" int engine_window_h() { return g.height; }
extern "C" void engine_set_title(const char* title) {
    if (eyescire_linux::g_lx.dpy && eyescire_linux::g_lx.win && title) {
        XStoreName(eyescire_linux::g_lx.dpy, eyescire_linux::g_lx.win, title);
        XFlush(eyescire_linux::g_lx.dpy);
    }
}

extern "C" int engine_resize(int w, int h) {
    if (w < 1 || h < 1) return 0;
    eyescire_linux::backbuffer_resize(w, h);
    g.width = w; g.height = h; g.clientW = w; g.clientH = h;
    g.backDC = eyescire_linux::g_lx.cr;
    update_display_layout();
    return 1;
}

extern "C" void engine_mouse_lock(int on) { g_mouseLocked = on != 0; }
extern "C" int  engine_mouse_locked() { return g_mouseLocked ? 1 : 0; }
extern "C" void engine_mouse_lock_poll() {
    raw_mouse_take(g_mouseLockDx, g_mouseLockDy);
}
extern "C" int engine_mouse_lock_dx() { return g_mouseLockDx; }
extern "C" int engine_mouse_lock_dy() { return g_mouseLockDy; }

extern "C" int engine_client_w() { return g.clientW; }
extern "C" int engine_client_h() { return g.clientH; }
extern "C" int engine_fit_buffer(int w, int h) { return engine_resize(w, h); }
extern "C" void engine_set_fullscreen(int) {}
extern "C" int  engine_fullscreen() { return 0; }
extern "C" void engine_set_letterbox(int on) { g.letterboxEnabled = on != 0; update_display_layout(); }
extern "C" int  engine_letterbox() { return g.letterboxEnabled ? 1 : 0; }
extern "C" void engine_enable_letterbox()  { engine_set_letterbox(1); }
extern "C" void engine_disable_letterbox() { engine_set_letterbox(0); }
extern "C" void engine_quit() { g.quit = true; eyescire_linux::g_lx.running = false; }

/* ============================================================ */
/*  2D drawing (Cairo)                                          */
/* ============================================================ */

static inline cairo_t* lx_cr() { return eyescire_linux::g_lx.cr; }

static inline void lx_apply_spin(cairo_t* cr) {
    if (std::fabs(g_spinDeg) >= 0.05f) {
        cairo_translate(cr, (double)g_spinCx, (double)g_spinCy);
        cairo_rotate(cr, (double)g_spinDeg * 3.14159265358979323846 / 180.0);
        cairo_translate(cr, (double)-g_spinCx, (double)-g_spinCy);
    }
}

extern "C" void engine_clear(int r, int g_, int b) {
    cairo_t* cr = lx_cr(); if (!cr) return;
    cairo_save(cr);
    cairo_reset_clip(cr);
    cairo_set_source_rgb(cr, r / 255.0, g_ / 255.0, b / 255.0);
    cairo_paint(cr);
    cairo_restore(cr);
}

extern "C" void engine_fill_rect(int x, int y, int w, int h, int r, int g_, int b) {
    cairo_t* cr = lx_cr(); if (!cr || w <= 0 || h <= 0) return;
    cairo_save(cr);
    lx_apply_spin(cr);
    cairo_set_source_rgb(cr, r / 255.0, g_ / 255.0, b / 255.0);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
    cairo_restore(cr);
}

extern "C" void engine_outline_rect(int x, int y, int w, int h, int thickness, int r, int g_, int b) {
    cairo_t* cr = lx_cr(); if (!cr || w <= 0 || h <= 0 || thickness <= 0) return;
    cairo_save(cr);
    lx_apply_spin(cr);
    cairo_set_source_rgb(cr, r / 255.0, g_ / 255.0, b / 255.0);
    cairo_set_line_width(cr, (double)thickness);
    double off = thickness * 0.5;
    cairo_rectangle(cr, x + off, y + off, w - thickness, h - thickness);
    cairo_stroke(cr);
    cairo_restore(cr);
}

extern "C" void engine_line(int x0, int y0, int x1, int y1, int r, int g_, int b) {
    cairo_t* cr = lx_cr(); if (!cr) return;
    cairo_save(cr);
    lx_apply_spin(cr);
    cairo_set_source_rgb(cr, r / 255.0, g_ / 255.0, b / 255.0);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, x0 + 0.5, y0 + 0.5);
    cairo_line_to(cr, x1 + 0.5, y1 + 0.5);
    cairo_stroke(cr);
    cairo_restore(cr);
}

extern "C" void engine_pixel(int x, int y, int r, int g_, int b) {
    engine_fill_rect(x, y, 1, 1, r, g_, b);
}

extern "C" void engine_fill_rect_a(int x, int y, int w, int h, int r, int g_, int b, int a) {
    cairo_t* cr = lx_cr(); if (!cr || w <= 0 || h <= 0) return;
    if (a < 0) a = 0; if (a > 255) a = 255;
    cairo_save(cr);
    lx_apply_spin(cr);
    cairo_set_source_rgba(cr, r / 255.0, g_ / 255.0, b / 255.0, a / 255.0);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
    cairo_restore(cr);
}

extern "C" void engine_fill_round_a(int x, int y, int w, int h, int radius, int r, int g_, int b, int a) {
    cairo_t* cr = lx_cr(); if (!cr || w <= 0 || h <= 0) return;
    if (a < 0) a = 0; if (a > 255) a = 255;
    cairo_save(cr);
    lx_apply_spin(cr);
    eyescire_linux::add_round_rect(cr, x, y, w, h, radius);
    cairo_set_source_rgba(cr, r / 255.0, g_ / 255.0, b / 255.0, a / 255.0);
    cairo_fill(cr);
    cairo_restore(cr);
}

extern "C" void engine_outline_round_a(int x, int y, int w, int h, int radius, int thickness, int r, int g_, int b, int a) {
    cairo_t* cr = lx_cr(); if (!cr || w <= 0 || h <= 0 || thickness <= 0) return;
    if (a < 0) a = 0; if (a > 255) a = 255;
    cairo_save(cr);
    lx_apply_spin(cr);
    double off = thickness * 0.5;
    eyescire_linux::add_round_rect(cr, x + off, y + off, w - thickness, h - thickness, radius);
    cairo_set_source_rgba(cr, r / 255.0, g_ / 255.0, b / 255.0, a / 255.0);
    cairo_set_line_width(cr, (double)thickness);
    cairo_stroke(cr);
    cairo_restore(cr);
}

extern "C" void engine_bezier_aa(int x0, int y0, int cx0, int cy0, int cx1, int cy1, int x1, int y1, int thickness, int r, int g_, int b, int a) {
    cairo_t* cr = lx_cr(); if (!cr || thickness <= 0) return;
    if (a < 0) a = 0; if (a > 255) a = 255;
    cairo_save(cr);
    lx_apply_spin(cr);
    cairo_set_source_rgba(cr, r / 255.0, g_ / 255.0, b / 255.0, a / 255.0);
    cairo_set_line_width(cr, (double)thickness);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_move_to(cr, (double)x0, (double)y0);
    cairo_curve_to(cr, (double)cx0, (double)cy0, (double)cx1, (double)cy1, (double)x1, (double)y1);
    cairo_stroke(cr);
    cairo_restore(cr);
}

extern "C" void engine_fill_rect_rot_a(int x, int y, int w, int h, int r, int g_, int b, int a, int deg) {
    cairo_t* cr = lx_cr(); if (!cr || w <= 0 || h <= 0) return;
    if (a < 0) a = 0; if (a > 255) a = 255;
    cairo_save(cr);
    lx_apply_spin(cr);
    cairo_translate(cr, x + w * 0.5, y + h * 0.5);
    cairo_rotate(cr, deg * 3.14159265358979323846 / 180.0);
    cairo_set_source_rgba(cr, r / 255.0, g_ / 255.0, b / 255.0, a / 255.0);
    cairo_rectangle(cr, -w * 0.5, -h * 0.5, w, h);
    cairo_fill(cr);
    cairo_restore(cr);
}

extern "C" void engine_fill_rect_rot(int x, int y, int w, int h, int r, int g_, int b, int deg) {
    engine_fill_rect_rot_a(x, y, w, h, r, g_, b, 255, deg);
}

/* Text */
extern "C" void engine_set_font_size(int px) {
    if (px < 6) px = 6;
    g.fontSize = px;
    select_font();
}
extern "C" void engine_set_font(const char* face, int px) {
    if (face && *face) g.fontFace = face;
    if (px > 0) g.fontSize = px;
    select_font();
}
extern "C" void engine_set_font_ui(const char* face, int px) { engine_set_font(face, px); }
extern "C" void engine_set_font_bold(int on) {
    g.fontBold = on ? 1 : 0;
    select_font();
}

extern "C" int engine_text_width(const char* s) {
    cairo_t* cr = lx_cr(); if (!cr || !s || !*s) return 0;
    select_font();
    cairo_text_extents_t ext{};
    cairo_text_extents(cr, s, &ext);
    return (int)std::ceil(ext.x_advance);
}
extern "C" int engine_text_height() { return g.fontSize > 0 ? g.fontSize : 14; }
extern "C" int engine_text_baseline_y(int rect_y, int rect_h) {
    int th = engine_text_height();
    return rect_y + (rect_h - th) / 2;
}

extern "C" void engine_text(int x, int y, const char* s, int r, int g_, int b) {
    cairo_t* cr = lx_cr(); if (!cr || !s || !*s) return;
    cairo_save(cr);
    lx_apply_spin(cr);
    select_font();
    cairo_font_extents_t fe{};
    cairo_font_extents(cr, &fe);
    cairo_set_source_rgb(cr, r / 255.0, g_ / 255.0, b / 255.0);
    cairo_move_to(cr, (double)x, (double)y + fe.ascent);
    cairo_show_text(cr, s);
    cairo_restore(cr);
}
extern "C" void engine_text_aa(int x, int y, const char* s, int r, int g_, int b, int a) {
    cairo_t* cr = lx_cr(); if (!cr || !s || !*s) return;
    cairo_save(cr);
    lx_apply_spin(cr);
    select_font();
    cairo_font_extents_t fe{};
    cairo_font_extents(cr, &fe);
    cairo_set_source_rgba(cr, r / 255.0, g_ / 255.0, b / 255.0, std::clamp(a, 0, 255) / 255.0);
    cairo_move_to(cr, (double)x, (double)y + fe.ascent);
    cairo_show_text(cr, s);
    cairo_restore(cr);
}
extern "C" void engine_text_box_align(int x, int y, int w, int h, const char* s,
                                      int r, int g_, int b, int ha, int va) {
    cairo_t* cr = lx_cr(); if (!cr || !s || !*s || w <= 0 || h <= 0) return;
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    int tw = engine_text_width(s);
    int th = engine_text_height();
    int tx = x;
    if (ha == 1) tx = x + (w - tw) / 2;
    else if (ha == 2) tx = x + w - tw;
    int ty = y;
    if (va == 1) ty = y + (h - th) / 2;
    else if (va == 2) ty = y + h - th;
    engine_text(tx, ty, s, r, g_, b);
    cairo_restore(cr);
}
extern "C" void engine_text_box(int x, int y, int w, int h, const char* s, int r, int g_, int b) {
    engine_text_box_align(x, y, w, h, s, r, g_, b, 0, 0);
}
extern "C" void engine_text_px(int x, int y, const char* s, int r, int g_, int b, int scale) {
    int prev = g.fontSize;
    engine_set_font_size(std::max(8, scale * 8));
    engine_text(x, y, s, r, g_, b);
    engine_set_font_size(prev);
}

/* Clipping */
static int g_lxClipDepth = 0;
extern "C" void engine_set_clip(int x, int y, int w, int h) {
    cairo_t* cr = lx_cr(); if (!cr) return;
    cairo_reset_clip(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
}
extern "C" void engine_clip_push_rect(int x, int y, int w, int h) {
    cairo_t* cr = lx_cr(); if (!cr) return;
    cairo_save(cr);
    ++g_lxClipDepth;
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
}
extern "C" void engine_clip_pop() {
    cairo_t* cr = lx_cr(); if (!cr || g_lxClipDepth <= 0) return;
    cairo_restore(cr);
    --g_lxClipDepth;
}
extern "C" void engine_clear_clip() {
    cairo_t* cr = lx_cr(); if (!cr) return;
    while (g_lxClipDepth > 0) { cairo_restore(cr); --g_lxClipDepth; }
    cairo_reset_clip(cr);
}

/* ============================================================ */
/*  Images (Cairo PNG + area-filtered tint cache)               */
/* ============================================================ */

static std::string lx_norm_path(const char* path) {
    std::string s = path ? path : "";
    for (char& c : s) if (c == '\\') c = '/';
    return s;
}

extern "C" int engine_image_load(const char* path) {
    std::string p = lx_norm_path(path);
    if (p.empty()) return 0;
    cairo_surface_t* surf = cairo_image_surface_create_from_png(p.c_str());
    if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
        if (surf) cairo_surface_destroy(surf);
        return 0;
    }
    int id = g.nextImageId++;
    Image img;
    img.bmp = surf;
    img.w = cairo_image_surface_get_width(surf);
    img.h = cairo_image_surface_get_height(surf);
    g.images[id] = img;
    return id;
}

extern "C" int engine_image_w(int id) {
    auto it = g.images.find(id);
    return it == g.images.end() ? 0 : it->second.w;
}
extern "C" int engine_image_h(int id) {
    auto it = g.images.find(id);
    return it == g.images.end() ? 0 : it->second.h;
}

static void lx_blit_surface(cairo_surface_t* surf, int sw, int sh, int x, int y, int w, int h,
                            int sx, int sy, int src_w, int src_h, int deg, int a, bool nearest) {
    cairo_t* cr = lx_cr(); if (!cr || !surf || w <= 0 || h <= 0 || src_w <= 0 || src_h <= 0) return;
    cairo_save(cr);
    lx_apply_spin(cr);
    if (deg != 0) {
        cairo_translate(cr, x + w * 0.5, y + h * 0.5);
        cairo_rotate(cr, deg * 3.14159265358979323846 / 180.0);
        cairo_translate(cr, -w * 0.5, -h * 0.5);
    } else {
        cairo_translate(cr, x, y);
    }
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_clip(cr);
    cairo_scale(cr, (double)w / (double)src_w, (double)h / (double)src_h);
    cairo_set_source_surface(cr, surf, (double)-sx, (double)-sy);
    cairo_pattern_set_filter(cairo_get_source(cr), nearest ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_BEST);
    if (a >= 255) cairo_paint(cr);
    else cairo_paint_with_alpha(cr, std::clamp(a, 0, 255) / 255.0);
    cairo_restore(cr);
}

extern "C" void engine_image_blit(int id, int x, int y) {
    auto it = g.images.find(id); if (it == g.images.end()) return;
    lx_blit_surface(it->second.bmp, it->second.w, it->second.h, x, y, it->second.w, it->second.h, 0, 0, it->second.w, it->second.h, 0, 255, false);
}
extern "C" void engine_image_blit_scaled(int id, int x, int y, int w, int h) {
    auto it = g.images.find(id); if (it == g.images.end()) return;
    lx_blit_surface(it->second.bmp, it->second.w, it->second.h, x, y, w, h, 0, 0, it->second.w, it->second.h, 0, 255, false);
}
extern "C" void engine_image_blit_scaled_nn(int id, int x, int y, int w, int h) {
    auto it = g.images.find(id); if (it == g.images.end()) return;
    lx_blit_surface(it->second.bmp, it->second.w, it->second.h, x, y, w, h, 0, 0, it->second.w, it->second.h, 0, 255, true);
}
extern "C" void engine_image_blit_scaled_tint(int id, int x, int y, int w, int h, int r, int g_, int b) {
    auto it = g.images.find(id); if (it == g.images.end() || !it->second.bmp || w <= 0 || h <= 0) return;
    cairo_t* cr = lx_cr(); if (!cr) return;
    cairo_save(cr);
    lx_apply_spin(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, (double)w / (double)it->second.w, (double)h / (double)it->second.h);
    cairo_set_source_rgb(cr, std::clamp(r,0,255)/255.0, std::clamp(g_,0,255)/255.0, std::clamp(b,0,255)/255.0);
    cairo_mask_surface(cr, it->second.bmp, 0, 0);
    cairo_restore(cr);
}
extern "C" void engine_image_blit_sub_nn(int id, int src_x, int src_y, int src_w, int src_h,
                                         int dst_x, int dst_y, int dst_w, int dst_h) {
    auto it = g.images.find(id); if (it == g.images.end()) return;
    lx_blit_surface(it->second.bmp, it->second.w, it->second.h, dst_x, dst_y, dst_w, dst_h, src_x, src_y, src_w, src_h, 0, 255, true);
}
extern "C" void engine_image_blit_sub_nn_tint(int id, int src_x, int src_y, int src_w, int src_h,
                                              int dst_x, int dst_y, int dst_w, int dst_h, int, int, int) {
    engine_image_blit_sub_nn(id, src_x, src_y, src_w, src_h, dst_x, dst_y, dst_w, dst_h);
}
extern "C" void engine_image_blit_pan_nn(int id, double scroll_x, int view_w, int view_h) {
    auto it = g.images.find(id); if (it == g.images.end() || it->second.w <= 0) return;
    int off = ((int)std::floor(scroll_x)) % it->second.w;
    if (off < 0) off += it->second.w;
    for (int x = -off; x < view_w; x += it->second.w) {
        engine_image_blit_scaled_nn(id, x, 0, it->second.w, view_h);
    }
}
extern "C" void engine_image_blit_scaled_rot_px(int id, int x, int y, int w, int h, int deg, int a, int nearest) {
    auto it = g.images.find(id); if (it == g.images.end()) return;
    lx_blit_surface(it->second.bmp, it->second.w, it->second.h, x, y, w, h, 0, 0, it->second.w, it->second.h, deg, a, nearest != 0);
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
    if (it->second.bmp) cairo_surface_destroy(it->second.bmp);
    g.images.erase(it);
}
extern "C" int engine_image_load_cached(const char* path) {
    std::string p = lx_norm_path(path);
    auto it = g.imageByPath.find(p);
    if (it != g.imageByPath.end()) return it->second;
    int id = engine_image_load(p.c_str());
    if (id > 0) g.imageByPath[p] = id;
    return id;
}
extern "C" int engine_image_load_thumb(const char* path, int) {
    return engine_image_load_cached(path);
}
extern "C" void engine_image_cache_clear() {
    for (auto& kv : g.images) {
        if (kv.second.bmp) cairo_surface_destroy(kv.second.bmp);
    }
    g.images.clear();
    g.imageByPath.clear();
}

static std::string asset_resolve(const std::string& s);
static std::string proj_relativise(const std::string& s);
static void image_blit_rot(cairo_surface_t* bmp, int bw, int bh,
                           int x, int y, int w, int h, int deg, int a, int nearest,
                           int srcX = 0, int srcY = 0, int srcW = 0, int srcH = 0) {
    if (!bmp || w <= 0 || h <= 0 || bw <= 0 || bh <= 0) return;
    if (srcW <= 0 || srcH <= 0) { srcX = 0; srcY = 0; srcW = bw; srcH = bh; }
    lx_blit_surface(bmp, bw, bh, x, y, w, h, srcX, srcY, srcW, srcH, deg, a, nearest != 0);
}

static void blit_bgra(int x, int y, int w, int h, const uint32_t* px) {
    cairo_t* cr = lx_cr(); if (!cr || !px || w <= 0 || h <= 0) return;
    cairo_surface_t* s = cairo_image_surface_create_for_data(
        (unsigned char*)px, CAIRO_FORMAT_ARGB32, w, h, w * 4);
    if (!s) return;
    cairo_save(cr);
    cairo_set_source_surface(cr, s, x, y);
    cairo_paint(cr);
    cairo_restore(cr);
    cairo_surface_destroy(s);
}

/* Timing */
static const auto g_lxStart = std::chrono::steady_clock::now();
extern "C" double engine_now_ms() {
    auto now = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(now - g_lxStart).count();
}
extern "C" void engine_sleep_ms(int ms) {
    if (ms > 0) usleep((useconds_t)ms * 1000u);
}

#endif // !defined(_WIN32)
