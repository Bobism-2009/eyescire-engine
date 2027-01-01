// =============================================================================
// Eyescire Engine - browser platform layer (Emscripten).
//
// Has the names of platform_linux.h, so the window, drawing and input code
// written for Linux (engine_linux_2d.inl) runs in a browser as it is:
//
//   - the window is the page's canvas, input comes from the page's events
//   - the back buffer is shown by writing its changed parts to the canvas
//   - the clipboard is the browser's; there are no file dialogs
//
// A game on a page can't end or be closed, and the mouse can only be held
// after a click: a lock asked for before that starts with the next click.
// =============================================================================

#pragma once

#if defined(__EMSCRIPTEN__)

#include <emscripten/emscripten.h>
#include <emscripten/html5.h>

#include <dlfcn.h>
#include <signal.h>
#include <unistd.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "cairo_web.h"

using Window = unsigned long;
struct Display {};

namespace eyescire_linux {

struct Buffer {
    int w = 0, h = 0;
    uint32_t* px = nullptr;          /* row length is exactly w */
    cairo_surface_t* surf = nullptr;
};

struct Event { int kind; int a = 0, b = 0; std::string text; };   /* see take() */

struct State {
    Display* dpy = nullptr;
    int screen = 0;
    Window root = 0, win = 0;
    bool wm = false;
    int width = 1280, height = 720;   /* the canvas in its own pixels */
    double scale = 1;                 /* canvas pixels for one of the page's */
    bool closed = false, exposed = false, focused = true;

    Buffer back;
    cairo_t* cr = nullptr;

    bool keyDown[256]{}, keyPressed[256]{}, keyReleased[256]{};
    bool mouseDown[3]{}, mousePressed[3]{}, mouseReleased[3]{};
    int mouseX = 0, mouseY = 0;
    int wheel = 0;
    double wheelPart = 0;
    int moveDx = 0, moveDy = 0;
    double movePartX = 0, movePartY = 0;
    std::string text;

    bool locked = false;              /* the game wants the mouse held */
    bool held = false;                /* the browser holds it */

    int cursor = 0, cursorShown = -1;
    bool ownCaption = false;
    int dragX0 = 0, dragY0 = 0, dragX1 = 0, dragY1 = 0;
    bool maximized = false, fullscreen = false;
    std::string clip;
    std::vector<std::string> dropped;

    std::vector<Event> queue;
    int touch = -1;                   /* the finger that is the mouse */
};

inline State g_lx;

/* ---- pictures ------------------------------------------------------------ */

inline void buffer_free(Buffer& b) {
    if (b.surf) cairo_surface_destroy(b.surf);
    std::free(b.px);
    b = Buffer{};
}
inline void buffer_make(Buffer& b, int w, int h) {
    buffer_free(b);
    b.w = std::max(w, 1);
    b.h = std::max(h, 1);
    b.px = (uint32_t*)std::calloc((size_t)b.w * b.h, 4);
    b.surf = cairo_image_surface_create_for_data((unsigned char*)b.px, CAIRO_FORMAT_RGB24, b.w, b.h, b.w * 4);
}
/* This part of b is shown at the same place. The canvas wants red first. */
inline void buffer_put(Buffer& b, int x, int y, int w, int h) {
    static std::vector<uint32_t> rgba;
    x = std::max(x, 0); y = std::max(y, 0);
    w = std::min(w, b.w - x); h = std::min(h, b.h - y);
    if (!b.px || w <= 0 || h <= 0) return;
    if (rgba.size() < (size_t)w * h) rgba.resize((size_t)w * h);
    for (int j = 0; j < h; ++j) {
        const uint32_t* s = b.px + (size_t)(y + j) * b.w + x;
        uint32_t* d = rgba.data() + (size_t)j * w;
        for (int i = 0; i < w; ++i) d[i] = 0xFF000000u | (s[i] & 0xFF00u) | (s[i] >> 16 & 0xFFu) | (s[i] & 0xFFu) << 16;
    }
    EM_ASM({
        const c = Module.eyesPaint;
        if (c) c.putImageData(new ImageData(new Uint8ClampedArray(HEAPU8.buffer, $0, $3 * $4 * 4), $3, $4), $1, $2);
    }, rgba.data(), x, y, w, h);
}
inline void back_make(int w, int h) {
    if (g_lx.cr) { cairo_destroy(g_lx.cr); g_lx.cr = nullptr; }
    buffer_make(g_lx.back, w, h);
    g_lx.cr = cairo_create(g_lx.back.surf);
}

/* ---- keys ---------------------------------------------------------------- */

/* The key's Windows number: where it is for what has no letter, what it says
   for letters, so a French keyboard's A is A. */
inline int key_vk(const EmscriptenKeyboardEvent& e) {
    const std::string code = e.code, key = e.key;
    auto starts = [&](const char* s) { return code.rfind(s, 0) == 0; };
    if (key.size() == 1 && std::isalpha((unsigned char)key[0])) return std::toupper((unsigned char)key[0]);
    if (starts("Key") && code.size() == 4) return code[3];
    if (starts("Digit") && code.size() == 6) return code[5];
    if (starts("Numpad") && code.size() == 7) return 0x60 + code[6] - '0';
    if (code.size() > 1 && code[0] == 'F' && code[1] >= '1' && code[1] <= '9') return 0x6F + std::atoi(code.c_str() + 1);
    static const struct { const char* name; int vk; } names[] = {
        { "Backspace", 0x08 }, { "Tab", 0x09 }, { "Enter", 0x0D }, { "NumpadEnter", 0x0D }, { "ShiftLeft", 0x10 }, { "ShiftRight", 0x10 },
        { "ControlLeft", 0x11 }, { "ControlRight", 0x11 }, { "AltLeft", 0x12 }, { "AltRight", 0x12 }, { "Pause", 0x13 }, { "CapsLock", 0x14 },
        { "Escape", 0x1B }, { "Space", 0x20 }, { "PageUp", 0x21 }, { "PageDown", 0x22 }, { "End", 0x23 }, { "Home", 0x24 },
        { "ArrowLeft", 0x25 }, { "ArrowUp", 0x26 }, { "ArrowRight", 0x27 }, { "ArrowDown", 0x28 }, { "PrintScreen", 0x2C },
        { "Insert", 0x2D }, { "Delete", 0x2E }, { "MetaLeft", 0x5B }, { "MetaRight", 0x5C }, { "ContextMenu", 0x5D },
        { "NumpadMultiply", 0x6A }, { "NumpadAdd", 0x6B }, { "NumpadSubtract", 0x6D }, { "NumpadDecimal", 0x6E }, { "NumpadDivide", 0x6F },
        { "NumLock", 0x90 }, { "ScrollLock", 0x91 }, { "Semicolon", 0xBA }, { "Equal", 0xBB }, { "Comma", 0xBC }, { "Minus", 0xBD },
        { "Period", 0xBE }, { "Slash", 0xBF }, { "Backquote", 0xC0 }, { "BracketLeft", 0xDB }, { "Backslash", 0xDC }, { "BracketRight", 0xDD },
        { "Quote", 0xDE } };
    for (const auto& n : names) if (code == n.name) return n.vk;
    return 0;
}
/* Shift and Ctrl also say with which hand, as on Windows */
inline int key_side(const char* code) {
    return !std::strcmp(code, "ShiftLeft") ? 160 : !std::strcmp(code, "ShiftRight") ? 161 : !std::strcmp(code, "ControlLeft") ? 162 : !std::strcmp(code, "ControlRight") ? 163 : 0;
}

inline void release_all() {
    for (int i = 0; i < 256; ++i) if (g_lx.keyDown[i]) { g_lx.keyDown[i] = false; g_lx.keyReleased[i] = true; }
    for (int i = 0; i < 3; ++i) if (g_lx.mouseDown[i]) { g_lx.mouseDown[i] = false; g_lx.mouseReleased[i] = true; }
    g_lx.touch = -1;
}

/* ---- the page's events --------------------------------------------------- */

enum { EvKeyDown = 1, EvKeyUp, EvMouseDown, EvMouseUp, EvMove, EvBlur, EvText };

inline EM_BOOL on_key(int type, const EmscriptenKeyboardEvent* e, void*) {
    const int vk = key_vk(*e), side = key_side(e->code);
    const bool down = type == EMSCRIPTEN_EVENT_KEYDOWN;
    if (vk) g_lx.queue.push_back({ down ? EvKeyDown : EvKeyUp, vk });
    if (side) g_lx.queue.push_back({ down ? EvKeyDown : EvKeyUp, side });
    if (down && !e->altKey) {
        std::string t;
        const std::string key = e->key;
        const bool one = !key.empty() && (key.size() == 1 || ((unsigned char)key[0] >= 0xC0 && key.size() <= 4));
        if (e->ctrlKey || e->metaKey) { if (key.size() == 1 && std::isalpha((unsigned char)key[0])) t.assign(1, (char)(key[0] & 31)); }
        else if (one) t = key;
        else if (vk == 0x08) t = "\b";
        else if (vk == 0x0D) t = "\r";
        else if (vk == 0x09) t = "\t";
        else if (vk == 0x1B) t = "\x1b";
        if (!t.empty()) g_lx.queue.push_back({ EvText, 0, 0, t });
    }
    /* reload, full screen, the browser's tools, zoom and the clipboard stay the browser's */
    if (vk == 0x74 || vk == 0x7A || vk == 0x7B || e->metaKey || e->altKey) return EM_FALSE;
    return !(e->ctrlKey && vk && std::strchr("CVXRTNWL0", vk)) && !(e->ctrlKey && (e->shiftKey || vk == 0xBB || vk == 0xBD));
}

/* A browser only lets a page have the mouse after a click; until then asking
   fails, and the next click asks again. */
inline void hold_mouse() {
    EM_ASM({
        try {
            const p = Module.canvas.requestPointerLock();
            if (p && p.catch) p.catch(() => {});
        } catch (e) {}
    });
}

inline EM_BOOL on_mouse(int type, const EmscriptenMouseEvent* e, void*) {
    if (type == EMSCRIPTEN_EVENT_MOUSEMOVE) {
        if (g_lx.held) {
            g_lx.movePartX += e->movementX * g_lx.scale;
            g_lx.movePartY += e->movementY * g_lx.scale;
            return EM_TRUE;
        }
        g_lx.queue.push_back({ EvMove, (int)(e->targetX * g_lx.scale), (int)(e->targetY * g_lx.scale) });
        return EM_TRUE;
    }
    const bool down = type == EMSCRIPTEN_EVENT_MOUSEDOWN;
    const int b = e->button == 0 ? 0 : e->button == 2 ? 1 : 2;
    if (down) {
        EM_ASM({ window.focus(); Module.canvas.focus(); });
        if (g_lx.locked && !g_lx.held) hold_mouse();
    }
    if (!g_lx.held) g_lx.queue.push_back({ EvMove, (int)(e->targetX * g_lx.scale), (int)(e->targetY * g_lx.scale) });
    g_lx.queue.push_back({ down ? EvMouseDown : EvMouseUp, b });
    return EM_TRUE;
}
inline EM_BOOL on_wheel(int, const EmscriptenWheelEvent* e, void*) {
    g_lx.wheelPart -= e->deltaMode == DOM_DELTA_PIXEL ? e->deltaY / 100 : e->deltaMode == DOM_DELTA_LINE ? e->deltaY / 3 : e->deltaY;
    return EM_TRUE;
}
/* The first finger is the mouse's left button. */
inline EM_BOOL on_touch(int type, const EmscriptenTouchEvent* e, void*) {
    for (int i = 0; i < e->numTouches; ++i) {
        const EmscriptenTouchPoint& t = e->touches[i];
        if (!t.isChanged || (g_lx.touch >= 0 && t.identifier != g_lx.touch)) continue;
        const bool start = type == EMSCRIPTEN_EVENT_TOUCHSTART, end = type == EMSCRIPTEN_EVENT_TOUCHEND || type == EMSCRIPTEN_EVENT_TOUCHCANCEL;
        if (g_lx.touch < 0 && !start) continue;
        g_lx.queue.push_back({ EvMove, (int)(t.targetX * g_lx.scale), (int)(t.targetY * g_lx.scale) });
        if (start && g_lx.touch < 0) { g_lx.touch = t.identifier; g_lx.queue.push_back({ EvMouseDown, 0 }); }
        if (end) { g_lx.touch = -1; g_lx.queue.push_back({ EvMouseUp, 0 }); }
    }
    return EM_TRUE;
}
inline EM_BOOL on_blur(int, const EmscriptenFocusEvent*, void*) { g_lx.queue.push_back({ EvBlur }); return EM_FALSE; }
inline EM_BOOL on_lock(int, const EmscriptenPointerlockChangeEvent* e, void*) {
    const bool was = g_lx.held;
    g_lx.held = e->isActive;
    /* Escape lets go of the mouse without telling the page. The game hears
       it, so its pause menu opens as it does elsewhere. */
    if (was && !g_lx.held && g_lx.locked && EM_ASM_INT({ return document.hasFocus() ? 1 : 0; })) {
        g_lx.queue.push_back({ EvKeyDown, 0x1B });
        g_lx.queue.push_back({ EvKeyUp, 0x1B });
    }
    if (g_lx.held && !g_lx.locked) emscripten_exit_pointerlock();
    return EM_FALSE;
}
inline EM_BOOL on_fullscreen(int, const EmscriptenFullscreenChangeEvent* e, void*) { g_lx.fullscreen = e->isFullscreen; return EM_FALSE; }

/* The canvas follows the page. Above about 1440p the picture is drawn
   smaller and stretched, as every pixel costs time. */
inline void fit_canvas() {
    double cw = 0, ch = 0;
    emscripten_get_element_css_size("#canvas", &cw, &ch);
    if (cw < 1 || ch < 1) return;
    double k = emscripten_get_device_pixel_ratio();
    const double most = 2560.0 * 1440.0;
    if (cw * ch * k * k > most) k = std::sqrt(most / (cw * ch));
    const int w = std::max(1, (int)std::lround(cw * k)), h = std::max(1, (int)std::lround(ch * k));
    g_lx.scale = w / cw;
    if (w == g_lx.width && h == g_lx.height && g_lx.cursorShown != -2) return;
    g_lx.width = w;
    g_lx.height = h;
    EM_ASM({ const c = Module.eyesPaint ? Module.eyesPaint.canvas : Module.canvas; c.width = $0; c.height = $1; }, w, h);
    g_lx.exposed = true;
}

/* ---- the window ---------------------------------------------------------- */

inline std::string exe_dir() { return "/game"; }
inline void work_area(int& w, int& h) { w = g_lx.width; h = g_lx.height; }
inline void set_title(const char* title) { if (title) EM_ASM({ document.title = UTF8ToString($0); }, title); }

inline int init(int w, int h, const char* title) {
    static Display page;
    g_lx.dpy = &page;
    g_lx.win = 1;
    g_lx.cursorShown = -2;
    fit_canvas();
    g_lx.cursorShown = -1;
    set_title(title);
    const char* canvas = "#canvas";
    emscripten_set_keydown_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, nullptr, EM_TRUE, on_key);
    emscripten_set_keyup_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, nullptr, EM_TRUE, on_key);
    emscripten_set_mousedown_callback(canvas, nullptr, EM_TRUE, on_mouse);
    emscripten_set_mouseup_callback(canvas, nullptr, EM_TRUE, on_mouse);
    emscripten_set_mousemove_callback(canvas, nullptr, EM_TRUE, on_mouse);
    emscripten_set_wheel_callback(canvas, nullptr, EM_TRUE, on_wheel);
    emscripten_set_touchstart_callback(canvas, nullptr, EM_TRUE, on_touch);
    emscripten_set_touchmove_callback(canvas, nullptr, EM_TRUE, on_touch);
    emscripten_set_touchend_callback(canvas, nullptr, EM_TRUE, on_touch);
    emscripten_set_touchcancel_callback(canvas, nullptr, EM_TRUE, on_touch);
    emscripten_set_blur_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, nullptr, EM_TRUE, on_blur);
    emscripten_set_pointerlockchange_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, nullptr, EM_TRUE, on_lock);
    emscripten_set_fullscreenchange_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, nullptr, EM_TRUE, on_fullscreen);
    EM_ASM({
        Module.canvas.addEventListener('contextmenu', e => e.preventDefault());
        window.addEventListener('paste', e => { Module.eyesClip = e.clipboardData ? e.clipboardData.getData('text') : ''; });
    });
    back_make(w, h);
    return 1;
}
inline void shutdown() {
    buffer_free(g_lx.back);
    if (g_lx.cr) { cairo_destroy(g_lx.cr); g_lx.cr = nullptr; }
    emscripten_html5_remove_all_event_listeners();
    g_lx.dpy = nullptr;
    g_lx.win = 0;
}

inline void show_cursor() {
    if (g_lx.cursor == g_lx.cursorShown) return;
    g_lx.cursorShown = g_lx.cursor;
    EM_ASM({ Module.canvas.style.cursor = 'default ew-resize ns-resize text pointer'.split(' ')[$0] || 'default'; }, g_lx.cursor);
}
inline void held_edges() {
    const int x = (int)g_lx.movePartX, y = (int)g_lx.movePartY;
    g_lx.movePartX -= x; g_lx.movePartY -= y;
    g_lx.moveDx += x; g_lx.moveDy += y;
}
inline void lock_mouse(bool on) {
    if (on == g_lx.locked) return;
    g_lx.locked = on;
    g_lx.moveDx = g_lx.moveDy = 0;
    g_lx.movePartX = g_lx.movePartY = 0;
    if (on) hold_mouse();
    else emscripten_exit_pointerlock();
}
inline void own_caption(bool) {}
inline void set_maximized(bool) {}
inline void set_fullscreen(bool on) {
    if (on == g_lx.fullscreen) return;
    if (on) emscripten_request_fullscreen("#game", EM_TRUE);
    else emscripten_exit_fullscreen();
}

/* Takes in what the page told since the last call. */
inline bool poll() {
    std::memset(g_lx.keyPressed, 0, sizeof g_lx.keyPressed);
    std::memset(g_lx.keyReleased, 0, sizeof g_lx.keyReleased);
    std::memset(g_lx.mousePressed, 0, sizeof g_lx.mousePressed);
    std::memset(g_lx.mouseReleased, 0, sizeof g_lx.mouseReleased);
    g_lx.text.clear();
    g_lx.wheel = (int)g_lx.wheelPart;
    g_lx.wheelPart -= g_lx.wheel;
    if (!g_lx.dpy) return true;
    fit_canvas();
    size_t n = 0;
    bool pressed = false;
    for (; n < g_lx.queue.size(); ++n) {
        const Event& e = g_lx.queue[n];
        /* what was pressed and let go of within one frame is seen down once */
        if ((e.kind == EvKeyUp || e.kind == EvMouseUp) && pressed) break;
        switch (e.kind) {
            case EvKeyDown:
                if (!g_lx.keyDown[e.a]) { g_lx.keyPressed[e.a] = true; pressed = true; }
                g_lx.keyDown[e.a] = true;
                break;
            case EvKeyUp: if (g_lx.keyDown[e.a]) g_lx.keyReleased[e.a] = true; g_lx.keyDown[e.a] = false; break;
            case EvMouseDown: g_lx.mouseDown[e.a] = g_lx.mousePressed[e.a] = pressed = true; break;
            case EvMouseUp: if (g_lx.mouseDown[e.a]) g_lx.mouseReleased[e.a] = true; g_lx.mouseDown[e.a] = false; break;
            case EvMove: g_lx.mouseX = e.a; g_lx.mouseY = e.b; break;
            case EvBlur: release_all(); break;
            case EvText: g_lx.text += e.text; break;
        }
    }
    g_lx.queue.erase(g_lx.queue.begin(), g_lx.queue.begin() + (ptrdiff_t)n);
    show_cursor();
    return true;
}

/* ---- clipboard, dialogs -------------------------------------------------- */

inline void clipboard_set(const std::string& s) {
    g_lx.clip = s;
    EM_ASM({ Module.eyesClip = undefined; if (navigator.clipboard) navigator.clipboard.writeText(UTF8ToString($0)).catch(() => {}); }, s.c_str());
}
/* What was pasted into the page last, or copied in the game. */
inline std::string clipboard_get() {
    char* p = (char*)EM_ASM_PTR({ return Module.eyesClip === undefined ? 0 : stringToNewUTF8(Module.eyesClip); });
    if (p) { g_lx.clip = p; std::free(p); }
    return g_lx.clip;
}
inline std::string pick_path(const char*, const char*, const char*, bool, bool& none) { none = true; return ""; }

} // namespace eyescire_linux

inline void XSync(Display*, int) {}
inline void XFlush(Display*) {}
inline void XResizeWindow(Display*, Window, unsigned, unsigned) {}
inline void XIconifyWindow(Display*, Window, int) {}

#endif // __EMSCRIPTEN__
