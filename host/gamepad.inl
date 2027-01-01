// =============================================================================
// Gamepads: up to 4, read once per frame in engine_pump().
//
// Windows reads XInput (loaded at run time, so a PC without it still starts).
// Linux reads the joystick devices /dev/input/js0..3.
//
// Buttons: 0 A, 1 B, 2 X, 3 Y, 4 left bumper, 5 right bumper, 6 Back/View,
// 7 Start/Menu, 8 left stick press, 9 right stick press, 10 d-pad up,
// 11 d-pad down, 12 d-pad left, 13 d-pad right.
// Axes (-1..1): 0 left stick x, 1 left stick y, 2 right stick x, 3 right
// stick y, 4 left trigger (0..1), 5 right trigger (0..1). Stick y is down
// positive, like the screen. A small dead zone reads as 0.
// =============================================================================

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#ifndef __EMSCRIPTEN__
#include <linux/joystick.h>
#endif
#endif

namespace {

static const int kPadMax = 4;
static const int kPadButtons = 14;

struct PadState {
    bool on = false;
    uint32_t down = 0, prev = 0;
    float ax[6] = { 0, 0, 0, 0, 0, 0 };
#ifndef _WIN32
    int fd = -1;
    float raw[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    uint32_t rawBtn = 0;
#endif
};
static PadState g_pads[kPadMax];
static int g_padNavDir = -1;        /* -1 none, 0 up, 1 down, 2 left, 3 right (with repeat) */
static int g_padNavHeld = -1;
static float g_padNavWait = 0.f;

static float pad_dead(float v, float dz) {
    if (v > -dz && v < dz) return 0.f;
    float s = v < 0 ? -1.f : 1.f;
    float m = (std::fabs(v) - dz) / (1.f - dz);
    return s * std::min(1.f, m);
}

#ifdef _WIN32
struct XPadGamepad { WORD wButtons; BYTE bLeftTrigger, bRightTrigger; SHORT sThumbLX, sThumbLY, sThumbRX, sThumbRY; };
struct XPadState { DWORD dwPacketNumber; XPadGamepad Gamepad; };
typedef DWORD (WINAPI *XInputGetStateFn)(DWORD, XPadState*);
static XInputGetStateFn g_xinputGet = nullptr;
static bool g_xinputTried = false;
static double g_padRetry[kPadMax] = { 0, 0, 0, 0 };   /* an empty port is asked again after a while */
static double g_padClock = 0;

static void pad_poll_platform() {
    if (!g_xinputTried) {
        g_xinputTried = true;
        const char* dlls[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
        for (const char* d : dlls) {
            HMODULE h = LoadLibraryA(d);
            if (h) { g_xinputGet = (XInputGetStateFn)(void*)GetProcAddress(h, "XInputGetState"); if (g_xinputGet) break; }
        }
    }
    if (!g_xinputGet) return;
    g_padClock += std::clamp((double)g.dtSeconds, 0.0, 0.1);
    for (int i = 0; i < kPadMax; ++i) {
        PadState& p = g_pads[i];
        /* asking an empty port is slow: only every 2 s */
        if (!p.on && g_padClock < g_padRetry[i]) continue;
        XPadState st{};
        if (g_xinputGet((DWORD)i, &st) != 0) {
            p.on = false; p.down = 0;
            for (float& a : p.ax) a = 0;
            g_padRetry[i] = g_padClock + 2.0;
            continue;
        }
        p.on = true;
        const WORD w = st.Gamepad.wButtons;
        uint32_t b = 0;
        if (w & 0x1000) b |= 1u << 0;   /* A */
        if (w & 0x2000) b |= 1u << 1;   /* B */
        if (w & 0x4000) b |= 1u << 2;   /* X */
        if (w & 0x8000) b |= 1u << 3;   /* Y */
        if (w & 0x0100) b |= 1u << 4;   /* LB */
        if (w & 0x0200) b |= 1u << 5;   /* RB */
        if (w & 0x0020) b |= 1u << 6;   /* Back */
        if (w & 0x0010) b |= 1u << 7;   /* Start */
        if (w & 0x0040) b |= 1u << 8;   /* LS */
        if (w & 0x0080) b |= 1u << 9;   /* RS */
        if (w & 0x0001) b |= 1u << 10;  /* up */
        if (w & 0x0002) b |= 1u << 11;  /* down */
        if (w & 0x0004) b |= 1u << 12;  /* left */
        if (w & 0x0008) b |= 1u << 13;  /* right */
        p.down = b;
        p.ax[0] = pad_dead(st.Gamepad.sThumbLX / 32767.f, 0.24f);
        p.ax[1] = pad_dead(-st.Gamepad.sThumbLY / 32767.f, 0.24f);
        p.ax[2] = pad_dead(st.Gamepad.sThumbRX / 32767.f, 0.26f);
        p.ax[3] = pad_dead(-st.Gamepad.sThumbRY / 32767.f, 0.26f);
        p.ax[4] = pad_dead(st.Gamepad.bLeftTrigger / 255.f, 0.12f);
        p.ax[5] = pad_dead(st.Gamepad.bRightTrigger / 255.f, 0.12f);
    }
}
static void pad_shutdown() {}
#elif defined(__EMSCRIPTEN__)
static void pad_poll_platform() {
    const bool any = emscripten_sample_gamepad_data() == EMSCRIPTEN_RESULT_SUCCESS;
    for (int i = 0; i < kPadMax; ++i) {
        PadState& p = g_pads[i];
        EmscriptenGamepadEvent e{};
        p.on = any && emscripten_get_gamepad_status(i, &e) == EMSCRIPTEN_RESULT_SUCCESS && e.connected;
        p.down = 0;
        for (float& a : p.ax) a = 0;
        if (!p.on) continue;
        /* the browsers' standard layout: A B X Y LB RB LT RT Back Start LS RS
           up down left right */
        static const int map[16] = { 0, 1, 2, 3, 4, 5, -1, -1, 6, 7, 8, 9, 10, 11, 12, 13 };
        for (int k = 0; k < 16 && k < e.numButtons; ++k) if (map[k] >= 0 && e.digitalButton[k]) p.down |= 1u << map[k];
        for (int k = 0; k < 4 && k < e.numAxes; ++k) p.ax[k] = pad_dead((float)e.axis[k], k < 2 ? 0.24f : 0.26f);
        if (e.numButtons > 7) { p.ax[4] = pad_dead((float)e.analogButton[6], 0.12f); p.ax[5] = pad_dead((float)e.analogButton[7], 0.12f); }
    }
}
static void pad_shutdown() {}
#else
static double g_padRetry = 0, g_padClock = 0;

static void pad_poll_platform() {
    g_padClock += std::clamp((double)g.dtSeconds, 0.0, 0.1);
    for (int i = 0; i < kPadMax; ++i) {
        PadState& p = g_pads[i];
        if (p.fd < 0) {
            if (g_padClock < g_padRetry) continue;
            char path[32];
            std::snprintf(path, sizeof(path), "/dev/input/js%d", i);
            p.fd = open(path, O_RDONLY | O_NONBLOCK);
            if (p.fd < 0) { p.on = false; continue; }
            p.on = true;
            p.rawBtn = 0;
            for (float& r : p.raw) r = 0;
        }
        js_event ev;
        for (;;) {
            ssize_t n = read(p.fd, &ev, sizeof(ev));
            if (n != (ssize_t)sizeof(ev)) {
                if (n < 0 && errno != EAGAIN) { close(p.fd); p.fd = -1; p.on = false; p.down = 0; for (float& a : p.ax) a = 0; }
                break;
            }
            int t = ev.type & ~JS_EVENT_INIT;
            if (t == JS_EVENT_BUTTON && ev.number < 32) {
                if (ev.value) p.rawBtn |= 1u << ev.number; else p.rawBtn &= ~(1u << ev.number);
            } else if (t == JS_EVENT_AXIS && ev.number < 8) {
                p.raw[ev.number] = ev.value / 32767.f;
            }
        }
        if (p.fd < 0) continue;
        /* the common layout (xpad and most pads): buttons A B X Y LB RB Back
           Start Guide LS RS; axes LX LY LT RX RY RT, d-pad on axes 6 and 7 */
        uint32_t r = p.rawBtn, b = 0;
        static const int map[11] = { 0, 1, 2, 3, 4, 5, 6, 7, -1, 8, 9 };
        for (int k = 0; k < 11; ++k) if (map[k] >= 0 && (r & (1u << k))) b |= 1u << map[k];
        if (p.raw[7] < -0.5f) b |= 1u << 10;
        if (p.raw[7] > 0.5f) b |= 1u << 11;
        if (p.raw[6] < -0.5f) b |= 1u << 12;
        if (p.raw[6] > 0.5f) b |= 1u << 13;
        p.down = b;
        p.ax[0] = pad_dead(p.raw[0], 0.24f);
        p.ax[1] = pad_dead(p.raw[1], 0.24f);
        p.ax[2] = pad_dead(p.raw[3], 0.26f);
        p.ax[3] = pad_dead(p.raw[4], 0.26f);
        p.ax[4] = pad_dead((p.raw[2] + 1.f) * 0.5f, 0.12f);
        p.ax[5] = pad_dead((p.raw[5] + 1.f) * 0.5f, 0.12f);
    }
    bool any = false;
    for (int i = 0; i < kPadMax; ++i) any = any || g_pads[i].fd >= 0;
    if (!any && g_padClock >= g_padRetry) g_padRetry = g_padClock + 2.0;
}
static void pad_shutdown() {
    for (PadState& p : g_pads) if (p.fd >= 0) { close(p.fd); p.fd = -1; }
}
#endif

/* Which way any pad points this frame, for moving UI focus: the d-pad or
   the left stick, once when pushed, then repeating while held. */
static void pad_nav_tick() {
    int dir = -1;
    for (const PadState& p : g_pads) {
        if (!p.on) continue;
        if (p.down & (1u << 10)) dir = 0;
        else if (p.down & (1u << 11)) dir = 1;
        else if (p.down & (1u << 12)) dir = 2;
        else if (p.down & (1u << 13)) dir = 3;
        else if (std::fabs(p.ax[1]) > 0.55f && std::fabs(p.ax[1]) >= std::fabs(p.ax[0])) dir = p.ax[1] < 0 ? 0 : 1;
        else if (std::fabs(p.ax[0]) > 0.55f) dir = p.ax[0] < 0 ? 2 : 3;
        if (dir >= 0) break;
    }
    g_padNavDir = -1;
    float dt = (float)std::clamp((double)g.dtSeconds, 0.0, 0.1);
    if (dir < 0) { g_padNavHeld = -1; return; }
    if (dir != g_padNavHeld) {
        g_padNavHeld = dir;
        g_padNavDir = dir;
        g_padNavWait = 0.42f;
        return;
    }
    g_padNavWait -= dt;
    if (g_padNavWait <= 0.f) {
        g_padNavDir = dir;
        g_padNavWait = 0.12f;
    }
}

static void pad_poll() {
    for (PadState& p : g_pads) p.prev = p.down;
    pad_poll_platform();
    pad_nav_tick();
}

static bool pad_ok(int i) { return i >= 0 && i < kPadMax && g_pads[i].on; }

}  // namespace

/* pad -1 = any pad, or the one of the player the running script belongs to
   (host/players.inl; -2 when they have none) */
static int pad_mine(int i) {
    if (i >= 0) return i;
    const int s = input_scope();
    return s == -1 ? -1 : (s >= 4 ? s - 4 : -2);
}
extern "C" int engine_pad_connected(int i) {
    i = pad_mine(i);
    for (int k = 0; k < kPadMax; ++k) if ((i == -1 || i == k) && pad_ok(k)) return 1;
    return 0;
}
extern "C" int engine_pad_down(int i, int b) {
    if (b < 0 || b >= kPadButtons) return 0;
    i = pad_mine(i);
    for (int k = 0; k < kPadMax; ++k)
        if ((i == -1 || i == k) && pad_ok(k) && (g_pads[k].down & (1u << b))) return 1;
    return 0;
}
extern "C" int engine_pad_pressed(int i, int b) {
    if (b < 0 || b >= kPadButtons) return 0;
    i = pad_mine(i);
    for (int k = 0; k < kPadMax; ++k)
        if ((i == -1 || i == k) && pad_ok(k) && (g_pads[k].down & ~g_pads[k].prev & (1u << b))) return 1;
    return 0;
}
extern "C" int engine_pad_released(int i, int b) {
    if (b < 0 || b >= kPadButtons) return 0;
    i = pad_mine(i);
    for (int k = 0; k < kPadMax; ++k)
        if ((i == -1 || i == k) && pad_ok(k) && (~g_pads[k].down & g_pads[k].prev & (1u << b))) return 1;
    return 0;
}
/* pad -1 = the first connected pad */
extern "C" float engine_pad_axis(int i, int a) {
    if (a < 0 || a >= 6) return 0.f;
    i = pad_mine(i);
    if (i == -1) { for (int k = 0; k < kPadMax; ++k) if (pad_ok(k)) { i = k; break; } }
    return pad_ok(i) ? g_pads[i].ax[a] : 0.f;
}
/* -1 none, 0 up, 1 down, 2 left, 3 right: pressed this frame or repeating */
extern "C" int engine_pad_nav_dir() { return g_padNavDir; }
