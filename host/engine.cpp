// =============================================================================
// Eyescire Engine - implementation (Win32 + GDI). Compiled into engine.dll.
// See engine.h for the public C ABI consumed by editor.exe and script DLLs.
// =============================================================================

#ifndef EYESCIRE_BUILDING
#define EYESCIRE_BUILDING
#endif
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mmsystem.h>
#include <commdlg.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <dwmapi.h>
#else
#include "win32_compat_linux.h"
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "engine.h"

#include <box2d/box2d.h>

/* Jolt headers live in physics_jolt.inl (included with the physics section).
   Predeclare the invalid body id sentinel used on Entity. */
#ifndef EYESCIRE_JOLT_INVALID_BODY
#define EYESCIRE_JOLT_INVALID_BODY 0xffffffffu
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <deque>
#include <iterator>
#include <unordered_map>
#include <unordered_set>
#include <fstream>
#include <sstream>
#include <system_error>
#include <iomanip>
#include <filesystem>
#include <cstdlib>
#include <chrono>
#include <thread>
#include <queue>
#include <map>
#include <set>
#include <functional>
#include <array>
#include <ctime>
#include <future>
#include <atomic>
#include <memory>
/* stb_image: worker-thread picture decode (GDI+ holds one global lock, so
   decoding with it off the main thread stalls the editor's own drawing). */
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_PSD
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#endif
#include "../third_party/stb/stb_image.h"
#include "../third_party/ufbx/ufbx.h"
#define CGLTF_IMPLEMENTATION
#include "../third_party/cgltf/cgltf.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#include <mutex>
#include <random>
#include <condition_variable>
#include "jobs.h"

static void text_cache_clear();   /* labels kept as pixels, below */

namespace fs = std::filesystem;

/* A path a script or a project from Windows wrote with backslashes, usable
   here. OS_PATH(name) replaces the argument called name. */
#ifdef _WIN32
#define OS_PATH(p)
#else
static const char* os_path(const char* p, std::string& keep) {
    if (!p || !std::strchr(p, '\\')) return p;
    keep = p;
    for (char& c : keep) if (c == '\\') c = '/';
    return keep.c_str();
}
#define OS_PATH(p) std::string p##_keep; p = os_path(p, p##_keep)
#endif

static int  g_rawDx = 0, g_rawDy = 0;
static bool g_rawMouse = false;

/* OS file drops (Explorer -> window). Paths are UTF-8; coords are buffer space. */
static std::vector<std::string> g_dropPaths;
static int g_dropX = 0;
static int g_dropY = 0;
static std::string g_dropTmp;

#ifdef _WIN32
static void raw_mouse_enable(HWND hwnd, bool on) {
    RAWINPUTDEVICE rid{};
    rid.usUsagePage = 0x01;
    rid.usUsage = 0x02;
    rid.dwFlags = on ? 0 : RIDEV_REMOVE;
    rid.hwndTarget = on ? hwnd : nullptr;
    if (RegisterRawInputDevices(&rid, 1, sizeof(rid))) g_rawMouse = on;
    else if (!on) g_rawMouse = false;
}

static void raw_mouse_msg(LPARAM lp) {
    UINT size = 0;
    if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0) return;
    if (size == 0 || size > 256) return;
    BYTE buf[256];
    if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) != size) return;
    RAWINPUT* raw = (RAWINPUT*)buf;
    if (raw->header.dwType != RIM_TYPEMOUSE) return;
    if (raw->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) return;
    g_rawDx += raw->data.mouse.lLastX;
    g_rawDy += raw->data.mouse.lLastY;
}
#else
static void raw_mouse_enable(HWND, bool on) { g_rawMouse = on; }
static void raw_mouse_msg(LPARAM) {}
#endif

static void raw_mouse_take(int& dx, int& dy) {
    dx = g_rawDx;
    dy = g_rawDy;
    g_rawDx = g_rawDy = 0;
}

namespace {

constexpr const char* kClassName = "EyescireEngineWindow";
constexpr int         kEntityMax  = 1024;
constexpr int         kLogCap     = 512;
constexpr int         kTypedCap   = 64;

#ifdef _WIN32
struct Image {
    Gdiplus::Bitmap* bmp = nullptr;   /* loaded via GDI+ so we get PNG/JPG + alpha */
    HBITMAP          hbmp = nullptr;  /* DIB copy for fast BitBlt scrolling */
    HDC              hdc  = nullptr;
    HGDIOBJ          old  = nullptr;
    /* 1bpp companion, bit set where the source is transparent, so a cut-out
       sprite can be blitted with the classic AND-mask/OR-colour pair.
       StretchBlt has no per-pixel alpha, and GetHBITMAP leaves transparent
       pixels black, so without this every rounded tile corner pastes a black
       notch over the sky. */
    HBITMAP          hmask   = nullptr;
    HDC              maskDC  = nullptr;
    HGDIOBJ          maskOld = nullptr;
    int              maskTried = 0;   /* mask build attempted (0 or 1) */
    int              hasAlpha  = 0;   /* source has transparent pixels */
    int w = 0;
    int h = 0;
};

static void image_release_dib(Image& img) {
    if (img.hdc) {
        if (img.old) SelectObject(img.hdc, img.old);
        DeleteDC(img.hdc);
        img.hdc = nullptr;
        img.old = nullptr;
    }
    if (img.hbmp) {
        DeleteObject(img.hbmp);
        img.hbmp = nullptr;
    }
    if (img.maskDC) {
        if (img.maskOld) SelectObject(img.maskDC, img.maskOld);
        DeleteDC(img.maskDC);
        img.maskDC = nullptr;
        img.maskOld = nullptr;
    }
    if (img.hmask) {
        DeleteObject(img.hmask);
        img.hmask = nullptr;
    }
    img.maskTried = 0;
    img.hasAlpha = 0;
}

static void image_ensure_dib(Image& img) {
    if (img.hdc && img.hbmp) return;
    if (!img.bmp) return;
    if (img.bmp->GetHBITMAP(Gdiplus::Color(0, 0, 0, 0), &img.hbmp) != Gdiplus::Ok) return;
    HDC screen = GetDC(nullptr);
    if (!screen) return;
    img.hdc = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    if (!img.hdc) return;
    img.old = SelectObject(img.hdc, img.hbmp);
}

/* Build the transparency mask, once per image. Images with no transparent
   pixels get no mask and keep the cheaper single SRCCOPY path. */
static void image_ensure_mask(Image& img) {
    if (img.maskTried) return;
    img.maskTried = 1;
    if (!img.bmp) return;
    int w = (int)img.bmp->GetWidth();
    int h = (int)img.bmp->GetHeight();
    if (w <= 0 || h <= 0) return;

    Gdiplus::Rect rc(0, 0, w, h);
    Gdiplus::BitmapData bd;
    if (img.bmp->LockBits(&rc, Gdiplus::ImageLockModeRead,
                          PixelFormat32bppARGB, &bd) != Gdiplus::Ok) return;

    /* CreateBitmap wants 1bpp rows padded out to a WORD, MSB leftmost. */
    int rowBytes = ((w + 15) / 16) * 2;
    std::vector<uint8_t> bits((size_t)rowBytes * (size_t)h, 0);
    int transparent = 0;
    for (int y = 0; y < h; ++y) {
        const uint8_t* src = (const uint8_t*)bd.Scan0 + (ptrdiff_t)y * bd.Stride;
        uint8_t* dst = &bits[(size_t)y * (size_t)rowBytes];
        for (int x = 0; x < w; ++x) {
            if (src[x * 4 + 3] >= 128) continue;   /* opaque: leave the bit clear */
            dst[x >> 3] |= (uint8_t)(0x80 >> (x & 7));
            ++transparent;
        }
    }
    img.bmp->UnlockBits(&bd);
    if (transparent == 0) return;

    img.hmask = CreateBitmap(w, h, 1, 1, bits.data());
    if (!img.hmask) return;
    HDC screen = GetDC(nullptr);
    if (!screen) { DeleteObject(img.hmask); img.hmask = nullptr; return; }
    img.maskDC = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    if (!img.maskDC) { DeleteObject(img.hmask); img.hmask = nullptr; return; }
    img.maskOld = SelectObject(img.maskDC, img.hmask);
    img.hasAlpha = 1;
}
#else
struct Image {
    cairo_surface_t* bmp = nullptr;
    HBITMAP          hbmp = nullptr;
    HDC              hdc  = nullptr;
    HGDIOBJ          old  = nullptr;
    HBITMAP          hmask   = nullptr;
    HDC              maskDC  = nullptr;
    HGDIOBJ          maskOld = nullptr;
    int              maskTried = 0;
    int              hasAlpha  = 1;
    int w = 0;
    int h = 0;
};
static void image_release_dib(Image&) {}
static void image_ensure_dib(Image&) {}
static void image_ensure_mask(Image&) {}
#endif


/* Built-in surfaces (kSurfaceNames, below): none plus twelve. */
constexpr int kSurfaceCount = 13;

struct Entity {
    bool        active     = false;
    bool        selected   = false;
    int         id         = 0;
    int         parentSlot = -1;   /* -1 = root of hierarchy */
    bool        hierExpanded = true; /* editor: when false, children hidden in hierarchy */
    int         x          = 0;
    int         y          = 0;
    int         w          = 0;
    int         h          = 0;
    int         rotDeg     = 0;    /* roll around Z, degrees. 0..359 */
    int         rotX       = 0;    /* pitch around X, degrees. Scene fields 55 and 56. */
    int         rotY       = 0;    /* yaw around Y, degrees */
    float       lookYaw    = 0.f;  /* sub-degree look, used while lookFine */
    float       lookPitch  = 0.f;
    bool        lookFine   = false;
    bool        isCamera   = false; /* main scene camera (editor play mode) */
    /* 3D (scene v7): x/y stay the 2D/physics plane; z is how far into the
     * screen the entity starts, depth how far it extends (0 = kind default).
     * model is a .obj or .fbx path for kind "model". */
    int         z          = 0;
    int         depth      = 0;
    std::string model;
    /* Optional PBR maps for high-quality 3D (Filament / GL 3.3). Relative
       asset paths. Empty keeps the model's MTL/sidecar maps (or none).
       Scene fields 68..73 after aa. */
    std::string texAlbedo;
    std::string texNormal;
    std::string texRough;
    std::string texMetal;
    std::string texHeight;
    std::string texAO;
    /* Scalar PBR (0..100). Used when the matching map is empty. Bump scales normals. */
    int         matRough   = 55;
    int         matMetal   = 0;
    int         matBump    = 100;
    int         matTile    = 4;
    /* Built-in surface (Filament): 0 none, else one of kSurfaceNames, whose
       color, bumps, shine, AO and height the engine generates. Depth is the
       parallax depth of any height map (0..100), wear the dirt, chips and
       variation of a built-in surface, tint how much the object's color
       recolors it (0 natural colors). Scene fields 179..182. */
    int         matSurface = 0;
    int         matDepth   = 50;
    int         matWear    = 30;
    int         matTint    = 0;
    /* Glass (Filament): see-through, bends what is behind it, reflects at
       low angles; the object's color tints it. glassFrost 0..100 clear to
       frosted, glassBend 0..100 how much it bends what is seen through it,
       glassTint 0..100 how strongly the color tints. glassBreak 1 lets a
       cube of glass crack and shatter (physics hits, scripts, MCP):
       glassStrength 0..100 how hard a hit it takes, glassShards 0..100 how
       many pieces, glassStay seconds the shards stay (2..120, 120 =
       forever). Scene fields 183..190. The rest is Play-only state: broken,
       damage 0..1, the cracks (pane-local px: x, y, size, seed) and a
       count that changes with them. */
    int         glass      = 0;
    int         glassFrost = 0;
    int         glassBend  = 40;
    int         glassTint  = 30;
    int         glassBreak = 0;
    int         glassStrength = 50;
    int         glassShards = 50;
    int         glassStay  = 12;
    bool        glassBroken = false;
    float       glassDamage = 0.f;
    std::vector<float> glassCracks;
    int         glassRev   = 0;
    /* Emission (Filament). Glow color 0..255 and strength in hundredths
       (0 = off, 100 = 1x, max 1000 = 10x). emisLight adds a matching point
       light at the center. texEmissive marks which parts glow; it is
       multiplied by the glow color. Scene fields 95..100. */
    int         emisR      = 255;
    int         emisG      = 255;
    int         emisB      = 255;
    int         emisStr    = 0;
    int         emisLight  = 0;
    std::string texEmissive;
    /* Water (kind "water", Filament). The color is the water's color. All
       0..100: clarity (murky to clear), wave strength, wave speed and flow
       speed; flow direction in degrees, 0 = +x, 90 = into the scene (-z
       in the editor). Scene fields 101..105. */
    int         waterClarity = 55;
    int         waterWave    = 30;
    int         waterSpeed   = 40;
    int         waterFlowDir = 0;
    int         waterFlow    = 0;
    /* Looking into the water: the deep color it fades to (0..255), how far
       you can see through it in meters (1..100), the strength of the light
       patterns on the bottom (caustics) and of the bend through the surface
       (0..100). Scene fields 163..168. */
    int         waterDeepR   = 8;
    int         waterDeepG   = 46;
    int         waterDeepB   = 62;
    int         waterVis     = 20;
    int         waterCaustic = 60;
    int         waterBend    = 50;
    /* Foam: amount (0..100), how far from the shore it reaches (0..100 =
       0..2 m) and whether the shore above the water looks wet (0/1).
       Scene fields 169..171. */
    int         waterFoam    = 50;
    int         waterFoamW   = 30;
    int         waterWet     = 1;
    /* Ocean waves: off keeps the gentle pond swells; on, sharp peaked sea
       swells blowing toward waterWind (degrees, the same way round as the
       flow direction), their length set by waterSize (0..100 = about 4 m to
       120 m between crests); Waves sets how high and steep. They fade into
       the distance and calm in the shallows. Scene fields 172..174. */
    int         waterOcean   = 0;
    int         waterWind    = 90;
    int         waterSize    = 40;
    /* Splashes (spray and foam where things hit the water) and ripples
       (rings from hits, wakes and rain), 0..100 each. Scene fields 177..178. */
    int         waterSplash  = 60;
    int         waterRipple  = 60;
    /* Clear water (0/1): while on, the water draws as clear as it goes
       (full clarity, 100 m visibility, a light deep color) without changing
       the sliders, so turning it off brings their look back. Scene field 191. */
    int         waterClearOn = 0;
    /* Navigation (host/nav.inl). A Nav Area (kind "nav_area") bakes where
       agents can walk inside its box: navCell grid size, navRadius how far
       to keep from walls, navHeight the headroom needed, navStep the
       highest step (all cm), navSlope the steepest slope (degrees), navShow
       draws the walkable area in the editor, navLive rebakes while playing.
       Any object can be an agent (navAgent): navSpeed cm/s, navTurn deg/s,
       navStop how near counts as there (cm), navAvoid steers round others,
       navFace turns to where it walks; a route of waypoint names
       (navRoute) walked as a loop, back and forth or once (navRouteMode
       0..2), waiting navWait ms at each; navAuto starts following navFollow
       or else the route when Play starts. Scene fields 192..209. */
    int         navCell      = 25;
    int         navRadius    = 35;
    int         navHeight    = 180;
    int         navStep      = 40;
    int         navSlope     = 45;
    int         navShow      = 1;
    int         navLive      = 0;
    int         navAgent     = 0;
    int         navSpeed     = 350;
    int         navTurn      = 540;
    int         navStop      = 40;
    int         navAvoid     = 1;
    int         navFace      = 1;
    int         navRouteMode = 0;
    int         navWait      = 0;
    int         navAuto      = 1;
    std::string navRoute;
    std::string navFollow;
    /* Senses (senses.inl): sight and hearing for an object while playing.
       senseView is the view cone (degrees), senseRange how far it sees
       (cm), senseHear how well it hears (% of normal), senseReact what it
       does by itself (0 nothing / events only, 1 chase, 2 flee),
       senseNotice how long a target must be in view before it is sure
       (ms), senseSearch how long it looks for a lost target (s).
       senseWatch: names (comma separated) of what it watches for; a name
       also matches names that start with it. Scene fields 210..217. */
    int         senseOn      = 0;
    int         senseView    = 110;
    int         senseRange   = 1500;
    int         senseHear    = 100;
    int         senseReact   = 0;
    int         senseNotice  = 500;
    int         senseSearch  = 6;
    std::string senseWatch   = "Player";
    /* Game UI layout (ui_layout.inl). uiAnchorX 0 left / 1 center / 2 right
       / 3 stretch, uiAnchorY 0 top / 1 middle / 2 bottom / 3 stretch, -1 =
       worked out from where it sits. On a panel: uiLayout 0 none / 1 row /
       2 column / 3 grid, uiGap, uiPad (canvas px), uiLayAlign 0 start /
       1 center / 2 end, uiCols (grid), uiFill (children stretch across),
       uiScroll (clips and scrolls its children). Scene fields 218..226.
       uiScrollX/Y: how far it is scrolled, not saved. */
    int         uiAnchorX    = -1;
    int         uiAnchorY    = -1;
    int         uiLayout     = 0;
    int         uiGap        = 8;
    int         uiPad        = 8;
    int         uiLayAlign   = 0;
    int         uiCols       = 3;
    int         uiFill       = 0;
    int         uiScroll     = 0;
    float       uiScrollX    = 0.f;
    float       uiScrollY    = 0.f;
    /* Game UI looks (host/ui_style.inl). uiNine: draw the picture cut in
       nine, corners uiNineL/R/T/B picture px. uiGradDir -1 theme, 0 none,
       1 down, 2 across, 3 diagonal to uiGrad2 (-1 auto). Text outline px /
       color, text effect (0 none, 1 shadow, 2 glow) color / size, box glow
       px / color: -1 = from the theme. uiOwnFill: the element's color wins
       over its theme's. uiTheme: theme name ("" parent's, "-" none);
       uiFont: font file ("" theme's, "-" built-in). Scene fields 227..243. */
    int         uiNine       = 0;
    int         uiNineL      = 0;
    int         uiNineR      = 0;
    int         uiNineT      = 0;
    int         uiNineB      = 0;
    int         uiGradDir    = -1;
    int         uiGrad2      = -1;
    int         uiTxtOutline = -1;
    int         uiTxtOutlineC = -1;
    int         uiTxtFx      = -1;
    int         uiTxtFxC     = -1;
    int         uiTxtFxSize  = -1;
    int         uiGlow       = -1;
    int         uiGlowC      = -1;
    int         uiOwnFill    = 0;
    std::string uiTheme;
    std::string uiFont;
    /* Game UI behavior (host/ui_behave.inl). Show / hide animations:
       uiInFx / uiOutFx 0 none, 1 fade, 2 slide from (to) the left, 3 right,
       4 top, 5 bottom, 6 grow, 7 shrink (uiOutFx -1 = like showing);
       uiInMs / uiOutMs how long (ms); uiInEase / uiOutEase 0 even,
       1 smooth, 2 smooth both ends, 3 overshoot, 4 bounce, 5 speed up;
       uiAnimDist how far a slide moves (canvas px). uiScreen: a panel that is
       a screen (opening one hides the other screens). uiClickAct (buttons):
       0 nothing, 1 open the screen named uiClickArg, 2 back to the previous
       screen, 3 show / hide the element named uiClickArg. uiFirstFocus (a
       screen): the element focused first. uiNavU/D/L/R: where focus moves
       that way ("" = the nearest). Scene fields 244..258. */
    int         uiInFx       = 0;
    int         uiInMs       = 250;
    int         uiInEase     = 1;
    int         uiOutFx      = -1;
    int         uiOutMs      = 200;
    int         uiOutEase    = 5;
    int         uiAnimDist   = 60;
    int         uiScreen     = 0;
    int         uiClickAct   = 0;
    std::string uiClickArg;
    std::string uiFirstFocus;
    std::string uiNavU, uiNavD, uiNavL, uiNavR;
    /* Game UI widgets (host/ui_widgets.inl). uiDialog: a panel that is a
       dialog (dims and blocks what is behind it while shown; Escape closes
       it). uiDisabled: cannot be used, drawn dimmed. uiOptions: dropdown
       choices or tab names, one per line (uiValue is the chosen one).
       uiTooltip: shown on hover / focus. uiImgHover / uiImgPress / uiImgOff:
       button pictures for those states ("" = the normal one). uiIcon: a
       picture beside the caption. Scene fields 259..266. */
    int         uiDialog     = 0;
    int         uiDisabled   = 0;
    std::string uiOptions;
    std::string uiTooltip;
    std::string uiImgHover, uiImgPress, uiImgOff;
    std::string uiIcon;
    /* Inventory slots and radial menus (host/ui_widgets.inl). uiItem: the
       item's id ("" = empty); uiItemImg: its picture; uiItemName: shown on
       hover; uiItemCount: how many; uiStackMax: most in one slot.
       uiRadialKey: the key held to open a radial menu (Windows key code,
       0 = none); uiRadialPad: the gamepad button (-1 = none).
       Scene fields 267..273. */
    int         uiItemCount  = 0;
    int         uiStackMax   = 99;
    int         uiRadialKey  = 0;
    int         uiRadialPad  = -1;
    std::string uiItem, uiItemImg, uiItemName;
    /* Scatter (Filament): grass and rocks on the top of a cube or cylinder.
       0..100 each. scatterMask is kScatterMask^2 pairs (grass, rock) 0..255,
       rows along +z (into the scene); empty means everywhere. scatterRev
       changes whenever the mask does, so the renderer re-reads it; it is
       not saved. Scene fields 106..113. */
    int         scatterOn    = 0;
    int         grassDensity = 60;
    int         grassHeight  = 30;
    int         flowerMix    = 0;
    int         dryMix       = 10;
    int         rockDensity  = 20;
    int         rockSize     = 35;
    std::vector<uint8_t> scatterMask;
    int         scatterRev   = 0;
    /* Light Probe Volume (kind "light_probe_volume"): bounce light inside its
       box. giStrength 0..300 (%), giLive 1 keeps updating while the game
       runs, giDetail 1..3 sets how close the probes are, giShow draws them in
       the editor. Scene fields 114..117. */
    int         giStrength   = 100;
    int         giLive       = 0;
    int         giDetail     = 2;
    int         giShow       = 1;
    /* Tree (kind "tree", Filament): a generated tree, bush or fern that
       fills its box from the ground up. treeSpecies 0 oak, 1 pine, 2 birch,
       3 bush, 4 fern; treeLook 0..3 picks one of four shapes; treeLeaves
       0..100 thins the leaves (100 = full). Scene fields 118..120. */
    int         treeSpecies  = 0;
    int         treeLook     = 0;
    int         treeLeaves   = 100;
    /* Forest on a scatter surface (Filament): trees and bushes or ferns
       grown over the top face. forestTrees and forestBushes are densities
       0..100, forestSize 0..100 (50 = natural), forestKind 0 mixed,
       1 broadleaf, 2 pine, 3 birch. forestMask is like scatterMask with
       pairs (trees, bushes); it changes scatterRev too. Scene fields
       121..125. */
    int         forestTrees  = 0;
    int         forestBushes = 0;
    int         forestSize   = 50;
    int         forestKind   = 0;
    std::vector<uint8_t> forestMask;
    /* Fog Volume (kind "fog_volume", Filament): a box of fog with the
       entity's color. fogDensity 0..100, fogEdge 0..100 how soft its sides
       are. Scene fields 126..127. */
    int         fogDensity   = 40;
    int         fogEdge      = 30;
    /* Canvas font size for labels and UI captions. 0 means unset.
       The rectangle clips the words; it does not scale them. Scene field 78. */
    int         fontPx     = 0;
    /* Glyph origin relative to the box. The box clips; it does not slide the words. */
    int         fontOx     = 0;
    int         fontOy     = 0;
    /* UI look. -1 radius/border/text means the built-in style. */
    int         uiRadius   = -1;
    int         uiBorder   = -1;
    int         uiAlign    = 0;
    int         uiShadow   = 0;
    int         uiText     = -1;
    /* 0 smooth when scaled, 1 nearest so pixel art stays sharp. Scene field 86. */
    int         pixel      = 0;
    /* Sprite animation. Empty animFrames plays the sprite, or every cell when
       columns * rows is more than 1. A list is the whole sequence: a path is
       one picture, #N is a cell of the sprite (0-based, left to right).
       Scene fields 87..91. animTime and animHold are runtime. */
    int         animFps    = 12;
    int         animLoop   = 1;
    int         animCols   = 1;
    int         animRows   = 1;
    std::string animFrames;
    /* Motion of this object, on top of where it sits in the scene.
       Keys are ms,dx,dy,dw,dh,drot,da separated by ';'. Not a picture list. */
    std::string animMotion;
    /* Hover tilt: "degrees,milliseconds". reactNow eases toward it. Not saved. */
    std::string animHover;
    float       reactNow   = 0;
    /* Animations of a model (anim3d.inl). animPlay: what it plays by itself,
       0 nothing, 1 the clip animClip, 2 the state graph. animRate is its
       speed in %. animBone, on a child of a model: the bone that holds it.
       Scene fields 274..277. */
    int         animPlay   = 0;
    std::string animClip;
    int         animRate   = 100;
    std::string animBone;
    double      animTime   = 0;
    int         animHold   = 0;
    int         poseOn     = 0;
    int         poseX = 0, poseY = 0, poseW = 0, poseH = 0, poseRot = 0, poseA = 255;
    int         poseZ = 0, poseD = 0, poseRX = 0, poseRY = 0;
    int         poseSX = 0, poseSY = 0, poseSZ = 0;   /* 3D: where the pose put it */
    /* Keyframes: motionWait 1 = they wait for a script (scene field 278).
       motionOn and motionRate (backward below 0) are runtime. */
    int         motionWait = 0, motionOn = 0;
    float       motionRate = 1.f;
    /* A sound that follows this object. Empty means silent. Loop keeps it
       going. Range is how far away it can still be heard, in scene pixels. */
    std::string sound;
    int         soundLoop  = 0;
    int         soundRange = 800;
    /* Emitter. The picture is sprite, tinted by r/g/b/a. Rate is particles
       per second. Life is milliseconds. Speed and size are scene pixels.
       Spread is degrees around up. HD is the 3D cloud: more particles, softer. */
    int         emitRate   = 20;
    int         emitLife   = 900;
    int         emitSpeed  = 80;
    int         emitSpread = 40;
    int         emitSize   = 28;
    int         emitHD     = 0;
    float       emitAcc    = 0;
    /* Its effect in 3D (fx.inl): layers as text, empty for the plain picture
       spray above; whether it plays by itself; how many particles and how
       large, in percent. */
    std::string fx;
    int         fxAuto     = 1;
    int         fxAmount   = 100;
    int         fxScale    = 100;
    /* host/players.inl */
    int         player     = 0;      /* 1..4: whose it is */
    bool        parked     = false;  /* not active because its player has not joined */
    /* Edge smoothing for this object. -1 follows the project, 0 off, 1 on.
       Scene field 67, after the public values. */
    int         aa         = -1;
    /* Public script values. Saved on this object, so two objects can share a
       script and still differ. Scene field 66. */
    struct PubVal {
        std::string name;
        int         type = 0; /* 0 number, 1 switch, 2 text */
        float       f = 0;
        int         b = 0;
        std::string s;
    };
    std::vector<PubVal> pubs;
    /* lights (scene v8), kinds "light_directional" / "light_point" /
     * "light_spot" / "light_ambient": color is r/g/b, the position is the
     * rect's center at z. Directional and spot lights shine down the screen,
     * turned by rotDeg and swung into the screen by lightTilt. */
    int         lightIntensity = 100;   /* percent */
    int         lightRange     = 400;   /* px, point and spot */
    int         lightAngle     = 45;    /* spot cone, degrees */
    int         lightTilt      = 0;     /* degrees into the screen */
    /* Shadows from this light (Filament). lightShadow -1 auto (the sun casts,
       lamps do not), 0 off, 1 on. lightSoft 0..400 scales how soft the edge
       gets away from the object (100 = natural). Scene fields 128..129. */
    int         lightShadow    = -1;
    int         lightSoft      = 100;
    /* Trail 3D (kind "trail3d", Filament): a ribbon or tube left behind as
       the object moves (put it under a moving parent), or a straight beam.
       The entity color is the color at the head, trailEnd* at the tail.
       trailShape 0 ribbon facing the camera, 1 flat ribbon across the
       object's up axis, 2 round tube. trailBeam 1 draws a beam from the
       object to the entity named trailTarget, or trailLength px along the
       object's +X when there is none. trailLife ms how long a point stays,
       trailWidth px at the head, trailTaper end width as % of that (0..400),
       trailGlow 0..400 brightness that feeds bloom and adds onto what is
       behind, trailLit 1 lit by the scene, trailMinSpeed px/s below which
       no new trail is laid, trailSoft 0..100 how softly ribbon edges fade.
       Scene fields 130..144. trailReset is runtime: a bump clears the
       trail. */
    int         trailShape     = 0;
    int         trailBeam      = 0;
    int         trailLife      = 500;
    int         trailWidth     = 12;
    int         trailTaper     = 0;
    int         trailEndR      = 255;
    int         trailEndG      = 255;
    int         trailEndB      = 255;
    int         trailEndA      = 0;
    int         trailGlow      = 100;
    int         trailLit       = 0;
    int         trailMinSpeed  = 0;
    int         trailSoft      = 50;
    int         trailLength    = 320;
    std::string trailTarget;
    int         trailReset     = 0;
    /* Terrain (kind "terrain"): see host/terrain.inl. terrN x terrN heights
       (0..65535 over the box's height, row j along +z), terrPaint the five
       painted layer weights per point. Generator: terrSeed, terrStyle (0
       hills, 1 mountains, 2 plateaus, 3 valleys, 4 island, 5 flat),
       terrRough, terrScale, terrErode 0..100. Rules: terrRockSlope degrees,
       terrSandLevel / terrSnowLevel % of the height (100 snow = none),
       terrDirt 0..100. terrTex: an image per layer ("" = built in), tiled
       every terrTile meters. terrDetail 0..3 = 65, 129, 257, 513 points.
       Scene fields 145..163. terrRev / terrSplatRev are runtime. */
    int         terrN          = 0;
    std::vector<uint16_t> terrH;
    std::vector<uint8_t>  terrPaint;
    int         terrDetail     = 1;
    int         terrSeed       = 1;
    int         terrStyle      = 0;
    int         terrRough      = 50;
    int         terrScale      = 50;
    int         terrErode      = 30;
    int         terrRockSlope  = 38;
    int         terrSandLevel  = 0;
    int         terrSnowLevel  = 100;
    int         terrDirt       = 30;
    int         terrTile       = 4;
    std::string terrTex[5];
    int         terrRev        = 0;
    int         terrSplatRev   = 0;
    bool        visible    = true;  /* drawn when this and every parent are visible */
    /* Button colors. custom 0 = derived from the base color (darker on hover
       and press, lighter when toggled on). */
    struct BtnTint { int r = 0, g = 0, b = 0, custom = 0; };
    BtnTint     btnHover, btnPress, btnOn, btnOnHover;
    int         btnToggle  = 0;
    int         btnToggled = 0;
    /* Click action. btnScript is a scripts/ path such as "menu.nxa".
       btnFn is a no-argument function in that script. Scene fields 51 and 52. */
    std::string btnScript;
    std::string btnFn;
    int         r          = 220;
    int         g          = 220;
    int         b          = 220;
    int         a          = 255;   /* opacity; 255 is opaque. Scene field index 50. */
    std::string name;
    std::string kind;
    std::string text;
    std::string sprite;
    std::string script;
    int         spriteId   = 0;

    /* ---- physics (Box2D rigidbody component) ---- */
    bool        hasBody       = false;
    int         bodyType      = 1;      /* 0=static, 1=dynamic, 2=kinematic */
    float       density       = 1.0f;
    float       friction      = 0.3f;
    float       restitution   = 0.0f;
    float       gravityScale  = 1.0f;
    bool        fixedRotation = false;
    bool        ccd           = true;   /* Continuous Collision Detection (Jolt LinearCast) */
    /* In water (3D physics): buoyancy 0..200 (0 = ignores water, 100 = floats
       about half under, like wood; Density pulls it down, so dense things
       sink) and water drag 0..100 (how much the water slows it, and how
       gently it sinks). Scene fields 175..176. */
    int         buoyancy      = 100;
    int         waterDrag     = 50;
    /* Soft body (3D scenes, dynamic bodies; softbody.inl): on, softness and
       wobble 0..100. Scene fields 279..281. */
    int         softOn        = 0;
    int         softness      = 50;
    int         softWobble    = 50;
    /* Cloth (kind "cloth", cloth.inl): which edges are held (0 top, 1 top
       corners, 2 left side, 3 all corners, 4 none), how heavy and how stiff
       0..100, how much wind it feels 0..200 %, and how much more cloth than
       width is gathered in folds 0..100 %. Scene fields 282..286. */
    int         clothPin      = 0;
    int         clothWeight   = 50;
    int         clothStiff    = 25;
    int         clothWind     = 100;
    int         clothFolds    = 0;
    /* Its place, look and blueprint go into saved games (save.inl). Scene
       field 287. */
    int         keepSaved     = 0;
    /* Trigger zone (kind "trigger_zone", zones.inl): whose names it watches
       for (empty: anything that moves), the object that hears about it, the
       events it sends when the first comes in and the last is gone, and
       whether it works a single time. Scene fields 288..292. */
    std::string zoneWho, zoneTo, zoneIn = "open", zoneOut = "close";
    int         zoneOnce      = 0;
    /* Look Zone (kind "look_zone", looks.inl; zoneWho says who it goes by):
       its look as text and how long it takes to fade, in tenths of a second.
       Scene fields 298 and 299. */
    std::string look;
    int         lookFade      = 10;
    /* Play only, not saved: how far the centre was below the water last
       step (scene px, -1e9 = no water under it), and time since its last
       wake ring. */
    float       wPrev         = -1e9f;
    float       wWake         = 0.f;
    /* 0 = the rectangle (or circle). 1..5 = a mesh outline; higher follows the
       model more closely. Scene field 53. */
    int         hitbox        = 0;
    /* 0..100. Sliders and progress bars. Scene field 54. */
    int         uiValue       = 0;
    b2Body*     body          = nullptr;  /* runtime only, not serialized (Box2D / 2D) */
    /* Play only: the body one fixed step ago (what is drawn sits between that
       and now; angle in 2D, quaternion in 3D), this frame's force, and the
       push from forces that no step has used yet. In the solver's units. */
    float       physPX = 0.f, physPY = 0.f, physPZ = 0.f, physPA = 0.f;
    float       physPQ[4] = { 0.f, 0.f, 0.f, 1.f };
    float       physFX = 0.f, physFY = 0.f, physFZ = 0.f;
    float       physJX = 0.f, physJY = 0.f, physJZ = 0.f;
    bool        physLive = false;   /* 3D: awake, or not yet drawn where it fell asleep */
    bool        physKin  = false;   /* 3D: navigation moved it, its body still has to follow */
    uint32_t    joltBody      = EYESCIRE_JOLT_INVALID_BODY; /* runtime only (Jolt / 3D) */
};

/* The physics clock, 2D and 3D: steps of exactly 1/60 s, as many as it takes
   to reach the clock. That is none on some frames of a fast display and
   several on a slow PC, so a jump is the same at every frame rate. */
static const double kPhysStep = 1.0 / 60.0;
static double g_physLead  = 0.0;   /* how far the world is ahead of the clock, 0 .. one step */
static float  g_physAlpha = 1.f;   /* where the clock sits between the last two steps */

static int phys_clock(float dt) {
    const double slack = 1e-5;     /* a 60 Hz frame is never exactly 1/60 */
    int steps = 0;
    for (g_physLead -= dt; g_physLead < -slack; g_physLead += kPhysStep) ++steps;
    g_physAlpha = (float)(1.0 - g_physLead / kPhysStep);
    if (g_physAlpha < 0.f) g_physAlpha = 0.f;
    if (g_physAlpha > 1.f) g_physAlpha = 1.f;
    return steps;
}

/* host/nav.inl: navigation fields and the Play hooks. */
static int* nav_field(int s, int which, int* lo, int* hi);
static void nav_step_hook(float dt);
static void nav_begin_hook();
static void nav_end_hook();
/* host/anim3d_api.inl: animations on models. */
static void anim_step_hook(float dt);
static void pose3d_begin_hook(int only, int ms);
static bool pose3d_exact_hook(const Entity& e, float* m16);
static void pose3d_fine_hook(const Entity& e, float fx, float fy, float fz, const float* axes);
static void anim_begin_hook();
static void anim_end_hook();
static int* sense_field(int s, int which, int* lo, int* hi);
static void sense_step_hook(float dt);
static void sense_begin_hook();
static void sense_end_hook();
/* host/ui_layout.inl: anchors and panel layouts of game UI. */
static int* ui_layout_field(int s, int which, int* lo, int* hi);
/* host/ui_style.inl: themes, fonts and text effects of game UI. */
static int* ui_style_field(int s, int which, int* lo, int* hi);
static int* ui_behave_field(int s, int which, int* lo, int* hi);
static std::string* ui_behave_text(int s, int which);
static int* ui_widget_field(int s, int which, int* lo, int* hi);
static std::string* ui_widget_text(int s, int which);
static int ui_dialog_top();
static void ui_widgets_tick();
static void ui_widgets_reset();
static void ui_behave_scene_loaded();
static void ui_style_base_rgb(int s, int& r, int& g_, int& b);
static bool tfx_wants();
static void tfx_draw(int kind, int x, int y, int w, int h, const char* s, int ha, int va, int scale);
static bool text_over_3d(int kind, int x, int y, int w, int h, const char* s, int rgb, int ha, int va);
static std::string g_uiFontOverride;   /* font file eng_set_font uses instead of the face asked for */

/* Scatter paint mask: kScatterMask x kScatterMask cells of (grass, rock). */
constexpr int kScatterMask = 128;
static int g_scatterRevSeq = 0;

static void scatter_mask_ensure(Entity& e) {
    if (e.scatterMask.size() != (size_t)kScatterMask * kScatterMask * 2)
        e.scatterMask.assign((size_t)kScatterMask * kScatterMask * 2, 255);
}
static void forest_mask_ensure(Entity& e) {
    if (e.forestMask.size() != (size_t)kScatterMask * kScatterMask * 2)
        e.forestMask.assign((size_t)kScatterMask * kScatterMask * 2, 255);
}
/* The mask a brush layer paints: 0 grass, 1 rocks (scatterMask), 3 trees,
   4 bushes (forestMask). ch is the channel in it. */
static std::vector<uint8_t>& scatter_layer_mask(Entity& e, int layer, int& ch) {
    if (layer == 3 || layer == 4) {
        forest_mask_ensure(e);
        ch = layer == 4 ? 1 : 0;
        return e.forestMask;
    }
    scatter_mask_ensure(e);
    ch = layer == 1 ? 1 : 0;
    return e.scatterMask;
}

/* Saved as runs over the grass layer, then the rock layer: two hex digits
   of value and four of count per run. Empty = no painting. */
static std::string scatter_mask_encode(const std::vector<uint8_t>& m) {
    if (m.size() != (size_t)kScatterMask * kScatterMask * 2) return "";
    static const char* hx = "0123456789abcdef";
    std::string out;
    const size_t n = (size_t)kScatterMask * kScatterMask;
    for (int ch = 0; ch < 2; ++ch) {
        size_t i = 0;
        while (i < n) {
            uint8_t v = m[i * 2 + ch];
            size_t run = 1;
            while (i + run < n && run < 0xFFFF && m[(i + run) * 2 + ch] == v) ++run;
            out += hx[v >> 4]; out += hx[v & 15];
            for (int k = 12; k >= 0; k -= 4) out += hx[(run >> k) & 15];
            i += run;
        }
    }
    return out;
}

static std::vector<uint8_t> scatter_mask_decode(const std::string& s) {
    std::vector<uint8_t> m;
    if (s.empty()) return m;
    auto hv = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c >= 'a' && c <= 'f' ? c - 'a' + 10 : (c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1)); };
    const size_t n = (size_t)kScatterMask * kScatterMask;
    m.assign(n * 2, 255);
    size_t pos = 0;
    int ch = 0;
    for (size_t i = 0; i + 6 <= s.size() && ch < 2; i += 6) {
        int d[6];
        for (int k = 0; k < 6; ++k) { d[k] = hv(s[i + k]); if (d[k] < 0) return {}; }
        uint8_t v = (uint8_t)(d[0] * 16 + d[1]);
        size_t run = (size_t)((d[2] << 12) | (d[3] << 8) | (d[4] << 4) | d[5]);
        while (run > 0 && ch < 2) {
            size_t take = std::min(run, n - pos);
            for (size_t k = 0; k < take; ++k) m[(pos + k) * 2 + ch] = v;
            pos += take;
            run -= take;
            if (pos >= n) { pos = 0; ++ch; }
        }
    }
    return m;
}

#include "terrain.inl"

/* ---- Forest placement --------------------------------------------------
   Trees and bushes over a scatter surface, worked out here so the renderer
   and the physics (solid trunks) agree. inst holds n x 6 floats: a, b
   (world units from the centre along the top's local x and y), scale, yaw
   (radians), species (0 oak, 1 pine, 2 birch, 3 bush, 4 fern), look 0..3. */
struct ForestLayout {
    uint64_t key = 0;
    int rev = 0;
    std::vector<float> inst;
    std::vector<float> lift;   /* per instance: ground height above the top, world units (terrain) */
};
static std::unordered_map<int, ForestLayout> g_forest;
static int g_forestRevSeq = 0;

/* Natural sizes (world units) and trunk radius at scale 1, by species.
   Kept in step with the generator in host/filament_trees.inl. */
static const float kTreeNatH[5] = { 16.f, 23.f, 20.f, 2.4f, 1.4f };
static const float kTreeNatW[5] = { 15.f, 11.f, 11.f, 4.2f, 3.3f };
static const float kTreeTrunkR[5] = { 0.77f, 0.6f, 0.44f, 0.f, 0.f };

static float forest_hash(int x, int y, int s) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + (uint32_t)s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return ((h ^ (h >> 16)) & 0xFFFFFF) / 16777216.f;
}
static float forest_noise(float x, float y, int s) {
    int xi = (int)std::floor(x), yi = (int)std::floor(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    float a = forest_hash(xi, yi, s), b = forest_hash(xi + 1, yi, s);
    float c = forest_hash(xi, yi + 1, s), d = forest_hash(xi + 1, yi + 1, s);
    return (a + (b - a) * fx) * (1 - fy) + (c + (d - c) * fx) * fy;
}
/* Mask value 0..1 at u, v in 0..1 (rows along +v); no mask = 1. */
static float forest_mask_at(const std::vector<uint8_t>& m, int ch, float u, float v) {
    if (m.size() != (size_t)kScatterMask * kScatterMask * 2) return 1.f;
    const int N = kScatterMask;
    float x = std::clamp(u * N - 0.5f, 0.f, (float)(N - 1)), y = std::clamp(v * N - 0.5f, 0.f, (float)(N - 1));
    int x0 = (int)x, y0 = (int)y, x1 = std::min(x0 + 1, N - 1), y1 = std::min(y0 + 1, N - 1);
    float fx = x - x0, fy = y - y0;
    auto at = [&](int i, int j) { return m[((size_t)j * N + i) * 2 + ch] / 255.f; };
    return (at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) + (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy;
}

/* hx, hy: half sizes of the top in world units; round: an ellipse. */
static const ForestLayout& forest_layout(const Entity& e, float hx, float hy, bool round) {
    ForestLayout& L = g_forest[e.id];
    uint64_t key = 1469598103934665603ull;
    auto mix = [&](const void* d, size_t n) {
        const unsigned char* c = (const unsigned char*)d;
        for (size_t i = 0; i < n; ++i) { key ^= c[i]; key *= 1099511628211ull; }
    };
    bool terr = terr_ok(e);
    int fields[8] = { e.forestTrees, e.forestBushes, e.forestSize, e.forestKind, e.scatterRev, round ? 1 : 0,
                      terr ? e.terrSplatRev : 0, terr ? e.h : 0 };
    mix(fields, sizeof(fields)); mix(&hx, 4); mix(&hy, 4);
    if (key == L.key && L.rev) return L;
    L.key = key;
    L.rev = ++g_forestRevSeq;
    L.inst.clear();
    L.lift.clear();
    const std::vector<uint8_t>* splat = terr ? &terr_splat_cached(e) : nullptr;
    auto place = [&](float density, float spFar, float spNear, int layer, int cap) {
        if (density <= 0.f) return;
        float sp = spFar * std::pow(spNear / spFar, density);
        int nx = std::max(1, (int)std::ceil(2.f * hx / sp)), ny = std::max(1, (int)std::ceil(2.f * hy / sp));
        if ((long long)nx * ny > 400000) return;
        int made = 0;
        for (int j = 0; j < ny && made < cap; ++j)
            for (int i = 0; i < nx && made < cap; ++i) {
                int seed = e.id * 7 + layer;
                float a = -hx + (i + 0.1f + 0.8f * forest_hash(i, j, seed)) * sp;
                float b = -hy + (j + 0.1f + 0.8f * forest_hash(i, j, seed + 101)) * sp;
                if (std::abs(a) > hx || std::abs(b) > hy) continue;
                float qa = a / hx, qb = b / hy;
                if (round && qa * qa + qb * qb > 1.f) continue;
                float m = forest_mask_at(e.forestMask, layer, qa * 0.5f + 0.5f, qb * 0.5f + 0.5f);
                /* on a terrain: where grass grows, and not up cliffs */
                if (splat) {
                    float u = qa * 0.5f + 0.5f, v = qb * 0.5f + 0.5f;
                    m *= std::clamp(terr_grass_at(e, *splat, u, v) * 1.6f - 0.3f, 0.f, 1.f);
                    int gi = (int)std::lround(u * (e.terrN - 1)), gj = (int)std::lround(v * (e.terrN - 1));
                    if (terr_slope_deg(e, gi, gj) > (layer == 0 ? 30.f : 38.f)) m = 0.f;
                }
                if (forest_hash(i, j, seed + 202) >= m) continue;
                float r = forest_hash(i, j, seed + 303);
                int sp_ = 0;
                float size = 0.5f + e.forestSize / 100.f;
                float scale;
                if (layer == 0) {
                    if (e.forestKind == 1) sp_ = 0;
                    else if (e.forestKind == 2) sp_ = 1;
                    else if (e.forestKind == 3) sp_ = 2;
                    else {
                        /* mixed: stands of one kind, blending at the edges */
                        float n = forest_noise(a * 0.03f, b * 0.03f, e.id) * 0.75f + forest_hash(i, j, seed + 404) * 0.25f;
                        sp_ = n < 0.42f ? 0 : (n < 0.6f ? 2 : 1);
                    }
                    scale = size * (0.78f + 0.44f * r);
                } else {
                    float n = forest_noise(a * 0.08f + 31.f, b * 0.08f, e.id) * 0.7f + forest_hash(i, j, seed + 404) * 0.3f;
                    sp_ = n < 0.55f ? 3 : 4;
                    scale = (0.6f + 0.8f * e.forestSize / 100.f) * (0.7f + 0.6f * r);
                }
                float yaw = forest_hash(i, j, seed + 505) * 6.2831853f;
                int look = (int)(forest_hash(i, j, seed + 606) * 4.f) & 3;
                float row[6] = { a, b, scale, yaw, (float)sp_, (float)look };
                L.inst.insert(L.inst.end(), row, row + 6);
                /* sunk a little so roots do not float on a slope */
                L.lift.push_back(splat ? terr_h01(e, qa * 0.5f + 0.5f, qb * 0.5f + 0.5f) * e.h / 32.f - 0.15f * scale : 0.f);
                ++made;
            }
    };
    place(e.forestTrees / 100.f, 60.f, 8.f, 0, 6000);
    place(e.forestBushes / 100.f, 24.f, 3.f, 1, 10000);
    return L;
}

struct UndoEntry {
    int         op;          /* 0=modify, 1=create, 2=delete, 3=scene settings */
    int         slot;
    int         group;       /* 0 = its own step; shared id undoes together */
    Entity      snap;        /* full snapshot */
    std::string settings;    /* op 3: the scene's settings lines, as saved */
};

/* A loaded script/extension DLL: a real HMODULE, or a module mapped from
   memory (protected games, so the decrypted DLL never lands on disk). */
struct DllEntry {
    HMODULE real = nullptr;
    void*   mem  = nullptr; /* mem_module::Module* when loaded in memory */
};

struct EngineState {
    HINSTANCE hinst    = nullptr;
    HWND      hwnd     = nullptr;
    HDC       backDC   = nullptr;
    HBITMAP   backBmp  = nullptr;
    HBITMAP   oldBackBmp = nullptr;
    uint32_t* backBits = nullptr;   /* the back buffer's pixels (0x00RRGGBB, top-down) */
    HDC       bitsDC   = nullptr;   /* the DC they belong to: backDC is swapped to draw elsewhere for a moment */
    int       backW = 0, backH = 0;
    HDC       frontDC  = nullptr;
    HBITMAP   frontBmp = nullptr;
    HGDIOBJ   oldFrontBmp = nullptr;
    int       frontW     = 0;
    int       frontH     = 0;
    HBRUSH    letterboxBrush = nullptr;
    HFONT     font     = nullptr;
    HFONT     oldFont  = nullptr;
    int       fontSize = 14;
    std::string fontFace = "Consolas";
    int       fontBold = 0;
    int       fontItalic = 0;   /* rich text [i] */
    int       fontClear = 0;   /* game UI text: ClearType natural (engine_set_font_ui) */
    int       width    = 0;   /* render buffer width */
    int       height   = 0;   /* render buffer height */
    int       clientW  = 0;   /* window client area */
    int       clientH  = 0;
    int       displayX = 0;   /* scaled framebuffer placement */
    int       displayY = 0;
    int       displayW = 0;
    int       displayH = 0;
    double    displayScale = 1.0;
    bool      letterboxEnabled = false; /* false = stretch to fill window */
    bool      musicPlaying = false;
    int       musicVolume  = 750;       /* MCI volume 0..1000 */
    int       sfxVolume    = 1000;      /* 0..1000, used by future sfx playback */
    bool      autosaveEnabled = true;
    bool      fullscreen   = false;
    LONG      savedWindowStyle = 0;
    RECT      savedWindowRect{};
    int       settingsRes = 0;
    int       settingsFullscreen = 0;
    int       settingsMusic = 3;
    int       settingsSfx = 4;
    int       settingsParallax = 1;
    int       settingsAutosave = 1;
    int       settingsUiScale = 0;
    std::vector<std::string> worldNames;
    std::string              worldScratch;
    std::vector<std::string> playerNames;
    std::string              playerScratch;
    struct PlayerLook {
        int hair = 0;
        int shirt = 0;
        int pants = 0;
        int hat = 0;
        int acc = 0;
        int skin_rgb = 0xFFA276;
        int hair_rgb = 0x9C4126;
        int shirt_rgb = 0x37AB4C;
        int pants_rgb = 0xFF8C23;
        int hat_rgb = 0xDCB430;
        int acc_rgb = 0xA86C34;
        int undershirt_rgb = 0xA0B4D7;
        int shoes_rgb = 0x322A28;
    };
    std::vector<PlayerLook> playerLooks;
    bool      quit     = false;

    int  mouseX = 0;
    int  mouseY = 0;
    bool mouseDown[3]     = { false, false, false };
    bool mousePressed[3]  = { false, false, false };
    bool mouseReleased[3] = { false, false, false };
    int  mouseWheelAccum  = 0;

    bool keyDown[256]     = { false };
    bool keyPressed[256]  = { false };
    bool keyReleased[256] = { false };

    int  typed[kTypedCap] = { 0 };
    int  typedHead = 0;
    int  typedTail = 0;

    std::unordered_map<int, Image> images;
    std::unordered_map<std::string, int> imageByPath; /* cache for thumbnails */
    int nextImageId = 1;
    ULONG_PTR gdiplusToken = 0;

    LARGE_INTEGER perfFreq{};
    LARGE_INTEGER perfStart{};
    double        dtSeconds = 0.0;

    std::vector<Entity> entities;   /* size = kEntityMax */
    int                 nextEntityId = 1;
    int                 selfSlot     = -1;

    /* ---- physics (Box2D) ---- */
    b2World* physWorld   = nullptr;
    float    gravityX    = 0.0f;      /* pixels / s^2 */
    float    gravityY    = 980.0f;    /* down (screen +y) */
    bool     render3d    = false;     /* scene RENDER line; see engine_scene_render3d */
    float    pixelsPerMeter = 50.0f;
    int      clearR = 28, clearG = 32, clearB = 40;
    float    sceneFov = 60.0f;
    int      skyMode = 4;             /* 0 day, 1 sunset, 2 night, 3 custom, 4 solid, 5 live */
    std::string skyFace[6];           /* right left up down front back */

    std::vector<std::string> log;
    std::string              lastCmdOutput;

    std::unordered_map<int, DllEntry> dlls;
    std::unordered_map<std::string, int> dllByPath; /* normalized path -> handle */
    std::unordered_map<int, int> dllIsExt;   /* handle -> 1 if marked as extension */
    std::unordered_map<int, int> dllExtFull; /* handle -> 1 full permission, 0 sandboxed */
    int nextDllHandle = 1;

    struct ExtInfo {
        std::string id;
        std::string name;
        std::string version;
        std::string desc;
        std::string dllName;   /* filename inside extensions/<id>/ */
        std::string source;    /* relative source filename, if known */
        std::string blueprint; /* relative .ebp filename, if known */
        int lang = -1;         /* 0 = nexa, 1 = cpp, -1 unknown */
        int enabled = 1;
        int full = 0;
        int handle = 0;        /* loaded dll handle, or 0 */
    };
    std::vector<ExtInfo> exts;
    std::string extTmp;

    /* undo/redo */
    std::vector<UndoEntry>   undoStack;
    std::vector<UndoEntry>   redoStack;
    int                      undoGroup = 0;     /* 0 = each save is its own step */
    int                      undoGroupGen = 1;

    /* text editor buffer (single shared) */
    std::vector<std::string> teLines;
    int                      teCursorLine = 0;
    int                      teCursorCol  = 0;
    int                      teScrollY    = 0;
    bool                     teDirty      = false;
    std::string              tePath;

    /* project state */
    bool                     projLoaded = false;
    std::string              projRoot;
    std::string              projName;
    std::string              projStart;    /* scene opened with the project */
    std::string              projManifest;
    std::unordered_map<std::string, int> prefs;
    std::vector<std::string> projScenes;     /* "scenes/main.scene" or "scenes/levels/1.scene" */
    int                      projActiveScene = 0;
    std::vector<std::string> projScripts;    /* under scripts/: "player.nxa" or "ui/hud.nxa" */
    std::vector<std::string> projBlueprints; /* under scripts/: "mover.ebp" or "ui/mover.ebp" */
    std::vector<std::string> projPrefabs;    /* under prefabs/: "coin.prefab" or "items/coin.prefab" */
    std::vector<std::string> projAssets;     /* under assets/: "player.png" or "ui/button.png" */
    std::vector<std::string> projRecent;
    std::string              projRecentFile;
    std::string              projTmp;        /* return scratch for path_join etc. */

    /* camera view (editor / runtime / scripts) */
    float viewCamX = 0.0f;
    float viewCamY = 0.0f;
    float viewZoom = 1.0f;
    int   viewX = 0;
    int   viewY = 0;
    int   viewW = 0;
    int   viewH = 0;
};

struct TileSheetFrame {
    int sx = 0;
    int sy = 0;
    int sw = 16;
    int sh = 16;
    /* 2x2 gapped autotile pieces assemble into one 32px world tile so the
       sheet matches dirt and the camera zoom instead of stretching a 16px
       corner across the whole cell. */
    int tilesX = 1;
    int tilesY = 1;
    int stride = 0;
    /* Whether this particular frame is free of transparent pixels. Most of an
       autotile sheet is interior frames that are fully opaque, and those are
       also the ones that cover most of the screen underground. Blitting them
       through the transparency mask costs a second, colour-converting pass
       for nothing. */
    int opaque = 0;
};

struct TileDef {
    int r = 0, g = 0, b = 0;
    int r2 = 0, g2 = 0, b2 = 0;
    int solid = 0;
    std::string sprite;
    int spriteId = 0;
    /* Alternative sprites for the same tile id, picked per cell at draw time.
       One texture repeated every tile reads as an obvious grid; a handful of
       variants breaks that up without touching the map data. */
    std::vector<int> variantIds;
    int sheetId = 0;
    int sheetCell = 16;
    int sheetStride = 16;
    std::vector<TileSheetFrame> sheetFrames;
    /* Autotile frames bucketed by which of a cell's four sides has no
       merging neighbour: bit0 up, bit1 down, bit2 left, bit3 right. Picking a
       frame by context rather than at random is what makes a run of grass
       grow a crown along its top and cap off at its ends, instead of every
       cell independently guessing which way it faces. */
    std::vector<TileSheetFrame> autoFrames[16];
    int autotile = 0;
    /* Bit per mask whose bucket has been set explicitly, so the first
       explicit frame for a mask replaces whatever was derived. */
    int autoOverride = 0;
};

struct TilemapState {
    int w = 0;
    int h = 0;
    int tile = 16;
    std::vector<uint8_t> cells;
    TileDef defs[256];
    int skyR = 92, skyG = 168, skyB = 228;
    int cursorTx = -1, cursorTy = -1;
    int lastX = 0, lastY = 0, lastHitX = 0, lastHitY = 0, lastGrounded = 0;
};

/* A parallax backdrop layer drawn behind the tiles. Kept with the tilemap
   because that is what decides where the horizon is. */
struct BackdropLayer {
    int imageId = 0;
    int par = 1000;      /* horizontal parallax, per-mille of camera movement */
    int anchorY = 0;     /* world Y the layer's bottom sits on (anchored mode) */
    int scale = 1000;    /* per-mille of native size, in world px */
    int fillView = 0;    /* 1 = stretch to the whole view, in screen space */
};

EngineState g;
TilemapState g_tiles;
std::vector<BackdropLayer> g_backdrop;
static int g_tilemap_draw_hidden = 0;

/* Used as a return-only buffer for engine_fs_list so the caller can
 * cache the pointer until the next call. */
std::string g_fsListEntry;

/* ----- helpers ---------------------------------------------------------- */

/* Fonts are cached by face/size/weight: UI code switches size and face many
 * times per frame, and CreateFontA on every switch is the dominant cost. The
 * set of combinations is small, so entries live until engine_shutdown. */
static std::unordered_map<std::string, HFONT> g_fontCache;

/* One anti-aliased GDI+ context on the back buffer, shared by the rounded
 * primitives (engine_fill_round_a / engine_outline_round_a): editor chrome
 * draws dozens a frame, and constructing a Graphics per call dominated frame
 * time. GDI+ takes the DC's clip region when the context is built, so it is
 * dropped whenever the clip or the back buffer changes, and at present. Each
 * draw flushes so later GDI calls (TextOut) land on top in call order. */
/* Two helper threads for work over whole-window pictures (fills, compares):
   par_rows(n, f) runs f(from, to) over the rows 0..n in three parts, one of
   them here, and returns when all are done. */
struct RowPool {
    std::mutex m;
    std::condition_variable cv;
    const std::function<void(int, int)>* f = nullptr;
    int n = 0;
    unsigned turn = 0;
    std::atomic<int> left{ 0 };
};
static void par_rows(int n, const std::function<void(int, int)>& f) {
    static const bool many = job::cores() >= 4;
    if (n < 3 || !many) { if (n > 0) f(0, n); return; }
    static RowPool* p = nullptr;   /* never freed: its threads outlive static cleanup */
    if (!p) {
        p = new RowPool;
        for (int k = 1; k < 3; ++k) job::Thread([k] {
            for (unsigned seen = 0;;) {
                const std::function<void(int, int)>* f;
                int n;
                {
                    std::unique_lock<std::mutex> l(p->m);
                    p->cv.wait(l, [&] { return p->turn != seen; });
                    seen = p->turn;
                    f = p->f;
                    n = p->n;
                }
                (*f)(n * k / 3, n * (k + 1) / 3);
                p->left.fetch_sub(1, std::memory_order_release);
            }
        }).detach();
    }
    p->left.store(2, std::memory_order_relaxed);
    { std::lock_guard<std::mutex> l(p->m); p->f = &f; p->n = n; ++p->turn; }
    p->cv.notify_all();
    f(0, n / 3);
    while (p->left.load(std::memory_order_acquire) != 0) std::this_thread::yield();
}

/* The clip as a rectangle too (every clip is one), for drawing that writes
   the back buffer's pixels itself. */
struct ClipBox { int x0, y0, x1, y1; bool on; };
static ClipBox g_clipBox{0, 0, 0, 0, false};
static ClipBox g_clipBoxSaved[8];

#ifdef _WIN32
static Gdiplus::Graphics* g_roundGfx = nullptr;
static int g_gdipDirty = 0;
static float g_spinDeg = 0.f;
static int g_spinCx = 0;
static int g_spinCy = 0;

/* Rotate everything drawn so far around the spin point, in device space.
   MatrixOrderAppend puts these steps after the drawing's own placement. The
   default (Prepend) order applies them to the drawing first, which moves the
   turned output off its widget. */
static void spin_prepend(Gdiplus::Graphics* gfx) {
    if (!gfx || fabsf(g_spinDeg) < 0.05f) return;
    gfx->TranslateTransform((Gdiplus::REAL)-g_spinCx, (Gdiplus::REAL)-g_spinCy, Gdiplus::MatrixOrderAppend);
    gfx->RotateTransform(g_spinDeg, Gdiplus::MatrixOrderAppend);
    gfx->TranslateTransform((Gdiplus::REAL)g_spinCx, (Gdiplus::REAL)g_spinCy, Gdiplus::MatrixOrderAppend);
}
/* GDI+ takes the DC clip when its context is built and does not put it back.
   Text and plain rectangles would then paint past a panel. This region is
   selected again before those draws. */
static HRGN g_clipRgn = nullptr;
/* Nested clips. Each push keeps the region that was current. */
static HRGN g_clipSaved[8];
static int  g_clipDepth = 0;


static void clip_stack_reset() {
    while (g_clipDepth > 0) {
        --g_clipDepth;
        if (g_clipSaved[g_clipDepth]) {
            DeleteObject(g_clipSaved[g_clipDepth]);
            g_clipSaved[g_clipDepth] = nullptr;
        }
    }
}

static void gdip_flush() {
    if (g_roundGfx && g_gdipDirty) {
        g_roundGfx->Flush(Gdiplus::FlushIntentionSync);
        g_gdipDirty = 0;
    }
}

static void clip_hold() {
    /* GDI has to see the rounded rects and icons already painted.
       GDI+ drops the DC clip and does not put it back. If nothing is clipped,
       clear that leftover region; otherwise a popup fill stops at the last
       panel while the text, drawn after GDI+ runs, keeps going. */
    gdip_flush();
    if (!g.backDC) return;
    SelectClipRgn(g.backDC, g_clipRgn);
}

static void round_gfx_drop() {
    if (g_roundGfx) {
        gdip_flush();
        delete g_roundGfx;
        g_roundGfx = nullptr;
    }
}

static Gdiplus::Graphics* round_gfx() {
    if (!g_roundGfx && g.backDC) {
        g_roundGfx = new Gdiplus::Graphics(g.backDC);
        g_roundGfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        clip_hold();
        spin_prepend(g_roundGfx);
    }
    return g_roundGfx;
}

extern "C" void engine_spin_set(int cx, int cy, float deg) {
    if (deg > 360.f || deg < -360.f) deg = fmodf(deg, 360.f);
    if (cx == g_spinCx && cy == g_spinCy && fabsf(deg - g_spinDeg) < 0.01f) return;
    g_spinCx = cx;
    g_spinCy = cy;
    g_spinDeg = deg;
    round_gfx_drop();
}

/* The font selected into the back buffer, and the metrics of each font.
   Text is drawn with many font changes a frame; selecting and measuring the
   same font again costs a kernel call each time. */
static HFONT g_dcFont = nullptr;
static std::unordered_map<HFONT, TEXTMETRICA> g_fontMetrics;
static void dc_font(HFONT f) {
    static HDC dcFor = nullptr;
    if (g.backDC != dcFor) { dcFor = g.backDC; g_dcFont = nullptr; }
    if (!g.backDC || !f || f == g_dcFont) return;
    HFONT prev = (HFONT)SelectObject(g.backDC, f);
    if (!g.oldFont) g.oldFont = prev;   /* the DC's original font, restored at shutdown */
    g_dcFont = f;
}
static const TEXTMETRICA& dc_font_metrics() {
    static TEXTMETRICA none{};
    auto it = g_fontMetrics.find(g_dcFont);
    if (it != g_fontMetrics.end()) return it->second;
    if (!g.backDC || !g_dcFont) { GetTextMetricsA(g.backDC, &none); return none; }
    TEXTMETRICA tm{};
    GetTextMetricsA(g.backDC, &tm);
    return g_fontMetrics[g_dcFont] = tm;
}

struct RecentFont { std::string face; int size, bold, italic, clear; HFONT f; };
static RecentFont recent[16];
static int recentNext = 0;

void rebuild_font() {
    /* same font as last time: nothing to do */
    static std::string lastFace;
    static int lastSize = -1, lastBold = -1, lastClear = -1, lastItalic = -1;
    static HDC lastDC = nullptr;
    if (g.font && g.backDC == lastDC && g.fontSize == lastSize && g.fontBold == lastBold &&
        g.fontItalic == lastItalic && g.fontClear == lastClear && g.fontFace == lastFace) {
        dc_font(g.font);
        return;
    }
    /* the editor switches between a handful of fonts all frame */
    if (g.backDC) {
        for (const RecentFont& r : recent) {
            if (r.f && r.size == g.fontSize && r.bold == g.fontBold && r.italic == g.fontItalic && r.clear == g.fontClear &&
                r.face == g.fontFace) {
                g.font = r.f;
                dc_font(g.font);
                lastFace = g.fontFace; lastSize = g.fontSize; lastBold = g.fontBold; lastItalic = g.fontItalic;
                lastClear = g.fontClear; lastDC = g.backDC;
                return;
            }
        }
    }
    const std::string face = g.fontFace.empty() ? std::string("Consolas") : g.fontFace;
    const std::string key = face + "|" + std::to_string(g.fontSize) + "|" + (g.fontBold ? "b" : "n") +
                            (g.fontItalic ? "i" : "") + (g.fontClear ? "c" : "g");
    HFONT f = nullptr;
    auto it = g_fontCache.find(key);
    if (it != g_fontCache.end()) {
        f = it->second;
    } else {
        f = CreateFontA(
            -g.fontSize, 0, 0, 0,
            g.fontBold ? FW_BOLD : FW_NORMAL, g.fontItalic ? TRUE : FALSE, FALSE, FALSE,
            DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,
            CLIP_DEFAULT_PRECIS,
            g.fontClear ? CLEARTYPE_NATURAL_QUALITY : ANTIALIASED_QUALITY,
            FF_DONTCARE,
            face.c_str());
        if (f) g_fontCache[key] = f;
    }
    g.font = f;
    if (g.backDC && g.font) {
        dc_font(g.font);
        SetBkMode(g.backDC, TRANSPARENT);
        recent[recentNext] = RecentFont{g.fontFace, g.fontSize, g.fontBold, g.fontItalic, g.fontClear, f};
        recentNext = (recentNext + 1) % 16;
        lastFace = g.fontFace; lastSize = g.fontSize; lastBold = g.fontBold; lastItalic = g.fontItalic;
        lastClear = g.fontClear; lastDC = g.backDC;
    }
}

static void release_fonts() {
    if (g.backDC && g.oldFont) SelectObject(g.backDC, g.oldFont);
    g.oldFont = nullptr;
    g_dcFont = nullptr;
    g_fontMetrics.clear();
    for (RecentFont& r : recent) r = RecentFont{};
    for (auto& kv : g_fontCache) DeleteObject(kv.second);
    text_cache_clear();
    g_fontCache.clear();
    g.font = nullptr;
}

#endif
/* The editor asks about unsaved work before it closes (recover.inl). */
bool g_closeHold = false, g_closeAsked = false;
bool g_inputHeld = false;              /* a dialog has the mouse and keys */
void (*g_lastChance)() = nullptr;      /* keeps unsaved work when the system shuts down */
void ask_to_close() {
    if (g_closeHold) g_closeAsked = true;
    else g.quit = true;
}

void log_push(std::string msg) {
#ifdef __EMSCRIPTEN__
    EM_ASM({ console.log(UTF8ToString($0)); }, msg.c_str());   /* the browser's tools are the only place to read it */
#endif
    if (g.log.size() >= (size_t)kLogCap) {
        g.log.erase(g.log.begin());
    }
    g.log.emplace_back(std::move(msg));
}

bool valid_slot(int s) {
    return s >= 0 && s < (int)g.entities.size();
}

bool active_slot(int s) {
    return valid_slot(s) && g.entities[s].active;
}

/* False when this entity or any ancestor is hidden. */
bool entity_shown(int slot) {
    int guard = 0;
    while (active_slot(slot) && guard < 64) {
        if (!g.entities[slot].visible) return false;
        slot = g.entities[slot].parentSlot;
        ++guard;
    }
    return true;
}

static void update_display_layout() {
#ifdef _WIN32
    if (!g.hwnd) return;
    RECT rc{};
    GetClientRect(g.hwnd, &rc);
    g.clientW = rc.right - rc.left;
    g.clientH = rc.bottom - rc.top;
#else
    g.clientW = g.hwnd ? eyescire_linux::g_lx.width : g.width;
    g.clientH = g.hwnd ? eyescire_linux::g_lx.height : g.height;
#endif
    if (g.clientW < 1) g.clientW = 1;
    if (g.clientH < 1) g.clientH = 1;
    if (g.width < 1 || g.height < 1) return;

    const double scaleX = (double)g.clientW / (double)g.width;
    const double scaleY = (double)g.clientH / (double)g.height;
    if (g.letterboxEnabled) {
        g.displayScale = scaleX < scaleY ? scaleX : scaleY;
        g.displayW = (int)(g.width * g.displayScale);
        g.displayH = (int)(g.height * g.displayScale);
        if (g.displayW < 1) g.displayW = 1;
        if (g.displayH < 1) g.displayH = 1;
        g.displayX = (g.clientW - g.displayW) / 2;
        g.displayY = (g.clientH - g.displayH) / 2;
    } else {
        g.displayScale = 0.0;
        g.displayW = g.clientW;
        g.displayH = g.clientH;
        g.displayX = 0;
        g.displayY = 0;
    }
}

static void map_client_mouse(int cx, int cy) {
    int bx = 0;
    int by = 0;
    if (g.letterboxEnabled) {
        if (g.displayScale <= 0.0) {
            g.mouseX = cx;
            g.mouseY = cy;
            return;
        }
        bx = (int)((cx - g.displayX) / g.displayScale);
        by = (int)((cy - g.displayY) / g.displayScale);
    } else {
        if (g.clientW < 1) g.clientW = 1;
        if (g.clientH < 1) g.clientH = 1;
        bx = (int)((int64_t)cx * g.width / g.clientW);
        by = (int)((int64_t)cy * g.height / g.clientH);
    }
    if (bx < 0) bx = 0;
    if (by < 0) by = 0;
    if (bx >= g.width) bx = g.width - 1;
    if (by >= g.height) by = g.height - 1;
    g.mouseX = bx;
    g.mouseY = by;
}

#ifdef _WIN32
static void release_front_buffer() {
    if (g.frontDC && g.oldFrontBmp) SelectObject(g.frontDC, g.oldFrontBmp);
    if (g.frontBmp) { DeleteObject(g.frontBmp); g.frontBmp = nullptr; }
    if (g.frontDC) { DeleteDC(g.frontDC); g.frontDC = nullptr; }
    g.oldFrontBmp = nullptr;
    g.frontW = 0;
    g.frontH = 0;
}

static void ensure_front_buffer() {
    update_display_layout();
    if (g.frontDC && g.frontW == g.clientW && g.frontH == g.clientH) return;
    release_front_buffer();
    if (!g.hwnd || g.clientW < 1 || g.clientH < 1) return;

    HDC screen = GetDC(g.hwnd);
    if (!screen) return;
    g.frontDC = CreateCompatibleDC(screen);
    g.frontBmp = CreateCompatibleBitmap(screen, g.clientW, g.clientH);
    ReleaseDC(g.hwnd, screen);
    if (!g.frontDC || !g.frontBmp) {
        release_front_buffer();
        return;
    }
    g.oldFrontBmp = SelectObject(g.frontDC, g.frontBmp);
    g.frontW = g.clientW;
    g.frontH = g.clientH;
}

/* The back buffer is a 32-bit DIB section, not a device bitmap: GDI+ then
   draws straight into its memory (on a device bitmap every anti-aliased
   shape read the pixels back through GDI), and hot primitives can write
   pixels directly (g.backBits). */
static HBITMAP make_back_bitmap(HDC ref, int w, int h) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;   /* top-down */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(ref, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp) {
        g.backBits = nullptr;
        return CreateCompatibleBitmap(ref, w, h);
    }
    g.backBits = (uint32_t*)bits;
    g.bitsDC = g.backDC;
    g.backW = w;
    g.backH = h;
    return bmp;
}

static void compose_frame() {
    if (!g.backDC || g.width <= 0 || g.height <= 0) return;
    ensure_front_buffer();
    if (!g.frontDC) return;

    SetStretchBltMode(g.frontDC, COLORONCOLOR);
    if (g.letterboxEnabled) {
        if (!g.letterboxBrush) g.letterboxBrush = CreateSolidBrush(RGB(0, 0, 0));
        RECT fill{ 0, 0, g.frontW, g.frontH };
        FillRect(g.frontDC, &fill, g.letterboxBrush);
        StretchBlt(g.frontDC, g.displayX, g.displayY, g.displayW, g.displayH,
                   g.backDC, 0, 0, g.width, g.height, SRCCOPY);
    } else {
        if (g.clientW == g.width && g.clientH == g.height)
            BitBlt(g.frontDC, 0, 0, g.clientW, g.clientH, g.backDC, 0, 0, SRCCOPY);
        else
            StretchBlt(g.frontDC, 0, 0, g.clientW, g.clientH,
                       g.backDC, 0, 0, g.width, g.height, SRCCOPY);
    }
}

extern "C" void r3d_overlay_sync_pos();

/* Editor title bar: the editor draws the top strip itself (menus, project
   name, window buttons). Off for players, which keep the Windows caption. */
static bool g_ownCaption = false;
static RECT g_captionDrag{ 0, 0, 0, 0 };   /* back-buffer pixels that move the window */
static int  g_cursorKind = 0;

static HCURSOR cursor_for(int kind) {
    if (kind == 1) return LoadCursor(nullptr, IDC_SIZEWE);
    if (kind == 2) return LoadCursor(nullptr, IDC_SIZENS);
    if (kind == 3) return LoadCursor(nullptr, IDC_IBEAM);
    if (kind == 4) return LoadCursor(nullptr, IDC_HAND);
    return LoadCursor(nullptr, IDC_ARROW);
}

/* Shift and Ctrl say with which hand: 160 left Shift, 161 right, 162 left Ctrl, 163 right */
static int key_side(int vk, LPARAM lp) {
    if (vk == VK_SHIFT) return (int)MapVirtualKeyA((UINT)(lp >> 16) & 0xFF, MAPVK_VSC_TO_VK_EX) == VK_RSHIFT ? VK_RSHIFT : VK_LSHIFT;
    if (vk == VK_CONTROL) return lp & (1 << 24) ? VK_RCONTROL : VK_LCONTROL;
    return 0;
}
LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCCALCSIZE:
            if (g_ownCaption && wp) {
                /* keep the side and bottom frame (resize and shadow), give the
                   caption's room to the client area */
                NCCALCSIZE_PARAMS* pr = (NCCALCSIZE_PARAMS*)lp;
                const LONG top = pr->rgrc[0].top;
                LRESULT res = DefWindowProcA(hwnd, msg, wp, lp);
                pr->rgrc[0].top = top;
                if (IsZoomed(hwnd))
                    pr->rgrc[0].top += GetSystemMetrics(SM_CYSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
                return res;
            }
            break;
        case WM_NCHITTEST:
            if (g_ownCaption) {
                LRESULT hit = DefWindowProcA(hwnd, msg, wp, lp);
                if (hit != HTCLIENT) return hit;
                POINT pt{ (int)(short)LOWORD(lp), (int)(short)HIWORD(lp) };
                ScreenToClient(hwnd, &pt);
                if (!IsZoomed(hwnd) && pt.y < 5) return HTTOP;
                int bx = g.clientW > 0 ? (int)((int64_t)pt.x * g.width / g.clientW) : pt.x;
                int by = g.clientH > 0 ? (int)((int64_t)pt.y * g.height / g.clientH) : pt.y;
                POINT at{ bx, by };
                if (PtInRect(&g_captionDrag, at)) return HTCAPTION;
                return HTCLIENT;
            }
            break;
        case WM_NCMOUSEMOVE:
            if (g_ownCaption) {
                POINT pt{ (int)(short)LOWORD(lp), (int)(short)HIWORD(lp) };
                ScreenToClient(hwnd, &pt);
                map_client_mouse(pt.x, pt.y);
            }
            break;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && g_cursorKind != 0) {
                SetCursor(cursor_for(g_cursorKind));
                return TRUE;
            }
            break;

        case WM_CLOSE:
            ask_to_close();
            return 0;
        case WM_DESTROY:
            g.quit = true;
            return 0;
        case WM_ENDSESSION:   /* Windows is shutting down and will not wait */
            if (wp && g_lastChance) g_lastChance();
            return 0;

        case WM_MOVE:
        case WM_WINDOWPOSCHANGED:
            r3d_overlay_sync_pos();
            if (msg == WM_MOVE) return 0;
            break;

        case WM_SIZE:
            release_front_buffer();
            update_display_layout();
            r3d_overlay_sync_pos();
            return 0;

        case WM_LBUTTONDBLCLK:
        case WM_LBUTTONDOWN:
            map_client_mouse((int)(short)LOWORD(lp), (int)(short)HIWORD(lp));
            g.mouseDown[0]    = true;
            g.mousePressed[0] = true;
            SetCapture(hwnd);
            return 0;
        case WM_LBUTTONUP:
            map_client_mouse((int)(short)LOWORD(lp), (int)(short)HIWORD(lp));
            g.mouseDown[0]     = false;
            g.mouseReleased[0] = true;
            if (!g.mouseDown[1] && !g.mouseDown[2]) ReleaseCapture();
            return 0;
        case WM_RBUTTONDOWN:
            map_client_mouse((int)(short)LOWORD(lp), (int)(short)HIWORD(lp));
            g.mouseDown[1]    = true;
            g.mousePressed[1] = true;
            return 0;
        case WM_RBUTTONUP:
            map_client_mouse((int)(short)LOWORD(lp), (int)(short)HIWORD(lp));
            g.mouseDown[1]     = false;
            g.mouseReleased[1] = true;
            return 0;
        case WM_MBUTTONDOWN:
            map_client_mouse((int)(short)LOWORD(lp), (int)(short)HIWORD(lp));
            g.mouseDown[2]    = true;
            g.mousePressed[2] = true;
            return 0;
        case WM_MBUTTONUP:
            map_client_mouse((int)(short)LOWORD(lp), (int)(short)HIWORD(lp));
            g.mouseDown[2]     = false;
            g.mouseReleased[2] = true;
            return 0;
        case WM_MOUSEMOVE:
            map_client_mouse((int)(short)LOWORD(lp), (int)(short)HIWORD(lp));
            return 0;
        case WM_MOUSEWHEEL:
            g.mouseWheelAccum += GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
            return 0;
        case WM_INPUT:
            raw_mouse_msg(lp);
            return 0;

        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            const int vk = (int)wp;
            if (const int side = key_side(vk, lp)) { g.keyPressed[side] = g.keyPressed[side] || !g.keyDown[side]; g.keyDown[side] = true; }
            if (vk >= 0 && vk < 256) {
                if (!g.keyDown[vk]) g.keyPressed[vk] = true;
                g.keyDown[vk] = true;
            }
            if (vk == VK_F4 && (lp & (1 << 29))) {
                ask_to_close();
            }
            return 0;
        }
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            const int vk = (int)wp;
            if (const int side = key_side(vk, lp)) { g.keyDown[side] = false; g.keyReleased[side] = true; }
            if (vk >= 0 && vk < 256) {
                g.keyDown[vk]     = false;
                g.keyReleased[vk] = true;
            }
            return 0;
        }
        case WM_KILLFOCUS:
            /* key-ups sent after focus leaves (Alt+Tab's Alt, say) go to the other
               window; release everything so nothing stays held down */
            for (int vk = 0; vk < 256; ++vk) {
                if (g.keyDown[vk]) { g.keyDown[vk] = false; g.keyReleased[vk] = true; }
            }
            for (int b = 0; b < 3; ++b) {
                if (g.mouseDown[b]) { g.mouseDown[b] = false; g.mouseReleased[b] = true; }
            }
            engine_mouse_lock(0);
            return 0;
        case WM_CHAR: {
            int next = (g.typedTail + 1) % kTypedCap;
            if (next != g.typedHead) {
                g.typed[g.typedTail] = (int)wp;
                g.typedTail = next;
            }
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            if (g.frontDC) {
                BitBlt(hdc, 0, 0, g.clientW, g.clientH, g.frontDC, 0, 0, SRCCOPY);
            } else if (g.backDC) {
                BitBlt(hdc, 0, 0, g.clientW, g.clientH, g.backDC, 0, 0, SRCCOPY);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;

        case WM_DROPFILES: {
            HDROP drop = (HDROP)wp;
            POINT pt{};
            DragQueryPoint(drop, &pt);
            map_client_mouse(pt.x, pt.y);
            g_dropX = g.mouseX;
            g_dropY = g.mouseY;
            g_dropPaths.clear();
            UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < n; ++i) {
                wchar_t wbuf[MAX_PATH];
                UINT got = DragQueryFileW(drop, i, wbuf, MAX_PATH);
                if (got == 0 || got >= MAX_PATH) continue;
                int bytes = WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, nullptr, 0, nullptr, nullptr);
                if (bytes <= 1) continue;
                std::string path((size_t)bytes - 1, '\0');
                WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, path.data(), bytes, nullptr, nullptr);
                if (!path.empty()) g_dropPaths.push_back(std::move(path));
            }
            DragFinish(drop);
            return 0;
        }
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

#endif
}  // anonymous namespace
static std::string font_family_for(const std::string& rel);   /* fonts from files, below */
#ifdef _WIN32

/* ============================================================ */
/*  Lifecycle                                                   */
/* ============================================================ */

extern "C" const char* engine_exe_dir();

static HICON g_windowIconBig = nullptr;
static HICON g_windowIconSmall = nullptr;

/* 32-bit icon with a real alpha channel, from the Eyescire mark PNG. */
static HICON icon_from_file(const std::string& path, int size) {
    if (size <= 0) return nullptr;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (wlen <= 0) return nullptr;
    std::wstring wpath((size_t)wlen, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wpath.data(), wlen);

    Gdiplus::Bitmap src(wpath.c_str());
    if (src.GetLastStatus() != Gdiplus::Ok) return nullptr;

    Gdiplus::Bitmap scaled(size, size, PixelFormat32bppPARGB);
    Gdiplus::Graphics gfx(&scaled);
    gfx.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    gfx.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    gfx.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
    gfx.Clear(Gdiplus::Color(0, 0, 0, 0));
    gfx.DrawImage(&src, 0, 0, size, size);

    Gdiplus::Rect rc(0, 0, size, size);
    Gdiplus::BitmapData bd{};
    if (scaled.LockBits(&rc, Gdiplus::ImageLockModeRead, PixelFormat32bppPARGB, &bd) != Gdiplus::Ok)
        return nullptr;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = size;
    bmi.bmiHeader.biHeight = -size;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP color = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!color || !bits) {
        scaled.UnlockBits(&bd);
        return nullptr;
    }
    for (int y = 0; y < size; ++y) {
        std::memcpy((unsigned char*)bits + (size_t)y * (size_t)size * 4,
                    (unsigned char*)bd.Scan0 + (ptrdiff_t)y * bd.Stride,
                    (size_t)size * 4);
    }
    scaled.UnlockBits(&bd);

    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = color;
    ii.hbmMask = mask;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color);
    if (mask) DeleteObject(mask);
    return icon;
}

static void window_icon_load() {
    std::string path = std::string(engine_exe_dir()) + "\\icons\\eyescire.png";
    int big = GetSystemMetrics(SM_CXICON);
    int small = GetSystemMetrics(SM_CXSMICON);
    if (big < 16) big = 32;
    if (small < 16) small = 16;
    g_windowIconBig = icon_from_file(path, big);
    g_windowIconSmall = icon_from_file(path, small);
}

static void window_icon_free() {
    if (g_windowIconBig) { DestroyIcon(g_windowIconBig); g_windowIconBig = nullptr; }
    if (g_windowIconSmall) { DestroyIcon(g_windowIconSmall); g_windowIconSmall = nullptr; }
}



/* Engine state without a window, for hosts that draw with something else (the
 * gfx3d player): entities, scenes, images, scripts, physics and timing all
 * work; engine drawing calls are no-ops (no back buffer); input comes from
 * engine_input_* instead of window messages. */
extern "C" int engine_init_headless(int w, int h) {
    if (g.gdiplusToken == 0) {
        Gdiplus::GdiplusStartupInput gpsi;
        Gdiplus::GdiplusStartup(&g.gdiplusToken, &gpsi, nullptr);
    }
    g.hinst  = GetModuleHandleA(nullptr);
    g.width  = w;
    g.height = h;
    if (g.entities.empty()) g.entities.assign(kEntityMax, Entity{});
    timeBeginPeriod(1);
    QueryPerformanceFrequency(&g.perfFreq);
    QueryPerformanceCounter(&g.perfStart);
    return 1;
}

/* ----- input fed by a host that owns its own window -------------------------- */

#endif /* _WIN32 block A */

/* host/save.inl, host/zones.inl, host/actions.inl */
static void save_play_hook(bool on);
static void save_scene_hook();
static void save_quit_hook();
static void save_step_hook();
static void zone_begin_hook();
static void zone_step_hook();
static void action_tick();
/* host/players.inl */
static bool g_multi = false;          /* the running scene has cameras for two or more players */
static int input_scope();
static int player_scope(int p);
static int key_right_for(const std::string& action);
extern "C" int engine_entity_player_of(int s);
/* a script of a player without the mouse does not hear it (host/players.inl) */
static bool input_mouse() { const int s = input_scope(); return s == -1 || s == 1 || s == 2; }
static int input_key(int vk, int scope);
static int script_player();
static int player_script(int handle, int p);
static void player_scripts_drop(int handle);
static int players_main_camera();
static void players_tick();
static void players_scene();
static void players_play_hook(bool on);
static void players_settings_reset();
static void players_settings_save(std::ostream& f);
static bool players_settings_line(const std::string& line);
static int split_list(int* who);
/* host/looks.inl */
#include "look_math.h"
static void looks_play_hook();
static void looks_settings_reset();
static void looks_settings_save(std::ostream& f);
static bool looks_settings_line(const std::string& line);
static const float* look_now(int part, float ex, float ey, float ez);
static void action_load();
static void action_reset();
static void action_play_hook(bool on);
static bool action_known(const std::string& name);

/* Start of a frame: clear the one-frame edges, as engine_pump does. */
extern "C" void engine_input_begin_frame() {
    for (int i = 0; i < 3; ++i) { g.mousePressed[i] = false; g.mouseReleased[i] = false; }
    for (int i = 0; i < 256; ++i) { g.keyPressed[i] = false; g.keyReleased[i] = false; }
    g.mouseWheelAccum = 0;
}
extern "C" void engine_input_key(int vk, int down) {
    if (vk < 0 || vk >= 256) return;
    if (down && !g.keyDown[vk]) g.keyPressed[vk] = true;
    if (!down && g.keyDown[vk]) g.keyReleased[vk] = true;
    g.keyDown[vk] = down != 0;
}
extern "C" void engine_input_mouse(int x, int y) { g.mouseX = x; g.mouseY = y; }
extern "C" void engine_input_button(int b, int down) {
    if (b < 0 || b >= 3) return;
    if (down && !g.mouseDown[b]) g.mousePressed[b] = true;
    if (!down && g.mouseDown[b]) g.mouseReleased[b] = true;
    g.mouseDown[b] = down != 0;
}
extern "C" void engine_input_wheel(int notches) { g.mouseWheelAccum += notches; }

/* What a compiled script or extension is called. */
#ifdef _WIN32
static const char* kScriptBinExt = ".dll";
#else
static const char* kScriptBinExt = ".so";
#endif

/* Thread-local trust while an extension entry point runs.
   0 = host / unmarked scripts (unrestricted)
   1 = sandboxed extension
   2 = full-permission extension */
static thread_local int g_ext_tls_trust = 0;
extern "C" void engine_log(const char* msg);

/* Key-split slots inside engine.dll (magic + 16 payload bytes each).
   Strong uses ksplit; Secure uses both (triple split with the .exe trailer). */
extern "C" uint8_t g_eyescire_ksplit[32] = {
    0xE5, 0xC1, 0x7E, 0x5B, 0xA1, 0x70, 0xD3, 0x29,
    0x4F, 0x8C, 0x12, 0x6E, 0xB0, 0x3D, 0x9A, 0x55,
    0xA5, 0xA5, 0xA5, 0xA5, 0xA5, 0xA5, 0xA5, 0xA5,
    0xA5, 0xA5, 0xA5, 0xA5, 0xA5, 0xA5, 0xA5, 0xA5
};
extern "C" uint8_t g_eyescire_ksplit2[32] = {
    0x3C, 0x9E, 0xA1, 0x7D, 0x52, 0xF0, 0x18, 0xB6,
    0x84, 0x2D, 0x67, 0xE1, 0x0B, 0xC5, 0x49, 0x7A,
    0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A,
    0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A
};

/* Rich text in game UI words ([b], [i], [color=..], [size=N], [img=..]);
   ui_richtext.inl. Only on while game UI draws (engine_rich_set). */
static int g_richOn = 0;
static bool rich_box(int x, int y, int w, int h, const char* s, int r, int g_, int b, int ha, int va, int wrap);
static bool rich_width(const char* s, int* out);
static bool rich_size(const char* s, int wrapW, int* outW, int* outH);
static int text_ascent_now();
#include "content_crypt.inl"
#include "mem_module.inl"
#include "gamepad.inl"

/* Resolve / free a DllEntry whether it is a real module or mapped from memory. */
static void* dll_entry_sym(const DllEntry& e, const char* sym) {
#ifdef _WIN32
    if (e.mem) return mem_module::sym((mem_module::Module*)e.mem, sym);
    return e.real ? (void*)GetProcAddress(e.real, sym) : nullptr;
#else
    return e.real ? (void*)GetProcAddress(e.real, sym) : nullptr;
#endif
}
static const void* dll_entry_base(const DllEntry& e) {
#ifdef _WIN32
    if (e.mem) return mem_module::module_base((mem_module::Module*)e.mem);
#endif
    return (const void*)e.real;
}
static void dll_entry_free(const DllEntry& e) {
#ifdef _WIN32
    if (e.mem) { mem_module::free_((mem_module::Module*)e.mem); return; }
#endif
    if (e.real) FreeLibrary(e.real);
}

static int ext_sandboxed_active() {
    return g_ext_tls_trust == 1 ? 1 : 0;
}

static int ext_block(const char* what) {
    if (!ext_sandboxed_active()) return 0;
    char buf[256];
    std::snprintf(buf, sizeof(buf), "[ext] blocked %s (sandboxed; grant Full permission)", what ? what : "api");
    engine_log(buf);
    return 1;
}

/* 1 if path is under the open project root (no project => not in project). */
static int ext_path_in_project(const char* path) {
    if (!path || !*path) return 0;
    if (!g.projLoaded || g.projRoot.empty()) return 0;
    std::error_code ec;
    fs::path abs = fs::weakly_canonical(fs::path(path), ec);
    if (ec) abs = fs::absolute(fs::path(path), ec);
    fs::path root = fs::weakly_canonical(fs::path(g.projRoot), ec);
    if (ec) root = fs::absolute(fs::path(g.projRoot), ec);
    std::string a = abs.string();
    std::string r = root.string();
    for (char& c : a) if (c == '/') c = '\\';
    for (char& c : r) if (c == '/') c = '\\';
    while (!a.empty() && (a.back() == '\\')) a.pop_back();
    while (!r.empty() && (r.back() == '\\')) r.pop_back();
    if (r.empty()) return 0;
    if (_stricmp(a.c_str(), r.c_str()) == 0) return 1;
    if (a.size() > r.size() && _strnicmp(a.c_str(), r.c_str(), (int)r.size()) == 0) {
        char sep = a[r.size()];
        if (sep == '\\' || sep == '/') return 1;
    }
    return 0;
}

/* Start a program and return without waiting (unlike engine_run_command).
 * 1 if it started. */
#ifdef _WIN32
extern "C" int engine_launch(const char* cmd_line, const char* cwd) {
    if (ext_block("engine_launch")) return 0;
    if (!cmd_line || !*cmd_line) return 0;
    std::string cmd = cmd_line;
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                             (cwd && *cwd) ? cwd : nullptr, &si, &pi);
    if (!ok) return 0;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
}

/* A requested client size bigger than the desktop is shrunk to fit, keeping
   the aspect ratio, so a 3840x2160 play size cannot open past the monitor. */
static void clamp_window_to_work(int& w, int& h) {
    RECT work{};
    if (!SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0)) return;
    int maxW = work.right - work.left;
    int maxH = work.bottom - work.top;
    if (maxW < 640 || maxH < 360) return;
    RECT rc{ 0, 0, w, h };
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    int fw = rc.right - rc.left;
    int fh = rc.bottom - rc.top;
    if (fw <= maxW && fh <= maxH) return;
    double sx = (double)maxW / (double)fw;
    double sy = (double)maxH / (double)fh;
    double s = sx < sy ? sx : sy;
    w = (int)(w * s);
    h = (int)(h * s);
    if (w < 640) w = 640;
    if (h < 360) h = 360;
}

extern "C" int engine_init(int w, int h, const char* title) {
    if (g.hwnd) return 1;
    clamp_window_to_work(w, h);

#ifdef _WIN32
    /* Script/extension DLLs must be built with emulated TLS so protected games
       can map them from memory (see mem_module.inl). NexaC forwards
       NEXA_CXXFLAGS to the compiler; set it for every NexaC child we spawn,
       without dropping any flags the user already set. */
    {
        char cur[1024] = {};
        GetEnvironmentVariableA("NEXA_CXXFLAGS", cur, sizeof(cur));
        std::string flags = cur;
        if (flags.find("-femulated-tls") == std::string::npos) {
            if (!flags.empty()) flags += " ";
            flags += "-femulated-tls";
            SetEnvironmentVariableA("NEXA_CXXFLAGS", flags.c_str());
        }
    }
#endif

    /* boot GDI+ once -- needed for PNG/JPG image loading */
    if (g.gdiplusToken == 0) {
        Gdiplus::GdiplusStartupInput gpsi;
        Gdiplus::GdiplusStartup(&g.gdiplusToken, &gpsi, nullptr);
    }

    g.hinst   = GetModuleHandleA(nullptr);
    g.width   = w;
    g.height  = h;
    g.entities.assign(kEntityMax, Entity{});

    window_icon_load();

    WNDCLASSEXA wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = wnd_proc;
    wc.hInstance     = g.hinst;
    wc.lpszClassName = kClassName;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.hIcon         = g_windowIconBig;
    wc.hIconSm       = g_windowIconSmall;
    wc.style         = CS_OWNDC;
    RegisterClassExA(&wc);

    RECT rc{ 0, 0, w, h };
    DWORD style = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
    AdjustWindowRect(&rc, style, FALSE);

    g.hwnd = CreateWindowA(
        kClassName, title ? title : "Eyescire", style,
        CW_USEDEFAULT, CW_USEDEFAULT,
        rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, g.hinst, nullptr);
    if (!g.hwnd) {
        window_icon_free();
        return 0;
    }
    DragAcceptFiles(g.hwnd, TRUE);

    HDC windowDC = GetDC(g.hwnd);
    g.backDC      = CreateCompatibleDC(windowDC);
    g.backBmp     = make_back_bitmap(windowDC, w, h);
    g.oldBackBmp  = (HBITMAP)SelectObject(g.backDC, g.backBmp);
    ReleaseDC(g.hwnd, windowDC);

    rebuild_font();

    /* 1 ms scheduler ticks while we run: the frame limiter sleeps off each
     * frame's remainder, and at the default ~15.6 ms granularity a 60 fps
     * target lands near 40 fps. Paired with timeEndPeriod in engine_shutdown. */
    timeBeginPeriod(1);

    QueryPerformanceFrequency(&g.perfFreq);
    QueryPerformanceCounter(&g.perfStart);

    HBRUSH br = CreateSolidBrush(RGB(24, 26, 32));
    RECT frc{ 0, 0, g.width, g.height };
    FillRect(g.backDC, &frc, br);
    DeleteObject(br);

    update_display_layout();
    return 1;
}

extern "C" void engine_tilemap_destroy();

extern "C" void engine_music_stop();
static void sfx_tick();
static void part_tick();
static void part_reset();
static void sfx_on_scene_loaded();
static void sfx_shutdown();
static void env_step(float dt);
static void env_reset();
static void glass_on_scene_load();
static void env_apply_day();
static void env_save_header(std::ostream& f);
static int  env_try_load_line(const std::string& line);
static std::string g_settingsBase;   /* scene settings as last seen by undo */
static bool g_settingsBaseOk = false;
static std::string scene_settings_text();
static void scene_settings_apply(const std::string& text);
static std::string ui_theme_text();                       /* ui_style.inl */
static void ui_theme_apply_text(const std::string& text);
static void mcp_tick();
static void mcp_shutdown();

extern "C" void engine_shutdown() {
    save_quit_hook();
    mcp_shutdown();
    engine_music_stop();
    sfx_shutdown();
    engine_tilemap_destroy();
    engine_physics_end();

    player_scripts_drop(-1);
    for (auto& kv : g.dlls) {
        engine_content_guard_unwatch(dll_entry_base(kv.second));
        dll_entry_free(kv.second);
    }
    g.dlls.clear();
    g.dllByPath.clear();
    g.dllIsExt.clear();
    g.dllExtFull.clear();
    content_temps_cleanup();

    for (auto& kv : g.images) {
        delete kv.second.bmp;
    }
    g.images.clear();

    round_gfx_drop();
    timeEndPeriod(1);
    if (g.gdiplusToken != 0) {
        Gdiplus::GdiplusShutdown(g.gdiplusToken);
        g.gdiplusToken = 0;
    }

    release_fonts();
    if (g.backDC && g.oldBackBmp) {
        SelectObject(g.backDC, g.oldBackBmp);
        g.oldBackBmp = nullptr;
    }
    if (g.backBmp) { DeleteObject(g.backBmp); g.backBmp = nullptr; }
    if (g.backDC)  { DeleteDC(g.backDC);     g.backDC  = nullptr; }
    release_front_buffer();
    if (g.letterboxBrush) {
        DeleteObject(g.letterboxBrush);
        g.letterboxBrush = nullptr;
    }
    if (g.hwnd)    { DestroyWindow(g.hwnd);  g.hwnd    = nullptr; }
    window_icon_free();
}

extern "C" int engine_pump() {
    for (int i = 0; i < 3; ++i) {
        g.mousePressed[i]  = false;
        g.mouseReleased[i] = false;
    }
    g.mouseWheelAccum = 0;
    for (int i = 0; i < 256; ++i) {
        g.keyPressed[i]  = false;
        g.keyReleased[i] = false;
    }
    MSG msg;
    while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
        if (g.quit) break;
    }
    content_guard_tick();
    pad_poll();
    if (!g.quit) mcp_tick();
    players_tick();
    action_tick();
    return g.quit ? 0 : 1;
}

namespace r3d { void overlay_present(); void ent_maps_invalidate(); }

static HDC g_putDC = nullptr;
static bool win_put_begin() {
    GdiFlush();
    g_putDC = GetDC(g.hwnd);
    return g_putDC != nullptr;
}
static void win_put(int x, int y, int w, int h) { BitBlt(g_putDC, x, y, w, h, g.backDC, x, y, SRCCOPY); }
static void win_put_end() { ReleaseDC(g.hwnd, g_putDC); }
#include "present.inl"

extern "C" void engine_present() {
    if (!g.hwnd || !g.backDC) return;
    anim_tick();
    sfx_tick();
    part_tick();
    r3d::overlay_present();
    int glWaited = g_glPresented;
    g_glPresented = 0;
    round_gfx_drop();
    if (present_changes()) {
        if (g_vsync && !glWaited) DwmFlush();
        return;
    }
    compose_frame();
    if (!g.frontDC) return;
    HDC windowDC = GetDC(g.hwnd);
    const bool hole = g_viewHole && g.clientW == g.width && g.clientH == g.height
                      && g_viewW > 0 && g_viewH > 0;
    if (!hole) {
        BitBlt(windowDC, 0, 0, g.clientW, g.clientH, g.frontDC, 0, 0, SRCCOPY);
    } else {
        /* Leave the 3D child window uncovered. Paint the chrome around it. */
        int x = g_viewX, y = g_viewY, w = g_viewW, h = g_viewH;
        if (y > 0)
            BitBlt(windowDC, 0, 0, g.clientW, y, g.frontDC, 0, 0, SRCCOPY);
        if (y + h < g.clientH)
            BitBlt(windowDC, 0, y + h, g.clientW, g.clientH - (y + h), g.frontDC, 0, y + h, SRCCOPY);
        if (x > 0)
            BitBlt(windowDC, 0, y, x, h, g.frontDC, 0, y, SRCCOPY);
        if (x + w < g.clientW)
            BitBlt(windowDC, x + w, y, g.clientW - (x + w), h, g.frontDC, x + w, y, SRCCOPY);
    }
    ReleaseDC(g.hwnd, windowDC);
    if (g_vsync && !glWaited) DwmFlush();
}

extern "C" int  engine_window_w() { return g.width; }
extern "C" int  engine_window_h() { return g.height; }
extern "C" void engine_set_title(const char* title) {
    if (g.hwnd && title) SetWindowTextA(g.hwnd, title);
}

static void resize_back_buffer(int w, int h) {
    if (!g.hwnd || !g.backDC || w < 320 || h < 240) return;
    round_gfx_drop();
    g.width = w;
    g.height = h;
    if (g.oldBackBmp) SelectObject(g.backDC, g.oldBackBmp);
    if (g.backBmp) { DeleteObject(g.backBmp); g.backBmp = nullptr; }
    HDC hdc = GetDC(g.hwnd);
    g.backBmp = make_back_bitmap(hdc, w, h);
    g.oldBackBmp = (HBITMAP)SelectObject(g.backDC, g.backBmp);
    ReleaseDC(g.hwnd, hdc);
    release_front_buffer();
}

extern "C" int engine_resize(int w, int h) {
    if (!g.hwnd || w < 320 || h < 240) return 0;
    if (!g.fullscreen) clamp_window_to_work(w, h);
    if (g.width == w && g.height == h) return 1;
    if (g.fullscreen) {
        resize_back_buffer(w, h);
        update_display_layout();
        return 1;
    }
    resize_back_buffer(w, h);
    DWORD style = (DWORD)GetWindowLong(g.hwnd, GWL_STYLE);
    RECT rc{ 0, 0, w, h };
    AdjustWindowRect(&rc, style, FALSE);
    SetWindowPos(g.hwnd, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    update_display_layout();
    return 1;
}

/* Window client size in pixels, and a back buffer resize that leaves the window
   alone: a host that lays itself out to the window (the editor) calls
   engine_fit_buffer(client w, h) so nothing is stretched. */
/* Mouse lock, for look-around cameras: the cursor is hidden and held where it
   was, and engine_mouse_lock_poll() (once a frame) collects how far it tried to
   move, so a drag is never stopped by the window or screen edge. Unlocking
   shows the cursor again at the same spot. */
static bool  g_mouseLocked = false;
static POINT g_mouseLockAt{};
static int   g_mouseLockDx = 0, g_mouseLockDy = 0;

extern "C" void engine_mouse_lock(int on) {
    const bool want = on != 0;
    if (want == g_mouseLocked || (want && g_inputHeld)) return;
    g_mouseLocked = want;
    g_mouseLockDx = g_mouseLockDy = 0;
    g_rawDx = g_rawDy = 0;
    if (want) {
        GetCursorPos(&g_mouseLockAt);
        if (g.hwnd) {
            SetCapture(g.hwnd);
            raw_mouse_enable(g.hwnd, true);
        }
        ShowCursor(FALSE);
    } else {
        raw_mouse_enable(g.hwnd, false);
        SetCursorPos(g_mouseLockAt.x, g_mouseLockAt.y);
        ShowCursor(TRUE);
        if (!g.mouseDown[0]) ReleaseCapture();
    }
}
extern "C" int engine_mouse_locked() { return g_mouseLocked ? 1 : 0; }
extern "C" void engine_mouse_lock_poll() {
    if (!input_mouse()) return;   /* another player's */
    g_mouseLockDx = g_mouseLockDy = 0;
    if (!g_mouseLocked) return;
    if (g_rawMouse) {
        raw_mouse_take(g_mouseLockDx, g_mouseLockDy);
        POINT p{};
        if (GetCursorPos(&p) && (p.x != g_mouseLockAt.x || p.y != g_mouseLockAt.y))
            SetCursorPos(g_mouseLockAt.x, g_mouseLockAt.y);
        return;
    }
    POINT p{};
    if (!GetCursorPos(&p)) return;
    g_mouseLockDx = p.x - g_mouseLockAt.x;
    g_mouseLockDy = p.y - g_mouseLockAt.y;
    if (g_mouseLockDx != 0 || g_mouseLockDy != 0) SetCursorPos(g_mouseLockAt.x, g_mouseLockAt.y);
}
extern "C" int engine_mouse_lock_dx() { return input_mouse() ? g_mouseLockDx : 0; }
extern "C" int engine_mouse_lock_dy() { return input_mouse() ? g_mouseLockDy : 0; }

/* A font file next to the program (fonts/Roboto-Regular.ttf), for this process
   only. Afterwards eng_set_font finds it by its family name. */
extern "C" int engine_font_add(const char* path) {
    if (!path || !*path) return 0;
    int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, nullptr, 0);
    if (n <= 0) return 0;
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path, -1, w.data(), n);
    return AddFontResourceExW(w.c_str(), 0x10 /* FR_PRIVATE */, nullptr) > 0 ? 1 : 0;
}

/* The program draws its own title bar from here on. */
extern "C" void engine_window_own_caption(int on) {
    if (!g.hwnd || g_ownCaption == (on != 0)) return;
    g_ownCaption = on != 0;
    SetWindowPos(g.hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}
/* The part of the strip that moves the window (back-buffer pixels). */
extern "C" void engine_window_drag_area(int x, int y, int w, int h) {
    g_captionDrag = RECT{ x, y, x + w, y + h };
}
extern "C" int engine_window_maximized() { return g.hwnd && IsZoomed(g.hwnd) ? 1 : 0; }
/* 0 minimize, 1 maximize or restore */
extern "C" void engine_window_command(int what) {
    if (!g.hwnd) return;
    if (what == 0) ShowWindow(g.hwnd, SW_MINIMIZE);
    else ShowWindow(g.hwnd, IsZoomed(g.hwnd) ? SW_RESTORE : SW_MAXIMIZE);
}
/* 0 arrow, 1 left-right, 2 up-down, 3 text, 4 hand */
extern "C" void engine_cursor(int kind) {
    if (kind == g_cursorKind) return;
    g_cursorKind = kind;
    POINT pt{};
    if (GetCursorPos(&pt) && WindowFromPoint(pt) == g.hwnd) SetCursor(cursor_for(kind));
}

extern "C" int engine_client_w() { return g.clientW; }
extern "C" int engine_client_h() { return g.clientH; }
extern "C" int engine_fit_buffer(int w, int h) {
    if (!g.hwnd || w < 320 || h < 240) return 0;
    if (g.width == w && g.height == h) return 1;
    resize_back_buffer(w, h);
    update_display_layout();
    return 1;
}

extern "C" void engine_set_fullscreen(int on) {
    if (!g.hwnd) return;
    const bool want = (on != 0);
    if (want == g.fullscreen) return;

    if (want) {
        g.savedWindowStyle = GetWindowLong(g.hwnd, GWL_STYLE);
        GetWindowRect(g.hwnd, &g.savedWindowRect);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoA(MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowLong(g.hwnd, GWL_STYLE,
                      g.savedWindowStyle & ~(WS_CAPTION | WS_THICKFRAME | WS_SYSMENU |
                                             WS_MINIMIZEBOX | WS_MAXIMIZEBOX));
        SetWindowPos(g.hwnd, HWND_TOP,
                     mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        g.fullscreen = true;
    } else {
        SetWindowLong(g.hwnd, GWL_STYLE, g.savedWindowStyle);
        SetWindowPos(g.hwnd, nullptr,
                     g.savedWindowRect.left, g.savedWindowRect.top,
                     g.savedWindowRect.right - g.savedWindowRect.left,
                     g.savedWindowRect.bottom - g.savedWindowRect.top,
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        g.fullscreen = false;
    }
    release_front_buffer();
    update_display_layout();
}

extern "C" int engine_fullscreen() {
    return g.fullscreen ? 1 : 0;
}

extern "C" void engine_set_letterbox(int on) {
    g.letterboxEnabled = (on != 0);
    release_front_buffer();
    update_display_layout();
}

extern "C" int engine_letterbox() {
    return g.letterboxEnabled ? 1 : 0;
}

extern "C" void engine_enable_letterbox() {
    engine_set_letterbox(1);
}

extern "C" void engine_disable_letterbox() {
    engine_set_letterbox(0);
}

/* ============================================================ */
/*  Drawing                                                     */
/* ============================================================ */


/* The editor fills and strokes hundreds of rectangles a frame. Creating and
   destroying a GDI brush or pen per call was most of that cost. The stock
   DC brush and pen take their color from the DC, so nothing is allocated. */
static HBRUSH fill_brush(int r, int g_, int b) {
    SetDCBrushColor(g.backDC, RGB(r, g_, b));
    return (HBRUSH)GetStockObject(DC_BRUSH);
}

#include "soft_draw.inl"

extern "C" void engine_clear(int r, int g_, int b) {
    g_frameClearR = r;
    g_frameClearG = g_;
    g_frameClearB = b;
    if (!g.backDC) return;
    if (soft_rect(0, 0, g.width, g.height, r, g_, b)) return;
    RECT rc{ 0, 0, g.width, g.height };
    FillRect(g.backDC, &rc, fill_brush(r, g_, b));
}

extern "C" void engine_fill_rect(int x, int y, int w, int h, int r, int g_, int b) {
    if (!g.backDC || w <= 0 || h <= 0) return;
    if (soft_rect(x, y, w, h, r, g_, b)) return;
    clip_hold();
    RECT rc{ x, y, x + w, y + h };
    FillRect(g.backDC, &rc, fill_brush(r, g_, b));
}

extern "C" void engine_outline_rect(int x, int y, int w, int h, int thickness, int r, int g_, int b) {
    if (!g.backDC || w <= 0 || h <= 0 || thickness <= 0) return;
    clip_hold();
    if (thickness > w / 2 + 1) thickness = w / 2 + 1;
    if (thickness > h / 2 + 1) thickness = h / 2 + 1;
    if (g.backBits) {
        soft_rect(x, y, w, thickness, r, g_, b);
        soft_rect(x, y + h - thickness, w, thickness, r, g_, b);
        soft_rect(x, y + thickness, thickness, h - 2 * thickness, r, g_, b);
        soft_rect(x + w - thickness, y + thickness, thickness, h - 2 * thickness, r, g_, b);
        return;
    }
    HBRUSH br = fill_brush(r, g_, b);
    RECT top{ x, y, x + w, y + thickness };
    RECT bot{ x, y + h - thickness, x + w, y + h };
    RECT lft{ x, y + thickness, x + thickness, y + h - thickness };
    RECT rgt{ x + w - thickness, y + thickness, x + w, y + h - thickness };
    FillRect(g.backDC, &top, br);
    FillRect(g.backDC, &bot, br);
    FillRect(g.backDC, &lft, br);
    FillRect(g.backDC, &rgt, br);
}

extern "C" void engine_line(int x0, int y0, int x1, int y1, int r, int g_, int b) {
    if (!g.backDC) return;
    clip_hold();
    SetDCPenColor(g.backDC, RGB(r, g_, b));
    HPEN pen = (HPEN)GetStockObject(DC_PEN);
    HGDIOBJ old = SelectObject(g.backDC, pen);
    MoveToEx(g.backDC, x0, y0, nullptr);
    LineTo(g.backDC, x1, y1);
    LineTo(g.backDC, x1 + 1, y1);
    SelectObject(g.backDC, old);
}

extern "C" void engine_pixel(int x, int y, int r, int g_, int b) {
    if (!g.backDC) return;
    SetPixel(g.backDC, x, y, RGB(r, g_, b));
}

static std::wstring spin_wide(const char* s) {
    if (!s || !s[0]) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 1) n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
    if (n <= 1) return L"";
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    if (w.size() > 1 && w[0] == L'\0') {
        MultiByteToWideChar(CP_ACP, 0, s, -1, w.data(), n);
    }
    if (!w.empty() && w.back() == L'\0') w.pop_back();
    return w;
}

static void spin_text(int x, int y, int w, int h, const char* s, int r, int g_, int b, int ha, int va, int boxed) {
    if (!g.backDC || !s || !s[0]) return;
    std::wstring ws = spin_wide(s);
    if (ws.empty()) return;
    std::string face = g.fontFace.empty() ? std::string("Consolas") : g.fontFace;
    std::wstring wface = spin_wide(face.c_str());
    Gdiplus::Graphics gfx(g.backDC);
    gfx.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    spin_prepend(&gfx);
    Gdiplus::FontFamily fam(wface.c_str());
    Gdiplus::FontFamily fallback(L"Arial");
    const Gdiplus::FontFamily* use = fam.IsAvailable() ? &fam : &fallback;
    int style = g.fontBold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular;
    if (g.fontItalic) style |= Gdiplus::FontStyleItalic;
    float px = (float)g.fontSize;
    if (px < 6.f) px = 6.f;
    Gdiplus::Font font(use, px, style, Gdiplus::UnitPixel);
    if (font.GetLastStatus() != Gdiplus::Ok) return;
    Gdiplus::SolidBrush brush(Gdiplus::Color(255, (BYTE)r, (BYTE)g_, (BYTE)b));
    if (!boxed) {
        gfx.DrawString(ws.c_str(), -1, &font, Gdiplus::PointF((Gdiplus::REAL)x, (Gdiplus::REAL)y), &brush);
        return;
    }
    Gdiplus::StringFormat fmt;
    if (ha == 1) fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
    else if (ha == 2) fmt.SetAlignment(Gdiplus::StringAlignmentFar);
    else fmt.SetAlignment(Gdiplus::StringAlignmentNear);
    if (va == 1) fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    else if (va == 2) fmt.SetLineAlignment(Gdiplus::StringAlignmentFar);
    else fmt.SetLineAlignment(Gdiplus::StringAlignmentNear);
    Gdiplus::RectF rc((Gdiplus::REAL)x, (Gdiplus::REAL)y, (Gdiplus::REAL)w, (Gdiplus::REAL)h);
    gfx.DrawString(ws.c_str(), -1, &font, rc, &fmt, &brush);
}

static std::wstring utf8_to_wide(const char* s) {
    if (!s || !*s) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring ws((size_t)(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, &ws[0], n - 1);
    return ws;
}

/* Labels the way GDI drew them. An editor frame writes hundreds of words, the
   same ones in the same places nearly every time, and each is a trip through
   the kernel. Letters over one flat color always come out as the same pixels,
   so those are kept (font, both colors and words in the key) and copied. Over
   anything else (a picture, a gradient) GDI draws them as before. */
struct TextPix { int dx = 0, dy = 0, w = 0, h = 0; std::vector<uint32_t> px; };
static std::unordered_map<std::string, TextPix> g_textPix;
static std::unordered_map<std::string, int> g_textWide;
static size_t g_textPixBytes = 0;
static void text_cache_clear() { g_textPix.clear(); g_textWide.clear(); g_textPixBytes = 0; }

static void text_key(std::string& k, const int* v, int n, const char* s) {
    k.assign((const char*)v, sizeof(int) * (size_t)n);
    const HFONT f = g.font;
    const int mix[4] = { g.fontSize, g.fontBold, g.fontItalic, g.fontClear };
    k.append((const char*)&f, sizeof f);
    k.append((const char*)mix, sizeof mix);
    k.append(g.fontFace);
    k.push_back('|');
    k.append(s);
}

/* width of a line in the current font */
static int text_wide(const char* s) {
    static std::string k;
    const int kind = 0;
    text_key(k, &kind, 1, s);
    auto it = g_textWide.find(k);
    if (it != g_textWide.end()) return it->second;
    SIZE sz{};
    GetTextExtentPoint32A(g.backDC, s, (int)strlen(s), &sz);
    if (g_textWide.size() > 8000) g_textWide.clear();
    g_textWide[k] = sz.cx;
    return sz.cx;
}

/* kind 0: a line at x, y. 1: wrapped in the box. 2: aligned in the box.
   draw: the plain GDI way. */
template <class Draw>
static void text_pix(int kind, int x, int y, int w, int h, const char* s, int r, int g_, int b, int ha, int va, Draw draw) {
    if (!g.backBits || g.backDC != g.bitsDC || !*s || (kind && (size_t)w * h > 60000)) { draw(); return; }
    int rx = x, ry = y, rw = w, rh = h;
    if (kind == 0) {
        /* room for letters that lean out of their cell */
        const int pad = 2 + g.fontSize / 6;
        rx = x - pad; rw = text_wide(s) + 2 * pad; rh = engine_text_height();
    }
    int x0 = std::max(rx, 0), y0 = std::max(ry, 0), x1 = std::min(rx + rw, g.backW), y1 = std::min(ry + rh, g.backH);
    if (g_clipBox.on) {
        x0 = std::max(x0, g_clipBox.x0); y0 = std::max(y0, g_clipBox.y0);
        x1 = std::min(x1, g_clipBox.x1); y1 = std::min(y1, g_clipBox.y1);
    }
    if (x0 >= x1 || y0 >= y1) return;
    gdip_flush();
    GdiFlush();
    const uint32_t under = g.backBits[(size_t)y0 * g.backW + x0];
    for (int yy = y0; yy < y1; ++yy) {
        const uint32_t* row = g.backBits + (size_t)yy * g.backW;
        uint32_t off = 0;
        for (int xx = x0; xx < x1; ++xx) off |= row[xx] ^ under;
        if (off) { draw(); return; }
    }
    static std::string k;
    const int v[9] = { kind, kind ? w : 0, kind ? h : 0, ha, va, r, g_, b, (int)under };
    text_key(k, v, 9, s);
    auto it = g_textPix.find(k);
    if (it == g_textPix.end()) {
        draw();
        if (x0 != rx || y0 != ry || x1 != rx + rw || y1 != ry + rh) return;   /* cut off: not the whole label */
        GdiFlush();
        TextPix t;
        t.w = rw; t.h = rh;
        t.px.resize((size_t)rw * rh);
        for (int yy = 0; yy < rh; ++yy)
            std::memcpy(&t.px[(size_t)yy * rw], g.backBits + (size_t)(ry + yy) * g.backW + rx, (size_t)rw * 4);
        if (g_textPixBytes > (size_t)24 << 20) { g_textPix.clear(); g_textPixBytes = 0; }
        g_textPixBytes += t.px.size() * 4;
        g_textPix.emplace(k, std::move(t));
        return;
    }
    const TextPix& t = it->second;
    for (int yy = y0; yy < y1; ++yy)
        std::memcpy(g.backBits + (size_t)yy * g.backW + x0, &t.px[(size_t)(yy - ry) * rw + (x0 - rx)], (size_t)(x1 - x0) * 4);
}

extern "C" void engine_text(int x, int y, const char* s, int r, int g_, int b) {
    if (!g.backDC || !s) return;
    if (g_richOn && strchr(s, '[') && rich_box(x, y, 1 << 20, 1 << 20, s, r, g_, b, 0, 0, 0)) return;
    if (tfx_wants()) tfx_draw(0, x, y, 0, 0, s, 0, 0, 0);
    if (fabsf(g_spinDeg) >= 0.05f) {
        spin_text(x, y, 0, 0, s, r, g_, b, 0, 0, 0);
        return;
    }
    if (text_over_3d(0, x, y, 0, 0, s, (r << 16) | (g_ << 8) | b, 0, 0)) return;
    text_pix(0, x, y, 0, 0, s, r, g_, b, 0, 0, [&] {
        clip_hold();
        SetBkMode(g.backDC, TRANSPARENT);
        SetTextAlign(g.backDC, TA_LEFT | TA_TOP);
        SetTextColor(g.backDC, RGB(r, g_, b));
        std::wstring ws = utf8_to_wide(s);
        TextOutW(g.backDC, x, y, ws.c_str(), (int)ws.size());
    });
}

extern "C" void engine_text_box(int x, int y, int w, int h, const char* s, int r, int g_, int b) {
    if (!g.backDC || !s || w < 1 || h < 1) return;
    if (g_richOn && strchr(s, '[') && rich_box(x, y, w, h, s, r, g_, b, 0, 0, 1)) return;
    if (tfx_wants()) tfx_draw(1, x, y, w, h, s, 0, 0, 0);
    if (fabsf(g_spinDeg) >= 0.05f) {
        spin_text(x, y, w, h, s, r, g_, b, 0, 0, 1);
        return;
    }
    if (text_over_3d(1, x, y, w, h, s, (r << 16) | (g_ << 8) | b, 0, 0)) return;
    text_pix(1, x, y, w, h, s, r, g_, b, 0, 0, [&] {
        clip_hold();
        SetBkMode(g.backDC, TRANSPARENT);
        SetTextAlign(g.backDC, TA_LEFT | TA_TOP | TA_NOUPDATECP);
        SetTextColor(g.backDC, RGB(r, g_, b));
        RECT box{ x, y, x + w, y + h };
        std::wstring ws = utf8_to_wide(s);
        DrawTextW(g.backDC, ws.c_str(), (int)ws.size(), &box, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
    });
}

extern "C" void engine_text_box_align(int x, int y, int w, int h, const char* s,
                                     int r, int g_, int b, int ha, int va) {
    if (!g.backDC || !s || w < 1 || h < 1) return;
    if (g_richOn && strchr(s, '[') && rich_box(x, y, w, h, s, r, g_, b, ha, va, 1)) return;
    if (tfx_wants()) tfx_draw(2, x, y, w, h, s, ha, va, 0);
    if (fabsf(g_spinDeg) >= 0.05f) {
        spin_text(x, y, w, h, s, r, g_, b, ha, va, 1);
        return;
    }
    if (text_over_3d(2, x, y, w, h, s, (r << 16) | (g_ << 8) | b, ha, va)) return;
    clip_hold();
    SetBkMode(g.backDC, TRANSPARENT);
    SetTextAlign(g.backDC, TA_LEFT | TA_TOP | TA_NOUPDATECP);
    SetTextColor(g.backDC, RGB(r, g_, b));
    std::wstring ws = utf8_to_wide(s);
    UINT horiz = DT_LEFT;
    if (ha == 1) horiz = DT_CENTER;
    else if (ha == 2) horiz = DT_RIGHT;
    int yoff = 0;
    if (va != 0) {
        RECT measure{ 0, 0, w, h };
        DrawTextW(g.backDC, ws.c_str(), (int)ws.size(), &measure, DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX | horiz);
        int th = measure.bottom - measure.top;
        if (th < h) {
            if (va == 1) yoff = (h - th) / 2;
            else yoff = h - th;
        }
    }
    RECT box{ x, y + yoff, x + w, y + h };
    DrawTextW(g.backDC, ws.c_str(), (int)ws.size(), &box, DT_WORDBREAK | DT_TOP | DT_NOPREFIX | horiz);
}


extern "C" void engine_text_px(int x, int y, const char* s, int r, int g_, int b, int scale) {
    if (!g.backDC || !s) return;
    if (scale < 1) scale = 1;
    if (scale > 64) scale = 64;
    if (tfx_wants()) tfx_draw(3, x, y, 0, 0, s, 0, 0, scale);
    if (fabsf(g_spinDeg) >= 0.05f) {
        /* Hover / rotation is live: draw the pixels through GDI+ with the same
           spin transform the other text paths use, so the label turns with its widget. */
        Gdiplus::Graphics gfx(g.backDC);
        spin_prepend(&gfx);
        Gdiplus::SolidBrush brush(Gdiplus::Color(255, (BYTE)r, (BYTE)g_, (BYTE)b));
        pixel_font_walk(x, y, s, scale, [&](int px, int py, int sz) {
            gfx.FillRectangle(&brush, px, py, sz, sz);
        });
        /* GDI+ holds its drawing until flushed; GDI draws after this would
           otherwise paint over the rotated text. */
        gfx.Flush(Gdiplus::FlushIntentionSync);
        return;
    }
    HBRUSH brush = fill_brush(r, g_, b);
    pixel_font_walk(x, y, s, scale, [&](int px, int py, int sz) {
        RECT rc;
        rc.left = px;
        rc.top = py;
        rc.right = px + sz;
        rc.bottom = py + sz;
        FillRect(g.backDC, &rc, brush);
    });
}

extern "C" int engine_text_width(const char* s) {
    if (!g.backDC || !s) return 0;
    if (g_richOn && strchr(s, '[')) { int rw = 0; if (rich_width(s, &rw)) return rw; }
    return text_wide(s);
}

extern "C" int engine_text_height() {
    if (!g.backDC) return g.fontSize;
    return dc_font_metrics().tmHeight;
}

extern "C" int engine_text_box_height(const char* s, int w) {
    if (!g.backDC || !s || !*s || w < 1) return 0;
    int rh = 0;
    if (g_richOn && strchr(s, '[') && rich_size(s, w, nullptr, &rh)) return rh;
    std::wstring ws = utf8_to_wide(s);
    RECT box{ 0, 0, w, 0 };
    DrawTextW(g.backDC, ws.c_str(), (int)ws.size(), &box, DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX);
    return box.bottom - box.top;
}

extern "C" int engine_text_baseline_y(int rect_y, int rect_h) {
    // GDI TextOut and GDI+ DrawString both treat y as the top of the cell.
    // Center the ink (ascent), not the full cell, so unused descent does not lift the letters.
    int ink = g.fontSize;
    if (g.backDC) {
        const TEXTMETRICA& tm = dc_font_metrics();
        ink = tm.tmAscent;
        if (ink < 8) ink = tm.tmHeight;
    }
    return rect_y + (rect_h - ink) / 2;
}

extern "C" void engine_set_font_size(int px) {
    if (px < 6) px = 6;
    if (px > 160) px = 160;
    g.fontSize = px;
    rebuild_font();
}

extern "C" void engine_set_font(const char* face, int px) {
    g.fontClear = 0;
    if (face && *face) g.fontFace = face;
    if (!g_uiFontOverride.empty()) {
        std::string fam = font_family_for(g_uiFontOverride);
        if (!fam.empty()) g.fontFace = fam;
    }
    engine_set_font_size(px);
}

/* Game UI text: the same, drawn with ClearType natural. Grayscale hinting
   squeezes Segoe UI at small sizes (digits run together). */
extern "C" void engine_set_font_ui(const char* face, int px) {
    if (face && *face) g.fontFace = face;
    if (!g_uiFontOverride.empty()) {
        std::string fam = font_family_for(g_uiFontOverride);
        if (!fam.empty()) g.fontFace = fam;
    }
    g.fontClear = 1;
    engine_set_font_size(px);
}

extern "C" void engine_set_font_bold(int on) {
    g.fontBold = on ? 1 : 0;
    rebuild_font();
}
static void set_font_italic(int on) {
    g.fontItalic = on ? 1 : 0;
    rebuild_font();
}
static int text_ascent_now() {
    if (!g.backDC) return g.fontSize;
    int a = dc_font_metrics().tmAscent;
    return a > 0 ? a : g.fontSize;
}

extern "C" void engine_quit() {
    g.quit = true;
}

static void gdip_add_round_rect(Gdiplus::GraphicsPath& path, int x, int y, int w, int h, int rad) {
    if (w < 1 || h < 1) return;
    if (rad < 0) rad = 0;
    if (rad * 2 > w) rad = w / 2;
    if (rad * 2 > h) rad = h / 2;
    Gdiplus::Rect r(x, y, w, h);
    if (rad <= 0) {
        path.AddRectangle(r);
        return;
    }
    int d = rad * 2;
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
}

extern "C" void engine_fill_rect_a(int x, int y, int w, int h, int r, int g_, int b, int a) {
    if (!g.backDC || w <= 0 || h <= 0) return;
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    Gdiplus::Graphics gfx(g.backDC);
    Gdiplus::SolidBrush brush(Gdiplus::Color((BYTE)a, (BYTE)r, (BYTE)g_, (BYTE)b));
    gfx.FillRectangle(&brush, x, y, w, h);
}


extern "C" void engine_fill_round_a(int x, int y, int w, int h, int radius, int r, int g_, int b, int a) {
    if (!g.backDC || w <= 0 || h <= 0) return;
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    /* opaque: edge pixels solid (the old region fill covered x..x+w) */
    if (soft_round(x, y, w, h, radius, a >= 250 ? 0.5f : 0.f, 0.f, r, g_, b, a)) return;
    /* Opaque chrome is a solid round. GDI fills it in a fraction of the time
       an antialiased path takes, and the outline pass covers the corner. */
    if (a >= 250 && fabsf(g_spinDeg) < 0.05f) {
        clip_hold();
        int dia = radius * 2;
        if (dia < 1) dia = 1;
        HRGN rgn = CreateRoundRectRgn(x, y, x + w + 1, y + h + 1, dia, dia);
        if (!rgn) return;
        FillRgn(g.backDC, rgn, fill_brush(r, g_, b));
        DeleteObject(rgn);
        return;
    }
    Gdiplus::Graphics* gfx = round_gfx();
    if (!gfx) return;
    Gdiplus::GraphicsPath path;
    gdip_add_round_rect(path, x, y, w, h, radius);
    Gdiplus::SolidBrush brush(Gdiplus::Color((BYTE)a, (BYTE)r, (BYTE)g_, (BYTE)b));
    gfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    gfx->FillPath(&brush, &path);
    g_gdipDirty = 1;
}

extern "C" void engine_outline_round_a(int x, int y, int w, int h, int radius, int thickness, int r, int g_, int b, int a) {
    if (!g.backDC || w <= 0 || h <= 0 || thickness <= 0) return;
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    if (soft_round(x, y, w, h, radius, 0.f, (float)thickness, r, g_, b, a)) return;
    Gdiplus::Graphics* gfx = round_gfx();
    if (!gfx) return;
    Gdiplus::GraphicsPath path;
    gdip_add_round_rect(path, x, y, w, h, radius);
    Gdiplus::Pen pen(Gdiplus::Color((BYTE)a, (BYTE)r, (BYTE)g_, (BYTE)b), (Gdiplus::REAL)thickness);
    gfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    gfx->DrawPath(&pen, &path);
    g_gdipDirty = 1;
}

/* A wedge of a ring: radii r0..r1, from angle a0 to a1 in degrees (0 is up,
   clockwise). Radial menus draw their slices with it. */
extern "C" void engine_fill_ring_a(int cx, int cy, int r0, int r1, float a0, float a1, int r, int g_, int b, int a) {
    if (!g.backDC || r1 <= 0 || a <= 0) return;
    if (a > 255) a = 255;
    if (r0 < 0) r0 = 0;
    if (a1 < a0) std::swap(a0, a1);
    const bool full = a1 - a0 >= 359.9f;
    if (soft_ring(cx, cy, r0, r1, a0, a1, r, g_, b, a)) return;
    Gdiplus::Graphics* gfx = round_gfx();
    if (!gfx) return;
    Gdiplus::GraphicsPath path;
    /* GDI+ angles: 0 is right, clockwise */
    const float s0 = a0 - 90.f, sw = full ? 360.f : a1 - a0;
    path.AddArc((Gdiplus::REAL)(cx - r1), (Gdiplus::REAL)(cy - r1), (Gdiplus::REAL)(r1 * 2), (Gdiplus::REAL)(r1 * 2), s0, sw);
    if (r0 > 0) path.AddArc((Gdiplus::REAL)(cx - r0), (Gdiplus::REAL)(cy - r0), (Gdiplus::REAL)(r0 * 2), (Gdiplus::REAL)(r0 * 2), s0 + sw, -sw);
    else path.AddLine((Gdiplus::REAL)cx, (Gdiplus::REAL)cy, (Gdiplus::REAL)cx, (Gdiplus::REAL)cy);
    path.CloseFigure();
    Gdiplus::SolidBrush brush(Gdiplus::Color((BYTE)a, (BYTE)r, (BYTE)g_, (BYTE)b));
    gfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    gfx->FillPath(&brush, &path);
    g_gdipDirty = 1;
}

extern "C" void engine_bezier_aa(int x0, int y0, int cx0, int cy0, int cx1, int cy1, int x1, int y1, int thickness, int r, int g_, int b, int a) {
    if (!g.backDC || thickness <= 0) return;
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    Gdiplus::Graphics* gfx = round_gfx();
    if (!gfx) return;
    Gdiplus::Pen pen(Gdiplus::Color((BYTE)a, (BYTE)r, (BYTE)g_, (BYTE)b), (Gdiplus::REAL)thickness);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    gfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    gfx->DrawBezier(&pen, (Gdiplus::REAL)x0, (Gdiplus::REAL)y0,
                    (Gdiplus::REAL)cx0, (Gdiplus::REAL)cy0,
                    (Gdiplus::REAL)cx1, (Gdiplus::REAL)cy1,
                    (Gdiplus::REAL)x1, (Gdiplus::REAL)y1);
    g_gdipDirty = 1;
}

extern "C" void engine_text_aa(int x, int y, const char* s, int r, int g_, int b, int a) {
    (void)a;
    // GDI+ DrawString + Comic Sans collapses glyph advances (SIZE→STZE, SEED→SFEED).
    // The DC font is already CLEARTYPE_QUALITY, so TextOut is antialiased and spaced correctly.
    engine_text(x, y, s, r, g_, b);
}

extern "C" void engine_set_clip(int x, int y, int w, int h) {
    if (!g.backDC) return;
    round_gfx_drop();
    clip_stack_reset();
    if (g_clipRgn) DeleteObject(g_clipRgn);
    g_clipRgn = CreateRectRgn(x, y, x + w, y + h);
    g_clipBox = {x, y, x + w, y + h, true};
    SelectClipRgn(g.backDC, g_clipRgn);
}

extern "C" void engine_clip_push_rect(int x, int y, int w, int h) {
    if (!g.backDC || w < 1 || h < 1) return;
    if (g_clipDepth >= 8) return;
    round_gfx_drop();
    HRGN box = CreateRectRgn(x, y, x + w, y + h);
    if (!box) return;
    g_clipSaved[g_clipDepth] = g_clipRgn;
    g_clipBoxSaved[g_clipDepth] = g_clipBox;
    HRGN next = CreateRectRgn(0, 0, 1, 1);
    if (!next) {
        DeleteObject(box);
        g_clipSaved[g_clipDepth] = nullptr;
        return;
    }
    if (g_clipRgn) CombineRgn(next, g_clipRgn, box, RGN_AND);
    else CombineRgn(next, box, box, RGN_COPY);
    DeleteObject(box);
    g_clipRgn = next;
    if (g_clipBox.on)
        g_clipBox = {std::max(g_clipBox.x0, x), std::max(g_clipBox.y0, y),
                     std::min(g_clipBox.x1, x + w), std::min(g_clipBox.y1, y + h), true};
    else
        g_clipBox = {x, y, x + w, y + h, true};
    ++g_clipDepth;
    SelectClipRgn(g.backDC, g_clipRgn);
}

extern "C" void engine_clip_pop() {
    if (!g.backDC || g_clipDepth <= 0) return;
    round_gfx_drop();
    --g_clipDepth;
    if (g_clipRgn) DeleteObject(g_clipRgn);
    g_clipRgn = g_clipSaved[g_clipDepth];
    g_clipBox = g_clipBoxSaved[g_clipDepth];
    g_clipSaved[g_clipDepth] = nullptr;
    SelectClipRgn(g.backDC, g_clipRgn);
}

extern "C" void engine_clear_clip() {
    if (!g.backDC) return;
    round_gfx_drop();
    clip_stack_reset();
    if (g_clipRgn) {
        DeleteObject(g_clipRgn);
        g_clipRgn = nullptr;
    }
    g_clipBox.on = false;
    SelectClipRgn(g.backDC, nullptr);
}

/* ============================================================ */
/*  Images                                                      */
/* ============================================================ */

/* forward decl: the body lives in the project section below, but image loaders
 * (which sit higher in the file) need to call it to resolve "assets/foo.png"
 * style paths against the currently-open project root. */
static std::string asset_resolve(const std::string& s);
static std::string proj_relativise(const std::string& s);

/* forward declared above; this is the body */
extern "C" int engine_image_load(const char* path) {
    if (!path) return 0;
    std::string resolved = asset_resolve(path);
    Gdiplus::Bitmap* bmp = nullptr;
    if (engine_content_key_loaded()) {
        /* Protected game: one read, decrypted in memory. */
        auto bytes = content_read_bytes(resolved);
        if (bytes.empty()) return 0;
        HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes.empty() ? 1 : bytes.size());
        if (!h) return 0;
        void* p = GlobalLock(h);
        if (p && !bytes.empty()) std::memcpy(p, bytes.data(), bytes.size());
        if (p) GlobalUnlock(h);
        IStream* stream = nullptr;
        if (CreateStreamOnHGlobal(h, TRUE, &stream) != S_OK) {
            GlobalFree(h);
            return 0;
        }
        bmp = Gdiplus::Bitmap::FromStream(stream);
        stream->Release();
    } else {
        int wlen = MultiByteToWideChar(CP_UTF8, 0, resolved.c_str(), -1, nullptr, 0);
        if (wlen <= 0) return 0;
        std::wstring wpath((size_t)wlen, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, resolved.c_str(), -1, wpath.data(), wlen);
        bmp = new Gdiplus::Bitmap(wpath.c_str());
    }
    if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok) {
        delete bmp;
        return 0;
    }

    int id = g.nextImageId++;
    Image img;
    img.bmp = bmp;
    img.w = (int)bmp->GetWidth();
    img.h = (int)bmp->GetHeight();
    image_ensure_dib(img);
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

static Gdiplus::Graphics* image_gfx(Gdiplus::InterpolationMode filter) {
    Gdiplus::Graphics* gfx = round_gfx();
    if (!gfx) return nullptr;
    gfx->SetSmoothingMode(Gdiplus::SmoothingModeNone);
    gfx->SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    gfx->SetInterpolationMode(filter);
    gfx->SetCompositingMode(Gdiplus::CompositingModeSourceOver);
    gfx->SetCompositingQuality(Gdiplus::CompositingQualityHighSpeed);
    g_gdipDirty = 1;
    return gfx;
}

static const PixImage* pix_scaled(int id, Gdiplus::Bitmap* src, int w, int h, int mode);

extern "C" void engine_image_blit(int id, int x, int y) {
    auto it = g.images.find(id);
    if (it == g.images.end() || !g.backDC || !it->second.bmp) return;
    if (pix_ok() && pix_draw(pix_scaled(id, it->second.bmp, it->second.w, it->second.h, -2), x, y)) return;
    Gdiplus::Graphics* gfx = image_gfx(Gdiplus::InterpolationModeNearestNeighbor);
    if (!gfx) return;
    gfx->DrawImage(it->second.bmp, x, y, it->second.w, it->second.h);
}

extern "C" void engine_image_blit_scaled(int id, int x, int y, int w, int h) {
    auto it = g.images.find(id);
    if (it == g.images.end() || !g.backDC || !it->second.bmp) return;
    if (pix_ok() && pix_draw(pix_scaled(id, it->second.bmp, w, h, -1), x, y)) return;
    Gdiplus::Graphics* gfx = image_gfx(Gdiplus::InterpolationModeBilinear);
    if (!gfx) return;
    gfx->DrawImage(it->second.bmp, x, y, w, h);
}

/* A tinted icon is the same picture every frame. Build it once and blit the
   result, instead of running a color-matrix scale on every toolbar icon. */
static std::unordered_map<TintKey, Gdiplus::Bitmap*, TintHash> g_tintCache;

static bool pix_from_bitmap(Gdiplus::Bitmap* b, PixImage& out) {
    int w = (int)b->GetWidth(), h = (int)b->GetHeight();
    if (w <= 0 || h <= 0) return false;
    Gdiplus::BitmapData bd{};
    Gdiplus::Rect rc(0, 0, w, h);
    if (b->LockBits(&rc, Gdiplus::ImageLockModeRead, PixelFormat32bppPARGB, &bd) != Gdiplus::Ok) return false;
    out.w = w;
    out.h = h;
    out.px.resize((size_t)w * h);
    for (int y = 0; y < h; ++y)
        std::memcpy(&out.px[(size_t)y * w], (const uint8_t*)bd.Scan0 + (ptrdiff_t)y * bd.Stride, (size_t)w * 4);
    b->UnlockBits(&bd);
    return true;
}

/* src drawn at w x h the way image_gfx draws it on screen */
static const PixImage* pix_scaled(int id, Gdiplus::Bitmap* src, int w, int h, int mode) {
    TintKey key{ id, w, h, mode };
    auto found = g_pixCache.find(key);
    if (found != g_pixCache.end()) return &found->second;
    if (w <= 0 || h <= 0 || (size_t)w * h > (size_t)4096 * 4096) return nullptr;
    if (g_pixBytes > ((size_t)96 << 20)) pix_cache_clear();
    PixImage img;
    if (mode == -2 && (int)src->GetWidth() == w && (int)src->GetHeight() == h) {
        if (!pix_from_bitmap(src, img)) return nullptr;
    } else {
        Gdiplus::Bitmap scaled(w, h, PixelFormat32bppPARGB);
        {
            Gdiplus::Graphics gfx(&scaled);
            gfx.SetSmoothingMode(Gdiplus::SmoothingModeNone);
            gfx.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            gfx.SetInterpolationMode(mode == -2 ? Gdiplus::InterpolationModeNearestNeighbor
                                                : Gdiplus::InterpolationModeBilinear);
            gfx.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
            gfx.Clear(Gdiplus::Color(0, 0, 0, 0));
            gfx.DrawImage(src, 0, 0, w, h);
        }
        if (!pix_from_bitmap(&scaled, img)) return nullptr;
    }
    g_pixBytes += img.px.size() * 4;
    return &(g_pixCache[key] = std::move(img));
}

static void tint_cache_clear() {
    for (auto& kv : g_tintCache) delete kv.second;
    g_tintCache.clear();
    pix_cache_clear();
}

static void tint_cache_drop_id(int id) {
    pix_cache_drop_id(id);
    for (auto it = g_tintCache.begin(); it != g_tintCache.end(); ) {
        if (it->first.id == id) {
            delete it->second;
            it = g_tintCache.erase(it);
        } else ++it;
    }
}

static Gdiplus::Bitmap* tint_bitmap(int id, Gdiplus::Bitmap* src, int w, int h, int r, int g, int b) {
    TintKey key{ id, w, h, (r << 16) | (g << 8) | b };
    auto found = g_tintCache.find(key);
    if (found != g_tintCache.end()) return found->second;
    if (g_tintCache.size() > 512) {
        for (auto& kv : g_tintCache) delete kv.second;
        g_tintCache.clear();
    }

    /* Shrinking a 128 px glyph to 16-24 px: GDI+ bilinear only samples a 2x2
       neighborhood, so a 1.5 px stroke breaks into speckle. Average the whole
       source box for each output pixel instead (proper area filter). */
    int sw = (int)src->GetWidth(), sh = (int)src->GetHeight();
    if (sw > 0 && sh > 0 && w > 0 && h > 0 && w < sw && h < sh) {
        Gdiplus::Bitmap flat(sw, sh, PixelFormat32bppARGB);
        {
            Gdiplus::Graphics copy(&flat);
            copy.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
            copy.Clear(Gdiplus::Color(0, 0, 0, 0));
            copy.DrawImage(src, 0, 0, sw, sh);
        }
        Gdiplus::BitmapData sd{};
        Gdiplus::Rect srect(0, 0, sw, sh);
        if (flat.LockBits(&srect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &sd) != Gdiplus::Ok)
            return nullptr;
        auto* out = new Gdiplus::Bitmap(w, h, PixelFormat32bppPARGB);
        Gdiplus::BitmapData dd{};
        Gdiplus::Rect drect(0, 0, w, h);
        if (out->LockBits(&drect, Gdiplus::ImageLockModeWrite, PixelFormat32bppPARGB, &dd) != Gdiplus::Ok) {
            flat.UnlockBits(&sd);
            delete out;
            return nullptr;
        }
        const unsigned char* sp = static_cast<const unsigned char*>(sd.Scan0);
        unsigned char* dp = static_cast<unsigned char*>(dd.Scan0);
        for (int oy = 0; oy < h; ++oy) {
            int y0 = oy * sh / h, y1 = (oy + 1) * sh / h;
            if (y1 <= y0) y1 = y0 + 1;
            for (int ox = 0; ox < w; ++ox) {
                int x0 = ox * sw / w, x1 = (ox + 1) * sw / w;
                if (x1 <= x0) x1 = x0 + 1;
                unsigned long sumA = 0, sumR = 0, sumG = 0, sumB = 0;
                unsigned long n = 0;
                for (int yy = y0; yy < y1; ++yy) {
                    const unsigned char* row = sp + (size_t)yy * sd.Stride;
                    for (int xx = x0; xx < x1; ++xx, ++n) {
                        const unsigned char* p = row + (size_t)xx * 4; /* BGRA */
                        unsigned long pa = p[3];
                        sumB += p[0] * pa; sumG += p[1] * pa; sumR += p[2] * pa; sumA += pa;
                    }
                }
                unsigned int a = (unsigned int)(sumA / n);
                unsigned int cr = sumA ? (unsigned int)((sumR / sumA) * (unsigned long)r / 255) : 0;
                unsigned int cg = sumA ? (unsigned int)((sumG / sumA) * (unsigned long)g / 255) : 0;
                unsigned int cb = sumA ? (unsigned int)((sumB / sumA) * (unsigned long)b / 255) : 0;
                unsigned char* d = dp + (size_t)oy * dd.Stride + (size_t)ox * 4;
                d[0] = (unsigned char)(cb * a / 255); /* premultiplied BGRA */
                d[1] = (unsigned char)(cg * a / 255);
                d[2] = (unsigned char)(cr * a / 255);
                d[3] = (unsigned char)a;
            }
        }
        out->UnlockBits(&dd);
        flat.UnlockBits(&sd);
        g_tintCache[key] = out;
        return out;
    }

    auto* bmp = new Gdiplus::Bitmap(w, h, PixelFormat32bppPARGB);
    Gdiplus::Graphics gfx(bmp);
    gfx.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
    gfx.SetSmoothingMode(Gdiplus::SmoothingModeNone);
    gfx.SetCompositingMode(Gdiplus::CompositingModeSourceOver);
    gfx.Clear(Gdiplus::Color(0, 0, 0, 0));
    Gdiplus::ColorMatrix cm{};
    cm.m[0][0] = (Gdiplus::REAL)r / 255.0f;
    cm.m[1][1] = (Gdiplus::REAL)g / 255.0f;
    cm.m[2][2] = (Gdiplus::REAL)b / 255.0f;
    cm.m[3][3] = 1.0f;
    cm.m[4][4] = 1.0f;
    Gdiplus::ImageAttributes attr;
    attr.SetColorMatrix(&cm, Gdiplus::ColorMatrixFlagsDefault, Gdiplus::ColorAdjustTypeBitmap);
    gfx.DrawImage(src, Gdiplus::Rect(0, 0, w, h), 0, 0, src->GetWidth(), src->GetHeight(),
                  Gdiplus::UnitPixel, &attr, nullptr, nullptr);
    g_tintCache[key] = bmp;
    return bmp;
}

/* White glyphs recolored to a theme color. Alpha stays, so the anti-aliased
   edge of an icon survives the tint. */
extern "C" void engine_image_blit_scaled_tint(int id, int x, int y, int w, int h, int r, int g_, int b) {
    auto it = g.images.find(id);
    if (it == g.images.end() || !g.backDC || !it->second.bmp) return;
    if (w <= 0 || h <= 0) return;
    if (r < 0) r = 0;
    if (g_ < 0) g_ = 0;
    if (b < 0) b = 0;
    if (r > 255) r = 255;
    if (g_ > 255) g_ = 255;
    if (b > 255) b = 255;
    if (pix_ok()) {
        TintKey key{ id, w, h, (r << 16) | (g_ << 8) | b };
        auto found = g_pixCache.find(key);
        if (found != g_pixCache.end() && pix_draw(&found->second, x, y)) return;
        Gdiplus::Bitmap* t = tint_bitmap(id, it->second.bmp, w, h, r, g_, b);
        PixImage img;
        if (t && pix_from_bitmap(t, img)) {
            g_pixBytes += img.px.size() * 4;
            PixImage& slot = g_pixCache[key] = std::move(img);
            if (pix_draw(&slot, x, y)) return;
        }
    }
    Gdiplus::Bitmap* tinted = tint_bitmap(id, it->second.bmp, w, h, r, g_, b);
    if (!tinted) return;
    Gdiplus::Graphics* gfx = image_gfx(Gdiplus::InterpolationModeNearestNeighbor);
    if (!gfx) return;
    gfx->DrawImage(tinted, x, y, w, h);
}

extern "C" void engine_image_blit_scaled_nn(int id, int x, int y, int w, int h) {
    auto it = g.images.find(id);
    if (it == g.images.end() || !g.backDC || !it->second.bmp) return;
    if (pix_ok() && w > 0 && h > 0 && pix_draw(pix_scaled(id, it->second.bmp, w, h, -2), x, y)) return;
    Gdiplus::Graphics* gfx = image_gfx(Gdiplus::InterpolationModeNearestNeighbor);
    if (!gfx) return;
    gfx->DrawImage(it->second.bmp, x, y, w, h);
}

extern "C" void engine_image_blit_sub_nn(int id, int src_x, int src_y, int src_w, int src_h,
                                         int dst_x, int dst_y, int dst_w, int dst_h) {
    auto it = g.images.find(id);
    if (it == g.images.end() || !g.backDC || !it->second.bmp) return;
    if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return;
    Gdiplus::Graphics* gfx = image_gfx(Gdiplus::InterpolationModeNearestNeighbor);
    if (!gfx) return;
    gfx->DrawImage(it->second.bmp,
                  Gdiplus::Rect(dst_x, dst_y, dst_w, dst_h),
                  src_x, src_y, src_w, src_h,
                  Gdiplus::UnitPixel);
}

extern "C" void engine_image_blit_sub_nn_tint(int id, int src_x, int src_y, int src_w, int src_h,
                                              int dst_x, int dst_y, int dst_w, int dst_h,
                                              int r, int g_, int b) {
    auto it = g.images.find(id);
    if (it == g.images.end() || !g.backDC || !it->second.bmp) return;
    if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return;
    if (r < 0) r = 0;
    if (g_ < 0) g_ = 0;
    if (b < 0) b = 0;
    if (r > 255) r = 255;
    if (g_ > 255) g_ = 255;
    if (b > 255) b = 255;
    Gdiplus::ColorMatrix cm{};
    cm.m[0][0] = (Gdiplus::REAL)r / 255.0f;
    cm.m[1][1] = (Gdiplus::REAL)g_ / 255.0f;
    cm.m[2][2] = (Gdiplus::REAL)b / 255.0f;
    cm.m[3][3] = 1.0f;
    cm.m[4][4] = 1.0f;
    Gdiplus::ImageAttributes attr;
    attr.SetColorMatrix(&cm, Gdiplus::ColorMatrixFlagsDefault, Gdiplus::ColorAdjustTypeBitmap);
    Gdiplus::Graphics* gfx = image_gfx(Gdiplus::InterpolationModeNearestNeighbor);
    if (!gfx) return;
    gfx->DrawImage(it->second.bmp,
                  Gdiplus::Rect(dst_x, dst_y, dst_w, dst_h),
                  src_x, src_y, src_w, src_h,
                  Gdiplus::UnitPixel, &attr, nullptr, nullptr);
}

extern "C" void engine_image_blit_pan_nn(int id, double scroll_x, int view_w, int view_h) {
    auto it = g.images.find(id);
    if (it == g.images.end() || !g.backDC) return;
    if (view_w <= 0 || view_h <= 0) return;

    Image& img = it->second;
    const int world_w = img.w;
    const int world_h = img.h;
    if (world_w <= 0 || world_h <= 0) return;
    if (view_h > world_h) view_h = world_h;

    int ox = (int)scroll_x;
    ox %= world_w;
    if (ox < 0) ox += world_w;

    int first_w = world_w - ox;
    if (first_w > view_w) first_w = view_w;

    image_ensure_dib(img);
    if (img.hdc) {
        gdip_flush();
        BitBlt(g.backDC, 0, 0, first_w, view_h, img.hdc, ox, 0, SRCCOPY);
        const int second_w = view_w - first_w;
        if (second_w > 0) {
            BitBlt(g.backDC, first_w, 0, second_w, view_h, img.hdc, 0, 0, SRCCOPY);
        }
        return;
    }

    if (!img.bmp) return;
    Gdiplus::Graphics* gfx = image_gfx(Gdiplus::InterpolationModeNearestNeighbor);
    if (!gfx) return;
    gfx->DrawImage(img.bmp,
                  Gdiplus::Rect(0, 0, first_w, view_h),
                  ox, 0, first_w, view_h,
                  Gdiplus::UnitPixel);
    const int second_w = view_w - first_w;
    if (second_w > 0) {
        gfx->DrawImage(img.bmp,
                      Gdiplus::Rect(first_w, 0, second_w, view_h),
                      0, 0, second_w, view_h,
                      Gdiplus::UnitPixel);
    }
}

extern "C" void engine_fill_rect_rot_a(int x, int y, int w, int h, int r, int g_, int b, int a, int deg) {
    if (!g.backDC || w <= 0 || h <= 0) return;
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    Gdiplus::Graphics gfx(g.backDC);
    gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    gfx.TranslateTransform((Gdiplus::REAL)(x + w * 0.5f), (Gdiplus::REAL)(y + h * 0.5f));
    gfx.RotateTransform((Gdiplus::REAL)deg);
    Gdiplus::SolidBrush brush(Gdiplus::Color((BYTE)a, (BYTE)r, (BYTE)g_, (BYTE)b));
    gfx.FillRectangle(&brush, (Gdiplus::REAL)(-w * 0.5f), (Gdiplus::REAL)(-h * 0.5f),
                      (Gdiplus::REAL)w, (Gdiplus::REAL)h);
}

extern "C" void engine_fill_rect_rot(int x, int y, int w, int h, int r, int g_, int b, int deg) {
    engine_fill_rect_rot_a(x, y, w, h, r, g_, b, 255, deg);
}
#else
#include "engine_linux_2d.inl"
#endif /* _WIN32 block B */

/* Post-processing for the Filament view (project settings, pp_* keys).
   Everything defaults to off, which is Filament's plain look. */
static int g_ppBloom = 0;
static int g_ppBloomStr = 10;    /* percent, 0..100 */
static int g_ppAo = 0;
static int g_ppAoRadius = 50;    /* hundredths of a world unit (32 px) */
static int g_ppAoStr = 100;      /* percent, 0..300 */
static int g_ppGrade = 0;        /* tone mapping, grade and vignette */
static int g_ppTone = 0;         /* 0 default, 1 ACES, 2 Filmic, 3 AgX, 4 PBR Neutral, 5 Linear */
static int g_ppExposure = 0;     /* tenths of an EV, -30..30 */
static int g_ppContrast = 100;   /* percent, 0..200 */
static int g_ppSaturation = 100; /* percent, 0..200 */
static int g_ppVignette = 0;     /* percent, 0..100 */
static int g_aaMode = 0;         /* 0 MSAA, 1 FXAA, 2 TAA */
/* Reflections (refl_* keys). Probe and mirror objects need no switch. */
static int g_reflSky = 0;        /* shiny surfaces reflect the sky */
static int g_reflSsr = 0;        /* screen-space reflections */
static int g_reflSsrDist = 10;   /* SSR ray length, world units (32 px) */
/* Bumped on every scene load and Bake; the bridge recaptures the scene's
   reflection probe when it changes. */
static int g_probeSerial = 1;
static int g_giSerial = 1;      /* a new scene: light probe volumes start over */
static int g_giBakeSerial = 1;  /* a new value re-bakes every light probe volume */
/* Finished bakes read from "<scene>.light", handed to the renderer once per
   scene load (keyed by volume entity id). */
struct GiSavedBake {
    unsigned long long key = 0;
    int n[3] = { 0, 0, 0 };
    std::vector<float> data;
    int sentSerial = -1;
};
static std::unordered_map<int, GiSavedBake> g_giSaved;
namespace r3d {
static int fil_gi_progress(int id);
static void fil_gi_save(std::vector<std::pair<int, GiSavedBake>>& out);
}

/* "<scene>.light": EGIL, version, count, then per volume id, key, n[3],
   float count and the floats. */
static void gi_load_sidecar(const std::string& scenePath) {
    g_giSaved.clear();
    auto bytes = content_read_bytes(scenePath + ".light");
    if (bytes.size() < 12 || std::memcmp(bytes.data(), "EGIL", 4) != 0) return;
    size_t at = 4;
    auto rd = [&](void* dst, size_t n) {
        if (at + n > bytes.size()) return false;
        std::memcpy(dst, bytes.data() + at, n);
        at += n;
        return true;
    };
    int ver = 0, count = 0;
    if (!rd(&ver, 4) || ver != 1 || !rd(&count, 4)) return;
    for (int i = 0; i < count && i < 64; ++i) {
        int id = 0, floats = 0;
        GiSavedBake b;
        if (!rd(&id, 4) || !rd(&b.key, 8) || !rd(b.n, 12) || !rd(&floats, 4)) return;
        if (floats < 0 || floats > 32 * 32 * 32 * 24) return;
        b.data.resize((size_t)floats);
        if (!rd(b.data.data(), (size_t)floats * 4)) return;
        g_giSaved[id] = std::move(b);
    }
}

/* Replaces a file without ever leaving a half-written one behind. The data
   goes to "<path>.tmp" and is forced to disk; only a complete file is then
   swapped in with one rename. If anything fails (or the PC dies midway) the
   old file is still there, untouched. Failures are logged; returns false.
   durable false skips forcing it to disk: for settings that save on every
   step of a slider drag. A crash still can't harm those, only a power cut. */
static bool write_file_safe(const std::string& path, const std::string& data, bool durable = true) {
    std::error_code ec;
    fs::path dst(path);
    if (fs::is_symlink(dst, ec)) {   /* keep the link, replace what it points to */
        fs::path real = fs::canonical(dst, ec);
        if (!ec) dst = real;
    }
    fs::path tmp = dst;
    tmp += ".tmp";
    std::string why;
#ifdef _WIN32
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        why = std::system_category().message((int)GetLastError());
        engine_log(("[fs] could not save " + path + ": " + why).c_str());
        return false;
    }
    bool ok = true;
    for (size_t at = 0; ok && at < data.size();) {
        DWORD n = (DWORD)std::min<size_t>(data.size() - at, 1u << 24), put = 0;
        ok = WriteFile(h, data.data() + at, n, &put, nullptr) && put > 0;
        at += put;
    }
    if (ok && durable) ok = FlushFileBuffers(h) != 0;
    if (!ok) why = std::system_category().message((int)GetLastError());
    CloseHandle(h);
    if (ok) {
        /* a virus scanner, backup or sync tool can hold the file for a moment */
        DWORD how = MOVEFILE_REPLACE_EXISTING | (durable ? MOVEFILE_WRITE_THROUGH : 0);
        for (int attempt = 0;; ++attempt) {
            if (MoveFileExW(tmp.c_str(), dst.c_str(), how)) return true;
            DWORD err = GetLastError();
            why = std::system_category().message((int)err);
            if (attempt >= (durable ? 9 : 2) || (err != ERROR_ACCESS_DENIED && err != ERROR_SHARING_VIOLATION)) break;
            Sleep(20);
        }
    }
#else
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
    if (fd < 0) {
        why = std::strerror(errno);
        engine_log(("[fs] could not save " + path + ": " + why).c_str());
        return false;
    }
    struct stat st;
    if (::stat(dst.c_str(), &st) == 0) (void)!::fchmod(fd, st.st_mode & 07777);
    bool ok = true;
    for (size_t at = 0; ok && at < data.size();) {
        ssize_t put = ::write(fd, data.data() + at, data.size() - at);
        if (put < 0 && errno == EINTR) continue;
        ok = put > 0;
        if (ok) at += (size_t)put;
    }
    if (ok && durable) ok = ::fsync(fd) == 0;
    if (!ok) why = std::strerror(errno);
    if (::close(fd) != 0 && ok) { ok = false; why = std::strerror(errno); }
    if (ok) {
        if (::rename(tmp.c_str(), dst.c_str()) == 0) return true;
        why = std::strerror(errno);
    }
#endif
    fs::remove(tmp, ec);
    engine_log(("[fs] could not save " + path + " (the old file is kept): " + why).c_str());
    return false;
}

static void gi_save_sidecar(const std::string& scenePath) {
    std::vector<std::pair<int, GiSavedBake>> out;
    r3d::fil_gi_save(out);
    std::string path = scenePath + ".light";
    std::error_code ec;
    if (out.empty()) { fs::remove(path, ec); return; }
    std::ostringstream f(std::ios::binary);
    int ver = 1, count = (int)out.size();
    f.write("EGIL", 4);
    f.write((const char*)&ver, 4);
    f.write((const char*)&count, 4);
    for (auto& [id, b] : out) {
        int floats = (int)b.data.size();
        f.write((const char*)&id, 4);
        f.write((const char*)&b.key, 8);
        f.write((const char*)b.n, 12);
        f.write((const char*)&floats, 4);
        f.write((const char*)b.data.data(), (std::streamsize)floats * 4);
    }
    write_file_safe(path, f.str());
}

static void pp_reset() {
    g_ppBloom = 0; g_ppBloomStr = 10;
    g_ppAo = 0; g_ppAoRadius = 50; g_ppAoStr = 100;
    g_ppGrade = 0; g_ppTone = 0; g_ppExposure = 0;
    g_ppContrast = 100; g_ppSaturation = 100; g_ppVignette = 0;
    g_aaMode = 0;
    g_reflSky = 0; g_reflSsr = 0; g_reflSsrDist = 10;
}

static void hsv_to_rgb(int h, int s, int v, int& R, int& G, int& B) {
    h %= 360;
    if (h < 0) h += 360;
    s = std::clamp(s, 0, 255);
    v = std::clamp(v, 0, 255);
    int region = h / 60;
    int rem = (h - region * 60) * 255 / 60;
    int p = v * (255 - s) / 255;
    int q = v * (255 - (s * rem) / 255) / 255;
    int t = v * (255 - (s * (255 - rem)) / 255) / 255;
    switch (region) {
    case 0: R = v; G = t; B = p; break;
    case 1: R = q; G = v; B = p; break;
    case 2: R = p; G = v; B = t; break;
    case 3: R = p; G = q; B = v; break;
    case 4: R = t; G = p; B = v; break;
    default: R = v; G = p; B = q; break;
    }
}

static void rgb_to_hsv(int r, int g_, int b, int& h, int& s, int& v) {
    r = std::clamp(r, 0, 255);
    g_ = std::clamp(g_, 0, 255);
    b = std::clamp(b, 0, 255);
    int maxv = std::max(r, std::max(g_, b));
    int minv = std::min(r, std::min(g_, b));
    v = maxv;
    int d = maxv - minv;
    s = maxv == 0 ? 0 : d * 255 / maxv;
    if (d == 0) { h = 0; return; }
    int hh = 0;
    if (maxv == r) hh = 60 * (g_ - b) / d;
    else if (maxv == g_) hh = 120 + 60 * (b - r) / d;
    else hh = 240 + 60 * (r - g_) / d;
    if (hh < 0) hh += 360;
    if (hh > 359) hh = 359;
    h = hh;
}

extern "C" int engine_rgb_hue(int r, int g_, int b) { int h, s, v; rgb_to_hsv(r, g_, b, h, s, v); return h; }
extern "C" int engine_rgb_sat(int r, int g_, int b) { int h, s, v; rgb_to_hsv(r, g_, b, h, s, v); return s; }
extern "C" int engine_rgb_val(int r, int g_, int b) { int h, s, v; rgb_to_hsv(r, g_, b, h, s, v); return v; }
extern "C" int engine_hsv_r(int h, int s, int v) { int R, G, B; hsv_to_rgb(h, s, v, R, G, B); return R; }
extern "C" int engine_hsv_g(int h, int s, int v) { int R, G, B; hsv_to_rgb(h, s, v, R, G, B); return G; }
extern "C" int engine_hsv_b(int h, int s, int v) { int R, G, B; hsv_to_rgb(h, s, v, R, G, B); return B; }

#ifdef _WIN32
static void blit_bgra(int x, int y, int w, int h, const uint32_t* px) {
    if (!g.backDC || !px || w <= 0 || h <= 0) return;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    StretchDIBits(g.backDC, x, y, w, h, 0, 0, w, h, px, &bmi, DIB_RGB_COLORS, SRCCOPY);
}
#endif

static uint32_t bgra_of(int r, int g_, int b) {
    return (uint32_t)(std::clamp(b, 0, 255) | (std::clamp(g_, 0, 255) << 8) | (std::clamp(r, 0, 255) << 16));
}

/* Saturation across, value down. Painted here so the inspector does not
   issue one fill per pixel. */
extern "C" void engine_picker_sv(int x, int y, int w, int h, int hue) {
    if (w < 2 || h < 2 || w > 512 || h > 512) return;
    std::vector<uint32_t> px((size_t)w * h);
    for (int iy = 0; iy < h; ++iy) {
        int v = 255 - iy * 255 / (h - 1);
        for (int ix = 0; ix < w; ++ix) {
            int s = ix * 255 / (w - 1);
            int R, G, B;
            hsv_to_rgb(hue, s, v, R, G, B);
            px[(size_t)iy * w + ix] = bgra_of(R, G, B);
        }
    }
    blit_bgra(x, y, w, h, px.data());
}

extern "C" void engine_picker_hue(int x, int y, int w, int h) {
    if (w < 1 || h < 2 || w > 64 || h > 512) return;
    std::vector<uint32_t> px((size_t)w * h);
    for (int iy = 0; iy < h; ++iy) {
        int hue = iy * 359 / (h - 1);
        int R, G, B;
        hsv_to_rgb(hue, 255, 255, R, G, B);
        uint32_t c = bgra_of(R, G, B);
        for (int ix = 0; ix < w; ++ix) px[(size_t)iy * w + ix] = c;
    }
    blit_bgra(x, y, w, h, px.data());
}

/* Checkerboard with the color faded in from the left (transparent) to the right. */
extern "C" void engine_picker_alpha(int x, int y, int w, int h, int r, int g_, int b) {
    if (w < 2 || h < 1 || w > 512 || h > 64) return;
    r = std::clamp(r, 0, 255);
    g_ = std::clamp(g_, 0, 255);
    b = std::clamp(b, 0, 255);
    std::vector<uint32_t> px((size_t)w * h);
    for (int iy = 0; iy < h; ++iy) {
        for (int ix = 0; ix < w; ++ix) {
            int check = (((ix / 4) ^ (iy / 4)) & 1) ? 168 : 110;
            int al = ix * 255 / (w - 1);
            int cr = check + (r - check) * al / 255;
            int cg = check + (g_ - check) * al / 255;
            int cb = check + (b - check) * al / 255;
            px[(size_t)iy * w + ix] = bgra_of(cr, cg, cb);
        }
    }
    blit_bgra(x, y, w, h, px.data());
}

#ifdef _WIN32
static void image_blit_rot(Gdiplus::Bitmap* bmp, int bw, int bh,
                           int x, int y, int w, int h, int deg, int a, int nearest,
                           int srcX, int srcY, int srcW, int srcH) {
    if (!g.backDC || !bmp || w <= 0 || h <= 0 || bw <= 0 || bh <= 0) return;
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    if (srcW <= 0 || srcH <= 0) { srcX = 0; srcY = 0; srcW = bw; srcH = bh; }
    Gdiplus::Graphics gfx(g.backDC);
    if (nearest) {
        gfx.SetInterpolationMode(Gdiplus::InterpolationModeNearestNeighbor);
        gfx.SetSmoothingMode(Gdiplus::SmoothingModeNone);
        gfx.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    } else {
        gfx.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
        gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    }
    gfx.TranslateTransform((Gdiplus::REAL)(x + w * 0.5f), (Gdiplus::REAL)(y + h * 0.5f));
    gfx.RotateTransform((Gdiplus::REAL)deg);
    spin_prepend(&gfx);
    Gdiplus::RectF dest((Gdiplus::REAL)(-w * 0.5f), (Gdiplus::REAL)(-h * 0.5f),
                        (Gdiplus::REAL)w, (Gdiplus::REAL)h);
    Gdiplus::ImageAttributes attr;
    const Gdiplus::ImageAttributes* attrPtr = nullptr;
    if (a < 255) {
        Gdiplus::ColorMatrix cm{};
        cm.m[0][0] = 1.0f;
        cm.m[1][1] = 1.0f;
        cm.m[2][2] = 1.0f;
        cm.m[3][3] = (Gdiplus::REAL)a / 255.0f;
        cm.m[4][4] = 1.0f;
        attr.SetColorMatrix(&cm, Gdiplus::ColorMatrixFlagsDefault, Gdiplus::ColorAdjustTypeBitmap);
        attrPtr = &attr;
    }
    gfx.DrawImage(bmp, dest, (Gdiplus::REAL)srcX, (Gdiplus::REAL)srcY,
                  (Gdiplus::REAL)srcW, (Gdiplus::REAL)srcH,
                  Gdiplus::UnitPixel, attrPtr, nullptr, nullptr);
}

extern "C" void engine_image_blit_scaled_rot_px(int id, int x, int y, int w, int h, int deg, int a, int nearest) {
    auto it = g.images.find(id);
    if (it == g.images.end() || !it->second.bmp) return;
    image_blit_rot(it->second.bmp, it->second.w, it->second.h, x, y, w, h, deg, a, nearest ? 1 : 0, 0, 0, 0, 0);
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
    /* drop any path-cache entry that pointed at this id */
    for (auto pi = g.imageByPath.begin(); pi != g.imageByPath.end(); ) {
        if (pi->second == id) pi = g.imageByPath.erase(pi);
        else ++pi;
    }
    image_release_dib(it->second);
    delete it->second.bmp;
    g.images.erase(it);
    tint_cache_drop_id(id);
}

/* Cache by path: editor thumbnails redraw the same paths every frame, so
 * decoding the PNG each time would be ridiculous. */
extern "C" int engine_image_load_cached(const char* path) {
    if (!path || !*path) return 0;
    auto it = g.imageByPath.find(path);
    if (it != g.imageByPath.end()) {
        if (g.images.find(it->second) != g.images.end()) return it->second;
        g.imageByPath.erase(it);
    }
    int id = engine_image_load(path);
    if (id != 0) g.imageByPath[path] = id;
    return id;
}

/* Downscaled preview for the assets dock. Keeps 2K maps from being blitted
 * full-size into a 100px card every frame. */
extern "C" int engine_image_load_thumb(const char* path, int max_side) {
    if (!path || !*path) return 0;
    if (max_side < 32) max_side = 32;
    if (max_side > 256) max_side = 256;
    std::string key = std::string(path) + "#thumb" + std::to_string(max_side);
    auto it = g.imageByPath.find(key);
    if (it != g.imageByPath.end()) {
        if (g.images.find(it->second) != g.images.end()) return it->second;
        g.imageByPath.erase(it);
    }
    std::string resolved = asset_resolve(path);
    int wlen = MultiByteToWideChar(CP_UTF8, 0, resolved.c_str(), -1, nullptr, 0);
    if (wlen <= 0) return 0;
    std::wstring wpath((size_t)wlen, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, resolved.c_str(), -1, wpath.data(), wlen);
    Gdiplus::Bitmap src(wpath.c_str());
    if (src.GetLastStatus() != Gdiplus::Ok || src.GetWidth() < 1 || src.GetHeight() < 1) return 0;
    int sw = (int)src.GetWidth(), sh = (int)src.GetHeight();
    int side = sw > sh ? sw : sh;
    int tw = sw, th = sh;
    if (side > max_side) {
        float s = (float)max_side / (float)side;
        tw = std::max(1, (int)(sw * s));
        th = std::max(1, (int)(sh * s));
    }
    Gdiplus::Bitmap* bmp = new Gdiplus::Bitmap(tw, th, PixelFormat32bppARGB);
    if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok) { delete bmp; return 0; }
    Gdiplus::Graphics gfx(bmp);
    gfx.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
    gfx.DrawImage(&src, 0, 0, tw, th);
    int id = g.nextImageId++;
    Image img;
    img.bmp = bmp;
    img.w = tw;
    img.h = th;
    image_ensure_dib(img);
    g.images[id] = img;
    g.imageByPath[key] = id;
    return id;
}

extern "C" void engine_image_cache_clear() {
    for (auto& kv : g.imageByPath) {
        auto it = g.images.find(kv.second);
        if (it != g.images.end()) {
            image_release_dib(it->second);
            delete it->second.bmp;
            g.images.erase(it);
        }
    }
    g.imageByPath.clear();
    tint_cache_clear();
}
#endif /* _WIN32 block C */

/* ============================================================ */
/*  Input                                                       */
/* ============================================================ */

extern "C" int engine_mouse_x() { return g.mouseX; }
extern "C" int engine_mouse_y() { return g.mouseY; }

static int g_uiOx = 0, g_uiOy = 0;
static float g_uiSx = 1.f, g_uiSy = 1.f;

extern "C" void engine_ui_set_map(int ox, int oy, int sx_milli, int sy_milli) {
    float sx = sx_milli / 1000.f;
    float sy = sy_milli / 1000.f;
    if (sx < 0.0001f) sx = 1.f;
    if (sy < 0.0001f) sy = 1.f;
    g_uiOx = ox;
    g_uiOy = oy;
    g_uiSx = sx;
    g_uiSy = sy;
}
extern "C" int engine_ui_screen_x(int x) { return g_uiOx + (int)std::lround(x * g_uiSx); }
extern "C" int engine_ui_screen_y(int y) { return g_uiOy + (int)std::lround(y * g_uiSy); }
extern "C" int engine_ui_screen_w(int w) {
    int v = (int)std::lround(w * g_uiSx);
    return v < 1 ? 1 : v;
}
extern "C" int engine_ui_screen_h(int h) {
    int v = (int)std::lround(h * g_uiSy);
    return v < 1 ? 1 : v;
}
extern "C" void engine_draw_sprite(int id, int x, int y, int w, int h, int deg, int a) {
    if (id <= 0 || w < 1 || h < 1) return;
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    engine_image_blit_scaled_rot_a(id,
        engine_ui_screen_x(x), engine_ui_screen_y(y),
        engine_ui_screen_w(w), engine_ui_screen_h(h), deg, a);
}
extern "C" int engine_ui_hover(int x, int y, int w, int h) {
    int sx = engine_ui_screen_x(x);
    int sy = engine_ui_screen_y(y);
    int sw = engine_ui_screen_w(w);
    int sh = engine_ui_screen_h(h);
    return g.mouseX >= sx && g.mouseY >= sy && g.mouseX < sx + sw && g.mouseY < sy + sh ? 1 : 0;
}
extern "C" int engine_mouse_down(int btn) { return input_mouse() && (btn >= 0 && btn < 3 && g.mouseDown[btn]) ? 1 : 0; }
/* 1: clicks are not reported until it is set back to 0, so what lies under an
   open menu does not see a click meant for the menu. */
static bool g_mouseBlock = false;
extern "C" void engine_mouse_block(int on) { g_mouseBlock = on != 0; }
extern "C" int engine_mouse_pressed(int btn) { return input_mouse() && (btn >= 0 && btn < 3 && !g_mouseBlock && g.mousePressed[btn]) ? 1 : 0; }
extern "C" int engine_mouse_released(int btn) { return input_mouse() && (btn >= 0 && btn < 3 && g.mouseReleased[btn]) ? 1 : 0; }
extern "C" int engine_mouse_wheel() { return input_mouse() ? g.mouseWheelAccum : 0; }
extern "C" int engine_key_down(int vk) { vk = input_key(vk, input_scope()); return (vk >= 0 && vk < 256 && g.keyDown[vk]) ? 1 : 0; }
extern "C" int engine_key_pressed(int vk) { vk = input_key(vk, input_scope()); return (vk >= 0 && vk < 256 && g.keyPressed[vk]) ? 1 : 0; }
extern "C" int engine_key_released(int vk) { vk = input_key(vk, input_scope()); return (vk >= 0 && vk < 256 && g.keyReleased[vk]) ? 1 : 0; }
extern "C" int engine_process_id() {
#ifdef _WIN32
    return (int)GetCurrentProcessId();
#else
    return (int)getpid();
#endif
}
extern "C" int engine_typed_pop() {
    if (g.typedHead == g.typedTail) return 0;
    int c = g.typed[g.typedHead];
    g.typedHead = (g.typedHead + 1) % kTypedCap;
    return c;
}

/* ============================================================ */
/*  Time                                                        */
/* ============================================================ */

#ifdef _WIN32
extern "C" double engine_now_ms() {
    LARGE_INTEGER cur{};
    QueryPerformanceCounter(&cur);
    return (double)(cur.QuadPart - g.perfStart.QuadPart) * 1000.0 / (double)g.perfFreq.QuadPart;
}

extern "C" void engine_sleep_ms(int ms) {
    if (ms > 0) Sleep((DWORD)ms);
}
#else
extern "C" double engine_now_ms() {
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}
extern "C" void engine_sleep_ms(int ms) { if (ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
#endif /* _WIN32 block D */

extern "C" double engine_dt_seconds() { return g.dtSeconds; }
static bool g_prepWaited = false;   /* the game stood still while shaders were built (prepare.inl) */
extern "C" void   engine_set_dt_seconds(double dt) {
    if (g_prepWaited) { dt = std::min(dt, 1.0 / 60.0); g_prepWaited = false; }
    g.dtSeconds = dt;
}

/* ============================================================ */
/*  Entity store                                                */
/* ============================================================ */

extern "C" int engine_entity_max()    { return kEntityMax; }
extern "C" int engine_entity_count()  {
    int n = 0;
    for (auto& e : g.entities) if (e.active) ++n;
    return n;
}
extern "C" int engine_entity_active(int s) { return active_slot(s) ? 1 : 0; }
extern "C" int engine_entity_id(int s) { return active_slot(s) ? g.entities[s].id : 0; }

extern "C" int engine_entity_x(int s) { return active_slot(s) ? g.entities[s].x : 0; }
extern "C" int engine_entity_y(int s) { return active_slot(s) ? g.entities[s].y : 0; }
extern "C" int engine_entity_w(int s) { return active_slot(s) ? g.entities[s].w : 0; }
extern "C" int engine_entity_h(int s) { return active_slot(s) ? g.entities[s].h : 0; }
extern "C" int engine_entity_rot(int s) { return active_slot(s) ? g.entities[s].rotDeg : 0; }
extern "C" int engine_entity_rot_x(int s) { return active_slot(s) ? g.entities[s].rotX : 0; }
extern "C" int engine_entity_rot_y(int s) { return active_slot(s) ? g.entities[s].rotY : 0; }
extern "C" int engine_entity_is_camera(int s) {
    return active_slot(s) && g.entities[s].isCamera ? 1 : 0;
}
extern "C" int engine_entity_color_r(int s) { return active_slot(s) ? g.entities[s].r : 0; }
extern "C" int engine_entity_color_g(int s) { return active_slot(s) ? g.entities[s].g : 0; }
extern "C" int engine_entity_color_b(int s) { return active_slot(s) ? g.entities[s].b : 0; }
extern "C" int engine_entity_color_a(int s) { return active_slot(s) ? g.entities[s].a : 255; }
extern "C" const char* engine_entity_name(int s)   { return active_slot(s) ? g.entities[s].name.c_str()   : ""; }
extern "C" const char* engine_entity_kind(int s)   { return active_slot(s) ? g.entities[s].kind.c_str()   : ""; }
/* 1 for a game UI element (screen picture, label, panel, button, checkbox,
   toggle, slider, bar, field). The editor asks this for every object several
   times a frame, so it is answered here without building strings. */
extern "C" int engine_entity_is_ui(int s) {
    if (!active_slot(s)) return 0;
    const char* k = g.entities[s].kind.c_str();
    if (std::strcmp(k, "sprite2d") == 0) return 1;   /* no "ui_" form */
    if (k[0] == 'u' && k[1] == 'i' && k[2] == '_') k += 3;
    static const char* const kinds[] = {"label", "panel", "button", "checkbox",
                                        "toggle", "slider", "bar", "field",
                                        "dropdown", "tabs", "slot", "radial"};
    for (const char* n : kinds)
        if (std::strcmp(k, n) == 0) return 1;
    return 0;
}
extern "C" const char* engine_entity_text(int s)   { return active_slot(s) ? g.entities[s].text.c_str()   : ""; }
extern "C" const char* engine_entity_sprite(int s) { return active_slot(s) ? g.entities[s].sprite.c_str() : ""; }
extern "C" const char* engine_entity_script(int s) { return active_slot(s) ? g.entities[s].script.c_str() : ""; }
extern "C" int engine_entity_sprite_id(int s) { return active_slot(s) ? g.entities[s].spriteId : 0; }

static void entity_propagate_delta(int slot, int dx, int dy) {
    if (dx == 0 && dy == 0) return;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (!active_slot(s)) continue;
        if (g.entities[s].parentSlot != slot) continue;
        g.entities[s].x += dx;
        g.entities[s].y += dy;
        entity_propagate_delta(s, dx, dy);
    }
}

static int g_physWriteback = 0;
static void physics_apply_entity(Entity& e);
namespace { bool jolt_active(); }

extern "C" void engine_entity_set_x(int s, int v) {
    if (!active_slot(s)) return;
    int dx = v - g.entities[s].x;
    if (dx == 0) return;
    g.entities[s].x = v;
    entity_propagate_delta(s, dx, 0);
    physics_apply_entity(g.entities[s]);
}
extern "C" void engine_entity_set_y(int s, int v) {
    if (!active_slot(s)) return;
    int dy = v - g.entities[s].y;
    if (dy == 0) return;
    g.entities[s].y = v;
    entity_propagate_delta(s, 0, dy);
    physics_apply_entity(g.entities[s]);
}
extern "C" void engine_entity_set_w(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 4) v = 4;
    g.entities[s].w = v;
}
extern "C" void engine_entity_set_h(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 4) v = 4;
    g.entities[s].h = v;
}
extern "C" int engine_entity_font_px(int s) {
    return active_slot(s) ? g.entities[s].fontPx : 0;
}
extern "C" void engine_entity_set_font_px(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 6) v = 6;
    if (v > 512) v = 512;
    g.entities[s].fontPx = v;
}
extern "C" int engine_entity_font_ox(int s) {
    return active_slot(s) ? g.entities[s].fontOx : 0;
}
extern "C" int engine_entity_font_oy(int s) {
    return active_slot(s) ? g.entities[s].fontOy : 0;
}
extern "C" void engine_entity_set_font_ox(int s, int v) {
    if (!active_slot(s)) return;
    if (v < -100000) v = -100000;
    if (v > 100000) v = 100000;
    g.entities[s].fontOx = v;
}
extern "C" void engine_entity_set_font_oy(int s, int v) {
    if (!active_slot(s)) return;
    if (v < -100000) v = -100000;
    if (v > 100000) v = 100000;
    g.entities[s].fontOy = v;
}
extern "C" int engine_entity_ui_radius(int s) {
    return active_slot(s) ? g.entities[s].uiRadius : -1;
}
extern "C" void engine_entity_set_ui_radius(int s, int v) {
    if (!active_slot(s)) return;
    if (v < -1) v = -1;
    if (v > 64) v = 64;
    g.entities[s].uiRadius = v;
}
extern "C" int engine_entity_ui_border(int s) {
    return active_slot(s) ? g.entities[s].uiBorder : -1;
}
extern "C" void engine_entity_set_ui_border(int s, int v) {
    if (!active_slot(s)) return;
    if (v < -1) v = -1;
    if (v > 16) v = 16;
    g.entities[s].uiBorder = v;
}
extern "C" int engine_entity_ui_align(int s) {
    return active_slot(s) ? g.entities[s].uiAlign : 0;
}
extern "C" void engine_entity_set_ui_align(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 0) v = 0;
    if (v > 8) v = 8;
    g.entities[s].uiAlign = v;
}
extern "C" int engine_entity_ui_shadow(int s) {
    return active_slot(s) ? g.entities[s].uiShadow : 0;
}
extern "C" void engine_entity_set_ui_shadow(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 0) v = 0;
    if (v > 2) v = 2;
    g.entities[s].uiShadow = v;
}
extern "C" int engine_entity_ui_text(int s) {
    return active_slot(s) ? g.entities[s].uiText : -1;
}
extern "C" void engine_entity_set_ui_text(int s, int v) {
    if (!active_slot(s)) return;
    if (v < -1) v = -1;
    if (v > 0xFFFFFF) v = 0xFFFFFF;
    g.entities[s].uiText = v;
}
extern "C" int engine_entity_pixel(int s) {
    return active_slot(s) ? (g.entities[s].pixel ? 1 : 0) : 0;
}
extern "C" void engine_entity_set_pixel(int s, int v) {
    if (!active_slot(s)) return;
    g.entities[s].pixel = v ? 1 : 0;
}

static int anim_clamp_fps(int v) {
    if (v < 0) return 0;
    if (v > 60) return 60;
    return v;
}
static int anim_clamp_grid(int v) {
    if (v < 1) return 1;
    if (v > 32) return 32;
    return v;
}
static std::string anim_clean_list(const char* v) {
    std::string raw = v ? v : "";
    std::string out, cur;
    auto flush = [&]() {
        while (!cur.empty() && cur.front() == ' ') cur.erase(cur.begin());
        while (!cur.empty() && cur.back() == ' ') cur.pop_back();
        if (cur.empty()) return;
        int cellTok = cur.size() > 1 && cur[0] == '#';
        for (size_t i = 1; cellTok && i < cur.size(); ++i)
            if (cur[i] < '0' || cur[i] > '9') cellTok = 0;
        std::string rel = cellTok ? cur : proj_relativise(cur);
        for (char& c : rel) {
            if (c == '|' || c == '\n' || c == '\r') c = '/';
        }
        if (!out.empty()) out.push_back(';');
        out += rel;
    };
    for (char c : raw) {
        if (c == ';') { flush(); cur.clear(); }
        else cur.push_back(c);
    }
    flush();
    return out;
}
static void anim_collect(const Entity& e, std::vector<std::string>& frames) {
    frames.clear();
    std::vector<std::string> parts;
    if (!e.animFrames.empty()) {
        std::string cur;
        for (char c : e.animFrames) {
            if (c == ';') {
                if (!cur.empty()) parts.push_back(cur);
                cur.clear();
            } else cur.push_back(c);
        }
        if (!cur.empty()) parts.push_back(cur);
    }
    /* #N marks a sequence built in the editor. A list of plain pictures from
       the older inspector is extra frames after the sprite. */
    bool anyCell = false;
    for (const std::string& p : parts) {
        bool cell = p.size() > 1 && p[0] == '#';
        for (size_t i = 1; cell && i < p.size(); ++i)
            if (p[i] < '0' || p[i] > '9') cell = false;
        if (cell) anyCell = true;
    }
    if (!anyCell && !e.sprite.empty() && (parts.empty() || parts[0] != e.sprite))
        frames.push_back(e.sprite);
    for (const std::string& p : parts) frames.push_back(p);
}
static int anim_cell_of(const std::string& token, int& cell) {
    if (token.size() < 2 || token[0] != '#') return 0;
    for (size_t i = 1; i < token.size(); ++i)
        if (token[i] < '0' || token[i] > '9') return 0;
    cell = std::atoi(token.c_str() + 1);
    return 1;
}
static int anim_count(const Entity& e) {
    std::vector<std::string> frames;
    anim_collect(e, frames);
    int cols = e.animCols < 1 ? 1 : e.animCols;
    int rows = e.animRows < 1 ? 1 : e.animRows;
    if (e.animFrames.empty() && cols * rows > 1) return cols * rows;
    return (int)frames.size();
}
static int anim_index(const Entity& e, int n) {
    if (n <= 1) return 0;
    int frame = 0;
    if (e.animHold && e.animFps <= 0) frame = (int)e.animTime;
    else if (e.animFps <= 0) return 0;
    else frame = (int)(e.animTime * (double)e.animFps);
    if (frame < 0) frame = 0;
    if (e.animLoop) frame %= n;
    else if (frame >= n) frame = n - 1;
    return frame;
}

extern "C" int engine_entity_anim_fps(int s) {
    return active_slot(s) ? g.entities[s].animFps : 12;
}
extern "C" void engine_entity_set_anim_fps(int s, int v) {
    if (active_slot(s)) g.entities[s].animFps = anim_clamp_fps(v);
}
extern "C" int engine_entity_anim_loop(int s) {
    return active_slot(s) && g.entities[s].animLoop ? 1 : 0;
}
extern "C" void engine_entity_set_anim_loop(int s, int v) {
    if (active_slot(s)) g.entities[s].animLoop = v ? 1 : 0;
}
extern "C" int engine_entity_anim_cols(int s) {
    return active_slot(s) ? g.entities[s].animCols : 1;
}
extern "C" void engine_entity_set_anim_cols(int s, int v) {
    if (active_slot(s)) g.entities[s].animCols = anim_clamp_grid(v);
}
extern "C" int engine_entity_anim_rows(int s) {
    return active_slot(s) ? g.entities[s].animRows : 1;
}
extern "C" void engine_entity_set_anim_rows(int s, int v) {
    if (active_slot(s)) g.entities[s].animRows = anim_clamp_grid(v);
}
extern "C" const char* engine_entity_anim_frames(int s) {
    return active_slot(s) ? g.entities[s].animFrames.c_str() : "";
}
extern "C" void engine_entity_set_anim_frames(int s, const char* v) {
    if (!active_slot(s)) return;
    g.entities[s].animFrames = anim_clean_list(v);
    g.entities[s].animTime = 0;
    g.entities[s].animHold = 0;
}
extern "C" void engine_entity_set_anim_hold(int s, int frame) {
    if (!active_slot(s)) return;
    Entity& e = g.entities[s];
    if (frame < 0) { e.animHold = 0; return; }
    e.animHold = 1;
    if (e.animFps > 0) e.animTime = (double)frame / (double)e.animFps;
    else e.animTime = (double)frame;
}
extern "C" float engine_entity_anim_time(int s) {
    return active_slot(s) ? (float)g.entities[s].animTime : 0.f;
}
extern "C" void engine_entity_set_anim_time(int s, float t) {
    if (!active_slot(s)) return;
    if (t < 0.f) t = 0.f;
    g.entities[s].animTime = t;
}
extern "C" void engine_entity_set_anim_paused(int s, int paused) {
    if (active_slot(s)) g.entities[s].animHold = paused ? 1 : 0;
}

struct MotionKey { int ms = 0, dx = 0, dy = 0, dw = 0, dh = 0, drot = 0, da = 0, ease = 0,
                       dz = 0, rx = 0, ry = 0, dd = 0; };   /* the last four only in 3D scenes */
/* How a key is approached from the one before it:
   0 linear, 1 smooth, 2 slow end, 3 slow start, 4 jump, 5 overshoot. */
static double motion_ease(int ease, double f) {
    if (f <= 0.0) return 0.0;
    if (f >= 1.0) return 1.0;
    switch (ease) {
    case 1: return f * f * (3.0 - 2.0 * f);
    case 2: { double r = 1.0 - f; return 1.0 - r * r * r; }
    case 3: return f * f * f;
    case 4: return 0.0;
    case 5: { const double c1 = 1.70158, c3 = c1 + 1.0; double r = f - 1.0; return 1.0 + c3 * r * r * r + c1 * r * r; }
    default: return f;
    }
}
static int motion_take(const std::string& s, size_t& i) {
    int sign = 1;
    int cur = 0;
    if (i < s.size() && s[i] == '-') { sign = -1; ++i; }
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
        cur = cur * 10 + (s[i] - '0');
        ++i;
    }
    return cur * sign;
}
static void motion_parse(const std::string& s, std::vector<MotionKey>& out) {
    out.clear();
    size_t i = 0;
    while (i < s.size()) {
        MotionKey k;
        k.ms = motion_take(s, i);
        if (i < s.size() && s[i] == ',') { ++i; k.dx = motion_take(s, i); }
        if (i < s.size() && s[i] == ',') { ++i; k.dy = motion_take(s, i); }
        if (i < s.size() && s[i] == ',') { ++i; k.dw = motion_take(s, i); }
        if (i < s.size() && s[i] == ',') { ++i; k.dh = motion_take(s, i); }
        if (i < s.size() && s[i] == ',') { ++i; k.drot = motion_take(s, i); }
        if (i < s.size() && s[i] == ',') { ++i; k.da = motion_take(s, i); }
        if (i < s.size() && s[i] == ',') { ++i; k.ease = motion_take(s, i); }
        for (int* v : { &k.dz, &k.rx, &k.ry, &k.dd })
            if (i < s.size() && s[i] == ',') { ++i; *v = motion_take(s, i); }
        while (i < s.size() && s[i] != ';') ++i;
        if (i < s.size() && s[i] == ';') ++i;
        out.push_back(k);
        if (i < s.size() && s[i] != '-' && (s[i] < '0' || s[i] > '9')) break;
    }
}
static std::string motion_clean(const char* v) {
    std::string raw = v ? v : "";
    std::string out;
    for (char c : raw) {
        if ((c >= '0' && c <= '9') || c == '-' || c == ',' || c == ';') out.push_back(c);
    }
    return out;
}
static MotionKey motion_at(const Entity& e, int ms) {
    std::vector<MotionKey> keys;
    motion_parse(e.animMotion, keys);
    MotionKey z;
    if (keys.empty()) return z;
    int span = keys.back().ms;
    int t = ms < 0 ? 0 : ms;
    if (e.animLoop && span > 0) t %= span;
    else if (span > 0 && t > span) t = span;
    if (t <= keys[0].ms) return keys[0];
    for (size_t i = 1; i < keys.size(); ++i) {
        if (t <= keys[i].ms) {
            const MotionKey& a = keys[i - 1];
            const MotionKey& b = keys[i];
            int den = b.ms - a.ms;
            if (den < 1) return b;
            double f = motion_ease(b.ease, (double)(t - a.ms) / (double)den);
            MotionKey o;
            o.ms = t;
            o.dx = a.dx + (int)lround((b.dx - a.dx) * f);
            o.dy = a.dy + (int)lround((b.dy - a.dy) * f);
            o.dw = a.dw + (int)lround((b.dw - a.dw) * f);
            o.dh = a.dh + (int)lround((b.dh - a.dh) * f);
            o.drot = a.drot + (int)lround((b.drot - a.drot) * f);
            o.da = a.da + (int)lround((b.da - a.da) * f);
            return o;
        }
    }
    return keys.back();
}
/* The same with fractions, for 3D scenes. */
struct MotionPose { double dx = 0, dy = 0, dz = 0, dw = 0, dh = 0, dd = 0, rx = 0, ry = 0, rz = 0, da = 0; };
static MotionPose motion_pose(const Entity& e, double sec) {
    std::vector<MotionKey> keys;
    motion_parse(e.animMotion, keys);
    if (keys.empty()) return {};
    auto of = [](const MotionKey& k) {
        return MotionPose{ (double)k.dx, (double)k.dy, (double)k.dz, (double)k.dw, (double)k.dh, (double)k.dd,
                           (double)k.rx, (double)k.ry, (double)k.drot, (double)k.da };
    };
    const double span = keys.back().ms;
    double t = std::max(0.0, sec * 1000.0);
    if (e.animLoop && span > 0 && t > span) t = std::fmod(t, span);
    if (t <= keys[0].ms) return of(keys[0]);
    for (size_t i = 1; i < keys.size(); ++i) {
        if (t > keys[i].ms) continue;
        const MotionPose a = of(keys[i - 1]), b = of(keys[i]);
        const double f = motion_ease(keys[i].ease, (t - keys[i - 1].ms) / std::max(1, keys[i].ms - keys[i - 1].ms));
        MotionPose o;
        const double *pa = &a.dx, *pb = &b.dx;
        double* po = &o.dx;
        for (int k = 0; k < 10; ++k) po[k] = pa[k] + (pb[k] - pa[k]) * f;
        return o;
    }
    return of(keys.back());
}
static std::string motion_text(const std::vector<MotionKey>& keys) {
    std::string o;
    for (const MotionKey& k : keys) {
        if (!o.empty()) o += ";";
        bool first = true;
        for (int v : { k.ms, k.dx, k.dy, k.dw, k.dh, k.drot, k.da, k.ease, k.dz, k.rx, k.ry, k.dd }) {
            if (!first) o += ",";
            o += std::to_string(v);
            first = false;
        }
    }
    return o;
}
extern "C" const char* engine_entity_anim_motion(int s) {
    return active_slot(s) ? g.entities[s].animMotion.c_str() : "";
}
extern "C" void engine_entity_set_anim_motion(int s, const char* v) {
    if (!active_slot(s)) return;
    g.entities[s].animMotion = motion_clean(v);
}
extern "C" int engine_entity_anim_span(int s) {
    if (!active_slot(s)) return 0;
    std::vector<MotionKey> keys;
    motion_parse(g.entities[s].animMotion, keys);
    if (keys.empty()) return 0;
    return keys.back().ms;
}
static void hover_parse(const std::string& s, int& deg, int& ms) {
    deg = 0;
    ms = 180;
    if (s.empty()) return;
    size_t i = 0;
    deg = motion_take(s, i);
    if (i < s.size() && s[i] == ',') { ++i; ms = motion_take(s, i); }
    if (deg > 45) deg = 45;
    if (deg < -45) deg = -45;
    if (ms < 40) ms = 40;
    if (ms > 800) ms = 800;
}
extern "C" const char* engine_entity_anim_hover(int s) {
    return active_slot(s) ? g.entities[s].animHover.c_str() : "";
}
extern "C" void engine_entity_set_anim_hover(int s, const char* v) {
    if (!active_slot(s)) return;
    g.entities[s].animHover = motion_clean(v);
}
extern "C" int engine_entity_hover_turn(int s) {
    if (!active_slot(s)) return 0;
    int deg = 0, ms = 180;
    hover_parse(g.entities[s].animHover, deg, ms);
    return deg;
}
extern "C" int engine_entity_hover_ms(int s) {
    if (!active_slot(s)) return 180;
    int deg = 0, ms = 180;
    hover_parse(g.entities[s].animHover, deg, ms);
    return ms;
}
extern "C" void engine_entity_set_hover(int s, int deg, int ms) {
    if (!active_slot(s)) return;
    if (deg > 45) deg = 45;
    if (deg < -45) deg = -45;
    if (ms < 40) ms = 40;
    if (ms > 800) ms = 800;
    Entity& e = g.entities[s];
    if (deg == 0) {
        e.animHover.clear();
        e.reactNow = 0.f;
        return;
    }
    e.animHover = std::to_string(deg) + "," + std::to_string(ms);
}
extern "C" float engine_entity_react(int s) {
    return active_slot(s) ? g.entities[s].reactNow : 0.f;
}
extern "C" void engine_entity_set_react(int s, float v) {
    if (!active_slot(s)) return;
    if (v > 180.f) v = 180.f;
    if (v < -180.f) v = -180.f;
    g.entities[s].reactNow = v;
}
extern "C" int engine_entity_anim_sample(int s, int ms, int channel) {
    if (!active_slot(s)) return 0;
    MotionKey k = motion_at(g.entities[s], ms);
    if (channel == 1) return k.dx;
    if (channel == 2) return k.dy;
    if (channel == 3) return k.dw;
    if (channel == 4) return k.dh;
    if (channel == 5) return k.drot;
    if (channel == 6) return k.da;
    return k.ms;
}
extern "C" void engine_anim_pose_begin() {
    if (g.render3d) pose3d_begin_hook(-1, 0);
    for (Entity& e : g.entities) {
        if (!e.active || e.poseOn || e.animMotion.empty()) continue;
        MotionKey k = motion_at(e, (int)(e.animTime * 1000.0));
        e.poseX = e.x; e.poseY = e.y; e.poseW = e.w; e.poseH = e.h;
        e.poseRot = e.rotDeg; e.poseA = e.a;
        e.poseZ = e.z; e.poseD = e.depth; e.poseRX = e.rotX; e.poseRY = e.rotY;
        e.x += k.dx; e.y += k.dy; e.w += k.dw; e.h += k.dh;
        if (e.w < 1) e.w = 1;
        if (e.h < 1) e.h = 1;
        int rd = e.rotDeg + k.drot;
        rd %= 360;
        if (rd < 0) rd += 360;
        e.rotDeg = rd;
        int a = e.a + k.da;
        if (a < 0) a = 0;
        if (a > 255) a = 255;
        e.a = a;
        e.poseOn = 1;
    }
    /* A Trail 3D rides along with the motion of the objects above it, so a
       trail under an animated object lays its path. */
    for (Entity& e : g.entities) {
        if (!e.active || e.poseOn || e.kind != "trail3d") continue;
        int dx = 0, dy = 0;
        for (int p = e.parentSlot, guard = 0; p >= 0 && active_slot(p) && guard < 64;
             p = g.entities[p].parentSlot, ++guard) {
            const Entity& pe = g.entities[p];
            if (pe.poseOn) { dx += pe.x - pe.poseX; dy += pe.y - pe.poseY; }
        }
        if (!dx && !dy) continue;
        e.poseX = e.x; e.poseY = e.y; e.poseW = e.w; e.poseH = e.h;
        e.poseRot = e.rotDeg; e.poseA = e.a;
        e.poseZ = e.z; e.poseD = e.depth; e.poseRX = e.rotX; e.poseRY = e.rotY;
        e.x += dx; e.y += dy;
        e.poseOn = 1;
    }
}
extern "C" void engine_anim_pose_end() {
    for (Entity& e : g.entities) {
        if (!e.poseOn) continue;
        /* what a script moved this frame stays moved */
        const bool in3d = e.poseOn == 2;
        const int mx = in3d ? e.x - e.poseSX : 0, my = in3d ? e.y - e.poseSY : 0, mz = in3d ? e.z - e.poseSZ : 0;
        e.x = e.poseX + mx; e.y = e.poseY + my; e.w = e.poseW; e.h = e.poseH;
        e.rotDeg = e.poseRot; e.a = e.poseA;
        if (g.render3d) { e.z = e.poseZ + mz; e.depth = e.poseD; e.rotX = e.poseRX; e.rotY = e.poseRY; }
        e.poseOn = 0;
    }
}
extern "C" int engine_entity_anim_index(int s) {
    if (!active_slot(s)) return 0;
    const Entity& e = g.entities[s];
    int n = anim_count(e);
    if (n < 1) return 0;
    return anim_index(e, n);
}

/* 1 if a picture was drawn. An empty frame list plays the sprite, or every
   cell of a sheet. A saved list plays that sequence only. */
extern "C" int engine_entity_blit_sprite(int slot, int x, int y, int w, int h) {
    if (!active_slot(slot) || w <= 0 || h <= 0) return 0;
    Entity& e = g.entities[slot];
    std::vector<std::string> frames;
    anim_collect(e, frames);
    int cols = e.animCols < 1 ? 1 : e.animCols;
    int rows = e.animRows < 1 ? 1 : e.animRows;
    int custom = e.animFrames.empty() ? 0 : 1;
    int sheet = (!custom && cols * rows > 1) ? 1 : 0;
    int n = sheet ? cols * rows : (int)frames.size();
    if (n < 1) return 0;
    int idx = anim_index(e, n);
    std::string path = e.sprite;
    int cell = -1;
    if (custom) {
        if (idx < 0 || idx >= (int)frames.size()) return 0;
        if (!anim_cell_of(frames[idx], cell)) path = frames[idx];
    } else if (sheet) {
        cell = idx;
    } else if (idx >= 0 && idx < (int)frames.size()) {
        path = frames[idx];
    }
    if (path.empty()) return 0;
    int id = 0;
    if (path == e.sprite && e.spriteId != 0) id = e.spriteId;
    else id = engine_image_load_cached(asset_resolve(path).c_str());
    auto it = g.images.find(id);
    if (it == g.images.end() || !it->second.bmp) return 0;
    int sx = 0, sy = 0, sw = 0, sh = 0;
    if (cell >= 0) {
        int cw = it->second.w / cols;
        int ch = it->second.h / rows;
        if (cw >= 1 && ch >= 1 && cell < cols * rows) {
            sx = (cell % cols) * cw;
            sy = (cell / cols) * ch;
            sw = cw;
            sh = ch;
        }
    }
    int deg = e.rotDeg;
    if (fabsf(g_spinDeg) < 0.05f) deg += (int)lroundf(e.reactNow);
    else deg = 0;
    image_blit_rot(it->second.bmp, it->second.w, it->second.h,
                   x, y, w, h, deg, e.a, e.pixel ? 1 : 0, sx, sy, sw, sh);
    return 1;
}
static int wrap360(int v) {
    v %= 360;
    if (v < 0) v += 360;
    return v;
}

extern "C" void engine_entity_set_rot(int s, int v) {
    if (!active_slot(s)) return;
    v = wrap360(v);
    if (g.entities[s].rotDeg == v) return;
    g.entities[s].rotDeg = v;
    physics_apply_entity(g.entities[s]);
}
extern "C" void engine_entity_set_rot_x(int s, int v) {
    if (!active_slot(s)) return;
    g.entities[s].rotX = wrap360(v);
}
extern "C" void engine_entity_set_rot_y(int s, int v) {
    if (!active_slot(s)) return;
    g.entities[s].rotY = wrap360(v);
    g.entities[s].lookFine = false;
}
extern "C" void engine_entity_set_look(int s, float yaw, float pitch) {
    if (!active_slot(s)) return;
    Entity& e = g.entities[s];
    if (pitch > 89.f) pitch = 89.f;
    if (pitch < -89.f) pitch = -89.f;
    e.lookYaw = yaw;
    e.lookPitch = pitch;
    e.lookFine = true;
    e.rotY = wrap360((int)std::lround(yaw));
    int p = (int)std::lround(pitch);
    if (p < 0) p += 360;
    e.rotX = wrap360(p);
}
extern "C" float engine_entity_look_yaw(int s) {
    if (!active_slot(s)) return 0.f;
    if (g.entities[s].lookFine) return g.entities[s].lookYaw;
    return (float)g.entities[s].rotY;
}
extern "C" float engine_entity_look_pitch(int s) {
    if (!active_slot(s)) return 0.f;
    if (g.entities[s].lookFine) return g.entities[s].lookPitch;
    int p = g.entities[s].rotX;
    if (p > 180) p -= 360;
    return (float)p;
}

/* Column-major. R = Ry(rotY) * Rx(rotX) * Rz(-rotDeg).
   rotX = rotY = 0 is the old Z-only spin. */
static void mat4_ident(float* m) {
    std::memset(m, 0, 16 * sizeof(float));
    m[0] = m[5] = m[10] = m[15] = 1.f;
}
static void mat4_mul(float* o, const float* a, const float* b) {
    float t[16];
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            t[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1]
                         + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
        }
    }
    std::memcpy(o, t, sizeof(t));
}
static void orient_matrix(float* m, int rotX, int rotY, int rotDeg) {
    constexpr float k = 0.017453292519943295f;
    float rz[16], rx[16], ry[16], t[16];
    mat4_ident(rz);
    mat4_ident(rx);
    mat4_ident(ry);
    float az = -(float)rotDeg * k, ax = (float)rotX * k, ay = (float)rotY * k;
    float cz = std::cos(az), sz = std::sin(az);
    float cx = std::cos(ax), sx = std::sin(ax);
    float cy = std::cos(ay), sy = std::sin(ay);
    rz[0] = cz; rz[4] = -sz; rz[1] = sz; rz[5] = cz;
    rx[5] = cx; rx[9] = -sx; rx[6] = sx; rx[10] = cx;
    ry[0] = cy; ry[8] = sy; ry[2] = -sy; ry[10] = cy;
    mat4_mul(t, rx, rz);
    mat4_mul(m, ry, t);
}
static void orient_extract(const float* m, int* rotX, int* rotY, int* rotDeg) {
    float sx = -m[9];
    if (sx > 1.f) sx = 1.f;
    if (sx < -1.f) sx = -1.f;
    float cx = std::sqrt(m[1] * m[1] + m[5] * m[5]);
    float pitch, yaw, roll;
    if (cx > 1e-4f) {
        pitch = std::atan2(sx, cx);
        yaw = std::atan2(m[8], m[10]);
        roll = std::atan2(m[1], m[5]);
    } else {
        pitch = std::atan2(sx, 0.f);
        yaw = std::atan2(-m[2], m[0]);
        roll = 0.f;
    }
    constexpr float k = 57.29577951308232f;
    *rotX = wrap360((int)std::lround(pitch * k));
    *rotY = wrap360((int)std::lround(yaw * k));
    *rotDeg = wrap360((int)std::lround(-roll * k));
}
static void axis_matrix(float* m, int axis, int deltaDeg) {
    mat4_ident(m);
    float a = (float)deltaDeg * 0.017453292519943295f;
    if (axis == 3) a = -a;
    float c = std::cos(a), s = std::sin(a);
    if (axis == 1) { m[5] = c; m[9] = -s; m[6] = s; m[10] = c; }
    else if (axis == 2) { m[0] = c; m[8] = s; m[2] = -s; m[10] = c; }
    else { m[0] = c; m[4] = -s; m[1] = s; m[5] = c; }
}

struct XGrab {
    int slot = -1;
    int x = 0, y = 0, z = 0, w = 0, h = 0, vis = 0;
    int rot = 0, rotX = 0, rotY = 0;
    int kind = 0;       /* 0 box, 1 cylinder, 2 sphere or model */
    int autoDepth = 0;
};
static std::vector<XGrab> g_xgrab;

static int entity_visual_depth(const Entity& e) {
    if (e.depth > 0) return e.depth;
    if (e.kind == "cube" || e.kind == "cylinder") return std::max(4, e.w);
    if (e.kind == "model") return std::max(4, std::max(e.w, e.h));
    return std::max(4, std::min(e.w, e.h));
}
static int scale_dim(int base, double factor) {
    int v = (int)std::lround((double)base * factor);
    if (v < 4) v = 4;
    if (v > 100000) v = 100000;
    return v;
}

extern "C" void engine_xform_grab_begin(void) { g_xgrab.clear(); }
extern "C" void engine_xform_grab_add(int slot) {
    if (!active_slot(slot)) return;
    for (const XGrab& it : g_xgrab) if (it.slot == slot) return;
    const Entity& e = g.entities[slot];
    XGrab row;
    row.slot = slot;
    row.x = e.x; row.y = e.y; row.z = e.z;
    row.w = e.w; row.h = e.h;
    row.vis = entity_visual_depth(e);
    row.rot = e.rotDeg; row.rotX = e.rotX; row.rotY = e.rotY;
    row.autoDepth = e.depth <= 0 ? 1 : 0;
    if (e.kind == "sphere" || e.kind == "model") row.kind = 2;
    else if (e.kind == "cylinder" || e.kind == "capsule") row.kind = 1;
    g_xgrab.push_back(row);
}
extern "C" void engine_xform_grab_scale(double factor, int axis) {
    if (factor < 0.05) factor = 0.05;
    if (factor > 6.0) factor = 6.0;
    if (axis < 0 || axis > 3) axis = 0;
    for (const XGrab& row : g_xgrab) {
        if (!active_slot(row.slot)) continue;
        int ax = axis;
        if (row.kind == 2) ax = 0;
        bool dw = false, dh = false, dd = false;
        if (ax == 0) { dw = dh = dd = true; }
        else if (row.kind == 1) {
            if (ax == 2) dh = true;
            else { dw = true; dd = true; }
        } else {
            if (ax == 1) dw = true;
            if (ax == 2) dh = true;
            if (ax == 3) dd = true;
        }
        int nw = row.w, nh = row.h, nv = row.vis;
        if (row.kind == 2) {
            int s = scale_dim(std::max(row.w, row.h), factor);
            nw = nh = nv = s;
            dw = dh = dd = true;
        } else {
            if (dw) nw = scale_dim(row.w, factor);
            if (dh) nh = scale_dim(row.h, factor);
            if (dd) nv = scale_dim(row.vis, factor);
        }
        if (nw != row.w) engine_entity_set_w(row.slot, nw);
        if (nh != row.h) engine_entity_set_h(row.slot, nh);
        if (dw) engine_entity_set_x(row.slot, (int)std::lround((row.x + row.w / 2.0) - nw / 2.0));
        if (dh) engine_entity_set_y(row.slot, (int)std::lround((row.y + row.h / 2.0) - nh / 2.0));
        if (dd) {
            engine_entity_set_depth(row.slot, nv);
            engine_entity_set_z(row.slot, (int)std::lround((row.z + row.vis / 2.0) - nv / 2.0));
        } else if (row.autoDepth && (dw || dh)) {
            /* depth 0 follows width. Pin it so this axis does not drag the others. */
            engine_entity_set_depth(row.slot, row.vis);
        }
    }
}
static float g_orientX = 1.f, g_orientY = 0.f, g_orientZ = 0.f;

extern "C" void engine_orient_vec(int slot, float x, float y, float z) {
    g_orientX = x;
    g_orientY = y;
    g_orientZ = z;
    if (!active_slot(slot)) return;
    float m[16];
    const Entity& e = g.entities[slot];
    orient_matrix(m, e.rotX, e.rotY, e.rotDeg);
    g_orientX = m[0] * x + m[4] * y + m[8] * z;
    g_orientY = m[1] * x + m[5] * y + m[9] * z;
    g_orientZ = m[2] * x + m[6] * y + m[10] * z;
}
extern "C" float engine_orient_x() { return g_orientX; }
extern "C" float engine_orient_y() { return g_orientY; }
extern "C" float engine_orient_z() { return g_orientZ; }

extern "C" void engine_xform_grab_spin_local(int axis, int deltaDeg, int local) {
    if (axis < 1 || axis > 3) return;
    for (const XGrab& row : g_xgrab) {
        if (!active_slot(row.slot)) continue;
        float base[16], turn[16], out[16];
        orient_matrix(base, row.rotX, row.rotY, row.rot);
        axis_matrix(turn, axis, deltaDeg);
        if (local) mat4_mul(out, base, turn);
        else       mat4_mul(out, turn, base);
        int rx = 0, ry = 0, rz = 0;
        orient_extract(out, &rx, &ry, &rz);
        engine_entity_set_rot_x(row.slot, rx);
        engine_entity_set_rot_y(row.slot, ry);
        engine_entity_set_rot(row.slot, rz);
    }
}
extern "C" void engine_xform_grab_spin(int axis, int deltaDeg) {
    engine_xform_grab_spin_local(axis, deltaDeg, 0);
}
extern "C" int engine_entity_z(int s)     { return active_slot(s) ? g.entities[s].z : 0; }
extern "C" int engine_entity_depth(int s) { return active_slot(s) ? g.entities[s].depth : 0; }
extern "C" const char* engine_entity_model(int s) { return active_slot(s) ? g.entities[s].model.c_str() : ""; }

static void entity_propagate_dz(int slot, int dz) {
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (!active_slot(s) || g.entities[s].parentSlot != slot) continue;
        g.entities[s].z += dz;
        entity_propagate_dz(s, dz);
    }
}
/* Like set_x, set_y and set_z at once, with fractions of a pixel. The
   fractions show in Play, in 3D scenes. */
extern "C" void engine_entity_set_exact(int s, float x, float y, float z) {
    if (!active_slot(s) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
    Entity& e = g.entities[s];
    const int nx = (int)std::lround(x), ny = (int)std::lround(y), nz = (int)std::lround(z);
    const int dx = nx - e.x, dy = ny - e.y, dz = nz - e.z;
    e.x = nx; e.y = ny; e.z = nz;
    if (dx || dy) entity_propagate_delta(s, dx, dy);
    if (dz) entity_propagate_dz(s, dz);
    if (jolt_active()) pose3d_fine_hook(e, x - nx, y - ny, z - nz, nullptr);
    if (dx || dy || dz || jolt_active()) physics_apply_entity(e);
}
extern "C" void engine_entity_set_z(int s, int v) {
    if (!active_slot(s)) return;
    int dz = v - g.entities[s].z;
    if (dz == 0) return;
    g.entities[s].z = v;
    entity_propagate_dz(s, dz);
    if (jolt_active()) {   /* 3D physics: the body goes along, as with x and y */
        physics_apply_entity(g.entities[s]);
        return;
    }
    /* Depth changed: wake the body so the 3D contact filter re-checks pairs. */
    if (g.physWorld && g.entities[s].body) g.entities[s].body->SetAwake(true);
}
extern "C" void engine_entity_set_depth(int s, int v) {
    if (!active_slot(s)) return;
    g.entities[s].depth = v < 0 ? 0 : v;
    if (g.physWorld && g.entities[s].body) g.entities[s].body->SetAwake(true);
}
extern "C" int engine_entity_light_intensity(int s) { return active_slot(s) ? g.entities[s].lightIntensity : 0; }
extern "C" int engine_entity_light_range(int s)     { return active_slot(s) ? g.entities[s].lightRange : 0; }
extern "C" int engine_entity_light_angle(int s)     { return active_slot(s) ? g.entities[s].lightAngle : 0; }
extern "C" int engine_entity_light_tilt(int s)      { return active_slot(s) ? g.entities[s].lightTilt : 0; }
extern "C" void engine_entity_set_light_intensity(int s, int v) {
    if (active_slot(s)) g.entities[s].lightIntensity = std::clamp(v, 0, 1000);
}
extern "C" void engine_entity_set_light_range(int s, int v) {
    if (active_slot(s)) g.entities[s].lightRange = std::clamp(v, 1, 100000);
}
extern "C" void engine_entity_set_light_angle(int s, int v) {
    if (active_slot(s)) g.entities[s].lightAngle = std::clamp(v, 1, 179);
}
extern "C" void engine_entity_set_light_tilt(int s, int v) {
    if (active_slot(s)) g.entities[s].lightTilt = std::clamp(v, -90, 90);
}
extern "C" int engine_entity_visible(int s) {
    return active_slot(s) && g.entities[s].visible ? 1 : 0;
}
extern "C" void engine_entity_set_visible(int s, int on) {
    if (active_slot(s)) g.entities[s].visible = on != 0;
}

static int clamp_ch(int v) { return std::clamp(v, 0, 255); }

static bool entity_is_button(const Entity& e) {
    return e.kind == "button" || e.kind == "ui_button";
}

static Entity::BtnTint* button_tint(Entity& e, int which) {
    if (which == 1) return &e.btnPress;
    if (which == 2) return &e.btnOn;
    if (which == 3) return &e.btnOnHover;
    return &e.btnHover;
}
static const Entity::BtnTint* button_tint(const Entity& e, int which) {
    if (which == 1) return &e.btnPress;
    if (which == 2) return &e.btnOn;
    if (which == 3) return &e.btnOnHover;
    return &e.btnHover;
}
static int tint_ch(const Entity::BtnTint& t, int channel) {
    if (channel == 1) return t.g;
    if (channel == 2) return t.b;
    return t.r;
}

/* which 0 hover, 1 pressed, 2 on, 3 on+hover. Ignores the pointer. */
/* A dark button (modern themes) gets lighter on hover and press, not darker. */
static bool button_dark(int r, int g, int b) { return r * 299 + g * 587 + b * 114 < 80 * 1000; }

static void button_resolved_rgb(const Entity& e, int which, int& r, int& g, int& b) {
    const Entity::BtnTint* t = button_tint(e, which);
    if (which == 2) {
        if (t->custom) { r = t->r; g = t->g; b = t->b; }
        else { r = clamp_ch(e.r + 36); g = clamp_ch(e.g + 36); b = clamp_ch(e.b + 36); }
        return;
    }
    if (which == 3) {
        int or_, og, ob;
        button_resolved_rgb(e, 2, or_, og, ob);
        if (t->custom) { r = t->r; g = t->g; b = t->b; }
        else { r = clamp_ch(or_ - 36); g = clamp_ch(og - 36); b = clamp_ch(ob - 36); }
        return;
    }
    if (t->custom) { r = t->r; g = t->g; b = t->b; return; }
    int amt = (which == 1) ? 56 : 36;
    if (button_dark(e.r, e.g, e.b)) amt = (which == 1) ? -10 : -24;   /* dark buttons light up */
    r = clamp_ch(e.r - amt);
    g = clamp_ch(e.g - amt);
    b = clamp_ch(e.b - amt);
}

extern "C" int engine_entity_button_color(int slot, int which, int channel) {
    if (!active_slot(slot)) return 0;
    return tint_ch(*button_tint(g.entities[slot], which), channel);
}
extern "C" void engine_entity_set_button_color(int slot, int which, int r, int g_, int b) {
    if (!active_slot(slot)) return;
    Entity::BtnTint* t = button_tint(g.entities[slot], which);
    t->r = clamp_ch(r); t->g = clamp_ch(g_); t->b = clamp_ch(b); t->custom = 1;
}
extern "C" int engine_entity_button_custom(int slot, int which) {
    if (!active_slot(slot)) return 0;
    return button_tint(g.entities[slot], which)->custom ? 1 : 0;
}
extern "C" void engine_entity_set_button_custom(int slot, int which, int on) {
    if (!active_slot(slot)) return;
    button_tint(g.entities[slot], which)->custom = on != 0;
}
extern "C" int engine_entity_button_resolved(int slot, int which, int channel) {
    if (!active_slot(slot)) return 0;
    int r = 0, gg = 0, b = 0;
    button_resolved_rgb(g.entities[slot], which, r, gg, b);
    if (channel == 1) return gg;
    if (channel == 2) return b;
    return r;
}
extern "C" int engine_entity_button_fill(int slot, int hovered, int held, int channel) {
    if (!active_slot(slot)) return 0;
    Entity e = g.entities[slot];
    ui_style_base_rgb(slot, e.r, e.g, e.b);   /* theme color, unless the element has its own */
    int r = e.r, g = e.g, b = e.b;
    if (!entity_is_button(e)) {
        if (channel == 1) return g;
        if (channel == 2) return b;
        return r;
    }
    if (e.btnToggle && e.btnToggled) button_resolved_rgb(e, 2, r, g, b);
    if (held) {
        if (e.btnPress.custom) { r = e.btnPress.r; g = e.btnPress.g; b = e.btnPress.b; }
        else {
            int d = button_dark(r, g, b) ? -10 : 28;
            r = clamp_ch(r - d); g = clamp_ch(g - d); b = clamp_ch(b - d);
        }
    } else if (hovered) {
        if (e.btnToggle && e.btnToggled) button_resolved_rgb(e, 3, r, g, b);
        else button_resolved_rgb(e, 0, r, g, b);
    }
    if (channel == 1) return g;
    if (channel == 2) return b;
    return r;
}
extern "C" int engine_entity_button_toggle(int slot) {
    return active_slot(slot) && g.entities[slot].btnToggle ? 1 : 0;
}
extern "C" void engine_entity_set_button_toggle(int slot, int on) {
    if (active_slot(slot)) g.entities[slot].btnToggle = on != 0;
}
extern "C" int engine_entity_button_toggled(int slot) {
    return active_slot(slot) && g.entities[slot].btnToggled ? 1 : 0;
}
extern "C" void engine_entity_set_button_toggled(int slot, int on) {
    if (active_slot(slot)) g.entities[slot].btnToggled = on != 0;
}
extern "C" void engine_entity_copy_button(int dst, int src) {
    if (!active_slot(dst) || !active_slot(src)) return;
    Entity& d = g.entities[dst];
    const Entity& s = g.entities[src];
    d.btnHover = s.btnHover;
    d.btnPress = s.btnPress;
    d.btnOn = s.btnOn;
    d.btnOnHover = s.btnOnHover;
    d.btnToggle = s.btnToggle;
    d.btnToggled = s.btnToggled;
    d.btnScript = s.btnScript;
    d.btnFn = s.btnFn;
}

static std::string button_action_text(const char* s) {
    std::string v = s ? s : "";
    std::string o;
    o.reserve(v.size());
    for (unsigned char c : v) {
        if (c == '|' || c == '\n' || c == '\r') continue;
        o += (char)c;
        if (o.size() >= 240) break;
    }
    return o;
}

extern "C" const char* engine_entity_button_script(int slot) {
    return active_slot(slot) ? g.entities[slot].btnScript.c_str() : "";
}
extern "C" void engine_entity_set_button_script(int slot, const char* s) {
    if (!active_slot(slot)) return;
    g.entities[slot].btnScript = button_action_text(s);
}
extern "C" const char* engine_entity_button_fn(int slot) {
    return active_slot(slot) ? g.entities[slot].btnFn.c_str() : "";
}
extern "C" void engine_entity_set_button_fn(int slot, const char* s) {
    if (!active_slot(slot)) return;
    g.entities[slot].btnFn = button_action_text(s);
}
extern "C" int engine_entity_shown(int s) {
    return entity_shown(s) ? 1 : 0;
}

/* Scene-wide render mode: 0 = 2D (editor play / EyescirePlayer), 1 = 3D
 * (EyescirePlayer3D). Saved as a RENDER line. */
extern "C" int  engine_scene_render3d() { return g.render3d ? 1 : 0; }
extern "C" void engine_scene_set_render3d(int on) { g.render3d = on != 0; }
extern "C" int engine_scene_clear_r() { return g.clearR; }
extern "C" int engine_scene_clear_g() { return g.clearG; }
extern "C" int engine_scene_clear_b() { return g.clearB; }
extern "C" void engine_scene_set_clear(int r, int g_, int b) {
    if (r < 0) r = 0; if (r > 255) r = 255;
    if (g_ < 0) g_ = 0; if (g_ > 255) g_ = 255;
    if (b < 0) b = 0; if (b > 255) b = 255;
    g.clearR = r; g.clearG = g_; g.clearB = b;
}
extern "C" float engine_scene_fov() { return g.sceneFov; }
extern "C" void engine_scene_set_fov(float deg) {
    if (deg < 20.0f) deg = 20.0f;
    if (deg > 120.0f) deg = 120.0f;
    g.sceneFov = deg;
}

extern "C" int engine_scene_sky() {
    if (g.skyMode < 0 || g.skyMode > 5) return 0;
    return g.skyMode;
}
extern "C" void engine_scene_set_sky(int mode) {
    if (mode < 0) mode = 0;
    if (mode > 5) mode = 5;
    g.skyMode = mode;
}
extern "C" const char* engine_scene_sky_face(int face) {
    if (face < 0 || face > 5) return "";
    return g.skyFace[face].c_str();
}
extern "C" void engine_scene_set_sky_face(int face, const char* path) {
    if (face < 0 || face > 5) return;
    std::string clean = path ? path : "";
    for (char& c : clean) if (c == '|' || c == '\r' || c == '\n') c = ' ';
    g.skyFace[face] = proj_relativise(clean);
}

extern "C" void engine_entity_set_camera(int s, int on) {
    if (!active_slot(s)) return;
    if (on) {
        for (Entity& e : g.entities)
            if (e.active) e.isCamera = false;
        g.entities[s].isCamera = true;
    } else {
        g.entities[s].isCamera = false;
    }
}
extern "C" int engine_find_main_camera() {
    const int mine = players_main_camera();   /* split screen: the one of the script's player */
    if (mine >= 0) return mine;
    for (int i = 0; i < (int)g.entities.size(); ++i)
        if (g.entities[i].active && g.entities[i].isCamera) return i;
    return -1;
}
extern "C" void engine_entity_set_color(int s, int r, int g_, int b) {
    if (!active_slot(s)) return;
    g.entities[s].r = clamp_ch(r);
    g.entities[s].g = clamp_ch(g_);
    g.entities[s].b = clamp_ch(b);
}
extern "C" void engine_entity_set_alpha(int s, int a) {
    if (!active_slot(s)) return;
    g.entities[s].a = clamp_ch(a);
}
/* Older scenes stored the widget type in the name and left kind as "rect".
   Lock that type onto kind before the name changes, so renaming a panel or
   button does not turn it into a world sprite. */
static bool legacy_widget_name(const std::string& n) {
    return n == "empty" || n == "panel" || n == "button" || n == "checkbox"
        || n == "toggle" || n == "slider" || n == "bar" || n == "field";
}

extern "C" void engine_entity_set_name(int s, const char* v) {
    if (!active_slot(s) || !v) return;
    Entity& e = g.entities[s];
    if (e.kind == "rect" && legacy_widget_name(e.name)) e.kind = e.name;
    e.name = v;
}
extern "C" void engine_entity_set_kind(int s, const char* v) {
    if (active_slot(s) && v) g.entities[s].kind = v;
}
extern "C" void engine_entity_set_text(int s, const char* v) {
    if (active_slot(s) && v) g.entities[s].text = v;
}
/* If `s` looks like a path inside the currently-open project, return it as a
 * forward-slashed relative path (e.g. "assets/player.png") so the scene file
 * stays portable. Otherwise return it unchanged. */
static std::string proj_relativise(const std::string& s) {
    if (s.empty()) return s;
    if (!g.projLoaded || g.projRoot.empty()) return s;
    std::error_code ec;
    fs::path p(s);
    if (!p.is_absolute()) return s;
    fs::path rel = fs::relative(p, fs::path(g.projRoot), ec);
    if (ec) return s;
    std::string r = rel.generic_string();
    /* a "../foo" relative path means it's outside the project root; keep absolute. */
    if (r.empty() || r.rfind("..", 0) == 0) return s;
    return r;
}

/* Inverse of proj_relativise: turn a possibly-relative asset path into an
 * absolute path we can hand to the image loader. */
#ifndef _WIN32
/* The file as it is really spelled. Windows does not care about capitals and
   Linux does, so a project made there may ask for "Assets/Tree.PNG". */
static std::string path_as_spelled(const std::string& path) {
    struct Seen { std::string real; double until; };
    static std::unordered_map<std::string, Seen> seen;
    const double now = engine_now_ms();
    auto it = seen.find(path);
    if (it != seen.end() && (it->second.until < 0 || now < it->second.until)) return it->second.real;
    if (seen.size() > 5000) seen.clear();
    std::error_code ec;
    if (fs::exists(path, ec)) { seen[path] = { path, -1 }; return path; }
    fs::path real;
    bool ok = true;
    for (const fs::path& part : fs::path(path)) {
        fs::path next = real / part;
        if (ok && !fs::exists(next, ec)) {
            ok = false;
            for (auto d = fs::directory_iterator(real.empty() ? fs::path(".") : real, ec); !ec && d != fs::directory_iterator(); d.increment(ec))
                if (strcasecmp(d->path().filename().c_str(), part.c_str()) == 0) { next = real / d->path().filename(); ok = true; break; }
        }
        real = next;
    }
    const std::string out = ok ? real.string() : path;
    seen[path] = { out, now + 2000 };   /* it may be made any moment */
    return out;
}
#endif

static std::string asset_resolve(const std::string& given) {
    if (given.empty()) return given;
#ifndef _WIN32
    std::string s = given;
    for (char& c : s) if (c == '\\') c = '/';
    if (s[0] != '/' && g.projLoaded && !g.projRoot.empty()) s = g.projRoot + (g.projRoot.back() == '/' ? "" : "/") + s;
    return path_as_spelled(s);
#else
    const std::string& s = given;
    /* the usual "assets/x.png": joined by hand, since this runs for every
       picture drawn and a path object converts to wide letters and back */
    if (s[0] != '/' && s[0] != '\\' && s.find(':') == std::string::npos) {
        if (!g.projLoaded || g.projRoot.empty()) return s;
        const char last = g.projRoot.back();
        return last == '/' || last == '\\' ? g.projRoot + s : g.projRoot + "\\" + s;
    }
    fs::path p(s);
    if (p.is_absolute()) return s;
    if (g.projLoaded && !g.projRoot.empty()) {
        return (fs::path(g.projRoot) / p).string();
    }
    return s;
#endif
}

/* A .ttf beside the project is not an installed Windows font. Reading its
   family name and adding it for this process lets labels draw with it. */
static bool path_is_font_file(const std::string& p) {
    if (p.size() < 4) return false;
    std::string e = p.substr(p.size() - 4);
    for (char& c : e) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return e == ".ttf" || e == ".otf";
}

static std::string ttf_family_from_bytes(const std::vector<uint8_t>& raw) {
    if (raw.size() < 12) return {};
    std::vector<unsigned char> b(raw.begin(), raw.end());
    auto ru16 = [&](size_t o) -> int {
        if (o + 2 > b.size()) return 0;
        return ((int)b[o] << 8) | (int)b[o + 1];
    };
    auto ru32 = [&](size_t o) -> unsigned {
        if (o + 4 > b.size()) return 0;
        return ((unsigned)b[o] << 24) | ((unsigned)b[o + 1] << 16) |
               ((unsigned)b[o + 2] << 8) | (unsigned)b[o + 3];
    };
    int ntab = ru16(4);
    unsigned nameOff = 0, nameLen = 0;
    for (int i = 0; i < ntab; ++i) {
        size_t o = 12 + (size_t)i * 16;
        if (o + 16 > b.size()) break;
        if (b[o] == 'n' && b[o + 1] == 'a' && b[o + 2] == 'm' && b[o + 3] == 'e') {
            nameOff = ru32(o + 8);
            nameLen = ru32(o + 12);
        }
    }
    if (nameLen < 6 || nameOff + nameLen > b.size()) return {};
    int count = ru16(nameOff + 2);
    int store = ru16(nameOff + 4);
    std::string mac, win;
    for (int i = 0; i < count; ++i) {
        size_t o = nameOff + 6 + (size_t)i * 12;
        if (o + 12 > b.size()) break;
        int plat = ru16(o), nid = ru16(o + 6), len = ru16(o + 8), noff = ru16(o + 10);
        if (nid != 1) continue;
        size_t s = nameOff + store + noff;
        if (s + len > b.size()) continue;
        std::string face;
        if (plat == 3 || plat == 0) {
            for (int k = 0; k + 1 < len; k += 2)
                face.push_back((char)b[s + k + 1]);
        } else {
            face.assign((const char*)b.data() + s, (size_t)len);
        }
        if (face.empty()) continue;
        if (plat == 3) win = face;
        else if (mac.empty()) mac = face;
    }
    return !win.empty() ? win : mac;
}

static std::unordered_map<std::string, std::string> g_fontFamilies;
static std::unordered_map<std::string, HFONT> g_fileFonts;

static std::string font_family_for(const std::string& rel) {
    if (!path_is_font_file(rel)) return {};
    std::string full = asset_resolve(rel);
    auto it = g_fontFamilies.find(full);
    if (it != g_fontFamilies.end()) return it->second;
    auto bytes = content_read_bytes(full);
    std::string face = ttf_family_from_bytes(bytes);
    if (face.empty()) {
        g_fontFamilies[full] = "";
        return {};
    }
#ifdef _WIN32
    if (engine_content_key_loaded()) {
        /* Protected game: install from memory, private to this process. */
        DWORD installed = 0;
        if (!AddFontMemResourceEx(bytes.data(), (DWORD)bytes.size(), nullptr, &installed) || installed == 0) {
            g_fontFamilies[full] = "";
            return {};
        }
        g_fontFamilies[full] = face;
        return face;
    }
    const std::string& loadPath = full;
    int n = MultiByteToWideChar(CP_ACP, 0, loadPath.c_str(), -1, nullptr, 0);
    if (n <= 0) return {};
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_ACP, 0, loadPath.c_str(), -1, w.data(), n);
    if (AddFontResourceExW(w.c_str(), 0x10 /* FR_PRIVATE */, nullptr) == 0) {
        g_fontFamilies[full] = "";
        return {};
    }
#else
    if (!lx_font_file(full)) {
        g_fontFamilies[full] = "";
        return {};
    }
#endif
    g_fontFamilies[full] = face;
    return face;
}

#ifdef _WIN32
static HFONT font_cached(const std::string& face, int px) {
    if (px < 6) px = 6;
    if (px > 400) px = 400;
    std::string key = face + "|" + std::to_string(px) + "|file";
    auto it = g_fileFonts.find(key);
    if (it != g_fileFonts.end()) return it->second;
    HFONT f = CreateFontA(
        -px, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, FF_DONTCARE, face.c_str());
    if (f) g_fileFonts[key] = f;
    return f;
}

static HFONT font_select_file(const char* path, int px) {
    if (!g.backDC || !path || !*path) return nullptr;
    std::string face = font_family_for(path);
    if (face.empty()) return nullptr;
    HFONT f = font_cached(face, px);
    if (!f) return nullptr;
    dc_font(f);
    return f;
}

extern "C" int engine_text_file_width(const char* s, int px, const char* path) {
    if (!s) return 0;
    HFONT prev = g.font;
    if (!font_select_file(path, px)) {
        if (prev) dc_font(prev);
        return 0;
    }
    int w = engine_text_width(s);
    if (prev) dc_font(prev);
    return w;
}

extern "C" void engine_text_file(int x, int y, const char* s, int r, int g_, int b, int px, const char* path) {
    HFONT prev = g.font;
    if (!font_select_file(path, px)) {
        if (g.backDC && prev) dc_font(prev);
        return;
    }
    engine_text(x, y, s, r, g_, b);
    if (prev) dc_font(prev);
}
#else
/* Draws or measures with a font file, then puts the font back. */
template <class Use>
static void lx_with_font(const char* path, int px, Use use) {
    const std::string face = path && *path ? font_family_for(path) : std::string();
    if (face.empty()) return;
    const std::string was = g.fontFace;
    const int size = g.fontSize, bold = g.fontBold, italic = g.fontItalic;
    g.fontFace = face;
    g.fontSize = std::clamp(px, 6, 400);
    g.fontBold = g.fontItalic = 0;
    use();
    g.fontFace = was; g.fontSize = size; g.fontBold = bold; g.fontItalic = italic;
}
extern "C" int engine_text_file_width(const char* s, int px, const char* path) {
    int w = 0;
    lx_with_font(path, px, [&] { w = engine_text_width(s); });
    return w;
}
extern "C" void engine_text_file(int x, int y, const char* s, int r, int g_, int b, int px, const char* path) {
    lx_with_font(path, px, [&] { engine_text(x, y, s, r, g_, b); });
}
#endif

static bool music_path_is_wav(const std::string& p) {
    if (p.size() < 4) return false;
    std::string ext = p.substr(p.size() - 4);
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return ext == ".wav";
}

#ifdef _WIN32
static void music_apply_volume() {
    DWORD v = (DWORD)((g.musicVolume * 65535) / 1000);
    DWORD vol = v | (v << 16);
    waveOutSetVolume(nullptr, vol);

    if (!g.musicPlaying) return;
    char cmd[64];
    std::snprintf(cmd, sizeof(cmd), "setaudio eyescireMusic volume to %d", g.musicVolume);
    mciSendStringA(cmd, nullptr, 0, nullptr);
}

static std::vector<uint8_t> g_musicWav; /* decrypted WAV PlaySound reads from */

static void music_close() {
    PlaySoundA(nullptr, nullptr, 0);
    g_musicWav.clear();
    g_musicWav.shrink_to_fit();
    mciSendStringA("stop eyescireMusic", nullptr, 0, nullptr);
    mciSendStringA("close eyescireMusic", nullptr, 0, nullptr);
    g.musicPlaying = false;
}

extern "C" int engine_music_play(const char* path, int loop) {
    if (!path || !*path) return 0;
    music_close();

    std::string resolved = asset_resolve(path);
    if (!fs::exists(resolved)) {
        std::string fallback = (fs::path(engine_exe_dir()) / path).string();
        if (fs::exists(fallback)) resolved = fallback;
        else {
            log_push(std::string("[music] missing: ") + path);
            return 0;
        }
    }
    music_apply_volume();

    if (music_path_is_wav(resolved) && engine_content_key_loaded()) {
        /* Protected game: play straight from memory, no file on disk. */
        g_musicWav = content_read_bytes(resolved);
        if (g_musicWav.empty()) return 0;
        UINT flags = SND_MEMORY | SND_ASYNC | SND_NODEFAULT;
        if (loop) flags |= SND_LOOP;
        if (PlaySoundA((LPCSTR)g_musicWav.data(), nullptr, flags)) {
            g.musicPlaying = true;
            return 1;
        }
        g_musicWav.clear();
        log_push(std::string("[music] PlaySound failed: ") + path);
        return 0;
    }

    const std::string source = resolved;
    resolved = content_resolve_path(resolved);
    if (resolved.empty()) return 0;

    if (music_path_is_wav(resolved)) {
        UINT flags = SND_FILENAME | SND_ASYNC;
        if (loop) flags |= SND_LOOP;
        if (PlaySoundA(resolved.c_str(), nullptr, flags)) {
            g.musicPlaying = true;
            return 1;
        }
        log_push(std::string("[music] PlaySound failed: ") + resolved);
        return 0;
    }

    char cmd[1024];
    std::snprintf(cmd, sizeof(cmd), "open \"%s\" type mpegvideo alias eyescireMusic", resolved.c_str());
    if (mciSendStringA(cmd, nullptr, 0, nullptr) != 0) {
        log_push(std::string("[music] MCI open failed: ") + resolved);
        return 0;
    }
    /* MCI holds the file open: a decrypted temp copy can go from disk now. */
    content_temp_release(resolved, source);

    const char* playCmd = loop ? "play eyescireMusic repeat" : "play eyescireMusic";
    if (mciSendStringA(playCmd, nullptr, 0, nullptr) != 0) {
        mciSendStringA("close eyescireMusic", nullptr, 0, nullptr);
        log_push(std::string("[music] MCI play failed: ") + resolved);
        return 0;
    }

    g.musicPlaying = true;
    return 1;
}
#else
static void music_apply_volume();   /* sfx.inl */
static void music_close();
#endif

extern "C" void engine_music_stop() {
    music_close();
}

extern "C" int engine_music_playing() {
    return g.musicPlaying ? 1 : 0;
}

extern "C" void engine_music_set_volume(int percent) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    g.musicVolume = percent * 10;
    music_apply_volume();
}

extern "C" int engine_music_volume() {
    return g.musicVolume / 10;
}

extern "C" void engine_sfx_set_volume(int percent) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    g.sfxVolume = percent * 10;
}

extern "C" int engine_sfx_volume() {
    return g.sfxVolume / 10;
}

extern "C" void engine_set_autosave(int on) {
    g.autosaveEnabled = (on != 0);
}

extern "C" int engine_autosave() {
    return g.autosaveEnabled ? 1 : 0;
}

extern "C" void engine_entity_set_sprite(int s, const char* v) {
    if (!active_slot(s) || !v) return;
    Entity& e = g.entities[s];
    if (e.spriteId != 0) {
        engine_image_free(e.spriteId);
        e.spriteId = 0;
    }
    e.sprite = proj_relativise(v);
    if (!e.sprite.empty()) {
        std::string p = asset_resolve(e.sprite);
        e.spriteId = engine_image_load(p.c_str());
    }
}
extern "C" void engine_entity_set_script(int s, const char* v) {
    if (active_slot(s) && v) g.entities[s].script = v;
}
extern "C" void engine_entity_set_model(int s, const char* v) {
    if (active_slot(s) && v) g.entities[s].model = proj_relativise(v);
}
static void entity_set_tex_path(std::string& slot, const char* v) {
    if (!v) { slot.clear(); r3d::ent_maps_invalidate(); return; }
    std::string clean;
    for (char c : std::string(v)) if (c != '|' && c != '\r' && c != '\n') clean.push_back(c);
    if (clean.empty()) slot.clear();
    else slot = proj_relativise(clean);
    r3d::ent_maps_invalidate();
}
extern "C" const char* engine_entity_tex_albedo(int s) {
    return active_slot(s) ? g.entities[s].texAlbedo.c_str() : "";
}
extern "C" void engine_entity_set_tex_albedo(int s, const char* v) {
    if (active_slot(s)) entity_set_tex_path(g.entities[s].texAlbedo, v);
}
extern "C" const char* engine_entity_tex_normal(int s) {
    return active_slot(s) ? g.entities[s].texNormal.c_str() : "";
}
extern "C" void engine_entity_set_tex_normal(int s, const char* v) {
    if (active_slot(s)) entity_set_tex_path(g.entities[s].texNormal, v);
}
extern "C" const char* engine_entity_tex_rough(int s) {
    return active_slot(s) ? g.entities[s].texRough.c_str() : "";
}
extern "C" void engine_entity_set_tex_rough(int s, const char* v) {
    if (active_slot(s)) entity_set_tex_path(g.entities[s].texRough, v);
}
extern "C" const char* engine_entity_tex_metal(int s) {
    return active_slot(s) ? g.entities[s].texMetal.c_str() : "";
}
extern "C" void engine_entity_set_tex_metal(int s, const char* v) {
    if (active_slot(s)) entity_set_tex_path(g.entities[s].texMetal, v);
}
extern "C" const char* engine_entity_tex_height(int s) {
    return active_slot(s) ? g.entities[s].texHeight.c_str() : "";
}
extern "C" void engine_entity_set_tex_height(int s, const char* v) {
    if (active_slot(s)) entity_set_tex_path(g.entities[s].texHeight, v);
}
extern "C" const char* engine_entity_tex_ao(int s) {
    return active_slot(s) ? g.entities[s].texAO.c_str() : "";
}
extern "C" void engine_entity_set_tex_ao(int s, const char* v) {
    if (active_slot(s)) entity_set_tex_path(g.entities[s].texAO, v);
}
extern "C" int engine_entity_emis_r(int s) { return active_slot(s) ? g.entities[s].emisR : 255; }
extern "C" int engine_entity_emis_g(int s) { return active_slot(s) ? g.entities[s].emisG : 255; }
extern "C" int engine_entity_emis_b(int s) { return active_slot(s) ? g.entities[s].emisB : 255; }
extern "C" void engine_entity_set_emis_color(int s, int r, int g_, int b) {
    if (!active_slot(s)) return;
    g.entities[s].emisR = std::clamp(r, 0, 255);
    g.entities[s].emisG = std::clamp(g_, 0, 255);
    g.entities[s].emisB = std::clamp(b, 0, 255);
}
extern "C" int engine_entity_emis_strength(int s) { return active_slot(s) ? g.entities[s].emisStr : 0; }
extern "C" void engine_entity_set_emis_strength(int s, int v) {
    if (active_slot(s)) g.entities[s].emisStr = std::clamp(v, 0, 1000);
}
/* Recapture the reflection probe from where it stands now. */
extern "C" void engine_refl_probe_bake(void) { ++g_probeSerial; }
/* Bake every Light Probe Volume again from the scene as it is now. */
extern "C" void engine_gi_bake(void) { ++g_giBakeSerial; }
/* 0..100 while a volume bakes, 100 when done, -1 when not drawn (no Filament). */
extern "C" int engine_entity_gi_progress(int s) {
    if (!active_slot(s)) return -1;
    return r3d::fil_gi_progress(g.entities[s].id);
}
/* Light Probe Volume settings: 0 strength (0..300 %), 1 live (0/1),
   2 detail (1..3), 3 show probes in the editor (0/1). */
static int* gi_field(int s, int which) {
    if (!active_slot(s)) return nullptr;
    Entity& e = g.entities[s];
    switch (which) {
    case 0: return &e.giStrength;
    case 1: return &e.giLive;
    case 2: return &e.giDetail;
    case 3: return &e.giShow;
    default: return nullptr;
    }
}
extern "C" int engine_entity_gi(int s, int which) {
    int* f = gi_field(s, which);
    return f ? *f : 0;
}
extern "C" void engine_entity_set_gi(int s, int which, int v) {
    int* f = gi_field(s, which);
    if (!f) return;
    if (which == 0) *f = std::clamp(v, 0, 300);
    else if (which == 2) *f = std::clamp(v, 1, 3);
    else *f = v ? 1 : 0;
}

/* Light shadow settings: 0 cast (-1 auto, 0 off, 1 on), 1 softness (0..400). */
extern "C" int engine_entity_light_shadow(int s, int which) {
    if (!active_slot(s)) return 0;
    return which == 0 ? g.entities[s].lightShadow : (which == 1 ? g.entities[s].lightSoft : 0);
}
extern "C" void engine_entity_set_light_shadow(int s, int which, int v) {
    if (!active_slot(s)) return;
    if (which == 0) g.entities[s].lightShadow = std::clamp(v, -1, 1);
    else if (which == 1) g.entities[s].lightSoft = std::clamp(v, 0, 400);
}

/* Trail 3D settings. which: 0 shape (0 ribbon, 1 flat, 2 tube), 1 beam
   (0/1), 2 life ms (50..10000), 3 width px (1..512), 4 end width %
   (0..400), 5..8 end color r, g, b, a (0..255), 9 glow (0..400), 10 lit
   (0/1), 11 min speed px/s (0..4000), 12 soft edges (0..100), 13 beam
   length px (8..20000). End width can grow past the head (smoke). */
static int* trail_field(int s, int which, int* lo, int* hi) {
    if (!active_slot(s)) return nullptr;
    Entity& e = g.entities[s];
    struct F { int Entity::*m; int lo, hi; };
    static const F k[] = {
        { &Entity::trailShape, 0, 2 },   { &Entity::trailBeam, 0, 1 },
        { &Entity::trailLife, 50, 10000 }, { &Entity::trailWidth, 1, 512 },
        { &Entity::trailTaper, 0, 400 }, { &Entity::trailEndR, 0, 255 },
        { &Entity::trailEndG, 0, 255 },  { &Entity::trailEndB, 0, 255 },
        { &Entity::trailEndA, 0, 255 },  { &Entity::trailGlow, 0, 400 },
        { &Entity::trailLit, 0, 1 },     { &Entity::trailMinSpeed, 0, 4000 },
        { &Entity::trailSoft, 0, 100 },  { &Entity::trailLength, 8, 20000 },
    };
    if (which < 0 || which >= (int)(sizeof(k) / sizeof(k[0]))) return nullptr;
    if (lo) *lo = k[which].lo;
    if (hi) *hi = k[which].hi;
    return &(e.*(k[which].m));
}
extern "C" int engine_entity_trail(int s, int which) {
    int* f = trail_field(s, which, nullptr, nullptr);
    return f ? *f : 0;
}
extern "C" void engine_entity_set_trail(int s, int which, int v) {
    int lo = 0, hi = 0;
    int* f = trail_field(s, which, &lo, &hi);
    if (f) *f = std::clamp(v, lo, hi);
}
extern "C" const char* engine_entity_trail_target(int s) {
    if (!active_slot(s)) return "";
    return g.entities[s].trailTarget.c_str();
}
extern "C" void engine_entity_set_trail_target(int s, const char* name) {
    if (!active_slot(s)) return;
    g.entities[s].trailTarget = name ? name : "";
}
/* Ready-made looks: 0 sword slash, 1 rocket smoke, 2 laser, 3 magic,
   4 tire marks. Sets the head color too. */
extern "C" void engine_entity_trail_preset(int s, int preset) {
    if (!active_slot(s)) return;
    Entity& e = g.entities[s];
    /* shape beam life width taper  head rgba  end rgba  glow lit speed soft length */
    struct P { int v[18]; };
    static const P k[] = {
        { { 0, 0, 250, 28, 0,    235, 245, 255, 220,  120, 170, 255, 0,  120, 0, 160, 70, 320 } },
        { { 0, 0, 2500, 16, 400, 250, 205, 150, 210,  125, 125, 130, 0,  0, 1, 0, 100, 320 } },
        { { 0, 1, 500, 6, 100,   255, 60, 60, 255,    255, 60, 60, 255,  300, 0, 0, 80, 640 } },
        { { 0, 0, 900, 14, 0,    190, 120, 255, 255,  80, 200, 255, 0,   200, 0, 0, 60, 320 } },
        { { 1, 0, 8000, 10, 100, 25, 25, 28, 200,     25, 25, 28, 0,     0, 1, 64, 30, 320 } },
    };
    if (preset < 0 || preset >= (int)(sizeof(k) / sizeof(k[0]))) return;
    const int* v = k[preset].v;
    e.trailShape = v[0]; e.trailBeam = v[1]; e.trailLife = v[2]; e.trailWidth = v[3];
    e.trailTaper = v[4];
    e.r = v[5]; e.g = v[6]; e.b = v[7]; e.a = v[8];
    e.trailEndR = v[9]; e.trailEndG = v[10]; e.trailEndB = v[11]; e.trailEndA = v[12];
    e.trailGlow = v[13]; e.trailLit = v[14]; e.trailMinSpeed = v[15]; e.trailSoft = v[16];
    e.trailLength = v[17];
}

/* Terrain settings. which: 0 detail (0..3; resamples), 1 seed, 2 style
   (0 hills, 1 mountains, 2 plateaus, 3 valleys, 4 island, 5 flat), 3 rough,
   4 scale, 5 erode (0..100; used by generate), 6 rock slope degrees,
   7 sand level %, 8 snow level % (100 = none), 9 dirt patches, 10 texture
   size in meters. */
static int* terr_field(int s, int which, int* lo, int* hi) {
    if (!active_slot(s)) return nullptr;
    Entity& e = g.entities[s];
    struct F { int Entity::*m; int lo, hi; };
    static const F k[] = {
        { &Entity::terrDetail, 0, 3 },     { &Entity::terrSeed, 0, 999999 },
        { &Entity::terrStyle, 0, 5 },      { &Entity::terrRough, 0, 100 },
        { &Entity::terrScale, 0, 100 },    { &Entity::terrErode, 0, 100 },
        { &Entity::terrRockSlope, 5, 85 }, { &Entity::terrSandLevel, 0, 100 },
        { &Entity::terrSnowLevel, 0, 100 },{ &Entity::terrDirt, 0, 100 },
        { &Entity::terrTile, 1, 200 },
    };
    if (which < 0 || which >= (int)(sizeof(k) / sizeof(k[0]))) return nullptr;
    if (lo) *lo = k[which].lo;
    if (hi) *hi = k[which].hi;
    return &(e.*(k[which].m));
}
extern "C" int engine_entity_terrain(int s, int which) {
    int* f = terr_field(s, which, nullptr, nullptr);
    return f ? *f : 0;
}
extern "C" void engine_entity_set_terrain(int s, int which, int v) {
    int lo = 0, hi = 0;
    int* f = terr_field(s, which, &lo, &hi);
    if (!f) return;
    v = std::clamp(v, lo, hi);
    Entity& e = g.entities[s];
    if (which == 0) { if (e.kind == "terrain") terr_resample(e, v); else *f = v; return; }
    *f = v;
    if (which >= 6) terr_touch(e, false);
}
extern "C" const char* engine_entity_terrain_tex(int s, int layer) {
    if (!active_slot(s) || layer < 0 || layer > 4) return "";
    return g.entities[s].terrTex[layer].c_str();
}
extern "C" void engine_entity_set_terrain_tex(int s, int layer, const char* path) {
    if (!active_slot(s) || layer < 0 || layer > 4) return;
    entity_set_tex_path(g.entities[s].terrTex[layer], path);   /* project-relative, no separators */
    terr_touch(g.entities[s], false);
}
/* New hills from the generator settings (clears the paint). */
extern "C" void engine_terrain_generate(int s) {
    if (!active_slot(s) || g.entities[s].kind != "terrain") return;
    terr_generate(g.entities[s]);
}
/* Hills from a height map picture; 1 when it worked, 0 (and a log line) when
   the file could not be used, which leaves the terrain as it was. */
extern "C" int engine_terrain_load_heightmap(int s, const char* path, int full, int smooth) {
    if (!active_slot(s) || g.entities[s].kind != "terrain" || !path || !*path) return 0;
    Entity& e = g.entities[s];
    std::string ext = fs::path(path).extension().string();
    for (char& c : ext) c = (char)std::tolower((unsigned char)c);
    TerrMap m;
    std::string bad = terr_map_read(content_read_bytes(asset_resolve(path)), ext, m);
    if (!bad.empty()) {
        log_push("[terrain] height map " + std::string(path) + ": " + bad);
        return 0;
    }
    terr_from_map(e, m, full != 0, smooth);
    std::string say = "[terrain] " + e.name + ": " + std::to_string(m.w) + " x " + std::to_string(m.h)
                    + " height map, " + std::to_string(e.terrN) + " points a side";
    float want = (float)m.h / m.w, have = (float)terr_depth(e) / std::max(e.w, 1);
    if (want > have * 1.05f || want < have / 1.05f) {
        char b[96];
        std::snprintf(b, sizeof b, ". To keep the picture's shape, make its depth %.0f m", e.w * want / 32.f);
        say += b;
    }
    log_push(say);
    return 1;
}
/* Surface y (scene px) under scene x, z; -1e9 when outside the terrain. */
extern "C" double engine_terrain_height_at(int s, double x, double z) {
    float y;
    if (!active_slot(s) || !terr_ok(g.entities[s]) || !terr_surface_y(g.entities[s], (float)x, (float)z, y)) return -1e9;
    return y;
}
/* The first terrain under scene x, z (-1 = none), its surface y in *y. */
extern "C" int engine_terrain_find(double x, double z, double* y) {
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        float h;
        if (g.entities[s].active && terr_ok(g.entities[s]) && terr_surface_y(g.entities[s], (float)x, (float)z, h)) {
            if (y) *y = h;
            return s;
        }
    }
    return -1;
}
static std::unordered_map<int, float> g_terrTarget;   /* flatten / path height of the stroke, by slot */
/* Start a new stroke: the next flatten or path dab picks its height. */
extern "C" void engine_terrain_stroke(int s) { g_terrTarget[s] = -1.f; }
/* A brush dab at scene x, z. tool: 0 raise, 1 lower, 2 smooth, 3 flatten,
   4 noise, 5 erode, 6 path, 10..14 paint grass, dirt, rock, sand, snow,
   15 paint back to the rules. radius px, strength 0..100. 1 when it hit. */
extern "C" int engine_terrain_brush_at(int s, int tool, double x, double z, double radius, int strength) {
    if (!active_slot(s) || !terr_ok(g.entities[s])) return 0;
    Entity& e = g.entities[s];
    float u = (float)((x - e.x) / e.w), v = (float)((z - e.z) / terr_depth(e));
    if (u < -0.1f || u > 1.1f || v < -0.1f || v > 1.1f) return 0;
    auto it = g_terrTarget.find(s);
    float tgt = it == g_terrTarget.end() ? -1.f : it->second;
    terr_brush(e, u, v, tool, (float)radius, (float)strength, tgt);
    g_terrTarget[s] = tgt;
    return 1;
}
/* Paint a layer (0..4) over the whole terrain; -1 wipes the paint. */
extern "C" void engine_terrain_fill(int s, int layer) {
    if (!active_slot(s) || !terr_ok(g.entities[s])) return;
    Entity& e = g.entities[s];
    size_t n = (size_t)e.terrN * e.terrN;
    e.terrPaint.assign(n * kTerrLayers, 0);
    if (layer >= 0 && layer < kTerrLayers)
        for (size_t k = 0; k < n; ++k) e.terrPaint[k * kTerrLayers + layer] = 255;
    terr_touch(e, false);
}
/* Copy heights, paint and settings (duplicate). */
extern "C" void engine_entity_terrain_copy(int dst, int src) {
    if (!active_slot(dst) || !active_slot(src)) return;
    Entity& d = g.entities[dst];
    const Entity& s = g.entities[src];
    d.terrN = s.terrN; d.terrH = s.terrH; d.terrPaint = s.terrPaint;
    d.terrDetail = s.terrDetail; d.terrSeed = s.terrSeed; d.terrStyle = s.terrStyle;
    d.terrRough = s.terrRough; d.terrScale = s.terrScale; d.terrErode = s.terrErode;
    d.terrRockSlope = s.terrRockSlope; d.terrSandLevel = s.terrSandLevel; d.terrSnowLevel = s.terrSnowLevel;
    d.terrDirt = s.terrDirt; d.terrTile = s.terrTile;
    for (int l = 0; l < 5; ++l) d.terrTex[l] = s.terrTex[l];
    terr_touch(d, true);
}

/* Wipe what the trail has laid so far, e.g. after a teleport. */
extern "C" void engine_entity_trail_clear(int s) {
    if (active_slot(s)) ++g.entities[s].trailReset;
}

/* Fog Volume settings: 0 density (0..100), 1 edge softness (0..100). */
extern "C" int engine_entity_fog(int s, int which) {
    if (!active_slot(s)) return 0;
    return which == 0 ? g.entities[s].fogDensity : (which == 1 ? g.entities[s].fogEdge : 0);
}
extern "C" void engine_entity_set_fog(int s, int which, int v) {
    if (!active_slot(s)) return;
    if (which == 0) g.entities[s].fogDensity = std::clamp(v, 0, 100);
    else if (which == 1) g.entities[s].fogEdge = std::clamp(v, 0, 100);
}

/* Tree settings: 0 species (0 oak, 1 pine, 2 birch, 3 bush, 4 fern),
   1 look (0..3), 2 leaves (0..100). */
extern "C" int engine_entity_tree(int s, int which) {
    if (!active_slot(s)) return 0;
    const Entity& e = g.entities[s];
    return which == 0 ? e.treeSpecies : (which == 1 ? e.treeLook : (which == 2 ? e.treeLeaves : 0));
}
extern "C" void engine_entity_set_tree(int s, int which, int v) {
    if (!active_slot(s)) return;
    Entity& e = g.entities[s];
    if (which == 0) {
        int sp = std::clamp(v, 0, 4);
        if (sp != e.treeSpecies && e.h > 0) {
            /* keep the size relative to nature and the base on the ground */
            int h = std::max(8, (int)std::lround(e.h * kTreeNatH[sp] / kTreeNatH[std::clamp(e.treeSpecies, 0, 4)]));
            e.y += e.h - h; e.h = h;
            int w = std::max(8, (int)std::lround(e.h * kTreeNatW[sp] / kTreeNatH[sp]));
            int dx = (e.w - w) / 2, dz = ((e.depth > 0 ? e.depth : e.w) - w) / 2;
            e.x += dx; e.w = w;
            e.z += dz; e.depth = w;
        }
        e.treeSpecies = sp;
        /* bushes and ferns are walk-through */
        if (sp >= 3) e.hasBody = false;
    } else if (which == 1) e.treeLook = std::clamp(v, 0, 3);
    else if (which == 2) e.treeLeaves = std::clamp(v, 0, 100);
}

extern "C" int engine_entity_emis_light(int s) { return active_slot(s) ? g.entities[s].emisLight : 0; }
extern "C" void engine_entity_set_emis_light(int s, int v) {
    if (active_slot(s)) g.entities[s].emisLight = v ? 1 : 0;
}
extern "C" const char* engine_entity_tex_emissive(int s) {
    return active_slot(s) ? g.entities[s].texEmissive.c_str() : "";
}
extern "C" void engine_entity_set_tex_emissive(int s, const char* v) {
    if (active_slot(s)) entity_set_tex_path(g.entities[s].texEmissive, v);
}
/* Scatter settings: 0 on, 1 grass density, 2 grass height, 3 flowers,
   4 dry grass, 5 rock density, 6 rock size. */
static int* scatter_field(int s, int which) {
    if (!active_slot(s)) return nullptr;
    Entity& e = g.entities[s];
    switch (which) {
    case 0: return &e.scatterOn;
    case 1: return &e.grassDensity;
    case 2: return &e.grassHeight;
    case 3: return &e.flowerMix;
    case 4: return &e.dryMix;
    case 5: return &e.rockDensity;
    case 6: return &e.rockSize;
    case 7: return &e.forestTrees;
    case 8: return &e.forestBushes;
    case 9: return &e.forestSize;
    case 10: return &e.forestKind;
    default: return nullptr;
    }
}
extern "C" int engine_entity_scatter(int s, int which) {
    int* f = scatter_field(s, which);
    return f ? *f : 0;
}
extern "C" void engine_entity_set_scatter(int s, int which, int v) {
    int* f = scatter_field(s, which);
    if (!f) return;
    *f = which == 0 ? (v ? 1 : 0) : (which == 10 ? std::clamp(v, 0, 3) : std::clamp(v, 0, 100));
}
/* 1 when trees or bushes have been painted. */
extern "C" int engine_entity_forest_painted(int s) {
    return active_slot(s) && !g.entities[s].forestMask.empty() ? 1 : 0;
}
/* 1 when grass or rocks have been painted (the mask is not "everywhere"). */
extern "C" int engine_entity_scatter_painted(int s) {
    return active_slot(s) && !g.entities[s].scatterMask.empty() ? 1 : 0;
}
/* Sets a whole layer (0 grass, 1 rocks, 2 both) to 0..255. Filling both
   layers to 255 forgets the painting. */
extern "C" void engine_entity_scatter_fill(int s, int layer, int value) {
    if (!active_slot(s)) return;
    Entity& e = g.entities[s];
    value = std::clamp(value, 0, 255);
    if (layer == 3 || layer == 4) {
        forest_mask_ensure(e);
        int ch = layer == 4 ? 1 : 0;
        for (size_t i = 0; i < e.forestMask.size(); i += 2) e.forestMask[i + ch] = (uint8_t)value;
        bool all = true;
        for (uint8_t b : e.forestMask) if (b != 255) { all = false; break; }
        if (all) e.forestMask.clear();
        e.scatterRev = ++g_scatterRevSeq;
        return;
    }
    scatter_mask_ensure(e);
    for (size_t i = 0; i < e.scatterMask.size(); i += 2) {
        if (layer != 1) e.scatterMask[i] = (uint8_t)value;
        if (layer != 0) e.scatterMask[i + 1] = (uint8_t)value;
    }
    bool full = true;
    for (uint8_t b : e.scatterMask) if (b != 255) { full = false; break; }
    if (full) e.scatterMask.clear();
    e.scatterRev = ++g_scatterRevSeq;
}

/* Water settings: 0 clarity, 1 wave strength, 2 wave speed, 3 flow
   direction (degrees), 4 flow speed, 5..7 deep color, 8 visibility (m),
   9 caustics, 10 bend, 11 foam, 12 foam width, 13 wet shore (0/1),
   14 ocean (0/1), 15 wind direction (degrees), 16 wave size, 17 splashes,
   18 ripples, 19 clear water (0/1). */
static int* water_field(int s, int which) {
    if (!active_slot(s)) return nullptr;
    Entity& e = g.entities[s];
    switch (which) {
    case 0: return &e.waterClarity;
    case 1: return &e.waterWave;
    case 2: return &e.waterSpeed;
    case 3: return &e.waterFlowDir;
    case 4: return &e.waterFlow;
    case 5: return &e.waterDeepR;
    case 6: return &e.waterDeepG;
    case 7: return &e.waterDeepB;
    case 8: return &e.waterVis;
    case 9: return &e.waterCaustic;
    case 10: return &e.waterBend;
    case 11: return &e.waterFoam;
    case 12: return &e.waterFoamW;
    case 13: return &e.waterWet;
    case 14: return &e.waterOcean;
    case 15: return &e.waterWind;
    case 16: return &e.waterSize;
    case 17: return &e.waterSplash;
    case 18: return &e.waterRipple;
    case 19: return &e.waterClearOn;
    default: return nullptr;
    }
}
extern "C" int engine_entity_water(int s, int which) {
    int* f = water_field(s, which);
    return f ? *f : 0;
}
extern "C" void engine_entity_set_water(int s, int which, int v) {
    int* f = water_field(s, which);
    if (!f) return;
    if (which == 3 || which == 15) *f = ((v % 360) + 360) % 360;
    else if (which >= 5 && which <= 7) *f = std::clamp(v, 0, 255);
    else if (which == 8) *f = std::clamp(v, 1, 100);
    else if (which == 13 || which == 14 || which == 19) *f = v ? 1 : 0;
    else *f = std::clamp(v, 0, 100);
}
extern "C" int engine_entity_mat_rough(int s) {
    return active_slot(s) ? g.entities[s].matRough : 55;
}
extern "C" void engine_entity_set_mat_rough(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    g.entities[s].matRough = v;
}
extern "C" int engine_entity_mat_metal(int s) {
    return active_slot(s) ? g.entities[s].matMetal : 0;
}
extern "C" void engine_entity_set_mat_metal(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    g.entities[s].matMetal = v;
}
extern "C" int engine_entity_mat_bump(int s) {
    return active_slot(s) ? g.entities[s].matBump : 100;
}
extern "C" void engine_entity_set_mat_bump(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 0) v = 0;
    if (v > 200) v = 200;
    g.entities[s].matBump = v;
}
/* Built-in surfaces, by the names scripts and MCP use. */
static const char* const kSurfaceNames[] = {
    "none", "brick", "stone", "cobblestone", "concrete", "plaster", "wood",
    "tiles", "metal", "rusty_metal", "rock", "fabric", "gravel" };
extern "C" int engine_surface_count() { return kSurfaceCount; }
extern "C" const char* engine_surface_name(int id) {
    return (id >= 0 && id < kSurfaceCount) ? kSurfaceNames[id] : "";
}
/* The id of a surface name (case and spaces ignored), or -1. */
extern "C" int engine_surface_id(const char* name) {
    if (!name) return -1;
    std::string n;
    for (const char* c = name; *c; ++c) {
        char ch = (char)std::tolower((unsigned char)*c);
        n += (ch == ' ' || ch == '-') ? '_' : ch;
    }
    if (n.empty()) return 0;
    for (int i = 0; i < kSurfaceCount; ++i)
        if (n == kSurfaceNames[i]) return i;
    return -1;
}
/* Surface settings: 0 surface id, 1 depth, 2 wear, 3 tint. */
extern "C" int engine_entity_surface(int s, int which) {
    if (!active_slot(s)) return 0;
    const Entity& e = g.entities[s];
    switch (which) {
    case 0: return e.matSurface;
    case 1: return e.matDepth;
    case 2: return e.matWear;
    case 3: return e.matTint;
    default: return 0;
    }
}
extern "C" void engine_entity_set_surface(int s, int which, int v) {
    if (!active_slot(s)) return;
    Entity& e = g.entities[s];
    switch (which) {
    case 0: e.matSurface = std::clamp(v, 0, kSurfaceCount - 1); break;
    case 1: e.matDepth = std::clamp(v, 0, 100); break;
    case 2: e.matWear = std::clamp(v, 0, 100); break;
    case 3: e.matTint = std::clamp(v, 0, 100); break;
    default: break;
    }
}
extern "C" int engine_entity_mat_tile(int s) {
    return active_slot(s) ? g.entities[s].matTile : 4;
}
extern "C" void engine_entity_set_mat_tile(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 1) v = 1;
    if (v > 32) v = 32;
    g.entities[s].matTile = v;
}
extern "C" const char* engine_entity_sound(int s) {
    return active_slot(s) ? g.entities[s].sound.c_str() : "";
}
extern "C" void engine_entity_set_sound(int s, const char* v) {
    if (!active_slot(s) || !v) return;
    std::string clean;
    for (char c : std::string(v)) if (c != '|' && c != '\r' && c != '\n') clean.push_back(c);
    g.entities[s].sound = proj_relativise(clean);
}
extern "C" int engine_entity_sound_loop(int s) {
    return active_slot(s) && g.entities[s].soundLoop ? 1 : 0;
}
extern "C" void engine_entity_set_sound_loop(int s, int on) {
    if (active_slot(s)) g.entities[s].soundLoop = on ? 1 : 0;
}
extern "C" int engine_entity_sound_range(int s) {
    return active_slot(s) ? g.entities[s].soundRange : 800;
}
extern "C" void engine_entity_set_sound_range(int s, int px) {
    if (!active_slot(s)) return;
    if (px < 50) px = 50;
    if (px > 20000) px = 20000;
    g.entities[s].soundRange = px;
}
extern "C" int engine_entity_emit_rate(int s) { return active_slot(s) ? g.entities[s].emitRate : 20; }
extern "C" void engine_entity_set_emit_rate(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 0) v = 0;
    if (v > 200) v = 200;
    g.entities[s].emitRate = v;
}
extern "C" int engine_entity_emit_life(int s) { return active_slot(s) ? g.entities[s].emitLife : 900; }
extern "C" void engine_entity_set_emit_life(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 50) v = 50;
    if (v > 10000) v = 10000;
    g.entities[s].emitLife = v;
}
extern "C" int engine_entity_emit_speed(int s) { return active_slot(s) ? g.entities[s].emitSpeed : 80; }
extern "C" void engine_entity_set_emit_speed(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 0) v = 0;
    if (v > 2000) v = 2000;
    g.entities[s].emitSpeed = v;
}
extern "C" int engine_entity_emit_spread(int s) { return active_slot(s) ? g.entities[s].emitSpread : 40; }
extern "C" void engine_entity_set_emit_spread(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 0) v = 0;
    if (v > 180) v = 180;
    g.entities[s].emitSpread = v;
}
extern "C" int engine_entity_emit_size(int s) { return active_slot(s) ? g.entities[s].emitSize : 28; }
extern "C" void engine_entity_set_emit_size(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 2) v = 2;
    if (v > 256) v = 256;
    g.entities[s].emitSize = v;
}
extern "C" int engine_entity_emit_hd(int s) { return active_slot(s) && g.entities[s].emitHD ? 1 : 0; }
extern "C" void engine_entity_set_emit_hd(int s, int on) {
    if (active_slot(s)) g.entities[s].emitHD = on ? 1 : 0;
}
extern "C" int engine_entity_aa(int s) {
    if (!active_slot(s)) return -1;
    int v = g.entities[s].aa;
    if (v < 0) return -1;
    return v ? 1 : 0;
}
extern "C" void engine_entity_set_aa(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 0) g.entities[s].aa = -1;
    else g.entities[s].aa = v ? 1 : 0;
}
/* Absolute path of an entity's model (relative ones resolve like sprites). */
extern "C" const char* engine_entity_model_path(int s) {
    static std::string cached;
    cached.clear();
    if (active_slot(s) && !g.entities[s].model.empty()) cached = asset_resolve(g.entities[s].model);
    return cached.c_str();
}

struct FpsBody { float vy = 0.f; int grounded = 1; };
static std::unordered_map<int, FpsBody> g_fps;

/* Forward decls — bodies live in physics_jolt.inl (same anonymous namespace). */
namespace {
bool jolt_active();
void jolt_destroy_body(Entity& e);
void jolt_begin();
void jolt_end();
void jolt_step(float dt);
void jolt_apply_entity(Entity& e);
void jolt_set_gravity(float gx, float gy);
void jolt_apply_force(Entity& e, float fx, float fy, float fz);
void jolt_apply_impulse(Entity& e, float ix, float iy, float iz);
void jolt_set_velocity(Entity& e, float vx, float vy, float vz);
void jolt_get_velocity(const Entity& e, float& vx, float& vy, float& vz);
void jolt_set_body_type(Entity& e, int t);
void jolt_set_friction(Entity& e, float v);
void jolt_set_restitution(Entity& e, float v);
void jolt_set_gravity_scale(Entity& e, float v);
void jolt_set_fixed_rotation(Entity& e, int on);
void jolt_rebuild_body(int slot);
void jolt_set_softness(Entity& e);
static void cloth_put(Entity& e);
}

static void destroy_subtree(int s) {
    if (!active_slot(s)) return;
    for (int c = 0; c < (int)g.entities.size(); ++c) {
        if (active_slot(c) && g.entities[c].parentSlot == s)
            destroy_subtree(c);
    }
    Entity& e = g.entities[s];
    int gone = e.id;
    if (jolt_active() && e.joltBody != EYESCIRE_JOLT_INVALID_BODY) {
        jolt_destroy_body(e);
    } else if (e.body && g.physWorld) {
        g.physWorld->DestroyBody(e.body);
        e.body = nullptr;
    }
    if (e.spriteId != 0) { engine_image_free(e.spriteId); e.spriteId = 0; }
    engine_bp_values_forget(gone);
    g_fps.erase(gone);
    e = Entity{};
}

static int seed_font_px(const std::string& kind, int h) {
    if (h < 6) h = 6;
    if (kind == "label" || kind == "ui_label") {
        if (h > 512) h = 512;
        return h;
    }
    const char* widgets[] = {
        "button", "ui_button", "panel", "ui_panel",
        "checkbox", "ui_checkbox", "toggle", "ui_toggle",
        "slider", "ui_slider", "bar", "ui_bar",
        "field", "ui_field", "dropdown", "ui_dropdown", "tabs", "ui_tabs", nullptr
    };
    /* a slot's count and a radial menu's choices have their own sizes */
    if (kind == "slot" || kind == "ui_slot") return 14;
    if (kind == "radial" || kind == "ui_radial") return 18;
    for (int i = 0; widgets[i]; ++i) {
        if (kind == widgets[i]) {
            int px = h * 6 / 10;
            if (px < 6) px = 6;
            if (px > 512) px = 512;
            return px;
        }
    }
    return 0;
}

extern "C" int engine_entity_create(const char* kind, const char* name,
                                    int x, int y, int w, int h,
                                    int r, int g_, int b) {
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (!g.entities[s].active && !g.entities[s].parked) {
            Entity& e = g.entities[s];
            e = Entity{};
            e.active = true;
            e.id     = g.nextEntityId++;
            e.kind   = kind ? kind : "rect";
            e.name   = name ? name : "entity";
            e.x = x; e.y = y; e.w = (w < 4 ? 4 : w); e.h = (h < 4 ? 4 : h);
            e.r = r; e.g = g_; e.b = b;
            e.fontPx = seed_font_px(e.kind, e.h);
            if (e.kind == "terrain") {
                e.depth = e.w;
                e.terrSeed = 1 + (int)(e.id * 7919 % 99991);
                terr_generate(e);
            }
            if (e.kind == "cloth") {
                e.depth = 4;        /* a sheet */
                e.matTile = 1;      /* a picture covers it once, like a flag */
                e.matRough = 80;
            }
            return s;
        }
    }
    return -1;
}

/* A copy with everything the object has; what only a running game knows about
   it starts over. The main camera's copy is an ordinary object. */
extern "C" int engine_entity_duplicate(int src, int dx, int dy) {
    if (!active_slot(src)) return -1;
    const int s = engine_entity_create("rect", "", 0, 0, 4, 4, 0, 0, 0);
    if (s < 0) return -1;
    Entity& e = g.entities[s];
    const Entity fresh = e;
    e = g.entities[src];
    e.id = fresh.id;
    e.x += dx;
    e.y += dy;
    e.selected = false;
    e.isCamera = false;
    e.hierExpanded = true;
    e.spriteId = 0;
    if (!e.sprite.empty()) e.spriteId = engine_image_load(asset_resolve(e.sprite).c_str());
    e.glassBroken = false;
    e.glassDamage = 0.f;
    e.glassCracks.clear();
    if (e.kind == "terrain") terr_touch(e, true);
    e.scatterRev = ++g_scatterRevSeq;
    e.wPrev = fresh.wPrev;
    e.wWake = fresh.wWake;
    e.body = nullptr;
    e.physFX = e.physFY = e.physFZ = e.physJX = e.physJY = e.physJZ = 0.f;
    e.physLive = e.physKin = false;
    e.joltBody = fresh.joltBody;
    return s;
}

extern "C" void engine_entity_destroy(int s) {
    destroy_subtree(s);
}

extern "C" void engine_entity_clear_all() {
    engine_bp_values_clear();
    g_fps.clear();
    for (auto& e : g.entities) {
        if (e.active && e.spriteId != 0) engine_image_free(e.spriteId);
        e = Entity{};
    }
    g.nextEntityId = 1;
    g.selfSlot     = -1;
}

extern "C" int engine_entity_find_by_name(const char* name) {
    if (!name) return -1;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (g.entities[s].active && g.entities[s].name == name) return s;
    }
    return -1;
}

extern "C" int engine_entity_find_by_id(int id) {
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (g.entities[s].active && g.entities[s].id == id) return s;
    }
    return -1;
}

extern "C" int engine_entity_iter_next(int from) {
    if (from < 0) from = 0;
    for (int s = from; s < (int)g.entities.size(); ++s) {
        if (g.entities[s].active) return s;
    }
    return -1;
}

/* Next object in paint order, -1 to start: lower depth first, equal depths in
   creation order. A walk sorts once at its start. */
extern "C" int engine_entity_next_by_depth(int after) {
    static std::vector<std::pair<int, int>> order;   /* depth, slot */
    if (after < 0) {
        order.clear();
        for (int s = 0; s < (int)g.entities.size(); ++s)
            if (g.entities[s].active) order.emplace_back(g.entities[s].z, s);
        std::sort(order.begin(), order.end());
    }
    auto it = after < 0 || after >= (int)g.entities.size() ? order.begin()
            : std::upper_bound(order.begin(), order.end(), std::make_pair(g.entities[after].z, after));
    for (; it != order.end(); ++it)
        if (active_slot(it->second)) return it->second;
    return -1;
}

extern "C" int engine_entity_parent(int slot) {
    if (!active_slot(slot)) return -1;
    return g.entities[slot].parentSlot;
}

static bool entity_would_cycle(int slot, int new_parent) {
    if (new_parent < 0) return false;
    if (slot == new_parent) return true;
    int cur = new_parent;
    while (cur >= 0 && active_slot(cur)) {
        if (cur == slot) return true;
        cur = g.entities[cur].parentSlot;
    }
    return false;
}

extern "C" int engine_entity_set_parent(int slot, int parent_slot) {
    if (!active_slot(slot)) return 0;
    if (parent_slot >= 0 && !active_slot(parent_slot)) return 0;
    if (entity_would_cycle(slot, parent_slot)) return 0;
    g.entities[slot].parentSlot = parent_slot;
    return 1;
}

extern "C" int engine_entity_child_count(int slot) {
    if (!active_slot(slot)) return 0;
    int n = 0;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (active_slot(s) && g.entities[s].parentSlot == slot) ++n;
    }
    return n;
}

extern "C" int engine_entity_child(int slot, int index) {
    if (!active_slot(slot) || index < 0) return -1;
    int n = 0;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (active_slot(s) && g.entities[s].parentSlot == slot) {
            if (n == index) return s;
            ++n;
        }
    }
    return -1;
}

/* Flattened depth-first hierarchy for the editor panel. Rebuilt on demand
 * each call (cheap at our entity cap). */
static std::vector<int> g_hierSlots;
static std::vector<int> g_hierDepths;

static std::vector<int> g_hierKid, g_hierNext;   /* first child and next sibling, by slot */

static void hier_visit(int slot, int depth) {
    g_hierSlots.push_back(slot);
    g_hierDepths.push_back(depth);
    if (!g.entities[slot].hierExpanded) return;
    for (int c = g_hierKid[slot]; c >= 0; c = g_hierNext[c]) hier_visit(c, depth + 1);
}

/* One pass over the objects: the panel asks for this on every row it draws. */
static void hier_rebuild() {
    g_hierSlots.clear();
    g_hierDepths.clear();
    const int n = (int)g.entities.size();
    g_hierKid.assign(n, -1);
    g_hierNext.assign(n, -1);
    int root = -1;
    for (int s = n - 1; s >= 0; --s) {   /* from the back, so each list ends up in slot order */
        if (!active_slot(s)) continue;
        int p = g.entities[s].parentSlot;
        int& head = p < 0 || !active_slot(p) ? root : g_hierKid[p];
        g_hierNext[s] = head;
        head = s;
    }
    for (int s = root; s >= 0; s = g_hierNext[s]) hier_visit(s, 0);
}

extern "C" int engine_entity_hier_count() {
    hier_rebuild();
    return (int)g_hierSlots.size();
}

extern "C" int engine_entity_hier_slot(int row) {
    hier_rebuild();
    if (row < 0 || row >= (int)g_hierSlots.size()) return -1;
    return g_hierSlots[row];
}

extern "C" int engine_entity_hier_depth(int row) {
    hier_rebuild();
    if (row < 0 || row >= (int)g_hierDepths.size()) return 0;
    return g_hierDepths[row];
}

extern "C" int engine_entity_hier_expanded(int slot) {
    if (!active_slot(slot)) return 1;
    return g.entities[slot].hierExpanded ? 1 : 0;
}

extern "C" void engine_entity_set_hier_expanded(int slot, int expanded) {
    if (!active_slot(slot)) return;
    g.entities[slot].hierExpanded = (expanded != 0);
}

extern "C" int engine_entity_toggle_hier_expanded(int slot) {
    if (!active_slot(slot)) return 1;
    g.entities[slot].hierExpanded = !g.entities[slot].hierExpanded;
    return g.entities[slot].hierExpanded ? 1 : 0;
}

extern "C" void engine_entity_hier_collapse_all() {
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (!active_slot(s)) continue;
        if (engine_entity_child_count(s) > 0)
            g.entities[s].hierExpanded = false;
    }
}

extern "C" void engine_entity_hier_expand_all() {
    for (auto& e : g.entities) {
        if (e.active) e.hierExpanded = true;
    }
}

/* ============================================================ */
/*  Scripting context                                           */
/* ============================================================ */

extern "C" int  engine_self() { return g.selfSlot; }
extern "C" void engine_set_self(int s) { g.selfSlot = s; }

/* ============================================================ */
/*  Spatial helpers                                             */
/* ============================================================ */

static int solid_depth(const Entity& e) {
    if (e.depth > 0) return e.depth;
    if (e.kind == "cube" || e.kind == "cylinder" || e.kind == "terrain") return e.w > 0 ? e.w : 1;
    if (e.kind == "sphere" || e.kind == "capsule") return e.w < e.h ? e.w : e.h;
    if (e.kind == "model") return e.w > e.h ? e.w : e.h;
    return 0;
}

extern "C" int engine_aabb_overlap(int a, int b) {
    if (!active_slot(a) || !active_slot(b)) return 0;
    const Entity& A = g.entities[a];
    const Entity& B = g.entities[b];
    if (A.x + A.w <= B.x) return 0;
    if (B.x + B.w <= A.x) return 0;
    if (A.y + A.h <= B.y) return 0;
    if (B.y + B.h <= A.y) return 0;
    int da = solid_depth(A), db = solid_depth(B);
    if (da > 0 && db > 0) {
        if (A.z + da <= B.z) return 0;
        if (B.z + db <= A.z) return 0;
    }
    return 1;
}

extern "C" int engine_first_overlap(int slot, const char* prefix) {
    if (!active_slot(slot)) return -1;
    std::string p = prefix ? prefix : "";
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (s == slot) continue;
        if (!g.entities[s].active) continue;
        if (p.empty() ? g.entities[s].kind == "trigger_zone" : g.entities[s].name.compare(0, p.size(), p) != 0) continue;
        if (engine_aabb_overlap(slot, s)) return s;
    }
    return -1;
}

static bool fps_blocks(const Entity& e) {
    if (e.active && e.kind == "terrain") return true;   /* always solid ground */
    if (!e.active || !e.hasBody || e.bodyType != 0) return false;
    if (e.kind == "camera" || e.kind == "label") return false;
    if (e.kind.compare(0, 5, "light") == 0) return false;
    if (e.kind.compare(0, 2, "ui") == 0) return false;
    return true;
}

static int fps_rot(const Entity& e) {
    int rot = e.rotDeg % 360;
    if (rot < 0) rot += 360;
    if (rot > 180) rot -= 360;
    return rot;
}

static bool fps_surface(const Entity& e, float px, float pz, float& surf) {
    if (e.kind == "terrain") return terr_ok(e) && terr_surface_y(e, px, pz, surf);
    int depth = solid_depth(e);
    if (depth <= 0) return false;
    if (pz < (float)e.z || pz > (float)e.z + depth) return false;
    int rot = fps_rot(e);
    if (rot > -8 && rot < 8) {
        if (px < (float)e.x || px > (float)e.x + e.w) return false;
        surf = (float)e.y;
        return true;
    }
    if (rot > 68 || rot < -68) return false;
    float th = (float)rot * 0.0174532925f;
    float c = std::cos(th), s = std::sin(th);
    if (std::fabs(c) < 0.25f) return false;
    float cx = e.x + e.w * 0.5f;
    float cy = e.y + e.h * 0.5f;
    float hs = e.h * 0.5f;
    float lx = (px - cx - hs * s) / c;
    if (lx < -e.w * 0.5f - 4.f || lx > e.w * 0.5f + 4.f) return false;
    surf = cy + lx * s - hs * c;
    return true;
}

static void fps_push(int self, float& cx, float& cz, float R, float head, float feet) {
    const float step = 42.f;
    for (int pass = 0; pass < 4; ++pass) {
        for (int s = 0; s < (int)g.entities.size(); ++s) {
            if (s == self) continue;
            const Entity& o = g.entities[s];
            if (!fps_blocks(o) || o.kind == "terrain") continue;
            int rot = fps_rot(o);
            if (rot <= -8 || rot >= 8) continue;
            float top = (float)o.y;
            float bot = top + o.h;
            if (feet <= top + 1.f) continue;
            if (head >= bot) continue;
            if (feet - top <= step) continue;
            int depth = solid_depth(o);
            if (depth <= 0) continue;
            float sx = (float)o.x, sz = (float)o.z;
            float sw = (float)o.w, sd = (float)depth;
            float qx = cx < sx ? sx : (cx > sx + sw ? sx + sw : cx);
            float qz = cz < sz ? sz : (cz > sz + sd ? sz + sd : cz);
            float dx = cx - qx, dz = cz - qz;
            float d2 = dx * dx + dz * dz;
            if (d2 >= R * R) continue;
            if (d2 < 0.01f) {
                float penL = cx - sx, penR = sx + sw - cx;
                float penB = cz - sz, penF = sz + sd - cz;
                float best = penL;
                int axis = 0;
                if (penR < best) { best = penR; axis = 1; }
                if (penB < best) { best = penB; axis = 2; }
                if (penF < best) { best = penF; axis = 3; }
                if (axis == 0) cx = sx - R;
                else if (axis == 1) cx = sx + sw + R;
                else if (axis == 2) cz = sz - R;
                else cz = sz + sd + R;
            } else {
                float d = std::sqrt(d2);
                float push = (R - d) / d;
                cx += dx * push;
                cz += dz * push;
            }
        }
    }
}

extern "C" int engine_fps_move(int slot, float yaw_deg, float forward, float strafe,
                              int jump, float speed, float jump_speed) {
    if (!active_slot(slot)) return 0;
    Entity& e = g.entities[slot];
    if (e.w < 4) e.w = 4;
    if (e.h < 4) e.h = 4;
    if (e.depth < 4) e.depth = e.w;
    FpsBody& st = g_fps[e.id];
    float dt = (float)g.dtSeconds;
    if (dt < 0.001f) dt = 0.016f;
    if (dt > 0.05f) dt = 0.05f;
    if (forward > 1.f) forward = 1.f;
    if (forward < -1.f) forward = -1.f;
    if (strafe > 1.f) strafe = 1.f;
    if (strafe < -1.f) strafe = -1.f;
    float mag = std::sqrt(forward * forward + strafe * strafe);
    if (mag > 1.f) { forward /= mag; strafe /= mag; }
    float yr = yaw_deg * 0.0174532925f;
    float cyaw = std::cos(yr), syaw = std::sin(yr);
    float dx = (cyaw * forward + syaw * strafe) * speed * dt;
    float dz = (syaw * forward - cyaw * strafe) * speed * dt;

    bool jumping = st.grounded && jump;
    if (jumping) st.vy = -std::fabs(jump_speed);
    else if (!st.grounded) st.vy += 2600.f * dt;
    if (st.vy > 2400.f) st.vy = 2400.f;
    float dy = st.vy * dt;

    float R = std::min(e.w, e.depth) * 0.42f;
    if (R < 10.f) R = 10.f;
    float cx = e.x + e.w * 0.5f + dx;
    float cz = e.z + e.depth * 0.5f + dz;
    fps_push(slot, cx, cz, R, (float)e.y, (float)e.y + e.h);
    e.x = (int)std::lround(cx - e.w * 0.5f);
    e.z = (int)std::lround(cz - e.depth * 0.5f);

    float head0 = (float)e.y;
    float feet0 = head0 + e.h;
    float head1 = head0 + dy;
    for (int s = 0; s < (int)g.entities.size() && dy < -0.5f; ++s) {
        if (s == slot) continue;
        const Entity& o = g.entities[s];
        if (!fps_blocks(o) || o.kind == "terrain") continue;
        int depth = solid_depth(o);
        if (depth <= 0) continue;
        if (cx < o.x || cx > o.x + o.w) continue;
        if (cz < o.z || cz > o.z + depth) continue;
        float bot = (float)o.y + o.h;
        if (head0 >= bot && head1 < bot && feet0 > (float)o.y) {
            head1 = bot;
            dy = head1 - head0;
            st.vy = 0.f;
        }
    }
    float feet1 = head1 + e.h;
    if (dy < -0.5f) {
        e.y = (int)std::lround(head1);
        st.grounded = 0;
        return 0;
    }
    const float step = 42.f;
    float lo = feet0 - step;
    float hi = std::max(feet0, feet1) + 6.f;
    bool any = false;
    float best = 0.f;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (s == slot) continue;
        const Entity& o = g.entities[s];
        if (!fps_blocks(o)) continue;
        float surf = 0.f;
        if (!fps_surface(o, cx, cz, surf)) continue;
        /* never sink into a terrain: climb back onto it from below too */
        if (surf < (o.kind == "terrain" ? head0 - e.h : lo) || surf > hi) continue;
        if (!any || surf < best) { best = surf; any = true; }
    }
    if (any) {
        e.y = (int)std::lround(best - e.h);
        st.vy = 0.f;
        st.grounded = 1;
        return 1;
    }
    e.y = (int)std::lround(head1);
    st.grounded = 0;
    return 0;
}

/* ============================================================ */
/*  Text editor buffer                                          */
/* ============================================================ */

#include "text_edit.inl"

/* ============================================================ */
/*  Selection                                                   */
/* ============================================================ */

extern "C" int engine_entity_selected(int slot) {
    return active_slot(slot) && g.entities[slot].selected ? 1 : 0;
}
extern "C" void engine_entity_set_selected(int slot, int v) {
    if (active_slot(slot)) g.entities[slot].selected = (v != 0);
}
extern "C" void engine_clear_selection() {
    for (auto& e : g.entities) e.selected = false;
}
extern "C" int engine_selection_count() {
    int n = 0;
    for (auto& e : g.entities) if (e.active && e.selected) ++n;
    return n;
}
extern "C" int engine_selection_first() {
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (g.entities[s].active && g.entities[s].selected) return s;
    }
    return -1;
}
extern "C" int engine_selection_iter_next(int from) {
    if (from < 0) from = 0;
    for (int s = from; s < (int)g.entities.size(); ++s) {
        if (g.entities[s].active && g.entities[s].selected) return s;
    }
    return -1;
}

/* ============================================================ */
/*  Undo / redo                                                 */
/* ============================================================ */

namespace {

constexpr int kUndoCap = 256;

/* A copy of an object as it stands, not as its keyframes hold it just now. */
void pose_off(Entity& e) {
    if (!e.poseOn) return;
    e.x = e.poseX; e.y = e.poseY; e.w = e.poseW; e.h = e.poseH;
    e.rotDeg = e.poseRot; e.a = e.poseA;
    e.z = e.poseZ; e.depth = e.poseD; e.rotX = e.poseRX; e.rotY = e.poseRY;
    e.poseOn = 0;
}

UndoEntry make_snap(int slot) {
    UndoEntry e{};
    e.slot = slot;
    e.group = g.undoGroup;
    if (active_slot(slot)) { e.snap = g.entities[slot]; pose_off(e.snap); }
    return e;
}

/* How many entries at the top of the stack belong to the latest step. */
int undo_step_count(const std::vector<UndoEntry>& stack) {
    if (stack.empty()) return 0;
    int group = stack.back().group;
    if (group == 0) return 1;
    int n = 0;
    for (int i = (int)stack.size() - 1; i >= 0; --i) {
        if (stack[i].group != group) break;
        ++n;
    }
    return n;
}

void undo_push_back(std::vector<UndoEntry>& stack, UndoEntry e) {
    stack.push_back(std::move(e));
    if ((int)stack.size() > kUndoCap) stack.erase(stack.begin());
}

void apply_snap_inplace(int slot, const Entity& snap) {
    if (slot < 0 || slot >= (int)g.entities.size()) return;
    Entity& e = g.entities[slot];
    if (e.spriteId != 0) { engine_image_free(e.spriteId); e.spriteId = 0; }
    e = snap;
    if (!e.sprite.empty()) {
        std::string p = asset_resolve(e.sprite);
        e.spriteId = engine_image_load(p.c_str());
    } else {
        e.spriteId = 0;
    }
}

} // namespace

extern "C" void engine_undo_begin_group() {
    if (g.undoGroup != 0) return;
    g.undoGroup = g.undoGroupGen++;
    if (g.undoGroup == 0) g.undoGroup = g.undoGroupGen++;
}
extern "C" void engine_undo_end_group() {
    g.undoGroup = 0;
}

extern "C" void engine_undo_save_modify(int slot) {
    if (!active_slot(slot)) return;
    UndoEntry e = make_snap(slot);
    e.op = 0;
    undo_push_back(g.undoStack, std::move(e));
    g.redoStack.clear();
}

extern "C" void engine_undo_save_create(int slot) {
    if (!active_slot(slot)) return;
    UndoEntry e = make_snap(slot);
    e.op = 1;
    undo_push_back(g.undoStack, std::move(e));
    g.redoStack.clear();
}

extern "C" void engine_undo_save_delete(int slot) {
    if (!active_slot(slot)) return;
    UndoEntry e = make_snap(slot);
    e.op = 2;
    undo_push_back(g.undoStack, std::move(e));
    g.redoStack.clear();
}

extern "C" int engine_undo() {
    int n = undo_step_count(g.undoStack);
    if (n <= 0) return 0;
    for (int i = 0; i < n; ++i) {
        UndoEntry top = std::move(g.undoStack.back());
        g.undoStack.pop_back();
        UndoEntry redo = top;
        if (top.op == 0) {            /* modify: swap snapshot */
            if (active_slot(top.slot)) { redo.snap = g.entities[top.slot]; pose_off(redo.snap); }
            apply_snap_inplace(top.slot, top.snap);
        } else if (top.op == 1) {     /* create: undo destroys, snapshot already captured */
            if (active_slot(top.slot)) { redo.snap = g.entities[top.slot]; pose_off(redo.snap); }
            engine_entity_destroy(top.slot);
        } else if (top.op == 2) {     /* delete: undo restores */
            apply_snap_inplace(top.slot, top.snap);
        } else if (top.op == 3) {     /* scene settings: swap */
            redo.settings = scene_settings_text();
            scene_settings_apply(top.settings);
            g_settingsBase = scene_settings_text();
            g_settingsBaseOk = true;
        }
        g.redoStack.push_back(std::move(redo));
        if ((int)g.redoStack.size() > kUndoCap) g.redoStack.erase(g.redoStack.begin());
    }
    return 1;
}

extern "C" int engine_redo() {
    int n = undo_step_count(g.redoStack);
    if (n <= 0) return 0;
    for (int i = 0; i < n; ++i) {
        UndoEntry top = std::move(g.redoStack.back());
        g.redoStack.pop_back();
        UndoEntry undo = top;
        if (top.op == 0) {
            if (active_slot(top.slot)) { undo.snap = g.entities[top.slot]; pose_off(undo.snap); }
            apply_snap_inplace(top.slot, top.snap);
        } else if (top.op == 1) {     /* redoing create: restore snapshot */
            apply_snap_inplace(top.slot, top.snap);
        } else if (top.op == 2) {     /* redoing delete: destroy */
            if (active_slot(top.slot)) { undo.snap = g.entities[top.slot]; pose_off(undo.snap); }
            engine_entity_destroy(top.slot);
        } else if (top.op == 3) {
            undo.settings = scene_settings_text();
            scene_settings_apply(top.settings);
            g_settingsBase = scene_settings_text();
            g_settingsBaseOk = true;
        }
        g.undoStack.push_back(std::move(undo));
        if ((int)g.undoStack.size() > kUndoCap) g.undoStack.erase(g.undoStack.begin());
    }
    return 1;
}

extern "C" void engine_undo_clear() {
    g.undoStack.clear();
    g.redoStack.clear();
    g.undoGroup = 0;
    g_settingsBaseOk = false;
}

/* The editor calls this every frame while editing. When the scene settings
   have changed since the last look and the user has let go (no mouse button
   held, no text field open), the old settings become one undo step, so a
   whole slider drag undoes at once. */
extern "C" void engine_undo_settings_poll(int idle) {
    if (!g_settingsBaseOk) {
        g_settingsBase = scene_settings_text();
        g_settingsBaseOk = true;
        return;
    }
    if (!idle) return;
    std::string now = scene_settings_text();
    if (now == g_settingsBase) return;
    UndoEntry e{};
    e.op = 3;
    e.slot = -1;
    e.group = g.undoGroup;
    e.settings = g_settingsBase;
    undo_push_back(g.undoStack, std::move(e));
    g.redoStack.clear();
    g_settingsBase = now;
}
extern "C" void engine_undo_trim(int keep) {
    if (keep < 0) keep = 0;
    if ((int)g.undoStack.size() > keep) g.undoStack.resize((size_t)keep);
    g.redoStack.clear();
    g.undoGroup = 0;
}
extern "C" int engine_undo_depth() { return (int)g.undoStack.size(); }
extern "C" int engine_redo_depth() { return (int)g.redoStack.size(); }

extern "C" int engine_hit_at(int x, int y) {
    for (int s = (int)g.entities.size() - 1; s >= 0; --s) {
        const Entity& e = g.entities[s];
        if (!e.active) continue;
        if (x < e.x || y < e.y) continue;
        if (x >= e.x + e.w || y >= e.y + e.h) continue;
        return s;
    }
    return -1;
}

/* ============================================================ */
/*  Console / log                                               */
/* ============================================================ */

extern "C" void engine_log(const char* msg) {
    if (msg) log_push(msg);
}
extern "C" void engine_alert(const char* title, const char* msg) {
    const char* t = title ? title : "Eyescire";
    const char* m = msg ? msg : "";
    log_push(std::string("[alert] ") + t + ": " + m);
#ifdef _WIN32
    MessageBoxA(nullptr, m, t, MB_OK | MB_ICONERROR);
#else
    std::fprintf(stderr, "[%s] %s\n", t, m);
#endif
}
extern "C" int engine_log_count() { return (int)g.log.size(); }
extern "C" const char* engine_log_get(int i) {
    if (i < 0 || i >= (int)g.log.size()) return "";
    return g.log[i].c_str();
}
extern "C" void engine_log_clear() { g.log.clear(); }

/* ============================================================ */
/*  Scene serialization                                         */
/* ============================================================ */

namespace {

std::vector<std::string> split_pipe(const std::string& s) {
    std::vector<std::string> out;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == '|') {
            out.push_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    return out;
}

/* Scene v9+ / Prefab v2+ lossless escaping for '|', '\', '\n', '\r' so string
   fields containing pipes (e.g. HUD labels "WASD | Space | R") never corrupt
   columns on reload. Older files (v<=8 / prefab v1) still use raw split_pipe. */
std::string pipe_esc(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (char c : s) {
        if      (c == '\\') o += "\\\\";
        else if (c == '|')  o += "\\|";
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else                o.push_back(c);
    }
    return o;
}

std::vector<std::string> split_pipe_escaped(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            if      (n == '|')  cur.push_back('|');
            else if (n == '\\') cur.push_back('\\');
            else if (n == 'n')  cur.push_back('\n');
            else if (n == 'r')  cur.push_back('\r');
            else { cur.push_back('\\'); cur.push_back(n); }
        } else if (c == '|') {
            out.push_back(std::move(cur));
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    out.push_back(std::move(cur));
    return out;
}

} // namespace

/* ============================================================ */
/*  Physics (Box2D)                                             */
/* ============================================================ */

namespace {

constexpr float kDeg2Rad = 3.14159265358979323846f / 180.0f;
constexpr float kRad2Deg = 180.0f / 3.14159265358979323846f;

b2BodyType box2d_type(int t) {
    if (t == 0) return b2_staticBody;
    if (t == 2) return b2_kinematicBody;
    return b2_dynamicBody;
}

struct HitPiece {
    float cx, cy, hw, hh;                 /* screen px from the entity center, for physics */
    float x0, y0, z0, x1, y1, z1;         /* model space, same fit as the drawn mesh */
};

struct HitCache {
    int id = -1;
    int acc = 0;
    int w = 0;
    int h = 0;
    std::string model;
    std::vector<HitPiece> pieces;
    bool solid3d = false;    /* a still thing in a 3D scene: its real triangles */
    std::vector<float> skin; /* 9 floats per triangle, model space, the cover */
};
std::unordered_map<int, HitCache> g_hitCache;

int hitbox_cells(int acc) {
    if (acc <= 1) return 4;
    if (acc == 2) return 6;
    if (acc == 3) return 8;
    if (acc == 4) return 12;
    return 16;
}

} // namespace
namespace r3d {   /* host/fbx_model.inl, render3d.inl */
bool fbx_shape(const std::string& path, std::vector<float>& xyz, std::vector<int>& tris);   /* .fbx, .glb, .gltf */
void fbx_bring_pictures(const std::string& src, const std::string& dst);
std::vector<std::string> fbx_pictures(const std::string& path);
void gltf_bring_parts(const std::string& src, const std::string& dst);
std::vector<std::string> gltf_files(const std::string& path);
}
namespace {

bool has_ext_fbx(const std::string& path) {
    if (path.size() < 5) return false;
    std::string e = path.substr(path.size() - 4);
    for (char& c : e) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return e == ".fbx";
}

bool has_ext_gltf(const std::string& path) {
    std::string e = fs::path(path).extension().string();
    for (char& c : e) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return e == ".glb" || e == ".gltf";
}

/* Vertices in the same centered unit space the 3D view uses for a model. */
bool model_local(const Entity& e, std::vector<float>& xyz, std::vector<int>& tris) {
    if (e.model.empty()) return false;
    if (has_ext_fbx(e.model) || has_ext_gltf(e.model)) return r3d::fbx_shape(asset_resolve(e.model), xyz, tris);
    auto bytes = content_read_bytes(asset_resolve(e.model));
    if (bytes.empty()) return false;
    std::istringstream f(std::string(bytes.begin(), bytes.end()));
    std::vector<float> raw;
    std::string line;
    while (std::getline(f, line)) {
        if (line.size() > 2 && line[0] == 'v' && line[1] == ' ') {
            float x = 0, y = 0, z = 0;
            if (sscanf(line.c_str() + 2, "%f %f %f", &x, &y, &z) == 3) {
                raw.push_back(x); raw.push_back(y); raw.push_back(z);
            }
        } else if (line.size() > 2 && line[0] == 'f' && line[1] == ' ') {
            std::istringstream ss(line.substr(2));
            std::string tok;
            std::vector<int> face;
            int nraw = (int)raw.size() / 3;
            while (ss >> tok) {
                int idx = std::atoi(tok.c_str());
                if (idx < 0) idx = nraw + idx; else idx -= 1;
                if (idx >= 0) face.push_back(idx);
            }
            for (size_t k = 1; k + 1 < face.size(); ++k) {
                tris.push_back(face[0]);
                tris.push_back((int)face[k]);
                tris.push_back((int)face[k + 1]);
            }
        }
    }
    if (raw.size() < 9 || tris.empty()) return false;
    float minx = raw[0], miny = raw[1], minz = raw[2];
    float maxx = minx, maxy = miny, maxz = minz;
    for (size_t i = 0; i + 2 < raw.size(); i += 3) {
        minx = std::min(minx, raw[i]); maxx = std::max(maxx, raw[i]);
        miny = std::min(miny, raw[i + 1]); maxy = std::max(maxy, raw[i + 1]);
        minz = std::min(minz, raw[i + 2]); maxz = std::max(maxz, raw[i + 2]);
    }
    float ext = std::max(maxx - minx, std::max(maxy - miny, maxz - minz));
    if (ext <= 0.f) ext = 1.f;
    float midx = (minx + maxx) * 0.5f;
    float midy = (miny + maxy) * 0.5f;
    float midz = (minz + maxz) * 0.5f;
    xyz.resize(raw.size());
    for (size_t i = 0; i + 2 < raw.size(); i += 3) {
        xyz[i]     = (raw[i]     - midx) / ext;
        xyz[i + 1] = (raw[i + 1] - midy) / ext;
        xyz[i + 2] = (raw[i + 2] - midz) / ext;
    }
    return true;
}

const HitCache& hitbox_cache(const Entity& e) {
    static const HitCache none;
    if (e.hitbox <= 0 || e.kind != "model") return none;
    const bool solid3d = g.render3d && e.bodyType == 0;
    auto found = g_hitCache.find(e.id);
    if (found != g_hitCache.end()) {
        const HitCache& c = found->second;
        if (c.id == e.id && c.acc == e.hitbox && c.w == e.w && c.h == e.h && c.model == e.model
            && c.solid3d == solid3d)
            return c;
    }
    HitCache built;
    built.id = e.id;
    built.acc = e.hitbox;
    built.w = e.w;
    built.h = e.h;
    built.model = e.model;
    built.solid3d = solid3d;
    std::vector<float> xyz;
    std::vector<int> tris;
    if (model_local(e, xyz, tris)) {
        int n = hitbox_cells(e.hitbox);
        float size = (float)std::max(e.w, e.h);
        if (size < 4.f) size = 4.f;
        float bminx = 1e9f, bminy = 1e9f, bminz = 1e9f;
        float bmaxx = -1e9f, bmaxy = -1e9f, bmaxz = -1e9f;
        for (size_t vi = 0; vi + 2 < xyz.size(); vi += 3) {
            bminx = std::min(bminx, xyz[vi]); bmaxx = std::max(bmaxx, xyz[vi]);
            bminy = std::min(bminy, xyz[vi + 1]); bmaxy = std::max(bmaxy, xyz[vi + 1]);
            bminz = std::min(bminz, xyz[vi + 2]); bmaxz = std::max(bmaxz, xyz[vi + 2]);
        }
        /* Skin thickness follows the thin axis. A long hall stays a shell:
           the floor and walls are solid, and the air between them is not. */
        /* A hall is long into the screen. Flattening it stacks the whole
           length into one slab and the player is pushed out through the floor.
           Those meshes are solved in 3D from the real triangles. */
        bool walk3d = solid3d || (bmaxz - bminz) > (bmaxy - bminy) * 1.25f;
        float cross = std::min(bmaxx - bminx, std::min(bmaxy - bminy, bmaxz - bminz)) * size;
        if (cross < 8.f) cross = 8.f;
        float thick = cross / (float)n;
        if (thick < 6.f) thick = 6.f;
        if (thick > cross * 0.3f) thick = cross * 0.3f;
        struct Span { float a, b; };
        struct Band { std::vector<Span> spans; double acc = 0; int count = 0; };
        std::unordered_map<int, Band> floors, walls;
        auto add_span = [&](Band& band, float a, float b, float center) {
            if (b < a) std::swap(a, b);
            if (b - a < 0.5f) return;
            band.spans.push_back(Span{a, b});
            band.acc += center;
            band.count += 1;
        };
        auto y_on_slice = [&](float lo, float hi, float ax, float ay, float bx, float by,
                              float cx, float cy, float& ylo, float& yhi) {
            ylo = 1e9f;
            yhi = -1e9f;
            auto edge = [&](float xA, float yA, float xB, float yB) {
                if (xA > xB) { std::swap(xA, xB); std::swap(yA, yB); }
                float a = std::max(lo, xA);
                float b = std::min(hi, xB);
                if (b < a - 0.01f) return;
                float denom = xB - xA;
                float t0 = std::fabs(denom) < 1e-6f ? 0.f : (a - xA) / denom;
                float t1 = std::fabs(denom) < 1e-6f ? 1.f : (b - xA) / denom;
                float ya = yA + (yB - yA) * t0;
                float yb = yA + (yB - yA) * t1;
                ylo = std::min(ylo, std::min(ya, yb));
                yhi = std::max(yhi, std::max(ya, yb));
            };
            edge(ax, ay, bx, by);
            edge(bx, by, cx, cy);
            edge(cx, cy, ax, ay);
            return yhi >= ylo;
        };
        for (size_t t = 0; t + 2 < tris.size(); t += 3) {
            int ia = tris[t], ib = tris[t + 1], ic = tris[t + 2];
            if (ia < 0 || ib < 0 || ic < 0) continue;
            if ((ia + 1) * 3 > (int)xyz.size() || (ib + 1) * 3 > (int)xyz.size() || (ic + 1) * 3 > (int)xyz.size()) continue;
            float ax = xyz[ia * 3], ay = xyz[ia * 3 + 1], az = xyz[ia * 3 + 2];
            float bx = xyz[ib * 3], by = xyz[ib * 3 + 1], bz = xyz[ib * 3 + 2];
            float cx = xyz[ic * 3], cy = xyz[ic * 3 + 1], cz = xyz[ic * 3 + 2];
            float ex = (by - ay) * (cz - az) - (bz - az) * (cy - ay);
            float ey = (bz - az) * (cx - ax) - (bx - ax) * (cz - az);
            float ez = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
            float el2 = ex * ex + ey * ey + ez * ez;
            if (el2 < 1e-12f) continue;
            if (walk3d) {
                built.skin.push_back(ax * size); built.skin.push_back(-ay * size); built.skin.push_back(-az * size);
                built.skin.push_back(bx * size); built.skin.push_back(-by * size); built.skin.push_back(-bz * size);
                built.skin.push_back(cx * size); built.skin.push_back(-cy * size); built.skin.push_back(-cz * size);
                continue;
            }
            bool yFace = std::fabs(ey) >= std::fabs(ex) && std::fabs(ey) >= std::fabs(ez);
            bool xFace = !yFace && std::fabs(ex) >= std::fabs(ez);
            /* A face looking down the hall flattens across the whole opening. */
            if (!yFace && !xFace) continue;
            /* model +Y is up; the physics plane's +Y is down the screen */
            float sax = ax * size, say = -ay * size;
            float sbx = bx * size, sby = -by * size;
            float scx = cx * size, scy = -cy * size;
            if (yFace) {
                float x0 = std::min(sax, std::min(sbx, scx));
                float x1 = std::max(sax, std::max(sbx, scx));
                float y0 = std::min(say, std::min(sby, scy));
                float y1 = std::max(say, std::max(sby, scy));
                int slices = 1;
                if (y1 - y0 > thick * 1.5f) {
                    slices = (int)std::ceil((x1 - x0) / std::max(thick, 1.f));
                    if (slices < 1) slices = 1;
                    if (slices > n * 2) slices = n * 2;
                }
                float nudge = (ey > 0.f ? 1.f : -1.f) * thick * 0.5f;
                for (int s = 0; s < slices; ++s) {
                    float xa = x0 + (x1 - x0) * ((float)s / (float)slices);
                    float xb = x0 + (x1 - x0) * ((float)(s + 1) / (float)slices);
                    float ylo = 0.f, yhi = 0.f;
                    if (!y_on_slice(xa, xb, sax, say, sbx, sby, scx, scy, ylo, yhi)) continue;
                    float surf = (ylo + yhi) * 0.5f;
                    float center = surf + nudge;
                    int key = (int)std::lround(center / thick);
                    add_span(floors[key], xa, xb, center);
                }
            } else {
                float y0 = std::min(say, std::min(sby, scy));
                float y1 = std::max(say, std::max(sby, scy));
                float x0 = std::min(sax, std::min(sbx, scx));
                float x1 = std::max(sax, std::max(sbx, scx));
                int slices = 1;
                if (x1 - x0 > thick * 1.5f) {
                    slices = (int)std::ceil((y1 - y0) / std::max(thick, 1.f));
                    if (slices < 1) slices = 1;
                    if (slices > n * 2) slices = n * 2;
                }
                float nudge = (ex > 0.f ? -1.f : 1.f) * thick * 0.5f;
                for (int s = 0; s < slices; ++s) {
                    float ya = y0 + (y1 - y0) * ((float)s / (float)slices);
                    float yb = y0 + (y1 - y0) * ((float)(s + 1) / (float)slices);
                    float xlo = 0.f, xhi = 0.f;
                    if (!y_on_slice(ya, yb, say, sax, sby, sbx, scy, scx, xlo, xhi)) continue;
                    float surf = (xlo + xhi) * 0.5f;
                    float center = surf + nudge;
                    int key = (int)std::lround(center / thick);
                    add_span(walls[key], ya, yb, center);
                }
            }
        }
        auto flush = [&](std::unordered_map<int, Band>& bands, bool horizontal) {
            for (auto& kv : bands) {
                auto& spans = kv.second.spans;
                if (spans.empty() || kv.second.count <= 0) continue;
                std::sort(spans.begin(), spans.end(), [](const Span& a, const Span& b) { return a.a < b.a; });
                float fixed = (float)(kv.second.acc / (double)kv.second.count);
                float ca = spans[0].a, cb = spans[0].b;
                auto emit = [&](float a, float b) {
                    HitPiece p;
                    if (horizontal) {
                        p.cx = (a + b) * 0.5f;
                        p.cy = fixed;
                        p.hw = (b - a) * 0.5f;
                        p.hh = thick * 0.5f;
                    } else {
                        p.cx = fixed;
                        p.cy = (a + b) * 0.5f;
                        p.hw = thick * 0.5f;
                        p.hh = (b - a) * 0.5f;
                    }
                    if (p.hw < 0.5f) p.hw = 0.5f;
                    if (p.hh < 0.5f) p.hh = 0.5f;
                    p.x0 = p.y0 = p.z0 = p.x1 = p.y1 = p.z1 = 0.f;
                    built.pieces.push_back(p);
                };
                for (size_t i = 1; i < spans.size(); ++i) {
                    if (spans[i].a <= cb + thick) cb = std::max(cb, spans[i].b);
                    else { emit(ca, cb); ca = spans[i].a; cb = spans[i].b; }
                }
                emit(ca, cb);
            }
        };
        if (!walk3d) {
            flush(floors, true);
            flush(walls, false);
        }
        if (!walk3d && built.pieces.empty()) {
            float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
            for (size_t vi = 0; vi + 2 < xyz.size(); vi += 3) {
                float sx = xyz[vi] * size, sy = -xyz[vi + 1] * size;
                minx = std::min(minx, sx); maxx = std::max(maxx, sx);
                miny = std::min(miny, sy); maxy = std::max(maxy, sy);
            }
            if (maxx > minx && maxy > miny) {
                HitPiece p;
                p.cx = (minx + maxx) * 0.5f;
                p.cy = (miny + maxy) * 0.5f;
                p.hw = (maxx - minx) * 0.5f;
                p.hh = (maxy - miny) * 0.5f;
                if (p.hw < 0.5f) p.hw = 0.5f;
                if (p.hh < 0.5f) p.hh = 0.5f;
                p.x0 = p.y0 = p.z0 = p.x1 = p.y1 = p.z1 = 0.f;
                built.pieces.push_back(p);
            }
        }
    }
    g_hitCache[e.id] = std::move(built);
    return g_hitCache[e.id];
}

const std::vector<HitPiece>& hitbox_pieces(const Entity& e) {
    return hitbox_cache(e).pieces;
}

const std::vector<float>& hitbox_skin(const Entity& e) {
    return hitbox_cache(e).skin;
}

} // namespace — close before Jolt headers (they specialize ::std)

/* Trunks of forests on scatter surfaces (render3d.inl): per tree the centre
   x, y, z in scene px, radius and half height in px. */
void eyescire_forest_trunks(std::vector<float>& out);

#include "physics_jolt.inl"

namespace {

/* Depth filter for the legacy Box2D-in-3D path (unused when Jolt is active).
   Slot is stored as userData.pointer = slot + 1. */
static int phys_body_slot(b2Body* body) {
    if (!body) return -1;
    int s = (int)body->GetUserData().pointer - 1;
    return active_slot(s) ? s : -1;
}

static int phys_depth_overlap(int a, int b) {
    if (!active_slot(a) || !active_slot(b)) return 1;
    const Entity& A = g.entities[a];
    const Entity& B = g.entities[b];
    int da = solid_depth(A), db = solid_depth(B);
    if (da <= 0 || db <= 0) return 1;
    if (A.z + da <= B.z) return 0;
    if (B.z + db <= A.z) return 0;
    return 1;
}

struct PhysDepthFilter : public b2ContactFilter {
    bool ShouldCollide(b2Fixture* fa, b2Fixture* fb) override {
        if (!g.render3d || !fa || !fb) return true;
        int a = phys_body_slot(fa->GetBody());
        int b = phys_body_slot(fb->GetBody());
        if (a < 0 || b < 0) return true;
        return phys_depth_overlap(a, b) != 0;
    }
};

struct PhysDepthListener : public b2ContactListener {
    void PreSolve(b2Contact* contact, const b2Manifold*) override {
        if (!g.render3d || !contact) return;
        int a = phys_body_slot(contact->GetFixtureA()->GetBody());
        int b = phys_body_slot(contact->GetFixtureB()->GetBody());
        if (a < 0 || b < 0) return;
        if (!phys_depth_overlap(a, b)) contact->SetEnabled(false);
    }
};

static PhysDepthFilter g_physDepthFilter;
static PhysDepthListener g_physDepthListener;

/* The body was put somewhere, not moved there: draw it there at once. */
void phys2d_snap(Entity& e) {
    if (!e.body) return;
    e.physPX = e.body->GetPosition().x;
    e.physPY = e.body->GetPosition().y;
    e.physPA = e.body->GetAngle();
}

void physics_create_body(int slot) {
    if (!g.physWorld || !active_slot(slot)) return;
    Entity& e = g.entities[slot];
    float ppm = g.pixelsPerMeter;
    int w = e.w < 4 ? 4 : e.w;
    int h = e.h < 4 ? 4 : e.h;
    float cx = (e.x + w / 2.0f) / ppm;
    float cy = (e.y + h / 2.0f) / ppm;

    b2BodyDef bd;
    bd.type = box2d_type(e.bodyType);
    bd.position.Set(cx, cy);
    /* Screen +Y is down, so a positive Box2D angle is clockwise on screen,
       the same direction GDI and the 3D view use for rotDeg. Negating it
       mirrored the collider: a ball fell through the drawn slope and was
       shoved out the opposite side. */
    bd.angle = e.rotDeg * kDeg2Rad;
    bd.fixedRotation = e.fixedRotation;
    bd.gravityScale = e.gravityScale;
    bd.userData.pointer = (uintptr_t)(slot + 1);
    b2Body* body = g.physWorld->CreateBody(&bd);

    b2FixtureDef fd;
    fd.density = e.density > 0.0f ? e.density : 1.0f;
    fd.friction = e.friction;
    fd.restitution = e.restitution;
    b2PolygonShape box;
    b2CircleShape circle;
    const std::vector<HitPiece>* mesh = nullptr;
    bool shell = false;
    if (e.hitbox > 0 && e.kind == "model") {
        const HitCache& cache = hitbox_cache(e);
        if (!cache.pieces.empty()) mesh = &cache.pieces;
        else if (!cache.skin.empty()) shell = true;
    }
    if (mesh) {
        for (const HitPiece& p : *mesh) {
            b2PolygonShape poly;
            float hx = p.hw / ppm;
            float hy = p.hh / ppm;
            if (hx < 0.01f) hx = 0.01f;
            if (hy < 0.01f) hy = 0.01f;
            poly.SetAsBox(hx, hy, b2Vec2(p.cx / ppm, p.cy / ppm), 0.f);
            fd.shape = &poly;
            body->CreateFixture(&fd);
        }
    } else if (shell) {
        /* The triangles are tested in 3D after the step. A flat box here
           would seal the hallway. */
    } else if (e.kind == "sphere") {
        float rad = (float)(w < h ? w : h) * 0.5f / ppm;
        if (rad < 0.05f) rad = 0.05f;
        circle.m_radius = rad;
        fd.shape = &circle;
        body->CreateFixture(&fd);
    } else if (e.kind == "capsule") {
        /* Front view of the upright capsule: a stadium. Ends are circles. */
        float rad = (float)(w < h ? w : h) * 0.5f / ppm;
        if (rad < 0.05f) rad = 0.05f;
        if (h <= w) {
            circle.m_radius = rad;
            fd.shape = &circle;
            body->CreateFixture(&fd);
        } else {
            float bodyH = (h - w) * 0.5f / ppm;
            if (bodyH < 0.01f) bodyH = 0.01f;
            box.SetAsBox((w * 0.5f) / ppm, bodyH);
            fd.shape = &box;
            body->CreateFixture(&fd);
            circle.m_radius = (w * 0.5f) / ppm;
            if (circle.m_radius < 0.05f) circle.m_radius = 0.05f;
            circle.m_p.Set(0.f, bodyH);
            fd.shape = &circle;
            body->CreateFixture(&fd);
            circle.m_p.Set(0.f, -bodyH);
            fd.shape = &circle;
            body->CreateFixture(&fd);
        }
    } else {
        box.SetAsBox((w / 2.0f) / ppm, (h / 2.0f) / ppm);
        fd.shape = &box;
        body->CreateFixture(&fd);
    }

    e.body = body;
    phys2d_snap(e);
    e.physFX = e.physFY = e.physJX = e.physJY = 0.f;
}

void physics_rebuild_body(int slot) {
    if (jolt_active()) {
        jolt_rebuild_body(slot);
        return;
    }
    if (!g.physWorld || !active_slot(slot)) return;
    Entity& e = g.entities[slot];
    if (e.body) {
        g.physWorld->DestroyBody(e.body);
        e.body = nullptr;
    }
    if (e.active && e.hasBody) physics_create_body(slot);
}

} // namespace

/* A script teleport has to move the rigid body too. Otherwise the next
   physics step copies the old body position back over x, y, and rotation. */
static void physics_apply_entity(Entity& e) {
    if (g_physWriteback) return;
    if (jolt_active()) {
        if (e.kind == "cloth") cloth_put(e);
        else if (e.hasBody) jolt_apply_entity(e);
        return;
    }
    if (!g.physWorld || !e.hasBody || !e.body) return;
    float ppm = g.pixelsPerMeter;
    if (ppm < 1.f) ppm = 50.f;
    int w = e.w < 4 ? 4 : e.w;
    int h = e.h < 4 ? 4 : e.h;
    float cx = (e.x + w / 2.0f) / ppm;
    float cy = (e.y + h / 2.0f) / ppm;
    float ang = e.rotDeg * (3.14159265358979323846f / 180.0f);
    e.body->SetTransform(b2Vec2(cx, cy), ang);
    phys2d_snap(e);
    e.body->SetLinearVelocity(b2Vec2(0.f, 0.f));
    e.body->SetAngularVelocity(0.f);
    e.body->SetAwake(true);
}

extern "C" void engine_physics_set_gravity(float gx, float gy) {
    g.gravityX = gx;
    g.gravityY = gy;
    if (jolt_active()) {
        jolt_set_gravity(gx, gy);
        return;
    }
    if (g.physWorld) {
        g.physWorld->SetGravity(b2Vec2(gx / g.pixelsPerMeter, gy / g.pixelsPerMeter));
    }
}
extern "C" float engine_physics_gravity_x() { return g.gravityX; }
extern "C" float engine_physics_gravity_y() { return g.gravityY; }
extern "C" float engine_physics_ppm() { return g.pixelsPerMeter; }
extern "C" void  engine_physics_set_ppm(float ppm) {
    if (ppm < 1.0f) ppm = 1.0f;
    if (ppm > 400.0f) ppm = 400.0f;
    g.pixelsPerMeter = ppm;
}
extern "C" int   engine_physics_active() {
    return (g.physWorld || jolt_active()) ? 1 : 0;
}

extern "C" void engine_physics_begin() {
    /* The clocks of keyframes run in the editor too: a game starts them over. */
    for (Entity& e : g.entities) {
        if (!e.active || e.animMotion.empty()) continue;
        e.animTime = 0;
        e.animHold = 0;
        e.motionOn = 0;
        e.motionRate = 1.f;
    }
    engine_physics_end();
    g_physLead = 0.0;
    g_physAlpha = 1.f;
    nav_begin_hook();
    sense_begin_hook();
    zone_begin_hook();
    if (g.render3d) {
        /* A fixed body that keyframes move has to push and carry things. */
        for (Entity& e : g.entities)
            if (e.active && e.hasBody && e.bodyType == 0 && !e.animMotion.empty()) e.bodyType = 2;
        /* Real 3D rigid bodies via Jolt — no Box2D / mesh_hold. */
        jolt_begin();
        anim_begin_hook();
        return;
    }
    g.physWorld = new b2World(b2Vec2(g.gravityX / g.pixelsPerMeter,
                                     g.gravityY / g.pixelsPerMeter));
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        g.entities[s].body = nullptr;
        g.entities[s].joltBody = EYESCIRE_JOLT_INVALID_BODY;
        if (g.entities[s].active && g.entities[s].hasBody) physics_create_body(s);
    }
}

/* Keep a moving body on a mesh shell: stand on the floor under its feet
   and slide out of walls. The shell is stored as pixel offsets from the
   model center, with scene Y down and scene Z into the screen. */
static void mesh_hold(int slot) {
    if (!active_slot(slot)) return;
    Entity& m = g.entities[slot];
    if (m.bodyType == 0 || !m.body) return;
    int depth = solid_depth(m);
    if (depth < 4) depth = m.w > 0 ? m.w : 4;
    float R = std::min((float)m.w, (float)depth) * 0.45f;
    if (R < 8.f) R = 8.f;
    /* The look camera sits 42px in front of the body. A tighter radius lets
       the eyes pass through a wall and see outside. */
    bool eyes = m.text == "look";
    if (!eyes) {
        for (const Entity& c : g.entities) {
            if (c.active && c.parentSlot == slot && c.text == "look") { eyes = true; break; }
        }
    }
    if (eyes && R < 56.f) R = 56.f;
    float px = m.x + m.w * 0.5f;
    float pz = m.z + depth * 0.5f;
    auto in_tri = [](float x, float y, float ax, float ay, float bx, float by, float cx, float cy) {
        float c1 = (bx - ax) * (y - ay) - (by - ay) * (x - ax);
        float c2 = (cx - bx) * (y - by) - (cy - by) * (x - bx);
        float c3 = (ax - cx) * (y - cy) - (ay - cy) * (x - cx);
        bool neg = c1 < -0.5f || c2 < -0.5f || c3 < -0.5f;
        bool pos = c1 > 0.5f || c2 > 0.5f || c3 > 0.5f;
        return !(neg && pos);
    };
    for (int pass = 0; pass < 3; ++pass) {
        float head = (float)m.y;
        float feet = head + m.h;
        for (int s = 0; s < (int)g.entities.size(); ++s) {
            if (s == slot) continue;
            const Entity& o = g.entities[s];
            if (!o.active || !o.hasBody || o.bodyType != 0) continue;
            if (o.kind != "model" || o.hitbox <= 0) continue;
            const std::vector<float>& skin = hitbox_cache(o).skin;
            if (skin.size() < 9) continue;
            int od = solid_depth(o);
            float ocx = o.x + o.w * 0.5f;
            float ocy = o.y + o.h * 0.5f;
            float ocz = o.z + od * 0.5f;
            for (size_t i = 0; i + 8 < skin.size(); i += 9) {
                float ax = ocx + skin[i],     ay = ocy + skin[i + 1], az = ocz + skin[i + 2];
                float bx = ocx + skin[i + 3], by = ocy + skin[i + 4], bz = ocz + skin[i + 5];
                float cx = ocx + skin[i + 6], cy = ocy + skin[i + 7], cz = ocz + skin[i + 8];
                float minx = std::min(ax, std::min(bx, cx)) - R;
                float maxx = std::max(ax, std::max(bx, cx)) + R;
                float minz = std::min(az, std::min(bz, cz)) - R;
                float maxz = std::max(az, std::max(bz, cz)) + R;
                if (px < minx || px > maxx || pz < minz || pz > maxz) continue;
                float ex = (by - ay) * (cz - az) - (bz - az) * (cy - ay);
                float ey = (bz - az) * (cx - ax) - (bx - ax) * (cz - az);
                float ez = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
                float el2 = ex * ex + ey * ey + ez * ez;
                if (el2 < 1.f) continue;
                if (std::fabs(ey) >= std::fabs(ex) && std::fabs(ey) >= std::fabs(ez)) continue;
                float y0 = std::min(ay, std::min(by, cy));
                float y1 = std::max(ay, std::max(by, cy));
                if (feet < y0 || head > y1) continue;
                float qx = px, qz = pz;
                float best = 1e30f;
                auto seg = [&](float xA, float zA, float xB, float zB) {
                    float abx = xB - xA, abz = zB - zA;
                    float apx = px - xA, apz = pz - zA;
                    float ab2 = abx * abx + abz * abz;
                    float t = ab2 > 1e-6f ? (apx * abx + apz * abz) / ab2 : 0.f;
                    if (t < 0.f) t = 0.f;
                    if (t > 1.f) t = 1.f;
                    float sx = xA + abx * t, sz = zA + abz * t;
                    float dx = px - sx, dz = pz - sz;
                    float d2 = dx * dx + dz * dz;
                    if (d2 < best) { best = d2; qx = sx; qz = sz; }
                };
                seg(ax, az, bx, bz);
                seg(bx, bz, cx, cz);
                seg(cx, cz, ax, az);
                if (best >= R * R) continue;
                float dx = px - qx, dz = pz - qz;
                float d = std::sqrt(best);
                if (d > 0.5f) {
                    float push = (R - d) / d;
                    px += dx * push;
                    pz += dz * push;
                } else {
                    float el = std::sqrt(el2);
                    float nx = ex / el, nz = ez / el;
                    float mx3 = (ax + bx + cx) / 3.f, mz3 = (az + bz + cz) / 3.f;
                    if (nx * (px - mx3) + nz * (pz - mz3) < 0.f) { nx = -nx; nz = -nz; }
                    float nlen = std::sqrt(nx * nx + nz * nz);
                    if (nlen > 1e-4f) { px += nx / nlen * R; pz += nz / nlen * R; }
                }
            }
        }
    }
    float head = (float)m.y;
    float feet = head + m.h;
    bool any = false;
    float surf = 0.f;
    float gap = 0.f;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (s == slot) continue;
        const Entity& o = g.entities[s];
        if (!o.active || !o.hasBody || o.bodyType != 0) continue;
        if (o.kind != "model" || o.hitbox <= 0) continue;
        const std::vector<float>& skin = hitbox_cache(o).skin;
        if (skin.size() < 9) continue;
        int od = solid_depth(o);
        float ocx = o.x + o.w * 0.5f;
        float ocy = o.y + o.h * 0.5f;
        float ocz = o.z + od * 0.5f;
        for (size_t i = 0; i + 8 < skin.size(); i += 9) {
            float ax = ocx + skin[i],     ay = ocy + skin[i + 1], az = ocz + skin[i + 2];
            float bx = ocx + skin[i + 3], by = ocy + skin[i + 4], bz = ocz + skin[i + 5];
            float cx = ocx + skin[i + 6], cy = ocy + skin[i + 7], cz = ocz + skin[i + 8];
            float minx = std::min(ax, std::min(bx, cx)) - 4.f;
            float maxx = std::max(ax, std::max(bx, cx)) + 4.f;
            float minz = std::min(az, std::min(bz, cz)) - 4.f;
            float maxz = std::max(az, std::max(bz, cz)) + 4.f;
            if (px < minx || px > maxx || pz < minz || pz > maxz) continue;
            float ex = (by - ay) * (cz - az) - (bz - az) * (cy - ay);
            float ey = (bz - az) * (cx - ax) - (bx - ax) * (cz - az);
            float ez = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
            float el2 = ex * ex + ey * ey + ez * ez;
            if (el2 < 1.f) continue;
            if (!(std::fabs(ey) >= std::fabs(ex) && std::fabs(ey) >= std::fabs(ez) && ey < 0.f)) continue;
            if (!in_tri(px, pz, ax, az, bx, bz, cx, cz)) continue;
            float yhit = ay - (ex * (px - ax) + ez * (pz - az)) / ey;
            bool straddle = head < yhit && feet > yhit;
            bool close = yhit <= feet + 8.f && yhit >= feet - 8.f;
            if (!straddle && !close) continue;
            float g = std::fabs(yhit - feet);
            if (!any || g < gap) { any = true; gap = g; surf = yhit; }
        }
    }
    int nx = (int)std::lround(px - m.w * 0.5f);
    int nz = (int)std::lround(pz - depth * 0.5f);
    int ny = any ? (int)std::lround(surf - m.h) : m.y;
    if (nx == m.x && ny == m.y && nz == m.z) return;
    g_physWriteback = 1;
    engine_entity_set_x(slot, nx);
    engine_entity_set_y(slot, ny);
    engine_entity_set_z(slot, nz);
    g_physWriteback = 0;
    if (!m.body) return;
    float ppm = g.pixelsPerMeter;
    if (ppm < 1.f) ppm = 50.f;
    b2Vec2 v = m.body->GetLinearVelocity();
    if (any && v.y > 0.f) v.y = 0.f;
    m.body->SetLinearVelocity(v);
    m.body->SetTransform(b2Vec2((m.x + m.w * 0.5f) / ppm, (m.y + m.h * 0.5f) / ppm), m.body->GetAngle());
}

static int g_gamePaused = 0;
static int g_leavePlay = 0;

extern "C" void engine_set_paused(int on) {
    g_gamePaused = on ? 1 : 0;
    if (g_gamePaused) engine_mouse_lock(0);
}
extern "C" int engine_paused() { return g_gamePaused; }
extern "C" void engine_request_leave_play() { g_leavePlay = 1; }
extern "C" int engine_take_leave_play() {
    int v = g_leavePlay;
    g_leavePlay = 0;
    return v;
}

namespace {

struct EntTween {
    int   id = 0;
    float t = 0.f;
    float dur = 0.f;
    float x0 = 0.f, y0 = 0.f, z0 = 0.f, r0 = 0.f, a0 = 0.f;
    float x1 = 0.f, y1 = 0.f, z1 = 0.f, r1 = 0.f, a1 = 0.f;
    int   flags = 0; /* 1=x 2=y 4=z 8=rot 16=alpha */
};
std::vector<EntTween> g_tweens;

int tween_slot_for_id(int id) {
    if (id <= 0) return -1;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (g.entities[s].active && g.entities[s].id == id) return s;
    }
    return -1;
}

void tween_remove_id(int id, int flags) {
    for (int i = (int)g_tweens.size() - 1; i >= 0; --i) {
        if (g_tweens[i].id != id) continue;
        g_tweens[i].flags &= ~flags;
        if (g_tweens[i].flags == 0) g_tweens.erase(g_tweens.begin() + i);
    }
}

void tween_step(float dt) {
    for (int i = (int)g_tweens.size() - 1; i >= 0; --i) {
        EntTween& tw = g_tweens[i];
        int s = tween_slot_for_id(tw.id);
        if (s < 0) { g_tweens.erase(g_tweens.begin() + i); continue; }
        tw.t += dt;
        float u = tw.dur > 1e-6f ? tw.t / tw.dur : 1.f;
        if (u > 1.f) u = 1.f;
        /* smoothstep so camera moves ease in and out */
        float sfu = u * u * (3.f - 2.f * u);
        Entity& e = g.entities[s];
        if (tw.flags & 1) engine_entity_set_x(s, (int)std::lround(tw.x0 + (tw.x1 - tw.x0) * sfu));
        if (tw.flags & 2) engine_entity_set_y(s, (int)std::lround(tw.y0 + (tw.y1 - tw.y0) * sfu));
        if (tw.flags & 4) engine_entity_set_z(s, (int)std::lround(tw.z0 + (tw.z1 - tw.z0) * sfu));
        if (tw.flags & 8) {
            float d = tw.r1 - tw.r0;
            while (d > 180.f) d -= 360.f;
            while (d < -180.f) d += 360.f;
            int deg = (int)std::lround(tw.r0 + d * sfu);
            deg %= 360;
            if (deg < 0) deg += 360;
            engine_entity_set_rot(s, deg);
        }
        if (tw.flags & 16) engine_entity_set_alpha(s, (int)std::lround(tw.a0 + (tw.a1 - tw.a0) * sfu));
        if (u >= 1.f) g_tweens.erase(g_tweens.begin() + i);
    }
}

} // namespace

extern "C" void engine_tween_clear() { g_tweens.clear(); }

extern "C" void engine_tween_pose(int slot, float x, float y, float z, float rot, float sec) {
    if (!active_slot(slot)) return;
    Entity& e = g.entities[slot];
    int flags = 1 | 2 | 4 | 8;
    if (sec <= 0.001f) {
        tween_remove_id(e.id, flags);
        engine_entity_set_x(slot, (int)std::lround(x));
        engine_entity_set_y(slot, (int)std::lround(y));
        engine_entity_set_z(slot, (int)std::lround(z));
        int deg = (int)std::lround(rot);
        deg %= 360;
        if (deg < 0) deg += 360;
        engine_entity_set_rot(slot, deg);
        return;
    }
    tween_remove_id(e.id, flags);
    EntTween tw;
    tw.id = e.id;
    tw.t = 0.f;
    tw.dur = sec;
    tw.x0 = (float)e.x; tw.y0 = (float)e.y; tw.z0 = (float)e.z; tw.r0 = (float)e.rotDeg;
    tw.x1 = x; tw.y1 = y; tw.z1 = z; tw.r1 = rot;
    tw.a0 = (float)e.a; tw.a1 = (float)e.a;
    tw.flags = flags;
    g_tweens.push_back(tw);
}

extern "C" void engine_tween_fade(int slot, float alpha, float sec) {
    if (!active_slot(slot)) return;
    Entity& e = g.entities[slot];
    int flags = 16;
    if (alpha < 0.f) alpha = 0.f;
    if (alpha > 255.f) alpha = 255.f;
    if (sec <= 0.001f) {
        tween_remove_id(e.id, flags);
        engine_entity_set_alpha(slot, (int)std::lround(alpha));
        return;
    }
    tween_remove_id(e.id, flags);
    EntTween tw;
    tw.id = e.id;
    tw.t = 0.f;
    tw.dur = sec;
    tw.x0 = (float)e.x; tw.y0 = (float)e.y; tw.z0 = (float)e.z; tw.r0 = (float)e.rotDeg;
    tw.x1 = tw.x0; tw.y1 = tw.y0; tw.z1 = tw.z0; tw.r1 = tw.r0;
    tw.a0 = (float)e.a; tw.a1 = alpha;
    tw.flags = flags;
    g_tweens.push_back(tw);
}

static void phys_drop_forces() {
    for (Entity& e : g.entities) e.physFX = e.physFY = e.physFZ = 0.f;
}

/* Runs the 2D world up to the clock. */
static void phys2d_advance(float dt) {
    const int steps = phys_clock(dt);

    /* A force acts for the length of the frame it was applied in. Steps do
       not line up with frames, so keep it as a push and spread that over the
       next steps. */
    for (Entity& e : g.entities) {
        if (!e.body) continue;
        e.physJX += e.physFX * dt;
        e.physJY += e.physFY * dt;
        e.physFX = e.physFY = 0.f;
    }
    for (int i = 0; i < steps; ++i) {
        for (Entity& e : g.entities) {
            if (!e.body) continue;
            phys2d_snap(e);
            if (e.physJX != 0.f || e.physJY != 0.f) {
                float k = 1.f / (float)(kPhysStep * steps);
                e.body->ApplyForceToCenter(b2Vec2(e.physJX * k, e.physJY * k), true);
            }
        }
        g.physWorld->Step((float)kPhysStep, 8, 3);
    }
    if (steps > 0)
        for (Entity& e : g.entities) e.physJX = e.physJY = 0.f;
}

extern "C" void engine_physics_step(double dt) {
    save_step_hook();
    if (g_gamePaused) {
        phys_drop_forces();
        return;
    }
    float step = (float)dt;
    if (step <= 0.0f) step = 1.0f / 60.0f;
    /* How much physics may catch up in one frame: 6 steps in 2D, 4 in 3D,
       where a step can be heavy enough to be what makes the frame slow. */
    const float maxDt = jolt_active() ? 4.f / 60.f : 0.1f;
    float joltDt = step > maxDt ? maxDt : step;
    if (step > 0.05f) step = 0.05f;
    env_step(step);
    tween_step(step);
    nav_step_hook(joltDt);
    sense_step_hook(joltDt);
    zone_step_hook();

    if (jolt_active()) {
        jolt_step(joltDt);
        anim_step_hook(step);
        return;
    }

    if (!g.physWorld) return;
    phys2d_advance(joltDt);
    const float alpha = g_physAlpha;

    float ppm = g.pixelsPerMeter;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        Entity& e = g.entities[s];
        if (!e.active || !e.hasBody || !e.body) continue;
        if (e.bodyType == 0) continue;  /* static bodies never move */
        b2Vec2 p = e.body->GetPosition();
        float ang = e.body->GetAngle();
        p.x = e.physPX + (p.x - e.physPX) * alpha;
        p.y = e.physPY + (p.y - e.physPY) * alpha;
        ang = e.physPA + (ang - e.physPA) * alpha;
        int w = e.w < 4 ? 4 : e.w;
        int h = e.h < 4 ? 4 : e.h;
        int nx = (int)lroundf(p.x * ppm - w / 2.0f);
        int ny = (int)lroundf(p.y * ppm - h / 2.0f);
        /* use set_x/set_y so any child (e.g. a follow camera) tracks the body */
        g_physWriteback = 1;
        engine_entity_set_x(s, nx);
        engine_entity_set_y(s, ny);
        g_physWriteback = 0;
        if (!e.fixedRotation) {
            int deg = (int)lroundf(ang * kRad2Deg);
            deg %= 360;
            if (deg < 0) deg += 360;
            e.rotDeg = deg;
        }
        /* mesh_hold is the fake-3D depth resolver; 2D scenes only. */
    }
}

extern "C" void engine_physics_end() {
    nav_end_hook();
    anim_end_hook();
    sense_end_hook();
    if (jolt_active()) jolt_end();
    if (g.physWorld) {
        delete g.physWorld;   /* frees all bodies/fixtures */
        g.physWorld = nullptr;
    }
    for (Entity& e : g.entities) {
        e.body = nullptr;
        e.joltBody = EYESCIRE_JOLT_INVALID_BODY;
    }
    g_tweens.clear();
}

/* ---- per-entity rigidbody component accessors ---- */
extern "C" int  engine_entity_has_body(int s) { return active_slot(s) && g.entities[s].hasBody ? 1 : 0; }
extern "C" void engine_entity_set_body(int s, int on) {
    if (!active_slot(s)) return;
    g.entities[s].hasBody = on != 0;
    /* While a sim is running, create/destroy the live body to match. */
    if (jolt_active() || g.physWorld) physics_rebuild_body(s);
}
extern "C" int  engine_entity_body_type(int s) { return active_slot(s) ? g.entities[s].bodyType : 0; }
extern "C" void engine_entity_set_body_type(int s, int t) {
    if (!active_slot(s)) return;
    if (t < 0) t = 0; if (t > 2) t = 2;
    g.entities[s].bodyType = t;
    if (jolt_active()) jolt_set_body_type(g.entities[s], t);
    else if (g.entities[s].body) g.entities[s].body->SetType(box2d_type(t));
}
extern "C" float engine_entity_density(int s) { return active_slot(s) ? g.entities[s].density : 0.0f; }
extern "C" void  engine_entity_set_density(int s, float v) {
    if (!active_slot(s)) return;
    g.entities[s].density = v;
    if (jolt_active()) {
        jolt_rebuild_body(s);
    } else if (g.entities[s].body) {
        for (b2Fixture* f = g.entities[s].body->GetFixtureList(); f; f = f->GetNext()) f->SetDensity(v);
        g.entities[s].body->ResetMassData();
    }
}
extern "C" int engine_entity_buoyancy(int s) { return active_slot(s) ? g.entities[s].buoyancy : 0; }
extern "C" void engine_entity_set_buoyancy(int s, int v) {
    if (active_slot(s)) g.entities[s].buoyancy = std::clamp(v, 0, 200);
}
extern "C" int engine_entity_water_drag(int s) { return active_slot(s) ? g.entities[s].waterDrag : 0; }
extern "C" void engine_entity_set_water_drag(int s, int v) {
    if (active_slot(s)) g.entities[s].waterDrag = std::clamp(v, 0, 100);
}
/* Soft body: squashes and wobbles like jelly. Turning it on gives the object a
   dynamic body, as only those can be soft. */
extern "C" int engine_entity_soft_body(int s) { return active_slot(s) ? g.entities[s].softOn : 0; }
extern "C" void engine_entity_set_soft_body(int s, int on) {
    if (!active_slot(s)) return;
    Entity& e = g.entities[s];
    const int want = on ? 1 : 0;
    if (want == e.softOn && (!want || (e.hasBody && e.bodyType == 1))) return;
    e.softOn = want;
    if (want) { e.hasBody = true; e.bodyType = 1; }
    if (jolt_active() || g.physWorld) physics_rebuild_body(s);
}
extern "C" int engine_entity_softness(int s) { return active_slot(s) ? g.entities[s].softness : 0; }
extern "C" void engine_entity_set_softness(int s, int v) {
    if (!active_slot(s)) return;
    Entity& e = g.entities[s];
    v = std::clamp(v, 0, 100);
    if (v == e.softness) return;
    e.softness = v;
    if (jolt_active() && e.softOn) jolt_set_softness(e);
}
extern "C" int engine_entity_soft_wobble(int s) { return active_slot(s) ? g.entities[s].softWobble : 0; }
extern "C" void engine_entity_set_soft_wobble(int s, int v) {
    if (active_slot(s)) g.entities[s].softWobble = std::clamp(v, 0, 100);
}
/* Cloth. The physics looks at these every frame, so they can change in Play. */
extern "C" int engine_entity_cloth_pin(int s) { return active_slot(s) ? g.entities[s].clothPin : 0; }
extern "C" void engine_entity_set_cloth_pin(int s, int v) { if (active_slot(s)) g.entities[s].clothPin = std::clamp(v, 0, 4); }
extern "C" int engine_entity_cloth_weight(int s) { return active_slot(s) ? g.entities[s].clothWeight : 0; }
extern "C" void engine_entity_set_cloth_weight(int s, int v) { if (active_slot(s)) g.entities[s].clothWeight = std::clamp(v, 0, 100); }
extern "C" int engine_entity_cloth_stiffness(int s) { return active_slot(s) ? g.entities[s].clothStiff : 0; }
extern "C" void engine_entity_set_cloth_stiffness(int s, int v) { if (active_slot(s)) g.entities[s].clothStiff = std::clamp(v, 0, 100); }
extern "C" int engine_entity_cloth_wind(int s) { return active_slot(s) ? g.entities[s].clothWind : 0; }
extern "C" void engine_entity_set_cloth_wind(int s, int v) { if (active_slot(s)) g.entities[s].clothWind = std::clamp(v, 0, 200); }
extern "C" int engine_entity_cloth_folds(int s) { return active_slot(s) ? g.entities[s].clothFolds : 0; }
extern "C" void engine_entity_set_cloth_folds(int s, int v) { if (active_slot(s)) g.entities[s].clothFolds = std::clamp(v, 0, 100); }
extern "C" float engine_entity_friction(int s) { return active_slot(s) ? g.entities[s].friction : 0.0f; }
extern "C" void  engine_entity_set_friction(int s, float v) {
    if (!active_slot(s)) return;
    g.entities[s].friction = v;
    if (jolt_active()) jolt_set_friction(g.entities[s], v);
    else if (g.entities[s].body)
        for (b2Fixture* f = g.entities[s].body->GetFixtureList(); f; f = f->GetNext()) f->SetFriction(v);
}
extern "C" float engine_entity_restitution(int s) { return active_slot(s) ? g.entities[s].restitution : 0.0f; }
extern "C" void  engine_entity_set_restitution(int s, float v) {
    if (!active_slot(s)) return;
    g.entities[s].restitution = v;
    if (jolt_active()) jolt_set_restitution(g.entities[s], v);
    else if (g.entities[s].body)
        for (b2Fixture* f = g.entities[s].body->GetFixtureList(); f; f = f->GetNext()) f->SetRestitution(v);
}
extern "C" float engine_entity_gravity_scale(int s) { return active_slot(s) ? g.entities[s].gravityScale : 0.0f; }
extern "C" void  engine_entity_set_gravity_scale(int s, float v) {
    if (!active_slot(s)) return;
    g.entities[s].gravityScale = v;
    if (jolt_active()) jolt_set_gravity_scale(g.entities[s], v);
    else if (g.entities[s].body) g.entities[s].body->SetGravityScale(v);
}
extern "C" int  engine_entity_fixed_rotation(int s) { return active_slot(s) && g.entities[s].fixedRotation ? 1 : 0; }
extern "C" int engine_entity_ui_value(int s) {
    return active_slot(s) ? g.entities[s].uiValue : 0;
}
extern "C" void engine_entity_set_ui_value(int s, int v) {
    if (!active_slot(s)) return;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    g.entities[s].uiValue = v;
}
extern "C" const char* engine_ascii_char(int code) {
    static char buf[2];
    if (code < 32 || code > 126) { buf[0] = 0; return buf; }
    buf[0] = (char)code;
    buf[1] = 0;
    return buf;
}
extern "C" int engine_entity_hitbox(int s) {
    return active_slot(s) ? g.entities[s].hitbox : 0;
}
extern "C" void engine_entity_set_hitbox(int s, int level) {
    if (!active_slot(s)) return;
    if (level < 0) level = 0;
    if (level > 5) level = 5;
    Entity& e = g.entities[s];
    if (e.hitbox == level) return;
    e.hitbox = level;
    physics_rebuild_body(s);
}
extern "C" int engine_entity_hitbox_count(int s) {
    if (!active_slot(s)) return 0;
    return (int)hitbox_pieces(g.entities[s]).size();
}
extern "C" float engine_entity_hitbox_cx(int s, int i) {
    if (!active_slot(s)) return 0;
    const auto& p = hitbox_pieces(g.entities[s]);
    if (i < 0 || i >= (int)p.size()) return 0;
    return p[i].cx;
}
extern "C" float engine_entity_hitbox_cy(int s, int i) {
    if (!active_slot(s)) return 0;
    const auto& p = hitbox_pieces(g.entities[s]);
    if (i < 0 || i >= (int)p.size()) return 0;
    return p[i].cy;
}
extern "C" float engine_entity_hitbox_hw(int s, int i) {
    if (!active_slot(s)) return 0;
    const auto& p = hitbox_pieces(g.entities[s]);
    if (i < 0 || i >= (int)p.size()) return 0;
    return p[i].hw;
}
extern "C" float engine_entity_hitbox_hh(int s, int i) {
    if (!active_slot(s)) return 0;
    const auto& p = hitbox_pieces(g.entities[s]);
    if (i < 0 || i >= (int)p.size()) return 0;
    return p[i].hh;
}
extern "C" void engine_entity_set_fixed_rotation(int s, int on) {
    if (!active_slot(s)) return;
    g.entities[s].fixedRotation = on != 0;
    if (jolt_active()) jolt_set_fixed_rotation(g.entities[s], on);
    else if (g.entities[s].body) g.entities[s].body->SetFixedRotation(on != 0);
}
extern "C" int engine_entity_ccd(int s) {
    if (!active_slot(s)) return 0;
    return g.entities[s].ccd ? 1 : 0;
}
extern "C" void engine_entity_set_ccd(int s, int on) {
    if (!active_slot(s)) return;
    g.entities[s].ccd = on != 0;
    if (jolt_active()) jolt_set_ccd(g.entities[s], on);
    else if (g.entities[s].body) g.entities[s].body->SetBullet(on != 0);
}

/* ---- script-facing body controls (only meaningful while sim is active) ---- */
static void phys2d_add_force(Entity& e, float fx, float fy) {
    if (e.body->GetType() != b2_dynamicBody) return;
    e.physFX += fx / g.pixelsPerMeter;
    e.physFY += fy / g.pixelsPerMeter;
    e.body->SetAwake(true);
}
extern "C" void engine_entity_apply_force(int s, float fx, float fy) {
    if (!active_slot(s)) return;
    if (jolt_active()) jolt_apply_force(g.entities[s], fx, fy, 0.f);
    else if (g.entities[s].body)
        phys2d_add_force(g.entities[s], fx, fy);
}
extern "C" void engine_entity_apply_force3(int s, float fx, float fy, float fz) {
    if (!active_slot(s)) return;
    if (jolt_active()) jolt_apply_force(g.entities[s], fx, fy, fz);
    else if (g.entities[s].body)
        phys2d_add_force(g.entities[s], fx, fy);
}
extern "C" void engine_entity_apply_impulse(int s, float ix, float iy) {
    if (!active_slot(s)) return;
    if (jolt_active()) jolt_apply_impulse(g.entities[s], ix, iy, 0.f);
    else if (g.entities[s].body)
        g.entities[s].body->ApplyLinearImpulseToCenter(b2Vec2(ix / g.pixelsPerMeter, iy / g.pixelsPerMeter), true);
}
extern "C" void engine_entity_apply_impulse3(int s, float ix, float iy, float iz) {
    if (!active_slot(s)) return;
    if (jolt_active()) jolt_apply_impulse(g.entities[s], ix, iy, iz);
    else if (g.entities[s].body)
        g.entities[s].body->ApplyLinearImpulseToCenter(b2Vec2(ix / g.pixelsPerMeter, iy / g.pixelsPerMeter), true);
}
extern "C" void engine_entity_add_velocity(int s, float dvx, float dvy) {
    if (!active_slot(s)) return;
    if (jolt_active()) {
        float ox = 0, oy = 0, oz = 0;
        jolt_get_velocity(g.entities[s], ox, oy, oz);
        jolt_set_velocity(g.entities[s], ox + dvx, oy + dvy, oz);
    } else if (g.entities[s].body) {
        b2Vec2 v = g.entities[s].body->GetLinearVelocity();
        g.entities[s].body->SetLinearVelocity(b2Vec2(v.x + dvx / g.pixelsPerMeter, v.y + dvy / g.pixelsPerMeter));
        g.entities[s].body->SetAwake(true);
    }
}
extern "C" void engine_entity_add_velocity3(int s, float dvx, float dvy, float dvz) {
    if (!active_slot(s)) return;
    if (jolt_active()) {
        float ox = 0, oy = 0, oz = 0;
        jolt_get_velocity(g.entities[s], ox, oy, oz);
        jolt_set_velocity(g.entities[s], ox + dvx, oy + dvy, oz + dvz);
    } else if (g.entities[s].body) {
        b2Vec2 v = g.entities[s].body->GetLinearVelocity();
        g.entities[s].body->SetLinearVelocity(b2Vec2(v.x + dvx / g.pixelsPerMeter, v.y + dvy / g.pixelsPerMeter));
        g.entities[s].body->SetAwake(true);
    }
}
extern "C" void engine_entity_set_velocity(int s, float vx, float vy) {
    if (!active_slot(s)) return;
    if (jolt_active()) {
        float ox = 0, oy = 0, oz = 0;
        jolt_get_velocity(g.entities[s], ox, oy, oz);
        jolt_set_velocity(g.entities[s], vx, vy, oz);
    } else if (g.entities[s].body)
        g.entities[s].body->SetLinearVelocity(b2Vec2(vx / g.pixelsPerMeter, vy / g.pixelsPerMeter));
}
extern "C" void engine_entity_set_velocity3(int s, float vx, float vy, float vz) {
    if (!active_slot(s)) return;
    if (jolt_active()) jolt_set_velocity(g.entities[s], vx, vy, vz);
    else if (g.entities[s].body)
        g.entities[s].body->SetLinearVelocity(b2Vec2(vx / g.pixelsPerMeter, vy / g.pixelsPerMeter));
}
extern "C" float engine_entity_velocity_x(int s) {
    if (!active_slot(s)) return 0.0f;
    if (jolt_active()) {
        float vx = 0, vy = 0, vz = 0;
        jolt_get_velocity(g.entities[s], vx, vy, vz);
        return vx;
    }
    if (g.entities[s].body) return g.entities[s].body->GetLinearVelocity().x * g.pixelsPerMeter;
    return 0.0f;
}
extern "C" float engine_entity_velocity_y(int s) {
    if (!active_slot(s)) return 0.0f;
    if (jolt_active()) {
        float vx = 0, vy = 0, vz = 0;
        jolt_get_velocity(g.entities[s], vx, vy, vz);
        return vy;
    }
    if (g.entities[s].body) return g.entities[s].body->GetLinearVelocity().y * g.pixelsPerMeter;
    return 0.0f;
}
extern "C" float engine_entity_velocity_z(int s) {
    if (!active_slot(s)) return 0.0f;
    if (jolt_active()) {
        float vx = 0, vy = 0, vz = 0;
        jolt_get_velocity(g.entities[s], vx, vy, vz);
        return vz;
    }
    return 0.0f;
}

/* Public script values. The editor finds pub_float / pub_bool / pub_string
   in the object's script. Play reads them back through the same calls. */

struct PubDecl {
    std::string name;
    int         type = 0;
    float       f = 0;
    int         b = 0;
    std::string s;
};

static std::vector<PubDecl> g_pubDecls;
static std::string g_pubScanPath;
static fs::file_time_type g_pubScanTime{};
static bool g_pubScanOk = false;
static std::string g_pubRet;

static bool pub_ident(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}
static void pub_skip_ws(const std::string& src, size_t& i) {
    while (i < src.size()) {
        char c = src[i];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') break;
        ++i;
    }
}
static bool pub_read_string(const std::string& src, size_t& i, std::string& out) {
    if (i >= src.size() || src[i] != '"') return false;
    ++i;
    out.clear();
    while (i < src.size()) {
        char c = src[i++];
        if (c == '"') return true;
        if (c == '\\' && i < src.size()) {
            char n = src[i++];
            if (n == 'n') out.push_back('\n');
            else out.push_back(n);
        } else out.push_back(c);
    }
    return false;
}
static bool pub_at(const std::string& src, size_t i, const char* kw) {
    size_t n = std::strlen(kw);
    if (i + n > src.size() || src.compare(i, n, kw) != 0) return false;
    if (i > 0 && pub_ident(src[i - 1])) return false;
    return true;
}
static bool pub_known(const std::string& name) {
    for (const PubDecl& d : g_pubDecls) if (d.name == name) return true;
    return false;
}
static bool pub_take_call(const std::string& src, size_t& i, int type) {
    const char* kw = type == 0 ? "pub_float" : type == 1 ? "pub_bool" : "pub_string";
    if (!pub_at(src, i, kw)) return false;
    size_t j = i + std::strlen(kw);
    pub_skip_ws(src, j);
    if (j >= src.size() || src[j] != '(') return false;
    ++j;
    pub_skip_ws(src, j);
    std::string name;
    if (!pub_read_string(src, j, name) || name.empty()) return false;
    pub_skip_ws(src, j);
    if (j >= src.size() || src[j] != ',') return false;
    ++j;
    pub_skip_ws(src, j);
    PubDecl d;
    d.name = name;
    d.type = type;
    if (type == 0) {
        size_t k = j;
        if (k < src.size() && (src[k] == '+' || src[k] == '-')) ++k;
        size_t start = k;
        int dots = 0;
        while (k < src.size() && ((src[k] >= '0' && src[k] <= '9') || src[k] == '.')) {
            if (src[k] == '.') ++dots;
            ++k;
        }
        if (k == start || dots > 1) return false;
        try { d.f = std::stof(src.substr(j, k - j)); } catch (...) { return false; }
        j = k;
    } else if (type == 1) {
        if (src.compare(j, 4, "true") == 0) { d.b = 1; j += 4; }
        else if (src.compare(j, 5, "false") == 0) { d.b = 0; j += 5; }
        else if (j < src.size() && (src[j] == '0' || src[j] == '1')) { d.b = src[j] == '1'; ++j; }
        else return false;
    } else {
        if (!pub_read_string(src, j, d.s)) return false;
    }
    pub_skip_ws(src, j);
    if (j >= src.size() || src[j] != ')') return false;
    i = j + 1;
    if ((int)g_pubDecls.size() < 16 && !pub_known(name)) g_pubDecls.push_back(d);
    return true;
}
static void pub_scan_source(const std::string& src) {
    g_pubDecls.clear();
    bool comment = false;
    for (size_t i = 0; i < src.size();) {
        char c = src[i];
        if (c == '\n') { comment = false; ++i; continue; }
        if (comment) { ++i; continue; }
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '/') { comment = true; i += 2; continue; }
        if (c == '"') {
            std::string skip;
            if (!pub_read_string(src, i, skip)) break;
            continue;
        }
        if (pub_take_call(src, i, 0) || pub_take_call(src, i, 1) || pub_take_call(src, i, 2)) continue;
        ++i;
    }
}
static std::string pub_script_file(const Entity& e) {
    if (e.script.empty()) return "";
    fs::path rel(e.script);
    if (rel.is_absolute()) return rel.string();
    if (!g.projLoaded || g.projRoot.empty()) return "";
    std::error_code ec;
    fs::path inScripts = fs::path(g.projRoot) / "scripts" / rel;
    if (fs::exists(inScripts, ec)) return inScripts.string();
    fs::path atRoot = fs::path(g.projRoot) / rel;
    if (fs::exists(atRoot, ec)) return atRoot.string();
    return inScripts.string();
}
static int pub_index_of(const Entity& e, const std::string& name) {
    for (int i = 0; i < (int)e.pubs.size(); ++i) if (e.pubs[i].name == name) return i;
    return -1;
}
static std::string pub_esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '\\') o += "\\\\";
        else if (c == ';') o += "\\s";
        else if (c == ':') o += "\\c";
        else if (c == '|') o += "\\p";
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else o.push_back(c);
    }
    return o;
}
static std::string pub_unesc(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            if (n == 's') o.push_back(';');
            else if (n == 'c') o.push_back(':');
            else if (n == 'p') o.push_back('|');
            else if (n == 'n') o.push_back('\n');
            else if (n == 'r') o.push_back('\r');
            else o.push_back(n);
        } else o.push_back(s[i]);
    }
    return o;
}
static std::string pub_fmt_float(float v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.6g", (double)v);
    return buf;
}
static bool pub_parse_float(const char* t, float& out) {
    if (!t || !*t) return false;
    char* end = nullptr;
    out = std::strtof(t, &end);
    if (end == t || !std::isfinite(out)) return false;
    while (*end == ' ' || *end == '\t') ++end;
    return *end == 0;
}
static std::string pub_encode(const std::vector<Entity::PubVal>& pubs) {
    std::string o;
    for (const Entity::PubVal& p : pubs) {
        if (!o.empty()) o.push_back(';');
        o += pub_esc(p.name);
        o.push_back(':');
        o.push_back(p.type == 1 ? 'b' : p.type == 2 ? 's' : 'f');
        o.push_back(':');
        if (p.type == 1) o += p.b ? "1" : "0";
        else if (p.type == 2) o += pub_esc(p.s);
        else o += pub_fmt_float(p.f);
    }
    return o;
}
static void pub_decode(std::vector<Entity::PubVal>& pubs, const std::string& blob) {
    pubs.clear();
    std::string rec;
    for (size_t i = 0; i <= blob.size(); ++i) {
        bool cut = i == blob.size() || blob[i] == ';';
        if (!cut) { rec.push_back(blob[i]); continue; }
        if (!rec.empty()) {
            int colons = 0;
            size_t a = std::string::npos, b = std::string::npos;
            for (size_t k = 0; k < rec.size(); ++k) {
                if (rec[k] == '\\') { ++k; continue; }
                if (rec[k] == ':') {
                    if (colons == 0) a = k;
                    else if (colons == 1) { b = k; break; }
                    ++colons;
                }
            }
            if (a != std::string::npos && b != std::string::npos && b + 1 <= rec.size()) {
                Entity::PubVal p;
                p.name = pub_unesc(rec.substr(0, a));
                char ty = rec[a + 1];
                std::string val = rec.substr(b + 1);
                if (!p.name.empty() && (ty == 'f' || ty == 'b' || ty == 's')) {
                    if (ty == 'b') { p.type = 1; p.b = val == "1"; }
                    else if (ty == 's') { p.type = 2; p.s = pub_unesc(val); }
                    else {
                        p.type = 0;
                        try { p.f = std::stof(val); } catch (...) { p.f = 0; }
                    }
                    pubs.push_back(p);
                }
            }
        }
        rec.clear();
    }
}

static bool blueprint_shown_values(const std::string& script_file);

extern "C" int engine_pub_scan(int slot) {
    if (!active_slot(slot)) { g_pubDecls.clear(); g_pubScanOk = false; return 0; }
    std::string path = pub_script_file(g.entities[slot]);
    if (path.empty()) { g_pubDecls.clear(); g_pubScanOk = false; return 0; }
    /* A blueprint's values come from the blueprint, so they are here before it is built. */
    if (blueprint_shown_values(path)) { g_pubScanOk = false; return (int)g_pubDecls.size(); }
    std::error_code ec;
    auto when = fs::last_write_time(path, ec);
    if (ec) { g_pubDecls.clear(); g_pubScanOk = false; return 0; }
    if (g_pubScanPath == path && g_pubScanOk && when == g_pubScanTime) return (int)g_pubDecls.size();
    std::ifstream f(path, std::ios::binary);
    if (!f) return 0;
    std::string src((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    pub_scan_source(src);
    g_pubScanPath = path;
    g_pubScanTime = when;
    g_pubScanOk = true;
    return (int)g_pubDecls.size();
}
extern "C" const char* engine_pub_decl_name(int index) {
    g_pubRet = (index >= 0 && index < (int)g_pubDecls.size()) ? g_pubDecls[index].name : "";
    return g_pubRet.c_str();
}
extern "C" int engine_pub_decl_type(int index) {
    if (index < 0 || index >= (int)g_pubDecls.size()) return 0;
    return g_pubDecls[index].type;
}
extern "C" int engine_pub_isset(int slot, int index) {
    if (!active_slot(slot) || index < 0 || index >= (int)g_pubDecls.size()) return 0;
    return pub_index_of(g.entities[slot], g_pubDecls[index].name) >= 0 ? 1 : 0;
}
extern "C" const char* engine_pub_text(int slot, int index) {
    g_pubRet.clear();
    if (index < 0 || index >= (int)g_pubDecls.size()) return g_pubRet.c_str();
    const PubDecl& d = g_pubDecls[index];
    if (active_slot(slot)) {
        int at = pub_index_of(g.entities[slot], d.name);
        if (at >= 0) {
            const Entity::PubVal& p = g.entities[slot].pubs[at];
            if (p.type == 2) g_pubRet = p.s;
            else if (p.type == 1) g_pubRet = p.b ? "1" : "0";
            else g_pubRet = pub_fmt_float(p.f);
            return g_pubRet.c_str();
        }
    }
    if (d.type == 2) g_pubRet = d.s;
    else if (d.type == 1) g_pubRet = d.b ? "1" : "0";
    else g_pubRet = pub_fmt_float(d.f);
    return g_pubRet.c_str();
}
static int pub_text_status(int slot, int index, const char* text, float& fv, std::string& sv) {
    if (!active_slot(slot) || !text || index < 0 || index >= (int)g_pubDecls.size()) return 0;
    const PubDecl& d = g_pubDecls[index];
    const Entity& e = g.entities[slot];
    int at = pub_index_of(e, d.name);
    if (d.type == 0) {
        if (!pub_parse_float(text, fv)) return 0;
        if (at >= 0 && e.pubs[at].type == 0 && e.pubs[at].f == fv) return 1;
        return 2;
    }
    if (d.type != 2) return 0;
    sv = text;
    if (at >= 0 && e.pubs[at].type == 2 && e.pubs[at].s == sv) return 1;
    return 2;
}
extern "C" int engine_pub_text_ok(int slot, int index, const char* text) {
    float fv = 0;
    std::string sv;
    return pub_text_status(slot, index, text, fv, sv);
}
extern "C" int engine_pub_set_text(int slot, int index, const char* text) {
    float fv = 0;
    std::string sv;
    int st = pub_text_status(slot, index, text, fv, sv);
    if (st != 2) return st;
    const PubDecl& d = g_pubDecls[index];
    Entity& e = g.entities[slot];
    int at = pub_index_of(e, d.name);
    if (at < 0) { e.pubs.push_back({}); at = (int)e.pubs.size() - 1; e.pubs[at].name = d.name; }
    e.pubs[at].type = d.type;
    if (d.type == 0) e.pubs[at].f = fv;
    else e.pubs[at].s = sv;
    return 2;
}
extern "C" int engine_pub_bool(int slot, int index) {
    if (index < 0 || index >= (int)g_pubDecls.size()) return 0;
    const PubDecl& d = g_pubDecls[index];
    if (d.type != 1) return 0;
    if (active_slot(slot)) {
        int at = pub_index_of(g.entities[slot], d.name);
        if (at >= 0 && g.entities[slot].pubs[at].type == 1) return g.entities[slot].pubs[at].b ? 1 : 0;
    }
    return d.b ? 1 : 0;
}
extern "C" void engine_pub_set_bool(int slot, int index, int v) {
    if (!active_slot(slot) || index < 0 || index >= (int)g_pubDecls.size()) return;
    const PubDecl& d = g_pubDecls[index];
    if (d.type != 1) return;
    Entity& e = g.entities[slot];
    int at = pub_index_of(e, d.name);
    if (at < 0) { e.pubs.push_back({}); at = (int)e.pubs.size() - 1; e.pubs[at].name = d.name; }
    e.pubs[at].type = 1;
    e.pubs[at].b = v ? 1 : 0;
}
extern "C" void engine_pub_unset(int slot, int index) {
    if (!active_slot(slot) || index < 0 || index >= (int)g_pubDecls.size()) return;
    Entity& e = g.entities[slot];
    int at = pub_index_of(e, g_pubDecls[index].name);
    if (at >= 0) e.pubs.erase(e.pubs.begin() + at);
}
extern "C" void engine_pub_copy(int dst, int src) {
    if (!active_slot(dst) || !active_slot(src) || dst == src) return;
    g.entities[dst].pubs = g.entities[src].pubs;
}
extern "C" float engine_pub_float(const char* name, float fallback) {
    if (!name || !active_slot(g.selfSlot)) return fallback;
    int at = pub_index_of(g.entities[g.selfSlot], name);
    if (at < 0 || g.entities[g.selfSlot].pubs[at].type != 0) return fallback;
    return g.entities[g.selfSlot].pubs[at].f;
}
extern "C" int engine_pub_switch(const char* name, int fallback) {
    if (!name || !active_slot(g.selfSlot)) return fallback ? 1 : 0;
    int at = pub_index_of(g.entities[g.selfSlot], name);
    if (at < 0 || g.entities[g.selfSlot].pubs[at].type != 1) return fallback ? 1 : 0;
    return g.entities[g.selfSlot].pubs[at].b ? 1 : 0;
}
extern "C" const char* engine_pub_string(const char* name, const char* fallback) {
    g_pubRet = fallback ? fallback : "";
    if (!name || !active_slot(g.selfSlot)) return g_pubRet.c_str();
    int at = pub_index_of(g.entities[g.selfSlot], name);
    if (at < 0 || g.entities[g.selfSlot].pubs[at].type != 2) return g_pubRet.c_str();
    g_pubRet = g.entities[g.selfSlot].pubs[at].s;
    return g_pubRet.c_str();
}

/* ---- Scene settings (gravity, sky, clouds, weather, fog, shadows, ...) ----
   One writer and one reader, shared by the scene file and by undo, which
   keeps a copy of these lines to put back. */
static void scene_settings_write(std::ostream& f) {
    f << "GRAVITY " << g.gravityX << " " << g.gravityY << "\n";
    f << "PPM " << g.pixelsPerMeter << "\n";
    f << "CLEAR " << g.clearR << " " << g.clearG << " " << g.clearB << "\n";
    f << "FOV " << g.sceneFov << "\n";
    if (g.skyMode == 1) f << "SKY sunset\n";
    else if (g.skyMode == 2) f << "SKY night\n";
    else if (g.skyMode == 4) f << "SKY solid\n";
    else if (g.skyMode == 5) f << "SKY live\n";
    else if (g.skyMode == 3) {
        f << "SKY custom";
        for (int i = 0; i < 6; ++i) f << (i ? "|" : " ") << g.skyFace[i];
        f << "\n";
    } else f << "SKY day\n";
    env_save_header(f);
    players_settings_save(f);
    looks_settings_save(f);
}

static void scene_settings_reset() {
    g.gravityX = 0.0f;
    g.gravityY = 980.0f;
    g.pixelsPerMeter = 50.0f;
    g.clearR = 28; g.clearG = 32; g.clearB = 40;
    g.sceneFov = 60.0f;
    g.skyMode = 4;
    for (int i = 0; i < 6; ++i) g.skyFace[i].clear();
    env_reset();
    players_settings_reset();
    looks_settings_reset();
}

/* 1 when the line was a scene setting (and is now applied). */
static int scene_settings_line(const std::string& line) {
    if (env_try_load_line(line)) return 1;
    if (players_settings_line(line)) return 1;
    if (looks_settings_line(line)) return 1;
    if (line.rfind("GRAVITY ", 0) == 0) {
        std::istringstream gs(line.substr(8));
        gs >> g.gravityX >> g.gravityY;
        return 1;
    }
    if (line.rfind("PPM ", 0) == 0) {
        try { g.pixelsPerMeter = std::stof(line.substr(4)); } catch (...) {}
        if (g.pixelsPerMeter < 1.0f) g.pixelsPerMeter = 50.0f;
        if (g.pixelsPerMeter > 400.0f) g.pixelsPerMeter = 400.0f;
        return 1;
    }
    if (line.rfind("CLEAR ", 0) == 0) {
        std::istringstream cs(line.substr(6));
        int cr = 28, cg = 32, cb = 40;
        cs >> cr >> cg >> cb;
        engine_scene_set_clear(cr, cg, cb);
        return 1;
    }
    if (line.rfind("FOV ", 0) == 0) {
        float deg = 60.0f;
        try { deg = std::stof(line.substr(4)); } catch (...) {}
        engine_scene_set_fov(deg);
        return 1;
    }
    if (line.rfind("SKY ", 0) == 0) {
        std::string rest = line.substr(4);
        if (rest.rfind("custom", 0) == 0) {
            g.skyMode = 3;
            std::string faces = rest.size() > 7 ? rest.substr(7) : "";
            auto parts = split_pipe(faces);
            for (int i = 0; i < 6 && i < (int)parts.size(); ++i) g.skyFace[i] = parts[i];
        } else if (rest == "sunset") g.skyMode = 1;
        else if (rest == "night") g.skyMode = 2;
        else if (rest == "solid") g.skyMode = 4;
        else if (rest == "live") g.skyMode = 5;
        else g.skyMode = 0;
        return 1;
    }
    return 0;
}

/* Undo snapshots of settings carry the project's UI themes after a marker
   line, so a theme edit undoes in order with everything else. */
static const char* const kUndoThemesMark = "\x01UI_THEMES\n";

static std::string scene_settings_text() {
    std::ostringstream o;
    scene_settings_write(o);
    o << kUndoThemesMark << ui_theme_text();
    return o.str();
}

static void scene_settings_apply(const std::string& text) {
    size_t mark = text.find(kUndoThemesMark);
    scene_settings_reset();
    std::istringstream in(text.substr(0, mark));
    std::string line;
    while (std::getline(in, line)) scene_settings_line(line);
    if (mark != std::string::npos) ui_theme_apply_text(text.substr(mark + strlen(kUndoThemesMark)));
}

static void recover_scene_saved(const char* path, const std::string& text);
static void recover_scene_loaded(const char* path);
/* Set while a scene is read from a copy: the file whose baked light it uses. */
static std::string g_sceneLightFrom;

/* The whole scene as its file has it. */
static std::string scene_text() {
    std::ostringstream f;
    f << "EYESCIRE_SCENE 9\n";
    f << "NEXT_ID " << g.nextEntityId << "\n";
    scene_settings_write(f);
    if (g.render3d) f << "RENDER 3D\n";
    for (const Entity& live : g.entities) {
        if (!live.active) continue;
        Entity bare;
        if (live.poseOn) { bare = live; pose_off(bare); }
        const Entity& e = live.poseOn ? bare : live;
        int parentId = 0;
        if (e.parentSlot >= 0 && active_slot(e.parentSlot))
            parentId = g.entities[e.parentSlot].id;
        f << "ENTITY " << e.id << "|" << pipe_esc(e.name) << "|" << pipe_esc(e.kind) << "|"
          << e.x << "|" << e.y << "|" << e.w << "|" << e.h << "|"
          << e.r << "|" << e.g << "|" << e.b << "|"
          << pipe_esc(e.sprite) << "|" << pipe_esc(e.text) << "|" << pipe_esc(e.script) << "|"
          << parentId << "|" << e.rotDeg << "|"
          << (e.isCamera ? 1 : 0) << "|"
          << (e.hasBody ? 1 : 0) << "|" << e.bodyType << "|"
          << e.density << "|" << e.friction << "|" << e.restitution << "|"
          << e.gravityScale << "|" << (e.fixedRotation ? 1 : 0) << "|"
          << e.z << "|" << e.depth << "|" << pipe_esc(e.model) << "|"
          << e.lightIntensity << "|" << e.lightRange << "|"
          << e.lightAngle << "|" << e.lightTilt << "|"
          << (e.visible ? 1 : 0) << "|"
          << (e.hierExpanded ? 1 : 0) << "|"
          << e.btnHover.r << "|" << e.btnHover.g << "|" << e.btnHover.b << "|" << e.btnHover.custom << "|"
          << e.btnPress.r << "|" << e.btnPress.g << "|" << e.btnPress.b << "|" << e.btnPress.custom << "|"
          << e.btnToggle << "|" << e.btnToggled << "|"
          << e.btnOn.r << "|" << e.btnOn.g << "|" << e.btnOn.b << "|" << e.btnOn.custom << "|"
          << e.btnOnHover.r << "|" << e.btnOnHover.g << "|" << e.btnOnHover.b << "|" << e.btnOnHover.custom << "|"
          << e.a << "|" << pipe_esc(e.btnScript) << "|" << pipe_esc(e.btnFn) << "|" << e.hitbox << "|"
          << e.uiValue << "|" << e.rotX << "|" << e.rotY << "|"
          << pipe_esc(e.sound) << "|" << (e.soundLoop ? 1 : 0) << "|" << e.soundRange << "|"
          << e.emitRate << "|" << e.emitLife << "|" << e.emitSpeed << "|"
          << e.emitSpread << "|" << e.emitSize << "|" << (e.emitHD ? 1 : 0) << "|"
          << pipe_esc(pub_encode(e.pubs)) << "|" << e.aa << "|"
          << pipe_esc(e.texAlbedo) << "|" << pipe_esc(e.texNormal) << "|" << pipe_esc(e.texRough) << "|"
          << pipe_esc(e.texMetal) << "|" << pipe_esc(e.texHeight) << "|" << pipe_esc(e.texAO) << "|"
          << e.matRough << "|" << e.matMetal << "|" << e.matBump << "|" << e.matTile << "|"
          << e.fontPx << "|" << e.fontOx << "|" << e.fontOy << "|"
          << e.uiRadius << "|" << e.uiBorder << "|" << e.uiAlign << "|"
          << e.uiShadow << "|" << e.uiText << "|" << (e.pixel ? 1 : 0) << "|"
          << e.animFps << "|" << (e.animLoop ? 1 : 0) << "|"
          << e.animCols << "|" << e.animRows << "|" << pipe_esc(e.animFrames) << "|"
          << pipe_esc(e.animMotion) << "|" << pipe_esc(e.animHover) << "|" << (e.ccd ? 1 : 0) << "|"
          << e.emisR << "|" << e.emisG << "|" << e.emisB << "|" << e.emisStr << "|"
          << e.emisLight << "|" << pipe_esc(e.texEmissive) << "|"
          << e.waterClarity << "|" << e.waterWave << "|" << e.waterSpeed << "|"
          << e.waterFlowDir << "|" << e.waterFlow << "|"
          << e.scatterOn << "|" << e.grassDensity << "|" << e.grassHeight << "|"
          << e.flowerMix << "|" << e.dryMix << "|" << e.rockDensity << "|" << e.rockSize << "|"
          << scatter_mask_encode(e.scatterMask) << "|"
          << e.giStrength << "|" << e.giLive << "|" << e.giDetail << "|" << e.giShow << "|"
          << e.treeSpecies << "|" << e.treeLook << "|" << e.treeLeaves << "|"
          << e.forestTrees << "|" << e.forestBushes << "|" << e.forestSize << "|" << e.forestKind << "|"
          << scatter_mask_encode(e.forestMask) << "|"
          << e.fogDensity << "|" << e.fogEdge << "|"
          << e.lightShadow << "|" << e.lightSoft << "|"
          << e.trailShape << "|" << e.trailBeam << "|" << e.trailLife << "|" << e.trailWidth << "|"
          << e.trailTaper << "|" << e.trailEndR << "|" << e.trailEndG << "|" << e.trailEndB << "|"
          << e.trailEndA << "|" << e.trailGlow << "|" << e.trailLit << "|" << e.trailMinSpeed << "|"
          << e.trailSoft << "|" << e.trailLength << "|" << pipe_esc(e.trailTarget) << "|"
          << e.terrDetail << "|" << e.terrSeed << "|" << e.terrStyle << "|" << e.terrRough << "|"
          << e.terrScale << "|" << e.terrErode << "|" << e.terrRockSlope << "|" << e.terrSandLevel << "|"
          << e.terrSnowLevel << "|" << e.terrDirt << "|" << e.terrTile << "|"
          << pipe_esc(e.terrTex[0]) << "|" << pipe_esc(e.terrTex[1]) << "|" << pipe_esc(e.terrTex[2]) << "|"
          << pipe_esc(e.terrTex[3]) << "|" << pipe_esc(e.terrTex[4]) << "|"
          << (e.kind == "terrain" ? terr_encode_heights(e) : std::string()) << "|"
          << (e.kind == "terrain" ? terr_encode_paint(e) : std::string()) << "|"
          << e.waterDeepR << "|" << e.waterDeepG << "|" << e.waterDeepB << "|"
          << e.waterVis << "|" << e.waterCaustic << "|" << e.waterBend << "|"
          << e.waterFoam << "|" << e.waterFoamW << "|" << e.waterWet << "|"
          << e.waterOcean << "|" << e.waterWind << "|" << e.waterSize << "|"
          << e.buoyancy << "|" << e.waterDrag << "|"
          << e.waterSplash << "|" << e.waterRipple << "|"
          << e.matSurface << "|" << e.matDepth << "|" << e.matWear << "|" << e.matTint << "|"
          << e.glass << "|" << e.glassFrost << "|" << e.glassBend << "|" << e.glassTint << "|"
          << e.glassBreak << "|" << e.glassStrength << "|" << e.glassShards << "|" << e.glassStay << "|"
          << e.waterClearOn << "|"
          << e.navCell << "|" << e.navRadius << "|" << e.navHeight << "|" << e.navStep << "|"
          << e.navSlope << "|" << e.navShow << "|" << e.navLive << "|" << e.navAgent << "|"
          << e.navSpeed << "|" << e.navTurn << "|" << e.navStop << "|" << e.navAvoid << "|"
          << e.navFace << "|" << e.navRouteMode << "|" << e.navWait << "|" << e.navAuto << "|"
          << pipe_esc(e.navRoute) << "|" << pipe_esc(e.navFollow) << "|"
          << e.senseOn << "|" << e.senseView << "|" << e.senseRange << "|" << e.senseHear << "|"
          << e.senseReact << "|" << e.senseNotice << "|" << e.senseSearch << "|"
          << pipe_esc(e.senseWatch) << "|"
          << e.uiAnchorX << "|" << e.uiAnchorY << "|" << e.uiLayout << "|" << e.uiGap << "|"
          << e.uiPad << "|" << e.uiLayAlign << "|" << e.uiCols << "|" << e.uiFill << "|" << e.uiScroll << "|"
          << e.uiNine << "|" << e.uiNineL << "|" << e.uiNineR << "|" << e.uiNineT << "|" << e.uiNineB << "|"
          << e.uiGradDir << "|" << e.uiGrad2 << "|" << e.uiTxtOutline << "|" << e.uiTxtOutlineC << "|"
          << e.uiTxtFx << "|" << e.uiTxtFxC << "|" << e.uiTxtFxSize << "|" << e.uiGlow << "|" << e.uiGlowC << "|"
          << e.uiOwnFill << "|" << pipe_esc(e.uiTheme) << "|" << pipe_esc(e.uiFont) << "|"
          << e.uiInFx << "|" << e.uiInMs << "|" << e.uiInEase << "|" << e.uiOutFx << "|" << e.uiOutMs << "|"
          << e.uiOutEase << "|" << e.uiAnimDist << "|" << e.uiScreen << "|" << e.uiClickAct << "|"
          << pipe_esc(e.uiClickArg) << "|" << pipe_esc(e.uiFirstFocus) << "|" << pipe_esc(e.uiNavU) << "|"
          << pipe_esc(e.uiNavD) << "|" << pipe_esc(e.uiNavL) << "|" << pipe_esc(e.uiNavR) << "|"
          << e.uiDialog << "|" << e.uiDisabled << "|" << pipe_esc(e.uiOptions) << "|"
          << pipe_esc(e.uiTooltip) << "|" << pipe_esc(e.uiImgHover) << "|" << pipe_esc(e.uiImgPress) << "|"
          << pipe_esc(e.uiImgOff) << "|" << pipe_esc(e.uiIcon) << "|"
          << e.uiItemCount << "|" << e.uiStackMax << "|" << e.uiRadialKey << "|" << e.uiRadialPad << "|"
          << pipe_esc(e.uiItem) << "|" << pipe_esc(e.uiItemImg) << "|" << pipe_esc(e.uiItemName) << "|"
          << e.animPlay << "|" << pipe_esc(e.animClip) << "|" << e.animRate << "|" << pipe_esc(e.animBone) << "|" << e.motionWait << "|"
          << e.softOn << "|" << e.softness << "|" << e.softWobble << "|"
          << e.clothPin << "|" << e.clothWeight << "|" << e.clothStiff << "|" << e.clothWind << "|" << e.clothFolds << "|"
          << e.keepSaved << "|" << pipe_esc(e.zoneWho) << "|" << pipe_esc(e.zoneTo) << "|" << pipe_esc(e.zoneIn) << "|" << pipe_esc(e.zoneOut) << "|" << e.zoneOnce << "|"
          << pipe_esc(e.fx) << "|" << e.fxAuto << "|" << e.fxAmount << "|" << e.fxScale << "|" << e.player << "|"
          << pipe_esc(e.look) << "|" << e.lookFade << "\n";
    }
    return f.str();
}

extern "C" int engine_scene_save(const char* path) {
    OS_PATH(path);
    if (!path) return 0;
    const std::string text = scene_text();
    if (!write_file_safe(path, text)) return 0;
    recover_scene_saved(path, text);
    gi_save_sidecar(path);
    return 1;
}

extern "C" int engine_scene_load(const char* path) {
    OS_PATH(path);
    if (!path) return 0;
    std::error_code ec;
    if (!fs::exists(path, ec)) return 0;
    auto bytes = content_read_bytes(path);
    if (bytes.empty()) {
        auto raw = content_crypt::read_raw(path);
        if (content_crypt::looks_encrypted(raw)) return 0;
    }
    std::string text(bytes.begin(), bytes.end());
    std::istringstream f(text);
    /* If Play physics is live, tear down the old world (Box2D or Jolt) before
       clearing entities so we can rebuild for the target scene's 2D/3D mode. */
    bool physWasRunning = jolt_active() || (g.physWorld != nullptr);
    if (physWasRunning) engine_physics_end();
    engine_tilemap_destroy();
    engine_entity_clear_all();
    /* reset scene gravity to the default; a GRAVITY line overrides it */
    scene_settings_reset();
    g.render3d = false;
    g_settingsBaseOk = false;
    glass_on_scene_load();
    ++g_probeSerial;
    ++g_giSerial;
    gi_load_sidecar(g_sceneLightFrom.empty() ? std::string(path) : g_sceneLightFrom);
    recover_scene_loaded(path);
    std::string line;
    int header_ok = 0;
    int scene_ver = 0;
    struct PendingParent { int slot; int parentId; };
    std::vector<PendingParent> pending;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (line.rfind("EYESCIRE_SCENE", 0) == 0) {
            header_ok = 1;
            if (line.size() > 15) { try { scene_ver = std::stoi(line.substr(15)); } catch (...) {} }
            continue;
        }
        if (scene_settings_line(line)) continue;
        if (line.rfind("NEXT_ID ", 0) == 0) {
            try { g.nextEntityId = std::stoi(line.substr(8)); } catch (...) {}
            continue;
        }
        if (line.rfind("RENDER ", 0) == 0) {
            g.render3d = line.substr(7) == "3D";
            continue;
        }
        if (line.rfind("ENTITY ", 0) == 0) {
            auto parts = (scene_ver >= 9) ? split_pipe_escaped(line.substr(7)) : split_pipe(line.substr(7));
            if (parts.size() < 10) continue;
            for (int si = 0; si < (int)g.entities.size(); ++si) {
                Entity& e = g.entities[si];
                if (e.active) continue;
                e = Entity{};
                e.active = true;
                try { e.id = std::stoi(parts[0]); } catch (...) { e.id = 0; }
                e.name = parts[1];
                e.kind = parts[2];
                /* Older scenes stored the widget type in the name ("panel",
                   "button", ...) with kind "rect". Promote that onto kind so
                   a later rename does not change what the object is. */
                if (e.kind == "rect") {
                    const char* legacy[] = {
                        "empty", "panel", "button", "checkbox", "toggle",
                        "slider", "bar", "field", nullptr
                    };
                    for (int li = 0; legacy[li]; ++li) {
                        if (e.name == legacy[li]) { e.kind = legacy[li]; break; }
                    }
                }
                try { e.x = std::stoi(parts[3]); } catch (...) {}
                try { e.y = std::stoi(parts[4]); } catch (...) {}
                try { e.w = std::stoi(parts[5]); } catch (...) {}
                try { e.h = std::stoi(parts[6]); } catch (...) {}
                try { e.r = std::stoi(parts[7]); } catch (...) {}
                try { e.g = std::stoi(parts[8]); } catch (...) {}
                try { e.b = std::stoi(parts[9]); } catch (...) {}
                if (parts.size() >= 11) e.sprite = parts[10];
                if (parts.size() >= 12) e.text   = parts[11];
                if (parts.size() >= 13) e.script = parts[12];
                if (!e.sprite.empty()) {
                    std::string p = asset_resolve(e.sprite);
                    e.spriteId = engine_image_load(p.c_str());
                }
                if (parts.size() >= 14) {
                    int parentId = 0;
                    try { parentId = std::stoi(parts[13]); } catch (...) {}
                    if (parentId > 0) pending.push_back({ si, parentId });
                }
                if (parts.size() >= 15) {
                    try { e.rotDeg = std::stoi(parts[14]); } catch (...) {}
                }
                if (parts.size() >= 16) {
                    try { e.isCamera = std::stoi(parts[15]) != 0; } catch (...) {}
                } else if (e.kind == "camera") {
                    e.isCamera = true;
                }
                /* scene v6: physics / rigidbody fields */
                if (parts.size() >= 17) { try { e.hasBody = std::stoi(parts[16]) != 0; } catch (...) {} }
                if (parts.size() >= 18) { try { e.bodyType = std::stoi(parts[17]); } catch (...) {} }
                if (parts.size() >= 19) { try { e.density = std::stof(parts[18]); } catch (...) {} }
                if (parts.size() >= 20) { try { e.friction = std::stof(parts[19]); } catch (...) {} }
                if (parts.size() >= 21) { try { e.restitution = std::stof(parts[20]); } catch (...) {} }
                if (parts.size() >= 22) { try { e.gravityScale = std::stof(parts[21]); } catch (...) {} }
                if (parts.size() >= 23) { try { e.fixedRotation = std::stoi(parts[22]) != 0; } catch (...) {} }
                /* scene v7: 3D */
                if (parts.size() >= 24) { try { e.z = std::stoi(parts[23]); } catch (...) {} }
                if (parts.size() >= 25) { try { e.depth = std::stoi(parts[24]); } catch (...) {} }
                if (parts.size() >= 26) e.model = parts[25];
                /* scene v8: lights */
                if (parts.size() >= 27) { try { e.lightIntensity = std::stoi(parts[26]); } catch (...) {} }
                if (parts.size() >= 28) { try { e.lightRange = std::stoi(parts[27]); } catch (...) {} }
                if (parts.size() >= 29) { try { e.lightAngle = std::stoi(parts[28]); } catch (...) {} }
                if (parts.size() >= 30) { try { e.lightTilt = std::stoi(parts[29]); } catch (...) {} }
                if (parts.size() >= 31) { try { e.visible = std::stoi(parts[30]) != 0; } catch (...) {} }
                if (parts.size() >= 32) { try { e.hierExpanded = std::stoi(parts[31]) != 0; } catch (...) {} }
                auto take = [&](int idx, int& dst) {
                    if ((int)parts.size() <= idx) return;
                    try { dst = std::stoi(parts[idx]); } catch (...) {}
                };
                take(32, e.btnHover.r); take(33, e.btnHover.g); take(34, e.btnHover.b); take(35, e.btnHover.custom);
                take(36, e.btnPress.r); take(37, e.btnPress.g); take(38, e.btnPress.b); take(39, e.btnPress.custom);
                take(40, e.btnToggle); take(41, e.btnToggled);
                take(42, e.btnOn.r); take(43, e.btnOn.g); take(44, e.btnOn.b); take(45, e.btnOn.custom);
                take(46, e.btnOnHover.r); take(47, e.btnOnHover.g); take(48, e.btnOnHover.b); take(49, e.btnOnHover.custom);
                take(50, e.a);
                if (parts.size() >= 52) e.btnScript = parts[51];
                if (parts.size() >= 53) e.btnFn = parts[52];
                if (parts.size() >= 54) {
                    try { e.hitbox = std::stoi(parts[53]); } catch (...) {}
                    if (e.hitbox < 0) e.hitbox = 0;
                    if (e.hitbox > 5) e.hitbox = 5;
                }
                if (parts.size() >= 55) {
                    try { e.uiValue = std::stoi(parts[54]); } catch (...) {}
                    if (e.uiValue < 0) e.uiValue = 0;
                    if (e.uiValue > 100) e.uiValue = 100;
                }
                if (parts.size() >= 56) { try { e.rotX = wrap360(std::stoi(parts[55])); } catch (...) {} }
                if (parts.size() >= 57) { try { e.rotY = wrap360(std::stoi(parts[56])); } catch (...) {} }
                if (parts.size() >= 58) e.sound = parts[57];
                if (parts.size() >= 59) { try { e.soundLoop = std::stoi(parts[58]) != 0; } catch (...) {} }
                if (parts.size() >= 60) {
                    try { e.soundRange = std::stoi(parts[59]); } catch (...) {}
                    if (e.soundRange < 50) e.soundRange = 50;
                    if (e.soundRange > 20000) e.soundRange = 20000;
                }
                if (parts.size() >= 61) { try { e.emitRate = std::stoi(parts[60]); } catch (...) {} }
                if (parts.size() >= 62) { try { e.emitLife = std::stoi(parts[61]); } catch (...) {} }
                if (parts.size() >= 63) { try { e.emitSpeed = std::stoi(parts[62]); } catch (...) {} }
                if (parts.size() >= 64) { try { e.emitSpread = std::stoi(parts[63]); } catch (...) {} }
                if (parts.size() >= 65) { try { e.emitSize = std::stoi(parts[64]); } catch (...) {} }
                if (parts.size() >= 66) { try { e.emitHD = std::stoi(parts[65]) != 0; } catch (...) {} }
                if (parts.size() >= 67) pub_decode(e.pubs, parts[66]);
                if (parts.size() >= 68) {
                    try { e.aa = std::stoi(parts[67]); } catch (...) {}
                    if (e.aa > 0) e.aa = 1;
                    else if (e.aa < 0) e.aa = -1;
                    else e.aa = 0;
                }
                if (parts.size() >= 69) e.texAlbedo = parts[68];
                if (parts.size() >= 70) e.texNormal = parts[69];
                if (parts.size() >= 71) e.texRough = parts[70];
                if (parts.size() >= 72) e.texMetal = parts[71];
                if (parts.size() >= 73) e.texHeight = parts[72];
                if (parts.size() >= 74) e.texAO = parts[73];
                if (parts.size() >= 75) {
                    try { e.matRough = std::stoi(parts[74]); } catch (...) {}
                    if (e.matRough < 0) e.matRough = 0;
                    if (e.matRough > 100) e.matRough = 100;
                }
                if (parts.size() >= 76) {
                    try { e.matMetal = std::stoi(parts[75]); } catch (...) {}
                    if (e.matMetal < 0) e.matMetal = 0;
                    if (e.matMetal > 100) e.matMetal = 100;
                }
                if (parts.size() >= 77) {
                    try { e.matBump = std::stoi(parts[76]); } catch (...) {}
                    if (e.matBump < 0) e.matBump = 0;
                    if (e.matBump > 200) e.matBump = 200;
                }
                if (parts.size() >= 78) {
                    try { e.matTile = std::stoi(parts[77]); } catch (...) {}
                    if (e.matTile < 1) e.matTile = 1;
                    if (e.matTile > 32) e.matTile = 32;
                }
                if (parts.size() >= 79) {
                    try { e.fontPx = std::stoi(parts[78]); } catch (...) {}
                    if (e.fontPx < 0) e.fontPx = 0;
                    if (e.fontPx > 512) e.fontPx = 512;
                }
                if (parts.size() >= 80) {
                    try { e.fontOx = std::stoi(parts[79]); } catch (...) {}
                }
                if (parts.size() >= 81) {
                    try { e.fontOy = std::stoi(parts[80]); } catch (...) {}
                }
                if (e.fontOx < -100000) e.fontOx = -100000;
                if (e.fontOx > 100000) e.fontOx = 100000;
                if (e.fontOy < -100000) e.fontOy = -100000;
                if (e.fontOy > 100000) e.fontOy = 100000;
                if (parts.size() >= 82) {
                    try { e.uiRadius = std::stoi(parts[81]); } catch (...) {}
                }
                if (parts.size() >= 83) {
                    try { e.uiBorder = std::stoi(parts[82]); } catch (...) {}
                }
                if (parts.size() >= 84) {
                    try { e.uiAlign = std::stoi(parts[83]); } catch (...) {}
                }
                if (parts.size() >= 85) {
                    try { e.uiShadow = std::stoi(parts[84]); } catch (...) {}
                }
                if (parts.size() >= 86) {
                    try { e.uiText = std::stoi(parts[85]); } catch (...) {}
                }
                if (e.uiRadius < -1) e.uiRadius = -1;
                if (e.uiRadius > 64) e.uiRadius = 64;
                if (e.uiBorder < -1) e.uiBorder = -1;
                if (e.uiBorder > 16) e.uiBorder = 16;
                if (e.uiAlign < 0) e.uiAlign = 0;
                if (e.uiAlign > 8) e.uiAlign = 8;
                if (e.uiShadow < 0) e.uiShadow = 0;
                if (e.uiShadow > 2) e.uiShadow = 2;
                if (e.uiText < -1) e.uiText = -1;
                if (parts.size() >= 87) {
                    try { e.pixel = std::stoi(parts[86]) ? 1 : 0; } catch (...) {}
                }
                if (parts.size() >= 88) {
                    try { e.animFps = anim_clamp_fps(std::stoi(parts[87])); } catch (...) {}
                }
                if (parts.size() >= 89) {
                    try { e.animLoop = std::stoi(parts[88]) ? 1 : 0; } catch (...) {}
                }
                if (parts.size() >= 90) {
                    try { e.animCols = anim_clamp_grid(std::stoi(parts[89])); } catch (...) {}
                }
                if (parts.size() >= 91) {
                    try { e.animRows = anim_clamp_grid(std::stoi(parts[90])); } catch (...) {}
                }
                if (parts.size() >= 92) e.animFrames = anim_clean_list(parts[91].c_str());
                if (parts.size() >= 93) e.animMotion = parts[92];
                if (parts.size() >= 94) e.animHover = motion_clean(parts[93].c_str());
                if (parts.size() >= 95) { try { e.ccd = std::stoi(parts[94]) != 0; } catch (...) {} }
                {
                    auto ival = [&](size_t i, int& out, int lo, int hi) {
                        if (parts.size() <= i) return;
                        try { out = std::clamp(std::stoi(parts[i]), lo, hi); } catch (...) {}
                    };
                    ival(95, e.emisR, 0, 255);
                    ival(96, e.emisG, 0, 255);
                    ival(97, e.emisB, 0, 255);
                    ival(98, e.emisStr, 0, 1000);
                    ival(99, e.emisLight, 0, 1);
                    if (parts.size() >= 101) e.texEmissive = parts[100];
                    ival(101, e.waterClarity, 0, 100);
                    ival(102, e.waterWave, 0, 100);
                    ival(103, e.waterSpeed, 0, 100);
                    ival(104, e.waterFlowDir, 0, 359);
                    ival(105, e.waterFlow, 0, 100);
                    ival(106, e.scatterOn, 0, 1);
                    ival(107, e.grassDensity, 0, 100);
                    ival(108, e.grassHeight, 0, 100);
                    ival(109, e.flowerMix, 0, 100);
                    ival(110, e.dryMix, 0, 100);
                    ival(111, e.rockDensity, 0, 100);
                    ival(112, e.rockSize, 0, 100);
                    if (parts.size() >= 114) e.scatterMask = scatter_mask_decode(parts[113]);
                    e.scatterRev = ++g_scatterRevSeq;
                    ival(114, e.giStrength, 0, 300);
                    ival(115, e.giLive, 0, 1);
                    ival(116, e.giDetail, 1, 3);
                    ival(117, e.giShow, 0, 1);
                    ival(118, e.treeSpecies, 0, 4);
                    ival(119, e.treeLook, 0, 3);
                    ival(120, e.treeLeaves, 0, 100);
                    ival(121, e.forestTrees, 0, 100);
                    ival(122, e.forestBushes, 0, 100);
                    ival(123, e.forestSize, 0, 100);
                    ival(124, e.forestKind, 0, 3);
                    if (parts.size() >= 126) e.forestMask = scatter_mask_decode(parts[125]);
                    ival(126, e.fogDensity, 0, 100);
                    ival(127, e.fogEdge, 0, 100);
                    ival(128, e.lightShadow, -1, 1);
                    ival(129, e.lightSoft, 0, 400);
                    for (int t = 0; t < 14; ++t) {
                        int lo = 0, hi = 0;
                        int* f = trail_field(si, t, &lo, &hi);
                        if (f) ival(130 + t, *f, lo, hi);
                    }
                    if (parts.size() >= 145) e.trailTarget = parts[144];
                    ival(145, e.terrDetail, 0, 3);
                    ival(146, e.terrSeed, 0, 999999);
                    ival(147, e.terrStyle, 0, 5);
                    ival(148, e.terrRough, 0, 100);
                    ival(149, e.terrScale, 0, 100);
                    ival(150, e.terrErode, 0, 100);
                    ival(151, e.terrRockSlope, 5, 85);
                    ival(152, e.terrSandLevel, 0, 100);
                    ival(153, e.terrSnowLevel, 0, 100);
                    ival(154, e.terrDirt, 0, 100);
                    ival(155, e.terrTile, 1, 200);
                    for (int l = 0; l < 5; ++l) if (parts.size() > (size_t)(156 + l)) e.terrTex[l] = parts[156 + l];
                    if (e.kind == "terrain") {
                        if (parts.size() > 161 && terr_decode_heights(e, parts[161]))
                            terr_decode_paint(e, parts.size() > 162 ? parts[162] : std::string());
                        else
                            terr_generate(e);
                        terr_touch(e, true);
                    }
                    ival(163, e.waterDeepR, 0, 255);
                    ival(164, e.waterDeepG, 0, 255);
                    ival(165, e.waterDeepB, 0, 255);
                    ival(166, e.waterVis, 1, 100);
                    ival(167, e.waterCaustic, 0, 100);
                    ival(168, e.waterBend, 0, 100);
                    ival(169, e.waterFoam, 0, 100);
                    ival(170, e.waterFoamW, 0, 100);
                    ival(171, e.waterWet, 0, 1);
                    ival(172, e.waterOcean, 0, 1);
                    ival(173, e.waterWind, 0, 359);
                    ival(174, e.waterSize, 0, 100);
                    ival(175, e.buoyancy, 0, 200);
                    ival(176, e.waterDrag, 0, 100);
                    ival(177, e.waterSplash, 0, 100);
                    ival(178, e.waterRipple, 0, 100);
                    ival(179, e.matSurface, 0, kSurfaceCount - 1);
                    ival(180, e.matDepth, 0, 100);
                    ival(181, e.matWear, 0, 100);
                    ival(182, e.matTint, 0, 100);
                    ival(183, e.glass, 0, 1);
                    ival(184, e.glassFrost, 0, 100);
                    ival(185, e.glassBend, 0, 100);
                    ival(186, e.glassTint, 0, 100);
                    ival(187, e.glassBreak, 0, 1);
                    ival(188, e.glassStrength, 0, 100);
                    ival(189, e.glassShards, 0, 100);
                    ival(190, e.glassStay, 2, 120);
                    ival(191, e.waterClearOn, 0, 1);
                    for (int t = 0; t < 16; ++t) {
                        int lo = 0, hi = 0;
                        int* f = nav_field(si, t, &lo, &hi);
                        if (f) ival(192 + t, *f, lo, hi);
                    }
                    if (parts.size() > 208) e.navRoute = parts[208];
                    if (parts.size() > 209) e.navFollow = parts[209];
                    for (int t = 0; t < 7; ++t) {
                        int lo = 0, hi = 0;
                        int* f = sense_field(si, t, &lo, &hi);
                        if (f) ival(210 + t, *f, lo, hi);
                    }
                    if (parts.size() > 217) e.senseWatch = parts[217];
                    for (int t = 0; t < 9; ++t) {
                        int lo = 0, hi = 0;
                        int* f = ui_layout_field(si, t, &lo, &hi);
                        if (f) ival(218 + t, *f, lo, hi);
                    }
                    for (int t = 0; t < 15; ++t) {
                        int lo = 0, hi = 0;
                        int* f = ui_style_field(si, t, &lo, &hi);
                        if (f) ival(227 + t, *f, lo, hi);
                    }
                    if (parts.size() > 242) e.uiTheme = parts[242];
                    if (parts.size() > 243) e.uiFont = parts[243];
                    for (int t = 0; t < 9; ++t) {
                        int lo = 0, hi = 0;
                        int* f = ui_behave_field(si, t, &lo, &hi);
                        if (f) ival(244 + t, *f, lo, hi);
                    }
                    for (int t = 0; t < 6; ++t)
                        if ((int)parts.size() > 253 + t) {
                            std::string* sf = ui_behave_text(si, t);
                            if (sf) *sf = parts[253 + t];
                        }
                    for (int t = 0; t < 2; ++t) {
                        int lo = 0, hi = 0;
                        int* f = ui_widget_field(si, t, &lo, &hi);
                        if (f) ival(259 + t, *f, lo, hi);
                    }
                    for (int t = 0; t < 6; ++t)
                        if ((int)parts.size() > 261 + t) {
                            std::string* sf = ui_widget_text(si, t);
                            if (sf) *sf = parts[261 + t];
                        }
                    for (int t = 2; t < 6; ++t) {
                        int lo = 0, hi = 0;
                        int* f = ui_widget_field(si, t, &lo, &hi);
                        if (f) ival(265 + t, *f, lo, hi);
                    }
                    for (int t = 6; t < 9; ++t)
                        if ((int)parts.size() > 265 + t) {
                            std::string* sf = ui_widget_text(si, t);
                            if (sf) *sf = parts[265 + t];
                        }
                    ival(274, e.animPlay, 0, 2);
                    if (parts.size() > 275) e.animClip = parts[275];
                    ival(276, e.animRate, -500, 500);
                    if (parts.size() > 277) e.animBone = parts[277];
                    ival(278, e.motionWait, 0, 1);
                    ival(279, e.softOn, 0, 1);
                    ival(280, e.softness, 0, 100);
                    ival(281, e.softWobble, 0, 100);
                    ival(282, e.clothPin, 0, 4);
                    ival(283, e.clothWeight, 0, 100);
                    ival(284, e.clothStiff, 0, 100);
                    ival(285, e.clothWind, 0, 200);
                    ival(286, e.clothFolds, 0, 100);
                    ival(287, e.keepSaved, 0, 1);
                    if (parts.size() > 292) {
                        e.zoneWho = parts[288]; e.zoneTo = parts[289]; e.zoneIn = parts[290]; e.zoneOut = parts[291];
                    }
                    ival(292, e.zoneOnce, 0, 1);
                    if (parts.size() > 293) e.fx = parts[293];
                    ival(294, e.fxAuto, 0, 1);
                    ival(295, e.fxAmount, 0, 1000);
                    ival(296, e.fxScale, 5, 2000);
                    ival(297, e.player, 0, 4);
                    if (parts.size() > 298) e.look = parts[298];
                    ival(299, e.lookFade, 0, 100);
                }
                /* Older files stored the label size in the box height, and
                   widget captions as 60% of that height. Keep that look, then
                   later resizes only change the box. */
                if (e.fontPx < 6) e.fontPx = seed_font_px(e.kind, e.h);
                if (e.emitRate < 0) e.emitRate = 0;
                if (e.emitRate > 200) e.emitRate = 200;
                if (e.emitLife < 50) e.emitLife = 50;
                if (e.emitLife > 10000) e.emitLife = 10000;
                if (e.emitSpeed < 0) e.emitSpeed = 0;
                if (e.emitSpeed > 2000) e.emitSpeed = 2000;
                if (e.emitSpread < 0) e.emitSpread = 0;
                if (e.emitSpread > 180) e.emitSpread = 180;
                if (e.emitSize < 2) e.emitSize = 2;
                if (e.emitSize > 256) e.emitSize = 256;
                e.emitHD = e.emitHD ? 1 : 0;
                e.btnHover.r = clamp_ch(e.btnHover.r); e.btnHover.g = clamp_ch(e.btnHover.g); e.btnHover.b = clamp_ch(e.btnHover.b);
                e.btnPress.r = clamp_ch(e.btnPress.r); e.btnPress.g = clamp_ch(e.btnPress.g); e.btnPress.b = clamp_ch(e.btnPress.b);
                e.btnOn.r = clamp_ch(e.btnOn.r); e.btnOn.g = clamp_ch(e.btnOn.g); e.btnOn.b = clamp_ch(e.btnOn.b);
                e.btnOnHover.r = clamp_ch(e.btnOnHover.r); e.btnOnHover.g = clamp_ch(e.btnOnHover.g); e.btnOnHover.b = clamp_ch(e.btnOnHover.b);
                e.a = clamp_ch(e.a);
                e.btnHover.custom = e.btnHover.custom ? 1 : 0;
                e.btnPress.custom = e.btnPress.custom ? 1 : 0;
                e.btnOn.custom = e.btnOn.custom ? 1 : 0;
                e.btnOnHover.custom = e.btnOnHover.custom ? 1 : 0;
                e.btnToggle = e.btnToggle ? 1 : 0;
                e.btnToggled = e.btnToggled ? 1 : 0;
                if (e.id >= g.nextEntityId) g.nextEntityId = e.id + 1;
                break;
            }
        }
    }
    for (auto& pp : pending) {
        int ps = engine_entity_find_by_id(pp.parentId);
        if (ps >= 0) engine_entity_set_parent(pp.slot, ps);
    }
    part_reset();
    env_apply_day();
    players_scene();
    sfx_on_scene_loaded();
    g_gamePaused = 0;
    r3d::ent_maps_invalidate();
    /* Keep active_scene in sync when a script or tool calls engine_scene_load
       on one of the project's scenes (ignoring temp snapshots). */
    if (header_ok && g.projLoaded && !g.projScenes.empty()) {
        std::error_code ec2;
        fs::path loaded = fs::weakly_canonical(fs::path(path), ec2);
        if (ec2) loaded = fs::path(path).lexically_normal();
        for (int i = 0; i < (int)g.projScenes.size(); ++i) {
            std::error_code ec3;
            fs::path rawCand = fs::path(g.projRoot) / g.projScenes[i];
            fs::path cand = fs::weakly_canonical(rawCand, ec3);
            if (ec3) cand = rawCand.lexically_normal();
            std::error_code ec4;
            bool match = fs::equivalent(loaded, cand, ec4);
            if (ec4) match = (loaded.generic_string() == cand.generic_string());
            if (match) {
                g.projActiveScene = i;
                break;
            }
        }
    }
    if (physWasRunning && header_ok) engine_physics_begin();
    ui_behave_scene_loaded();
    save_scene_hook();
    return header_ok;
}

/* ============================================================ */
/*  File system helpers                                         */
/* ============================================================ */

extern "C" int engine_fs_make_dir(const char* path) {
    OS_PATH(path);
    if (!path) return 0;
    if (ext_sandboxed_active() && !ext_path_in_project(path)) {
        ext_block("engine_fs_make_dir outside project");
        return 0;
    }
    std::error_code ec;
    fs::create_directories(path, ec);
    return ec ? 0 : 1;
}

static bool dll_running(const char* path);

extern "C" int engine_fs_exists(const char* path) {
    OS_PATH(path);
    if (!path) return 0;
    /* asked for every script of every object, each frame: one that is running is there */
    if (dll_running(path)) return 1;
    std::error_code ec;
    return fs::exists(path, ec) ? 1 : 0;
}

extern "C" int engine_fs_is_dir(const char* path) {
    OS_PATH(path);
    if (!path) return 0;
    std::error_code ec;
    return fs::is_directory(path, ec) ? 1 : 0;
}

extern "C" long long engine_fs_mtime(const char* path) {
    OS_PATH(path);
    if (!path) return 0;
    std::error_code ec;
    auto t = fs::last_write_time(path, ec);
    if (ec) return 0;
    return (long long)t.time_since_epoch().count();
}

/* Listing a folder entry by entry used to walk the folder from the start
   for every entry, every frame. A listing is kept per folder and read again
   only when the folder changes (or at the start of a listing, where no
   change notice can be had). */
namespace {
struct FsListCache {
    std::string dir;
    std::vector<std::string> names;
#ifdef _WIN32
    HANDLE watch = INVALID_HANDLE_VALUE;
#endif
    bool valid = false;
    unsigned use = 0;
};
FsListCache g_fsLists[8];
unsigned g_fsListUse = 0;

void fs_list_fill(FsListCache& c) {
    c.names.clear();
    std::error_code ec;
    if (!fs::is_directory(c.dir, ec)) { c.valid = true; return; }
    for (auto& entry : fs::directory_iterator(c.dir, ec)) {
        if (ec) break;
        c.names.push_back(entry.path().filename().string());
    }
    c.valid = true;
}
} // namespace

extern "C" const char* engine_fs_list(const char* dir, int i) {
    OS_PATH(dir);
    if (!dir || i < 0) return nullptr;
    FsListCache* c = nullptr;
    for (FsListCache& e : g_fsLists) if (e.valid && e.dir == dir) { c = &e; break; }
    if (!c) {
        /* reuse the least recently used slot */
        c = &g_fsLists[0];
        for (FsListCache& e : g_fsLists) if (e.use < c->use) c = &e;
#ifdef _WIN32
        if (c->watch != INVALID_HANDLE_VALUE) FindCloseChangeNotification(c->watch);
        c->watch = INVALID_HANDLE_VALUE;
#endif
        c->dir = dir;
        c->valid = false;
    }
    c->use = ++g_fsListUse;
    if (!c->valid) {
#ifdef _WIN32
        std::wstring wd = fs::path(c->dir).wstring();
        c->watch = FindFirstChangeNotificationW(wd.c_str(), FALSE,
                                                FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME);
#endif
        fs_list_fill(*c);
    } else if (i == 0) {
#ifdef _WIN32
        bool stale = c->watch == INVALID_HANDLE_VALUE;
        if (!stale && WaitForSingleObject(c->watch, 0) == WAIT_OBJECT_0) {
            stale = true;
            if (!FindNextChangeNotification(c->watch)) {
                FindCloseChangeNotification(c->watch);
                c->watch = INVALID_HANDLE_VALUE;
            }
        }
        if (stale) fs_list_fill(*c);
#else
        fs_list_fill(*c);
#endif
    }
    if (i >= (int)c->names.size()) return nullptr;
    g_fsListEntry = c->names[(size_t)i];
    return g_fsListEntry.c_str();
}

extern "C" int engine_fs_copy_file(const char* src, const char* dst) {
    OS_PATH(src); OS_PATH(dst);
    if (!src || !dst) return 0;
    if (ext_sandboxed_active() && !ext_path_in_project(dst)) {
        ext_block("engine_fs_copy_file outside project");
        return 0;
    }
    std::error_code ec;
    fs::path d = dst;
    if (d.has_parent_path()) fs::create_directories(d.parent_path(), ec);
    fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
    return ec ? 0 : 1;
}

extern "C" int engine_fs_copy_tree(const char* src, const char* dst) {
    OS_PATH(src); OS_PATH(dst);
    if (ext_block("engine_fs_copy_tree")) return 0;
    if (!src || !dst) return 0;
    std::error_code ec;
    if (!fs::exists(src, ec)) return 0;
    fs::create_directories(dst, ec);
    fs::copy(src, dst,
             fs::copy_options::recursive |
             fs::copy_options::overwrite_existing,
             ec);
    return ec ? 0 : 1;
}

extern "C" double engine_fs_tree_size(const char* path) {
    OS_PATH(path);
    double sum = 0;
    std::error_code ec;
    if (!path) return 0;
    for (fs::recursive_directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code bad;
        const auto n = it->is_regular_file(bad) ? it->file_size(bad) : 0;
        if (!bad) sum += (double)n;
    }
    return sum;
}
extern "C" int engine_fs_remove_tree(const char* path) {
    OS_PATH(path);
    if (ext_block("engine_fs_remove_tree")) return 0;
    if (!path) return 0;
    std::error_code ec;
    fs::path p(path);
    /* A folder open in Explorer (or in use by a browser or a terminal) is only
       marked for deletion and keeps its name until that handle closes, so
       making it again and copying into it fails. Move it aside under a
       hidden name first; the name is then free at once and the old copy goes
       away when the other program lets go of it. */
    if (fs::is_directory(p, ec)) {
        fs::path parent = p.parent_path();
        std::string base = p.filename().string();
        if (!parent.empty() && !base.empty()) {
            for (int i = 0; i < 16; ++i) {
                fs::path aside = parent / ("." + base + ".old-" + std::to_string((unsigned long long)std::time(nullptr)) + "-" + std::to_string(i));
                if (fs::exists(aside, ec)) continue;
                std::error_code rec;
                fs::rename(p, aside, rec);
                if (!rec) {
                    fs::remove_all(aside, ec);
                    return 1;
                }
                break;
            }
        }
    }
    ec.clear();
    fs::remove_all(p, ec);
    return ec ? 0 : 1;
}

extern "C" int engine_fs_remove_file(const char* path) {
    OS_PATH(path);
    if (ext_block("engine_fs_remove_file")) return 0;
    if (!path) return 0;
    std::error_code ec;
    fs::remove(path, ec);
    return ec ? 0 : 1;
}

static std::string settings_file_path() {
    if (g.projLoaded && !g.projRoot.empty())
        return (fs::path(g.projRoot) / "settings.cfg").string();
    return (fs::path(engine_exe_dir()) / "settings.cfg").string();
}

static int parse_setting_int(const std::string& line, const char* key, int def) {
    const size_t klen = std::strlen(key);
    if (line.size() <= klen || line.compare(0, klen, key) != 0) return def;
    try { return std::stoi(line.substr(klen)); } catch (...) { return def; }
}

extern "C" int engine_settings_load() {
    std::string path = settings_file_path();
    std::ifstream f(path, std::ios::binary);
    if (!f) return 0;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        g.settingsRes        = parse_setting_int(line, "res=", g.settingsRes);
        g.settingsFullscreen = parse_setting_int(line, "fullscreen=", g.settingsFullscreen);
        g.settingsMusic      = parse_setting_int(line, "music=", g.settingsMusic);
        g.settingsSfx        = parse_setting_int(line, "sfx=", g.settingsSfx);
        g.settingsParallax   = parse_setting_int(line, "parallax=", g.settingsParallax);
        g.settingsAutosave   = parse_setting_int(line, "autosave=", g.settingsAutosave);
        g.settingsUiScale    = parse_setting_int(line, "uiscale=", g.settingsUiScale);
    }
    return 1;
}

extern "C" void engine_settings_save(int res, int fullscreen, int music, int sfx,
                                     int parallax, int autosave, int uiscale) {
    g.settingsRes = res;
    g.settingsFullscreen = fullscreen;
    g.settingsMusic = music;
    g.settingsSfx = sfx;
    g.settingsParallax = parallax;
    g.settingsAutosave = autosave;
    g.settingsUiScale = uiscale;

    std::string path = settings_file_path();
    std::ostringstream f;
    f << "res=" << res << "\n"
      << "fullscreen=" << fullscreen << "\n"
      << "music=" << music << "\n"
      << "sfx=" << sfx << "\n"
      << "parallax=" << parallax << "\n"
      << "autosave=" << autosave << "\n"
      << "uiscale=" << uiscale << "\n";
    write_file_safe(path, f.str(), false);
}

extern "C" int engine_settings_res() { return g.settingsRes; }
extern "C" int engine_settings_fullscreen() { return g.settingsFullscreen; }
extern "C" int engine_settings_music() { return g.settingsMusic; }
extern "C" int engine_settings_sfx() { return g.settingsSfx; }
extern "C" int engine_settings_parallax() { return g.settingsParallax; }
extern "C" int engine_settings_autosave() { return g.settingsAutosave; }
extern "C" int engine_settings_uiscale() { return g.settingsUiScale; }

static std::string worlds_root_dir() {
    if (g.projLoaded && !g.projRoot.empty())
        return (fs::path(g.projRoot) / "worlds").string();
    return (fs::path(engine_exe_dir()) / "worlds").string();
}

static std::string default_world_folder_name(int n) {
    return "World " + std::to_string(n);
}

extern "C" void engine_worlds_refresh() {
    g.worldNames.clear();
    std::string root = worlds_root_dir();
    std::error_code ec;
    fs::create_directories(root, ec);
    if (!fs::is_directory(root, ec)) return;
    for (auto& entry : fs::directory_iterator(root, ec)) {
        if (ec) break;
        if (!entry.is_directory()) continue;
        g.worldNames.push_back(entry.path().filename().string());
    }
    std::sort(g.worldNames.begin(), g.worldNames.end());
}

extern "C" int engine_worlds_count() {
    return (int)g.worldNames.size();
}

extern "C" const char* engine_worlds_name(int i) {
    if (i < 0 || i >= (int)g.worldNames.size()) return "";
    g.worldScratch = g.worldNames[(size_t)i];
    return g.worldScratch.c_str();
}

extern "C" const char* engine_worlds_path(int i) {
    if (i < 0 || i >= (int)g.worldNames.size()) return "";
    g.worldScratch = (fs::path(worlds_root_dir()) / g.worldNames[(size_t)i]).string();
    return g.worldScratch.c_str();
}

static char g_editName[48] = "";
static char g_editSeed[48] = "";
static int  g_editFocus = 0;
static int  g_editActive = 0;

static std::string sanitize_world_folder_name(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (char c : in) {
        if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|')
            continue;
        if (c >= 32 && c < 127) out.push_back(c);
    }
    while (!out.empty() && (out.front() == ' ' || out.front() == '.')) out.erase(out.begin());
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    if (out.empty()) out = "World";
    if (out.size() > 40) out.resize(40);
    return out;
}

static bool write_world_cfg(const fs::path& dir, const std::string& display_name,
                            int size_idx, int diff_idx, int evil_idx, const char* seed) {
    fs::path cfg = dir / "world.cfg";
    FILE* f = nullptr;
    if (fopen_s(&f, cfg.string().c_str(), "wb") != 0 || !f) return false;
    fprintf(f, "name=%s\nsize=%d\ndifficulty=%d\ntheme=%d\n",
            display_name.c_str(), size_idx, diff_idx, evil_idx);
    if (seed && seed[0]) fprintf(f, "seed=%s\n", seed);
    else fprintf(f, "seed=random\n");
    fclose(f);
    return true;
}

static int worlds_index_of_name(const std::string& folder) {
    for (int i = 0; i < (int)g.worldNames.size(); ++i) {
        if (g.worldNames[(size_t)i] == folder) return i;
    }
    return -1;
}

extern "C" int engine_worlds_create_named(const char* name, int size_idx, int diff_idx,
                                          int evil_idx, const char* seed) {
    if (size_idx < 0) size_idx = 0;
    if (size_idx > 2) size_idx = 2;
    if (diff_idx < 0) diff_idx = 0;
    if (diff_idx > 3) diff_idx = 3;
    if (evil_idx < 0) evil_idx = 0;
    if (evil_idx > 3) evil_idx = 3;

    std::string base = sanitize_world_folder_name(name ? name : "");
    std::string root = worlds_root_dir();
    std::error_code ec;
    fs::create_directories(root, ec);

    std::string folder = base;
    for (int attempt = 0; attempt < 99; ++attempt) {
        fs::path path = fs::path(root) / folder;
        if (!fs::exists(path, ec)) {
            fs::create_directories(path, ec);
            if (ec) return -1;
            write_world_cfg(path, base, size_idx, diff_idx, evil_idx, seed);
            engine_worlds_refresh();
            int idx = worlds_index_of_name(folder);
            if (idx >= 0) return idx;
            return (int)g.worldNames.size() - 1;
        }
        folder = base + " " + std::to_string(attempt + 2);
    }
    return -1;
}

extern "C" int engine_worlds_create() {
    for (int n = 1; n <= 99; ++n) {
        std::string name = default_world_folder_name(n);
        fs::path path = fs::path(worlds_root_dir()) / name;
        std::error_code ec;
        if (!fs::exists(path, ec)) {
            return engine_worlds_create_named(name.c_str(), 1, 0, 0, nullptr);
        }
    }
    return -1;
}

extern "C" int engine_worlds_create_from_edit(int size_idx, int diff_idx, int evil_idx) {
    return engine_worlds_create_named(g_editName, size_idx, diff_idx, evil_idx, g_editSeed);
}

extern "C" void engine_edit_clear() { g_editName[0] = '\0'; }

extern "C" void engine_edit_set(const char* s) {
    if (!s) { g_editName[0] = '\0'; return; }
    strncpy_s(g_editName, s, 47);
    g_editName[47] = '\0';
}

extern "C" const char* engine_edit_text() { return g_editName; }

extern "C" void engine_edit_clear_seed() { g_editSeed[0] = '\0'; }

extern "C" const char* engine_edit_seed_text() { return g_editSeed; }

extern "C" void engine_edit_focus(int slot) {
    if (slot == 1) g_editFocus = 1;
    else g_editFocus = 0;
}

extern "C" void engine_edit_active(int on) { g_editActive = on ? 1 : 0; }

extern "C" int engine_edit_text_width() { return engine_text_width(g_editName); }

extern "C" void engine_edit_poll() {
    if (!g_editActive) return;
    char* buf = g_editFocus ? g_editSeed : g_editName;
    int c = 0;
    while ((c = engine_typed_pop()) != 0) {
        size_t len = strlen(buf);
        if (c == 8 || c == 127) {
            if (len > 0) buf[len - 1] = '\0';
            continue;
        }
        if (c == 13 || c == 27) continue;
        if (c >= 32 && c < 127 && len < 47) {
            buf[len] = (char)c;
            buf[len + 1] = '\0';
        }
    }
}

extern "C" int engine_worlds_delete(int i) {
    if (i < 0 || i >= (int)g.worldNames.size()) return 0;
    fs::path path = fs::path(worlds_root_dir()) / g.worldNames[(size_t)i];
    std::error_code ec;
    fs::remove_all(path, ec);
    if (ec) return 0;
    engine_worlds_refresh();
    return 1;
}

static std::string players_root_dir() {
    if (g.projLoaded && !g.projRoot.empty())
        return (fs::path(g.projRoot) / "players").string();
    return (fs::path(engine_exe_dir()) / "players").string();
}

static std::string default_player_folder_name(int n) {
    return "Player " + std::to_string(n);
}

static std::string sanitize_player_folder_name(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (char c : in) {
        if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|')
            continue;
        if (c >= 32 && c < 127) out.push_back(c);
    }
    while (!out.empty() && (out.front() == ' ' || out.front() == '.')) out.erase(out.begin());
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    if (out.empty()) out = "Player";
    if (out.size() > 40) out.resize(40);
    return out;
}

static int g_editHair = 0;
static int g_editShirt = 0;
static int g_editPants = 0;
static int g_editHat = 0;
static int g_editAcc = 3;
static int g_editSkinRgb = 0xFFA276;
static int g_editHairRgb = 0x9C4126;
static int g_editShirtRgb = 0x37AB4C;
static int g_editPantsRgb = 0xFF8C23;
static int g_editHatRgb = 0xDCB430;
static int g_editAccRgb = 0xA86C34;
static int g_editUndershirtRgb = 0xA0B4D7;
static int g_editShoesRgb = 0x322A28;

static int clamp_look(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static const int kOldSkinRgb[] = { 0xFFA276, 0xD89458, 0x985C38, 0xFFC494 };
static const int kOldHairRgb[] = { 0x9C4126, 0xE4C448, 0x2A201C, 0xE4E4EC, 0xC44030, 0x20A4B0 };
static const int kOldShirtRgb[] = { 0x37AB4C, 0x3870C4, 0xC43838, 0xE8E8EE, 0x383444, 0xD4A42C };
static const int kOldPantsRgb[] = { 0xFF8C23, 0x3054A0, 0x28282E, 0x307C38 };

static EngineState::PlayerLook read_player_look(const fs::path& dir) {
    EngineState::PlayerLook look{};
    fs::path cfg = dir / "player.cfg";
    FILE* f = nullptr;
    if (fopen_s(&f, cfg.string().c_str(), "rb") != 0 || !f) return look;
    int old_skin = -1;
    int has_skin_rgb = 0;
    int has_hair_rgb = 0;
    int has_shirt_rgb = 0;
    int has_pants_rgb = 0;
    int has_under_rgb = 0;
    int has_shoes_rgb = 0;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        int v = 0;
        if (sscanf_s(line, "skin_rgb=%d", &v) == 1) { look.skin_rgb = v; has_skin_rgb = 1; }
        else if (sscanf_s(line, "hair_rgb=%d", &v) == 1) { look.hair_rgb = v; has_hair_rgb = 1; }
        else if (sscanf_s(line, "shirt_rgb=%d", &v) == 1) { look.shirt_rgb = v; has_shirt_rgb = 1; }
        else if (sscanf_s(line, "pants_rgb=%d", &v) == 1) { look.pants_rgb = v; has_pants_rgb = 1; }
        else if (sscanf_s(line, "undershirt_rgb=%d", &v) == 1) { look.undershirt_rgb = v; has_under_rgb = 1; }
        else if (sscanf_s(line, "shoes_rgb=%d", &v) == 1) { look.shoes_rgb = v; has_shoes_rgb = 1; }
        else if (sscanf_s(line, "hat_rgb=%d", &v) == 1) look.hat_rgb = v;
        else if (sscanf_s(line, "acc_rgb=%d", &v) == 1) look.acc_rgb = v;
        else if (sscanf_s(line, "skin=%d", &v) == 1) old_skin = v;
        else if (sscanf_s(line, "hair=%d", &v) == 1) look.hair = v;
        else if (sscanf_s(line, "shirt=%d", &v) == 1) look.shirt = v;
        else if (sscanf_s(line, "pants=%d", &v) == 1) look.pants = v;
        else if (sscanf_s(line, "hat=%d", &v) == 1) look.hat = v;
        else if (sscanf_s(line, "acc=%d", &v) == 1) look.acc = v;
    }
    fclose(f);
    if (!has_skin_rgb && old_skin >= 0) {
        look.skin_rgb = kOldSkinRgb[clamp_look(old_skin, 0, 3)];
    }
    if (!has_hair_rgb) {
        look.hair_rgb = kOldHairRgb[clamp_look(look.hair, 0, 5)];
        look.hair = 0;
    }
    if (!has_shirt_rgb) {
        look.shirt_rgb = kOldShirtRgb[clamp_look(look.shirt, 0, 5)];
        look.shirt = 0;
    }
    if (!has_pants_rgb) {
        look.pants_rgb = kOldPantsRgb[clamp_look(look.pants, 0, 3)];
        look.pants = 0;
    }
    if (!has_under_rgb) look.undershirt_rgb = 0xA0B4D7;
    if (!has_shoes_rgb) look.shoes_rgb = 0x322A28;
    look.hair = clamp_look(look.hair, 0, 5);
    look.shirt = clamp_look(look.shirt, 0, 3);
    look.pants = clamp_look(look.pants, 0, 3);
    look.hat = clamp_look(look.hat, 0, 4);
    look.acc = clamp_look(look.acc, 0, 4);
    return look;
}

static bool write_player_cfg(const fs::path& dir, const std::string& display_name,
                             const EngineState::PlayerLook& look) {
    fs::path cfg = dir / "player.cfg";
    FILE* f = nullptr;
    if (fopen_s(&f, cfg.string().c_str(), "wb") != 0 || !f) return false;
    fprintf(f,
            "name=%s\nhair=%d\nshirt=%d\npants=%d\nhat=%d\nacc=%d\n"
            "skin_rgb=%d\nhair_rgb=%d\nshirt_rgb=%d\npants_rgb=%d\nhat_rgb=%d\nacc_rgb=%d\n"
            "undershirt_rgb=%d\nshoes_rgb=%d\n",
            display_name.c_str(), look.hair, look.shirt, look.pants, look.hat, look.acc,
            look.skin_rgb, look.hair_rgb, look.shirt_rgb, look.pants_rgb, look.hat_rgb, look.acc_rgb,
            look.undershirt_rgb, look.shoes_rgb);
    fclose(f);
    return true;
}

static int players_index_of_name(const std::string& folder) {
    for (int i = 0; i < (int)g.playerNames.size(); ++i) {
        if (g.playerNames[(size_t)i] == folder) return i;
    }
    return -1;
}

extern "C" void engine_players_refresh() {
    g.playerNames.clear();
    g.playerLooks.clear();
    std::string root = players_root_dir();
    std::error_code ec;
    fs::create_directories(root, ec);
    if (!fs::is_directory(root, ec)) return;
    for (auto& entry : fs::directory_iterator(root, ec)) {
        if (ec) break;
        if (!entry.is_directory()) continue;
        g.playerNames.push_back(entry.path().filename().string());
    }
    std::sort(g.playerNames.begin(), g.playerNames.end());
    g.playerLooks.resize(g.playerNames.size());
    for (size_t i = 0; i < g.playerNames.size(); ++i) {
        g.playerLooks[i] = read_player_look(fs::path(root) / g.playerNames[i]);
    }
}

extern "C" int engine_players_count() {
    return (int)g.playerNames.size();
}

extern "C" const char* engine_players_name(int i) {
    if (i < 0 || i >= (int)g.playerNames.size()) return "";
    g.playerScratch = g.playerNames[(size_t)i];
    return g.playerScratch.c_str();
}

extern "C" const char* engine_players_path(int i) {
    if (i < 0 || i >= (int)g.playerNames.size()) return "";
    g.playerScratch = (fs::path(players_root_dir()) / g.playerNames[(size_t)i]).string();
    return g.playerScratch.c_str();
}

extern "C" int engine_players_create_named(const char* name) {
    std::string base = sanitize_player_folder_name(name ? name : "");
    std::string root = players_root_dir();
    std::error_code ec;
    fs::create_directories(root, ec);

    std::string folder = base;
    for (int attempt = 0; attempt < 99; ++attempt) {
        fs::path path = fs::path(root) / folder;
        if (!fs::exists(path, ec)) {
            fs::create_directories(path, ec);
            if (ec) return -1;
            EngineState::PlayerLook look;
            look.hair = clamp_look(g_editHair, 0, 5);
            look.shirt = clamp_look(g_editShirt, 0, 3);
            look.pants = clamp_look(g_editPants, 0, 3);
            look.hat = clamp_look(g_editHat, 0, 4);
            look.acc = clamp_look(g_editAcc, 0, 4);
            look.skin_rgb = g_editSkinRgb;
            look.hair_rgb = g_editHairRgb;
            look.shirt_rgb = g_editShirtRgb;
            look.pants_rgb = g_editPantsRgb;
            look.hat_rgb = g_editHatRgb;
            look.acc_rgb = g_editAccRgb;
            look.undershirt_rgb = g_editUndershirtRgb;
            look.shoes_rgb = g_editShoesRgb;
            write_player_cfg(path, base, look);
            engine_players_refresh();
            int idx = players_index_of_name(folder);
            if (idx >= 0) return idx;
            return (int)g.playerNames.size() - 1;
        }
        folder = base + " " + std::to_string(attempt + 2);
    }
    return -1;
}

extern "C" int engine_players_create() {
    for (int n = 1; n <= 99; ++n) {
        std::string name = default_player_folder_name(n);
        fs::path path = fs::path(players_root_dir()) / name;
        std::error_code ec;
        if (!fs::exists(path, ec)) {
            return engine_players_create_named(name.c_str());
        }
    }
    return -1;
}

extern "C" int engine_players_create_from_edit() {
    return engine_players_create_named(g_editName);
}

extern "C" void engine_edit_set_look(int hair, int shirt, int pants, int hat, int acc) {
    g_editHair = hair;
    g_editShirt = shirt;
    g_editPants = pants;
    g_editHat = hat;
    g_editAcc = acc;
}

extern "C" void engine_edit_set_look_rgb(int skin_rgb, int hair_rgb, int shirt_rgb, int pants_rgb, int hat_rgb, int acc_rgb, int undershirt_rgb, int shoes_rgb) {
    g_editSkinRgb = skin_rgb;
    g_editHairRgb = hair_rgb;
    g_editShirtRgb = shirt_rgb;
    g_editPantsRgb = pants_rgb;
    g_editHatRgb = hat_rgb;
    g_editAccRgb = acc_rgb;
    g_editUndershirtRgb = undershirt_rgb;
    g_editShoesRgb = shoes_rgb;
}

extern "C" int engine_players_look(int i, int slot) {
    if (i < 0 || i >= (int)g.playerLooks.size()) return 0;
    const EngineState::PlayerLook& look = g.playerLooks[(size_t)i];
    if (slot == 1) return look.hair;
    if (slot == 2) return look.shirt;
    if (slot == 3) return look.pants;
    if (slot == 4) return look.hat;
    if (slot == 5) return look.acc;
    return 0;
}

extern "C" int engine_players_look_rgb(int i, int slot) {
    if (i < 0 || i >= (int)g.playerLooks.size()) return 0;
    const EngineState::PlayerLook& look = g.playerLooks[(size_t)i];
    if (slot == 0) return look.skin_rgb;
    if (slot == 1) return look.hair_rgb;
    if (slot == 2) return look.shirt_rgb;
    if (slot == 3) return look.pants_rgb;
    if (slot == 4) return look.hat_rgb;
    if (slot == 5) return look.acc_rgb;
    if (slot == 6) return look.undershirt_rgb;
    if (slot == 7) return look.shoes_rgb;
    return 0;
}

extern "C" int engine_players_delete(int i) {
    if (i < 0 || i >= (int)g.playerNames.size()) return 0;
    fs::path path = fs::path(players_root_dir()) / g.playerNames[(size_t)i];
    std::error_code ec;
    fs::remove_all(path, ec);
    if (ec) return 0;
    engine_players_refresh();
    return 1;
}

/* ============================================================ */
/*  Subprocess (used by hot-reload to run NexaC --dll)          */
/* ============================================================ */

/* Runs a command, waits for it, and collects its stdout + stderr in out. */
static int run_command_capture(const char* cmd_line, std::string& out) {
    out.clear();
    if (!cmd_line) return -1;
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{};
    sa.nLength        = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE rp = nullptr, wp = nullptr;
    if (!CreatePipe(&rp, &wp, &sa, 0)) return -1;
    SetHandleInformation(rp, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si{};
    si.cb         = sizeof(si);
    si.dwFlags    = STARTF_USESTDHANDLES;
    si.hStdOutput = wp;
    si.hStdError  = wp;
    si.hStdInput  = GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION pi{};

    std::string cmd = cmd_line;
    BOOL ok = CreateProcessA(
        nullptr, cmd.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wp);
    if (!ok) {
        CloseHandle(rp);
        out = "CreateProcess failed";
        return -1;
    }

    char buf[1024];
    DWORD got = 0;
    while (ReadFile(rp, buf, sizeof(buf), &got, nullptr) && got > 0) {
        out.append(buf, buf + got);
    }
    CloseHandle(rp);

    DWORD code = 1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)code;
#else
    std::string cmd = std::string(cmd_line) + " 2>&1";
    FILE* p = popen(cmd.c_str(), "r");
    if (!p) { out = "popen failed"; return -1; }
    char buf[1024];
    while (size_t got = std::fread(buf, 1, sizeof(buf), p)) {
        out.append(buf, buf + got);
    }
    int st = pclose(p);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
#endif
}

extern "C" int engine_run_command(const char* cmd_line) {
    if (ext_block("engine_run_command")) return -1;
    return run_command_capture(cmd_line, g.lastCmdOutput);
}

/* The same on a worker thread, so the editor keeps drawing (and Windows does
   not call it "Not responding") while NexaC builds a script. Several can run
   at once: engine_run_command_async gives a job number (0 if it could not
   start), engine_command_poll(job) gives -2 while it runs, then its exit
   code once (and engine_last_command_output() its output); -3 for a job
   that is not known. */
struct AsyncCommand {
    std::atomic<int> done{ 0 };
    int code = -1;
    std::string out;
};
/* shared with the (detached) workers, so quitting mid-build is safe */
static std::unordered_map<int, std::shared_ptr<AsyncCommand>> g_asyncCmds;
static int g_asyncNext = 1;

extern "C" int engine_run_command_async(const char* cmd_line) {
    if (ext_block("engine_run_command_async")) return 0;
    if (!cmd_line || g_asyncCmds.size() >= 16) return 0;
    auto job = std::make_shared<AsyncCommand>();
    int id = g_asyncNext++;
    g_asyncCmds[id] = job;
    std::string cmd = cmd_line;
    job::Thread([job, cmd] {
        job->code = run_command_capture(cmd.c_str(), job->out);
        job->done.store(1);
    }).detach();
    return id;
}

extern "C" int engine_command_poll(int job) {
    auto it = g_asyncCmds.find(job);
    if (it == g_asyncCmds.end()) return -3;
    if (!it->second->done.load()) return -2;
    int code = it->second->code;
    g.lastCmdOutput = std::move(it->second->out);
    g_asyncCmds.erase(it);
    return code;
}

extern "C" const char* engine_last_command_output() {
    return g.lastCmdOutput.c_str();
}

extern "C" const char* engine_exe_dir() {
    static std::string cached;
    if (!cached.empty()) return cached.c_str();
    char buf[1024];
    DWORD n = GetModuleFileNameA(nullptr, buf, sizeof(buf));
    if (n == 0) { cached = "."; return cached.c_str(); }
    std::string s(buf, n);
    size_t slash = s.find_last_of("\\/");
    cached = (slash == std::string::npos) ? "." : s.substr(0, slash);
    return cached.c_str();
}

extern "C" const char* engine_engine_lib() {
    static std::string cached;
    if (!cached.empty()) return cached.c_str();
#ifdef _WIN32
    cached = std::string(engine_exe_dir()) + "\\engine.lib";
#else
    cached = std::string(engine_exe_dir()) + "/libengine.so";
#endif
    return cached.c_str();
}

extern "C" const char* engine_engine_dll_path() {
    static std::string cached;
    if (!cached.empty()) return cached.c_str();
#ifdef _WIN32
    cached = std::string(engine_exe_dir()) + "\\engine.dll";
#else
    cached = std::string(engine_exe_dir()) + "/libengine.so";
#endif
    return cached.c_str();
}

extern "C" const char* engine_runtime_exe_path() {
    static std::string cached;
    if (!cached.empty()) return cached.c_str();
#ifdef _WIN32
    cached = std::string(engine_exe_dir()) + "\\EyescirePlayer.exe";
#else
    cached = std::string(engine_exe_dir()) + "/EyescirePlayer";
#endif
    return cached.c_str();
}

extern "C" const char* engine_player_dll_path() {
    static std::string cached;
    if (!cached.empty()) return cached.c_str();
#ifdef _WIN32
    cached = std::string(engine_exe_dir()) + "\\EyescirePlayer.dll";
#else
    cached = std::string(engine_exe_dir()) + "/libEyescirePlayer.so";
#endif
    return cached.c_str();
}

/* ============================================================ */
/*  DLL load + dispatch                                         */
/* ============================================================ */

namespace {

std::string normalize_path(const std::string& p) {
    std::error_code ec;
    auto abs = fs::weakly_canonical(fs::path(p), ec);
    if (ec) return p;
    return abs.string();
}

} // namespace

/* Scripts ask for their DLL every frame. Making the path canonical asks
   the file system each time, so a path already seen is answered from here.
   Cleared whenever a DLL is unloaded. */
static std::unordered_map<std::string, int> g_dllByRaw;

static bool dll_running(const char* path) {
    auto raw = g_dllByRaw.find(path);
    return raw != g_dllByRaw.end() && g.dlls.count(raw->second) != 0;
}

extern "C" int engine_dll_load(const char* path) {
    OS_PATH(path);
    if (ext_block("engine_dll_load")) return 0;
    if (!path) return 0;
    auto raw = g_dllByRaw.find(path);
    if (raw != g_dllByRaw.end() && g.dlls.count(raw->second)) return raw->second;
    std::string norm = normalize_path(path);
    auto it = g.dllByPath.find(norm);
    if (it != g.dllByPath.end()) {
        /* idempotent: return the existing handle. Use engine_dll_reload
           to force a fresh LoadLibraryA. */
        g_dllByRaw[path] = it->second;
        return it->second;
    }
    DllEntry entry;
#ifdef _WIN32
    /* Protected game: decrypt our own encrypted DLL and map it from memory, so
       the plaintext never touches disk. (These ship built with -femulated-tls
       so a from-scratch loader needs no static-TLS support.) Plain third-party
       DLLs fall through to the normal loader below. */
    if (content_is_encrypted(path)) {
        std::vector<uint8_t> bytes = content_read_bytes(path);
        if (bytes.empty()) return 0;
        entry.mem = mem_module::load(bytes.data(), bytes.size());
        content_crypt::wipe(bytes.data(), bytes.size());
        if (!entry.mem)
            engine_log("[content] in-memory load failed; falling back to a temp copy");
    }
#endif
    if (!entry.mem) {
        std::string loadPath = content_resolve_path(path);
        if (loadPath.empty()) return 0;
        entry.real = LoadLibraryA(loadPath.c_str());
        if (!entry.real) return 0;
    }
    int handle = g.nextDllHandle++;
    g.dlls[handle] = entry;
    g.dllByPath[norm] = handle;
    g_dllByRaw[path] = handle;
    /* Secure: re-check this game-code module's in-memory code for runtime patching. */
    engine_content_guard_watch(dll_entry_base(entry));
    return handle;
}

extern "C" int engine_dll_reload(const char* path) {
    OS_PATH(path);
    if (ext_block("engine_dll_reload")) return 0;
    if (!path) return 0;
    std::string norm = normalize_path(path);
    auto it = g.dllByPath.find(norm);
    if (it != g.dllByPath.end()) {
        engine_dll_unload(it->second);
    }
    return engine_dll_load(path);
}

extern "C" void engine_dll_unload(int handle) {
    player_scripts_drop(handle);
    auto it = g.dlls.find(handle);
    if (it == g.dlls.end()) return;
    g_dllByRaw.clear();
    engine_content_guard_unwatch(dll_entry_base(it->second));
    dll_entry_free(it->second);
    g.dlls.erase(it);
    g.dllIsExt.erase(handle);
    g.dllExtFull.erase(handle);
    for (auto p = g.dllByPath.begin(); p != g.dllByPath.end(); ) {
        if (p->second == handle) p = g.dllByPath.erase(p);
        else                     ++p;
    }
}

extern "C" int engine_dll_unload_path(const char* path) {
    OS_PATH(path);
    if (!path || !path[0]) return 0;
    std::string norm = normalize_path(path);
    auto it = g.dllByPath.find(norm);
    if (it == g.dllByPath.end()) return 0;
    engine_dll_unload(it->second);
    return 1;
}

extern "C" void engine_dll_unload_all() {
    /* Keep extension DLLs loaded; play/rebuild only tears down game scripts. */
    std::vector<int> drop;
    for (auto& kv : g.dlls) {
        if (g.dllIsExt.find(kv.first) != g.dllIsExt.end()) continue;
        drop.push_back(kv.first);
    }
    for (int h : drop) engine_dll_unload(h);
}

extern "C" void engine_ext_mark(int handle, int is_extension) {
    if (g.dlls.find(handle) == g.dlls.end()) return;
    if (is_extension) {
        g.dllIsExt[handle] = 1;
        if (g.dllExtFull.find(handle) == g.dllExtFull.end()) g.dllExtFull[handle] = 0;
    } else {
        g.dllIsExt.erase(handle);
        g.dllExtFull.erase(handle);
    }
}

extern "C" void engine_ext_set_trust(int handle, int full_permission) {
    if (g.dllIsExt.find(handle) == g.dllIsExt.end()) return;
    g.dllExtFull[handle] = full_permission ? 1 : 0;
}

extern "C" int engine_ext_get_trust(int handle) {
    if (g.dllIsExt.find(handle) == g.dllIsExt.end()) return -1;
    auto it = g.dllExtFull.find(handle);
    if (it == g.dllExtFull.end()) return 0;
    return it->second ? 1 : 0;
}

extern "C" int engine_ext_is_sandboxed() {
    return ext_sandboxed_active();
}

static void ext_tls_push(int handle) {
    auto it = g.dllIsExt.find(handle);
    if (it == g.dllIsExt.end() || !it->second) {
        g_ext_tls_trust = 0;
        return;
    }
    auto ft = g.dllExtFull.find(handle);
    int full = (ft != g.dllExtFull.end() && ft->second) ? 1 : 0;
    g_ext_tls_trust = full ? 2 : 1;
}

static void ext_tls_pop() {
    g_ext_tls_trust = 0;
}

void engine_bp_share_push(int handle);
void engine_bp_share_pop();

/* The script DLL running right now, so blueprint values an object has not set
   yet can fall back to what that script's Init stored in the shared copy. */
static int g_bpRunHandle = 0;

extern "C" int engine_dll_call(int handle, const char* sym) {
    if (!sym) return 0;
    if (const int p = std::strcmp(sym, "script_init") != 0 ? script_player() : 0)
        if (g.dlls.count(handle) && !g.dllIsExt.count(handle)) handle = player_script(handle, p);
    auto it = g.dlls.find(handle);
    if (it == g.dlls.end()) return 0;
    typedef void (*VoidFn)();
    VoidFn fn = (VoidFn)dll_entry_sym(it->second, sym);
    if (!fn) return 0;
    /* Init runs once with no object, so its Set Value has to land in the shared copy. */
    int init = std::strcmp(sym, "script_init") == 0;
    if (init) engine_bp_share_push(handle);
    int prevRun = g_bpRunHandle;
    g_bpRunHandle = handle;
    ext_tls_push(handle);
    fn();
    ext_tls_pop();
    g_bpRunHandle = prevRun;
    if (init) engine_bp_share_pop();
    return 1;
}

/* Button clicks call a script function with zeros. sig is a string of
   f (float), i (int/bool) and s (string), one character per argument.
   Nexa compiles float parameters as double. Values share one store per
   script DLL so Next/Last buttons see the same TestNum; eng_self is still
   the host object for Self pins. */

extern "C" int engine_dll_call_sig(int handle, const char* sym, const char* sig) {
    auto it = g.dlls.find(handle);
    if (it == g.dlls.end() || !sym) return 0;
    void* raw = dll_entry_sym(it->second, sym);
    if (!raw) return 0;
    engine_bp_share_push(handle);
    struct SharePop { ~SharePop() { engine_bp_share_pop(); } } share_pop;
    ext_tls_push(handle);
    struct ExtPop { ~ExtPop() { ext_tls_pop(); } } ext_pop;
    std::string s = sig ? sig : "";
    const double z = 0.0;
    const int n = 0;
    const char* e = "";
    if (s.empty())            { ((void (*)())raw)(); return 1; }
    if (s == "f")             { ((void (*)(double))raw)(z); return 1; }
    if (s == "ff")            { ((void (*)(double, double))raw)(z, z); return 1; }
    if (s == "fff")           { ((void (*)(double, double, double))raw)(z, z, z); return 1; }
    if (s == "ffff")          { ((void (*)(double, double, double, double))raw)(z, z, z, z); return 1; }
    if (s == "i")             { ((void (*)(int))raw)(n); return 1; }
    if (s == "ii")            { ((void (*)(int, int))raw)(n, n); return 1; }
    if (s == "iii")           { ((void (*)(int, int, int))raw)(n, n, n); return 1; }
    if (s == "iiii")          { ((void (*)(int, int, int, int))raw)(n, n, n, n); return 1; }
    if (s == "s")             { ((void (*)(const char*))raw)(e); return 1; }
    if (s == "ss")            { ((void (*)(const char*, const char*))raw)(e, e); return 1; }
    if (s == "fi")            { ((void (*)(double, int))raw)(z, n); return 1; }
    if (s == "if")            { ((void (*)(int, double))raw)(n, z); return 1; }
    if (s == "ffi")           { ((void (*)(double, double, int))raw)(z, z, n); return 1; }
    if (s == "fif")           { ((void (*)(double, int, double))raw)(z, n, z); return 1; }
    if (s == "iff")           { ((void (*)(int, double, double))raw)(n, z, z); return 1; }
    ((void (*)())raw)();
    return 1;
}

/* ============================================================ */
/*  Project extensions registry                                 */
/* ============================================================ */

static std::string ext_join(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    std::string bb = b;
#ifndef _WIN32
    for (char& c : bb) if (c == '\\') c = '/';
    char sep = '/';
#else
    char sep = '\\';
#endif
    char last = a.back();
    if (last == '\\' || last == '/') return a + bb;
    return a + sep + bb;
}

static std::string ext_json_str(const std::string& src, const char* key) {
    if (!key) return "";
    std::string pat = std::string("\"") + key + "\"";
    size_t k = src.find(pat);
    if (k == std::string::npos) return "";
    k = src.find(':', k + pat.size());
    if (k == std::string::npos) return "";
    k = src.find('"', k + 1);
    if (k == std::string::npos) return "";
    size_t e = src.find('"', k + 1);
    if (e == std::string::npos) return "";
    return src.substr(k + 1, e - (k + 1));
}

static std::string ext_sanitize_id(const std::string& s) {
    std::string out;
    for (char ch : s) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')
            out.push_back(ch);
        if (out.size() >= 48) break;
    }
    if (out.empty()) out = "extension";
    return out;
}

static std::string ext_json_escape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (unsigned char ch : s) {
        if (ch == '"' || ch == '\\') { o.push_back('\\'); o.push_back((char)ch); }
        else if (ch == '\n') o += "\\n";
        else if (ch == '\r') o += "\\r";
        else if (ch == '\t') o += "\\t";
        else if (ch < 0x20) continue;
        else o.push_back((char)ch);
    }
    return o;
}

static int ext_detect_lang(const std::string& dir, std::string& sourceOut) {
    std::error_code ec;
    if (fs::exists(ext_join(dir, "ext.nxa"), ec)) { sourceOut = "ext.nxa"; return 0; }
    if (fs::exists(ext_join(dir, "ext.cpp"), ec)) { sourceOut = "ext.cpp"; return 1; }
    for (auto& fent : fs::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!fent.is_regular_file()) continue;
        auto ext = fent.path().extension().string();
        for (char& c : ext) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (ext == ".nxa") { sourceOut = fent.path().filename().string(); return 0; }
        if (ext == ".cpp") { sourceOut = fent.path().filename().string(); return 1; }
    }
    sourceOut.clear();
    return -1;
}

static std::string ext_detect_blueprint(const std::string& dir) {
    std::error_code ec;
    if (fs::exists(ext_join(dir, "ext.ebp"), ec)) return "ext.ebp";
    for (auto& fent : fs::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!fent.is_regular_file()) continue;
        auto ext = fent.path().extension().string();
        for (char& c : ext) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (ext == ".ebp") return fent.path().filename().string();
    }
    return "";
}

static void ext_load_cfg_into(std::unordered_map<std::string, std::pair<int, int>>& cfg) {
    cfg.clear();
    if (!g.projLoaded) return;
    auto bytes = content_read_bytes(ext_join(g.projRoot, "extensions.cfg"));
    if (bytes.empty()) return;
    std::istringstream f(std::string(bytes.begin(), bytes.end()));
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("EXT ", 0) != 0) continue;
        std::istringstream ss(line.substr(4));
        std::string id;
        int en = 1, full = 0;
        if (!(ss >> id >> en >> full)) continue;
        cfg[id] = { en ? 1 : 0, full ? 1 : 0 };
    }
}

extern "C" void engine_ext_save_cfg() {
    if (!g.projLoaded) return;
    std::ostringstream f;
    f << "# Eyescire extensions.cfg — EXT <id> <enabled 0/1> <full 0/1>\n";
    for (const auto& e : g.exts) {
        f << "EXT " << e.id << " " << (e.enabled ? 1 : 0) << " " << (e.full ? 1 : 0) << "\n";
    }
    write_file_safe(ext_join(g.projRoot, "extensions.cfg"), f.str());
}

extern "C" void engine_ext_rescan() {
    g.exts.clear();
    if (!g.projLoaded || g.projRoot.empty()) return;
    std::unordered_map<std::string, std::pair<int, int>> cfg;
    ext_load_cfg_into(cfg);
    std::string root = ext_join(g.projRoot, "extensions");
    std::error_code ec;
    if (!fs::is_directory(root, ec)) return;
    for (auto& entry : fs::directory_iterator(root, ec)) {
        if (ec) break;
        if (!entry.is_directory()) continue;
        std::string id = ext_sanitize_id(entry.path().filename().string());
        std::string dir = entry.path().string();
        std::string manifest = ext_join(dir, "extension.json");
        EngineState::ExtInfo info;
        info.id = id;
        info.name = id;
        info.version = "1.0";
        info.dllName = id + ".dll";
        if (fs::exists(manifest, ec)) {
            std::ifstream mf(manifest, std::ios::binary);
            std::string body((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
            std::string jid = ext_json_str(body, "id");
            std::string jn = ext_json_str(body, "name");
            std::string jv = ext_json_str(body, "version");
            std::string jd = ext_json_str(body, "dll");
            std::string jdesc = ext_json_str(body, "description");
            std::string jlang = ext_json_str(body, "language");
            std::string jsrc = ext_json_str(body, "source");
            std::string jbp = ext_json_str(body, "blueprint");
            if (!jid.empty()) info.id = ext_sanitize_id(jid);
            if (!jn.empty()) info.name = jn;
            if (!jv.empty()) info.version = jv;
            if (!jd.empty()) info.dllName = jd;
            if (!jdesc.empty()) info.desc = jdesc;
            if (!jsrc.empty()) info.source = jsrc;
            if (!jbp.empty()) info.blueprint = jbp;
            if (jlang == "nexa" || jlang == "nxa") info.lang = 0;
            else if (jlang == "cpp" || jlang == "c++" || jlang == "cxx") info.lang = 1;
        }
        auto cit = cfg.find(info.id);
        if (cit != cfg.end()) {
            info.enabled = cit->second.first;
            info.full = cit->second.second;
        }
#ifndef _WIN32
        info.dllName = fs::path(info.dllName).replace_extension(kScriptBinExt).string();
#endif
        std::string dllAbs = ext_join(dir, info.dllName);
        if (!fs::exists(dllAbs, ec)) {
            /* pick the first library in the folder */
            for (auto& fent : fs::directory_iterator(dir, ec)) {
                if (ec) break;
                if (!fent.is_regular_file()) continue;
                auto ext = fent.path().extension().string();
                for (char& c : ext) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
                if (ext == kScriptBinExt && fent.path().stem().extension() != ".build") {
                    info.dllName = fent.path().filename().string();
                    break;
                }
            }
        }
        if (info.lang < 0 || info.source.empty()) {
            std::string detectedSrc;
            int detected = ext_detect_lang(dir, detectedSrc);
            if (info.lang < 0) info.lang = detected;
            if (info.source.empty()) info.source = detectedSrc;
        }
        if (info.blueprint.empty()) info.blueprint = ext_detect_blueprint(dir);
        g.exts.push_back(info);
    }
}

extern "C" int engine_ext_count() { return (int)g.exts.size(); }

extern "C" const char* engine_ext_id(int i) {
    if (i < 0 || i >= (int)g.exts.size()) return "";
    return g.exts[i].id.c_str();
}
extern "C" const char* engine_ext_name(int i) {
    if (i < 0 || i >= (int)g.exts.size()) return "";
    return g.exts[i].name.c_str();
}
extern "C" const char* engine_ext_version(int i) {
    if (i < 0 || i >= (int)g.exts.size()) return "";
    return g.exts[i].version.c_str();
}
extern "C" const char* engine_ext_desc(int i) {
    if (i < 0 || i >= (int)g.exts.size()) return "";
    return g.exts[i].desc.c_str();
}
extern "C" int engine_ext_enabled(int i) {
    if (i < 0 || i >= (int)g.exts.size()) return 0;
    return g.exts[i].enabled ? 1 : 0;
}
extern "C" int engine_ext_full(int i) {
    if (i < 0 || i >= (int)g.exts.size()) return 0;
    return g.exts[i].full ? 1 : 0;
}
extern "C" int engine_ext_loaded(int i) {
    if (i < 0 || i >= (int)g.exts.size()) return 0;
    return g.exts[i].handle != 0 ? 1 : 0;
}

extern "C" void engine_ext_set_enabled(int i, int enabled) {
    if (i < 0 || i >= (int)g.exts.size()) return;
    g.exts[i].enabled = enabled ? 1 : 0;
    engine_ext_save_cfg();
}

extern "C" void engine_ext_set_full(int i, int full_permission) {
    if (i < 0 || i >= (int)g.exts.size()) return;
    g.exts[i].full = full_permission ? 1 : 0;
    if (g.exts[i].handle != 0) engine_ext_set_trust(g.exts[i].handle, g.exts[i].full);
    engine_ext_save_cfg();
}

extern "C" int engine_ext_install_dll(const char* dll_path) {
    if (!g.projLoaded || !dll_path || !*dll_path) return 0;
    fs::path src(dll_path);
    if (!fs::exists(src)) return 0;
    std::string stem = ext_sanitize_id(src.stem().string());
    std::string dir = ext_join(ext_join(g.projRoot, "extensions"), stem);
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::string dllName = stem + kScriptBinExt;
    std::string dst = ext_join(dir, dllName);
    fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
    if (ec) return 0;
    std::string manifest = ext_join(dir, "extension.json");
    if (!fs::exists(manifest, ec)) {
        std::ofstream mf(manifest, std::ios::binary | std::ios::trunc);
        if (mf) {
            mf << "{\n";
            mf << "  \"id\": \"" << stem << "\",\n";
            mf << "  \"name\": \"" << stem << "\",\n";
            mf << "  \"version\": \"1.0\",\n";
            mf << "  \"dll\": \"" << dllName << "\",\n";
            mf << "  \"description\": \"\"\n";
            mf << "}\n";
        }
    }
    engine_ext_rescan();
    engine_ext_save_cfg();
    return 1;
}

extern "C" int engine_ext_create(const char* id_in, const char* name_in, const char* version_in,
                                 const char* description_in, int lang, int full_permission) {
    if (!g.projLoaded) {
        engine_log("[ext] create failed: no project open");
        return 0;
    }
    std::string id;
    if (id_in) {
        for (char ch : std::string(id_in)) {
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')
                id.push_back(ch);
            if (id.size() >= 48) break;
        }
    }
    if (id.empty()) {
        engine_log("[ext] create failed: id is empty");
        return 0;
    }
    std::string name = (name_in && *name_in) ? name_in : id;
    std::string version = (version_in && *version_in) ? version_in : "1.0";
    std::string desc = description_in ? description_in : "";
    if (lang != 0 && lang != 1) lang = 0;

    std::string dir = ext_join(ext_join(g.projRoot, "extensions"), id);
    std::error_code ec;
    if (fs::exists(dir, ec)) {
        engine_log(("[ext] create failed: folder already exists: " + dir).c_str());
        return 0;
    }
    fs::create_directories(dir, ec);
    if (ec) {
        engine_log(("[ext] create failed: could not make " + dir).c_str());
        return 0;
    }

    std::string dllName = id + ".dll";
    std::string sourceName = (lang == 1) ? "ext.cpp" : "ext.nxa";
    std::string langName = (lang == 1) ? "cpp" : "nexa";

    {
        std::ofstream mf(ext_join(dir, "extension.json"), std::ios::binary | std::ios::trunc);
        if (!mf) {
            engine_log("[ext] create failed: could not write extension.json");
            fs::remove_all(dir, ec);
            return 0;
        }
        mf << "{\n";
        mf << "  \"id\": \"" << ext_json_escape(id) << "\",\n";
        mf << "  \"name\": \"" << ext_json_escape(name) << "\",\n";
        mf << "  \"version\": \"" << ext_json_escape(version) << "\",\n";
        mf << "  \"dll\": \"" << ext_json_escape(dllName) << "\",\n";
        mf << "  \"description\": \"" << ext_json_escape(desc) << "\",\n";
        mf << "  \"language\": \"" << langName << "\",\n";
        mf << "  \"source\": \"" << sourceName << "\"";
        if (lang == 0) mf << ",\n  \"blueprint\": \"ext.ebp\"\n";
        else mf << "\n";
        mf << "}\n";
    }

    if (lang == 1) {
        {
            std::ofstream hf(ext_join(dir, "eyescire_ext.h"), std::ios::binary | std::ios::trunc);
            if (!hf) {
                engine_log("[ext] create failed: could not write eyescire_ext.h");
                fs::remove_all(dir, ec);
                return 0;
            }
            hf << "/* Minimal Eyescire host API for native extensions. */\n";
            hf << "#pragma once\n";
            hf << "#ifdef _WIN32\n";
            hf << "#  define EYESCIRE_API __declspec(dllimport)\n";
            hf << "#  define EXT_EXPORT extern \"C\" __declspec(dllexport)\n";
            hf << "#else\n";
            hf << "#  define EYESCIRE_API\n";
            hf << "#  define EXT_EXPORT extern \"C\"\n";
            hf << "#endif\n";
            hf << "extern \"C\" {\n";
            hf << "EYESCIRE_API void engine_log(const char* msg);\n";
            hf << "}\n";
        }
        {
            std::ofstream sf(ext_join(dir, sourceName), std::ios::binary | std::ios::trunc);
            if (!sf) {
                engine_log("[ext] create failed: could not write ext.cpp");
                fs::remove_all(dir, ec);
                return 0;
            }
            sf << "/* Eyescire extension - created by Extension Builder */\n";
            sf << "#include \"eyescire_ext.h\"\n\n";
            sf << "EXT_EXPORT void ext_init() {\n";
            sf << "    engine_log(\"[" << id << "] ext_init\");\n";
            sf << "}\n\n";
            sf << "EXT_EXPORT void ext_editor() {\n";
            sf << "    engine_log(\"[" << id << "] ext_editor\");\n";
            sf << "}\n\n";
            sf << "EXT_EXPORT void ext_update() {\n";
            sf << "}\n\n";
            sf << "EXT_EXPORT void ext_shutdown() {\n";
            sf << "    engine_log(\"[" << id << "] ext_shutdown\");\n";
            sf << "}\n";
        }
    } else {
        /* Nexa extensions use a Visual Blueprint (ext.ebp) that generates ext.nxa. */
        if (engine_bp_create_extension(dir.c_str()) == 0) {
            engine_log("[ext] create failed: could not scaffold blueprint");
            fs::remove_all(dir, ec);
            return 0;
        }
    }

    /* Seed cfg so rescan picks Full / enabled for local builds. */
    {
        std::unordered_map<std::string, std::pair<int, int>> cfg;
        ext_load_cfg_into(cfg);
        cfg[id] = { 1, full_permission ? 1 : 0 };
        std::ostringstream f;
        f << "# Eyescire extensions.cfg - EXT <id> <enabled 0/1> <full 0/1>\n";
        for (const auto& kv : cfg)
            f << "EXT " << kv.first << " " << kv.second.first << " " << kv.second.second << "\n";
        write_file_safe(ext_join(g.projRoot, "extensions.cfg"), f.str());
    }

    engine_ext_rescan();
    engine_log(("[ext] created " + id + " (" + langName + ", " +
                (full_permission ? "full" : "sandboxed") + ")").c_str());
    return 1;
}

extern "C" const char* engine_ext_folder(int i) {
    g.extTmp.clear();
    if (i < 0 || i >= (int)g.exts.size() || !g.projLoaded) return "";
    g.extTmp = ext_join(ext_join(g.projRoot, "extensions"), g.exts[i].id);
    return g.extTmp.c_str();
}

extern "C" const char* engine_ext_source(int i) {
    g.extTmp.clear();
    if (i < 0 || i >= (int)g.exts.size() || !g.projLoaded) return "";
    if (g.exts[i].source.empty()) return "";
    g.extTmp = ext_join(ext_join(ext_join(g.projRoot, "extensions"), g.exts[i].id), g.exts[i].source);
    return g.extTmp.c_str();
}

extern "C" const char* engine_ext_blueprint(int i) {
    g.extTmp.clear();
    if (i < 0 || i >= (int)g.exts.size() || !g.projLoaded) return "";
    if (g.exts[i].blueprint.empty()) return "";
    g.extTmp = ext_join(ext_join(ext_join(g.projRoot, "extensions"), g.exts[i].id), g.exts[i].blueprint);
    return g.extTmp.c_str();
}

extern "C" int engine_ext_lang(int i) {
    if (i < 0 || i >= (int)g.exts.size()) return -1;
    return g.exts[i].lang;
}

extern "C" int engine_ext_uninstall(int i) {
    if (!g.projLoaded || i < 0 || i >= (int)g.exts.size()) return 0;
    EngineState::ExtInfo e = g.exts[i];
    if (e.handle != 0) {
        engine_dll_call(e.handle, "ext_shutdown");
        int h = e.handle;
        g.exts[i].handle = 0;
        engine_dll_unload(h);
    }
    std::string dir = ext_join(ext_join(g.projRoot, "extensions"), e.id);
    std::error_code ec;
    fs::remove_all(dir, ec);
    g.exts.erase(g.exts.begin() + i);
    engine_ext_save_cfg();
    engine_log(("[ext] uninstalled " + e.id).c_str());
    return 1;
}

extern "C" void engine_ext_unload_all() {
    for (auto& e : g.exts) {
        if (e.handle == 0) continue;
        engine_dll_call(e.handle, "ext_shutdown");
        int h = e.handle;
        e.handle = 0;
        engine_dll_unload(h);
    }
}

extern "C" void engine_ext_prepare_rebuild(const char* dll_path) {
    engine_ext_unload_all();
    if (dll_path && dll_path[0]) engine_dll_unload_path(dll_path);
    /* Give Windows a moment to release the file mapping before the linker overwrites it. */
    Sleep(80);
}

extern "C" int engine_fs_replace_file(const char* src, const char* dst) {
    OS_PATH(src); OS_PATH(dst);
    if (!src || !dst || !src[0] || !dst[0]) return 0;
    if (ext_sandboxed_active() && !ext_path_in_project(dst)) {
        ext_block("engine_fs_replace_file outside project");
        return 0;
    }
    std::error_code ec;
    for (int attempt = 0; attempt < 12; ++attempt) {
        ec.clear();
        if (fs::exists(dst, ec)) fs::remove(dst, ec);
        ec.clear();
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
        if (!ec) {
            ec.clear();
            fs::remove(src, ec);
            return 1;
        }
        Sleep(40);
    }
    engine_log(("[fs] replace failed: " + std::string(dst) + " (" + ec.message() + ")").c_str());
    return 0;
}

extern "C" void engine_ext_load_enabled(int editor_host) {
    if (!g.projLoaded) return;
    if (g.exts.empty()) engine_ext_rescan();
    for (auto& e : g.exts) {
        if (!e.enabled) {
            if (e.handle != 0) {
                engine_dll_call(e.handle, "ext_shutdown");
                int h = e.handle;
                e.handle = 0;
                engine_dll_unload(h);
            }
            continue;
        }
        if (e.handle != 0) {
            engine_ext_set_trust(e.handle, e.full);
            continue;
        }
        std::string abs = ext_join(ext_join(ext_join(g.projRoot, "extensions"), e.id), e.dllName);
        int h = engine_dll_load(abs.c_str());
        if (h == 0) {
            engine_log(("[ext] failed to load " + abs).c_str());
            continue;
        }
        engine_ext_mark(h, 1);
        engine_ext_set_trust(h, e.full);
        e.handle = h;
        if (engine_dll_call(h, "ext_init") == 0)
            engine_log(("[ext] " + e.id + " has no ext_init").c_str());
        if (editor_host) engine_dll_call(h, "ext_editor");
        engine_log(("[ext] loaded " + e.id + (e.full ? " (full)" : " (sandboxed)")).c_str());
    }
}

extern "C" void engine_ext_update_all() {
    for (auto& e : g.exts) {
        if (!e.enabled || e.handle == 0) continue;
        engine_dll_call(e.handle, "ext_update");
    }
}

/* ============================================================ */
/*  Project state                                               */
/* ============================================================ */

extern "C" void engine_project_save_manifest();

namespace {

std::string proj_join(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    std::string bb = b;
#ifndef _WIN32
    for (char& c : bb) if (c == '\\') c = '/';
    char sep = '/';
#else
    char sep = '\\';
#endif
    char last = a.back();
    if (last == '\\' || last == '/') return a + bb;
    return a + sep + bb;
}

bool ends_with(const std::string& s, const std::string& suffix) {
    if (suffix.size() > s.size()) return false;
    return s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool same_rel(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        char ca = a[i] == '\\' ? '/' : a[i];
        char cb = b[i] == '\\' ? '/' : b[i];
        if (tolower((unsigned char)ca) != tolower((unsigned char)cb)) return false;
    }
    return true;
}

/* Relative paths use forward slashes and include subfolders ("ui/button.png"). */
void proj_scan_tree(const fs::path& root,
                    const std::vector<std::string>& suffixes_lower,
                    std::vector<std::string>& out) {
    out.clear();
    std::error_code ec;
    if (!fs::is_directory(root, ec)) return;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
    fs::recursive_directory_iterator end;
    while (!ec && it != end) {
        std::error_code rec;
        if (it->is_regular_file(rec) && !rec) {
            std::string rel = fs::relative(it->path(), root, rec).generic_string();
            if (!rec && !rel.empty()) {
                std::string lower = rel;
                for (char& c : lower) c = (char)tolower((unsigned char)c);
                std::string base = lower;
                auto slash = base.find_last_of('/');
                if (slash != std::string::npos) base = base.substr(slash + 1);
                bool junk = base == "desktop.ini" || base == "thumbs.db" || base == ".ds_store";
                bool take = !junk && suffixes_lower.empty();
                if (!junk && !take) {
                    for (const std::string& suf : suffixes_lower) {
                        if (ends_with(lower, suf)) { take = true; break; }
                    }
                }
                if (take) out.push_back(rel);
            }
        }
        it.increment(ec);
        if (ec) ec.clear();
    }
    std::sort(out.begin(), out.end());
}

void proj_scan_dir(const std::string& dir,
                   const std::string& suffix,
                   std::vector<std::string>& out) {
    std::string suf = suffix;
    for (char& c : suf) c = (char)tolower((unsigned char)c);
    proj_scan_tree(fs::path(dir), { suf }, out);
}

/* Export ships bin/<name>.dll (Windows) or bin/<name>.so (Linux) and leaves the
   .nxa source behind. A script still has to be found so script_init runs and can
   load its pictures. */

void proj_note_compiled_scripts() {
    /* In shipped/exported games, scripts/*.nxa are stripped and only bin/ exists.
       In editor projects where scripts/ exists, scripts/*.nxa is the source of
       truth so deleted scripts are never resurrected from stale bin/*.dll. */
    std::error_code ec;
    if (fs::is_directory(proj_join(g.projRoot, "scripts"), ec)) return;
    std::vector<std::string> bins;
    proj_scan_dir(proj_join(g.projRoot, "bin"), kScriptBinExt, bins);
    size_t extLen = std::strlen(kScriptBinExt);
    for (const std::string& rel : bins) {
        if (rel.size() <= extLen) continue;
        std::string name = rel;
        name.replace(name.size() - extLen, extLen, ".nxa");
        bool have = false;
        for (const std::string& s : g.projScripts) {
            if (same_rel(s, name)) { have = true; break; }
        }
        if (!have) g.projScripts.push_back(name);
    }
}

void proj_scan_dir_multi(const std::string& dir,
                         std::initializer_list<const char*> suffixes,
                         std::vector<std::string>& out) {
    std::vector<std::string> sufs;
    for (auto suf : suffixes) {
        std::string s = suf;
        for (char& c : s) c = (char)tolower((unsigned char)c);
        sufs.push_back(s);
    }
    proj_scan_tree(fs::path(dir), sufs, out);
}

/* Add any .scene files under scenes/, including subfolders, that the manifest does not list yet. */
void absorb_scene_files() {
    if (!g.projLoaded) return;
    std::vector<std::string> found;
    proj_scan_dir(proj_join(g.projRoot, "scenes"), ".scene", found);
    bool added = false;
    for (const std::string& rel : found) {
        std::string full = std::string("scenes/") + rel;
        bool have = false;
        for (const std::string& s : g.projScenes) {
            if (same_rel(s, full)) { have = true; break; }
        }
        if (!have) {
            g.projScenes.push_back(full);
            added = true;
        }
    }
    if (added) engine_project_save_manifest();
}

} // namespace

extern "C" int         engine_project_loaded() { return g.projLoaded ? 1 : 0; }
extern "C" const char* engine_project_root()   { return g.projRoot.c_str(); }
extern "C" const char* engine_project_name()   { return g.projName.c_str(); }
extern "C" void engine_project_set_name(const char* name) {
    if (!g.projLoaded) return;
    std::string clean;
    if (name) {
        for (char ch : std::string(name)) {
            unsigned char c = (unsigned char)ch;
            if (c < 32 || c == '|') continue;
            clean.push_back((char)c);
            if (clean.size() >= 64) break;
        }
    }
    while (!clean.empty() && clean.front() == ' ') clean.erase(clean.begin());
    while (!clean.empty() && clean.back() == ' ') clean.pop_back();
    if (clean.empty()) clean = "Untitled";
    if (clean == g.projName) return;
    g.projName = clean;
    engine_project_save_manifest();
}

extern "C" const char* engine_project_path_join(const char* a, const char* b) {
    g.projTmp = proj_join(a ? a : "", b ? b : "");
    return g.projTmp.c_str();
}

static const char* kPrefKey[] = {
    "grid", "show_grid", "snap", "autosave", "renderer", "filament",
    "music", "sfx", "play_w", "play_h", "fullscreen", "export_used", "export_open_folder", "export_protect",
    "vsync", "hd", "aa", "shadows",
    "fog", "fog_r", "fog_g", "fog_b", "fog_dist",
    "export_console",
    "aa_mode",
    "pp_bloom", "pp_bloom_str", "pp_ao", "pp_ao_radius", "pp_ao_str",
    "pp_grade", "pp_tone", "pp_exposure", "pp_contrast", "pp_saturation", "pp_vignette",
    "refl_sky", "refl_ssr", "refl_ssr_dist",
    "fog_quality", "shadow_quality"
};
static const int kPrefDef[] = { 32, 1, 0, 1, 33, 1, 100, 100, 1280, 720, 0, 1, 1, 1, 1, 0, 1, 1, 0, 168, 186, 206, 4800, 0,
                                0,
                                0, 10, 0, 50, 100,
                                0, 0, 0, 100, 100, 0,
                                0, 0, 10,
                                1, 1 };
static const int kPrefCount = (int)(sizeof(kPrefKey) / sizeof(kPrefKey[0]));
static_assert(sizeof(kPrefKey) / sizeof(kPrefKey[0]) == sizeof(kPrefDef) / sizeof(kPrefDef[0]),
              "every pref key needs a default");

static int pref_clamp_key(const std::string& key, int v) {
    if (key == "grid") {
        const int steps[] = { 8, 16, 32, 64, 128 };
        int best = 32, bestD = 1000000;
        for (int n : steps) {
            int d = v - n;
            if (d < 0) d = -d;
            if (d < bestD) { bestD = d; best = n; }
        }
        return best;
    }
    if (key == "export_protect") {
        if (v < 0) return 0;
        if (v > 3) return 3;
        return v;
    }
    if (key == "show_grid" || key == "snap" || key == "autosave" || key == "fullscreen" || key == "export_used" || key == "export_open_folder" || key == "export_console" || key == "vsync" || key == "hd" || key == "aa" || key == "shadows" || key == "fog" || key == "filament" ||
        key == "pp_bloom" || key == "pp_ao" || key == "pp_grade" || key == "refl_sky" || key == "refl_ssr")
        return v != 0 ? 1 : 0;
    {
        struct Range { const char* key; int lo, hi; };
        static const Range kRanges[] = {
            { "aa_mode", 0, 2 }, { "pp_bloom_str", 0, 100 }, { "pp_ao_radius", 5, 500 },
            { "pp_ao_str", 0, 300 }, { "pp_tone", 0, 5 }, { "pp_exposure", -30, 30 },
            { "pp_contrast", 0, 200 }, { "pp_saturation", 0, 200 }, { "pp_vignette", 0, 100 },
            { "refl_ssr_dist", 1, 50 }, { "fog_quality", 0, 2 }, { "shadow_quality", 0, 2 },
        };
        for (const Range& r : kRanges) {
            if (key == r.key) return v < r.lo ? r.lo : (v > r.hi ? r.hi : v);
        }
    }
    if (key == "fog_r" || key == "fog_g" || key == "fog_b") {
        if (v < 0) return 0;
        if (v > 255) return 255;
        return v;
    }
    if (key == "fog_dist") {
        if (v < 400) return 400;
        if (v > 80000) return 80000;
        return v;
    }
    if (key == "renderer") return (v == 11 || v == 14 || v == 33) ? v : 33;
    if (key == "music" || key == "sfx") {
        if (v < 0) return 0;
        if (v > 100) return 100;
        return v;
    }
    if (key == "play_w") {
        if (v < 640) return 640;
        if (v > 3840) return 3840;
        return v;
    }
    if (key == "play_h") {
        if (v < 360) return 360;
        if (v > 2160) return 2160;
        return v;
    }
    return v;
}

static int pref_saved(const char* key, int def) {
    auto it = g.prefs.find(key);
    return it == g.prefs.end() ? def : it->second;
}

static void pref_apply_graphics_mode(int v) {
    if (v == 11) engine_r3d_renderer("OpenGL 1.1");
    else if (v == 14) engine_r3d_renderer("Vulkan 1.4");
    else engine_r3d_renderer("OpenGL 3.3");
}

static void pref_apply_key(const std::string& key, int v) {
    if (key == "music") engine_music_set_volume(v);
    else if (key == "sfx") engine_sfx_set_volume(v);
    else if (key == "autosave") engine_set_autosave(v);
    else if (key == "renderer") {
        /* Filament is its own switch. The graphics mode is remembered either way. */
        if (pref_saved("filament", 1)) return;
        pref_apply_graphics_mode(v);
    }
    else if (key == "filament") {
        if (v) engine_r3d_renderer("Filament");
        else pref_apply_graphics_mode(pref_saved("renderer", 33));
    }
    else if (key == "vsync") g_vsync = v ? 1 : 0;
    else if (key == "hd") g_hd = v ? 1 : 0;
    else if (key == "aa") g_aa = v ? 1 : 0;
    else if (key == "shadows") g_shadows = v ? 1 : 0;
    else if (key == "fog") g_fog = v ? 1 : 0;
    else if (key == "fog_r") g_fogR = v;
    else if (key == "fog_g") g_fogG = v;
    else if (key == "fog_b") g_fogB = v;
    else if (key == "fog_dist") g_fogDist = v;
    else if (key == "fog_quality") g_fogQuality = v;
    else if (key == "shadow_quality") g_shadowQuality = v;
    else if (key == "aa_mode") g_aaMode = v;
    else if (key == "pp_bloom") g_ppBloom = v;
    else if (key == "pp_bloom_str") g_ppBloomStr = v;
    else if (key == "pp_ao") g_ppAo = v;
    else if (key == "pp_ao_radius") g_ppAoRadius = v;
    else if (key == "pp_ao_str") g_ppAoStr = v;
    else if (key == "pp_grade") g_ppGrade = v;
    else if (key == "pp_tone") g_ppTone = v;
    else if (key == "pp_exposure") g_ppExposure = v;
    else if (key == "pp_contrast") g_ppContrast = v;
    else if (key == "pp_saturation") g_ppSaturation = v;
    else if (key == "pp_vignette") g_ppVignette = v;
    else if (key == "refl_sky") g_reflSky = v;
    else if (key == "refl_ssr") g_reflSsr = v;
    else if (key == "refl_ssr_dist") g_reflSsrDist = v;
}

static void pref_write() {
    if (!g.projLoaded) return;
    std::ostringstream f;
    f << "EYESCIRE_EDITOR 1\n";
    for (int i = 0; i < kPrefCount; ++i) {
        int v = kPrefDef[i];
        auto it = g.prefs.find(kPrefKey[i]);
        if (it != g.prefs.end()) v = it->second;
        f << kPrefKey[i] << "=" << v << "\n";
    }
    write_file_safe(proj_join(g.projRoot, "editor.cfg"), f.str(), false);
}

static void pref_load_file(const std::string& path) {
    auto bytes = content_read_bytes(path);
    if (bytes.empty()) return;
    std::istringstream f(std::string(bytes.begin(), bytes.end()));
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto eq = line.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        std::string key = line.substr(0, eq);
        int known = 0;
        for (int i = 0; i < kPrefCount; ++i) if (key == kPrefKey[i]) known = 1;
        if (!known) continue;
        int v = 0;
        try { v = std::stoi(line.substr(eq + 1)); } catch (...) { continue; }
        /* Older builds stored Filament as renderer 78. Keep that as the
           Filament switch and put the graphics mode back on OpenGL 3.3. */
        if (key == "renderer" && v == 78) {
            if (g.prefs.find("filament") == g.prefs.end()) g.prefs["filament"] = 1;
            v = 33;
        }
        g.prefs[key] = pref_clamp_key(key, v);
    }
}

static void pref_load() {
    g.prefs.clear();
    if (!g.projLoaded) return;
    /* Exported games ship game.cfg (runtime prefs only). Editor projects use editor.cfg. */
    std::string gameCfg = proj_join(g.projRoot, "game.cfg");
    std::string editorCfg = proj_join(g.projRoot, "editor.cfg");
    if (fs::exists(gameCfg)) pref_load_file(gameCfg);
    else pref_load_file(editorCfg);
    for (int i = 0; i < kPrefCount; ++i) {
        int v = kPrefDef[i];
        auto it = g.prefs.find(kPrefKey[i]);
        if (it != g.prefs.end()) v = it->second;
        pref_apply_key(kPrefKey[i], v);
    }
}

/* Runtime-only prefs for player builds — no editor/export knobs. */
static const char* kGamePrefKey[] = {
    "music", "sfx", "play_w", "play_h", "fullscreen",
    "vsync", "hd", "aa", "shadows", "renderer", "filament",
    "fog", "fog_r", "fog_g", "fog_b", "fog_dist",
    "aa_mode",
    "pp_bloom", "pp_bloom_str", "pp_ao", "pp_ao_radius", "pp_ao_str",
    "pp_grade", "pp_tone", "pp_exposure", "pp_contrast", "pp_saturation", "pp_vignette",
    "refl_sky", "refl_ssr", "refl_ssr_dist",
    "fog_quality", "shadow_quality"
};
static const int kGamePrefCount = (int)(sizeof(kGamePrefKey) / sizeof(kGamePrefKey[0]));

extern "C" int engine_content_ship_game_cfg(const char* dst, int encrypt) {
    OS_PATH(dst);
    if (!dst || !dst[0] || !g.projLoaded) return 0;
    std::string body = "EYESCIRE_GAME 1\n";
    for (int i = 0; i < kGamePrefCount; ++i) {
        const char* key = kGamePrefKey[i];
        int def = 0;
        for (int j = 0; j < kPrefCount; ++j) {
            if (std::strcmp(kPrefKey[j], key) == 0) { def = kPrefDef[j]; break; }
        }
        int v = def;
        auto it = g.prefs.find(key);
        if (it != g.prefs.end()) v = it->second;
        /* A 2D game never starts the 3D renderer. */
        if (!g.render3d && std::strcmp(key, "filament") == 0) v = 0;
        body += std::string(key) + "=" + std::to_string(v) + "\n";
    }
    char tmpDir[MAX_PATH];
    DWORD n = GetTempPathA(MAX_PATH, tmpDir);
    if (n == 0 || n >= MAX_PATH) return 0;
    char tmpName[MAX_PATH];
    if (GetTempFileNameA(tmpDir, "cfg", 0, tmpName) == 0) return 0;
    {
        std::ofstream o(tmpName, std::ios::binary | std::ios::trunc);
        if (!o) { DeleteFileA(tmpName); return 0; }
        o.write(body.data(), (std::streamsize)body.size());
    }
    int ok = engine_content_ship_file(tmpName, dst, encrypt);
    DeleteFileA(tmpName);
    return ok;
}

extern "C" int engine_pref_int(const char* key, int def) {
    if (!key) return def;
    auto it = g.prefs.find(key);
    if (it == g.prefs.end()) return def;
    return it->second;
}

extern "C" void engine_pref_set_int(const char* key, int value) {
    if (!key || !g.projLoaded) return;
    std::string k = key;
    int known = 0;
    for (int i = 0; i < kPrefCount; ++i) if (k == kPrefKey[i]) known = 1;
    if (!known) return;
    value = pref_clamp_key(k, value);
    g.prefs[k] = value;
    pref_apply_key(k, value);
    pref_write();
}

static void splash_load();
static void splash_reset();
static void ui_theme_load();
static void ui_theme_reset();

extern "C" int engine_project_open(const char* path) {
    OS_PATH(path);
    if (!path) return 0;
    g.projLoaded = false;
    /* Convert to an absolute path so 'recent' entries survive cwd changes
     * (the editor binary normally runs from build/, not the project root). */
    std::error_code ec;
    fs::path abs = fs::absolute(path, ec);
    if (ec) g.projRoot = path;
    else    g.projRoot = abs.string();
    g.projManifest = proj_join(g.projRoot, "project.eye");
    if (!fs::exists(g.projManifest)) return 0;
    /* Encrypted exports keep their key in the running .exe. File paths are
       bound relative to the game folder. */
    engine_content_set_root(g.projRoot.c_str());
    engine_content_key_load_self();
    auto manifestBytes = content_read_bytes(g.projManifest);
    if (manifestBytes.empty()) {
        auto raw = content_crypt::read_raw(g.projManifest);
        if (content_crypt::looks_encrypted(raw)) return 0;
    }
    std::istringstream f(std::string(manifestBytes.begin(), manifestBytes.end()));
    g.projScenes.clear();
    g.projPrefabs.clear();
    g.projName = "Untitled";
    g.projStart.clear();
    std::string line;
    bool header = false;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (line.rfind("EYESCIRE_PROJECT", 0) == 0) { header = true; continue; }
        if (line.rfind("NAME ", 0) == 0)   { g.projName = line.substr(5); continue; }
        if (line.rfind("START ", 0) == 0)  { g.projStart = line.substr(6); continue; }
        if (line.rfind("SCENE ", 0) == 0)  { g.projScenes.push_back(line.substr(6)); continue; }
        if (line.rfind("PREFAB ", 0) == 0) { g.projPrefabs.push_back(line.substr(7)); continue; }
    }
    if (!header) return 0;
    proj_scan_dir(proj_join(g.projRoot, "scripts"), ".nxa", g.projScripts);
    proj_note_compiled_scripts();
    proj_scan_dir(proj_join(g.projRoot, "scripts"), ".ebp", g.projBlueprints);
    proj_scan_dir(proj_join(g.projRoot, "prefabs"), ".prefab", g.projPrefabs);
    proj_scan_dir_multi(proj_join(g.projRoot, "assets"), {}, g.projAssets);
    g.projActiveScene = 0;
    g.projLoaded = true;
    absorb_scene_files();
    if (!g.projStart.empty()) {
        for (int i = 0; i < (int)g.projScenes.size(); ++i) {
            if (g.projScenes[i] == g.projStart) { g.projActiveScene = i; break; }
        }
    }
    pref_load();
    splash_load();
    ui_theme_load();
    action_load();
    engine_ext_rescan();
    engine_project_recent_push(g.projRoot.c_str());
    return 1;
}

extern "C" void engine_project_close() {
    engine_ext_unload_all();
    g.exts.clear();
    g.projLoaded = false;
    g.projRoot.clear();
    g.projName.clear();
    g.projStart.clear();
    g.prefs.clear();
    g.projManifest.clear();
    g.projScenes.clear();
    g.projScripts.clear();
    g.projBlueprints.clear();
    g.projPrefabs.clear();
    g.projAssets.clear();
    g.projActiveScene = 0;
    g_vsync = 1;
    g_aa = 1;
    g_shadows = 1;
    g_fog = 0;
    g_fogR = 168;
    g_fogG = 186;
    g_fogB = 206;
    g_fogDist = 4800;
    g_fogQuality = 1;
    g_shadowQuality = 1;
    pp_reset();
    splash_reset();
    ui_theme_reset();
    action_reset();
}

/* Splash screens. splash.cfg sits next to project.eye and is copied on export.
   A missing file means the built-in Eyescire screen plays and there are no
   extra images. */
struct SplashItem {
    std::string image;
    std::string holdText = "2.00";
    std::string fadeText = "0.40";
    int hold = 2000;
    int fade = 400;
};
static int g_splashBrand = 1;
static int g_splashKeys = 1;
static std::vector<SplashItem> g_splash;
static const int kSplashMax = 8;

static int splash_clamp_hold(int ms) {
    if (ms < 0) return 0;
    if (ms > 20000) return 20000;
    return ms;
}
static int splash_clamp_fade(int ms) {
    if (ms < 0) return 0;
    if (ms > 5000) return 5000;
    return ms;
}
static bool splash_parse_ms(const std::string& s, int& ms) {
    if (s.empty()) return false;
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str()) return false;
    if (v < 0) v = 0;
    ms = (int)(v * 1000.0 + 0.5);
    return true;
}
static std::string splash_fmt_ms(int ms) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", ms / 1000.0);
    return buf;
}
static void splash_save() {
    if (!g.projLoaded) return;
    std::ostringstream f;
    f << "EYESCIRE_SPLASH 1\n";
    f << "brand=" << (g_splashBrand ? 1 : 0) << "\n";
    f << "keys=" << (g_splashKeys ? 1 : 0) << "\n";
    for (const SplashItem& s : g_splash) {
        std::string image = s.image;
        for (char& c : image) if (c == '|' || c == '\n' || c == '\r') c = '_';
        f << "screen " << image << "|" << s.hold << "|" << s.fade << "\n";
    }
    write_file_safe(proj_join(g.projRoot, "splash.cfg"), f.str(), false);
}
static void splash_reset() {
    g_splashBrand = 1;
    g_splashKeys = 1;
    g_splash.clear();
}
static void splash_load() {
    splash_reset();
    if (!g.projLoaded) return;
    auto bytes = content_read_bytes(proj_join(g.projRoot, "splash.cfg"));
    if (bytes.empty()) return;
    std::istringstream f(std::string(bytes.begin(), bytes.end()));
    std::string line;
    bool header = false;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("EYESCIRE_SPLASH", 0) == 0) { header = true; continue; }
        if (!header) continue;
        if (line.rfind("brand=", 0) == 0) {
            g_splashBrand = !(line.size() > 6 && line[6] == '0');
            continue;
        }
        if (line.rfind("keys=", 0) == 0) {
            g_splashKeys = !(line.size() > 5 && line[5] == '0');
            continue;
        }
        if (line.rfind("screen ", 0) != 0 || (int)g_splash.size() >= kSplashMax) continue;
        std::string body = line.substr(7);
        auto p1 = body.rfind('|');
        if (p1 == std::string::npos || p1 == 0) continue;
        auto p0 = body.rfind('|', p1 - 1);
        if (p0 == std::string::npos) continue;
        SplashItem s;
        s.image = body.substr(0, p0);
        int hold = 2000, fade = 400;
        try { hold = std::stoi(body.substr(p0 + 1, p1 - p0 - 1)); } catch (...) {}
        try { fade = std::stoi(body.substr(p1 + 1)); } catch (...) {}
        s.hold = splash_clamp_hold(hold);
        s.fade = splash_clamp_fade(fade);
        s.holdText = splash_fmt_ms(s.hold);
        s.fadeText = splash_fmt_ms(s.fade);
        if (!s.image.empty()) g_splash.push_back(std::move(s));
    }
}

extern "C" int engine_splash_brand() { return g_splashBrand ? 1 : 0; }
extern "C" void engine_splash_set_brand(int on) {
    if (!g.projLoaded) return;
    g_splashBrand = on ? 1 : 0;
    splash_save();
}
extern "C" int engine_splash_keys() { return g_splashKeys ? 1 : 0; }
extern "C" void engine_splash_set_keys(int on) {
    if (!g.projLoaded) return;
    g_splashKeys = on ? 1 : 0;
    splash_save();
}
extern "C" int engine_splash_count() { return (int)g_splash.size(); }
extern "C" const char* engine_splash_image(int i) {
    if (i < 0 || i >= (int)g_splash.size()) return "";
    return g_splash[i].image.c_str();
}
extern "C" const char* engine_splash_hold_text(int i) {
    if (i < 0 || i >= (int)g_splash.size()) return "";
    return g_splash[i].holdText.c_str();
}
extern "C" const char* engine_splash_fade_text(int i) {
    if (i < 0 || i >= (int)g_splash.size()) return "";
    return g_splash[i].fadeText.c_str();
}
extern "C" void engine_splash_set_hold_text(int i, const char* text) {
    if (!g.projLoaded || i < 0 || i >= (int)g_splash.size()) return;
    g_splash[i].holdText = text ? text : "";
    int ms = 0;
    if (splash_parse_ms(g_splash[i].holdText, ms)) g_splash[i].hold = splash_clamp_hold(ms);
    splash_save();
}
extern "C" void engine_splash_set_fade_text(int i, const char* text) {
    if (!g.projLoaded || i < 0 || i >= (int)g_splash.size()) return;
    g_splash[i].fadeText = text ? text : "";
    int ms = 0;
    if (splash_parse_ms(g_splash[i].fadeText, ms)) g_splash[i].fade = splash_clamp_fade(ms);
    splash_save();
}
extern "C" int engine_splash_add(const char* image, int hold_ms, int fade_ms) {
    if (!g.projLoaded || !image || !*image) return -1;
    if ((int)g_splash.size() >= kSplashMax) return -1;
    SplashItem s;
    s.image = image;
    for (char& c : s.image) if (c == '|' || c == '\n' || c == '\r') c = '_';
    s.hold = splash_clamp_hold(hold_ms);
    s.fade = splash_clamp_fade(fade_ms);
    s.holdText = splash_fmt_ms(s.hold);
    s.fadeText = splash_fmt_ms(s.fade);
    g_splash.push_back(std::move(s));
    splash_save();
    return (int)g_splash.size() - 1;
}
extern "C" void engine_splash_remove(int i) {
    if (!g.projLoaded || i < 0 || i >= (int)g_splash.size()) return;
    g_splash.erase(g_splash.begin() + i);
    splash_save();
}

static std::string splash_logo_path() {
    std::error_code ec;
    std::string beside = (fs::path(engine_exe_dir()) / "icons" / "eyescire.png").string();
    if (fs::exists(beside, ec)) return beside;
    fs::path up = fs::path(engine_exe_dir()) / ".." / "icons" / "eyescire.png";
    fs::path canon = fs::weakly_canonical(up, ec);
    if (!ec && fs::exists(canon, ec)) return canon.string();
    return "";
}
static bool splash_pressed() {
    if (!g_splashKeys) return false;
    if (g.mousePressed[0] || g.mousePressed[1] || g.mousePressed[2]) return true;
    for (int i = 0; i < 256; ++i) if (g.keyPressed[i]) return true;
    return false;
}
static void splash_fit(int iw, int ih, int vw, int vh, int& x, int& y, int& w, int& h) {
    int mx = vw / 8;
    int my = vh / 7;
    if (mx < 36) mx = 36;
    if (my < 36) my = 36;
    int maxw = vw - mx * 2;
    int maxh = vh - my * 2;
    if (maxw < 8) maxw = 8;
    if (maxh < 8) maxh = 8;
    if (iw < 1) iw = 1;
    if (ih < 1) ih = 1;
    w = maxw;
    h = maxw * ih / iw;
    if (h > maxh) {
        h = maxh;
        w = maxh * iw / ih;
    }
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    x = (vw - w) / 2;
    y = (vh - h) / 2;
}

/* The card is drawn at full strength. A black veil on top is what fades it,
   so the type, the logo, and a picture all dim together. */
static void splash_stage(int vw, int vh) {
#ifdef _WIN32
    Gdiplus::Graphics gfx(g.backDC);
    gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::LinearGradientBrush bg(
        Gdiplus::Point(0, 0), Gdiplus::Point(0, vh),
        Gdiplus::Color(255, 18, 22, 34),
        Gdiplus::Color(255, 8, 9, 14));
    gfx.FillRectangle(&bg, 0, 0, vw, vh);
    int glow = (vw < vh ? vw : vh) * 2 / 3;
    Gdiplus::GraphicsPath path;
    path.AddEllipse((vw - glow) / 2, (vh - glow) / 2 - vh / 18, glow, glow);
    Gdiplus::PathGradientBrush light(&path);
    light.SetCenterColor(Gdiplus::Color(56, 72, 112, 176));
    Gdiplus::Color edge(0, 18, 22, 34);
    INT n = 1;
    light.SetSurroundColors(&edge, &n);
    gfx.FillEllipse(&light, (vw - glow) / 2, (vh - glow) / 2 - vh / 18, glow, glow);
#else
    cairo_t* cr = lx_begin(); if (!cr) return;
    cairo_pattern_t* bg = cairo_pattern_create_linear(0, 0, 0, vh);
    cairo_pattern_add_color_stop_rgb(bg, 0.0, 18/255.0, 22/255.0, 34/255.0);
    cairo_pattern_add_color_stop_rgb(bg, 1.0, 8/255.0, 9/255.0, 14/255.0);
    cairo_set_source(cr, bg);
    cairo_rectangle(cr, 0, 0, vw, vh);
    cairo_fill(cr);
    cairo_pattern_destroy(bg);
    const double rad = std::min(vw, vh) / 3.0, mx = vw / 2.0, my = vh / 2.0 - vh / 18;
    cairo_pattern_t* light = cairo_pattern_create_radial(mx, my, 0, mx, my, rad);
    cairo_pattern_add_color_stop_rgba(light, 0, 72/255.0, 112/255.0, 176/255.0, 56/255.0);
    cairo_pattern_add_color_stop_rgba(light, 1, 18/255.0, 22/255.0, 34/255.0, 0);
    cairo_set_source(cr, light);
    cairo_arc(cr, mx, my, rad, 0, 2 * 3.14159265358979);
    cairo_fill(cr);
    cairo_pattern_destroy(light);
    cairo_restore(cr);
#endif
}

static void splash_veil(int vw, int vh, int vis) {
    int a = 255 - vis;
    if (a <= 0) return;
    engine_fill_rect_a(0, 0, vw, vh, 0, 0, 0, a);
}

static void splash_use_face(const char* face, int px) {
    engine_set_font_bold(0);
    engine_set_font(face, px);
}

static void splash_restore_face(const std::string& face, int px, int bold) {
    engine_set_font(face.c_str(), px);
    engine_set_font_bold(bold);
}

/* One line, centered on x, with a little space between letters. */
static int splash_tracked(int cx, int y, const char* msg, int gap, int r, int g_, int b) {
    int total = 0;
    for (const char* p = msg; *p; ++p) {
        char s[2] = { *p, 0 };
        total += engine_text_width(s);
        if (p[1]) total += (*p == ' ') ? gap * 3 : gap;
    }
    int x = cx - total / 2;
    for (const char* p = msg; *p; ++p) {
        char s[2] = { *p, 0 };
        engine_text(x, y, s, r, g_, b);
        x += engine_text_width(s);
        if (p[1]) x += (*p == ' ') ? gap * 3 : gap;
    }
    return total;
}

static void splash_draw_brand(int vw, int vh, int logoId) {
    const char* msg = "Made with Eyescire Engine";
    int side = vw < vh ? vw : vh;
    int px = side / 28;
    if (px < 18) px = 18;
    if (px > 56) px = 56;
    std::string face = g.fontFace;
    int size = g.fontSize;
    int bold = g.fontBold;
    splash_use_face("Segoe UI", px);
    int th = engine_text_height();
    int logo = 0;
    if (logoId) {
        logo = side / 4;
        if (logo < 96) logo = 96;
        int logoCap = engine_image_w(logoId);
        if (logoCap < 240) logoCap = 240;
        if (logoCap > 640) logoCap = 640;
        if (logo > logoCap) logo = logoCap;
    }
    int rule = 2;
    int gap = px / 2;
    int block = th + gap + rule + gap + logo;
    int top = (vh - block) / 2;
    if (top < 16) top = 16;
    splash_tracked(vw / 2, top, msg, px / 14 > 1 ? px / 14 : 1, 226, 230, 238);
    int rw = side / 10;
    if (rw < 48) rw = 48;
    if (rw > 120) rw = 120;
    engine_fill_rect(vw / 2 - rw / 2, top + th + gap, rw, rule, 126, 156, 196);
    if (logoId) {
        int lx = (vw - logo) / 2;
        int ly = top + th + gap + rule + gap;
        engine_fill_round_a(lx + 8, ly + logo / 10, logo, logo, logo / 7, 0, 0, 0, 90);
        engine_image_blit_scaled_rot_a(logoId, lx, ly, logo, logo, 0, 255);
    }
    splash_restore_face(face, size, bold);
}

static void splash_draw_picture(int id, int vw, int vh) {
    int x = 0, y = 0, w = 1, h = 1;
    splash_fit(engine_image_w(id), engine_image_h(id), vw, vh, x, y, w, h);
    int m = 14;
    engine_fill_round_a(x - m + 6, y - m + 10, w + m * 2, h + m * 2, 10, 0, 0, 0, 110);
    engine_fill_rect(x - 1, y - 1, w + 2, h + 2, 46, 54, 70);
    engine_image_blit_scaled_rot_a(id, x, y, w, h, 0, 255);
}

/* The splash screens, one frame at a time: a web page can't wait in a loop. */
struct SplashShow {
    struct Step { int brand; std::string image; int hold; int fade; };
    std::vector<Step> steps;
    std::vector<int> ids;
    int savedW = 0, savedH = 0, logoId = 0, index = 0, phase = 0;
    double acc = 0, arm = 0.3;
    LARGE_INTEGER freq{}, prev{};
    bool begin();
    int frame();   /* 1 goes on, 0 is over, -1 the window was closed */
    void end();
};

bool SplashShow::begin() {
    if (!g.hwnd || !g.backDC || !g.projLoaded) return false;
    if (g_splashBrand) steps.push_back(Step{ 1, "", 2200, 450 });
    for (const SplashItem& s : g_splash) {
        if (!s.image.empty()) steps.push_back(Step{ 0, s.image, s.hold, s.fade });
    }
    if (steps.empty()) return false;

    view_hole(0, 0, 0, 0, 0);
    /* Fullscreen leaves the game picture at the play size and stretches it.
       Draw the splash at the monitor size, then put the game picture back. */
    update_display_layout();
    savedW = g.width;
    savedH = g.height;
    if (g.clientW >= 320 && g.clientH >= 240) engine_fit_buffer(g.clientW, g.clientH);
    std::string logo = splash_logo_path();
    if (!logo.empty()) logoId = engine_image_load(logo.c_str());
    ids.assign(steps.size(), 0);
    for (int i = 0; i < (int)steps.size(); ++i) {
        if (!steps[i].brand) ids[i] = engine_image_load(steps[i].image.c_str());
    }

    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&prev);
    return true;
}

int SplashShow::frame() {
    if (index >= (int)steps.size()) return 0;
    if (!engine_pump()) return -1;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double dt = freq.QuadPart ? (double)(now.QuadPart - prev.QuadPart) / (double)freq.QuadPart : 0.016;
    prev = now;
    if (dt < 0) dt = 0;
    if (dt > 0.05) dt = 0.05;
    acc += dt;
    if (arm > 0) arm -= dt;
    const Step& st = steps[index];
    double fade = st.fade / 1000.0;
    double hold = st.hold / 1000.0;
    if (arm <= 0 && splash_pressed()) {
        ++index;
        phase = 0;
        acc = 0;
        return 1;
    }
    if (phase == 0 && acc >= fade) { phase = 1; acc = 0; }
    else if (phase == 1 && acc >= hold) { phase = 2; acc = 0; }
    else if (phase == 2 && acc >= fade) {
        ++index;
        phase = 0;
        acc = 0;
        return 1;
    }
    int vis = 255;
    if (phase == 0) vis = (fade <= 0.0) ? 255 : (int)(acc / fade * 255.0);
    else if (phase == 2) vis = (fade <= 0.0) ? 0 : (int)((1.0 - acc / fade) * 255.0);
    if (vis < 0) vis = 0;
    if (vis > 255) vis = 255;
    int vw = g.width < 8 ? 8 : g.width;
    int vh = g.height < 8 ? 8 : g.height;
    splash_stage(vw, vh);
    if (st.brand) splash_draw_brand(vw, vh, logoId);
    else if (ids[index] != 0) splash_draw_picture(ids[index], vw, vh);
    else {
        std::string face = g.fontFace;
        int size = g.fontSize;
        int bold = g.fontBold;
        splash_use_face("Segoe UI", 22);
        int tw = engine_text_width(st.image.c_str());
        engine_text((vw - tw) / 2, vh / 2 - engine_text_height() / 2, st.image.c_str(), 200, 206, 216);
        splash_restore_face(face, size, bold);
    }
    splash_veil(vw, vh, vis);
    engine_present();
#ifndef __EMSCRIPTEN__
    if (!g_vsync && dt < 0.016) Sleep((DWORD)((0.016 - dt) * 1000.0));
#endif
    return 1;
}

void SplashShow::end() {
    if (logoId) engine_image_free(logoId);
    for (int id : ids) if (id) engine_image_free(id);
    if (g.width != savedW || g.height != savedH) engine_fit_buffer(savedW, savedH);
    for (int i = 0; i < 256; ++i) g.keyPressed[i] = false;
    for (int i = 0; i < 3; ++i) g.mousePressed[i] = false;
}

/* 0 when the window was closed meanwhile. */
extern "C" int engine_splash_run() {
    SplashShow show;
    if (!show.begin()) return 1;
    int r = 1;
    while (r == 1) r = show.frame();
    show.end();
    return r == 0 ? 1 : 0;
}

#ifdef __EMSCRIPTEN__
/* ---- running in a page --------------------------------------------------- */

/* Why the game does not start, in the page itself. */
extern "C" void engine_web_error(const char* title, const char* detail) {
    EM_ASM({ if (Module.eyesError) Module.eyesError(UTF8ToString($0), UTF8ToString($1)); }, title, detail);
}

static void (*g_webStart)();
static int (*g_webFrame)();
static SplashShow* g_webSplash = nullptr;
static double g_webLast = 0;
namespace r3d { static bool prep_web_wait(); }   /* prepare.inl: shaders are not ready yet */

static void web_tick() {
    const double now = engine_now_ms();
    const double dt = (now - g_webLast) / 1000.0;
    g_webLast = now;
    if (g_webSplash) {
        if (g_webSplash->frame() == 1) return;
        g_webSplash->end();
        delete g_webSplash;
        g_webSplash = nullptr;
    }
    if (g_webStart) {
        g_webStart();
        g_webStart = nullptr;
        g_webLast = engine_now_ms();
        return;
    }
    if (r3d::prep_web_wait()) return;
    /* the time between two frames, which the page decides; a hidden page has none */
    engine_set_dt_seconds(std::clamp(dt, 0.0, 0.1));
    if (g_webFrame()) return;
    emscripten_cancel_main_loop();
    eyescire_linux::lock_mouse(false);
    EM_ASM({ if (Module.eyesEnded) Module.eyesEnded(); });
}

/* After the project is open: the splash screens, start() once, then a frame
   each time the page wants one, until frame() gives 0. Returns at once. */
extern "C" void engine_web_run(void (*start)(), int (*frame)()) {
    g_webStart = start;
    g_webFrame = frame;
    g_webSplash = new SplashShow;
    if (!g_webSplash->begin()) { delete g_webSplash; g_webSplash = nullptr; }
    g_webLast = engine_now_ms();
    emscripten_set_main_loop(web_tick, 0, false);
}
#endif

extern "C" void engine_project_save_manifest() {
    if (!g.projLoaded) return;
    std::ostringstream f;
    f << "EYESCIRE_PROJECT 1\n";
    f << "NAME " << g.projName << "\n";
    if (!g.projStart.empty()) f << "START " << g.projStart << "\n";
    for (auto& s : g.projScenes)  f << "SCENE " << s << "\n";
    for (auto& p : g.projPrefabs) f << "PREFAB " << p << "\n";
    write_file_safe(g.projManifest, f.str());
}

static void proj_write_template_topdown(const std::string& root) {
    std::ofstream sc(proj_join(root, "scenes\\main.scene"), std::ios::binary);
    sc << "EYESCIRE_SCENE 2\nNEXT_ID 4\n"
       << "ENTITY 1|player|rect|960|660|108|108|220|180|80||||player.nxa\n"
       << "ENTITY 2|coin_a|rect|480|420|72|72|240|210|80||coin||\n"
       << "ENTITY 3|coin_b|rect|1560|960|72|72|240|210|80||coin||\n";

    std::ofstream pl(proj_join(root, "scripts\\player.nxa"), std::ios::binary);
    pl <<
"// Topdown player: WASD/arrow movement, picks up coins on touch.\n"
"#include <eyescire/script>\n\n"
"let speed: float = 660.0;\n\n"
"fn script_init() {\n"
"    eng_log(\"[player] ready\");\n"
"}\n\n"
"fn script_update() {\n"
"    let me: int = eng_self();\n"
"    if (me < 0) return;\n"
"    let dt: float = eng_dt_seconds();\n"
"    let step: float = speed * dt;\n"
"    let dx: int = 0;\n"
"    let dy: int = 0;\n"
"    if (key_down(VK_A) || key_down(VK_LEFT))  dx = dx - 1;\n"
"    if (key_down(VK_D) || key_down(VK_RIGHT)) dx = dx + 1;\n"
"    if (key_down(VK_W) || key_down(VK_UP))    dy = dy - 1;\n"
"    if (key_down(VK_S) || key_down(VK_DOWN))  dy = dy + 1;\n"
"    if (dx != 0 || dy != 0) {\n"
"        let mx: float = dx;\n"
"        let my: float = dy;\n"
"        let len: float = math.sqrt(mx * mx + my * my);\n"
"        let vx: int = (mx / len) * step;\n"
"        let vy: int = (my / len) * step;\n"
"        ent_set_x(me, ent_x(me) + vx);\n"
"        ent_set_y(me, ent_y(me) + vy);\n"
"    }\n"
"    let coin: int = ent_first_overlap(me, \"coin\");\n"
"    if (coin >= 0) {\n"
"        eng_log(\"[player] picked up \" + ent_name(coin));\n"
"        ent_destroy(coin);\n"
"    }\n"
"}\n";
}

/* 3D starter at 3840x2160. World, camera, lights, and physics are 3x the old
 * 720p layout. The hint label stays in 1280x720 UI units so the words stay
 * a normal size. The camera looks down 18 degrees; Box2D runs on x/y. */
static void proj_write_template_3d(const std::string& root) {
    std::ofstream sc(proj_join(root, "scenes\\main.scene"), std::ios::binary);
    /* id|name|kind|x|y|w|h|r|g|b|sprite|text|script|parent|rot|cam|
       body|btype|dens|fric|rest|gscale|fixed|z|depth|model|
       light intensity|range|cone angle|tilt */
    sc << "EYESCIRE_SCENE 8\nNEXT_ID 11\nGRAVITY 0 2940\nPPM 150\nRENDER 3D\nSKY solid\n"
       << "ENTITY 9|Sun|light_directional|180|360|144|144|255|244|214||||0|335|0|0|1|1|0.3|0|1|0|0|0||60|1200|45|35\n"
       << "ENTITY 10|Lamp|light_point|2568|900|144|144|255|170|90||||0|0|0|0|1|1|0.3|0|1|0|-180|0||160|1260|45|0\n"
       << "ENTITY 1|Main Camera|camera|0|0|3840|2160|90|200|120||||0|18|1|0|1|1|0.3|0|1|0|0|0|\n"
       << "ENTITY 2|ground|cube|240|1800|3360|120|70|90|120||||0|0|0|1|0|1|0.8|0|1|0|-750|1500|\n"
       << "ENTITY 3|ledge|cube|2280|1320|720|90|90|110|150||||0|0|0|1|0|1|0.8|0|1|0|-180|360|\n"
       << "ENTITY 4|player|cube|900|1440|168|168|79|140|255|||player.nxa|0|0|0|1|1|1|0.2|0|1|1|-84|0|\n"
       << "ENTITY 5|coin_a|sphere|1560|1560|108|108|245|200|70||||0|0|0|0|1|1|0.3|0|1|0|-54|0|\n"
       << "ENTITY 6|coin_b|sphere|2580|1140|108|108|245|200|70||||0|0|0|0|1|1|0.3|0|1|0|-54|0|\n"
       << "ENTITY 7|pillar|cylinder|3240|1260|180|540|110|210|150||||0|0|0|1|0|1|0.3|0|1|0|-300|0|\n"
       << "ENTITY 8|hint|label|40|30|480|26|230|232|240||A/D move, Space jumps, grab the coins||0|0|0|0|1|1|0.3|0|1|0|0|0|\n";

    std::ofstream pl(proj_join(root, "scripts\\player.nxa"), std::ios::binary);
    pl <<
"// 3D platformer player: A/D or arrows move, Space/W/Up jumps, coins vanish on touch.\n"
"// Scene is 3840x2160, so speeds are in those pixels. Physics is Box2D on x/y.\n"
"#include <eyescire/script>\n\n"
"let speed: float = 780.0;\n"
"let jump: float = 1680.0;\n\n"
"fn script_init() {\n"
"    eng_log(\"[player] ready\");\n"
"}\n\n"
"fn script_update() {\n"
"    let me: int = eng_self();\n"
"    if (me < 0) return;\n"
"    let vx: float = 0.0;\n"
"    if (key_down(VK_A) || key_down(VK_LEFT))  vx = vx - speed;\n"
"    if (key_down(VK_D) || key_down(VK_RIGHT)) vx = vx + speed;\n"
"    let vy: float = ent_velocity_y(me);\n"
"    let grounded: int = 0;\n"
"    if (vy > -5.0 && vy < 5.0) grounded = 1;\n"
"    if (grounded == 1 && (key_pressed(VK_SPACE) || key_pressed(VK_W) || key_pressed(VK_UP))) vy = 0.0 - jump;\n"
"    ent_set_velocity(me, vx, vy);\n"
"    let coin: int = ent_first_overlap(me, \"coin\");\n"
"    if (coin >= 0) {\n"
"        eng_log(\"[player] coin!\");\n"
"        ent_destroy(coin);\n"
"    }\n"
"}\n";
}

static void ebp_w32(std::ostream& o, uint32_t v) { o.write(reinterpret_cast<const char*>(&v), 4); }
static void ebp_wi(std::ostream& o, int v) { o.write(reinterpret_cast<const char*>(&v), 4); }
static void ebp_wf(std::ostream& o, float v) { o.write(reinterpret_cast<const char*>(&v), 4); }
static void ebp_ws(std::ostream& o, const char* s) {
    uint32_t n = 0;
    if (s) while (s[n]) ++n;
    ebp_w32(o, n);
    if (n) o.write(s, n);
}

struct EbpN {
    int kind, x, y, op;
    float a, b;
    const char* text;
    const char* name;
};

static void ebp_save(const std::string& path, const EbpN* nodes, int nc,
                     const int* links, int lc, const char* var, float var0) {
    std::ofstream o(path, std::ios::binary);
    if (!o) return;
    o.write("EBP1", 4);
    ebp_w32(o, 1);
    ebp_wi(o, 40);
    ebp_wi(o, 40);
    ebp_w32(o, (uint32_t)nc);
    for (int i = 0; i < nc; ++i) {
        const EbpN& n = nodes[i];
        ebp_w32(o, (uint32_t)n.kind);
        ebp_wi(o, n.x); ebp_wi(o, n.y); ebp_wi(o, n.op);
        ebp_wf(o, n.a); ebp_wf(o, n.b);
        ebp_ws(o, n.text); ebp_ws(o, n.name);
    }
    ebp_w32(o, (uint32_t)lc);
    for (int i = 0; i < lc; ++i) {
        ebp_w32(o, (uint32_t)links[i * 4]);
        ebp_w32(o, (uint32_t)links[i * 4 + 1]);
        ebp_w32(o, (uint32_t)links[i * 4 + 2]);
        ebp_w32(o, (uint32_t)links[i * 4 + 3]);
    }
    ebp_w32(o, 0);
    if (var && var[0]) {
        ebp_w32(o, 1);
        ebp_ws(o, var);
        ebp_wi(o, 2);
        ebp_wf(o, var0);
        ebp_ws(o, "");
    } else {
        ebp_w32(o, 0);
    }
}

static void proj_write_template_empty(const std::string& root) {
    std::ofstream sc(proj_join(root, "scenes\\main.scene"), std::ios::binary);
    sc << "EYESCIRE_SCENE 2\nNEXT_ID 1\n";
}

/* Empty 3D: a camera, a sun, a day sky, a floor and one cube; no scripts. */
static void proj_write_template_empty3d(const std::string& root) {
    std::ofstream sc(proj_join(root, "scenes\\main.scene"), std::ios::binary);
    sc << "EYESCIRE_SCENE 8\nNEXT_ID 5\nGRAVITY 0 2940\nPPM 150\nRENDER 3D\nSKY day\n"
       << "ENTITY 1|Main Camera|camera|0|0|3840|2160|90|200|120||||0|18|1|0|1|1|0.3|0|1|0|0|0|\n"
       << "ENTITY 2|Sun|light_directional|180|360|144|144|255|244|214||||0|335|0|0|1|1|0.3|0|1|0|0|0||60|1200|45|35\n"
       << "ENTITY 3|Floor|cube|-4080|1800|12000|120|150|152|158||||0|0|0|1|0|1|0.8|0|1|0|-6000|12000|\n"
       << "ENTITY 4|Cube|cube|1800|1560|240|240|214|216|222||||0|0|0|1|0|1|0.8|0|1|0|-120|240|\n";
}

/* A template that is a whole project: one in templates/<id> beside
   the program (or beside build/ when run from the source). "" if there is none. */
static std::string proj_template_dir(const std::string& id) {
    if (id.empty() || id.find_first_of("/\\.:") != std::string::npos) return "";
    std::error_code ec;
    const fs::path exe(engine_exe_dir());
    for (const fs::path& base : { exe / "templates", exe / ".." / "templates" })
        if (fs::exists(base / id / "project.eye", ec)) return (base / id).string();
    return "";
}

/* Copy such a project into the new project, under the name that was typed. Files
   that are already in the folder are left alone. */
static int proj_copy_template(const std::string& from, const std::string& root, const char* name) {
    std::error_code ec;
    for (fs::directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string n = it->path().filename().string();
        if (n == "project.eye" || n == "bin" || n == "export") continue;
        std::error_code cec;
        fs::copy(it->path(), fs::path(root) / n,
                 fs::copy_options::recursive | fs::copy_options::skip_existing, cec);
        if (cec) return 0;
    }
    if (ec) return 0;
    std::ifstream in(fs::path(from) / "project.eye");
    std::ostringstream out;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out << (line.rfind("NAME ", 0) == 0 ? std::string("NAME ") + name : line) << "\n";
    }
    std::ofstream f(proj_join(root, "project.eye"), std::ios::binary);
    f << out.str();
    return f.good() ? 1 : 0;
}

extern "C" int engine_project_create(const char* path, const char* name, const char* template_id) {
    OS_PATH(path);
    if (!path || !name) return 0;
    std::string tpl = template_id ? template_id : "empty";
    const bool built_in = tpl == "empty" || tpl == "empty3d" || tpl == "topdown" || tpl == "3d";
    const std::string game = built_in ? "" : proj_template_dir(tpl);
    if (!built_in && game.empty()) return 0;
    std::error_code ec;
    fs::path abs = fs::absolute(path, ec);
    std::string root = ec ? std::string(path) : abs.string();
    fs::create_directories(root, ec);
    fs::create_directories(proj_join(root, "scenes"), ec);
    fs::create_directories(proj_join(root, "scripts"), ec);
    fs::create_directories(proj_join(root, "assets"), ec);
    fs::create_directories(proj_join(root, "bin"), ec);
    fs::create_directories(proj_join(root, "prefabs"), ec);

    if (!game.empty()) return proj_copy_template(game, root, name);

    std::string manifest = proj_join(root, "project.eye");
    {
        std::ofstream f(manifest, std::ios::binary);
        f << "EYESCIRE_PROJECT 1\nNAME " << name << "\nSCENE scenes/main.scene\n";
    }

    if (tpl == "topdown")  proj_write_template_topdown(root);
    else if (tpl == "3d")  proj_write_template_3d(root);
    else if (tpl == "empty3d") proj_write_template_empty3d(root);
    else                   proj_write_template_empty(root);

    {
        std::ofstream cfg(proj_join(root, "editor.cfg"), std::ios::binary);
        cfg << "EYESCIRE_EDITOR 1\nplay_w=1280\nplay_h=720\n";
    }

    return 1;
}

extern "C" int engine_project_scene_count() { return (int)g.projScenes.size(); }
extern "C" const char* engine_project_scene_rel(int i) {
    if (i < 0 || i >= (int)g.projScenes.size()) return "";
    return g.projScenes[i].c_str();
}
extern "C" const char* engine_project_scene_abs(int i) {
    if (i < 0 || i >= (int)g.projScenes.size()) return "";
    g.projTmp = proj_join(g.projRoot, g.projScenes[i]);
    return g.projTmp.c_str();
}
extern "C" const char* engine_project_start_scene() {
    if (!g.projStart.empty()) return g.projStart.c_str();
    if (!g.projScenes.empty()) return g.projScenes[0].c_str();
    return "";
}
extern "C" void engine_project_set_start_scene(const char* rel) {
    if (!g.projLoaded || !rel) return;
    std::string s = rel;
    int found = 0;
    for (const std::string& scene : g.projScenes) if (scene == s) found = 1;
    if (!found) return;
    if (s == g.projStart) return;
    g.projStart = s;
    engine_project_save_manifest();
}
extern "C" int engine_project_active_scene() { return g.projActiveScene; }
extern "C" void engine_project_set_active_scene(int i) {
    if (i >= 0 && i < (int)g.projScenes.size()) g.projActiveScene = i;
}
extern "C" int engine_project_add_scene(const char* rel) {
    if (!rel || !g.projLoaded) return -1;
    g.projScenes.emplace_back(rel);
    engine_project_save_manifest();
    return (int)g.projScenes.size() - 1;
}

extern "C" int engine_project_remove_scene(int i) {
    if (!g.projLoaded) return 0;
    if (i < 0 || i >= (int)g.projScenes.size()) return 0;
    if (g.projScenes.size() <= 1) return 0;
    g.projScenes.erase(g.projScenes.begin() + i);
    if (g.projActiveScene >= (int)g.projScenes.size())
        g.projActiveScene = (int)g.projScenes.size() - 1;
    else if (g.projActiveScene > i)
        g.projActiveScene--;
    engine_project_save_manifest();
    return 1;
}

/* Change one scene's path in place. Removing it first refuses the only scene
   and, for the open scene, points the active slot at a different file while
   the entities in memory still belong to the one being renamed. */
extern "C" int engine_project_rename_scene(int i, const char* rel) {
    if (!g.projLoaded || !rel || !rel[0]) return 0;
    if (i < 0 || i >= (int)g.projScenes.size()) return 0;
    std::string next = rel;
    std::string old = g.projScenes[i];
    if (old == next) return 1;
    for (int k = 0; k < (int)g.projScenes.size(); ++k) {
        if (k != i && g.projScenes[k] == next) return 0;
    }
    g.projScenes[i] = next;
    if (g.projStart == old) g.projStart = next;
    engine_project_save_manifest();
    return 1;
}

extern "C" int engine_project_script_count() { return (int)g.projScripts.size(); }
extern "C" const char* engine_project_script_name(int i) {
    if (i < 0 || i >= (int)g.projScripts.size()) return "";
    return g.projScripts[i].c_str();
}
extern "C" const char* engine_project_script_path(int i) {
    if (i < 0 || i >= (int)g.projScripts.size()) return "";
    g.projTmp = proj_join(proj_join(g.projRoot, "scripts"), g.projScripts[i]);
    return g.projTmp.c_str();
}
extern "C" const char* engine_project_script_dll(int i) {
    if (i < 0 || i >= (int)g.projScripts.size()) return "";
    std::string base = g.projScripts[i];
    if (base.size() > 4 && base.compare(base.size() - 4, 4, ".nxa") == 0) {
        base.replace(base.size() - 4, 4, kScriptBinExt);
    } else {
        base += kScriptBinExt;
    }
    g.projTmp = proj_join(proj_join(g.projRoot, "bin"), base);
    return g.projTmp.c_str();
}
extern "C" void engine_project_rescan_scripts() {
    if (!g.projLoaded) return;
    proj_scan_dir(proj_join(g.projRoot, "scripts"), ".nxa", g.projScripts);
    proj_note_compiled_scripts();
    proj_scan_dir(proj_join(g.projRoot, "scripts"), ".ebp", g.projBlueprints);
}

extern "C" void engine_project_rescan_scenes() {
    absorb_scene_files();
}

extern "C" int engine_project_prefab_count() { return (int)g.projPrefabs.size(); }
extern "C" const char* engine_project_prefab_name(int i) {
    if (i < 0 || i >= (int)g.projPrefabs.size()) return "";
    return g.projPrefabs[i].c_str();
}
extern "C" const char* engine_project_prefab_path(int i) {
    if (i < 0 || i >= (int)g.projPrefabs.size()) return "";
    g.projTmp = proj_join(proj_join(g.projRoot, "prefabs"), g.projPrefabs[i]);
    return g.projTmp.c_str();
}

extern "C" void engine_project_rescan_prefabs() {
    if (!g.projLoaded) return;
    proj_scan_dir(proj_join(g.projRoot, "prefabs"), ".prefab", g.projPrefabs);
}

extern "C" int engine_project_save_prefab(const char* name, int slot) {
    if (!name || !g.projLoaded || !active_slot(slot)) return 0;
    std::string fname = name;
    if (!ends_with(fname, ".prefab")) fname += ".prefab";
    std::string dir = proj_join(g.projRoot, "prefabs");
    std::string full = proj_join(dir, fname);
    fs::create_directories(fs::path(full).parent_path());
    std::ostringstream f;
    const Entity& e = g.entities[slot];
    f << "EYESCIRE_PREFAB 2\n";
    f << "PREFAB " << pipe_esc(e.kind) << "|" << pipe_esc(e.name) << "|"
      << e.w << "|" << e.h << "|"
      << e.r << "|" << e.g << "|" << e.b << "|"
      << pipe_esc(e.sprite) << "|" << pipe_esc(e.text) << "|" << pipe_esc(e.script) << "|"
      << e.depth << "|" << pipe_esc(e.model) << "|" << e.a << "|"
      << pipe_esc(e.btnScript) << "|" << pipe_esc(e.btnFn) << "|" << e.hitbox << "|" << e.uiValue << "|"
      << pipe_esc(e.sound) << "|" << (e.soundLoop ? 1 : 0) << "|" << e.soundRange << "|"
      << e.emitRate << "|" << e.emitLife << "|" << e.emitSpeed << "|"
      << e.emitSpread << "|" << e.emitSize << "|" << (e.emitHD ? 1 : 0) << "|"
      << pipe_esc(pub_encode(e.pubs)) << "|" << e.aa << "|" << (e.pixel ? 1 : 0) << "|"
      << e.animFps << "|" << (e.animLoop ? 1 : 0) << "|"
      << e.animCols << "|" << e.animRows << "|" << pipe_esc(e.animFrames) << "|"
      << pipe_esc(e.animMotion) << "|" << pipe_esc(e.animHover) << "|"
      << e.animPlay << "|" << pipe_esc(e.animClip) << "|" << e.animRate << "|" << e.motionWait << "|"
      << e.softOn << "|" << e.softness << "|" << e.softWobble << "|"
      << e.clothPin << "|" << e.clothWeight << "|" << e.clothStiff << "|" << e.clothWind << "|" << e.clothFolds << "|"
      << e.keepSaved << "|" << pipe_esc(e.zoneWho) << "|" << pipe_esc(e.zoneTo) << "|" << pipe_esc(e.zoneIn) << "|" << pipe_esc(e.zoneOut) << "|" << e.zoneOnce << "|"
          << pipe_esc(e.fx) << "|" << e.fxAuto << "|" << e.fxAmount << "|" << e.fxScale << "|" << e.player << "|"
          << pipe_esc(e.look) << "|" << e.lookFade << "\n";
    if (!write_file_safe(full, f.str())) return 0;

    auto it = std::find(g.projPrefabs.begin(), g.projPrefabs.end(), fname);
    if (it == g.projPrefabs.end()) {
        g.projPrefabs.push_back(fname);
        std::sort(g.projPrefabs.begin(), g.projPrefabs.end());
    }
    return 1;
}

extern "C" int engine_project_spawn_prefab(int i, int x, int y) {
    if (i < 0 || i >= (int)g.projPrefabs.size()) return -1;
    std::string full = proj_join(proj_join(g.projRoot, "prefabs"), g.projPrefabs[i]);
    auto bytes = content_read_bytes(full);
    if (bytes.empty()) return -1;
    std::istringstream f(std::string(bytes.begin(), bytes.end()));
    std::string line;
    int prefab_ver = 1;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("EYESCIRE_PREFAB", 0) == 0) {
            if (line.size() > 16) { try { prefab_ver = std::stoi(line.substr(16)); } catch (...) {} }
            continue;
        }
        if (line.rfind("PREFAB ", 0) == 0) {
            auto parts = (prefab_ver >= 2) ? split_pipe_escaped(line.substr(7)) : split_pipe(line.substr(7));
            if (parts.size() < 7) return -1;
            std::string kind = parts[0];
            std::string name = parts[1];
            int w = 32, h = 32, r = 220, g_ = 220, b = 220;
            try { w = std::stoi(parts[2]); } catch (...) {}
            try { h = std::stoi(parts[3]); } catch (...) {}
            try { r = std::stoi(parts[4]); } catch (...) {}
            try { g_ = std::stoi(parts[5]); } catch (...) {}
            try { b = std::stoi(parts[6]); } catch (...) {}
            int slot = engine_entity_create(kind.c_str(), name.c_str(),
                                            x - w / 2, y - h / 2, w, h, r, g_, b);
            if (slot >= 0) {
                if (parts.size() >= 8 && !parts[7].empty()) engine_entity_set_sprite(slot, parts[7].c_str());
                if (parts.size() >= 9 && !parts[8].empty()) engine_entity_set_text(slot, parts[8].c_str());
                if (parts.size() >= 10 && !parts[9].empty()) engine_entity_set_script(slot, parts[9].c_str());
                if (parts.size() >= 11) { try { engine_entity_set_depth(slot, std::stoi(parts[10])); } catch (...) {} }
                if (parts.size() >= 12 && !parts[11].empty()) engine_entity_set_model(slot, parts[11].c_str());
                if (parts.size() >= 13) {
                    try { engine_entity_set_alpha(slot, std::stoi(parts[12])); } catch (...) {}
                }
                if (parts.size() >= 14 && !parts[13].empty()) engine_entity_set_button_script(slot, parts[13].c_str());
                if (parts.size() >= 15 && !parts[14].empty()) engine_entity_set_button_fn(slot, parts[14].c_str());
                if (parts.size() >= 16) {
                    int hb = 0;
                    try { hb = std::stoi(parts[15]); } catch (...) {}
                    engine_entity_set_hitbox(slot, hb);
                }
                if (parts.size() >= 17) {
                    int uv = 0;
                    try { uv = std::stoi(parts[16]); } catch (...) {}
                    engine_entity_set_ui_value(slot, uv);
                }
                if (parts.size() >= 18 && !parts[17].empty()) engine_entity_set_sound(slot, parts[17].c_str());
                if (parts.size() >= 19) { try { engine_entity_set_sound_loop(slot, std::stoi(parts[18])); } catch (...) {} }
                if (parts.size() >= 20) { try { engine_entity_set_sound_range(slot, std::stoi(parts[19])); } catch (...) {} }
                if (parts.size() >= 21) { try { engine_entity_set_emit_rate(slot, std::stoi(parts[20])); } catch (...) {} }
                if (parts.size() >= 22) { try { engine_entity_set_emit_life(slot, std::stoi(parts[21])); } catch (...) {} }
                if (parts.size() >= 23) { try { engine_entity_set_emit_speed(slot, std::stoi(parts[22])); } catch (...) {} }
                if (parts.size() >= 24) { try { engine_entity_set_emit_spread(slot, std::stoi(parts[23])); } catch (...) {} }
                if (parts.size() >= 25) { try { engine_entity_set_emit_size(slot, std::stoi(parts[24])); } catch (...) {} }
                if (parts.size() >= 26) { try { engine_entity_set_emit_hd(slot, std::stoi(parts[25])); } catch (...) {} }
                if (parts.size() >= 27) pub_decode(g.entities[slot].pubs, parts[26]);
                if (parts.size() >= 28) {
                    int aav = -1;
                    try { aav = std::stoi(parts[27]); } catch (...) {}
                    engine_entity_set_aa(slot, aav);
                }
                if (parts.size() >= 29) {
                    int px = 0;
                    try { px = std::stoi(parts[28]); } catch (...) {}
                    engine_entity_set_pixel(slot, px);
                }
                if (parts.size() >= 30) {
                    int fps = 12;
                    try { fps = std::stoi(parts[29]); } catch (...) {}
                    engine_entity_set_anim_fps(slot, fps);
                }
                if (parts.size() >= 31) {
                    int loop = 1;
                    try { loop = std::stoi(parts[30]); } catch (...) {}
                    engine_entity_set_anim_loop(slot, loop);
                }
                if (parts.size() >= 32) {
                    int cols = 1;
                    try { cols = std::stoi(parts[31]); } catch (...) {}
                    engine_entity_set_anim_cols(slot, cols);
                }
                if (parts.size() >= 33) {
                    int rows = 1;
                    try { rows = std::stoi(parts[32]); } catch (...) {}
                    engine_entity_set_anim_rows(slot, rows);
                }
                if (parts.size() >= 34 && !parts[33].empty()) engine_entity_set_anim_frames(slot, parts[33].c_str());
                if (parts.size() >= 35 && !parts[34].empty()) engine_entity_set_anim_motion(slot, parts[34].c_str());
                if (parts.size() >= 36 && !parts[35].empty()) engine_entity_set_anim_hover(slot, parts[35].c_str());
                if (parts.size() >= 39) {
                    Entity& pe = g.entities[slot];
                    try { pe.animPlay = std::clamp(std::stoi(parts[36]), 0, 2); } catch (...) {}
                    pe.animClip = parts[37];
                    try { pe.animRate = std::clamp(std::stoi(parts[38]), -500, 500); } catch (...) {}
                    if (parts.size() > 39) pe.motionWait = parts[39] == "1" ? 1 : 0;
                    if (parts.size() > 42) {
                        try { pe.softness = std::clamp(std::stoi(parts[41]), 0, 100); } catch (...) {}
                        try { pe.softWobble = std::clamp(std::stoi(parts[42]), 0, 100); } catch (...) {}
                        if (parts[40] == "1") engine_entity_set_soft_body(slot, 1);
                    }
                    if (parts.size() > 47) {
                        try { engine_entity_set_cloth_folds(slot, std::stoi(parts[47])); } catch (...) {}
                        try { engine_entity_set_cloth_pin(slot, std::stoi(parts[43])); } catch (...) {}
                        try { engine_entity_set_cloth_weight(slot, std::stoi(parts[44])); } catch (...) {}
                        try { engine_entity_set_cloth_stiffness(slot, std::stoi(parts[45])); } catch (...) {}
                        try { engine_entity_set_cloth_wind(slot, std::stoi(parts[46])); } catch (...) {}
                    }
                    if (parts.size() > 53) {
                        Entity& ze = g.entities[slot];
                        ze.keepSaved = parts[48] == "1";
                        ze.zoneWho = parts[49]; ze.zoneTo = parts[50]; ze.zoneIn = parts[51]; ze.zoneOut = parts[52];
                        ze.zoneOnce = parts[53] == "1";
                    }
                    if (parts.size() > 57) {
                        Entity& fe = g.entities[slot];
                        fe.fx = parts[54];
                        engine_entity_set_fx_auto(slot, parts[55] == "1");
                        try { engine_entity_set_fx_amount(slot, std::stoi(parts[56])); } catch (...) {}
                        try { engine_entity_set_fx_scale(slot, std::stoi(parts[57])); } catch (...) {}
                    }
                    if (parts.size() > 58) { try { engine_entity_set_player(slot, std::stoi(parts[58])); } catch (...) {} }
                    if (parts.size() > 60) { g.entities[slot].look = parts[59]; engine_entity_set_look_fade(slot, std::atoi(parts[60].c_str())); }
                }
            }
            return slot;
        }
    }
    return -1;
}

/* ----- assets (images in <project>/assets) -------------------------------- */

extern "C" int engine_project_asset_count() { return (int)g.projAssets.size(); }

extern "C" const char* engine_project_asset_name(int i) {
    if (i < 0 || i >= (int)g.projAssets.size()) return "";
    return g.projAssets[i].c_str();
}

extern "C" const char* engine_project_asset_path(int i) {
    if (i < 0 || i >= (int)g.projAssets.size()) return "";
    g.projTmp = proj_join(proj_join(g.projRoot, "assets"), g.projAssets[i]);
    return g.projTmp.c_str();
}

extern "C" const char* engine_project_asset_rel(int i) {
    if (i < 0 || i >= (int)g.projAssets.size()) return "";
    g.projTmp = std::string("assets/") + g.projAssets[i];
    return g.projTmp.c_str();
}

extern "C" void engine_project_rescan_assets() {
    if (!g.projLoaded) return;
    proj_scan_dir_multi(proj_join(g.projRoot, "assets"), {}, g.projAssets);
}

/* The project panel asks for its folder every frame. Walking the folder each
   time costs file system calls per file, so the walk runs only when the
   folder (or anything under it) has changed since the last one.
   which: 0 scenes, 1 scripts, 2 assets, 3 prefabs. */
namespace {
struct DirWatch {
    std::string dir;
#ifdef _WIN32
    HANDLE h = INVALID_HANDLE_VALUE;
#endif
    double next = 0.0;   /* when no watch could be made: walk at most this often */
};
DirWatch g_dirWatch[4];

bool dir_watch_changed(DirWatch& w, const std::string& dir) {
    double now = engine_now_ms();
    if (w.dir != dir) {
#ifdef _WIN32
        if (w.h != INVALID_HANDLE_VALUE) FindCloseChangeNotification(w.h);
        w.h = INVALID_HANDLE_VALUE;
#endif
        w.dir = dir;
        w.next = 0.0;
    }
#ifdef _WIN32
    if (w.h == INVALID_HANDLE_VALUE) {
        if (now < w.next) return false;
        std::wstring wd = fs::path(dir).wstring();
        w.h = FindFirstChangeNotificationW(wd.c_str(), TRUE,
                                           FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                           FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);
        w.next = now + 1000.0;
        return true;   /* walk now; changes from here on are reported */
    }
    if (WaitForSingleObject(w.h, 0) != WAIT_OBJECT_0) return false;
    if (!FindNextChangeNotification(w.h)) {
        FindCloseChangeNotification(w.h);
        w.h = INVALID_HANDLE_VALUE;
    }
    return true;
#else
    if (now < w.next) return false;
    w.next = now + 1000.0;
    return true;
#endif
}
} // namespace

extern "C" void engine_project_poll(int which) {
    if (!g.projLoaded || which < 0 || which > 3) return;
    static const char* const dirs[4] = {"scenes", "scripts", "assets", "prefabs"};
    if (!dir_watch_changed(g_dirWatch[which], proj_join(g.projRoot, dirs[which]))) return;
    if (which == 0) engine_project_rescan_scenes();
    else if (which == 1) engine_project_rescan_scripts();
    else if (which == 2) engine_project_rescan_assets();
    else engine_project_rescan_prefabs();
}

static std::string g_lastImport;

static bool import_subdir_ok(const char* into_rel, std::string& out) {
    out.clear();
    if (!into_rel || !into_rel[0]) return true;
    std::string rel = into_rel;
    for (char& c : rel) if (c == '\\') c = '/';
    while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());
    while (!rel.empty() && rel.back() == '/') rel.pop_back();
    if (rel.empty()) return true;
    if (rel.find("..") != std::string::npos) return false;
    out = rel;
    return true;
}

extern "C" int engine_project_import_asset_into(const char* src_path, const char* into_rel) {
    if (!g.projLoaded || !src_path) return 0;
    std::error_code ec;
    fs::path src(src_path);
    if (!fs::exists(src, ec)) return 0;
    std::string sub;
    if (!import_subdir_ok(into_rel, sub)) return 0;
    fs::path assets = fs::path(g.projRoot) / "assets";
    fs::path dstDir = sub.empty() ? assets : (assets / sub);
    fs::path srcAbs = fs::weakly_canonical(src, ec);
    fs::path assetsAbs = fs::weakly_canonical(assets, ec);
    if (!ec) {
        fs::path rel = fs::relative(srcAbs, assetsAbs, ec);
        std::string rels = rel.generic_string();
        if (!ec && !rels.empty() && rels != "." && rels.rfind("..", 0) != 0) {
            g_lastImport = std::string("assets/") + rels;
            return 1;
        }
    }
    fs::create_directories(dstDir, ec);
    if (fs::is_directory(src, ec)) {
        fs::path dst = dstDir / src.filename();
        if (fs::exists(dst, ec)) {
            std::string stem = dst.filename().string();
            int i = 1;
            while (fs::exists(dst, ec)) {
                dst = dstDir / (stem + "_" + std::to_string(i));
                ++i;
            }
        }
        fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec) return 0;
        std::string rel = sub.empty() ? dst.filename().string() : (sub + "/" + dst.filename().string());
        for (char& c : rel) if (c == '\\') c = '/';
        g_lastImport = std::string("assets/") + rel;
        engine_project_rescan_assets();
        return 1;
    }
    fs::path dst = dstDir / src.filename();
    /* if a same-named asset exists, append _1, _2, ... */
    if (fs::exists(dst, ec)) {
        std::string stem = dst.stem().string();
        std::string ext  = dst.extension().string();
        int i = 1;
        while (fs::exists(dst, ec)) {
            dst = dstDir / (stem + "_" + std::to_string(i) + ext);
            ++i;
        }
    }
    fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
    if (ec) return 0;
    if (has_ext_fbx(dst.string())) r3d::fbx_bring_pictures(src.string(), dst.string());
    if (has_ext_gltf(dst.string())) r3d::gltf_bring_parts(src.string(), dst.string());
    std::string rel = sub.empty() ? dst.filename().string() : (sub + "/" + dst.filename().string());
    for (char& c : rel) if (c == '\\') c = '/';
    g_lastImport = std::string("assets/") + rel;
    engine_project_rescan_assets();
    return 1;
}

extern "C" int engine_project_import_asset(const char* src_path) {
    return engine_project_import_asset_into(src_path, nullptr);
}

extern "C" const char* engine_project_last_import() {
    return g_lastImport.c_str();
}

extern "C" int engine_drop_count() {
    return (int)g_dropPaths.size();
}

extern "C" int engine_drop_x() { return g_dropX; }
extern "C" int engine_drop_y() { return g_dropY; }

extern "C" const char* engine_drop_path(int i) {
    if (i < 0 || i >= (int)g_dropPaths.size()) return "";
    g_dropTmp = g_dropPaths[(size_t)i];
    return g_dropTmp.c_str();
}

extern "C" void engine_drop_clear() {
    g_dropPaths.clear();
}

/* Files a build actually reaches. The launch scene is the seed. A scene, script,
   prefab, model, or config is then read, and any project file named in it is
   kept. Scripts that load a scene or spawn a prefab by number keep the whole
   list, because those numbers depend on every file still being there. */

struct ExportCat {
    std::string rel;
    std::string key;
};

static std::vector<ExportCat> g_xcat;
static std::unordered_map<std::string, int> g_xby;
static std::vector<int> g_xqueue;
static std::vector<std::string> g_exportUsed;
static std::unordered_set<std::string> g_exportKeys;
static int g_exportStart = -1;
static int g_xwantScenes = 0;
static int g_xwantPrefabs = 0;

struct XNeedle {
    std::string text;
    int cat = 0;
};
static std::vector<XNeedle> g_xneedles;

static std::string export_norm(std::string s) {
    for (char& c : s) {
        if (c == '\\') c = '/';
        else if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    while (!s.empty() && (s.front() == '/' || s.front() == ' ')) s.erase(s.begin());
    return s;
}

static std::string export_ext(const std::string& key) {
    auto dot = key.rfind('.');
    auto slash = key.rfind('/');
    if (dot == std::string::npos) return "";
    if (slash != std::string::npos && dot < slash) return "";
    return key.substr(dot);
}

static bool export_tok_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

static bool export_hay_has(const std::string& hay, const std::string& needle) {
    if (needle.size() < 5) return false;
    size_t pos = 0;
    while (pos < hay.size()) {
        pos = hay.find(needle, pos);
        if (pos == std::string::npos) return false;
        bool left = pos == 0 || !export_tok_char(hay[pos - 1]);
        size_t end = pos + needle.size();
        bool right = end == hay.size() || !export_tok_char(hay[end]);
        if (left && right) return true;
        pos += 1;
    }
    return false;
}

/* '_' is a break, so proj_spawn_prefab still counts as spawn_prefab. */
static bool export_call_has(const std::string& hay, const std::string& needle) {
    if (needle.empty()) return false;
    size_t pos = 0;
    while (pos < hay.size()) {
        pos = hay.find(needle, pos);
        if (pos == std::string::npos) return false;
        char left = pos == 0 ? ' ' : hay[pos - 1];
        bool leftOk = !((left >= 'a' && left <= 'z') || (left >= '0' && left <= '9'));
        size_t end = pos + needle.size();
        char right = end == hay.size() ? ' ' : hay[end];
        bool rightOk = !((right >= 'a' && right <= 'z') || (right >= '0' && right <= '9'));
        if (leftOk && rightOk) return true;
        pos += 1;
    }
    return false;
}

static bool export_skip_name(const std::string& name) {
    if (name.empty() || name[0] == '.') return true;
    std::string l = export_norm(name);
    return l == "thumbs.db" || l == "desktop.ini";
}

static void export_add_abs(const fs::path& abs, const std::string& rel) {
    std::error_code ec;
    if (!fs::is_regular_file(abs, ec)) return;
    ExportCat c;
    c.rel = rel;
    for (char& ch : c.rel) if (ch == '\\') ch = '/';
    c.key = export_norm(c.rel);
    if (c.key.empty() || g_xby.count(c.key)) return;
    g_xby[c.key] = (int)g_xcat.size();
    g_xcat.push_back(std::move(c));
}

static void export_add_tree(const fs::path& dir, const std::string& prefix) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
    fs::recursive_directory_iterator end;
    while (!ec && it != end) {
        std::error_code rec;
        if (it->is_regular_file(rec) && !rec && !export_skip_name(it->path().filename().string())) {
            std::string rel = fs::relative(it->path(), dir, rec).generic_string();
            if (!rec && !rel.empty()) export_add_abs(it->path(), prefix + rel);
        }
        it.increment(ec);
        if (ec) ec.clear();
    }
}

static bool export_scannable(const std::string& ext) {
    return ext == ".nxa" || ext == ".scene" || ext == ".prefab" ||
           ext == ".obj" || ext == ".mtl" || ext == ".cfg" || ext == ".anim";
}

static bool export_image_ext(const std::string& ext) {
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga";
}

static void export_enqueue_rel(const std::string& rel);

static void export_enqueue_dir_images(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
    fs::directory_iterator end;
    while (!ec && it != end) {
        std::error_code rec;
        if (it->is_regular_file(rec) && !rec) {
            std::string ext = export_ext(export_norm(it->path().filename().string()));
            if (export_image_ext(ext)) {
                std::string rel = fs::relative(it->path(), fs::path(g.projRoot), rec).generic_string();
                if (!rec && !rel.empty()) export_enqueue_rel(rel);
            }
        }
        it.increment(ec);
        if (ec) ec.clear();
    }
}

static void export_enqueue_model_images(const std::string& objRel) {
    fs::path folder = (fs::path(g.projRoot) / fs::path(objRel)).parent_path();
    export_enqueue_dir_images(folder);
    export_enqueue_dir_images(folder / "textures");
    export_enqueue_dir_images(folder / "texture");
}

static void export_enqueue(int idx);

static std::string export_read(const std::string& rel) {
    fs::path p = fs::path(g.projRoot) / fs::path(rel);
    std::ifstream f(p, std::ios::binary);
    if (!f) return "";
    f.seekg(0, std::ios::end);
    std::streamoff n = f.tellg();
    if (n < 0) return "";
    if (n > 2 * 1024 * 1024) n = 2 * 1024 * 1024;
    std::string s((size_t)n, '\0');
    f.seekg(0);
    f.read(&s[0], (std::streamsize)n);
    for (char& c : s) {
        if (c == '\\') c = '/';
        else if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return s;
}

static void export_scan(int idx) {
    if (idx < 0 || idx >= (int)g_xcat.size()) return;
    const std::string& key = g_xcat[idx].key;
    std::string ext = export_ext(key);
    if (!export_scannable(ext)) return;
    std::string hay = export_read(g_xcat[idx].rel);
    if (ext == ".nxa") {
        if (export_call_has(hay, "scene_load_by_index") || export_call_has(hay, "scene_load_game_by_index"))
            g_xwantScenes = 1;
        if (export_call_has(hay, "spawn_prefab"))
            g_xwantPrefabs = 1;
    }
    for (const XNeedle& n : g_xneedles) {
        if (n.cat == idx) continue;
        if (export_hay_has(hay, n.text)) export_enqueue(n.cat);
    }
    /* Model pictures are chosen by filename in the model folder. The OBJ
       usually never writes those names down, so a text scan misses them. */
    if (ext == ".obj") export_enqueue_model_images(g_xcat[idx].rel);
}

static void export_enqueue(int idx) {
    if (idx < 0 || idx >= (int)g_xcat.size()) return;
    const std::string& key = g_xcat[idx].key;
    if (!g_exportKeys.insert(key).second) return;
    std::string ext = export_ext(key);
    /* The game runs bin/<name>.dll. The .nxa and .ebp files are the source. */
    if (ext != ".nxa" && ext != ".ebp") g_exportUsed.push_back(g_xcat[idx].rel);
    if (export_scannable(ext)) g_xqueue.push_back(idx);
    if (ext == ".fbx") {
        export_enqueue_model_images(g_xcat[idx].rel);
        std::error_code ec;
        for (const std::string& f : r3d::fbx_pictures((fs::path(g.projRoot) / g_xcat[idx].rel).string()))
            export_enqueue_rel(fs::relative(f, g.projRoot, ec).generic_string());
    }
    if (ext == ".gltf" || ext == ".glb")
        for (const std::string& f : r3d::gltf_files((fs::path(g.projRoot) / g_xcat[idx].rel).string())) {
            std::error_code ec;
            export_enqueue_rel(fs::relative(f, g.projRoot, ec).generic_string());
        }
    /* its animation settings, which name the files it borrows clips from */
    if (ext == ".fbx" || ext == ".gltf" || ext == ".glb") export_enqueue_rel(g_xcat[idx].rel + ".anim");
    if (ext == ".nxa" && key.rfind("scripts/", 0) == 0 && key.size() > 12) {
        std::string binBase = "bin/" + key.substr(8, key.size() - 12);
        auto itDll = g_xby.find(binBase + ".dll");
        auto itSo  = g_xby.find(binBase + ".so");
        if (itDll != g_xby.end()) export_enqueue(itDll->second);
        if (itSo  != g_xby.end()) export_enqueue(itSo->second);
        if (itDll == g_xby.end() && itSo == g_xby.end())
            log_push("[export] no compiled script binary for " + g_xcat[idx].rel);
    }
}

static void export_enqueue_rel(const std::string& rel) {
    auto it = g_xby.find(export_norm(rel));
    if (it != g_xby.end()) export_enqueue(it->second);
}

static void export_enqueue_prefix(const char* prefix) {
    std::string p = prefix;
    for (int i = 0; i < (int)g_xcat.size(); ++i) {
        if (g_xcat[i].key.rfind(p, 0) == 0) export_enqueue(i);
    }
}

static int export_bucket(const std::string& key) {
    if (key.rfind("scenes/", 0) == 0) return 0;
    if (key.rfind("scripts/", 0) == 0 && export_ext(key) == ".nxa") return 1;
    if (key.rfind("assets/", 0) == 0) return 2;
    if (key.rfind("prefabs/", 0) == 0) return 3;
    return -1;
}

extern "C" int engine_export_used_count() {
    g_xcat.clear();
    g_xby.clear();
    g_xqueue.clear();
    g_xneedles.clear();
    g_exportUsed.clear();
    g_exportKeys.clear();
    g_exportStart = -1;
    g_xwantScenes = 0;
    g_xwantPrefabs = 0;
    if (!g.projLoaded) return 0;

    fs::path root(g.projRoot);
    export_add_tree(root / "scenes", "scenes/");
    export_add_tree(root / "scripts", "scripts/");
    export_add_tree(root / "assets", "assets/");
    export_add_tree(root / "prefabs", "prefabs/");
    export_add_tree(root / "bin", "bin/");
    export_add_abs(root / "splash.cfg", "splash.cfg");
    export_add_abs(root / "ui_themes.cfg", "ui_themes.cfg");
    export_add_abs(root / "input.cfg", "input.cfg");

    std::unordered_set<std::string> seenNeedle;
    for (int i = 0; i < (int)g_xcat.size(); ++i) {
        const std::string& key = g_xcat[i].key;
        auto add = [&](const std::string& text) {
            if (text.size() < 5 || text.find('.') == std::string::npos) return;
            std::string id = text + "\n" + std::to_string(i);
            if (!seenNeedle.insert(id).second) return;
            g_xneedles.push_back(XNeedle{ text, i });
        };
        add(key);
        auto slash = key.rfind('/');
        if (slash != std::string::npos) add(key.substr(slash + 1));
        auto first = key.find('/');
        if (first != std::string::npos && first + 1 < key.size()) add(key.substr(first + 1));
    }

    if (!g.projScenes.empty()) {
        g_exportStart = 0;
        if (!g.projStart.empty()) {
            std::string want = export_norm(g.projStart);
            for (int i = 0; i < (int)g.projScenes.size(); ++i) {
                if (export_norm(g.projScenes[i]) == want) { g_exportStart = i; break; }
            }
        }
        export_enqueue_rel(g.projScenes[g_exportStart]);
    }
    export_enqueue_rel("splash.cfg");
    export_enqueue_rel("ui_themes.cfg");
    export_enqueue_rel("input.cfg");
    for (const SplashItem& s : g_splash) export_enqueue_rel(s.image);

    bool pulledScenes = false;
    bool pulledPrefabs = false;
    for (;;) {
        size_t q = 0;
        while (q < g_xqueue.size()) {
            int idx = g_xqueue[q++];
            export_scan(idx);
        }
        if (g_xwantScenes && !pulledScenes) {
            pulledScenes = true;
            log_push("[export] a script loads a scene by number, so every scene is included");
            export_enqueue_prefix("scenes/");
            continue;
        }
        if (g_xwantPrefabs && !pulledPrefabs) {
            pulledPrefabs = true;
            log_push("[export] a script spawns a prefab by number, so every prefab is included");
            export_enqueue_prefix("prefabs/");
            continue;
        }
        break;
    }

    int kept[4] = { 0, 0, 0, 0 };
    int left[4] = { 0, 0, 0, 0 };
    for (const ExportCat& c : g_xcat) {
        int b = export_bucket(c.key);
        if (b < 0) continue;
        if (g_exportKeys.count(c.key)) kept[b] += 1;
        else left[b] += 1;
    }
    std::string startName = "(none)";
    if (g_exportStart >= 0 && g_exportStart < (int)g.projScenes.size()) {
        startName = g.projScenes[g_exportStart];
        for (char& ch : startName) if (ch == '\\') ch = '/';
    }
    log_push("[export] launch scene " + startName +
             ": " + std::to_string(kept[0]) + " scenes, " +
             std::to_string(kept[1]) + " scripts, " +
             std::to_string(kept[2]) + " assets, " +
             std::to_string(kept[3]) + " prefabs");
    int leftN = left[0] + left[1] + left[2] + left[3];
    if (leftN == 0) log_push("[export] nothing unused");
    else {
        log_push("[export] left out " + std::to_string(left[0]) + " scenes, " +
                 std::to_string(left[1]) + " scripts, " +
                 std::to_string(left[2]) + " assets, " +
                 std::to_string(left[3]) + " prefabs");
    }
    return (int)g_exportUsed.size();
}

extern "C" const char* engine_export_used_rel(int i) {
    if (i < 0 || i >= (int)g_exportUsed.size()) return "";
    return g_exportUsed[i].c_str();
}

extern "C" int engine_export_used_has(const char* rel) {
    if (!rel) return 0;
    return g_exportKeys.count(export_norm(rel)) ? 1 : 0;
}

extern "C" int engine_export_start_index() {
    return g_exportStart;
}

/* ----- file-open dialog (Win32 GetOpenFileName) ---------------------------- */

/* Win32 OPENFILENAME wants its filter as "Label\0pattern\0Label2\0pattern2\0\0".
 * We can't smuggle that through Nexa's c_str(), so callers pass it as
 * "Label|pattern|Label2|pattern2" and we convert pipes -> NULs here. */
#ifdef _WIN32
extern "C" const char* engine_open_file_dialog(const char* title,
                                               const char* filter,
                                               const char* initial_dir) {
    static std::string cached;
    cached.clear();

    std::string f = (filter && *filter) ? filter : "All files|*.*";
    /* convert | to NULs and append double-NUL terminator */
    std::string filterBuf;
    filterBuf.reserve(f.size() + 2);
    for (char c : f) filterBuf.push_back(c == '|' ? '\0' : c);
    filterBuf.push_back('\0');
    filterBuf.push_back('\0');

    char buf[1024] = {0};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = g.hwnd;
    ofn.lpstrFilter = filterBuf.c_str();
    ofn.lpstrFile   = buf;
    ofn.nMaxFile    = sizeof(buf);
    ofn.lpstrTitle  = (title && *title) ? title : nullptr;
    ofn.lpstrInitialDir = (initial_dir && *initial_dir) ? initial_dir : nullptr;
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn) == FALSE) return "";
    cached = buf;
    return cached.c_str();
}

/* ----- folder picker (Vista+ IFileOpenDialog in folder mode) --------------- */

static std::string wide_to_acp(const wchar_t* w) {
    if (!w) return "";
    int n = WideCharToMultiByte(CP_ACP, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return "";
    std::string s((size_t)n - 1, '\0');
    WideCharToMultiByte(CP_ACP, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}

/* Returns the chosen folder, or "" if cancelled. */
extern "C" const char* engine_open_folder_dialog(const char* title, const char* initial_dir) {
    static std::string cached;
    cached.clear();
    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_IFileOpenDialog, (void**)&dlg))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        if (title && *title) {
            std::wstring wt(title, title + strlen(title));
            dlg->SetTitle(wt.c_str());
        }
        if (initial_dir && *initial_dir) {
            /* Start in the nearest folder that exists (an export folder is
               only made on the first export): a missing one makes Windows
               fall back to Documents. Backslashes only. */
            std::string start_dir = initial_dir;
            for (char& c : start_dir) if (c == '/') c = '\\';
            std::error_code ec;
            while (!start_dir.empty() && !fs::is_directory(fs::path(start_dir), ec)) {
                size_t cut = start_dir.find_last_of('\\');
                if (cut == std::string::npos || cut < 2) { start_dir.clear(); break; }
                start_dir.resize(cut);
            }
            if (start_dir.size() == 2 && start_dir[1] == ':') start_dir += '\\';
            int n = MultiByteToWideChar(CP_ACP, 0, start_dir.c_str(), -1, nullptr, 0);
            std::wstring wd((size_t)n, L'\0');
            MultiByteToWideChar(CP_ACP, 0, start_dir.c_str(), -1, &wd[0], n);
            IShellItem* start = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(wd.c_str(), nullptr, IID_IShellItem, (void**)&start))) {
                dlg->SetFolder(start);
                start->Release();
            }
        }
        if (SUCCEEDED(dlg->Show(g.hwnd))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item))) {
                PWSTR p = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
                    cached = wide_to_acp(p);
                    CoTaskMemFree(p);
                }
                item->Release();
            }
        }
        dlg->Release();
    }
    if (SUCCEEDED(init)) CoUninitialize();
    return cached.c_str();
}

/* ----- clipboard ------------------------------------------------------------- */

/* First line of the clipboard's text, trimmed, with one pair of surrounding
 * quotes removed (Explorer's "Copy as path" adds them). For single-line
 * fields; "" when the clipboard holds no text. */
extern "C" const char* engine_clipboard_line() {
    static std::string cached;
    cached.clear();
    if (!OpenClipboard(g.hwnd)) return "";
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t* w = (const wchar_t*)GlobalLock(h);
        if (w) {
            cached = wide_to_acp(w);
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    size_t eol = cached.find_first_of("\r\n");
    if (eol != std::string::npos) cached.resize(eol);
    size_t a = cached.find_first_not_of(" \t");
    size_t b = cached.find_last_not_of(" \t");
    cached = (a == std::string::npos) ? std::string() : cached.substr(a, b - a + 1);
    if (cached.size() >= 2 && cached.front() == '"' && cached.back() == '"')
        cached = cached.substr(1, cached.size() - 2);
    return cached.c_str();
}

extern "C" void engine_clipboard_set(const char* text) {
    if (!text) text = "";
    int n = MultiByteToWideChar(CP_ACP, 0, text, -1, nullptr, 0);
    if (n <= 0) return;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)n * sizeof(wchar_t));
    if (!mem) return;
    wchar_t* w = (wchar_t*)GlobalLock(mem);
    if (!w) { GlobalFree(mem); return; }
    MultiByteToWideChar(CP_ACP, 0, text, -1, w, n);
    GlobalUnlock(mem);
    if (!OpenClipboard(g.hwnd)) { GlobalFree(mem); return; }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
    CloseClipboard();
}
#else
static const char* lx_pick(const char* title, const char* filter, const char* dir, bool folder) {
    static std::string cached[2];
    bool none = false;
    std::string from = dir ? dir : "";
    for (char& c : from) if (c == '\\') c = '/';
    cached[folder] = eyescire_linux::pick_path(title, filter, from.c_str(), folder, none);
    if (none) log_push("[editor] no file chooser found: install zenity or kdialog");
    return cached[folder].c_str();
}
extern "C" const char* engine_open_file_dialog(const char* title, const char* filter, const char* initial_dir) {
    return lx_pick(title, filter && *filter ? filter : "All files|*.*", initial_dir, false);
}
extern "C" const char* engine_open_folder_dialog(const char* title, const char* initial_dir) {
    return lx_pick(title, "", initial_dir, true);
}
extern "C" const char* engine_clipboard_line() {
    static std::string cached;
    cached = eyescire_linux::clipboard_get();
    size_t eol = cached.find_first_of("\r\n");
    if (eol != std::string::npos) cached.resize(eol);
    size_t a = cached.find_first_not_of(" \t"), b = cached.find_last_not_of(" \t");
    cached = a == std::string::npos ? std::string() : cached.substr(a, b - a + 1);
    if (cached.size() >= 2 && cached.front() == '"' && cached.back() == '"') cached = cached.substr(1, cached.size() - 2);
    return cached.c_str();
}
extern "C" void engine_clipboard_set(const char* text) { eyescire_linux::clipboard_set(text ? text : ""); }
#endif

extern "C" int engine_project_recent_count() { return (int)g.projRecent.size(); }
extern "C" const char* engine_project_recent(int i) {
    if (i < 0 || i >= (int)g.projRecent.size()) return "";
    return g.projRecent[i].c_str();
}
extern "C" void engine_project_recent_set_file(const char* path) {
    if (path) g.projRecentFile = path;
}
extern "C" void engine_project_recent_load() {
    g.projRecent.clear();
    if (g.projRecentFile.empty()) return;
    std::ifstream f(g.projRecentFile);
    if (!f) return;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) g.projRecent.push_back(line);
        if (g.projRecent.size() >= 16) break;
    }
}
extern "C" void engine_project_recent_save() {
    if (g.projRecentFile.empty()) return;
    std::ostringstream f;
    for (auto& p : g.projRecent) f << p << "\n";
    write_file_safe(g.projRecentFile, f.str(), false);
}
extern "C" void engine_project_recent_push(const char* path) {
    if (!path) return;
    std::string p = path;
    g.projRecent.erase(std::remove(g.projRecent.begin(), g.projRecent.end(), p),
                       g.projRecent.end());
    g.projRecent.insert(g.projRecent.begin(), p);
    if (g.projRecent.size() > 16) g.projRecent.resize(16);
    engine_project_recent_save();
}
extern "C" void engine_project_recent_remove(const char* path) {
    if (!path) return;
    std::string p = path;
    g.projRecent.erase(std::remove(g.projRecent.begin(), g.projRecent.end(), p),
                       g.projRecent.end());
    engine_project_recent_save();
}
extern "C" void engine_project_recent_clear() {
    g.projRecent.clear();
    engine_project_recent_save();
}

/* ============================================================ */
/*  Camera view                                                 */
/* ============================================================ */

extern "C" void engine_view_set(float cam_x, float cam_y, float zoom,
                                int view_x, int view_y, int view_w, int view_h) {
    g.viewCamX = std::isfinite(cam_x) ? cam_x : 0.0f;
    g.viewCamY = std::isfinite(cam_y) ? cam_y : 0.0f;
    g.viewZoom = (!std::isfinite(zoom) || zoom < 0.05f) ? 0.05f : zoom;
    g.viewX = view_x;
    g.viewY = view_y;
    g.viewW = view_w;
    g.viewH = view_h;
}
extern "C" float engine_view_cam_x() { return g.viewCamX; }
extern "C" float engine_view_cam_y() { return g.viewCamY; }
extern "C" float engine_view_zoom()  { return g.viewZoom; }
extern "C" int   engine_view_x() { return g.viewX; }
extern "C" int   engine_view_y() { return g.viewY; }
extern "C" int   engine_view_w() { return g.viewW; }
extern "C" int   engine_view_h() { return g.viewH; }

extern "C" int engine_screen_to_world_x(int sx) {
    return (int)std::floor((sx - g.viewX) / g.viewZoom + g.viewCamX);
}
extern "C" int engine_screen_to_world_y(int sy) {
    return (int)std::floor((sy - g.viewY) / g.viewZoom + g.viewCamY);
}
extern "C" int engine_world_to_screen_x(int wx) {
    return g.viewX + (int)std::floor((wx - g.viewCamX) * g.viewZoom);
}
extern "C" int engine_world_to_screen_y(int wy) {
    return g.viewY + (int)std::floor((wy - g.viewCamY) * g.viewZoom);
}
extern "C" int engine_world_to_screen_len(int wl) {
    return (int)std::floor(wl * g.viewZoom);
}

/* ============================================================ */
/*  Tilemap                                                     */
/* ============================================================ */

static int tile_in_bounds(int tx, int ty) {
    return tx >= 0 && ty >= 0 && tx < g_tiles.w && ty < g_tiles.h;
}

static uint8_t tile_get(int tx, int ty) {
    if (!tile_in_bounds(tx, ty)) return 0;
    return g_tiles.cells[(size_t)ty * (size_t)g_tiles.w + (size_t)tx];
}

static void tile_set(int tx, int ty, int id) {
    if (!tile_in_bounds(tx, ty)) return;
    if (id < 0) id = 0;
    if (id > 255) id = 255;
    g_tiles.cells[(size_t)ty * (size_t)g_tiles.w + (size_t)tx] = (uint8_t)id;
}

static int tile_is_solid(int tx, int ty) {
    uint8_t id = tile_get(tx, ty);
    return g_tiles.defs[id].solid ? 1 : 0;
}

static uint32_t noise_hash(int x, int y, int seed) {
    /* All three products overflow int for any realistic coordinate, which is
       signed overflow, which is undefined. Left signed, -O2 is entitled to
       assume it cannot happen and the results stop obeying arithmetic (a
       following `% 1000` was being folded away at some call sites). Do the
       mixing in unsigned, where wrapping is defined. */
    uint32_t n = (uint32_t)x * 374761393u
               + (uint32_t)y * 668265263u
               + (uint32_t)seed * 1442695041u;
    n = (n ^ (n >> 13)) * 1274126177u;
    n ^= n >> 16;
    return n;
}

extern "C" int engine_noise1(int x, int seed) {
    int x0 = x >> 4;
    int t = x & 15;
    int a = (int)(noise_hash(x0, 0, seed) & 1023);
    int b = (int)(noise_hash(x0 + 1, 0, seed) & 1023);
    return a + (b - a) * t / 16;
}

extern "C" int engine_noise2(int x, int y, int seed) {
    return (int)(noise_hash(x, y, seed) & 1023);
}

extern "C" int engine_tilemap_create(int w, int h, int tile_size) {
    if (w < 8) w = 8;
    if (h < 8) h = 8;
    if (w > 4096) w = 4096;
    if (h > 4096) h = 4096;
    if (tile_size < 4) tile_size = 4;
    if (tile_size > 128) tile_size = 128;
    g_tiles.w = w;
    g_tiles.h = h;
    g_tiles.tile = tile_size;
    g_tiles.cells.assign((size_t)w * (size_t)h, 0);
    g_tiles.cursorTx = -1;
    g_tiles.cursorTy = -1;
    if (!g_tiles.defs[0].solid && g_tiles.defs[0].r == 0 && g_tiles.defs[0].sprite.empty()) {
        g_tiles.defs[0] = TileDef{};
    }
    return 1;
}

extern "C" void engine_tilemap_destroy() {
    g_tiles.w = 0;
    g_tiles.h = 0;
    g_tiles.cells.clear();
    g_tiles.cursorTx = -1;
    g_tiles.cursorTy = -1;
}

extern "C" int engine_tilemap_active() {
    if (g_tilemap_draw_hidden) return 0;
    return (g_tiles.w > 0 && g_tiles.h > 0) ? 1 : 0;
}
extern "C" int engine_tilemap_width() { return g_tiles.w; }
extern "C" int engine_tilemap_height() { return g_tiles.h; }
extern "C" int engine_tilemap_tile_size() { return g_tiles.tile; }

extern "C" int engine_tilemap_get(int tx, int ty) { return (int)tile_get(tx, ty); }
extern "C" void engine_tilemap_set(int tx, int ty, int id) { tile_set(tx, ty, id); }

extern "C" void engine_tilemap_fill(int tx, int ty, int tw, int th, int id) {
    if (id < 0) id = 0;
    if (id > 255) id = 255;
    int x0 = std::max(0, tx);
    int y0 = std::max(0, ty);
    int x1 = std::min(g_tiles.w, tx + tw);
    int y1 = std::min(g_tiles.h, ty + th);
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            g_tiles.cells[(size_t)y * (size_t)g_tiles.w + (size_t)x] = (uint8_t)id;
        }
    }
}

extern "C" void engine_tilemap_fill_column(int tx, int y0, int y1, int id) {
    if (tx < 0 || tx >= g_tiles.w) return;
    if (id < 0) id = 0;
    if (id > 255) id = 255;
    if (y0 < 0) y0 = 0;
    if (y1 > g_tiles.h) y1 = g_tiles.h;
    if (y0 > y1) std::swap(y0, y1);
    for (int y = y0; y < y1; ++y) {
        g_tiles.cells[(size_t)y * (size_t)g_tiles.w + (size_t)tx] = (uint8_t)id;
    }
}

extern "C" void engine_tilemap_define(int id, int r, int g_, int b, int solid, const char* sprite) {
    if (id < 0 || id > 255) return;
    TileDef& d = g_tiles.defs[id];
    d.r = r; d.g = g_; d.b = b;
    d.r2 = std::max(0, r - 28);
    d.g2 = std::max(0, g_ - 28);
    d.b2 = std::max(0, b - 28);
    d.solid = solid ? 1 : 0;
    d.sprite = sprite ? sprite : "";
    d.spriteId = 0;
    d.variantIds.clear();
    d.sheetId = 0;
    d.sheetFrames.clear();
    for (int m = 0; m < 16; ++m) d.autoFrames[m].clear();
    d.autotile = 0;
    d.autoOverride = 0;
    if (!d.sprite.empty()) {
        d.spriteId = engine_image_load_cached(d.sprite.c_str());
        if (d.spriteId != 0) d.variantIds.push_back(d.spriteId);
    }
}

extern "C" void engine_tilemap_add_variant(int id, const char* sprite) {
    if (id < 0 || id > 255 || !sprite || !*sprite) return;
    TileDef& d = g_tiles.defs[id];
    int sid = engine_image_load_cached(sprite);
    if (sid == 0) return;
    if (d.spriteId == 0) {
        d.sprite = sprite;
        d.spriteId = sid;
    }
    for (int existing : d.variantIds) {
        if (existing == sid) return;
    }
    d.variantIds.push_back(sid);
}

extern "C" void engine_tilemap_sheet(int id, const char* path, int cell, int stride) {
    if (id < 0 || id > 255 || !path || !*path) return;
    TileDef& d = g_tiles.defs[id];
    if (cell < 1) cell = 16;
    if (stride < cell) stride = cell;
    d.sheetCell = cell;
    d.sheetStride = stride;
    d.sheetFrames.clear();
    d.sheetId = engine_image_load_cached(path);
}

extern "C" void engine_tilemap_sheet_cell(int id, int col, int row) {
    if (id < 0 || id > 255) return;
    TileDef& d = g_tiles.defs[id];
    if (d.sheetId == 0) return;
    if (col < 0 || row < 0) return;
    TileSheetFrame f;
    f.sx = col * d.sheetStride;
    f.sy = row * d.sheetStride;
    f.sw = d.sheetCell;
    f.sh = d.sheetCell;
    f.tilesX = 1;
    f.tilesY = 1;
    f.stride = d.sheetStride;
    d.sheetFrames.push_back(f);
}

extern "C" void engine_tilemap_sheet_block(int id, int col, int row) {
    if (id < 0 || id > 255) return;
    TileDef& d = g_tiles.defs[id];
    if (d.sheetId == 0) return;
    if (col < 0 || row < 0) return;
    TileSheetFrame f;
    f.sx = col * d.sheetStride;
    f.sy = row * d.sheetStride;
    f.sw = d.sheetCell;
    f.sh = d.sheetCell;
    f.tilesX = 2;
    f.tilesY = 2;
    f.stride = d.sheetStride;
    d.sheetFrames.push_back(f);
}

/* Load a Terraria-style autotile sheet: a grid of `cell`-pixel frames on a
   `stride` pitch (16 on 18, i.e. a 2px gutter, for Terraria's own sheets),
   where each frame is a complete tile drawn for one particular arrangement of
   neighbours.

   Which arrangement is read off the art rather than taken from a table. Such
   sheets mark a block's exposed sides with a dark outline and round the
   corners off into transparency, so an edge is exposed when at least half of
   its pixels are transparent or outline-dark. That is a property of what the
   frame depicts; the row/column it happens to sit in is a property of one
   sheet, and hardcoding that is what produced vertical stripes and blobs when
   this was tried before - the numbers were a guess at someone else's layout.
   Reading the art also means a replacement sheet just works. */
extern "C" void engine_tilemap_sheet_autotile(int id, const char* path,
                                              int cell, int stride,
                                              int use_cols, int use_rows) {
    if (id < 0 || id > 255 || !path || !*path) return;
    TileDef& d = g_tiles.defs[id];
    if (cell < 1) cell = 16;
    if (stride < cell) stride = cell;
    d.sheetCell = cell;
    d.sheetStride = stride;
    d.sheetFrames.clear();
    for (int m = 0; m < 16; ++m) d.autoFrames[m].clear();
    d.autotile = 0;
    d.autoOverride = 0;

    d.sheetId = engine_image_load_cached(path);
    if (d.sheetId == 0) return;
    auto it = g.images.find(d.sheetId);
#ifdef _WIN32
    if (it == g.images.end() || !it->second.bmp) return;
    Gdiplus::Bitmap* bmp = it->second.bmp;
    int iw = (int)bmp->GetWidth();
    int ih = (int)bmp->GetHeight();
    if (iw < cell || ih < cell) return;

    Gdiplus::Rect rc(0, 0, iw, ih);
    Gdiplus::BitmapData bd;
    if (bmp->LockBits(&rc, Gdiplus::ImageLockModeRead,
                      PixelFormat32bppARGB, &bd) != Gdiplus::Ok) return;
    const uint8_t* base = (const uint8_t*)bd.Scan0;
    ptrdiff_t bmp_stride = bd.Stride;
#else
    if (it == g.images.end() || !it->second.bmp) return;
    cairo_surface_flush(it->second.bmp);
    int iw = it->second.w;
    int ih = it->second.h;
    if (iw < cell || ih < cell) return;
    const uint8_t* base = cairo_image_surface_get_data(it->second.bmp);
    ptrdiff_t bmp_stride = cairo_image_surface_get_stride(it->second.bmp);
    if (!base) return;
#endif

    /* 32bppARGB is BGRA in memory, so blue is the low byte. */
    auto px = [&](int x, int y) -> const uint8_t* {
        return base + (ptrdiff_t)y * bmp_stride + (ptrdiff_t)x * 4;
    };
    auto edge_exposed = [&](int x0, int y0, int side) {
        int hits = 0;
        for (int k = 0; k < cell; ++k) {
            int x = (side == 2) ? x0 : (side == 3) ? x0 + cell - 1 : x0 + k;
            int y = (side == 0) ? y0 : (side == 1) ? y0 + cell - 1 : y0 + k;
            const uint8_t* p = px(x, y);
            if (p[3] < 128) { ++hits; continue; }
            if ((p[2] * 2 + p[1] * 5 + p[0]) / 8 < 55) ++hits;
        }
        return hits * 2 >= cell;
    };

    int cols = (iw + stride - cell) / stride;
    int rows = (ih + stride - cell) / stride;
    /* A sheet often holds several complete sets side by side - one per blend
       style. Pooling them all puts unrelated art in the same bucket, so
       neighbouring cells get frames drawn in different styles and the ground
       looks like a patchwork. use_cols/use_rows bound it to one set. */
    if (use_cols > 0 && use_cols < cols) cols = use_cols;
    if (use_rows > 0 && use_rows < rows) rows = use_rows;
    int total = 0;
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            int x0 = c * stride;
            int y0 = r * stride;
            if (x0 + cell > iw || y0 + cell > ih) continue;

            int opaque_px = 0;
            for (int j = 0; j < cell; ++j) {
                for (int i = 0; i < cell; ++i) {
                    if (px(x0 + i, y0 + j)[3] >= 128) ++opaque_px;
                }
            }
            if (opaque_px == 0) continue;     /* unused slot in the sheet */

            int m = 0;
            if (edge_exposed(x0, y0, 0)) m |= 1;
            if (edge_exposed(x0, y0, 1)) m |= 2;
            if (edge_exposed(x0, y0, 2)) m |= 4;
            if (edge_exposed(x0, y0, 3)) m |= 8;

            TileSheetFrame f;
            f.sx = x0;
            f.sy = y0;
            f.sw = cell;
            f.sh = cell;
            f.tilesX = 1;
            f.tilesY = 1;
            f.stride = stride;
            f.opaque = (opaque_px == cell * cell) ? 1 : 0;
            d.autoFrames[m].push_back(f);
            ++total;
        }
    }
#ifdef _WIN32
    bmp->UnlockBits(&bd);
#endif
    if (total == 0) return;

    /* Any arrangement the sheet has no art for borrows from the closest one
       it does, so a cell never renders as a hole. Which buckets were real is
       snapshotted first, or a filled-in bucket could be copied onward. */
    bool have[16];
    for (int m = 0; m < 16; ++m) have[m] = !d.autoFrames[m].empty();
    for (int m = 0; m < 16; ++m) {
        if (have[m]) continue;
        int best = -1;
        int bestDist = 99;
        for (int n = 0; n < 16; ++n) {
            if (!have[n]) continue;
            int dist = 0;
            for (int bit = 0; bit < 4; ++bit) {
                if (((m >> bit) & 1) != ((n >> bit) & 1)) ++dist;
            }
            if (dist < bestDist) { bestDist = dist; best = n; }
        }
        if (best >= 0) d.autoFrames[m] = d.autoFrames[best];
    }
    d.autotile = 1;

    char msg[256];
    snprintf(msg, sizeof(msg),
             "[tilemap] autotile id=%d %dx%d cells, %d frames", id, cols, rows, total);
    engine_log(msg);
}

/* Pin a specific sheet frame to a specific neighbour arrangement. The first
   call for a mask replaces whatever engine_tilemap_sheet_autotile derived for
   it; later calls add variants.

   Needed for the fully-enclosed case. Every other arrangement is identifiable
   from the art because its open sides carry an outline, but a surrounded frame
   and a "covered by a neighbouring block type" blend frame both have four
   clean edges and cannot be told apart that way. Guessing wrong there is
   costly: enclosed cells are most of what is on screen underground. */
extern "C" void engine_tilemap_autotile_frame(int id, int mask, int col, int row) {
    if (id < 0 || id > 255 || mask < 0 || mask > 15) return;
    if (col < 0 || row < 0) return;
    TileDef& d = g_tiles.defs[id];
    if (d.sheetId == 0) return;
    auto it = g.images.find(d.sheetId);
    int cell = d.sheetCell;
    int stride = d.sheetStride;
    int x0 = col * stride;
    int y0 = row * stride;
#ifdef _WIN32
    if (it == g.images.end() || !it->second.bmp) return;
    Gdiplus::Bitmap* bmp = it->second.bmp;
    if (x0 + cell > (int)bmp->GetWidth() || y0 + cell > (int)bmp->GetHeight()) return;
#else
    if (it == g.images.end() || !it->second.bmp) return;
    if (x0 + cell > it->second.w || y0 + cell > it->second.h) return;
#endif

    if ((d.autoOverride & (1 << mask)) == 0) {
        d.autoFrames[mask].clear();
        d.autoOverride |= (1 << mask);
    }

    /* Opacity decides whether the frame can skip the transparency mask. */
    int opaque_px = 0;
#ifdef _WIN32
    Gdiplus::Rect rc(x0, y0, cell, cell);
    Gdiplus::BitmapData bd;
    if (bmp->LockBits(&rc, Gdiplus::ImageLockModeRead,
                      PixelFormat32bppARGB, &bd) == Gdiplus::Ok) {
        for (int j = 0; j < cell; ++j) {
            const uint8_t* p = (const uint8_t*)bd.Scan0 + (ptrdiff_t)j * bd.Stride;
            for (int i = 0; i < cell; ++i) {
                if (p[i * 4 + 3] >= 128) ++opaque_px;
            }
        }
        bmp->UnlockBits(&bd);
    }
#else
    cairo_surface_flush(it->second.bmp);
    const uint8_t* sdata = cairo_image_surface_get_data(it->second.bmp);
    int sstride = cairo_image_surface_get_stride(it->second.bmp);
    if (sdata) {
        for (int j = 0; j < cell; ++j) {
            const uint8_t* p = sdata + (ptrdiff_t)(y0 + j) * sstride + (ptrdiff_t)x0 * 4;
            for (int i = 0; i < cell; ++i) {
                if (p[i * 4 + 3] >= 128) ++opaque_px;
            }
        }
    }
#endif

    TileSheetFrame f;
    f.sx = x0;
    f.sy = y0;
    f.sw = cell;
    f.sh = cell;
    f.tilesX = 1;
    f.tilesY = 1;
    f.stride = stride;
    f.opaque = (opaque_px == cell * cell) ? 1 : 0;
    d.autoFrames[mask].push_back(f);
    d.autotile = 1;
}

extern "C" void engine_tilemap_backdrop_clear() { g_backdrop.clear(); }

/* Add a parallax layer. par is per-mille of camera movement: 0 pins the layer
   to the screen, 1000 moves it with the world, so distant scenery wants a
   small number. fill_view stretches the layer over the whole view in screen
   space (for a sky); otherwise its bottom edge sits on world Y anchor_y and it
   is drawn at scale per-mille of native size, in world pixels. */
extern "C" void engine_tilemap_backdrop_add(int image_id, int par,
                                            int anchor_y, int scale,
                                            int fill_view) {
    if (image_id == 0) return;
    if (g_backdrop.size() >= 8) return;
    BackdropLayer L;
    L.imageId = image_id;
    L.par = par;
    L.anchorY = anchor_y;
    L.scale = (scale > 0) ? scale : 1000;
    L.fillView = fill_view ? 1 : 0;
    g_backdrop.push_back(L);
}

extern "C" int engine_tilemap_solid(int tx, int ty) { return tile_is_solid(tx, ty); }
extern "C" int engine_tilemap_solid_at(int px, int py) {
    if (g_tiles.tile <= 0) return 0;
    return tile_is_solid(px / g_tiles.tile, py / g_tiles.tile);
}

static int rect_hits_solid(int x, int y, int w, int h) {
    if (g_tiles.tile <= 0 || w <= 0 || h <= 0) return 0;
    int x0 = x / g_tiles.tile;
    int y0 = y / g_tiles.tile;
    int x1 = (x + w - 1) / g_tiles.tile;
    int y1 = (y + h - 1) / g_tiles.tile;
    for (int ty = y0; ty <= y1; ++ty) {
        for (int tx = x0; tx <= x1; ++tx) {
            if (tile_is_solid(tx, ty)) return 1;
        }
    }
    return 0;
}

extern "C" int engine_tilemap_collide_rect(int x, int y, int w, int h) {
    return rect_hits_solid(x, y, w, h);
}

static int resolve_axis(int* pos, int size, int delta, int other, int other_size, int horizontal) {
    int hit = 0;
    if (delta == 0) return 0;
    int next = *pos + delta;
    if (!rect_hits_solid(horizontal ? next : other,
                         horizontal ? other : next,
                         horizontal ? size : other_size,
                         horizontal ? other_size : size)) {
        *pos = next;
        return 0;
    }
    int step = (delta > 0) ? 1 : -1;
    int remaining = (delta > 0) ? delta : -delta;
    while (remaining > 0) {
        int trial = *pos + step;
        if (rect_hits_solid(horizontal ? trial : other,
                            horizontal ? other : trial,
                            horizontal ? size : other_size,
                            horizontal ? other_size : size)) {
            hit = 1;
            break;
        }
        *pos = trial;
        --remaining;
    }
    return hit;
}

extern "C" void engine_tilemap_move(int x, int y, int w, int h, int dx, int dy) {
    g_tiles.lastHitX = 0;
    g_tiles.lastHitY = 0;
    g_tiles.lastGrounded = 0;
    if (g_tiles.w <= 0) {
        g_tiles.lastX = x + dx;
        g_tiles.lastY = y + dy;
        return;
    }
    int nx = x;
    int ny = y;
    g_tiles.lastHitX = resolve_axis(&nx, w, dx, ny, h, 1);
    g_tiles.lastHitY = resolve_axis(&ny, h, dy, nx, w, 0);
    if (dy >= 0 && rect_hits_solid(nx, ny + 1, w, h)) g_tiles.lastGrounded = 1;
    g_tiles.lastX = nx;
    g_tiles.lastY = ny;
}

extern "C" int engine_tilemap_last_x() { return g_tiles.lastX; }
extern "C" int engine_tilemap_last_y() { return g_tiles.lastY; }
extern "C" int engine_tilemap_last_hit_x() { return g_tiles.lastHitX; }
extern "C" int engine_tilemap_last_hit_y() { return g_tiles.lastHitY; }
extern "C" int engine_tilemap_last_grounded() { return g_tiles.lastGrounded; }

extern "C" void engine_tilemap_move_entity(int slot, int dx, int dy) {
    if (!active_slot(slot)) return;
    Entity& e = g.entities[slot];
    engine_tilemap_move(e.x, e.y, e.w, e.h, dx, dy);
    e.x = g_tiles.lastX;
    e.y = g_tiles.lastY;
}

extern "C" int engine_tilemap_world_to_tile_x(int px) {
    if (g_tiles.tile <= 0) return 0;
    return px / g_tiles.tile;
}
extern "C" int engine_tilemap_world_to_tile_y(int py) {
    if (g_tiles.tile <= 0) return 0;
    return py / g_tiles.tile;
}
extern "C" int engine_tilemap_tile_to_world_x(int tx) { return tx * g_tiles.tile; }
extern "C" int engine_tilemap_tile_to_world_y(int ty) { return ty * g_tiles.tile; }

extern "C" int engine_tilemap_surface_y(int tx) {
    if (!tile_in_bounds(tx, 0)) return g_tiles.h;
    for (int y = 0; y < g_tiles.h; ++y) {
        if (tile_is_solid(tx, y)) return y;
    }
    return g_tiles.h;
}

extern "C" void engine_tilemap_set_sky(int r, int g_, int b) {
    g_tiles.skyR = r;
    g_tiles.skyG = g_;
    g_tiles.skyB = b;
}

extern "C" void engine_tilemap_set_cursor(int tx, int ty) {
    g_tiles.cursorTx = tx;
    g_tiles.cursorTy = ty;
}

extern "C" void engine_tilemap_noise_replace(int from_id, int to_id,
                                             int y0, int y1,
                                             int threshold, int seed, int freq) {
    if (g_tiles.w <= 0) return;
    if (freq < 1) freq = 1;
    if (y0 < 0) y0 = 0;
    if (y1 > g_tiles.h) y1 = g_tiles.h;
    for (int y = y0; y < y1; ++y) {
        for (int x = 0; x < g_tiles.w; ++x) {
            size_t i = (size_t)y * (size_t)g_tiles.w + (size_t)x;
            if (g_tiles.cells[i] != (uint8_t)from_id) continue;
            int n = engine_noise2(x / freq, y / freq, seed);
            int n2 = engine_noise2(x / (freq + 2), y / (freq + 1), seed + 17);
            if (((n + n2) / 2) > threshold) g_tiles.cells[i] = (uint8_t)to_id;
        }
    }
}

static void tile_fill_px(int x, int y, int w, int h, int r, int g_, int b) {
#ifdef _WIN32
    if (!g.backDC || w <= 0 || h <= 0) return;
    RECT rc{ x, y, x + w, y + h };
    FillRect(g.backDC, &rc, fill_brush(r, g_, b));
#else
    engine_fill_rect(x, y, w, h, r, g_, b);
#endif
}

/* Whether a neighbour covers an edge for autotiling purposes. Out of bounds
   counts as covered, so the map border is not drawn as a cliff face, and
   anything non-solid - air, water, foliage - counts as open, which is what
   puts a grass crown on the face in the first place. */
static int tile_merges(int tx, int ty) {
    if (!tile_in_bounds(tx, ty)) return 1;
    uint8_t id = tile_get(tx, ty);
    if (id == 0) return 0;
    return g_tiles.defs[id].solid ? 1 : 0;
}

/* StretchBlt a source rect that may have transparency onto the back buffer.
   The mask pair relies on the back DC's default mono colours (a set bit maps
   to white, a clear bit to black), so callers set those once per frame.
     AND with the mask   - keeps the background where the source is see-through,
                           clears it to 0 where the source is opaque;
     OR with the colour  - adds the source, whose transparent pixels are black
                           and so leave the kept background alone. */
static void image_stretch_blit(Image& img, int dx, int dy, int dw, int dh,
                               int sx, int sy, int sw, int sh,
                               int src_opaque = 0) {
#ifdef _WIN32
    image_ensure_dib(img);
    if (!img.hdc) return;
    /* At zoom 1 a tile is drawn at its source size, which is the common case
       now, and BitBlt skips StretchBlt's scaling setup. With thousands of tile
       blits per frame that setup is most of the cost. */
    bool same = (dw == sw && dh == sh);
    if (src_opaque) {
        if (same) BitBlt(g.backDC, dx, dy, dw, dh, img.hdc, sx, sy, SRCCOPY);
        else StretchBlt(g.backDC, dx, dy, dw, dh, img.hdc, sx, sy, sw, sh, SRCCOPY);
        return;
    }
    image_ensure_mask(img);
    if (img.hasAlpha && img.maskDC) {
        if (same) {
            BitBlt(g.backDC, dx, dy, dw, dh, img.maskDC, sx, sy, SRCAND);
            BitBlt(g.backDC, dx, dy, dw, dh, img.hdc, sx, sy, SRCPAINT);
        } else {
            StretchBlt(g.backDC, dx, dy, dw, dh, img.maskDC, sx, sy, sw, sh, SRCAND);
            StretchBlt(g.backDC, dx, dy, dw, dh, img.hdc, sx, sy, sw, sh, SRCPAINT);
        }
        return;
    }
    if (same) BitBlt(g.backDC, dx, dy, dw, dh, img.hdc, sx, sy, SRCCOPY);
    else StretchBlt(g.backDC, dx, dy, dw, dh, img.hdc, sx, sy, sw, sh, SRCCOPY);
#else
    (void)src_opaque;
    lx_blit_sub(img.bmp, img.w, img.h, sx, sy, sw, sh, dx, dy, dw, dh, 255, 255, 255, 255);
#endif
}

/* Draw the backdrop: each layer repeated horizontally to cover the view,
   offset by the camera scaled by its parallax factor.

   Layers go through image_stretch_blit rather than engine_image_blit_pan_nn
   because that one is SRCCOPY only, and three of the four layers are mostly
   transparent - clouds are 98% clear. The mask path handles that. */
static void backdrop_draw() {
    if (g_backdrop.empty() || !g.backDC) return;
    if (g.viewW <= 0 || g.viewH <= 0) return;

    for (size_t i = 0; i < g_backdrop.size(); ++i) {
        const BackdropLayer& L = g_backdrop[i];
        auto it = g.images.find(L.imageId);
        if (it == g.images.end()) continue;
        Image& img = it->second;
        image_ensure_dib(img);
        if (img.w <= 0 || img.h <= 0) continue;

        int dw, dh, dy;
        double scroll;
        if (L.fillView) {
            /* Screen space: fills the view regardless of zoom, so the sky does
               not change size when the player zooms. */
            double sc = (double)g.viewH / (double)img.h;
            dh = g.viewH;
            dy = g.viewY;
            dw = (int)(img.w * sc + 0.5);
            scroll = g.viewCamX * g.viewZoom * (L.par / 1000.0);
        } else {
            /* World space: scales with zoom and sits at a fixed world height,
               so it behaves like real distant scenery. */
            double sc = (L.scale / 1000.0) * g.viewZoom;
            dh = (int)(img.h * sc + 0.5);
            dw = (int)(img.w * sc + 0.5);
            dy = engine_world_to_screen_y(L.anchorY) - dh;
            scroll = g.viewCamX * g.viewZoom * (L.par / 1000.0);
        }
        if (dw < 1 || dh < 1) continue;
        /* skip layers entirely off the top or bottom of the view */
        if (dy + dh <= g.viewY || dy >= g.viewY + g.viewH) continue;

        double m = fmod(scroll, (double)dw);
        if (m < 0.0) m += dw;
        int x = g.viewX - (int)m;
        int right = g.viewX + g.viewW;
        int guard = 0;
        while (x < right && guard < 64) {
            image_stretch_blit(img, x, dy, dw, dh, 0, 0, img.w, img.h);
            x += dw;
            ++guard;
        }
    }
}

static void tile_blit_sheet_frame(Image& img, const TileSheetFrame& cell,
                                  int dx, int dy, int dw, int dh
#ifdef _WIN32
                                  , Gdiplus::Graphics** gfx
#endif
                                  ) {
    int nx = cell.tilesX > 0 ? cell.tilesX : 1;
    int ny = cell.tilesY > 0 ? cell.tilesY : 1;
    int stride = cell.stride > 0 ? cell.stride : cell.sw;
#ifdef _WIN32
    image_ensure_dib(img);
#endif
    for (int r = 0; r < ny; ++r) {
        int y0 = dy + r * dh / ny;
        int y1 = dy + (r + 1) * dh / ny;
        int qh = y1 - y0;
        if (qh < 1) qh = 1;
        for (int c = 0; c < nx; ++c) {
            int x0 = dx + c * dw / nx;
            int x1 = dx + (c + 1) * dw / nx;
            int qw = x1 - x0;
            if (qw < 1) qw = 1;
            int srcx = cell.sx + c * stride;
            int srcy = cell.sy + r * stride;
#ifdef _WIN32
            if (img.hdc) {
                image_stretch_blit(img, x0, y0, qw, qh,
                                   srcx, srcy, cell.sw, cell.sh);
                continue;
            }
            if (!img.bmp) continue;
            if (!*gfx) {
                *gfx = new Gdiplus::Graphics(g.backDC);
                (*gfx)->SetInterpolationMode(
                    Gdiplus::InterpolationModeNearestNeighbor);
                (*gfx)->SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            }
            (*gfx)->DrawImage(img.bmp,
                              Gdiplus::Rect(x0, y0, qw, qh),
                              srcx, srcy, cell.sw, cell.sh,
                              Gdiplus::UnitPixel);
#else
            image_stretch_blit(img, x0, y0, qw, qh,
                               srcx, srcy, cell.sw, cell.sh);
#endif
        }
    }
}

extern "C" void engine_tilemap_draw(int fill_sky) {
    if (g_tilemap_draw_hidden) return;
    if (g_tiles.w <= 0 || g_tiles.h <= 0 || g_tiles.tile <= 0) return;
    if (g.viewW <= 0 || g.viewH <= 0) return;

    if (fill_sky) {
        tile_fill_px(g.viewX, g.viewY, g.viewW, g.viewH, g_tiles.skyR, g_tiles.skyG, g_tiles.skyB);
    }

    int ts = g_tiles.tile;
    int wx0 = engine_screen_to_world_x(g.viewX);
    int wy0 = engine_screen_to_world_y(g.viewY);
    int wx1 = engine_screen_to_world_x(g.viewX + g.viewW);
    int wy1 = engine_screen_to_world_y(g.viewY + g.viewH);
    int tx0 = std::max(0, wx0 / ts - 1);
    int ty0 = std::max(0, wy0 / ts - 1);
    int tx1 = std::min(g_tiles.w - 1, wx1 / ts + 1);
    int ty1 = std::min(g_tiles.h - 1, wy1 / ts + 1);

#ifdef _WIN32
    HBRUSH brushes[256][2]{};
    bool brush_ready[256] = {};
    /* Atlas cells and whole-tile sprites go through the cached DIB with
       StretchBlt. GDI+ DrawImage per grass cell was loading four PNGs and
       decoding a blit through the software rasterizer every tile. */
    SetStretchBltMode(g.backDC, COLORONCOLOR);
    /* image_stretch_blit's mask pass relies on a set bit mapping to white and
       a clear bit to black, which is what these two give it. */
    SetBkColor(g.backDC, RGB(255, 255, 255));
    SetTextColor(g.backDC, RGB(0, 0, 0));
    backdrop_draw();
    Gdiplus::Graphics* gfx = nullptr;
#else
    backdrop_draw();
#endif

    for (int ty = ty0; ty <= ty1; ++ty) {
        for (int tx = tx0; tx <= tx1; ++tx) {
            uint8_t id = tile_get(tx, ty);
            if (id == 0) continue;
            const TileDef& d = g_tiles.defs[id];
            int sx = engine_world_to_screen_x(tx * ts);
            int sy = engine_world_to_screen_y(ty * ts);
            int sw = engine_world_to_screen_len(ts);
            int sh = engine_world_to_screen_len(ts);
            if (sw < 1) sw = 1;
            if (sh < 1) sh = 1;

            if (d.autotile && d.sheetId != 0) {
                auto it = g.images.find(d.sheetId);
#ifdef _WIN32
                bool has_sheet = (it != g.images.end() && (it->second.hdc || it->second.bmp));
#else
                bool has_sheet = (it != g.images.end() && it->second.bmp != nullptr);
#endif
                if (has_sheet) {
                    int m = 0;
                    if (!tile_merges(tx, ty - 1)) m |= 1;
                    if (!tile_merges(tx, ty + 1)) m |= 2;
                    if (!tile_merges(tx - 1, ty)) m |= 4;
                    if (!tile_merges(tx + 1, ty)) m |= 8;
                    const std::vector<TileSheetFrame>& bucket = d.autoFrames[m];
                    if (!bucket.empty()) {
                        const TileSheetFrame& f = bucket.size() == 1
                            ? bucket[0]
                            : bucket[noise_hash(tx, ty, 0x5EED)
                                     % (uint32_t)bucket.size()];
                        image_stretch_blit(it->second, sx, sy, sw, sh,
                                           f.sx, f.sy, f.sw, f.sh, f.opaque);
                        continue;
                    }
                }
            }

            if (d.sheetId != 0 && !d.sheetFrames.empty()) {
                const TileSheetFrame& cell = d.sheetFrames.size() == 1
                    ? d.sheetFrames[0]
                    : d.sheetFrames[noise_hash(tx, ty, 0x5EED)
                                    % (uint32_t)d.sheetFrames.size()];
                auto it = g.images.find(d.sheetId);
#ifdef _WIN32
                if (it != g.images.end() &&
                    (it->second.hdc || it->second.bmp)) {
                    tile_blit_sheet_frame(it->second, cell, sx, sy, sw, sh, &gfx);
                    continue;
                }
#else
                if (it != g.images.end() && it->second.bmp) {
                    tile_blit_sheet_frame(it->second, cell, sx, sy, sw, sh);
                    continue;
                }
#endif
            }

            if (d.spriteId != 0) {
                int sid = d.spriteId;
                if (d.variantIds.size() > 1) {
                    /* stable per cell, so a tile does not shimmer as the
                       camera moves */
                    sid = d.variantIds[noise_hash(tx, ty, 0x5EED)
                                       % (uint32_t)d.variantIds.size()];
                }
                auto it = g.images.find(sid);
                if (it != g.images.end()) {
                    Image& img = it->second;
#ifdef _WIN32
                    image_ensure_dib(img);
                    if (img.hdc) {
                        StretchBlt(g.backDC, sx, sy, sw, sh,
                                   img.hdc, 0, 0, img.w, img.h, SRCCOPY);
                        continue;
                    }
                    if (img.bmp) {
                        if (!gfx) {
                            gfx = new Gdiplus::Graphics(g.backDC);
                            gfx->SetInterpolationMode(
                                Gdiplus::InterpolationModeNearestNeighbor);
                            gfx->SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
                        }
                        gfx->DrawImage(img.bmp, sx, sy, sw, sh);
                        continue;
                    }
#else
                    if (img.bmp) {
                        image_stretch_blit(img, sx, sy, sw, sh, 0, 0, img.w, img.h);
                        continue;
                    }
#endif
                }
                /* sprite is gone (image cache cleared under us): fall through
                   to the flat colour rather than leaving a hole in the world */
            }

            int shade = (tx + ty) & 1;
#ifdef _WIN32
            if (!brush_ready[id]) {
                brushes[id][0] = CreateSolidBrush(RGB(d.r, d.g, d.b));
                brushes[id][1] = CreateSolidBrush(RGB(d.r2, d.g2, d.b2));
                brush_ready[id] = true;
            }
            RECT rc{ sx, sy, sx + sw, sy + sh };
            FillRect(g.backDC, &rc, brushes[id][shade]);
#else
            tile_fill_px(sx, sy, sw, sh,
                         shade ? d.r2 : d.r,
                         shade ? d.g2 : d.g,
                         shade ? d.b2 : d.b);
#endif
            if (sh > 4) {
                int hi = std::min(2, sh / 5);
                tile_fill_px(sx, sy, sw, hi,
                             std::min(255, d.r + 18),
                             std::min(255, d.g + 18),
                             std::min(255, d.b + 18));
            }
        }
    }

#ifdef _WIN32
    if (gfx) delete gfx;

    for (int i = 0; i < 256; ++i) {
        if (!brush_ready[i]) continue;
        if (brushes[i][0]) DeleteObject(brushes[i][0]);
        if (brushes[i][1]) DeleteObject(brushes[i][1]);
    }
#endif

    if (g_tiles.cursorTx >= 0 && g_tiles.cursorTy >= 0 &&
        tile_in_bounds(g_tiles.cursorTx, g_tiles.cursorTy)) {
        int sx = engine_world_to_screen_x(g_tiles.cursorTx * ts);
        int sy = engine_world_to_screen_y(g_tiles.cursorTy * ts);
        int sw = engine_world_to_screen_len(ts);
        int sh = engine_world_to_screen_len(ts);
        engine_outline_rect(sx, sy, sw, sh, 2, 255, 255, 255);
    }
}

extern "C" int engine_tilemap_save(const char* path) {
    OS_PATH(path);
    if (!path || g_tiles.w <= 0) return 0;
    std::ostringstream f;
    f << "EYESCIRE_TILEMAP 1\n";
    f << "SIZE " << g_tiles.w << " " << g_tiles.h << " " << g_tiles.tile << "\n";
    f << "SKY " << g_tiles.skyR << " " << g_tiles.skyG << " " << g_tiles.skyB << "\n";
    f << "DATA\n";
    f.write(reinterpret_cast<const char*>(g_tiles.cells.data()),
            (std::streamsize)g_tiles.cells.size());
    return write_file_safe(path, f.str()) ? 1 : 0;
}

extern "C" int engine_tilemap_load(const char* path) {
    OS_PATH(path);
    if (!path) return 0;
    auto bytes = content_read_bytes(path);
    if (bytes.empty()) return 0;
    /* Header is text; cell payload after the DATA line is raw bytes. */
    size_t dataOff = std::string::npos;
    int w = 0, h = 0, ts = 16;
    int header_ok = 0;
    size_t lineStart = 0;
    for (size_t i = 0; i <= bytes.size(); ++i) {
        if (i < bytes.size() && bytes[i] != '\n') continue;
        std::string line((const char*)bytes.data() + lineStart, i - lineStart);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t next = i + 1;
        if (line.rfind("EYESCIRE_TILEMAP", 0) == 0) { header_ok = 1; lineStart = next; continue; }
        if (line.rfind("SIZE ", 0) == 0) {
            std::istringstream ss(line.substr(5));
            ss >> w >> h >> ts;
            lineStart = next;
            continue;
        }
        if (line.rfind("SKY ", 0) == 0) {
            std::istringstream ss(line.substr(4));
            ss >> g_tiles.skyR >> g_tiles.skyG >> g_tiles.skyB;
            lineStart = next;
            continue;
        }
        if (line.rfind("DATA", 0) == 0) { dataOff = next; break; }
        break;
    }
    if (!header_ok || w <= 0 || h <= 0 || dataOff == std::string::npos) return 0;
    engine_tilemap_create(w, h, ts);
    size_t need = g_tiles.cells.size();
    if (dataOff + need > bytes.size()) return 0;
    std::memcpy(g_tiles.cells.data(), bytes.data() + dataOff, need);
    return 1;
}

/* ============================================================ */
/*  World generation (Terraria-style staged create)             */
/* ============================================================ */

namespace {

enum {
    WG_AIR = 0,
    WG_GRASS = 1,
    WG_DIRT = 2,
    WG_STONE = 3,
    WG_COPPER = 4,
    WG_WOOD = 5,
    WG_LEAVES = 6,
    WG_SAND = 7,
    WG_ASH = 8,
    WG_IRON = 9,
    WG_GOLD = 10,
    WG_CLAY = 11,
    WG_WATER = 12,
    WG_LAVA = 13,
    WG_SNOW = 14,
    WG_ICE = 15,
    WG_MUD = 16,
    WG_JGRASS = 17,
    WG_GRAVEL = 18,
    WG_FLOWER = 19,
    WG_CACTUS = 20,
    WG_VINE = 21,
    WG_PINE = 22,
    WG_TILE_COUNT = 23
};

/* Surface biome bands, chosen per column from low-frequency noise. */
enum {
    BIO_FOREST = 0,
    BIO_PLAINS,
    BIO_DESERT,
    BIO_SNOW,
    BIO_JUNGLE,
    BIO_OCEAN,
    BIO_COUNT
};

enum {
    ST_SETTLE = 0,
    ST_SHAPE,        /* height field + biome map, smoothed                 */
    ST_TERRAIN,      /* fill columns: surface / soil / stone               */
    ST_WATER,        /* oceans + inland lakes                             */
    ST_CAVES,        /* cheese caverns from 2D noise                      */
    ST_TUNNELS,      /* winding worm tunnels + surface entrances          */
    ST_HELL,         /* ash underworld + lava sea                         */
    ST_ORES,         /* ore veins by depth band                           */
    ST_GRASS,        /* re-grass exposed soil                             */
    ST_TREES,        /* biome trees / cacti / pines                       */
    ST_DECOR,        /* flowers, vines, tufts, spawn pick                 */
    ST_DONE,
    ST_COUNT
};

static const char* kGenStages[ST_COUNT] = {
    "Settling...",
    "Raising the land...",
    "Generating terrain...",
    "Filling the seas...",
    "Hollowing caverns...",
    "Carving tunnels...",
    "Generating underworld...",
    "Seeding ore veins...",
    "Spreading grass...",
    "Planting trees...",
    "Scattering life...",
    "Saving world..."
};

static const char* kGenTips[] = {
    "A pickaxe will break stone and ore.",
    "Falling too far can really hurt.",
    "Chop trees for wood to build a home.",
    "Copper veins hide just below the dirt.",
    "The underworld burns with ancient ash.",
    "Murkwood grows thick with twisted trees.",
    "Leave the seed blank for a surprise.",
    "Larger worlds hold more secrets.",
    "Grass spreads across bare dirt.",
    "Dig straight down at your own risk.",
    "Gold sleeps in the deepest stone.",
    "Build a shelter before you explore.",
    "Deserts hide their water underground.",
    "Snow muffles the sound of footsteps.",
    "Jungle mud slows a careless traveller.",
    "Cave mouths often open near cliffs.",
    "Gravel crumbles when you least want it.",
    "Lava and wood make a poor pairing."
};
static const int kGenTipCount = (int)(sizeof(kGenTips) / sizeof(kGenTips[0]));

static const int kGenWeight[ST_COUNT] = { 2, 4, 14, 5, 16, 14, 7, 10, 5, 12, 6, 2 };

struct WorldGen {
    int active = 0;
    int stage = 0;
    int cursor = 0;
    int w = 0;
    int h = 0;
    int seed = 0;
    int theme = 0;
    int size_idx = 0;
    int tunnel_target = 0;
    int vein_target = 0;
    int steps = 0;
    int tip_i = 0;
    int sea_y = 0;          /* water line for oceans                      */
    int ocean_w = 0;        /* width of the ocean band at each edge       */
    int soil_top = 0;       /* shallowest surface row produced            */
    int stone_end = 0;      /* first ash row                              */
    int spawn_x = 0;
    int spawn_y = 0;
    std::vector<int> height;
    std::vector<uint8_t> biome;
};

WorldGen g_gen;

static void wg_file_log(const char* msg) {
    std::string path;
    if (!g.projRoot.empty()) path = (fs::path(g.projRoot) / "vasterra_gen.log").string();
    else path = "vasterra_gen.log";
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "ab") != 0 || !f) return;
    fprintf(f, "%s stage=%d cursor=%d w=%d h=%d\n",
            msg, g_gen.stage, g_gen.cursor, g_gen.w, g_gen.h);
    fclose(f);
}

static int wg_hash_seed(const char* s) {
    if (!s || !s[0]) {
        auto n = std::chrono::high_resolution_clock::now().time_since_epoch().count();
        return (int)(n & 0x7fffffff);
    }
    int numeric = 1;
    unsigned acc = 0;
    for (const char* p = s; *p; ++p) {
        if (*p < '0' || *p > '9') numeric = 0;
        acc = acc * 10u + (unsigned)(*p - '0');
    }
    if (numeric) return (int)(acc & 0x7fffffff);
    unsigned h = 2166136261u;
    for (const char* p = s; *p; ++p) {
        h ^= (unsigned char)*p;
        h *= 16777619u;
    }
    return (int)(h & 0x7fffffff);
}

/* ---- noise -------------------------------------------------------------
   engine_noise1 is hardwired to a 16-column wavelength with linear blending,
   which is why the old terrain looked like torn paper: its loudest octave was
   also its shortest. These helpers take the wavelength as an argument and
   blend with a smoothstep, so amplitude can be tied to wavelength properly.
   All of them return 0..1023.                                            */

static int wg_lerp(int a, int b, int t, int scale) {
    return a + (b - a) * t / scale;
}

/* smoothstep on a 0..scale parameter, returned on the same range */
static int wg_smooth_t(int t, int scale) {
    if (scale < 1) return 0;
    if (t <= 0) return 0;
    if (t >= scale) return scale;
    /* 3t^2 - 2t^3 evaluated in 64-bit to keep the fixed point honest */
    long long tt = (long long)t;
    long long s = (long long)scale;
    long long num = tt * tt * (3 * s - 2 * tt);
    return (int)(num / (s * s));
}

/* 1D value noise with an arbitrary wavelength */
static int wg_wave1(int x, int seed, int wavelength) {
    if (wavelength < 2) wavelength = 2;
    int cell = x / wavelength;
    int rem = x - cell * wavelength;
    if (rem < 0) { rem += wavelength; cell -= 1; }
    int a = (int)(noise_hash(cell, 0, seed) & 1023);
    int b = (int)(noise_hash(cell + 1, 0, seed) & 1023);
    return wg_lerp(a, b, wg_smooth_t(rem, wavelength), wavelength);
}

/* 2D value noise with an arbitrary cell size */
static int wg_wave2(int x, int y, int seed, int cell_w, int cell_h) {
    if (cell_w < 2) cell_w = 2;
    if (cell_h < 2) cell_h = 2;
    int cx = x / cell_w;
    int rx = x - cx * cell_w;
    if (rx < 0) { rx += cell_w; cx -= 1; }
    int cy = y / cell_h;
    int ry = y - cy * cell_h;
    if (ry < 0) { ry += cell_h; cy -= 1; }
    int tx = wg_smooth_t(rx, cell_w);
    int ty = wg_smooth_t(ry, cell_h);
    int a = (int)(noise_hash(cx, cy, seed) & 1023);
    int b = (int)(noise_hash(cx + 1, cy, seed) & 1023);
    int c = (int)(noise_hash(cx, cy + 1, seed) & 1023);
    int d = (int)(noise_hash(cx + 1, cy + 1, seed) & 1023);
    int top = wg_lerp(a, b, tx, cell_w);
    int bot = wg_lerp(c, d, tx, cell_w);
    return wg_lerp(top, bot, ty, cell_h);
}

/* Fractal 2D noise, `oct` octaves halving in size and amplitude. 0..1023. */
static int wg_fbm2(int x, int y, int seed, int cell_w, int cell_h, int oct) {
    int sum = 0;
    int amp = 512;
    int total = 0;
    for (int i = 0; i < oct; ++i) {
        sum += (wg_wave2(x, y, seed + i * 131, cell_w, cell_h) - 512) * amp / 512;
        total += amp;
        amp = amp / 2;
        cell_w = (cell_w > 3) ? cell_w / 2 : 2;
        cell_h = (cell_h > 3) ? cell_h / 2 : 2;
        if (amp < 1) break;
    }
    if (total < 1) total = 1;
    int v = 512 + sum * 512 / total;
    if (v < 0) v = 0;
    if (v > 1023) v = 1023;
    return v;
}

/* ---- biomes ----------------------------------------------------------- */

static int wg_biome_at(int x) {
    if (x < 0 || x >= (int)g_gen.biome.size()) return BIO_FOREST;
    return g_gen.biome[(size_t)x];
}

/* Relative surface roughness per biome, in percent. Deserts and plains are
   gentle, snow peaks are dramatic. Blended across columns afterwards so the
   boundaries do not step. */
static int wg_biome_relief(int b) {
    switch (b) {
    case BIO_PLAINS: return 45;
    case BIO_DESERT: return 55;
    case BIO_SNOW:   return 130;
    case BIO_JUNGLE: return 85;
    case BIO_OCEAN:  return 30;
    default:         return 100;
    }
}

/* Which biomes a realm theme grows, as a weighted table.

   The roll comes from smooth noise, so consecutive columns get adjacent
   table entries: the table order *is* the neighbour order. Keep it running
   cold -> temperate -> hot, or you get snowfields butting straight up
   against desert. */
static int wg_pick_biome(int roll, int theme) {
    /* roll is 0..1023 */
    if (theme == 2) {              /* Murkwood: damp, overgrown            */
        if (roll < 120) return BIO_SNOW;
        if (roll < 430) return BIO_FOREST;
        if (roll < 820) return BIO_JUNGLE;
        return BIO_PLAINS;
    }
    if (theme == 3) {              /* Emberdeep: parched, no snow          */
        if (roll < 130) return BIO_FOREST;
        if (roll < 430) return BIO_PLAINS;
        return BIO_DESERT;
    }
    /* Sunlit: classic mix, cold to hot                                    */
    if (roll < 170) return BIO_SNOW;
    if (roll < 450) return BIO_FOREST;
    if (roll < 700) return BIO_PLAINS;
    if (roll < 850) return BIO_JUNGLE;
    return BIO_DESERT;
}

/* ---- height field ------------------------------------------------------
   Built in one pass so it can be smoothed and slope-limited before any
   tiles exist. Amplitude falls with wavelength (the opposite of the old
   wg_surface), which is what keeps hills walkable.                       */

static void wg_build_heightfield() {
    int w = g_gen.w;
    int h = g_gen.h;
    if (w < 8) return;

    g_gen.height.assign((size_t)w, h / 3);
    g_gen.biome.assign((size_t)w, (uint8_t)BIO_FOREST);

    g_gen.ocean_w = w / 14;
    if (g_gen.ocean_w < 18) g_gen.ocean_w = 18;

    /* biome map: one slab every ~w/9 columns, jittered */
    int slab = w / 9;
    if (slab < 60) slab = 60;
    for (int x = 0; x < w; ++x) {
        if (x < g_gen.ocean_w || x >= w - g_gen.ocean_w) {
            g_gen.biome[(size_t)x] = (uint8_t)BIO_OCEAN;
            continue;
        }
        int roll = wg_wave1(x, g_gen.seed + 501, slab);
        g_gen.biome[(size_t)x] = (uint8_t)wg_pick_biome(roll, g_gen.theme);
    }

    /* per-column relief factor, box-blurred so biome seams are gradual */
    std::vector<int> relief((size_t)w, 100);
    for (int x = 0; x < w; ++x) relief[(size_t)x] = wg_biome_relief(wg_biome_at(x));
    {
        int rad = slab / 6;
        if (rad < 12) rad = 12;
        std::vector<int> pre((size_t)w + 1, 0);
        for (int x = 0; x < w; ++x) pre[(size_t)x + 1] = pre[(size_t)x] + relief[(size_t)x];
        std::vector<int> out((size_t)w, 100);
        for (int x = 0; x < w; ++x) {
            int a = x - rad; if (a < 0) a = 0;
            int b = x + rad; if (b > w - 1) b = w - 1;
            out[(size_t)x] = (pre[(size_t)b + 1] - pre[(size_t)a]) / (b - a + 1);
        }
        relief.swap(out);
    }

    /* Continent shape: long wavelength carries the most amplitude. */
    int base = h * 30 / 100;
    if (g_gen.theme == 3) base = h * 33 / 100;

    int wl1 = w / 7;   if (wl1 < 90) wl1 = 90;
    int wl2 = w / 21;  if (wl2 < 40) wl2 = 40;
    int wl3 = w / 60;  if (wl3 < 18) wl3 = 18;
    int wl4 = 11;

    int a1 = h * 100 / 1000;
    int a2 = h *  46 / 1000;
    int a3 = h *  20 / 1000;
    int a4 = h *   8 / 1000;

    for (int x = 0; x < w; ++x) {
        int n1 = wg_wave1(x, g_gen.seed + 11, wl1) - 512;
        int n2 = wg_wave1(x, g_gen.seed + 23, wl2) - 512;
        int n3 = wg_wave1(x, g_gen.seed + 37, wl3) - 512;
        int n4 = wg_wave1(x, g_gen.seed + 53, wl4) - 512;
        int rel = relief[(size_t)x];
        int y = base
              + (n1 * a1 / 512) * rel / 100
              + (n2 * a2 / 512) * rel / 100
              + (n3 * a3 / 512) * rel / 100
              + (n4 * a4 / 512) * rel / 100;
        g_gen.height[(size_t)x] = y;
    }

    /* Sea level sits a little under the mean land height so most coastline
       is beach rather than cliff. */
    g_gen.sea_y = base + h * 42 / 1000;

    /* Ocean basins: ramp the shelf down to a floor well below sea level. */
    int shelf = g_gen.ocean_w;
    int floor_y = g_gen.sea_y + h * 80 / 1000;
    if (floor_y > h * 60 / 100) floor_y = h * 60 / 100;
    for (int i = 0; i < shelf; ++i) {
        int t = wg_smooth_t(i, shelf);               /* 0 at edge, shelf at shore */
        int lx = i;
        int rx = w - 1 - i;
        int land_l = g_gen.height[(size_t)lx];
        int land_r = g_gen.height[(size_t)rx];
        int yl = wg_lerp(floor_y, land_l, t, shelf);
        int yr = wg_lerp(floor_y, land_r, t, shelf);
        int wob = (wg_wave1(lx, g_gen.seed + 71, 23) - 512) * (h * 6 / 1000) / 512;
        int wob2 = (wg_wave1(rx, g_gen.seed + 79, 23) - 512) * (h * 6 / 1000) / 512;
        g_gen.height[(size_t)lx] = yl + wob;
        g_gen.height[(size_t)rx] = yr + wob2;
    }

    /* Smooth, then slope-limit. Two smoothing passes knock the corners off
       the value-noise lattice; the limiter guarantees nothing steeper than
       kMaxStep tiles per column survives, so every hill is climbable. */
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<int> tmp = g_gen.height;
        for (int x = 1; x < w - 1; ++x) {
            g_gen.height[(size_t)x] =
                (tmp[(size_t)x - 1] + tmp[(size_t)x] * 2 + tmp[(size_t)x + 1]) / 4;
        }
    }

    const int kMaxStep = 2;
    for (int pass = 0; pass < 3; ++pass) {
        for (int x = 1; x < w; ++x) {
            int d = g_gen.height[(size_t)x] - g_gen.height[(size_t)x - 1];
            if (d > kMaxStep) g_gen.height[(size_t)x] = g_gen.height[(size_t)x - 1] + kMaxStep;
            else if (d < -kMaxStep) g_gen.height[(size_t)x] = g_gen.height[(size_t)x - 1] - kMaxStep;
        }
        for (int x = w - 2; x >= 0; --x) {
            int d = g_gen.height[(size_t)x] - g_gen.height[(size_t)x + 1];
            if (d > kMaxStep) g_gen.height[(size_t)x] = g_gen.height[(size_t)x + 1] + kMaxStep;
            else if (d < -kMaxStep) g_gen.height[(size_t)x] = g_gen.height[(size_t)x + 1] - kMaxStep;
        }
    }

    /* Deliberate cliffs: a few hard steps keep the smoothed world from
       feeling like a bedsheet. Raising a plateau leaves a true wall on its
       leading edge, while the trailing edge ramps back down. */
    int cliffs = 2 + g_gen.size_idx * 2;
    int inner_lo = g_gen.ocean_w + 40;
    int inner_hi = w - g_gen.ocean_w - 80;
    if (inner_hi > inner_lo) {
        for (int i = 0; i < cliffs; ++i) {
            int cx = inner_lo + (int)(noise_hash(i, 61, g_gen.seed) % (uint32_t)(inner_hi - inner_lo));
            if (wg_biome_at(cx) == BIO_OCEAN) continue;
            int drop = 5 + (int)(noise_hash(i, 67, g_gen.seed) % 7);
            int span = 26 + (int)(noise_hash(i, 71, g_gen.seed) % 46);
            int tail = 22;
            for (int x = cx; x < cx + span && x < w; ++x) {
                g_gen.height[(size_t)x] -= drop;
            }
            for (int t = 0; t < tail; ++t) {
                int x = cx + span + t;
                if (x >= w) break;
                g_gen.height[(size_t)x] -= drop * (tail - t) / tail;
            }
        }
    }

    int top_limit = h * 8 / 100;
    int bot_limit = h * 62 / 100;
    g_gen.soil_top = h;
    for (int x = 0; x < w; ++x) {
        int y = g_gen.height[(size_t)x];
        if (y < top_limit) y = top_limit;
        if (y > bot_limit) y = bot_limit;
        g_gen.height[(size_t)x] = y;
        if (y < g_gen.soil_top) g_gen.soil_top = y;
    }
}

/* ---- palette ----------------------------------------------------------- */

/* Asset paths in the palette are resolved against the project root when one
   is open, so a textured tile does not depend on the process CWD. Falls back
   to the relative path, and to the flat colour if the file is missing. */
static std::string wg_asset(const char* rel) {
    if (g.projLoaded && !g.projRoot.empty()) {
        fs::path p = fs::path(g.projRoot) / rel;
        std::error_code ec;
        if (fs::exists(p, ec)) return p.string();
    }
    return std::string(rel);
}

/* The three surrounded frames of Terraria's standard block layout. Only the
   enclosed case needs naming; the other fifteen are read off the art. */
static void wg_autotile_enclosed(int id) {
    engine_tilemap_autotile_frame(id, 0, 1, 1);
    engine_tilemap_autotile_frame(id, 0, 2, 1);
    engine_tilemap_autotile_frame(id, 0, 3, 1);
}

static void wg_define_tiles() {
    engine_tilemap_define(WG_AIR,     0,   0,   0,   0, "");
    /* Grass and dirt autotile off Terraria-format sheets: the frame is chosen
       per cell from which sides are open, so grass grows a crown along the top
       of a run and caps off at its ends. Dirt-Tilesheet.png is the grass sheet
       with the green repainted (tools/make_dirt_tilesheet.py), which is what
       lets a grass block sit on a dirt block with no seam - a grass block is a
       dirt block with grass on its exposed faces. */
    engine_tilemap_define(WG_GRASS,  86, 166,  58,  1, "");
    engine_tilemap_sheet_autotile(WG_GRASS,
                         wg_asset("assets/Grass-Tilesheet.png").c_str(),
                         16, 18, 13, 5);
    wg_autotile_enclosed(WG_GRASS);
    engine_tilemap_define(WG_DIRT,  140,  92,  52,  1, "");
    engine_tilemap_sheet_autotile(WG_DIRT,
                         wg_asset("assets/Dirt-Tilesheet.png").c_str(),
                         16, 18, 13, 5);
    wg_autotile_enclosed(WG_DIRT);
    engine_tilemap_define(WG_STONE, 118, 118, 124,  1, "");
    engine_tilemap_define(WG_COPPER,196, 110,  42,  1, "");
    /* Foliage is walk-through, as in Terraria: with trees this dense, solid
       trunks turn the surface into a maze of walls the ledge assist cannot
       climb. */
    engine_tilemap_define(WG_WOOD,  118,  78,  42,  0, "");
    engine_tilemap_define(WG_LEAVES, 46, 122,  48,  0, "");
    engine_tilemap_define(WG_SAND,  214, 186, 106,  1, "");
    engine_tilemap_define(WG_ASH,    92,  36,  28,  1, "");
    engine_tilemap_define(WG_IRON,  168, 172, 180,  1, "");
    engine_tilemap_define(WG_GOLD,  212, 168,  42,  1, "");
    engine_tilemap_define(WG_CLAY,  164,  84,  58,  1, "");
    engine_tilemap_define(WG_WATER,  54, 108, 200,  0, "");
    engine_tilemap_define(WG_LAVA,  214,  92,  28,  0, "");
    engine_tilemap_define(WG_SNOW,  232, 238, 246,  1, "");
    engine_tilemap_define(WG_ICE,   168, 206, 230,  1, "");
    engine_tilemap_define(WG_MUD,    94,  66,  44,  1, "");
    engine_tilemap_define(WG_JGRASS, 58, 148,  46,  1, "");
    engine_tilemap_define(WG_GRAVEL,132, 126, 118,  1, "");
    engine_tilemap_define(WG_FLOWER,214,  92, 120,  0, "");
    engine_tilemap_define(WG_CACTUS, 74, 140,  70,  0, "");
    engine_tilemap_define(WG_VINE,   52, 116,  48,  0, "");
    engine_tilemap_define(WG_PINE,   30,  92,  62,  0, "");
}

static int wg_theme_sky_r(int theme) { return (theme == 2) ? 62 : (theme == 3) ? 118 : 92; }
static int wg_theme_sky_g(int theme) { return (theme == 2) ? 86 : (theme == 3) ?  72 : 168; }
static int wg_theme_sky_b(int theme) { return (theme == 2) ? 108 : (theme == 3) ? 52 : 228; }

/* ---- column fill ------------------------------------------------------- */

static int wg_surface_block(int b) {
    switch (b) {
    case BIO_DESERT: return WG_SAND;
    case BIO_SNOW:   return WG_SNOW;
    case BIO_JUNGLE: return WG_JGRASS;
    case BIO_OCEAN:  return WG_SAND;
    default:         return WG_GRASS;
    }
}

static int wg_soil_block(int b, int depth) {
    switch (b) {
    case BIO_DESERT: return (depth < 14) ? WG_SAND : WG_DIRT;
    case BIO_SNOW:   return (depth < 3) ? WG_SNOW : WG_DIRT;
    case BIO_JUNGLE: return WG_MUD;
    case BIO_OCEAN:  return (depth < 5) ? WG_SAND : WG_DIRT;
    default:         return WG_DIRT;
    }
}

static int wg_is_soil_id(int id) {
    return id == WG_DIRT || id == WG_SAND || id == WG_MUD ||
           id == WG_SNOW || id == WG_GRASS || id == WG_JGRASS || id == WG_CLAY;
}

static void wg_fill_column(int x) {
    int h = g_gen.h;
    int sy = g_gen.height[(size_t)x];
    int b = wg_biome_at(x);
    int stone_end = g_gen.stone_end;

    int soil = 15 + wg_wave1(x, g_gen.seed + 8, 29) * 14 / 1023;
    if (b == BIO_DESERT) soil += 10;
    if (b == BIO_JUNGLE) soil += 7;
    if (b == BIO_SNOW)   soil += 3;

    /* Beaches: coastal ground near the waterline turns sandy, so the sea
       meets a shore instead of a grass cliff. Pond shores get the same
       treatment later, where the pond is actually placed. */
    int dsea = sy - g_gen.sea_y;
    if (dsea < 0) dsea = -dsea;
    int coast = g_gen.ocean_w + 36;
    int near_coast = (x < coast || x >= g_gen.w - coast);
    int beach = 0;
    if (b == BIO_OCEAN) beach = 1;
    else if (near_coast && dsea <= 5) beach = 1;

    for (int y = sy; y < stone_end; ++y) {
        int depth = y - sy;
        int id;
        if (depth < soil) {
            id = beach && depth < 7 ? WG_SAND : wg_soil_block(b, depth);
        } else {
            int band = 7;
            if (depth < soil + band) {
                /* ragged soil/stone seam instead of a ruler-straight line */
                int n = wg_wave2(x, y, g_gen.seed + 91, 9, 5);
                int t = (depth - soil) * 1023 / band;
                id = (n > t) ? wg_soil_block(b, depth) : WG_STONE;
            } else {
                id = WG_STONE;
            }
        }
        tile_set(x, y, id);
    }

    int top = beach ? WG_SAND : wg_surface_block(b);
    tile_set(x, sy, top);
}

/* ---- water ------------------------------------------------------------- */

/* Flood coastal ground that sits below the waterline. Restricted to the
   shelf plus a little inland so the sea and its bays fill, without the
   waterline drowning every inland valley that happens to dip low. */
static void wg_water_column(int x) {
    int coast = g_gen.ocean_w + 36;
    if (x >= coast && x < g_gen.w - coast) return;
    int sy = g_gen.height[(size_t)x];
    if (sy <= g_gen.sea_y) return;
    for (int y = g_gen.sea_y; y < sy; ++y) {
        if (tile_get(x, y) == WG_AIR) tile_set(x, y, WG_WATER);
    }
}

/* A pond sits in a closed basin above sea level: find the low point, pick a
   level a few tiles up, walk out to the rim and only fill if the basin is
   actually enclosed and a sane size. */
static void wg_make_pond(int cx) {
    int w = g_gen.w;
    int coast = g_gen.ocean_w + 40;
    if (cx < coast || cx >= w - coast) return;      /* the sea handles those */
    if (wg_biome_at(cx) == BIO_OCEAN) return;

    int best = cx;
    for (int x = cx - 20; x <= cx + 20; ++x) {
        if (x < 1 || x >= w - 1) continue;
        if (g_gen.height[(size_t)x] > g_gen.height[(size_t)best]) best = x;
    }
    int floor_y = g_gen.height[(size_t)best];
    int depth = 3 + (int)(noise_hash(cx, 41, g_gen.seed) % 4);
    int level = floor_y - depth;
    if (level < 4) return;

    int l = best;
    while (l - 1 >= 1 && g_gen.height[(size_t)l - 1] > level) --l;
    int r = best;
    while (r + 1 < w - 1 && g_gen.height[(size_t)r + 1] > level) ++r;

    int width = r - l + 1;
    if (width < 5 || width > 90) return;
    if (g_gen.height[(size_t)l - 1] > level) return; /* open on the left  */
    if (g_gen.height[(size_t)r + 1] > level) return; /* open on the right */

    for (int x = l; x <= r; ++x) {
        int sy = g_gen.height[(size_t)x];
        for (int y = level; y < sy; ++y) {
            if (tile_get(x, y) == WG_AIR) tile_set(x, y, WG_WATER);
        }
    }
    /* sandy bed and shore */
    for (int x = l - 2; x <= r + 2; ++x) {
        if (x < 0 || x >= w) continue;
        int sy = g_gen.height[(size_t)x];
        for (int y = sy; y < sy + 3; ++y) {
            int id = tile_get(x, y);
            if (wg_is_soil_id(id)) tile_set(x, y, WG_SAND);
        }
    }
}

/* ---- caves ------------------------------------------------------------- */

static int wg_carvable(int id) {
    return id == WG_DIRT || id == WG_STONE || id == WG_SAND || id == WG_MUD ||
           id == WG_CLAY || id == WG_GRAVEL || id == WG_SNOW || id == WG_GRASS ||
           id == WG_JGRASS || id == WG_COPPER || id == WG_IRON || id == WG_GOLD;
}

static int wg_column_surface(int x) {
    if (x < 0 || x >= g_gen.w || x >= (int)g_gen.height.size()) return g_gen.h / 3;
    int sy = g_gen.height[(size_t)x];
    if (sy < 1) sy = 1;
    if (sy > g_gen.h - 2) sy = g_gen.h - 2;
    return sy;
}

/* Keep a roof of solid ground under the surface so caves never open the
   whole world up from above, and never touch standing water. */
static int wg_cave_roof(int x) {
    return wg_column_surface(x) + 7;
}

static void wg_carve_disk(int cx, int cy, int r) {
    int r2 = r * r + 1;
    for (int y = cy - r; y <= cy + r; ++y) {
        if (y < 6 || y >= g_gen.stone_end) continue;
        for (int x = cx - r; x <= cx + r; ++x) {
            int dx = x - cx;
            int dy = y - cy;
            if (dx * dx + dy * dy > r2) continue;
            if (x < 1 || x >= g_gen.w - 1) continue;
            if (y < wg_cave_roof(x)) continue;
            if (!wg_carvable(tile_get(x, y))) continue;
            tile_set(x, y, WG_AIR);
        }
    }
}

/* Cheese caverns: threshold a stretched 3-octave field so the holes are
   wider than they are tall, and open up with depth. */
static void wg_cheese_column(int x) {
    int roof = wg_cave_roof(x);
    int bottom = g_gen.stone_end;
    if (roof >= bottom) return;
    int span = bottom - roof;
    if (span < 1) span = 1;
    for (int y = roof; y < bottom; ++y) {
        int id = tile_get(x, y);
        if (!wg_carvable(id)) continue;
        int t = (y - roof) * 1023 / span;
        /* tight near the roof, opening up towards the ash line */
        int thresh = 812 - t * 104 / 1023;
        int n = wg_fbm2(x, y * 2, g_gen.seed + 301, 30, 15, 3);
        if (n > thresh) tile_set(x, y, WG_AIR);
    }
}

/* Winding tunnel. The angle turns by a small random amount each step rather
   than snapping to one of eight directions, which is what made the old
   worms look like pencil strokes. */
static void wg_tunnel(int index, int from_surface) {
    int w = g_gen.w;
    int h = g_gen.h;
    if (w < 60) return;

    int margin = 10;
    float x = (float)(margin + (int)(noise_hash(index, 3, g_gen.seed) % (uint32_t)(w - 2 * margin)));
    float y;
    float ang;
    int life;
    float rad = 1.5f + (float)(noise_hash(index, 17, g_gen.seed) % 150) / 100.0f;

    if (from_surface) {
        int sx = (int)x;
        y = (float)(wg_cave_roof(sx) + 2);
        /* aim down, leaning left or right */
        float lean = (float)((int)(noise_hash(index, 19, g_gen.seed) % 120) - 60) / 100.0f;
        ang = 1.5708f + lean;
        life = 34 + (int)(noise_hash(index, 23, g_gen.seed) % 50);
    } else {
        int y0 = h * 34 / 100;
        int y1 = h * 82 / 100;
        int span = y1 - y0;
        if (span < 1) span = 1;
        y = (float)(y0 + (int)(noise_hash(index, 7, g_gen.seed) % (uint32_t)span));
        ang = (float)(noise_hash(index, 13, g_gen.seed) % 628) / 100.0f;
        life = 55 + (int)(noise_hash(index, 11, g_gen.seed) % 95);
    }

    int min_y = h * 18 / 100;
    int max_y = g_gen.stone_end - 2;

    for (int i = 0; i < life; ++i) {
        wg_carve_disk((int)x, (int)y, (int)(rad + 0.5f));

        /* smooth turn, plus a mild downward bias so tunnels tend to descend */
        int turn = (int)(noise_hash(index * 977 + i, 31, g_gen.seed) % 1000);
        ang += (float)(turn - 500) / 1150.0f;
        ang += 0.012f * ((y < (float)(h * 55 / 100)) ? 1.0f : -0.35f);

        if ((noise_hash(index * 131 + i, 37, g_gen.seed) % 23) == 0) {
            rad = 1.4f + (float)(noise_hash(i, index, g_gen.seed + 9) % 160) / 100.0f;
        }

        x += cosf(ang);
        y += sinf(ang);
        if (x < 6.0f || x >= (float)(w - 6) || y < (float)min_y || y >= (float)max_y) break;
    }
}

/* ---- ore veins ---------------------------------------------------------
   Random-walked blobs instead of a global noise threshold, so ore arrives in
   veins you can follow rather than confetti. */
static int wg_ore_host(int id) {
    return id == WG_STONE || id == WG_DIRT || id == WG_SAND ||
           id == WG_MUD || id == WG_SNOW;
}

static void wg_vein(int index, int ore, int y0, int y1, int steps_min, int steps_max, int rad_max) {
    int w = g_gen.w;
    if (w < 40) return;
    if (y1 <= y0) return;
    int x = 8 + (int)(noise_hash(index, 211, g_gen.seed) % (uint32_t)(w - 16));
    int y = y0 + (int)(noise_hash(index, 223, g_gen.seed) % (uint32_t)(y1 - y0));
    /* keep the seed underground for this column, or the whole vein is wasted
       walking through open sky above a valley */
    int under = wg_column_surface(x) + 10;
    if (y < under) y = under;
    if (y >= y1) return;
    int span = steps_max - steps_min;
    if (span < 1) span = 1;
    int steps = steps_min + (int)(noise_hash(index, 227, g_gen.seed) % (uint32_t)span);
    float ang = (float)(noise_hash(index, 229, g_gen.seed) % 628) / 100.0f;

    for (int i = 0; i < steps; ++i) {
        int r = 1 + (int)(noise_hash(index * 733 + i, 233, g_gen.seed) % (uint32_t)rad_max);
        int r2 = r * r + 1;
        for (int dy = -r; dy <= r; ++dy) {
            for (int dx = -r; dx <= r; ++dx) {
                if (dx * dx + dy * dy > r2) continue;
                int tx = x + dx;
                int ty = y + dy;
                if (ty < y0 - 4 || ty > y1 + 4) continue;
                if (wg_ore_host(tile_get(tx, ty))) tile_set(tx, ty, ore);
            }
        }
        ang += (float)((int)(noise_hash(index * 811 + i, 239, g_gen.seed) % 1000) - 500) / 700.0f;
        x += (int)(cosf(ang) * 1.6f);
        y += (int)(sinf(ang) * 1.6f);
        if (x < 4 || x >= w - 4) break;
        if (y < y0 - 4 || y > y1 + 4) break;
    }
}

/* ---- underworld -------------------------------------------------------- */

static void wg_hell_column(int x) {
    int h = g_gen.h;
    int top = g_gen.stone_end;
    for (int y = top; y < h; ++y) tile_set(x, y, WG_ASH);

    /* cavern roof with stalactites, floor above a lava sea */
    int ceil_y = top + 4 + (wg_wave1(x, g_gen.seed + 77, 17) * (h * 22 / 1000)) / 1023;
    int lava_y = h * 955 / 1000 + (wg_wave1(x, g_gen.seed + 83, 29) * (h * 8 / 1000)) / 1023;
    if (lava_y > h - 2) lava_y = h - 2;
    if (ceil_y >= lava_y) ceil_y = lava_y - 3;
    if (ceil_y < top + 1) ceil_y = top + 1;

    for (int y = ceil_y; y < lava_y; ++y) tile_set(x, y, WG_AIR);
    for (int y = lava_y; y < h; ++y) tile_set(x, y, WG_LAVA);

    /* the odd ash spike hanging from the ceiling */
    if ((noise_hash(x, 57, g_gen.seed) % 13) == 0) {
        int len = 2 + (int)(noise_hash(x, 59, g_gen.seed) % 5);
        for (int i = 0; i < len && ceil_y + i < lava_y; ++i) tile_set(x, ceil_y + i, WG_ASH);
    }
}

/* ---- grass ------------------------------------------------------------- */

/* First tile that is neither air nor water: the real walkable surface after
   caves and lakes have had their say. */
static int wg_find_surface(int x) {
    for (int y = 0; y < g_gen.h; ++y) {
        int id = tile_get(x, y);
        if (id == WG_AIR || id == WG_WATER) continue;
        return y;
    }
    return g_gen.h;
}

static void wg_grass_column(int x) {
    int sy = wg_find_surface(x);
    if (sy <= 0 || sy >= g_gen.h) return;
    g_gen.height[(size_t)x] = sy;
    int above = tile_get(x, sy - 1);
    if (above == WG_WATER) return;           /* underwater: no grass */
    int id = tile_get(x, sy);
    int b = wg_biome_at(x);
    if (id == WG_DIRT) {
        if (b == BIO_JUNGLE) tile_set(x, sy, WG_JGRASS);
        else if (b == BIO_SNOW) tile_set(x, sy, WG_SNOW);
        else tile_set(x, sy, WG_GRASS);
    } else if (id == WG_MUD && b == BIO_JUNGLE) {
        tile_set(x, sy, WG_JGRASS);
    }
}

/* ---- trees ------------------------------------------------------------- */

static int wg_tree_clear(int x, int height_needed, int half_width) {
    for (int dx = -half_width; dx <= half_width; ++dx) {
        int xx = x + dx;
        if (xx < 0 || xx >= g_gen.w) continue;
        int sy = wg_column_surface(xx);
        int y0 = sy - height_needed - 2;
        if (y0 < 0) y0 = 0;
        for (int y = y0; y < sy; ++y) {
            int id = tile_get(xx, y);
            if (id == WG_WOOD || id == WG_LEAVES || id == WG_PINE ||
                id == WG_CACTUS || id == WG_WATER) return 0;
        }
    }
    return 1;
}

static void wg_leaf_blob(int cx, int cy, int r, int leaf) {
    int r2 = r * r + 1;
    for (int dy = -r; dy <= r; ++dy) {
        for (int dx = -r; dx <= r; ++dx) {
            if (dx * dx + dy * dy > r2) continue;
            int tx = cx + dx;
            int ty = cy + dy;
            if (ty < 0 || tx < 0 || tx >= g_gen.w) continue;
            if (tile_get(tx, ty) == WG_AIR) tile_set(tx, ty, leaf);
        }
    }
}

static void wg_tree_broadleaf(int x, int sy) {
    int th = 6 + (int)(noise_hash(x, 9, g_gen.seed) % 8);
    if (sy - th < 3) th = sy - 3;
    if (th < 5) return;
    if (!wg_tree_clear(x, th, 3)) return;

    for (int i = 1; i <= th; ++i) tile_set(x, sy - i, WG_WOOD);
    int top = sy - th;

    /* a branch or two part way up */
    int branches = (int)(noise_hash(x, 29, g_gen.seed) % 3);
    for (int bi = 0; bi < branches; ++bi) {
        int by = top + 2 + (int)(noise_hash(x, 31 + bi, g_gen.seed) % (uint32_t)std::max(1, th - 3));
        int dir = (noise_hash(x, 37 + bi, g_gen.seed) & 1) ? 1 : -1;
        int len = 1 + (int)(noise_hash(x, 41 + bi, g_gen.seed) % 2);
        for (int i = 1; i <= len; ++i) {
            if (tile_get(x + dir * i, by) == WG_AIR) tile_set(x + dir * i, by, WG_WOOD);
        }
        wg_leaf_blob(x + dir * (len + 1), by, 2, WG_LEAVES);
    }

    int r = (th >= 10) ? 4 : 3;
    wg_leaf_blob(x, top, r, WG_LEAVES);
    wg_leaf_blob(x, top + 1, r - 1, WG_LEAVES);
}

static void wg_tree_pine(int x, int sy) {
    int th = 8 + (int)(noise_hash(x, 9, g_gen.seed) % 9);
    if (sy - th < 3) th = sy - 3;
    if (th < 6) return;
    if (!wg_tree_clear(x, th, 3)) return;

    for (int i = 1; i <= th; ++i) tile_set(x, sy - i, WG_WOOD);
    int top = sy - th;
    /* Stacked skirts, widest at the bottom. The top two tiers overwrite the
       trunk so the tip is a point rather than a bare pole; below that the
       trunk column is left alone so the stem still reads. */
    int tiers = 3 + th / 4;
    for (int t = 0; t < tiers; ++t) {
        int ty = top + t * 2;
        if (ty >= sy) break;
        int half = t;
        if (half > 3) half = 3;
        for (int dx = -half; dx <= half; ++dx) {
            int tx = x + dx;
            if (dx == 0) {
                if (t < 2) tile_set(tx, ty, WG_PINE);
                continue;
            }
            if (tile_get(tx, ty) == WG_AIR) tile_set(tx, ty, WG_PINE);
            if (tile_get(tx, ty + 1) == WG_AIR) tile_set(tx, ty + 1, WG_PINE);
        }
    }
}

static void wg_tree_jungle(int x, int sy) {
    int th = 10 + (int)(noise_hash(x, 9, g_gen.seed) % 10);
    if (sy - th < 4) th = sy - 4;
    if (th < 8) return;
    if (!wg_tree_clear(x, th, 5)) return;

    /* two-wide trunk */
    for (int i = 1; i <= th; ++i) {
        tile_set(x, sy - i, WG_WOOD);
        tile_set(x + 1, sy - i, WG_WOOD);
    }
    int top = sy - th;
    wg_leaf_blob(x, top, 5, WG_LEAVES);
    wg_leaf_blob(x + 1, top + 2, 4, WG_LEAVES);

    /* vines dangling out of the canopy */
    for (int dx = -4; dx <= 5; ++dx) {
        int tx = x + dx;
        if (tx < 0 || tx >= g_gen.w) continue;
        if ((noise_hash(tx, 47, g_gen.seed) % 3) != 0) continue;
        int vy = top + 4;
        if (tile_get(tx, vy) != WG_LEAVES) continue;
        int len = 2 + (int)(noise_hash(tx, 53, g_gen.seed) % 5);
        for (int i = 1; i <= len; ++i) {
            if (tile_get(tx, vy + i) != WG_AIR) break;
            tile_set(tx, vy + i, WG_VINE);
        }
    }
}

static void wg_cactus(int x, int sy) {
    int th = 2 + (int)(noise_hash(x, 9, g_gen.seed) % 4);
    if (sy - th < 3) return;
    if (!wg_tree_clear(x, th, 2)) return;
    for (int i = 1; i <= th; ++i) tile_set(x, sy - i, WG_CACTUS);
    if (th >= 3 && (noise_hash(x, 61, g_gen.seed) % 3) == 0) {
        int ay = sy - th + 1;
        int dir = (noise_hash(x, 67, g_gen.seed) & 1) ? 1 : -1;
        if (tile_get(x + dir, ay) == WG_AIR) tile_set(x + dir, ay, WG_CACTUS);
        if (tile_get(x + dir, ay - 1) == WG_AIR) tile_set(x + dir, ay - 1, WG_CACTUS);
    }
}

static void wg_plant_column(int x) {
    if (x < 8 || x >= g_gen.w - 8) return;

    /* leave the spawn area open */
    int away = x - g_gen.w / 2;
    if (away < 0) away = -away;
    if (away < 14) return;

    int b = wg_biome_at(x);
    if (b == BIO_OCEAN) return;

    int sy = wg_column_surface(x);
    int ground = tile_get(x, sy);
    if (tile_get(x, sy - 1) != WG_AIR) return;      /* submerged or roofed */

    int chance;
    switch (b) {
    case BIO_JUNGLE: chance = 240; break;
    case BIO_FOREST: chance = 200; break;
    case BIO_SNOW:   chance = 160; break;
    case BIO_PLAINS: chance = 70;  break;
    case BIO_DESERT: chance = 55;  break;
    default:         chance = 110; break;
    }
    if (g_gen.theme == 2) chance += 40;
    if (g_gen.theme == 3) chance -= 15;

    int roll = (int)(noise_hash(x, 1, g_gen.seed) % 1000);
    if (roll >= chance) return;

    if (b == BIO_DESERT) {
        if (ground != WG_SAND) return;
        wg_cactus(x, sy);
    } else if (b == BIO_SNOW) {
        if (ground != WG_SNOW && ground != WG_DIRT) return;
        wg_tree_pine(x, sy);
    } else if (b == BIO_JUNGLE) {
        if (ground != WG_JGRASS && ground != WG_MUD) return;
        wg_tree_jungle(x, sy);
    } else {
        if (ground != WG_GRASS && ground != WG_DIRT) return;
        wg_tree_broadleaf(x, sy);
    }
}

/* ---- decoration -------------------------------------------------------- */

static void wg_decor_column(int x) {
    int sy = wg_column_surface(x);
    if (sy < 2 || sy >= g_gen.h - 1) return;
    int ground = tile_get(x, sy);
    if (tile_get(x, sy - 1) != WG_AIR) return;

    int roll = (int)(noise_hash(x, 33, g_gen.seed) % 1000);
    if (ground == WG_GRASS) {
        if (roll > 880) tile_set(x, sy - 1, WG_FLOWER);
        else if (roll > 700) tile_set(x, sy - 1, WG_LEAVES);
    } else if (ground == WG_JGRASS) {
        if (roll > 760) tile_set(x, sy - 1, WG_LEAVES);
        else if (roll > 690) tile_set(x, sy - 1, WG_FLOWER);
    } else if (ground == WG_SNOW) {
        /* frozen patches in the snow itself; ice hanging in the air above it
           just looked like floating cubes */
        if (roll > 860) tile_set(x, sy, WG_ICE);
    }
}

/* Somewhere flat, dry and open near the middle of the map. */
static void wg_pick_spawn() {
    int w = g_gen.w;
    int mid = w / 2;
    int best = mid;
    int best_score = -1;

    int reach = w / 4;
    if (reach > 400) reach = 400;
    for (int off = 0; off < reach; ++off) {
        for (int s = 0; s < 2; ++s) {
            int x = mid + (s ? -off : off);
            if (x < 12 || x >= w - 12) continue;
            int sy = wg_find_surface(x);
            if (sy < 4 || sy >= g_gen.h - 4) continue;
            int ground = tile_get(x, sy);
            if (ground == WG_WATER || ground == WG_LAVA) continue;
            if (!wg_is_soil_id(ground) && ground != WG_STONE) continue;
            if (tile_get(x, sy - 1) != WG_AIR) continue;
            if (tile_get(x, sy - 2) != WG_AIR) continue;

            /* prefer flat: penalise height change over a short span */
            int rough = 0;
            for (int d = -4; d <= 4; ++d) {
                int xx = x + d;
                if (xx < 0 || xx >= w) continue;
                int diff = wg_find_surface(xx) - sy;
                if (diff < 0) diff = -diff;
                rough += diff;
            }
            int score = 1000 - rough * 30 - off;
            if (score > best_score) {
                best_score = score;
                best = x;
            }
            if (rough == 0) { off = w; break; }      /* perfect, stop looking */
        }
    }

    int sy = wg_find_surface(best);
    if (sy < 3) sy = 3;
    g_gen.spawn_x = best;
    g_gen.spawn_y = sy - 3;
    if (g_gen.spawn_y < 1) g_gen.spawn_y = 1;

    /* make sure the spawn tile is standable */
    if (!wg_is_soil_id(tile_get(best, sy)) && tile_get(best, sy) != WG_STONE) {
        for (int d = -2; d <= 2; ++d) tile_set(best + d, sy, WG_DIRT);
    }
}

/* ---- preview ----------------------------------------------------------- */

static void wg_preview_rgb(int tx, int ty, int* r, int* g_, int* b) {
    uint8_t id = tile_get(tx, ty);
    if (id == WG_AIR) {
        int surf = g_tiles.h / 3;
        if (tx >= 0 && tx < (int)g_gen.height.size()) surf = g_gen.height[(size_t)tx];
        if (ty >= g_gen.stone_end) {
            *r = 42; *g_ = 14; *b = 10;
            return;
        }
        if (ty >= surf) {
            *r = 16; *g_ = 14; *b = 20;
            return;
        }
        *r = g_tiles.skyR;
        *g_ = g_tiles.skyG;
        *b = g_tiles.skyB;
        return;
    }
    const TileDef& d = g_tiles.defs[id];
    *r = d.r;
    *g_ = d.g;
    *b = d.b;
}

static int wg_stage_frac() {
    int denom = 1;
    int cur = g_gen.cursor;
    switch (g_gen.stage) {
    case ST_SETTLE:
    case ST_SHAPE:
        denom = 1;
        break;
    case ST_TERRAIN:
    case ST_WATER:
    case ST_CAVES:
    case ST_HELL:
    case ST_GRASS:
    case ST_TREES:
    case ST_DECOR:
        denom = std::max(1, g_gen.w);
        break;
    case ST_TUNNELS:
        denom = std::max(1, g_gen.tunnel_target);
        break;
    case ST_ORES:
        denom = std::max(1, g_gen.vein_target);
        break;
    case ST_DONE:
        return kGenWeight[ST_DONE];
    default:
        break;
    }
    if (cur < 0) cur = 0;
    if (cur > denom) cur = denom;
    return kGenWeight[g_gen.stage] * cur / denom;
}

} // namespace

/* Shared so the game script can restore the palette after tilemap_load,
   which brings back cells and sky but not the tile table. */
extern "C" void engine_world_tiles_define() {
    wg_define_tiles();
}

extern "C" void engine_world_gen_begin(int size_idx, int theme_idx) {
    g_gen = WorldGen{};
    g_gen.active = 1;
    g_tilemap_draw_hidden = 1;
    if (size_idx < 0) size_idx = 0;
    if (size_idx > 2) size_idx = 2;
    g_gen.size_idx = size_idx;
    g_gen.seed = wg_hash_seed(g_editSeed);
    int theme = theme_idx;
    if (theme < 0 || theme > 3) theme = 0;
    if (theme == 0) theme = 1 + (g_gen.seed % 3);
    g_gen.theme = theme;
    if (size_idx == 0) { g_gen.w = 840; g_gen.h = 240; }
    else if (size_idx == 1) { g_gen.w = 1680; g_gen.h = 360; }
    else { g_gen.w = 2520; g_gen.h = 480; }
    g_gen.stone_end = g_gen.h * 86 / 100;
    g_gen.stage = ST_SETTLE;
    g_gen.cursor = 0;
    g_gen.tip_i = (int)(noise_hash(g_gen.seed, 1, 99) % (uint32_t)kGenTipCount);

    int tunnels = 16 + size_idx * 16;
    if (g_gen.theme == 2) tunnels += tunnels / 3;
    if (g_gen.theme == 3) tunnels += tunnels / 5;
    g_gen.tunnel_target = tunnels;
    g_gen.vein_target = 90 + size_idx * 130;

    wg_file_log("begin");
    engine_log("[vasterra] world gen begin");
}

extern "C" int engine_world_gen_active() {
    return g_gen.active ? 1 : 0;
}

extern "C" int engine_world_gen_progress() {
    if (!g_gen.active) return 0;
    int total = 0;
    int done = 0;
    for (int i = 0; i < ST_COUNT; ++i) total += kGenWeight[i];
    for (int i = 0; i < g_gen.stage; ++i) done += kGenWeight[i];
    done += wg_stage_frac();
    if (total < 1) total = 1;
    int pct = done * 100 / total;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    return pct;
}

extern "C" const char* engine_world_gen_stage() {
    if (!g_gen.active) return "Settling...";
    int s = g_gen.stage;
    if (s < 0) s = 0;
    if (s >= ST_COUNT) s = ST_DONE;
    return kGenStages[s];
}

extern "C" const char* engine_world_gen_tip() {
    int i = g_gen.tip_i;
    if (i < 0 || i >= kGenTipCount) i = 0;
    return kGenTips[i];
}

extern "C" void engine_world_gen_draw_preview(int x, int y, int w, int h) {
    if (!g.backDC || w < 8 || h < 8) return;
    if (g_tiles.w <= 0 || g_tiles.h <= 0) {
        engine_fill_rect(x, y, w, h, 12, 14, 22);
        return;
    }
    static std::vector<uint32_t> pix;
    size_t need = (size_t)w * (size_t)h;
    if (pix.size() != need) pix.assign(need, 0xFF0C0E16u);
    for (int py = 0; py < h; ++py) {
        int ty = py * g_tiles.h / h;
        if (ty < 0) ty = 0;
        if (ty >= g_tiles.h) ty = g_tiles.h - 1;
        for (int px = 0; px < w; ++px) {
            int tx = px * g_tiles.w / w;
            if (tx < 0) tx = 0;
            if (tx >= g_tiles.w) tx = g_tiles.w - 1;
            int cr, cg, cb;
            wg_preview_rgb(tx, ty, &cr, &cg, &cb);
            /* BI_RGB 32bpp is BGRA in memory, so blue goes in the low byte;
               packing red there swapped the preview's channels (blue lava,
               orange sky). */
            pix[(size_t)py * (size_t)w + (size_t)px] =
                0xFF000000u | ((uint32_t)cb) | ((uint32_t)cg << 8) | ((uint32_t)cr << 16);
        }
    }
#ifdef _WIN32
    {
        Gdiplus::Graphics gfx(g.backDC);
        gfx.Flush(Gdiplus::FlushIntentionSync);
    }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    SetDIBitsToDevice(g.backDC, x, y, (DWORD)w, (DWORD)h, 0, 0, 0, (UINT)h,
                      pix.data(), &bi, DIB_RGB_COLORS);
#else
    blit_bgra(x, y, w, h, pix.data());
#endif
}

extern "C" int engine_world_gen_step() {
    if (!g_gen.active) return -1;
    g_gen.steps += 1;
    if ((g_gen.steps % 160) == 0) {
        g_gen.tip_i = (g_gen.tip_i + 1) % kGenTipCount;
    }

    switch (g_gen.stage) {
    case ST_SETTLE: {
        if (engine_tilemap_create(g_gen.w, g_gen.h, 16) == 0) {
            g_gen.active = 0;
            g_tilemap_draw_hidden = 0;
            return -1;
        }
        wg_define_tiles();
        engine_tilemap_set_sky(wg_theme_sky_r(g_gen.theme),
                               wg_theme_sky_g(g_gen.theme),
                               wg_theme_sky_b(g_gen.theme));
        g_gen.height.assign((size_t)g_gen.w, g_gen.h / 3);
        g_gen.biome.assign((size_t)g_gen.w, (uint8_t)BIO_FOREST);
        g_gen.stage = ST_SHAPE;
        g_gen.cursor = 0;
        return 0;
    }
    case ST_SHAPE: {
        wg_build_heightfield();
        g_gen.stage = ST_TERRAIN;
        g_gen.cursor = 0;
        wg_file_log("shape done");
        return 0;
    }
    case ST_TERRAIN: {
        int end = std::min(g_gen.w, g_gen.cursor + 56);
        for (int x = g_gen.cursor; x < end; ++x) wg_fill_column(x);
        g_gen.cursor = end;
        if (g_gen.cursor >= g_gen.w) {
            g_gen.stage = ST_WATER;
            g_gen.cursor = 0;
            wg_file_log("terrain done");
        }
        return 0;
    }
    case ST_WATER: {
        int end = std::min(g_gen.w, g_gen.cursor + 96);
        for (int x = g_gen.cursor; x < end; ++x) {
            wg_water_column(x);
            /* pond seeds on a coarse grid, gated by noise */
            if ((x % 23) == 0 && (noise_hash(x, 101, g_gen.seed) % 100) < 46) wg_make_pond(x);
        }
        g_gen.cursor = end;
        if (g_gen.cursor >= g_gen.w) {
            g_gen.stage = ST_CAVES;
            g_gen.cursor = 0;
            wg_file_log("water done");
        }
        return 0;
    }
    case ST_CAVES: {
        int end = std::min(g_gen.w, g_gen.cursor + 24);
        for (int x = g_gen.cursor; x < end; ++x) wg_cheese_column(x);
        g_gen.cursor = end;
        if (g_gen.cursor >= g_gen.w) {
            g_gen.stage = ST_TUNNELS;
            g_gen.cursor = 0;
            wg_file_log("caves done");
        }
        return 0;
    }
    case ST_TUNNELS: {
        int done = 0;
        while (done < 2 && g_gen.cursor < g_gen.tunnel_target) {
            int surface = (g_gen.cursor % 5) == 0 ? 1 : 0;
            wg_tunnel(g_gen.cursor, surface);
            g_gen.cursor += 1;
            done += 1;
        }
        if (g_gen.cursor >= g_gen.tunnel_target) {
            g_gen.stage = ST_HELL;
            g_gen.cursor = 0;
            wg_file_log("tunnels done");
        }
        return 0;
    }
    case ST_HELL: {
        if (g_gen.cursor == 0) wg_file_log("hell start");
        int end = std::min(g_gen.w, g_gen.cursor + 64);
        for (int x = g_gen.cursor; x < end; ++x) wg_hell_column(x);
        g_gen.cursor = end;
        if (g_gen.cursor >= g_gen.w) {
            g_gen.stage = ST_ORES;
            g_gen.cursor = 0;
            wg_file_log("hell done");
        }
        return 0;
    }
    case ST_ORES: {
        int h = g_gen.h;
        int y_soil = g_gen.soil_top + 12;
        int y_mid  = h * 48 / 100;
        int y_deep = h * 68 / 100;
        int y_ash  = g_gen.stone_end;
        int total = g_gen.vein_target;

        int done = 0;
        while (done < 6 && g_gen.cursor < total) {
            int i = g_gen.cursor;
            int slot = i % 10;
            if (slot <= 3)      wg_vein(i, WG_COPPER, y_soil, y_mid,  7, 16, 2);
            else if (slot <= 5) wg_vein(i, WG_IRON,   y_mid,  y_deep, 6, 14, 2);
            else if (slot == 6) wg_vein(i, WG_GOLD,   y_deep, y_ash,  4, 10, 2);
            else if (slot == 7) wg_vein(i, WG_CLAY,   y_soil, y_mid,  8, 18, 3);
            else                wg_vein(i, WG_GRAVEL, y_mid,  y_ash,  6, 14, 3);
            g_gen.cursor += 1;
            done += 1;
        }
        if (g_gen.cursor >= total) {
            g_gen.stage = ST_GRASS;
            g_gen.cursor = 0;
            wg_file_log("ores done");
        }
        return 0;
    }
    case ST_GRASS: {
        int end = std::min(g_gen.w, g_gen.cursor + 96);
        for (int x = g_gen.cursor; x < end; ++x) wg_grass_column(x);
        g_gen.cursor = end;
        if (g_gen.cursor >= g_gen.w) {
            g_gen.stage = ST_TREES;
            g_gen.cursor = 0;
            wg_file_log("grass done");
        }
        return 0;
    }
    case ST_TREES: {
        if (g_gen.cursor == 0) wg_file_log("trees start");
        int end = std::min(g_gen.w, g_gen.cursor + 32);
        for (int x = g_gen.cursor; x < end; ++x) wg_plant_column(x);
        g_gen.cursor = end;
        if (g_gen.cursor >= g_gen.w) {
            g_gen.stage = ST_DECOR;
            g_gen.cursor = 0;
            wg_file_log("trees done");
        }
        return 0;
    }
    case ST_DECOR: {
        int end = std::min(g_gen.w, g_gen.cursor + 96);
        for (int x = g_gen.cursor; x < end; ++x) wg_decor_column(x);
        g_gen.cursor = end;
        if (g_gen.cursor >= g_gen.w) {
            wg_pick_spawn();
            g_gen.stage = ST_DONE;
            g_gen.cursor = 1;
            wg_file_log("decor done");
        }
        return 0;
    }
    case ST_DONE:
        wg_file_log("done");
        return 1;
    default:
        return -1;
    }
}

extern "C" int engine_worlds_finish_gen(int size_idx, int diff_idx, int theme_idx) {
    wg_file_log("finish start");
    g_tilemap_draw_hidden = 0;
    if (!g_gen.active || g_tiles.w <= 0) {
        wg_file_log("finish inactive");
        engine_tilemap_destroy();
        g_gen = WorldGen{};
        return -1;
    }
    int idx = engine_worlds_create_from_edit(size_idx, diff_idx, theme_idx);
    if (idx < 0) {
        wg_file_log("finish create failed");
        engine_tilemap_destroy();
        g_gen = WorldGen{};
        return -1;
    }
    fs::path dir = fs::path(worlds_root_dir()) / g.worldNames[(size_t)idx];
    fs::path map = dir / "world.map";
    wg_file_log("finish saving");
    int saved = engine_tilemap_save(map.string().c_str());
    if (!saved) {
        wg_file_log("finish save failed");
        engine_worlds_delete(idx);
        engine_tilemap_destroy();
        g_gen = WorldGen{};
        return -1;
    }
    /* ST_DECOR picked a flat, dry, open spot; fall back to the middle column
       if the generator never got that far. */
    int spawn_x = g_gen.spawn_x;
    int spawn_y = g_gen.spawn_y;
    if (spawn_x <= 0 || spawn_x >= g_gen.w || spawn_y <= 0) {
        spawn_x = g_gen.w / 2;
        spawn_y = 8;
        if (spawn_x >= 0 && spawn_x < (int)g_gen.height.size()) {
            spawn_y = g_gen.height[(size_t)spawn_x] - 3;
            if (spawn_y < 1) spawn_y = 1;
        }
    }
    fs::path cfg = dir / "world.cfg";
    FILE* f = nullptr;
    if (fopen_s(&f, cfg.string().c_str(), "ab") == 0 && f) {
        fprintf(f, "width=%d\nheight=%d\nspawn_x=%d\nspawn_y=%d\n",
                g_gen.w, g_gen.h, spawn_x, spawn_y);
        fclose(f);
    }
    engine_tilemap_destroy();
    g_gen = WorldGen{};
    wg_file_log("finish ok");
    engine_log("[vasterra] world gen saved");
    return idx;
}

#include "blueprint.inl"
#include "blueprint_tools.inl"
#ifndef _WIN32
#include "sound_linux.h"
#endif
#include "sfx.inl"
#include "sky.inl"
#include "particles.inl"
#include "fx.inl"
#include "environ.inl"
#include "glass.inl"
#include "raycast.inl"
#include "render3d.inl"
#include "anim3d_api.inl"
#include "model_view.inl"
#include "shrink.inl"
#include "nav.inl"
#include "blueprint_talk.inl"
#include "zones.inl"
#include "save.inl"
#include "actions.inl"
#include "players.inl"
#include "looks.inl"
#include "recover.inl"
#include "shapes.inl"
#include "view_marker.inl"
#include "build_tools.inl"
#include "web_export.inl"
#include "senses.inl"
#include "ui_layout.inl"
#include "ui_style.inl"
#include "ui_behave.inl"
#include "ui_widgets.inl"
#include "ui_richtext.inl"
#include "build_errors.inl"
#include "script_search.inl"
#include "code_editor.inl"
#include "mcp_bridge.inl"
