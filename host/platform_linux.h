// =============================================================================
// Eyescire Engine - Linux platform layer (Raw X11 + Cairo + GLX + POSIX).
//
// Provides the OS-facing primitives used by the Linux engine host:
//   - X11 windowing, keyboard/mouse/scroll/raw-delta input, KeySym -> VK map
//   - Cairo ARGB32 offscreen backbuffer + XPutImage presentation
//   - Antialiased rounded rects, outlines, cubic Beziers, PNG icon tinting
//   - POSIX dlopen/dlsym, /proc/self/exe, xdg-open, zenity/kdialog dialogs
// =============================================================================

#pragma once

#if defined(__linux__)

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <GL/glx.h>

#include <dlfcn.h>
#include <unistd.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace eyescire_linux {

struct TintKey {
    int id, w, h, rgb;
    bool operator==(const TintKey& o) const {
        return id == o.id && w == o.w && h == o.h && rgb == o.rgb;
    }
};

struct TintKeyHash {
    size_t operator()(const TintKey& k) const {
        size_t h = (size_t)k.id * 2654435761u;
        h ^= (size_t)k.w * 40503u;
        h ^= (size_t)k.h * 65521u;
        h ^= (size_t)k.rgb * 1315423911u;
        return h;
    }
};

struct State {
    Display* dpy = nullptr;
    int screen = 0;
    Window win = 0;
    GC gc = 0;
    Atom wmDelete = 0;
    int width = 1280;
    int height = 720;
    bool running = false;

    cairo_surface_t* backSurf = nullptr;
    cairo_t* cr = nullptr;
    cairo_surface_t* winSurf = nullptr;
    cairo_t* winCr = nullptr;

    std::string fontFamily = "Sans";
    int fontSize = 14;
    bool fontBold = false;

    // Input state (Windows VK-compatible key indices 0..255)
    bool keyDown[256]{};
    bool keyPrev[256]{};
    bool mouseDown[3]{};
    bool mousePrev[3]{};
    int mouseX = 0, mouseY = 0;
    int wheelDelta = 0;
    int rawDx = 0, rawDy = 0;
    bool mouseLocked = false;
    std::string textInput;

    // Image & area-filtered tint cache
    int nextImgId = 1;
    std::unordered_map<int, cairo_surface_t*> images;
    std::unordered_map<TintKey, cairo_surface_t*, TintKeyHash> tintCache;
};

inline State g_lx;

// Map X11 KeySym to Eyescire's Win32-compatible VK code (0..255)
inline int keysym_to_vk(KeySym ks) {
    if (ks >= XK_a && ks <= XK_z) return 'A' + (int)(ks - XK_a);
    if (ks >= XK_A && ks <= XK_Z) return 'A' + (int)(ks - XK_A);
    if (ks >= XK_0 && ks <= XK_9) return '0' + (int)(ks - XK_0);
    if (ks >= XK_F1 && ks <= XK_F12) return 0x70 + (int)(ks - XK_F1);
    switch (ks) {
        case XK_BackSpace: return 0x08;
        case XK_Tab:
        case XK_ISO_Left_Tab: return 0x09;   /* Shift+Tab */
        case XK_slash:     return 0xBF;
        case XK_Return:    return 0x0D;
        case XK_Shift_L:
        case XK_Shift_R:   return 0x10;
        case XK_Control_L:
        case XK_Control_R: return 0x11;
        case XK_Alt_L:
        case XK_Alt_R:     return 0x12;
        case XK_Escape:    return 0x1B;
        case XK_space:     return 0x20;
        case XK_Left:      return 0x25;
        case XK_Up:        return 0x26;
        case XK_Right:     return 0x27;
        case XK_Down:      return 0x28;
        case XK_Delete:    return 0x2E;
        case XK_Home:      return 0x24;
        case XK_End:       return 0x23;
        case XK_Page_Up:   return 0x21;
        case XK_Page_Down: return 0x22;
        default:           return 0;
    }
}

inline void backbuffer_resize(int w, int h) {
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    g_lx.width = w;
    g_lx.height = h;
    if (g_lx.cr) { cairo_destroy(g_lx.cr); g_lx.cr = nullptr; }
    if (g_lx.backSurf) { cairo_surface_destroy(g_lx.backSurf); g_lx.backSurf = nullptr; }
    g_lx.backSurf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    g_lx.cr = cairo_create(g_lx.backSurf);
    cairo_set_antialias(g_lx.cr, CAIRO_ANTIALIAS_BEST);
    if (g_lx.winSurf) {
        cairo_xlib_surface_set_size(g_lx.winSurf, w, h);
    }
}

inline int init(int w, int h, const char* title) {
    g_lx.dpy = XOpenDisplay(nullptr);
    if (!g_lx.dpy) return 0;
    g_lx.screen = DefaultScreen(g_lx.dpy);
    Window root = RootWindow(g_lx.dpy, g_lx.screen);
    g_lx.win = XCreateSimpleWindow(
        g_lx.dpy, root, 40, 40, (unsigned)w, (unsigned)h, 0,
        BlackPixel(g_lx.dpy, g_lx.screen), BlackPixel(g_lx.dpy, g_lx.screen));
    XStoreName(g_lx.dpy, g_lx.win, title ? title : "Eyescire Engine");
    if (XWMHints* hints = XAllocWMHints()) {
        hints->flags = InputHint;
        hints->input = True;
        XSetWMHints(g_lx.dpy, g_lx.win, hints);
        XFree(hints);
    }
    XSelectInput(g_lx.dpy, g_lx.win,
        ExposureMask | KeyPressMask | KeyReleaseMask |
        ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
        StructureNotifyMask | FocusChangeMask);
    g_lx.wmDelete = XInternAtom(g_lx.dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(g_lx.dpy, g_lx.win, &g_lx.wmDelete, 1);
    XMapWindow(g_lx.dpy, g_lx.win);
    XFlush(g_lx.dpy);

    Visual* vis = DefaultVisual(g_lx.dpy, g_lx.screen);
    g_lx.winSurf = cairo_xlib_surface_create(g_lx.dpy, g_lx.win, vis, w, h);
    g_lx.winCr = cairo_create(g_lx.winSurf);
    backbuffer_resize(w, h);
    g_lx.running = true;
    return 1;
}

inline void shutdown() {
    for (auto& kv : g_lx.tintCache) cairo_surface_destroy(kv.second);
    g_lx.tintCache.clear();
    for (auto& kv : g_lx.images) cairo_surface_destroy(kv.second);
    g_lx.images.clear();
    if (g_lx.cr) { cairo_destroy(g_lx.cr); g_lx.cr = nullptr; }
    if (g_lx.backSurf) { cairo_surface_destroy(g_lx.backSurf); g_lx.backSurf = nullptr; }
    if (g_lx.winCr) { cairo_destroy(g_lx.winCr); g_lx.winCr = nullptr; }
    if (g_lx.winSurf) { cairo_surface_destroy(g_lx.winSurf); g_lx.winSurf = nullptr; }
    if (g_lx.dpy) {
        if (g_lx.win) XDestroyWindow(g_lx.dpy, g_lx.win);
        XCloseDisplay(g_lx.dpy);
        g_lx.dpy = nullptr;
    }
    g_lx.running = false;
}

inline int poll() {
    if (!g_lx.dpy || !g_lx.running) return 0;
    std::memcpy(g_lx.keyPrev, g_lx.keyDown, sizeof(g_lx.keyDown));
    std::memcpy(g_lx.mousePrev, g_lx.mouseDown, sizeof(g_lx.mouseDown));
    g_lx.wheelDelta = 0;
    g_lx.rawDx = 0;
    g_lx.rawDy = 0;
    g_lx.textInput.clear();

    while (XPending(g_lx.dpy) > 0) {
        XEvent ev{};
        XNextEvent(g_lx.dpy, &ev);
        switch (ev.type) {
            case ClientMessage:
                if ((Atom)ev.xclient.data.l[0] == g_lx.wmDelete) g_lx.running = false;
                break;
            case ConfigureNotify:
                if (ev.xconfigure.width != g_lx.width || ev.xconfigure.height != g_lx.height) {
                    backbuffer_resize(ev.xconfigure.width, ev.xconfigure.height);
                }
                break;
            case KeyPress: {
                char buf[16]{};
                KeySym ks = 0;
                int n = XLookupString(&ev.xkey, buf, sizeof(buf) - 1, &ks, nullptr);
                int vk = keysym_to_vk(ks);
                if (vk == 0) {
                    KeySym base = XLookupKeysym(&ev.xkey, 0);
                    vk = keysym_to_vk(base);
                }
                if (vk > 0 && vk < 256) g_lx.keyDown[vk] = true;
                if (n > 0 && (unsigned char)buf[0] >= 32) g_lx.textInput.append(buf, (size_t)n);
                break;
            }
            case KeyRelease: {
                /* Filter X11 synthetic auto-repeat (KeyRelease immediately followed by KeyPress
                   with identical timestamp and keycode) so held keys never flicker off. */
                if (XEventsQueued(g_lx.dpy, QueuedAfterReading) > 0) {
                    XEvent next{};
                    XPeekEvent(g_lx.dpy, &next);
                    if (next.type == KeyPress &&
                        next.xkey.time == ev.xkey.time &&
                        next.xkey.keycode == ev.xkey.keycode) {
                        XNextEvent(g_lx.dpy, &next); /* consume paired repeat KeyPress */
                        break;
                    }
                }
                KeySym ks = XLookupKeysym(&ev.xkey, 0);
                int vk = keysym_to_vk(ks);
                if (vk > 0 && vk < 256) g_lx.keyDown[vk] = false;
                break;
            }
            case FocusOut:
                std::memset(g_lx.keyDown, 0, sizeof(g_lx.keyDown));
                std::memset(g_lx.mouseDown, 0, sizeof(g_lx.mouseDown));
                break;
            case MotionNotify:
                g_lx.rawDx += ev.xmotion.x - g_lx.mouseX;
                g_lx.rawDy += ev.xmotion.y - g_lx.mouseY;
                g_lx.mouseX = ev.xmotion.x;
                g_lx.mouseY = ev.xmotion.y;
                break;
            case ButtonPress:
                XSetInputFocus(g_lx.dpy, g_lx.win, RevertToParent, CurrentTime);
                if (ev.xbutton.button == 1) g_lx.mouseDown[0] = true;
                else if (ev.xbutton.button == 3) g_lx.mouseDown[1] = true;
                else if (ev.xbutton.button == 2) g_lx.mouseDown[2] = true;
                else if (ev.xbutton.button == 4) g_lx.wheelDelta += 120;
                else if (ev.xbutton.button == 5) g_lx.wheelDelta -= 120;
                break;
            case ButtonRelease:
                if (ev.xbutton.button == 1) g_lx.mouseDown[0] = false;
                else if (ev.xbutton.button == 3) g_lx.mouseDown[1] = false;
                else if (ev.xbutton.button == 2) g_lx.mouseDown[2] = false;
                break;
            default:
                break;
        }
    }
    return g_lx.running ? 1 : 0;
}

inline void present() {
    if (!g_lx.winCr || !g_lx.backSurf) return;
    cairo_set_source_surface(g_lx.winCr, g_lx.backSurf, 0, 0);
    cairo_paint(g_lx.winCr);
    XFlush(g_lx.dpy);
}

inline void add_round_rect(cairo_t* cr, double x, double y, double w, double h, double r) {
    if (r > w * 0.5) r = w * 0.5;
    if (r > h * 0.5) r = h * 0.5;
    if (r < 0.0) r = 0.0;
    const double PI = 3.14159265358979323846;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -PI * 0.5, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, PI * 0.5);
    cairo_arc(cr, x + r, y + h - r, r, PI * 0.5, PI);
    cairo_arc(cr, x + r, y + r, r, PI, PI * 1.5);
    cairo_close_path(cr);
}

inline std::string exe_dir() {
    char buf[PATH_MAX]{};
    ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len <= 0) return ".";
    buf[len] = '\0';
    std::string s(buf);
    size_t slash = s.find_last_of('/');
    return (slash == std::string::npos) ? "." : s.substr(0, slash);
}

inline std::string run_dialog_cmd(const std::string& cmd) {
    FILE* p = popen(cmd.c_str(), "r");
    if (!p) return "";
    char buf[4096]{};
    std::string out;
    while (fgets(buf, sizeof(buf), p)) out += buf;
    pclose(p);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

} // namespace eyescire_linux

// Clean up notorious X11.h macros that collide with C++ / Jolt identifiers
#ifdef None
#undef None
#endif
#ifdef Convex
#undef Convex
#endif
#ifdef Status
#undef Status
#endif
#ifdef Success
#undef Success
#endif
#ifdef Always
#undef Always
#endif
#ifdef Bool
#undef Bool
#endif

#endif // __linux__
