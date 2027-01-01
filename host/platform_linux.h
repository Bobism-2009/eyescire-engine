// =============================================================================
// Eyescire Engine - Linux platform layer (X11 + Cairo + POSIX).
//
//   - the window: input, cursors, title-bar and full-screen control, the
//     clipboard, files dropped from a file manager, the icon
//   - the back buffer (plain 0x00RRGGBB pixels Cairo and the engine both draw
//     into, in memory shared with the X server when it allows it)
//   - file dialogs through zenity or kdialog
//
// Windows' key numbers (VK_*) are used everywhere, so scripts and projects
// behave the same on both systems.
// =============================================================================

#pragma once

#if defined(__linux__)

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <X11/extensions/XShm.h>
#include <cairo/cairo.h>
#include <fontconfig/fontconfig.h>
#include <GL/glx.h>

#include <dlfcn.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>
#include <limits.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#include <algorithm>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace eyescire_linux {

/* A picture in window format: Cairo draws in it and X shows it. */
struct Buffer {
    int w = 0, h = 0;
    uint32_t* px = nullptr;          /* row length is exactly w */
    cairo_surface_t* surf = nullptr;
    XImage* img = nullptr;
    XShmSegmentInfo shm{};
    bool shared = false;
};

struct State {
    Display* dpy = nullptr;
    int screen = 0;
    Window root = 0;
    Window win = 0;
    Visual* vis = nullptr;
    int depth = 24;
    GC gc = nullptr;
    XIM im = nullptr;
    XIC ic = nullptr;
    bool wm = false;                  /* a window manager is running */
    int width = 1280, height = 720;   /* the window's client area */
    bool closed = false;              /* its close button was used */
    bool exposed = false;             /* its picture has to be sent again */
    bool focused = true;

    Buffer back;                      /* what the engine draws */
    cairo_t* cr = nullptr;            /* a context on back */

    /* since the last poll */
    bool keyDown[256]{}, keyPressed[256]{}, keyReleased[256]{};
    bool mouseDown[3]{}, mousePressed[3]{}, mouseReleased[3]{};
    int mouseX = 0, mouseY = 0;       /* client area pixels */
    int wheel = 0;                    /* notches, away from the user is positive */
    int moveDx = 0, moveDy = 0;       /* while the mouse is locked */
    std::string text;                 /* typed letters (UTF-8) and control characters */

    bool locked = false;
    int lockX = 0, lockY = 0, lastX = 0, lastY = 0;
    bool warping = false;
    /* Under WSL the pointer is Windows' own and does not stay where it is
       put: then it is left alone, and only how far it goes counts. */
    bool warpFails = false, warpFresh = false;
    int warpMisses = 0, preX = 0, preY = 0;
    double edgeMs = 0, edgeX = 0, edgeY = 0;

    Cursor cursors[8]{};
    Cursor blank = 0;
    int cursor = 0, cursorShown = -1;

    bool ownCaption = false;
    int dragX0 = 0, dragY0 = 0, dragX1 = 0, dragY1 = 0;   /* client pixels that move the window */
    Time dragClick = 0;
    bool maximized = false, fullscreen = false;
    int savedX = 0, savedY = 0, savedW = 0, savedH = 0;

    std::string clip;                 /* text this program put on the clipboard */
    bool clipMine = false;

    /* files from a file manager */
    Window dndFrom = 0;
    int dndVersion = 0;
    bool dndFiles = false, dndWanted = false;
    std::vector<std::string> dropped;

    Atom wmProtocols, wmDelete, netState, netStateFull, netStateMaxV, netStateMaxH, netStateHidden,
         netMoveResize, motifHints, clipboard, utf8, targets, eyesSel, incr, uriList,
         dndAware, dndEnter, dndPosition, dndStatus, dndLeave, dndDrop, dndFinished, dndSelection,
         dndCopy, dndTypes;
};

inline State g_lx;

/* ---- keys ---------------------------------------------------------------- */

inline int keysym_to_vk(KeySym ks) {
    if (ks >= XK_a && ks <= XK_z) return 'A' + (int)(ks - XK_a);
    if (ks >= XK_A && ks <= XK_Z) return 'A' + (int)(ks - XK_A);
    if (ks >= XK_0 && ks <= XK_9) return '0' + (int)(ks - XK_0);
    if (ks >= XK_F1 && ks <= XK_F24) return 0x70 + (int)(ks - XK_F1);
    if (ks >= XK_KP_0 && ks <= XK_KP_9) return 0x60 + (int)(ks - XK_KP_0);
    switch (ks) {
        case XK_BackSpace: return 0x08;
        case XK_Tab: case XK_ISO_Left_Tab: return 0x09;
        case XK_Return: case XK_KP_Enter: return 0x0D;
        case XK_Shift_L: case XK_Shift_R: return 0x10;
        case XK_Control_L: case XK_Control_R: return 0x11;
        case XK_Alt_L: case XK_Alt_R: case XK_Meta_L: case XK_Meta_R: case XK_ISO_Level3_Shift: return 0x12;
        case XK_Pause: return 0x13;
        case XK_Caps_Lock: return 0x14;
        case XK_Escape: return 0x1B;
        case XK_space: return 0x20;
        case XK_Page_Up: case XK_KP_Page_Up: return 0x21;
        case XK_Page_Down: case XK_KP_Page_Down: return 0x22;
        case XK_End: case XK_KP_End: return 0x23;
        case XK_Home: case XK_KP_Home: return 0x24;
        case XK_Left: case XK_KP_Left: return 0x25;
        case XK_Up: case XK_KP_Up: return 0x26;
        case XK_Right: case XK_KP_Right: return 0x27;
        case XK_Down: case XK_KP_Down: return 0x28;
        case XK_Print: return 0x2C;
        case XK_Insert: case XK_KP_Insert: return 0x2D;
        case XK_Delete: case XK_KP_Delete: return 0x2E;
        case XK_Super_L: return 0x5B;
        case XK_Super_R: return 0x5C;
        case XK_Menu: return 0x5D;
        case XK_KP_Multiply: return 0x6A;
        case XK_KP_Add: return 0x6B;
        case XK_KP_Subtract: return 0x6D;
        case XK_KP_Decimal: case XK_KP_Separator: return 0x6E;
        case XK_KP_Divide: return 0x6F;
        case XK_Num_Lock: return 0x90;
        case XK_Scroll_Lock: return 0x91;
        case XK_semicolon: return 0xBA;
        case XK_equal: return 0xBB;
        case XK_comma: return 0xBC;
        case XK_minus: return 0xBD;
        case XK_period: return 0xBE;
        case XK_slash: return 0xBF;
        case XK_grave: return 0xC0;
        case XK_bracketleft: return 0xDB;
        case XK_backslash: return 0xDC;
        case XK_bracketright: return 0xDD;
        case XK_apostrophe: return 0xDE;
        default: return 0;
    }
}

/* The key's number whatever is held with it. On a layout without Latin
   letters (Russian, Greek) the second layout group usually has them. */
/* Shift and Ctrl say with which hand, as on Windows: 160 left Shift, 161
   right, 162 left Ctrl, 163 right */
inline void key_side(XKeyEvent& ev, bool down) {
    const KeySym k = XkbKeycodeToKeysym(g_lx.dpy, (KeyCode)ev.keycode, 0, 0);
    const int vk = k == XK_Shift_L ? 160 : k == XK_Shift_R ? 161 : k == XK_Control_L ? 162 : k == XK_Control_R ? 163 : 0;
    if (!vk) return;
    if (down && !g_lx.keyDown[vk]) g_lx.keyPressed[vk] = true;
    if (!down) g_lx.keyReleased[vk] = true;
    g_lx.keyDown[vk] = down;
}

inline int key_vk(XKeyEvent& ev) {
    if (ev.state & Mod2Mask) {   /* Num Lock */
        int vk = keysym_to_vk(XkbKeycodeToKeysym(g_lx.dpy, (KeyCode)ev.keycode, 0, 1));
        if (vk >= 0x60 && vk <= 0x6F) return vk;
    }
    const int group = XkbGroupForCoreState(ev.state);
    for (int gr : { group, 0, 1, 2 })
        if (int vk = keysym_to_vk(XkbKeycodeToKeysym(g_lx.dpy, (KeyCode)ev.keycode, (unsigned)gr, 0))) return vk;
    return 0;
}

/* ---- pictures ------------------------------------------------------------ */

inline bool g_shmFailed = false;
inline int shm_error(Display*, XErrorEvent*) { g_shmFailed = true; return 0; }

inline void buffer_free(Buffer& b) {
    if (b.surf) cairo_surface_destroy(b.surf);
    if (b.shared) {
        XShmDetach(g_lx.dpy, &b.shm);
        XSync(g_lx.dpy, False);
    }
    if (b.img) { b.img->data = nullptr; XDestroyImage(b.img); }
    if (b.shared) shmdt(b.shm.shmaddr);
    else std::free(b.px);
    b = Buffer{};
}

inline void buffer_make(Buffer& b, int w, int h) {
    buffer_free(b);
    b.w = std::max(w, 1);
    b.h = std::max(h, 1);
    const size_t bytes = (size_t)b.w * b.h * 4;
    if (g_lx.dpy && !g_shmFailed && XShmQueryExtension(g_lx.dpy)) {
        b.img = XShmCreateImage(g_lx.dpy, g_lx.vis, (unsigned)g_lx.depth, ZPixmap, nullptr, &b.shm, (unsigned)b.w, (unsigned)b.h);
        if (b.img && b.img->bytes_per_line == b.w * 4) {
            b.shm.shmid = shmget(IPC_PRIVATE, bytes, IPC_CREAT | 0600);
            if (b.shm.shmid >= 0) {
                b.shm.shmaddr = (char*)shmat(b.shm.shmid, nullptr, 0);
                b.shm.readOnly = True;
                if (b.shm.shmaddr != (char*)-1) {
                    /* a server on another machine refuses: then send pixels the plain way */
                    XSync(g_lx.dpy, False);
                    auto old = XSetErrorHandler(shm_error);
                    XShmAttach(g_lx.dpy, &b.shm);
                    XSync(g_lx.dpy, False);
                    XSetErrorHandler(old);
                    if (!g_shmFailed) {
                        b.shared = true;
                        b.px = (uint32_t*)b.shm.shmaddr;
                        b.img->data = b.shm.shmaddr;
                    } else shmdt(b.shm.shmaddr);
                }
                shmctl(b.shm.shmid, IPC_RMID, nullptr);   /* goes away with the last user */
            }
        }
        if (!b.shared && b.img) { XDestroyImage(b.img); b.img = nullptr; }
    }
    if (!b.px) b.px = (uint32_t*)std::calloc((size_t)b.w * b.h, 4);
    else std::memset(b.px, 0, bytes);
    if (g_lx.dpy && !b.img)
        b.img = XCreateImage(g_lx.dpy, g_lx.vis, (unsigned)g_lx.depth, ZPixmap, 0, (char*)b.px, (unsigned)b.w, (unsigned)b.h, 32, b.w * 4);
    b.surf = cairo_image_surface_create_for_data((unsigned char*)b.px, CAIRO_FORMAT_RGB24, b.w, b.h, b.w * 4);
}

inline void buffer_put(Buffer& b, int x, int y, int w, int h) {
    if (!b.img || w <= 0 || h <= 0) return;
    if (b.shared) XShmPutImage(g_lx.dpy, g_lx.win, g_lx.gc, b.img, x, y, x, y, (unsigned)w, (unsigned)h, False);
    else XPutImage(g_lx.dpy, g_lx.win, g_lx.gc, b.img, x, y, x, y, (unsigned)w, (unsigned)h);
}

inline void back_make(int w, int h) {
    if (g_lx.cr) { cairo_destroy(g_lx.cr); g_lx.cr = nullptr; }
    buffer_make(g_lx.back, w, h);
    g_lx.cr = cairo_create(g_lx.back.surf);
    cairo_set_antialias(g_lx.cr, CAIRO_ANTIALIAS_GOOD);
}

/* ---- the window ---------------------------------------------------------- */

inline std::string exe_dir() {
    char buf[PATH_MAX]{};
    ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len <= 0) return ".";
    std::string s(buf, (size_t)len);
    size_t slash = s.find_last_of('/');
    return slash == std::string::npos ? "." : s.substr(0, slash);
}

inline std::vector<unsigned long> window_longs(Window w, Atom prop, Atom type) {
    std::vector<unsigned long> out;
    Atom got;
    int fmt;
    unsigned long n = 0, left = 0;
    unsigned char* data = nullptr;
    if (XGetWindowProperty(g_lx.dpy, w, prop, 0, 1024, False, type, &got, &fmt, &n, &left, &data) == 0 && data) {
        if (fmt == 32) out.assign((unsigned long*)data, (unsigned long*)data + n);
        XFree(data);
    }
    return out;
}

inline void wm_message(Atom type, long a, long b, long c, long d, long e) {
    XEvent ev{};
    ev.xclient.type = ClientMessage;
    ev.xclient.window = g_lx.win;
    ev.xclient.message_type = type;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = a; ev.xclient.data.l[1] = b; ev.xclient.data.l[2] = c;
    ev.xclient.data.l[3] = d; ev.xclient.data.l[4] = e;
    XSendEvent(g_lx.dpy, g_lx.root, False, SubstructureNotifyMask | SubstructureRedirectMask, &ev);
    XFlush(g_lx.dpy);
}

/* The screen without panels and docks. */
inline void work_area(int& w, int& h) {
    w = DisplayWidth(g_lx.dpy, g_lx.screen);
    h = DisplayHeight(g_lx.dpy, g_lx.screen);
    auto v = window_longs(g_lx.root, XInternAtom(g_lx.dpy, "_NET_WORKAREA", False), XA_CARDINAL);
    if (v.size() >= 4 && v[2] > 100 && v[3] > 100) { w = (int)v[2]; h = (int)v[3]; }
}

inline void set_icon(const std::string& png) {
    cairo_surface_t* src = cairo_image_surface_create_from_png(png.c_str());
    if (cairo_surface_status(src) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(src); return; }
    const int sw = cairo_image_surface_get_width(src), sh = cairo_image_surface_get_height(src);
    std::vector<unsigned long> data;
    for (int size : { 16, 32, 48, 128 }) {
        cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
        cairo_t* c = cairo_create(s);
        cairo_scale(c, (double)size / sw, (double)size / sh);
        cairo_set_source_surface(c, src, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(c), CAIRO_FILTER_BEST);
        cairo_paint(c);
        cairo_destroy(c);
        cairo_surface_flush(s);
        const unsigned char* px = cairo_image_surface_get_data(s);
        const int stride = cairo_image_surface_get_stride(s);
        data.push_back((unsigned long)size);
        data.push_back((unsigned long)size);
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) {
                uint32_t p = *(const uint32_t*)(px + y * stride + x * 4), a = p >> 24;
                auto ch = [&](int sh_) { return a ? std::min(255u, ((p >> sh_) & 255) * 255 / a) : 0u; };
                data.push_back(((unsigned long)a << 24) | (ch(16) << 16) | (ch(8) << 8) | ch(0));
            }
        cairo_surface_destroy(s);
    }
    cairo_surface_destroy(src);
    XChangeProperty(g_lx.dpy, g_lx.win, XInternAtom(g_lx.dpy, "_NET_WM_ICON", False), XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char*)data.data(), (int)data.size());
}

inline void set_title(const char* title) {
    if (!g_lx.win || !title) return;
    XStoreName(g_lx.dpy, g_lx.win, title);
    XChangeProperty(g_lx.dpy, g_lx.win, XInternAtom(g_lx.dpy, "_NET_WM_NAME", False), g_lx.utf8, 8,
                    PropModeReplace, (const unsigned char*)title, (int)std::strlen(title));
    XFlush(g_lx.dpy);
}

/* A mistake in one request (a window that just closed, a refused grab) must
   not end the program, which is what Xlib does by default. */
inline int ignore_error(Display* d, XErrorEvent* e) {
    if (std::getenv("EYESCIRE_XDEBUG")) {
        char msg[256];
        XGetErrorText(d, e->error_code, msg, sizeof msg);
        std::fprintf(stderr, "[x11] %s (request %d.%d)\n", msg, e->request_code, e->minor_code);
    }
    return 0;
}

inline int init(int w, int h, const char* title) {
    XInitThreads();   /* the 3D renderer has a thread of its own */
    std::setlocale(LC_CTYPE, "");
    g_lx.dpy = XOpenDisplay(nullptr);
    if (!g_lx.dpy) return 0;
    XSetErrorHandler(ignore_error);
    Display* d = g_lx.dpy;
    g_lx.screen = DefaultScreen(d);
    g_lx.root = RootWindow(d, g_lx.screen);
    g_lx.vis = DefaultVisual(d, g_lx.screen);
    g_lx.depth = DefaultDepth(d, g_lx.screen);
    auto atom = [&](const char* n) { return XInternAtom(d, n, False); };
    g_lx.wmProtocols = atom("WM_PROTOCOLS");
    g_lx.wmDelete = atom("WM_DELETE_WINDOW");
    g_lx.netState = atom("_NET_WM_STATE");
    g_lx.netStateFull = atom("_NET_WM_STATE_FULLSCREEN");
    g_lx.netStateMaxV = atom("_NET_WM_STATE_MAXIMIZED_VERT");
    g_lx.netStateMaxH = atom("_NET_WM_STATE_MAXIMIZED_HORZ");
    g_lx.netStateHidden = atom("_NET_WM_STATE_HIDDEN");
    g_lx.netMoveResize = atom("_NET_WM_MOVERESIZE");
    g_lx.motifHints = atom("_MOTIF_WM_HINTS");
    g_lx.clipboard = atom("CLIPBOARD");
    g_lx.utf8 = atom("UTF8_STRING");
    g_lx.targets = atom("TARGETS");
    g_lx.eyesSel = atom("EYESCIRE_SELECTION");
    g_lx.incr = atom("INCR");
    g_lx.uriList = atom("text/uri-list");
    g_lx.dndAware = atom("XdndAware");
    g_lx.dndEnter = atom("XdndEnter");
    g_lx.dndPosition = atom("XdndPosition");
    g_lx.dndStatus = atom("XdndStatus");
    g_lx.dndLeave = atom("XdndLeave");
    g_lx.dndDrop = atom("XdndDrop");
    g_lx.dndFinished = atom("XdndFinished");
    g_lx.dndSelection = atom("XdndSelection");
    g_lx.dndCopy = atom("XdndActionCopy");
    g_lx.dndTypes = atom("XdndTypeList");
    g_lx.wm = !window_longs(g_lx.root, atom("_NET_SUPPORTING_WM_CHECK"), XA_WINDOW).empty();

    const int sw = DisplayWidth(d, g_lx.screen), sh = DisplayHeight(d, g_lx.screen);
    XSetWindowAttributes at{};
    at.background_pixmap = 0;    /* None: no flash of black before a repaint */
    at.bit_gravity = NorthWestGravity;
    at.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask |
                    PointerMotionMask | StructureNotifyMask | FocusChangeMask | PropertyChangeMask;
    g_lx.win = XCreateWindow(d, g_lx.root, std::max(0, (sw - w) / 2), std::max(0, (sh - h) / 2), (unsigned)w, (unsigned)h, 0,
                             g_lx.depth, InputOutput, g_lx.vis, CWBackPixmap | CWBitGravity | CWEventMask, &at);
    if (!g_lx.win) { XCloseDisplay(d); g_lx.dpy = nullptr; return 0; }
    g_lx.gc = XCreateGC(d, g_lx.win, 0, nullptr);
    g_lx.width = w;
    g_lx.height = h;
    set_title(title ? title : "Eyescire");
    if (XWMHints* hints = XAllocWMHints()) {
        hints->flags = InputHint | StateHint;
        hints->input = True;
        hints->initial_state = NormalState;
        XSetWMHints(d, g_lx.win, hints);
        XFree(hints);
    }
    if (XSizeHints* sz = XAllocSizeHints()) {
        sz->flags = PMinSize;
        sz->min_width = 320;
        sz->min_height = 240;
        XSetWMNormalHints(d, g_lx.win, sz);
        XFree(sz);
    }
    char cls[] = "Eyescire";
    XClassHint ch{ cls, cls };
    XSetClassHint(d, g_lx.win, &ch);
    long pid = (long)getpid();
    XChangeProperty(d, g_lx.win, atom("_NET_WM_PID"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&pid, 1);
    XSetWMProtocols(d, g_lx.win, &g_lx.wmDelete, 1);
    long dnd = 5;
    XChangeProperty(d, g_lx.win, g_lx.dndAware, XA_ATOM, 32, PropModeReplace, (unsigned char*)&dnd, 1);
    XkbSetDetectableAutoRepeat(d, True, nullptr);

    /* accents and other composed letters */
    XSetLocaleModifiers("");
    g_lx.im = XOpenIM(d, nullptr, nullptr, nullptr);
    if (!g_lx.im) { XSetLocaleModifiers("@im=none"); g_lx.im = XOpenIM(d, nullptr, nullptr, nullptr); }
    if (g_lx.im)
        g_lx.ic = XCreateIC(g_lx.im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                            XNClientWindow, g_lx.win, XNFocusWindow, g_lx.win, (char*)nullptr);

    const unsigned shapes[5] = { XC_left_ptr, XC_sb_h_double_arrow, XC_sb_v_double_arrow, XC_xterm, XC_hand2 };
    for (int i = 0; i < 5; ++i) g_lx.cursors[i] = XCreateFontCursor(d, shapes[i]);
    g_lx.cursors[5] = XCreateFontCursor(d, XC_bottom_right_corner);
    g_lx.cursors[6] = XCreateFontCursor(d, XC_bottom_left_corner);
    char none = 0;
    Pixmap pm = XCreateBitmapFromData(d, g_lx.win, &none, 1, 1);
    XColor black{};
    g_lx.blank = XCreatePixmapCursor(d, pm, pm, &black, &black, 0, 0);
    XFreePixmap(d, pm);
    XDefineCursor(d, g_lx.win, g_lx.cursors[0]);
    g_lx.cursorShown = 0;

    set_icon(exe_dir() + "/icons/eyescire.png");
    XMapWindow(d, g_lx.win);
    XFlush(d);
    back_make(w, h);
    g_lx.closed = false;
    return 1;
}

inline void shutdown() {
    buffer_free(g_lx.back);
    if (g_lx.cr) { cairo_destroy(g_lx.cr); g_lx.cr = nullptr; }
    if (!g_lx.dpy) return;
    if (g_lx.ic) XDestroyIC(g_lx.ic);
    if (g_lx.im) XCloseIM(g_lx.im);
    if (g_lx.gc) XFreeGC(g_lx.dpy, g_lx.gc);
    if (g_lx.win) XDestroyWindow(g_lx.dpy, g_lx.win);
    XCloseDisplay(g_lx.dpy);
    g_lx.dpy = nullptr;
    g_lx.win = 0;
    g_lx.ic = nullptr;
    g_lx.im = nullptr;
    g_lx.gc = nullptr;
}

inline void show_cursor() {
    const int want = g_lx.locked ? 100 : g_lx.cursor;
    if (!g_lx.win || want == g_lx.cursorShown) return;
    g_lx.cursorShown = want;
    XDefineCursor(g_lx.dpy, g_lx.win, g_lx.locked ? g_lx.blank : g_lx.cursors[std::clamp(want, 0, 6)]);
}

/* The held mouse goes back to the middle, so it never reaches an edge. */
inline void center_mouse() {
    if (g_lx.warpFails) return;
    g_lx.warping = true;
    g_lx.warpFresh = false;
    g_lx.preX = g_lx.lastX;
    g_lx.preY = g_lx.lastY;
    XWarpPointer(g_lx.dpy, 0, g_lx.win, 0, 0, 0, 0, g_lx.width / 2, g_lx.height / 2);
}

/* The mouse moved to x, y while held. */
inline void held_mouse(int x, int y) {
    const int cx = g_lx.width / 2, cy = g_lx.height / 2;
    if (g_lx.warping && std::abs(x - cx) <= 1 && std::abs(y - cy) <= 1) {
        g_lx.warping = false;   /* our own move back to the middle */
        g_lx.warpFresh = true;
        g_lx.lastX = x; g_lx.lastY = y;
        return;
    }
    if (g_lx.warpFresh) {
        g_lx.warpFresh = false;
        const int toMid = std::abs(x - cx) + std::abs(y - cy);
        const int toPre = std::abs(x - g_lx.preX) + std::abs(y - g_lx.preY);
        if (toMid > 40 && toPre < toMid) {   /* it is still where it was */
            g_lx.lastX = g_lx.preX; g_lx.lastY = g_lx.preY;
            if (++g_lx.warpMisses >= 3) g_lx.warpFails = true;
        } else g_lx.warpMisses = 0;
    }
    g_lx.moveDx += x - g_lx.lastX;
    g_lx.moveDy += y - g_lx.lastY;
    g_lx.lastX = x; g_lx.lastY = y;
    if (!g_lx.warping && (std::abs(x - cx) > g_lx.width / 6 || std::abs(y - cy) > g_lx.height / 6)) center_mouse();
}

/* Once a frame. A pointer that cannot be put back stops at the window's edge:
   resting there goes on turning that way. */
inline void held_edges() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const double now = ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
    const double dt = std::min(now - g_lx.edgeMs, 50.0);
    g_lx.edgeMs = now;
    if (!g_lx.locked || !g_lx.warpFails) { g_lx.edgeX = g_lx.edgeY = 0; return; }
    auto side = [](int at, int size) { return at <= 8 ? -1 : at >= size - 9 ? 1 : 0; };
    const int sx = side(g_lx.lastX, g_lx.width), sy = side(g_lx.lastY, g_lx.height);
    g_lx.edgeX = sx ? g_lx.edgeX + sx * dt * 0.7 : 0;
    g_lx.edgeY = sy ? g_lx.edgeY + sy * dt * 0.4 : 0;
    const int ix = (int)g_lx.edgeX, iy = (int)g_lx.edgeY;
    g_lx.edgeX -= ix; g_lx.edgeY -= iy;
    g_lx.moveDx += ix; g_lx.moveDy += iy;
}

inline void lock_mouse(bool on) {
    if (on == g_lx.locked || !g_lx.win) return;
    g_lx.moveDx = g_lx.moveDy = 0;
    if (on) {
        g_lx.lockX = g_lx.mouseX;
        g_lx.lockY = g_lx.mouseY;
        g_lx.lastX = g_lx.mouseX;
        g_lx.lastY = g_lx.mouseY;
        g_lx.locked = true;
        show_cursor();
        XGrabPointer(g_lx.dpy, g_lx.win, True, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                     GrabModeAsync, GrabModeAsync, g_lx.win, g_lx.blank, CurrentTime);
        center_mouse();
    } else {
        if (!g_lx.warpFails) XWarpPointer(g_lx.dpy, 0, g_lx.win, 0, 0, 0, 0, g_lx.lockX, g_lx.lockY);
        XUngrabPointer(g_lx.dpy, CurrentTime);
        g_lx.locked = false;
        g_lx.mouseX = g_lx.warpFails ? g_lx.lastX : g_lx.lockX;
        g_lx.mouseY = g_lx.warpFails ? g_lx.lastY : g_lx.lockY;
        show_cursor();
    }
    XFlush(g_lx.dpy);
}

/* Without a title bar of the window manager's: the program draws its own. */
inline void own_caption(bool on) {
    if (!g_lx.win) return;
    g_lx.ownCaption = on;
    long hints[5] = { 2 /* decorations */, 0, on ? 0 : 1, 0, 0 };
    XChangeProperty(g_lx.dpy, g_lx.win, g_lx.motifHints, g_lx.motifHints, 32, PropModeReplace, (unsigned char*)hints, 5);
    XFlush(g_lx.dpy);
}

inline void set_maximized(bool on) {
    if (g_lx.wm) {
        wm_message(g_lx.netState, on ? 1 : 0, (long)g_lx.netStateMaxV, (long)g_lx.netStateMaxH, 1, 0);
        return;
    }
    if (on == g_lx.maximized) return;
    if (on) {
        Window child;
        XTranslateCoordinates(g_lx.dpy, g_lx.win, g_lx.root, 0, 0, &g_lx.savedX, &g_lx.savedY, &child);
        g_lx.savedW = g_lx.width; g_lx.savedH = g_lx.height;
        XMoveResizeWindow(g_lx.dpy, g_lx.win, 0, 0, (unsigned)DisplayWidth(g_lx.dpy, g_lx.screen), (unsigned)DisplayHeight(g_lx.dpy, g_lx.screen));
    } else XMoveResizeWindow(g_lx.dpy, g_lx.win, g_lx.savedX, g_lx.savedY, (unsigned)std::max(320, g_lx.savedW), (unsigned)std::max(240, g_lx.savedH));
    g_lx.maximized = on;
}

inline void set_fullscreen(bool on) {
    if (!g_lx.win || on == g_lx.fullscreen) return;
    if (g_lx.wm) wm_message(g_lx.netState, on ? 1 : 0, (long)g_lx.netStateFull, 0, 1, 0);
    else { g_lx.maximized = !on; set_maximized(on); g_lx.maximized = false; }
    g_lx.fullscreen = on;
}

/* ---- clipboard ----------------------------------------------------------- */

inline void send_selection(const XSelectionRequestEvent& rq) {
    XEvent out{};
    out.xselection.type = SelectionNotify;
    out.xselection.requestor = rq.requestor;
    out.xselection.selection = rq.selection;
    out.xselection.target = rq.target;
    out.xselection.time = rq.time;
    const Atom prop = rq.property ? rq.property : rq.target;
    if (rq.selection == g_lx.clipboard && g_lx.clipMine) {
        if (rq.target == g_lx.targets) {
            Atom list[3] = { g_lx.targets, g_lx.utf8, XA_STRING };
            XChangeProperty(g_lx.dpy, rq.requestor, prop, XA_ATOM, 32, PropModeReplace, (unsigned char*)list, 3);
            out.xselection.property = prop;
        } else if (rq.target == g_lx.utf8 || rq.target == XA_STRING) {
            XChangeProperty(g_lx.dpy, rq.requestor, prop, rq.target, 8, PropModeReplace,
                            (const unsigned char*)g_lx.clip.data(), (int)std::min<size_t>(g_lx.clip.size(), 16u << 20));
            out.xselection.property = prop;
        }
    }
    XSendEvent(g_lx.dpy, rq.requestor, False, 0, &out);
    XFlush(g_lx.dpy);
}

inline std::string take_property(Atom prop, Atom* type = nullptr) {
    std::string out;
    for (long at = 0;;) {
        Atom got = 0;
        int fmt = 0;
        unsigned long n = 0, left = 0;
        unsigned char* data = nullptr;
        if (XGetWindowProperty(g_lx.dpy, g_lx.win, prop, at, 1 << 18, False, AnyPropertyType, &got, &fmt, &n, &left, &data) != 0) break;
        if (type) *type = got;
        if (data && fmt == 8) out.append((const char*)data, n);
        if (data) XFree(data);
        if (fmt != 8 || left == 0) break;
        at += (long)(n / 4);
    }
    XDeleteProperty(g_lx.dpy, g_lx.win, prop);
    return out;
}

inline bool wait_event(int type, XEvent& ev, int ms) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    for (;;) {
        if (XCheckTypedWindowEvent(g_lx.dpy, g_lx.win, type, &ev)) return true;
        /* another window of this program, or a manager, may ask us meanwhile */
        XEvent rq{};
        if (XCheckTypedWindowEvent(g_lx.dpy, g_lx.win, SelectionRequest, &rq)) send_selection(rq.xselectionrequest);
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count();
        if (left <= 0) return false;
        pollfd p{ ConnectionNumber(g_lx.dpy), POLLIN, 0 };
        ::poll(&p, 1, (int)std::min<long long>(left, 20));
    }
}

inline std::string clipboard_get() {
    if (g_lx.clipMine || !g_lx.win) return g_lx.clip;
    for (Atom target : { g_lx.utf8, (Atom)XA_STRING }) {
        XConvertSelection(g_lx.dpy, g_lx.clipboard, target, g_lx.eyesSel, g_lx.win, CurrentTime);
        XFlush(g_lx.dpy);
        XEvent ev{};
        if (!wait_event(SelectionNotify, ev, 600)) return "";
        if (!ev.xselection.property) continue;
        Atom type = 0;
        std::string s = take_property(g_lx.eyesSel, &type);
        if (type == g_lx.incr) {   /* a long text comes in pieces */
            s.clear();
            XFlush(g_lx.dpy);
            while (wait_event(PropertyNotify, ev, 1000)) {
                if (ev.xproperty.atom != g_lx.eyesSel || ev.xproperty.state != PropertyNewValue) continue;
                std::string part = take_property(g_lx.eyesSel);
                if (part.empty()) break;
                s += part;
            }
        }
        return s;
    }
    return "";
}

inline void clipboard_set(const std::string& s) {
    g_lx.clip = s;
    if (!g_lx.win) { g_lx.clipMine = true; return; }
    XSetSelectionOwner(g_lx.dpy, g_lx.clipboard, g_lx.win, CurrentTime);
    g_lx.clipMine = XGetSelectionOwner(g_lx.dpy, g_lx.clipboard) == g_lx.win;
}

/* ---- files dropped on the window ----------------------------------------- */

inline std::vector<std::string> uri_paths(const std::string& list) {
    std::vector<std::string> out;
    for (size_t at = 0; at < list.size();) {
        size_t e = list.find_first_of("\r\n", at);
        if (e == std::string::npos) e = list.size();
        std::string line = list.substr(at, e - at);
        at = e + 1;
        if (line.rfind("file://", 0) != 0) continue;
        size_t slash = line.find('/', 7);   /* file://host/path */
        if (slash == std::string::npos) continue;
        std::string path;
        for (size_t i = slash; i < line.size(); ++i) {
            if (line[i] == '%' && i + 2 < line.size()) {
                path.push_back((char)std::strtol(line.substr(i + 1, 2).c_str(), nullptr, 16));
                i += 2;
            } else path.push_back(line[i]);
        }
        out.push_back(path);
    }
    return out;
}

inline void dnd_reply(Atom type, long a, long b, long e) {
    XEvent ev{};
    ev.xclient.type = ClientMessage;
    ev.xclient.window = g_lx.dndFrom;
    ev.xclient.message_type = type;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = (long)g_lx.win;
    ev.xclient.data.l[1] = a;
    ev.xclient.data.l[2] = type == g_lx.dndFinished ? b : 0;
    ev.xclient.data.l[4] = e;
    XSendEvent(g_lx.dpy, g_lx.dndFrom, False, 0, &ev);
    XFlush(g_lx.dpy);
}

inline void dnd_message(const XClientMessageEvent& m) {
    if (m.message_type == g_lx.dndEnter) {
        g_lx.dndFrom = (Window)m.data.l[0];
        g_lx.dndVersion = (int)((m.data.l[1] >> 24) & 255);
        g_lx.dndFiles = false;
        if (m.data.l[1] & 1) {
            for (unsigned long t : window_longs(g_lx.dndFrom, g_lx.dndTypes, XA_ATOM)) if (t == g_lx.uriList) g_lx.dndFiles = true;
        } else for (int i = 2; i < 5; ++i) if ((Atom)m.data.l[i] == g_lx.uriList) g_lx.dndFiles = true;
    } else if (m.message_type == g_lx.dndPosition) {
        Window child;
        XTranslateCoordinates(g_lx.dpy, g_lx.root, g_lx.win, (int)(m.data.l[2] >> 16), (int)(m.data.l[2] & 0xFFFF),
                              &g_lx.mouseX, &g_lx.mouseY, &child);
        dnd_reply(g_lx.dndStatus, g_lx.dndFiles ? 1 : 0, 0, g_lx.dndFiles ? (long)g_lx.dndCopy : 0);
    } else if (m.message_type == g_lx.dndDrop) {
        if (g_lx.dndFiles) {
            g_lx.dndWanted = true;
            XConvertSelection(g_lx.dpy, g_lx.dndSelection, g_lx.uriList, g_lx.eyesSel, g_lx.win,
                              g_lx.dndVersion >= 1 ? (Time)m.data.l[2] : CurrentTime);
        } else dnd_reply(g_lx.dndFinished, 0, 0, 0);
    }
}

/* ---- events -------------------------------------------------------------- */

/* Which edge of a window without a title bar of its own is under (x, y):
   _NET_WM_MOVERESIZE's numbers, or -1. */
inline int edge_at(int x, int y) {
    if (!g_lx.ownCaption || g_lx.maximized || g_lx.fullscreen || !g_lx.wm) return -1;
    const int m = 5;
    const bool l = x < m, r = x >= g_lx.width - m, t = y < m, b = y >= g_lx.height - m;
    if (t) return l ? 0 : r ? 2 : 1;
    if (b) return l ? 6 : r ? 4 : 5;
    return l ? 7 : r ? 3 : -1;
}

inline void move_resize(const XButtonEvent& ev, int dir) {
    XUngrabPointer(g_lx.dpy, CurrentTime);
    wm_message(g_lx.netMoveResize, ev.x_root, ev.y_root, dir, 1, 1);
}

inline void release_all() {
    for (int k = 0; k < 256; ++k) if (g_lx.keyDown[k]) { g_lx.keyDown[k] = false; g_lx.keyReleased[k] = true; }
    for (int b = 0; b < 3; ++b) if (g_lx.mouseDown[b]) { g_lx.mouseDown[b] = false; g_lx.mouseReleased[b] = true; }
}

inline void handle(XEvent& ev) {
    if (ev.type != ClientMessage && XFilterEvent(&ev, 0)) {
        /* part of a composed letter: still a key going down for the game */
        if (ev.type != KeyPress && ev.type != KeyRelease) return;
        key_side(ev.xkey, ev.type == KeyPress);
        const int vk = key_vk(ev.xkey);
        if (vk > 0 && vk < 256) {
            if (ev.type == KeyPress && !g_lx.keyDown[vk]) g_lx.keyPressed[vk] = true;
            if (ev.type == KeyRelease) g_lx.keyReleased[vk] = true;
            g_lx.keyDown[vk] = ev.type == KeyPress;
        }
        return;
    }
    switch (ev.type) {
        case ClientMessage:
            if (ev.xclient.message_type == g_lx.wmProtocols && (Atom)ev.xclient.data.l[0] == g_lx.wmDelete) g_lx.closed = true;
            else dnd_message(ev.xclient);
            break;
        case Expose: g_lx.exposed = true; break;
        case ConfigureNotify:
            if (ev.xconfigure.window != g_lx.win) break;
            g_lx.width = std::max(1, ev.xconfigure.width);
            g_lx.height = std::max(1, ev.xconfigure.height);
            break;
        case PropertyNotify:
            if (ev.xproperty.atom == g_lx.netState && g_lx.wm) {
                bool v = false, h = false, f = false;
                for (unsigned long a : window_longs(g_lx.win, g_lx.netState, XA_ATOM)) {
                    v = v || a == g_lx.netStateMaxV;
                    h = h || a == g_lx.netStateMaxH;
                    f = f || a == g_lx.netStateFull;
                }
                g_lx.maximized = v && h;
                g_lx.fullscreen = f;
            }
            break;
        case KeyPress: {
            key_side(ev.xkey, true);
            const int vk = key_vk(ev.xkey);
            if (vk > 0 && vk < 256) {
                if (!g_lx.keyDown[vk]) g_lx.keyPressed[vk] = true;
                g_lx.keyDown[vk] = true;
            }
            char buf[64];
            KeySym ks = 0;
            int n = 0;
            if (g_lx.ic) {
                int st = 0;
                n = Xutf8LookupString(g_lx.ic, &ev.xkey, buf, sizeof buf, &ks, &st);
                if (st != XLookupChars && st != XLookupBoth) n = 0;
            } else n = XLookupString(&ev.xkey, buf, sizeof buf, &ks, nullptr);
            if (n > 0 && buf[0] != 0x7F && !(ev.xkey.state & Mod1Mask)) g_lx.text.append(buf, (size_t)n);
            break;
        }
        case KeyRelease: {
            key_side(ev.xkey, false);
            const int vk = key_vk(ev.xkey);
            if (vk > 0 && vk < 256) { g_lx.keyDown[vk] = false; g_lx.keyReleased[vk] = true; }
            break;
        }
        case FocusIn:
            if (ev.xfocus.mode == NotifyGrab || ev.xfocus.mode == NotifyUngrab) break;
            g_lx.focused = true;
            if (g_lx.ic) XSetICFocus(g_lx.ic);
            break;
        case FocusOut:
            if (ev.xfocus.mode == NotifyGrab || ev.xfocus.mode == NotifyUngrab || ev.xfocus.detail == NotifyInferior) break;
            g_lx.focused = false;
            if (g_lx.ic) XUnsetICFocus(g_lx.ic);
            /* what is let go of over another window is not told to this one */
            release_all();
            lock_mouse(false);
            break;
        case MotionNotify: {
            const int x = ev.xmotion.x, y = ev.xmotion.y;
            if (g_lx.locked) { held_mouse(x, y); break; }
            g_lx.mouseX = x;
            g_lx.mouseY = y;
            break;
        }
        case ButtonPress: {
            const unsigned b = ev.xbutton.button;
            if (!g_lx.wm) XSetInputFocus(g_lx.dpy, g_lx.win, RevertToParent, CurrentTime);
            if (b == 4) { ++g_lx.wheel; break; }
            if (b == 5) { --g_lx.wheel; break; }
            if (b < 1 || b > 3) break;
            if (!g_lx.locked) { g_lx.mouseX = ev.xbutton.x; g_lx.mouseY = ev.xbutton.y; }
            if (b == 1 && g_lx.ownCaption && !g_lx.locked) {
                const int edge = edge_at(ev.xbutton.x, ev.xbutton.y);
                if (edge >= 0) { move_resize(ev.xbutton, edge); break; }
                if (ev.xbutton.x >= g_lx.dragX0 && ev.xbutton.x < g_lx.dragX1 && ev.xbutton.y >= g_lx.dragY0 && ev.xbutton.y < g_lx.dragY1) {
                    if (g_lx.dragClick && ev.xbutton.time - g_lx.dragClick < 400) { g_lx.dragClick = 0; set_maximized(!g_lx.maximized); }
                    else { g_lx.dragClick = ev.xbutton.time; if (g_lx.wm) move_resize(ev.xbutton, 8); }
                    break;
                }
            }
            const int i = b == 1 ? 0 : b == 3 ? 1 : 2;
            g_lx.mouseDown[i] = true;
            g_lx.mousePressed[i] = true;
            break;
        }
        case ButtonRelease: {
            const unsigned b = ev.xbutton.button;
            if (b < 1 || b > 3) break;
            if (!g_lx.locked) { g_lx.mouseX = ev.xbutton.x; g_lx.mouseY = ev.xbutton.y; }
            const int i = b == 1 ? 0 : b == 3 ? 1 : 2;
            if (g_lx.mouseDown[i]) g_lx.mouseReleased[i] = true;
            g_lx.mouseDown[i] = false;
            break;
        }
        case SelectionRequest: send_selection(ev.xselectionrequest); break;
        case SelectionClear: if (ev.xselectionclear.selection == g_lx.clipboard) g_lx.clipMine = false; break;
        case SelectionNotify:
            if (g_lx.dndWanted && ev.xselection.selection == g_lx.dndSelection) {
                g_lx.dndWanted = false;
                if (ev.xselection.property)
                    for (std::string& p : uri_paths(take_property(g_lx.eyesSel))) g_lx.dropped.push_back(std::move(p));
                dnd_reply(g_lx.dndFinished, 1, (long)g_lx.dndCopy, 0);
            }
            break;
        case MappingNotify: XRefreshKeyboardMapping(&ev.xmapping); break;
        default: break;
    }
}

/* Takes in what happened since the last call; false once the window's close
   button was used. */
inline bool poll() {
    std::memset(g_lx.keyPressed, 0, sizeof g_lx.keyPressed);
    std::memset(g_lx.keyReleased, 0, sizeof g_lx.keyReleased);
    std::memset(g_lx.mousePressed, 0, sizeof g_lx.mousePressed);
    std::memset(g_lx.mouseReleased, 0, sizeof g_lx.mouseReleased);
    g_lx.wheel = 0;
    g_lx.text.clear();
    if (!g_lx.dpy) return true;
    while (XPending(g_lx.dpy) > 0) {
        XEvent ev{};
        /* A quick tap (Ctrl+C in a slow frame) may be over already. What is let
           go of waits for the next call, so the key is seen down once. */
        XPeekEvent(g_lx.dpy, &ev);
        if (ev.type == KeyRelease || ev.type == ButtonRelease) {
            const auto any = [](const auto& a) { return std::any_of(std::begin(a), std::end(a), [](bool b) { return b; }); };
            if (any(g_lx.keyPressed) || any(g_lx.mousePressed)) break;
        }
        XNextEvent(g_lx.dpy, &ev);
        handle(ev);
    }
    if (!g_lx.locked && g_lx.ownCaption && !g_lx.mouseDown[0]) {
        static const int shape[8] = { 5, 2, 6, 1, 5, 2, 6, 1 };
        const int e = edge_at(g_lx.mouseX, g_lx.mouseY), keep = g_lx.cursor;
        if (e >= 0) g_lx.cursor = shape[e];
        show_cursor();
        g_lx.cursor = keep;
    } else show_cursor();
    return !g_lx.closed;
}

/* ---- dialogs ------------------------------------------------------------- */

inline bool have_program(const char* name) {
    const char* path = std::getenv("PATH");
    std::string dirs = path ? path : "/usr/bin:/bin";
    for (size_t at = 0; at <= dirs.size();) {
        size_t e = dirs.find(':', at);
        if (e == std::string::npos) e = dirs.size();
        if (e > at && access((dirs.substr(at, e - at) + "/" + name).c_str(), X_OK) == 0) return true;
        at = e + 1;
    }
    return false;
}

/* Runs a program without a shell and returns what it printed. The window
   stays alive meanwhile, but does not react: the dialog comes first. */
inline std::string run_dialog(const std::vector<std::string>& args) {
    int fd[2];
    if (pipe(fd) != 0) return "";
    pid_t pid = fork();
    if (pid < 0) { close(fd[0]); close(fd[1]); return ""; }
    if (pid == 0) {
        dup2(fd[1], 1);
        close(fd[0]);
        close(fd[1]);
        if (!freopen("/dev/null", "w", stderr)) _exit(127);
        std::vector<char*> av;
        for (const std::string& a : args) av.push_back(const_cast<char*>(a.c_str()));
        av.push_back(nullptr);
        execvp(av[0], av.data());
        _exit(127);
    }
    close(fd[1]);
    std::string out;
    char buf[1024];
    for (;;) {
        pollfd p[2] = { { fd[0], POLLIN, 0 }, { g_lx.dpy ? ConnectionNumber(g_lx.dpy) : -1, POLLIN, 0 } };
        ::poll(p, 2, 50);
        while (g_lx.dpy && XPending(g_lx.dpy) > 0) {
            XEvent ev{};
            XNextEvent(g_lx.dpy, &ev);
            if (ev.type == ButtonPress || ev.type == KeyPress) continue;
            if (ev.type == Expose) {
                buffer_put(g_lx.back, 0, 0, std::min(g_lx.back.w, g_lx.width), std::min(g_lx.back.h, g_lx.height));
                XFlush(g_lx.dpy);
            }
            handle(ev);
        }
        if (p[0].revents) {
            ssize_t n = read(fd[0], buf, sizeof buf);
            if (n <= 0) break;
            out.append(buf, (size_t)n);
        }
    }
    close(fd[0]);
    waitpid(pid, nullptr, 0);
    release_all();
    g_lx.closed = false;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

/* filter: "Label|*.png;*.jpg|All files|*.*" */
inline std::string pick_path(const char* title, const char* filter, const char* start, bool folder, bool& none) {
    none = false;
    std::string dir = start ? start : "";
    struct stat st;
    while (!dir.empty() && (stat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))) {
        size_t cut = dir.find_last_of('/');
        dir = cut == std::string::npos ? "" : dir.substr(0, cut);
    }
    if (dir.empty()) { const char* home = std::getenv("HOME"); dir = home ? home : "/"; }
    const std::string name = title && *title ? title : folder ? "Choose a folder" : "Open";
    std::vector<std::string> parts;
    for (const char* p = filter ? filter : ""; *p;) {
        const char* e = std::strchr(p, '|');
        parts.emplace_back(p, e ? (size_t)(e - p) : std::strlen(p));
        if (!e) break;
        p = e + 1;
    }
    auto pats = [](std::string s) {
        for (char& c : s) if (c == ';') c = ' ';
        return s == "*.*" ? std::string("*") : s;
    };
    for (const char* prog : { "zenity", "qarma", "yad" }) {
        if (!have_program(prog)) continue;
        std::vector<std::string> a = { prog, prog[0] == 'y' ? "--file" : "--file-selection", "--title=" + name, "--filename=" + dir + "/" };
        if (folder) a.push_back("--directory");
        else for (size_t i = 0; i + 1 < parts.size(); i += 2) a.push_back("--file-filter=" + parts[i] + " | " + pats(parts[i + 1]));
        return run_dialog(a);
    }
    if (have_program("kdialog")) {
        std::vector<std::string> a = { "kdialog", "--title", name, folder ? "--getexistingdirectory" : "--getopenfilename", dir };
        std::string f;
        if (!folder) for (size_t i = 0; i + 1 < parts.size(); i += 2) f += (f.empty() ? "" : "\n") + pats(parts[i + 1]) + "|" + parts[i];
        if (!f.empty()) a.push_back(f);
        return run_dialog(a);
    }
    none = true;
    return "";
}

} // namespace eyescire_linux

// X11's macros collide with C++ and Jolt names
#undef None
#undef Convex
#undef Status
#undef Success
#undef Always
#undef Bool
#undef True
#undef False

#endif // __linux__
