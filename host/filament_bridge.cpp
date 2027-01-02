/* Filament 1.78 view for Eyescire. Built with MSVC and loaded by engine.dll
   (on Linux: clang with libc++, loaded by libengine.so).
   Lighting, shadows, sky, materials, and textures go through Filament.
   The editor's 2D chrome is a transparent overlay on top of this swap chain. */

#include <map>
#include <set>
#include <unordered_set>
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG   /* only for its unpacking */
#include "../third_party/stb/stb_image.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <backend/platforms/PlatformWGL.h>
#endif
#include "filament_bridge.h"

#include <filament/Camera.h>
#include <filament/Color.h>
#include <filament/ColorGrading.h>
#include <filament/Engine.h>
#include <filament/Fence.h>
#include <filament/Frustum.h>
#include <filament/IndexBuffer.h>
#include <filament/IndirectLight.h>
#include <filament/LightManager.h>
#include <filament/Material.h>
#include <filament/MaterialInstance.h>
#include <filament/RenderableManager.h>
#include <filament/RenderTarget.h>
#include <filament/Renderer.h>
#include <filament/Scene.h>
#include <filament/Skybox.h>
#include <filament/SwapChain.h>
#include <filament/Texture.h>
#include <filament/TextureSampler.h>
#include <filament/ToneMapper.h>
#include <filament/TransformManager.h>
#include <filament/VertexBuffer.h>
#include <filament/View.h>
#include <filament/Viewport.h>

#ifdef ES_NO_FILAMAT
#include "filamat_stub.h"   /* a web game has its shaders ready made */
#else
#include <filamat/MaterialBuilder.h>
#endif

#include <geometry/SurfaceOrientation.h>

#include <utils/EntityManager.h>

#include <math/mat3.h>
#include <math/mat4.h>
#include <math/quat.h>
#include <math/vec2.h>
#include <math/vec3.h>
#include <math/vec4.h>

#if defined(__EMSCRIPTEN__)
#include <backend/platforms/PlatformWebGL.h>
#include <emscripten/html5.h>
#include <emscripten/em_js.h>
#elif !defined(_WIN32)
/* last: Xlib's macros would break the headers above */
#include <backend/platforms/PlatformGLX.h>
#include <GL/glx.h>
#include <dlfcn.h>
#include <sys/resource.h>
#include <unistd.h>
#undef None
#undef Success
#undef Bool
#undef Status
#undef Always
#undef Convex
#endif

#include <filesystem>
#include <fstream>
#include <algorithm>
#include <chrono>
#include <complex>
#include <numeric>
#include <random>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <deque>
#include <utility>
#include <vector>
#include <thread>
#include <future>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <semaphore>

#include "jobs.h"

using namespace filament;
using namespace filament::math;

/* A browser's WebGL 2 is OpenGL for phones. Its shaders are made once, when
   the web player is built (fb_bake), so there is time to make them good. */
static auto kMatPlatform = filamat::MaterialBuilder::Platform::DESKTOP;
static auto kMatOptimize = filamat::MaterialBuilder::Optimization::NONE;
static const char* g_bakeDir = nullptr;      /* fb_bake is running */

namespace {

struct GpuMesh {
    VertexBuffer* vb = nullptr;
    IndexBuffer* ib = nullptr;
    uint32_t count = 0;
    float3 lo{ 0.f }, hi{ 0.f };             /* bounds of its points */
    std::vector<float> sheet;                /* fb_sheet: the places it has now */
    int cols = 0;
};

struct TexRec {
    Texture* tex = nullptr;
    int w = 0, h = 0;
    uint64_t print = 0;
};

/* A few hundred bytes from all over a picture, as one number. Pictures are
   found by the address of their pixels; once one is freed, another of the same
   size can land on that address, and this tells the two apart. */
uint64_t pic_print(const unsigned char* px, size_t n) {
    uint64_t h = 0xCBF29CE484222325ull;
    if (!px || !n) return h;
    constexpr size_t kTaps = 256;
    for (size_t i = 0; i < kTaps; ++i) {
        size_t at = n <= kTaps ? i % n : (size_t)((uint64_t)(n - 1) * i / (kTaps - 1));
        h = (h ^ px[at]) * 0x100000001B3ull;
    }
    return h;
}

struct LineRec {
    float a[3], b[3];
    uint8_t r, g, bcol, alpha;
    int depth;
};

struct App {
    Engine* engine = nullptr;
    SwapChain* swap = nullptr;
    Renderer* renderer = nullptr;
    View* view = nullptr;      /* of the part being drawn: one of views */
    /* Split screen: fb_view says which part of the window the next fb_begin is
       for. Each part has a view of its own, since a view remembers its last
       frame. They are drawn one after the other, each from the whole scene
       submitted again, and the window shows them when the last one is done. */
    View* views[4] = {};
    struct Part { int i = 0, n = 1, x = 0, y = 0, W = 0, H = 0; } part, nextPart;
    View* blankView = nullptr;       /* shows nothing: see part_draw */
    Scene* blankScene = nullptr;
    Scene* scene = nullptr;
    /* Bounce-light captures draw this copy of the scene's layer-1 meshes and
       lights, with a cheap sun (one small shadow map instead of four big
       cascades): a probe sees the room 6 times, so that cost adds up. */
    Scene* giScene = nullptr;
    bool giActive = false;                   /* volumes this frame: fill giScene */
    bool meshCull = false;                   /* next add_mesh has true bounds: cull it */
    Camera* camera = nullptr;
    utils::Entity cameraEntity;

    Material* lit = nullptr;
    Material* litFade = nullptr;
    Material* tex = nullptr;
    Material* texFade = nullptr;
    Material* unlit = nullptr;
    Material* unlitFront = nullptr;
    Material* hull = nullptr;
    Material* sprite = nullptr;
    Material* spriteBatch = nullptr;   /* many sprites of one picture, one draw */
    Material* overlayMat = nullptr;

    Texture* white = nullptr;
    Texture* flatN = nullptr;
    Texture* black = nullptr;
    TextureSampler samp;
    TextureSampler sampEdge;
    TextureSampler sampGround;   /* pictures seen at a slant: sharper, and a little slower */
    TextureSampler sampSprite;

    GpuMesh unit[4];
    std::unordered_map<const void*, GpuMesh> models;
    std::unordered_map<const void*, TexRec> textures;

    Skybox* sky = nullptr;
    Texture* skyTex = nullptr;
    std::string skyStamp;
    IndirectLight* ibl = nullptr;

    std::vector<utils::Entity> ents;
    std::vector<MaterialInstance*> mats;
    std::vector<VertexBuffer*> dynVb;
    std::vector<IndexBuffer*> dynIb;
    std::vector<Texture*> junkTex;
    std::vector<LineRec> lines;

    Texture* ovTex = nullptr;
    int ovW = 0, ovH = 0;
    int haveOverlay = 0;

    std::vector<unsigned char> capture;
    int capW = 0, capH = 0;
    int capReady = 0;

    /* The 2D overlay has its own view, drawn after the 3D view and blended
       over it, so bloom, vignette, tone mapping and TAA never touch the UI. */
    View* uiView = nullptr;
    Scene* uiScene = nullptr;
    Camera* uiCamera = nullptr;
    utils::Entity uiCameraEntity;
    std::vector<utils::Entity> uiEnts;

    /* Color grading is costly to build (it bakes a LUT), so it is rebuilt
       only when its inputs change. nullptr is Filament's default look. */
    ColorGrading* grading[4] = {};   /* one for each part of the screen: looks can differ */
    float gradeKey[4][4 + LOOK_COUNT] = {};
    int gradeBuilt[4] = {};     /* 1 the full table, 2 the quick one */
    int gradeStill[4] = {};     /* frames since the numbers last changed */
    /* film grain over each part, drawn under the interface */
    struct Grain { float x0, y0, x1, y1, amount, cells[2]; };
    std::vector<Grain> grain;
    Material* grainMat = nullptr;

    /* Reflections. Layers: 1 scene, 2 editor gizmos, 4 mirror glass. Mirror
       and probe views see layer 1 only, so they never show gizmos or glass. */
    int drawLayer = 1;
    int reflSky = 0;
    Texture* skyRefl = nullptr;     /* mipmapped copy of the cubemap sky */
    Texture* clearRefl = nullptr;   /* flat sky (clear color) */
    int clearReflKey = -1;
    unsigned char clear8[3] = { 0, 0, 0 };
    std::vector<Texture*> deadTex;  /* freed once the light that used them is gone */

    int probeOn = 0;
    float probePos[3] = { 0, 0, 0 };
    int probeSerial = 0;
    int probeWait = 0;
    bool probeDue = false;
    Texture* probeTex = nullptr;    /* what shiny surfaces reflect */
    Texture* probeNext = nullptr;   /* captured, swapped in by the next fb_ambient */
    Texture* probeDepth = nullptr;
    View* probeView[6] = {};
    Camera* probeCam[6] = {};
    utils::Entity probeCamEnt[6];
    RenderTarget* probeRT[6] = {};

    /* A mirror, or a water surface when water is set (shares the slots). */
    struct MirrorReq {
        mat4f xf; int r, g, b;
        int water = 0;
        float clarity = 0.5f, wave = 0.3f, speed = 0.4f, flowDeg = 0.f, flow = 0.f;
        /* fb_water_look: deep color (sRGB), visibility (m), caustics, bend,
           pool depth below the surface */
        float deep[3] = { 8, 46, 62 };
        float vis = 20.f, caustic = 0.6f, bend = 0.5f, depth = 1.f;
        /* foam amount 0..1, how far from the shore it reaches (m), wet shore */
        float foam = 0.5f, foamW = 0.6f; int wet = 1;
        /* fb_water_waves: the engine's clock (-1 = ours), and for an ocean
           its wave trains (8 floats each), longest wave, crest sharpness
           and the depth map */
        float time = -1.f;
        int ocean = 0, nWaves = 0;
        float Lp = 30.f, qTot = 0.5f;
        float waves[80] = {};
        Texture* shore = nullptr;
        /* fb_water_ripples: rings (8 floats each) and how many, rain,
           ripple and splash amounts */
        float rip[24 * 8] = {};
        int nRip = 0;
        float rain = 0.f, ripAmt = 0.6f, splAmt = 0.6f;
    };
    std::vector<MirrorReq> mirrors;
    struct MirrorSlot {
        Texture* color = nullptr;
        Texture* depth = nullptr;
        RenderTarget* rt = nullptr;
        View* view = nullptr;
        Camera* cam = nullptr;
        utils::Entity camEnt;
        int w = 0, h = 0;
        bool blur = false;   /* water: blur it down its mips */
        bool used = false;
        bool skip = false;   /* browsers: its shaders are not there yet */
    };
    MirrorSlot mslot[4];
    Material* mirrorMat = nullptr;
    GpuMesh quad;
    Material* waterMat = nullptr;
    GpuMesh grid;                   /* water: a fine square for the swells */
    GpuMesh oceanMesh;              /* ocean: rings round the eye */
    /* ocean depth maps, by the engine's revision number */
    struct ShoreTex { Texture* tex = nullptr; unsigned rev = 0; int n = 0; unsigned used = 0; };
    ShoreTex shoreTex[4];
    unsigned shoreUse = 0;
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    float sunDir[3] = { 0, -1, 0 }; /* the way the light travels */
    float sunCol[3] = { 0, 0, 0 };  /* 0 when there is no sun this frame */

    /* Grass and rocks (filament_scatter.inl). Grass is layer 8: only the
       main view draws it. */
    Material* grassMat = nullptr;
    Material* rockMat = nullptr;
    GpuMesh grassLod[3];
    GpuMesh rockMesh[6];
    bool scatterTried = false, scatterOk = false;
    struct ScatterRec {
        Texture* mask = nullptr;            /* RG8: grass, rock */
        int rev = -1, mw = 0, mh = 0;
        std::vector<unsigned char> maskCopy;
        uint64_t rockKey = 0;
        Texture* rockData = nullptr;        /* RGBA32F, 4 x rocks */
        int rockStart[6] = {}, rockCount[6] = {};
        int lastFrame = 0;
        std::vector<unsigned char> most;    /* the most grass in each chunk, 0..255 */
        int mostRev = -1, mostX = 0, mostZ = 0;
        std::vector<float> cells;           /* the chunks in view, as last sent to list[listAt] */
        Texture* list[12] = {};             /* RG32F; three for each part of a split screen */
        int listAt = 0;
        VertexBuffer* sheetV = nullptr;     /* the lawn */
        IndexBuffer* sheetI = nullptr;
        float sheetX = 0, sheetY = 0;
        float lawn[4] = {};                 /* density, height, flowers, dry: for a terrain's ground */
    };
    std::unordered_map<int, ScatterRec> scatter;
    int frameNo = 0;
    float windStr = 0.f, windDir[2] = { 1.f, 0.f };
    /* how far the gusts have rolled, the blades fluttered and the fog drifted:
       summed frame by frame, since the wind's strength changes all the time
       (time * speed would throw them back and forth with every change) */
    double windRoll = 0.0, windFlut = 0.0, windFog = 0.0;
    std::chrono::steady_clock::time_point windAt{};
    float benders[8][4] = {};
    int benderCount = 0;

    float fov = 60.f, aspect = 1.f;
    double3 eye{ 0, 0, 0 }, target{ 0, 0, -1 }, up{ 0, 1, 0 };
    FogOptions fog;

    int shadows = 1;
    /* fb_shadows: quality 0 low (hard PCF) / 1 medium / 2 high (soft PCSS),
       softness (1 = natural), distance in meters, contact shadows, reach (m). */
    int shQuality = 1;
    float shSoft = 1.f, shDist = 150.f, shReach = 0.3f;
    int shContact = 1;
    /* fb_light_shadow: settings for the next fb_sun / fb_point / fb_spot */
    int nextCast = -1;
    float nextSoft = 1.f;
    float4 contactParam{ 0, 0, 0, 0 };   /* kContactShader's materialParams.contact */
    int aa = 1;
    float camNear = 0.05f;
    float camFar = 16000.f;
    int width = 16, height = 16;
    float clearR = 0, clearG = 0, clearB = 0;
    void* hwnd = nullptr;
};

App* A = nullptr;
std::string g_err;

/* How frames reach the screen. Filament's own window code always waits for
   the monitor and offers no way out, and its answer to a busy GPU is to drop
   the frame the engine has just built. Here the wait follows the VSync
   setting, and pace_wait() holds the engine until the GPU has room, so every
   frame that is built is also shown and the fps counter tells the truth. */
std::atomic<int> g_swapWant{ 1 };
std::mutex g_paceLock;
std::condition_variable g_paceCv;
std::deque<bool> g_showNext;               /* split screen: whether the next finished parts end a picture */
uint64_t g_paceSent = 0, g_paceDone = 0;   /* frames handed over / through the GPU */

/* For the "Preparing shaders" screen: the frames the GL thread still has to
   finish, since when it is on this one, and the programs it has started. */
uint64_t g_framesSent = 0, g_framesDone = 0;
std::chrono::steady_clock::time_point g_frameSince;
std::atomic<int> g_programs{ 0 };
int g_programsCalm = 0;                    /* started when no frame was late */
void (*g_buildNote)(void) = nullptr;

#ifdef __EMSCRIPTEN__
/* On a page the browser shows the picture and holds the game to the screen's
   rate; nothing waits, and everything runs on the one thread. */
class EsPlatform final : public backend::PlatformWebGL {};
std::atomic<int> g_glVersion{ 450 };
std::atomic<bool> g_glOnD3D12{ false };
#define ES_MIN_GL 300
EsPlatform* g_platform = nullptr;

/* WebGL cannot map buffers. Filament names these, but takes other ways there. */
extern "C" void* glMapBufferRange(unsigned, long, long, unsigned) { return nullptr; }
extern "C" unsigned char glUnmapBuffer(unsigned) { return 0; }

void pace_all_done() {
    g_paceDone = g_paceSent;
    g_framesDone = g_framesSent;
}
void pace_send() { ++g_paceSent; ++g_framesSent; }
void pace_wait() {
    A->engine->execute();
    pace_all_done();
}
#else
#ifdef _WIN32
#define ES_GLAPI WINAPI
using GlPlatform = backend::PlatformWGL;
static void* gl_proc(const char* name) { return (void*)wglGetProcAddress(name); }
#else
#define ES_GLAPI
using GlPlatform = backend::PlatformGLX;
static void* gl_proc(const char* name) { return (void*)glXGetProcAddressARB((const GLubyte*)name); }
#endif

/* The oldest OpenGL the 3D renderer starts on. Raise it whenever a feature
   needs more: older drivers then get a message and the simple renderer. From
   450 on, pkg_lower_version and what uses it can go. */
#ifndef ES_MIN_GL
#define ES_MIN_GL 410
#endif
std::atomic<int> g_glVersion{ 450 };   /* what the graphics driver has: 430 is OpenGL 4.3 */
std::atomic<bool> g_glOnD3D12{ false };   /* Mesa's OpenGL over Direct3D 12, which WSL uses */

class EsPlatform final : public GlPlatform {
    using GlSync = struct EsSync_*;
#ifdef _WIN32
    using SwapFn = BOOL (WINAPI*)(int);
    void swap_interval(int n) { swap_(n); }
    static constexpr const char* kSwapName = "wglSwapIntervalEXT";
#else
    using SwapFn = void (*)(Display*, GLXDrawable, int);
    void swap_interval(int n) { swap_(glXGetCurrentDisplay(), glXGetCurrentDrawable(), n); }
    static constexpr const char* kSwapName = "glXSwapIntervalEXT";
#endif
    using FenceFn = GlSync (ES_GLAPI*)(unsigned, unsigned);
    using WaitFn = unsigned (ES_GLAPI*)(GlSync, unsigned, uint64_t);
    using DelFn = void (ES_GLAPI*)(GlSync);
    SwapFn swap_ = nullptr;
    FenceFn fence_ = nullptr;
    WaitFn wait_ = nullptr;
    DelFn del_ = nullptr;
    bool loaded_ = false;
    int applied_ = -1;
    SwapChain* on_ = nullptr;
    GlSync last_ = nullptr;

    /* Filament's GL thread, with the context just made */
    backend::Driver* createDriver(void* shared, const DriverConfig& config) override {
        backend::Driver* d = GlPlatform::createDriver(shared, config);
        using IntFn = void (ES_GLAPI*)(unsigned, int*);
        using StrFn = const unsigned char* (ES_GLAPI*)(unsigned);
        IntFn get = (IntFn)gl_proc("glGetIntegerv");
        StrFn str = (StrFn)gl_proc("glGetString");
#ifdef _WIN32
        /* old functions: only the library itself has them */
        if (!get) get = (IntFn)(void*)GetProcAddress(GetModuleHandleA("opengl32.dll"), "glGetIntegerv");
        if (!str) str = (StrFn)(void*)GetProcAddress(GetModuleHandleA("opengl32.dll"), "glGetString");
#endif
        int major = 0, minor = 0;
        if (d && get) { get(0x821B /* GL_MAJOR_VERSION */, &major); get(0x821C /* GL_MINOR_VERSION */, &minor); }
        g_glVersion = major > 0 ? major * 100 + minor * 10 : 450;
        const char* card = d && str ? (const char*)str(0x1F01 /* GL_RENDERER */) : nullptr;
        g_glOnD3D12 = card && std::strncmp(card, "D3D12", 5) == 0;
        return d;
    }
    /* Filament's GL thread */
    void commit(SwapChain* sc) noexcept override {
        {
            std::lock_guard<std::mutex> l(g_paceLock);
            bool show = true;
            if (!g_showNext.empty()) { show = g_showNext.front(); g_showNext.pop_front(); }
            if (!show) return;      /* more parts of this picture are to come */
        }
        if (!loaded_) {
            loaded_ = true;
            swap_ = (SwapFn)gl_proc(kSwapName);
            fence_ = (FenceFn)gl_proc("glFenceSync");
            wait_ = (WaitFn)gl_proc("glClientWaitSync");
            del_ = (DelFn)gl_proc("glDeleteSync");
        }
        const int want = g_swapWant.load();
        if (swap_ && (want != applied_ || sc != on_)) { swap_interval(want); applied_ = want; on_ = sc; }
        GlPlatform::commit(sc);
        /* at most one frame waits behind the one the GPU is drawing */
        if (fence_ && wait_ && del_) {
            GlSync now = fence_(0x9117 /* GL_SYNC_GPU_COMMANDS_COMPLETE */, 0);
            if (last_) { wait_(last_, 1 /* flush */, 250000000ull); del_(last_); }
            last_ = now;
        }
        {
            std::lock_guard<std::mutex> l(g_paceLock);
            ++g_paceDone;
            if (g_framesDone < g_framesSent) ++g_framesDone;
            g_frameSince = std::chrono::steady_clock::now();
        }
        g_paceCv.notify_all();
    }
};
EsPlatform* g_platform = nullptr;

/* before endFrame: a small frame can be through the GL thread before the engine
   gets to its next line, and must be counted as sent by then. Counted later it
   would never count as done, and "Preparing shaders" would wait for it forever. */
void pace_send() {
    std::lock_guard<std::mutex> l(g_paceLock);
    g_showNext.push_back(true);
    ++g_paceSent;
    if (g_framesSent == g_framesDone) g_frameSince = std::chrono::steady_clock::now();
    ++g_framesSent;
}

/* after flushAndWait: nothing can still be on its way */
void pace_all_done() {
    std::lock_guard<std::mutex> l(g_paceLock);
    g_paceDone = g_paceSent;
    g_framesDone = g_framesSent;
}

/* after endFrame: until the frame before this one is on its way */
void pace_wait() {
    std::unique_lock<std::mutex> l(g_paceLock);
    /* a late frame that is building shaders gives the engine time to say so */
    const int limit = g_programs != g_programsCalm ? 120 : 300;
    if (!g_paceCv.wait_for(l, std::chrono::milliseconds(limit), [] { return g_paceSent - g_paceDone <= 1; }))
        g_paceDone = g_paceSent - 1;   /* a hidden window or a lost driver: do not stall */
    else g_programsCalm = g_programs;
}
#endif

void set_err(const char* s) { g_err = s ? s : ""; }

void free_buf(void*, size_t, void* user) {
    delete static_cast<std::vector<unsigned char>*>(user);
}

void note(const char* s) {
#ifdef _WIN32
    OutputDebugStringA(s);
    OutputDebugStringA("\n");
#endif
}

/* Cloud shadows from the live sky (filament_sky.inl): the picture of tiling
   noise the clouds are made from, looked up where the sun's ray through this
   point crosses the cloud layer. It is read for every lit pixel, leaf behind
   leaf, so it must stay cheap. materialParams.cloudA:
   layer offsets; cloudB: x threshold, y strength (0 off), z height, w 1/scale. */
static const char* kCloudShader = R"GLSL(
#ifndef ES_POOLS
#define ES_POOLS true
#define ES_WTHR true
#define ES_CLOUDS true
#endif
uint esHash(uint x, uint y, uint s) {
    uint h = (x * 0x8da6b343u) ^ (y * 0xd8163841u) ^ (s * 0xcb1ab31fu);
    h ^= h >> 13u; h *= 0x5bd1e995u; h ^= h >> 15u;
    return h;
}

float esLat(int x, int y, int c, uint s) {
    return float(esHash(uint(x % c), uint(y % c), s) & 0xffffu) / 65535.0;
}

float esVNoise(highp vec2 q, int c, uint s) {
    highp vec2 p = q * float(c);
    highp vec2 i = floor(p);
    vec2 f = p - i;
    f = f * f * (3.0 - 2.0 * f);
    int x = int(i.x), y = int(i.y);
    float a = esLat(x, y, c, s), b = esLat(x + 1, y, c, s);
    float d = esLat(x, y + 1, c, s), e = esLat(x + 1, y + 1, c, s);
    return mix(mix(a, b, f.x), mix(d, e, f.x), f.y);
}

#ifdef ES_CLOUD_MATH
float esFbm(highp vec2 q, uint s) {
    q = fract(q);
    float sum = 0.0, w = 0.5, n = 0.0;
    int c = 4;
    for (int o = 0; o < 5; o++) {
        sum += w * esVNoise(q, c, s + uint(o));
        n += w; w *= 0.5; c *= 2;
    }
    return sum / n;
}
#endif

float esCloudShadow() {
    highp vec4 cb = materialParams.cloudB;
    if (cb.y <= 0.0) return 1.0;
    highp vec3 wp = getUserWorldPosition();
    highp vec3 L = frameUniforms.lightDirection;
    if (L.y < 0.03) return 1.0;
    highp vec2 xz = wp.xz + L.xz * ((cb.z - wp.y) / L.y);
    highp vec4 ca = materialParams.cloudA;
    highp vec2 q = xz * cb.w + ca.xy;
#ifdef ES_CLOUD_MATH   /* no texture unit to spare: work the same noise out */
    float m = 0.62 * esFbm(q, 1u) + 0.38 * esFbm(q * 1.7 + ca.zw, 17u);
#else
    float m = 0.62 * textureLod(materialParams_cloudN, q, 0.0).r
            + 0.38 * textureLod(materialParams_cloudN, q * 1.7 + ca.zw, 0.0).g;
#endif
    float c = clamp((m - cb.x) / 0.16, 0.0, 1.0);
    return 1.0 - cb.y * smoothstep(0.0, 0.55, c);
}

/* Water (fb_water_look): up to four pools, five vec4 each in
   materialParams.water. a: the middle of the surface, pool depth; b: across
   axis over its half width, caustics; c: the other axis over its half
   width, murk per meter; d: deep color (linear), the pool's own clock;
   e: x how high the wet band reaches above the water (m, 0 none).
   materialParams.waterT.y counts them. Under a surface, the sun and sky
   reaching a point are tinted and dimmed by the water above it, and the
   sun's share dances with caustics. Just above one, walls facing the water
   catch a little of the sun it throws back. */
float esCaustic(highp vec2 p, float t) {
    highp vec2 i = p;
    float c = 1.0;
    for (int n = 0; n < 4; n++) {
        float tt = t * (1.0 - 3.5 / float(n + 1));
        i = p + vec2(cos(tt - i.x) + sin(tt + i.y), sin(tt - i.y) + cos(tt + i.x));
        c += 1.0 / length(vec2(p.x / (sin(i.x + tt) / 0.005), p.y / (cos(i.y + tt) / 0.005)));
    }
    c /= 4.0;
    c = 1.17 - pow(c, 1.4);
    return pow(abs(c), 5.0);
}

/* the pattern where the sun's light crosses the surface at s, two layers
   so it does not read as one tile; it averages 1 */
float esCausticAt(highp vec3 s, highp vec4 a, highp vec4 b, highp vec4 c, float t) {
    float farC = smoothstep(25.0, 90.0, distance(getWorldCameraPosition(), s));
    if (farC >= 1.0) return 1.0;
    highp vec3 rel = s - a.xyz;
    highp vec2 q = vec2(dot(rel, b.xyz) / length(b.xyz), dot(rel, c.xyz) / length(c.xyz));
    /* bent slowly and the layers turned apart, so the squares they repeat in
       never line up; far off only their average is left */
    highp vec2 wq = fract(q / 112.0);
    q += 5.0 * (vec2(esVNoise(wq, 16, 21u), esVNoise(wq, 16, 22u)) - 0.5);
    highp vec2 r = vec2(0.8 * q.x + 0.6 * q.y, -0.6 * q.x + 0.8 * q.y);
    highp vec2 p1 = mod(q * (6.2831853 / 4.0), 6.2831853) - 250.0;
    highp vec2 p2 = mod(r * (6.2831853 / 5.5) + 1.3, 6.2831853) - 250.0;
    float c12 = (0.65 * esCaustic(p1, t) + 0.45 * esCaustic(p2, t * 0.8 + 11.0)) * 3.7;
    return mix(c12, 1.0, farC);
}

vec3 esWSun = vec3(1.0);   /* the sun's light reaching this point, through water */
vec3 esWAmb = vec3(1.0);   /* the sky's */
float esWBounce = 0.0;     /* sun thrown back off a water surface onto this point */
float esWWet = 0.0;        /* 1 where the shore just above the water is wet */

void esWaterAt(highp vec3 wp, vec3 n) {
    esWSun = vec3(1.0); esWAmb = vec3(1.0); esWBounce = 0.0; esWWet = 0.0;
    float count = materialParams.waterT.y;
    highp vec3 L = frameUniforms.lightDirection;
    for (int k = 0; k < 4; k++) {
        if (float(k) >= count) break;
        highp vec4 a = materialParams.water[k * 5];
        highp vec4 b = materialParams.water[k * 5 + 1];
        highp vec4 c = materialParams.water[k * 5 + 2];
        vec4 d = materialParams.water[k * 5 + 3];
        vec4 e = materialParams.water[k * 5 + 4];
        highp vec3 N = normalize(cross(b.xyz, c.xyz));
        highp vec3 rel = wp - a.xyz;
        float edge = max(abs(dot(rel, b.xyz)), abs(dot(rel, c.xyz)));
        float h = dot(rel, N);
        float sunN = dot(L, N);
        if (h <= 0.0) {
            float dep = -h;
            if (edge > 1.0 || dep > a.w + 0.05) continue;
            vec3 dn = d.rgb / max(max(d.r, d.g), max(d.b, 1e-3));
            vec3 ext = c.w * mix(vec3(1.35), vec3(0.7), dn);
            esWAmb = exp(-ext * dep * 0.6);
            vec3 sun = exp(-ext * dep / max(sunN, 0.25));
            float cs = 0.0;
            if (b.w > 0.0 && sunN > 0.02) {
                /* the sun's ray bends toward straight down as it enters */
                highp vec3 Lr = normalize(L + N * (sunN * 0.6 + 0.4));
                highp vec3 s = wp + Lr * (dep / max(dot(Lr, N), 0.05));
                float fade = smoothstep(0.0, 0.3, dep) * exp(-c.w * dep * 0.35)
                           * (1.0 - smoothstep(0.96, 1.0, edge));
                /* brighter lines, darker gaps, the same light overall */
                cs = b.w * fade * (esCausticAt(s, a, b, c, d.w) - 1.0);
            }
            esWSun = sun * max(1.0 + 2.2 * cs, 0.1);
            return;
        }
        /* the wet band: just above the water, inside the pool or a hand's
           width past its edge (a wall standing at the rim) */
        if (e.x > 0.0 && h < e.x * 1.5) {
            float ou = max(abs(dot(rel, b.xyz)) - 1.0, 0.0) / length(b.xyz);
            float ov = max(abs(dot(rel, c.xyz)) - 1.0, 0.0) / length(c.xyz);
            float out_ = length(vec2(ou, ov));
            /* a ragged top edge, as wet sand dries unevenly */
            highp vec2 wq = vec2(dot(rel, b.xyz) / length(b.xyz), dot(rel, c.xyz) / length(c.xyz));
            float rag = 0.3 + 0.9 * esVNoise(fract(wq * 0.05), 16, 7u) + 0.5 * esVNoise(fract(wq * 0.21), 16, 9u);
            float wet = 0.62 * (1.0 - smoothstep(0.0, e.x * 1.15 * rag, h))
                      * (1.0 - smoothstep(0.1, 0.4, out_));
            esWWet = max(esWWet, wet);
        }
        if (b.w > 0.0 && h < 3.0 && sunN > 0.05) {
            highp vec3 R = reflect(-L, N);   /* the sun's light, thrown back up */
            float rN = dot(R, N);
            highp vec3 s = wp - R * (h / max(rN, 0.05));
            highp vec3 rs = s - a.xyz;
            if (max(abs(dot(rs, b.xyz)), abs(dot(rs, c.xyz))) < 1.0) {
                float face = max(dot(n, -R), 0.0);
                float near = 1.0 - smoothstep(0.0, 3.0, h);
                float pat = esCausticAt(s, a, b, c, d.w);
                esWBounce = max(esWBounce, b.w * 0.3 * face * near * near * pat * pat);
            }
        }
    }
}

/* Weather on surfaces (wthr): [0] wetness, snow cover, rain now, clock;
   [1] puddles, shelter map middle x, z, 1/size; [2] map base height,
   height range, shelter on, flash; [3] wind x, z, snow now, gust.
   rainOcc holds the top of whatever stands over each cell, two bytes of
   height (0 = open sky), and its underside in the third. */
float esShelterAt(highp vec2 p, highp float y) {
    vec4 w1 = materialParams.wthr[1];
    vec4 w2 = materialParams.wthr[2];
    highp vec2 uv = (p - w1.yz) * w1.w + 0.5;
    if (uv.x <= 0.0 || uv.y <= 0.0 || uv.x >= 1.0 || uv.y >= 1.0) return 0.0;
    vec3 t = textureLod(materialParams_rainOcc, uv, 0.0).rgb;
    highp float q = floor(t.r * 255.0 + 0.5) * 256.0 + floor(t.g * 255.0 + 0.5);
    if (q < 0.5) return 0.0;
    highp float top = w2.x + q / 65535.0 * w2.y;
    highp float bot = w2.x + floor(t.b * 255.0 + 0.5) / 255.0 * w2.y;
    /* under it only if it stands clear above: not beside a box on the ground */
    return smoothstep(0.05, 0.35, top - y) * smoothstep(0.05, 0.25, bot - y);
}

/* 0 out in the open, 1 under a roof. A wall looks a little out from its
   face (its own top does not keep it dry); the rain comes in slanted with
   the wind, so the look goes a little upwind too. */
float esShelter(highp vec3 wp, vec3 n, int taps) {
    if (materialParams.wthr[2].z < 0.5) return 0.0;
    highp vec2 p = wp.xz + n.xz * 0.6 - materialParams.wthr[3].xy * 0.35;
    if (taps < 2) return esShelterAt(p, wp.y);
    /* most of a map step each way, so the dry patch's edge is soft; any
       wider and the ground beside a solid box would read as under it */
    float cell = 0.75 / materialParams.wthr[1].w / 128.0;
    float s = esShelterAt(p + vec2(-cell, -cell), wp.y) + esShelterAt(p + vec2(cell, -cell), wp.y)
            + esShelterAt(p + vec2(-cell, cell), wp.y) + esShelterAt(p + vec2(cell, cell), wp.y);
    return s * 0.25;
}

/* rings where drops land on standing water: a slope to add to the flat
   normal (x, z) */
vec2 esRainRings(highp vec2 p, highp float t, float amt) {
    vec2 g = vec2(0.0);
    for (int L = 0; L < 3; ++L) {
        highp vec2 q = p * 3.0 + vec2(float(L) * 0.37, float(L) * 0.61);
        highp vec2 c = floor(q);
        vec2 f = vec2(q - c) - 0.5;
        uint h = esHash(uint(int(c.x) & 0xffff), uint(int(c.y) & 0xffff), uint(L) + 31u);
        if (float((h >> 26) & 63u) / 63.0 > amt) continue;
        float life = fract(float(t) * (0.9 + 0.1 * float(L)) + float(h & 1023u) / 1023.0);
        vec2 off = (vec2(float((h >> 10) & 255u), float((h >> 18) & 255u)) / 255.0 - 0.5) * 0.4;
        vec2 d = f - off;
        float dl = length(d);
        float r = life * 0.4;
        float x = (dl - r) * 30.0;
        float ring = sin(x * 3.0) * exp(-x * x) * (1.0 - life) * (1.0 - life);
        g += d / max(dl, 1e-3) * ring;
    }
    return g;
}

float esSnowMask(highp vec3 wp, float up, float cov) {
    float nz = esVNoise(fract(wp.xz / 24.0), 16, 21u) * 0.6 + esVNoise(fract(wp.xz / 4.0), 16, 22u) * 0.4;
    float e = up * 0.75 + nz * 0.25;
    float t = 1.0 - cov * 1.05;
    return smoothstep(t, t + 0.12, e) * smoothstep(0.08, 0.35, up) * min(cov * 3.0, 1.0);
}

void esWeatherApply(inout MaterialInputs material) {
    vec4 w0 = materialParams.wthr[0];
    vec4 w1 = materialParams.wthr[1];
    if (w0.x < 0.003 && w0.y < 0.003) return;
    highp vec3 wp = getUserWorldPosition();
    highp vec3 n = shading_normal;
    float open = 1.0 - esShelter(wp, n, 4);
    if (open < 0.01) return;
    float up = n.y;
    highp vec3 N = n;
    bool bent = false;

    /* wet: porous stuff darkens, everything gets glossy; on walls the
       water runs down in streaks */
    float wet = w0.x * open;
    float side = 1.0 - smoothstep(0.3, 0.7, abs(up));
    if (side > 0.0 && wet > 0.0) {
        highp vec2 hv = normalize(vec2(-n.z, n.x) + vec2(1e-5));
        highp float along = dot(wp.xz, hv);
        float st = esVNoise(fract(vec2(along / 3.0, (wp.y + float(w0.w) * 0.4 * w0.z) / 48.0)), 16, 23u);
        wet *= mix(1.0, 0.35 + 0.75 * smoothstep(0.3, 0.75, st), side);
    }
    if (up < -0.3) wet *= 0.3;   /* undersides stay mostly dry */
    float por = 1.0 - 0.7 * material.metallic;
    vec3 bc = material.baseColor.rgb;
    material.baseColor.rgb = mix(bc, pow(bc, vec3(1.45)) * 0.78, wet * por * 0.9);
    material.roughness = mix(material.roughness, min(material.roughness, 0.32), wet * 0.85);

    /* puddles: water standing in the low spots of upward faces */
    float pud = 0.0;
    if (w1.x > 0.003 && up > 0.85) {
        /* three sizes, the smaller turned, so no grid shows in the edges */
        highp vec2 rq = mat2(0.8, -0.6, 0.6, 0.8) * wp.xz;
        highp vec2 rq2 = mat2(0.28, 0.96, -0.96, 0.28) * wp.xz;
        float nz = esVNoise(fract(wp.xz / 48.0), 16, 24u) * 0.5
                 + esVNoise(fract(rq / 14.0), 16, 25u) * 0.32
                 + esVNoise(fract(rq2 / 5.0), 16, 30u) * 0.18;
        float t = 1.0 - min(w1.x, 1.4) * 0.42;
        pud = smoothstep(t, t + 0.03, nz) * smoothstep(0.88, 0.97, up) * open * smoothstep(0.1, 0.4, w0.x);
        if (pud > 0.0) {
            material.baseColor.rgb *= mix(1.0, 0.72, pud);
            material.roughness = mix(material.roughness, 0.03, pud);
            vec2 g = w0.z > 0.01 ? esRainRings(wp.xz, w0.w, w0.z) * 0.35 : vec2(0.0);
            N = normalize(mix(n, vec3(0.0, 1.0, 0.0), pud) + vec3(-g.x, 0.0, -g.y) * pud);
            bent = true;
        }
    }

    /* snow: settles on what faces up, in drifts, softens the shape under it */
    if (w0.y > 0.003) {
        float s = esSnowMask(wp, up, w0.y) * open;
        if (s > 0.0) {
            float fine = esVNoise(fract(wp.xz / 1.5), 16, 26u);
            material.baseColor.rgb = mix(material.baseColor.rgb, vec3(0.83, 0.86, 0.9) * (0.93 + 0.07 * fine), s);
            /* a few grains catch the sun */
            highp vec2 gq = floor(wp.xz * 60.0);
            uint gh = esHash(uint(int(gq.x) & 0xffff), uint(int(gq.y) & 0xffff), 27u);
            float glint = float((gh & 255u) < 3u);
            material.roughness = mix(material.roughness, mix(0.8, 0.12, glint), s);
            material.metallic = mix(material.metallic, 0.0, s);
            vec3 lump = vec3(esVNoise(fract(wp.xz / 6.0), 16, 28u) - 0.5, 0.0, esVNoise(fract(wp.zx / 6.0), 16, 29u) - 0.5) * 0.25;
            N = normalize(mix(N, normalize(vec3(0.0, 1.0, 0.0) + lump), s * 0.7));
            bent = true;
        }
    }
    if (bent) {
        shading_normal = N;
        shading_reflected = reflect(-shading_view, N);
        shading_NoV = clampNoV(dot(N, shading_view));
    }
}

/* grass, rocks and trees: wet darkens them, snow whitens what faces up */
vec3 esWeatherFlat(vec3 col, vec3 n) {
    vec4 w0 = materialParams.wthr[0];
    if (ES_WTHR && (w0.x >= 0.003 || w0.y >= 0.003)) {
        highp vec3 wp = getUserWorldPosition();
        float open = 1.0 - esShelter(wp, n, 1);
        col *= 1.0 - 0.3 * w0.x * open;
        if (w0.y > 0.003) col = mix(col, vec3(0.8, 0.83, 0.87), esSnowMask(wp, n.y, w0.y) * open);
    }
    return col;
}

/* lit materials with the custom shading: the sky's share goes on the base
   color here, the sun's in surfaceShading */
void esWaterApply(inout MaterialInputs material) {
    if (ES_POOLS) esWaterAt(getUserWorldPosition(), shading_normal);
    material.baseColor.rgb *= esWAmb;
    /* wet: darker, richer and glossier */
    vec3 bc = material.baseColor.rgb;
    material.baseColor.rgb = mix(bc, pow(bc, vec3(1.5)) * 0.85, esWWet);
    material.roughness = mix(material.roughness, min(material.roughness, 0.2), esWWet * 0.85);
    if (ES_WTHR) esWeatherApply(material);
}

/* the rest (grass, rocks, trees): one tint for all their light */
vec3 esWaterFlat(vec3 n) {
    if (ES_POOLS) esWaterAt(getUserWorldPosition(), n);
    return (mix(esWAmb, esWSun, 0.6) + vec3(esWBounce)) * (1.0 - 0.35 * esWWet);
}

)GLSL";

/* Contact shadows for the sun, in the lit materials. Filament's own
   screen-space contact shadows start the march on the surface itself, so a
   floor seen at a low angle finds itself in the depth pass and speckles.
   This march starts a little off the surface, compares depths in meters,
   and only counts a hit that is in front of the ray by more than a bias and
   less than a thickness. The result scales the sun's shadow visibility
   through Filament's custom surface shading hook; the rest is Filament's
   standard model (diffuse and GGX specular). materialParams.contact:
   x strength (0 off), y reach in meters, z steps, w fade-out distance. */
static const char* kContactShader = R"GLSL(
#ifndef ES_CONTACT
#define ES_CONTACT true
#endif
float distribution(float roughness, float NoH, const vec3 h);
float visibility(float roughness, float NoV, float NoL);
vec3 fresnel(const vec3 f0, float LoH);
float diffuse(float roughness, float NoV, float NoL, float LoH);

float esContactShadow() {
    vec4 cp = materialParams.contact;
    if (cp.x <= 0.0) return 1.0;
    highp vec3 wp = getWorldPosition();
    float camD = distance(wp, getWorldCameraPosition());
    float fade = 1.0 - smoothstep(cp.w * 0.6, cp.w, camD);
    if (fade <= 0.0) return 1.0;
    highp vec3 L = frameUniforms.lightDirection;
    highp vec3 n = shading_normal;
    float reach = cp.y;
    int steps = int(cp.z);
    highp mat4 cw = getClipFromWorldMatrix();
    highp mat4 vw = getViewFromWorldMatrix();
    highp mat4 pm = getViewFromClipMatrix();
    highp vec3 p0 = wp + n * (0.004 + camD * 0.0015) + L * (0.002 + camD * 0.001);
    float dither = interleavedGradientNoise(gl_FragCoord.xy);
    float occ = 0.0;
    for (int i = 0; i < 32; i++) {
        if (i >= steps) break;
        float t = (float(i) + dither) / float(steps);
        t *= t;
        highp vec3 p = p0 + L * (reach * t);
        highp vec4 c = cw * vec4(p, 1.0);
        if (c.w <= 0.0) break;
        highp vec2 uv = c.xy / c.w * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
#if defined(VARIANT_DEPTH)
        highp float zb = 1.0;   /* depth-only variants have no depth-pass sampler */
#else
        highp float zb = textureLod(sampler0_structure, uvToRenderTargetUV(uv), 0.0).r;
#endif
        if (zb >= 0.99999) return 1.0;
        if (zb <= 0.0) continue;
        highp float sz = -(zb * pm[2].z + pm[3].z) / max(zb * pm[2].w + pm[3].w, 1.0 / 16777216.0);
        highp float rz = -(vw * vec4(p, 1.0)).z;
        float diff = rz - sz;
        float bias = 0.01 + rz * 0.004;
        float thick = max(0.25, reach * 1.5) + rz * 0.01;
        if (diff > bias && diff < thick) { occ = 1.0 - t * 0.6; break; }
    }
    return 1.0 - occ * fade * min(cp.x, 1.0);
}

/* Filament lights the sun first, then lamps. Only that first call may be
   the sun: a lamp whose light happens to arrive from the sun's direction
   would otherwise pick up the sun's contact shadow. */
bool esFirstLight = true;

#ifndef ES_VERTEX
vec3 surfaceShading(const MaterialInputs materialInputs, const ShadingData sd, const LightData light) {
    bool first = esFirstLight;
    esFirstLight = false;
    vec3 h = normalize(shading_view + light.l);
    float NoV = shading_NoV;
    float NoL = saturate(light.NdotL);
    float NoH = saturate(dot(shading_normal, h));
    float LoH = saturate(dot(light.l, h));
    vec3 Fr = (distribution(sd.roughness, NoH, h) * visibility(sd.roughness, NoV, NoL)) * fresnel(sd.f0, LoH);
    vec3 Fd = sd.diffuseColor * diffuse(sd.roughness, NoV, NoL, LoH);
    float vis = light.visibility;
    bool sun = first && dot(light.l, frameUniforms.lightDirection) > 0.999;
    if (sun && vis > 0.0 && NoL > 0.0) {
        if (ES_CONTACT) vis *= esContactShadow();
        if (ES_CLOUDS) vis *= esCloudShadow();
    }
    vec3 c = (Fd + Fr) * light.colorIntensity.rgb * (light.colorIntensity.w * light.attenuation * NoL * vis);
    if (ES_POOLS && sun) {
        /* under water: the sun's light over the sky's, which the base color has */
        c *= esWSun / max(esWAmb, vec3(1e-3));
        if (esWBounce > 0.0)
            c += sd.diffuseColor * light.colorIntensity.rgb * (light.colorIntensity.w * esWBounce * esCloudShadow());
    }
    return c;
}
#else
/* Vertex lighting: see filament_vertex.inl. */
vec3 esVColor = vec3(0.0);
vec3 esVShine = vec3(0.0);
int esVUsed = 0;

vec3 surfaceShading(const MaterialInputs materialInputs, const ShadingData sd, const LightData light) {
    bool first = esFirstLight;
    esFirstLight = false;
    float vis = light.visibility;
    if (first && dot(light.l, frameUniforms.lightDirection) > 0.999) {
        vec3 I = light.colorIntensity.rgb * light.colorIntensity.w;
        if (vis > 0.0 && variable_vl0.w > 0.0) {
            if (ES_CONTACT) vis *= esContactShadow();
            if (ES_CLOUDS) vis *= esCloudShadow();
        }
        vec3 c = (esVColor * (variable_vl0.w * 0.31830989) + esVShine * variable_vl1.w) * I * vis;
        if (ES_POOLS) {
            c *= esWSun / max(esWAmb, vec3(1e-3));
            if (esWBounce > 0.0) c += esVColor * I * (esWBounce * esCloudShadow());
        }
        return c;
    }
    /* a lamp: it is in already, so take off what its shadow hides */
    if (vis >= 1.0) return vec3(0.0);
    highp vec3 at = (getUserWorldFromWorldMatrix() * vec4(light.worldPosition, 1.0)).xyz;
    int casting = int(materialParams.vtxInfo.y + 0.5);
    for (int i = 0; i < 6; ++i) {
        if (i >= casting) break;
        if ((esVUsed & (1 << i)) != 0) continue;
        highp vec3 gap = materialParams.vtxLamps[i * 3].xyz - at;
        if (dot(gap, gap) > 1e-4) continue;
        esVUsed |= 1 << i;
        float k = i < 4 ? variable_vl2[i] : variable_vl3[i - 4];
        return esVColor * materialParams.vtxLamps[i * 3 + 1].rgb * (k * (vis - 1.0));
    }
    return vec3(0.0);
}

/* The light from the corners, put in as glow; then nothing is left of the
   surface for Filament's sky light and reflections. Metal has no reflections
   here, so it keeps some color of its own. */
void esVertexApply(inout MaterialInputs material) {
    vec3 c = material.baseColor.rgb;
    esVColor = c * (1.0 - 0.5 * material.metallic);
    esVShine = mix(vec3(0.1), c, material.metallic) * (1.0 - 0.6 * material.roughness);
    vec3 lit = esVColor * variable_vl0.rgb + esVShine * variable_vl1.rgb;
#if defined(BLEND_MODE_TRANSPARENT)
    lit /= max(material.baseColor.a, 1e-2);
#endif
    material.emissive = vec4(material.emissive.rgb + lit, 0.0);
    material.baseColor.rgb = vec3(0.0);
    material.metallic = 0.0;
    material.specularFactor = 0.0;
}
#endif
)GLSL";

/* The pools kCloudShader's esWaterAt reads: last frame's water, nearest
   the camera first (water_collect). */
float4 g_water[20] = {};
float4 g_waterT{ 0, 0, 0, 0 };   /* x time (s), y count */

/* the weather on surfaces (fb_weather) and the rain-shelter map */
float4 g_wthr[4] = {};
Texture* g_rainOcc = nullptr;
int g_rainOccN = 0;
unsigned g_rainOccRev = 0xffffffffu;

/* For browsers Filament also shortens the names of a material's parameters, by
   plain search: one called "p" breaks "highp". Name them with a whole word. */

/* A browser on Windows compiles a shader for DirectX, and with everything above
   in it a lit one takes 14 seconds. So for browsers each of these parts can be
   left out: part_param declares it, and part_mi makes a material instance with
   just the parts the scene has now. Elsewhere all are always in. */
void part_param(filamat::MaterialBuilder& b, const char* define, const char* name) {
    if (!g_bakeDir) return;
    b.constant(name, filamat::MaterialBuilder::ConstantType::BOOL, true);
    b.shaderDefine(define, (std::string("materialConstants_") + name).c_str());
}

#ifndef __EMSCRIPTEN__
MaterialInstance* part_mi(Material* m, bool = false) { return m->createInstance(); }
#else
/* The same material with some of the parts. Until it has compiled, its
   forerunner is used. */
struct PartMat {
    Material* base = nullptr;
    Material* mat = nullptr;
    unsigned mask = 0;
};
std::vector<std::unique_ptr<PartMat>> g_parts;
std::map<Material*, std::string> g_matFile;   /* where build_package_keyed found each */
/* Programs. A browser is stuck while a shader compiles that is asked for only
   when it is drawn, so progs_frame looks through what is about to be drawn and
   has what is new compiled in the background. Which program a thing needs
   depends on its material, on itself and on the view: */
enum : unsigned { PROG_FOG = 1, PROG_SHADOW = 2, PROG_SOFT = 4, PROG_SUN = 8, PROG_SUNS = 16, PROG_SKIN = 32, PROG_RECEIVE = 64 };
struct Prog { const Material* mat; unsigned bits; };
bool operator<(const Prog& a, const Prog& b) { return a.mat != b.mat ? a.mat < b.mat : a.bits < b.bits; }
std::map<Prog, int> g_progs;             /* 0 not asked for, 1 compiling, 2 ready */
std::set<Prog> g_progAsk;                /* to compile */
std::vector<Prog> g_progSoon;            /* not in this frame, but wanted */
std::unordered_set<uint32_t> g_progSkin; /* this frame's skinned things */
std::vector<std::pair<utils::Entity, uint8_t>> g_progHid;   /* left out of this frame, and their layers */
unsigned g_progView = PROG_SHADOW | PROG_SUN;   /* of the last whole frame */
int g_progSuns = 0;                      /* this frame's */
bool g_progCast = false;                 /* one of them casts shadows */
int g_progDry = 0;                       /* frames looked at since the last whole one */
bool g_progShown = false;                /* there was a whole one */
int g_partBusy = 0;            /* how many are compiling */
bool g_partMissing = false;    /* this frame cannot be drawn yet */
std::chrono::steady_clock::time_point g_partSince;

MaterialInstance* prog_speck();                /* any plain material */
unsigned parts_now(Material* m);              /* filament_sky.inl, after all the features */
void part_fill(Material* m);

Material* part_build(Material* base, unsigned mask) {
    std::ifstream in(g_matFile[base], std::ios::binary);
    std::string data((std::istreambuf_iterator<char>(in)), {});
    Material::Builder b;
    b.package(data.data(), data.size());
    if (base->hasParameter("giCount")) b.constant("bounce", (mask & 1) != 0);
    if (base->hasParameter("contact")) b.constant("contactOn", (mask & 2) != 0);
    if (base->hasParameter("waterT")) {
        b.constant("clouds", (mask & 4) != 0);
        b.constant("pools", (mask & 8) != 0);
        b.constant("weather", (mask & 16) != 0);
    }
    return b.build(*A->engine);
}

bool prog_ready(const Material* m, bool skinned) {
    const unsigned bits = g_progView | (skinned ? PROG_SKIN : 0);
    auto a = g_progs.find({ m, bits | PROG_RECEIVE }), b = g_progs.find({ m, bits });
    const int ra = a == g_progs.end() ? 0 : a->second, rb = b == g_progs.end() ? 0 : b->second;
    return (ra == 2 || rb == 2) && ra != 1 && rb != 1;
}

MaterialInstance* part_mi(Material* base, bool skinned = false) {
    const unsigned mask = parts_now(base);
    PartMat *want = nullptr, *other = nullptr;
    for (auto& p : g_parts) {
        if (p->base != base) continue;
        if (p->mask == mask) want = p.get();
        else if (prog_ready(p->mat, skinned)) other = p.get();   /* the newest */
    }
    if (!want) {
        Material* m = part_build(base, mask);
        if (!m) return base->createInstance();
        g_parts.push_back(std::make_unique<PartMat>());
        want = g_parts.back().get();
        want->base = base;
        want->mat = m;
        want->mask = mask;
        part_fill(m);
    }
    if (other && !prog_ready(want->mat, skinned)) {
        g_progSoon.push_back({ want->mat, (skinned ? PROG_SKIN : 0u) | PROG_RECEIVE });
        return other->mat->createInstance();
    }
    return want->mat->createInstance();
}

unsigned prog_view_bits(const View* v) {
    const FogOptions f = v->getFogOptions();
    unsigned b = (f.enabled && f.density > 0.f ? PROG_FOG : 0u) | (g_progSuns > 0 ? PROG_SUN : 0u) | (g_progSuns > 1 ? PROG_SUNS : 0u);
    if (v->isShadowingEnabled()) b |= PROG_SHADOW | (v->getShadowType() != ShadowType::PCF ? PROG_SOFT : 0u);
    return b;
}

/* Everything of a scene that a view shows. Gives how many things there are;
   those with a program missing go into wait, and the program into g_progAsk. */
int progs_scan(const Scene* scene, uint8_t layers, unsigned view, std::vector<utils::Entity>& wait) {
    auto& rm = A->engine->getRenderableManager();
    int total = 0;
    Prog last{ nullptr, 0 };
    int lastState = 0;
    auto state = [&](Prog p) {
        if (p.mat == last.mat && p.bits == last.bits) return lastState;
        last = p;
        lastState = g_progs[p];
        if (lastState == 0) g_progAsk.insert(p);
        return lastState;
    };
    scene->forEach([&](utils::Entity e) {
        auto in = rm.getInstance(e);
        if (!in || !(rm.getLayerMask(in) & layers)) return;
        ++total;
        const unsigned bits = view | (g_progSkin.count(e.getId()) ? PROG_SKIN : 0u) |
                              ((view & PROG_SHADOW) && rm.isShadowReceiver(in) ? PROG_RECEIVE : 0u);
        bool all = true;
        for (size_t i = 0, n = rm.getPrimitiveCount(in); i < n; ++i)
            if (MaterialInstance* mi = rm.getMaterialInstanceAt(in, i)) all &= state({ mi->getMaterial(), bits }) == 2;
        if (!all) wait.push_back(e);
    });
    return total;
}

/* Lights nothing (only channel 7), but counts as a lamp, and as one with a
   shadow: Filament looks for shadows in sight, which nothing in an empty view
   has, yet takes those of a spot light as given. */
utils::Entity prog_lamp(float3 at, bool cast) {
    utils::Entity e = utils::EntityManager::get().create();
    LightManager::ShadowOptions so;
    so.mapSize = 16;
    LightManager::Builder(cast ? LightManager::Type::SPOT : LightManager::Type::POINT)   /* a cone can be out of sight */
        .intensity(1e-4f).position(at).direction({ 0, 1, 0 }).falloff(1e4f).spotLightCone(0.01f, 0.02f)
        .castShadows(cast).shadowOptions(so).lightChannel(0, false).lightChannel(7, true)
        .build(*A->engine, e);
    return e;
}

/* Filament says a program is ready when the browser has begun to link it, and
   using one before its end means waiting for it. So the browser is asked: this
   gives the first number of a program that is still in the works. */
EM_JS(int, web_linking, (void), {
    const ext = GLctx.getExtension('KHR_parallel_shader_compile');
    if (!ext) return 0x7fffffff;
    for (let i = Module.esLinked || 1; i < GL.programs.length; i++) {
        const p = GL.programs[i];
        if (p && !GLctx.getProgramParameter(p, ext.COMPLETION_STATUS_KHR)) return Module.esLinked = i;
        Module.esLinked = i + 1;
    }
    return 0x7fffffff;
});
EM_JS(int, web_programs, (void), { return GL.programs.length; });
std::vector<std::pair<Prog, int>> g_progLinking;   /* and how many programs there were */

void progs_poll() {
    if (g_progLinking.empty()) return;
    const int open = web_linking();
    std::erase_if(g_progLinking, [&](const auto& l) {
        if (l.second > open) return false;
        g_progs[l.first] = 2;
        --g_partBusy;
        return true;
    });
}

/* Has what was asked for compiled. Filament reads from a view which version
   that is, and part of it only from what the view showed last: so a tiny one
   without things in it, but with the same kinds of light, is drawn first. */
void progs_compile() {
    auto& lm = utils::EntityManager::get();
    while (!g_progAsk.empty()) {
        const unsigned view = g_progAsk.begin()->bits & ~(PROG_SKIN | PROG_RECEIVE);
        Engine& en = *A->engine;
        Scene* scene = en.createScene();
        utils::Entity camEnt = lm.create();
        Camera* cam = en.createCamera(camEnt);
        cam->setProjection(60.0, 1.0, 0.1, 100.0);
        utils::Entity lights[3];
        for (int i = 0; i < 3; ++i) {
            if ((i == 0 && !(view & PROG_SUN)) || (i == 1 && !(view & PROG_SUNS))) continue;
            if (i == 2) lights[i] = prog_lamp({ 0, 0, 0 }, (view & PROG_SHADOW) != 0);
            else {
                lights[i] = lm.create();
                LightManager::Builder(LightManager::Type::DIRECTIONAL).intensity(1.f).direction({ 0, -1, 0 }).build(en, lights[i]);
            }
            scene->addEntity(lights[i]);
        }
        Texture* tex = Texture::Builder().width(16).height(16).levels(1).format(Texture::InternalFormat::RGBA8)
            .usage(Texture::Usage::COLOR_ATTACHMENT | Texture::Usage::SAMPLEABLE).build(en);
        RenderTarget* rt = RenderTarget::Builder().texture(RenderTarget::AttachmentPoint::COLOR0, tex).build(en);
        View* v = en.createView();
        v->setScene(scene);
        v->setCamera(cam);
        v->setViewport({ 0, 0, 16, 16 });
        v->setRenderTarget(rt);
        v->setPostProcessingEnabled(true);
        v->setShadowingEnabled((view & PROG_SHADOW) != 0);
        v->setShadowType(view & PROG_SOFT ? ShadowType::PCSS : ShadowType::PCF);
        FogOptions fog;
        fog.enabled = (view & PROG_FOG) != 0;
        v->setFogOptions(fog);
        A->renderer->renderStandaloneView(v);
        for (auto it = g_progAsk.begin(); it != g_progAsk.end();) {
            const Prog p = *it;
            if ((p.bits & ~(PROG_SKIN | PROG_RECEIVE)) != view) { ++it; continue; }
            it = g_progAsk.erase(it);
            g_progs[p] = 1;
            ++g_partBusy;
            auto is = [&](unsigned bit) { return p.bits & bit ? Engine::FeatureState::ENABLED : Engine::FeatureState::DISABLED; };
            en.compile(backend::CompilerPriorityQueue::HIGH, const_cast<Material*>(p.mat), v, is(PROG_RECEIVE), is(PROG_SKIN), nullptr,
                       [p](Material*) { g_progLinking.push_back({ p, web_programs() }); });
        }
        en.destroy(v);
        en.destroy(rt);
        en.destroy(tex);
        en.destroy(scene);
        for (utils::Entity e : lights) if (e) { en.destroy(e); lm.destroy(e); }
        en.destroyCameraComponent(camEnt);
        lm.destroy(camEnt);
    }
}

/* Before a part of the window is drawn. False: too much of it is not there
   yet, so the picture that is up stays. Otherwise what is missing is left out
   for the moment (progs_after puts it back). */
bool progs_frame(bool first) {
    progs_poll();
    const unsigned view = prog_view_bits(A->view);
    std::vector<utils::Entity> wait;
    const int total = progs_scan(A->scene, 0x2F, view, wait);
    for (Prog p : g_progSoon) {
        p.bits |= view;
        if (!(view & PROG_SHADOW)) p.bits &= ~PROG_RECEIVE;
        if (g_progs[p] == 0) g_progAsk.insert(p);
    }
    g_progSoon.clear();
    for (auto& s : A->mslot) {   /* water shows things without their shadows: other programs */
        if (!s.used || !s.view) continue;
        const unsigned like = prog_view_bits(s.view);
        std::vector<utils::Entity> w;
        if (like != view) progs_scan(A->scene, 0x1, like, w);
        if (w.empty()) continue;
        if (g_progShown) s.skip = true;
        else wait.insert(wait.end(), w.begin(), w.end());
    }
    const bool hold = first && !wait.empty() && (!g_progShown || view != g_progView || (int)wait.size() * 4 > total);
    if (hold && g_progDry++ < 3) {
        /* what a frame shows (clouds, water, trees) is known to the next one
           only: compile when that has settled */
        g_progAsk.clear();
        g_partMissing = true;
        return false;
    }
    progs_compile();
    if (hold) { g_partMissing = true; return false; }
    auto& rm = A->engine->getRenderableManager();
    for (utils::Entity e : wait) {
        auto in = rm.getInstance(e);
        g_progHid.push_back({ e, rm.getLayerMask(in) });
        rm.setLayerMask(in, 0xFF, 0);
    }
    g_progView = view;
    g_progShown = true;
    g_progDry = 0;
    return true;
}

void progs_after() {
    auto& rm = A->engine->getRenderableManager();
    for (auto& h : g_progHid) rm.setLayerMask(rm.getInstance(h.first), 0xFF, h.second);
    g_progHid.clear();
}

/* Shaders come with and without lamps, and with and without shadows. The first
   lamp or shadow in sight would mean compiling everything again, so every view
   has both from the start, if shadows are on. */
void progs_lamp() {
    const bool on = A->view->isShadowingEnabled();
    for (int cast = 0; cast < (on && !g_progCast ? 2 : 1); ++cast) {
        utils::Entity e = prog_lamp((float3)A->eye, cast != 0);
        A->scene->addEntity(e);
        if (A->giActive && A->giScene) A->giScene->addEntity(e);
        A->ents.push_back(e);
    }
    if (!on || !g_progCast || !A->unit[1].vb) return;
    /* the sun's are only in sight with something that casts them: a speck */
    auto& em = utils::EntityManager::get();
    utils::Entity s = em.create();
    const float3 at = (float3)A->camera->getPosition() + (float3)A->camera->getForwardVector() * std::max(A->camNear * 12.f, 0.75f);
    A->engine->getTransformManager().create(s, {}, mat4f::translation(at) * mat4f::scaling(float3{ 1e-5f, 1e-5f, 1e-5f }));
    MaterialInstance* mi = prog_speck();
    RenderableManager::Builder(1)
        .boundingBox({ { 0, 0, 0 }, { 1e3f, 1e3f, 1e3f } })
        .material(0, mi)
        .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, A->unit[1].vb, A->unit[1].ib, 0, A->unit[1].count)
        .culling(false).castShadows(true).receiveShadows(true)
        .build(*A->engine, s);
    A->scene->addEntity(s);
    A->ents.push_back(s);
    A->mats.push_back(mi);
}

void parts_free() {
    for (auto& p : g_parts) A->engine->destroy(p->mat);
    g_parts.clear();
    g_matFile.clear();
    g_progs.clear();
    g_progAsk.clear();
    g_progSoon.clear();
    g_progHid.clear();
    g_progLinking.clear();
    g_progShown = false;
    g_partBusy = 0;
}
#endif

void cloud_parts(filamat::MaterialBuilder& b) {   /* every material with kCloudShader */
    part_param(b, "ES_POOLS", "pools");
    part_param(b, "ES_WTHR", "weather");
    part_param(b, "ES_CLOUDS", "clouds");
}

void water_params(filamat::MaterialBuilder& b) {
    cloud_parts(b);
    b.parameter("water", 20, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH);
    b.parameter("waterT", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH);
    b.parameter("wthr", 4, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH);
    b.parameter("rainOcc", backend::SamplerType::SAMPLER_2D);
}

void water_bind(MaterialInstance* mi) {
    mi->setParameter("water", g_water, 20);
    mi->setParameter("waterT", g_waterT);
    mi->setParameter("wthr", g_wthr, 4);
    if (mi->getMaterial()->hasParameter("rainOcc"))
        mi->setParameter("rainOcc", g_rainOcc ? g_rainOcc : A->black, A->sampEdge);
}

/* Compiled materials are kept on disk (%LOCALAPPDATA%\Eyescire\shader-cache, or
   ~/.cache/eyescire/shader-cache on Linux).
   Compiling them from source took about a second each time the first 3D
   scene opened. A package is found again by its key (what the call site
   puts in it, e.g. the name and options) together with this bridge build
   (its file size and time), so a rebuilt bridge compiles afresh. */
static uint64_t pkg_fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = (const unsigned char*)data;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 0x100000001B3ull; }
    return h;
}

namespace stdfs = std::filesystem;

static const stdfs::path& pkg_cache_dir() {
    static stdfs::path dir;
#ifdef __EMSCRIPTEN__
    dir = "/shaders";
    return dir;
#endif
    if (g_bakeDir) { dir = g_bakeDir; return dir; }
    static bool done = false;
    if (done) return dir;
    done = true;
#ifdef _WIN32
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return dir;
    stdfs::path d = stdfs::path(buf) / L"Eyescire";
#else
    const char* cache = std::getenv("XDG_CACHE_HOME");
    const char* home = std::getenv("HOME");
    if ((!cache || !*cache) && (!home || !*home)) return dir;
    stdfs::path d = (cache && *cache ? stdfs::path(cache) : stdfs::path(home) / ".cache") / "eyescire";
#endif
    d /= "shader-cache";
    std::error_code ec;
    stdfs::create_directories(d, ec);
    if (stdfs::is_directory(d, ec)) dir = d;
    return dir;
}

static uint64_t pkg_build_id() {
#ifdef __EMSCRIPTEN__
    return 0xCBF29CE484222325ull;   /* fb_bake made the shaders for this very program */
#endif
    if (g_bakeDir) return 0xCBF29CE484222325ull;
    static uint64_t id = 0;
    if (id) return id;
    id = 0xCBF29CE484222325ull;
    stdfs::path self;
#ifdef _WIN32
    HMODULE mod = nullptr;
    wchar_t path[MAX_PATH];
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)(void*)&pkg_build_id, &mod) && GetModuleFileNameW(mod, path, MAX_PATH))
        self = path;
#elif !defined(__EMSCRIPTEN__)
    Dl_info info{};
    if (dladdr((void*)&pkg_build_id, &info) && info.dli_fname) self = info.dli_fname;
#endif
    std::error_code ec;
    const auto when = stdfs::last_write_time(self, ec).time_since_epoch().count();
    const uint64_t size = ec ? 0 : (uint64_t)stdfs::file_size(self, ec);
    if (!ec) {
        id = pkg_fnv(id, &when, sizeof(when));
        id = pkg_fnv(id, &size, sizeof(size));
    }
    return id;
}

/* Unoptimized GLSL numbers its uniform blocks per shader stage, so a vertex
   shader for bones and its fragment shader give MaterialParams two different
   numbers and the driver refuses to link them. Filament sets the numbers
   itself after linking, so take them out of the text (same length). */
static void pkg_unnumber_blocks(char* p, size_t n) {
    static const char kIn[] = "layout(binding = ";
    const size_t len = sizeof(kIn) - 1;
    for (size_t i = 0; i + len + 8 < n; ++i) {
        if (p[i] != 'l' || std::memcmp(p + i, kIn, len) != 0) continue;
        size_t at = i + len;
        while (at < n && p[at] >= '0' && p[at] <= '9') ++at;
        if (at + 8 >= n || std::memcmp(p + at, ", std140", 8) != 0) continue;
        std::memset(p + i + 7, ' ', at + 1 - (i + 7));
        i = at;
    }
}

/* Filament writes its larger shaders for OpenGL 4.5, but they hold for 4.3,
   which is all that some older cards have (same length again). */
static void pkg_lower_version(char* p, size_t n) {
    static const char k45[] = "#version 450", k43[] = "#version 430";
    const size_t len = sizeof(k45) - 1;
    for (size_t i = 0; i + len <= n; ++i)
        if (p[i] == '#' && std::memcmp(p + i, k45, len) == 0) std::memcpy(p + i, k43, len);
}

static int g_baked = 0;

Material* build_package_keyed(filamat::MaterialBuilder& b, const std::string& wanted) {
    const bool older = g_glVersion < 450;
    const std::string key = older ? wanted + "|430" : wanted;
    stdfs::path file;
    const stdfs::path& dir = pkg_cache_dir();
    if (!dir.empty()) {
        char name[40];
        std::snprintf(name, sizeof(name), "%016llx.filamat",
                      (unsigned long long)pkg_fnv(pkg_build_id(), key.data(), key.size()));
        file = dir / name;
        std::ifstream in(file, std::ios::binary | std::ios::ate);
        const std::streamoff size = in ? (std::streamoff)in.tellg() : 0;
        if (size > 0 && size < (64ll << 20)) {
            std::vector<char> data((size_t)size);
            in.seekg(0);
            if (in.read(data.data(), size)) {
                Material* m = Material::Builder().package(data.data(), data.size()).build(*A->engine);
#ifdef __EMSCRIPTEN__
                if (m) g_matFile[m] = file.string();
#endif
                if (m) return m;
            }
        }
    }
#ifdef ES_NO_FILAMAT
    std::fprintf(stderr, "[3d] no shaders for %s\n", wanted.c_str());
    return nullptr;
#else
    if (g_buildNote) g_buildNote();
    filamat::Package pkg = b.build(A->engine->getJobSystem());
    if (!pkg.isValid() || pkg.getSize() == 0) return nullptr;
    pkg_unnumber_blocks((char*)pkg.getData(), pkg.getSize());
    if (older) pkg_lower_version((char*)pkg.getData(), pkg.getSize());
    if (!file.empty()) {
        /* written beside, then moved in place, so a half-written file is never read */
        stdfs::path tmp = file;
        tmp += ".tmp";
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write((const char*)pkg.getData(), (std::streamsize)pkg.getSize());
        out.close();
        std::error_code ec;
        if (out) stdfs::rename(tmp, file, ec);
        if (!out || ec) stdfs::remove(tmp, ec);
        else if (g_bakeDir) ++g_baked;
    }
    if (g_bakeDir) return nullptr;   /* only the file was wanted */
    return Material::Builder().package(pkg.getData(), pkg.getSize()).build(*A->engine);
#endif
}

static std::string pkg_key_hash(const char* s) {
    if (!s) return "-";
    uint64_t h = pkg_fnv(0xCBF29CE484222325ull, s, std::strlen(s));
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)h);
    return buf;
}

void vtx_params(filamat::MaterialBuilder& b);   /* filament_vertex.inl */
Material* vtx_mat(bool textured, bool fade);
void vtx_add(MaterialInstance* mi);

Material* make_mat(const char* name, Shading shading, BlendingMode blend,
                   bool depthWrite, bool depthCull, VertexDomain domain,
                   bool uv, bool sampler, const char* code,
                   const char* vcode = nullptr, bool objVary = false,
                   backend::CullingMode cull = backend::CullingMode::NONE, bool grain = false, bool corners = false) {
    filamat::MaterialBuilder b;
    if (corners) {   /* vertex lighting */
        b.variable(filamat::MaterialBuilder::Variable::CUSTOM0, "vl0");
        b.variable(filamat::MaterialBuilder::Variable::CUSTOM1, "vl1");
        b.variable(filamat::MaterialBuilder::Variable::CUSTOM2, "vl2");
        b.variable(filamat::MaterialBuilder::Variable::CUSTOM3, "vl3");
        vtx_params(b);
    }
    if (grain) b.parameter("grain", filamat::MaterialBuilder::UniformType::FLOAT2);
    b.name(name)
        .shading(shading)
        .blending(blend)
        .culling(cull)
        .doubleSided(cull == backend::CullingMode::NONE)
        .depthWrite(depthWrite)
        .depthCulling(depthCull)
        .vertexDomain(domain)
        .platform(kMatPlatform)
        .shadowFarAttenuation(true)   /* shadows fade out before the shadow distance */
        .targetApi(filamat::MaterialBuilder::TargetApi::OPENGL)
        .optimization(kMatOptimize)
        .material(code);
    if (objVary) {
        b.variable(filamat::MaterialBuilder::Variable::CUSTOM0, "objPos");
        b.variable(filamat::MaterialBuilder::Variable::CUSTOM1, "nMat0");
        b.variable(filamat::MaterialBuilder::Variable::CUSTOM2, "nMat1");
        b.variable(filamat::MaterialBuilder::Variable::CUSTOM3, "nMat2");
    }
    if (vcode) b.materialVertex(vcode);
    /* Lit surfaces take screen-space reflections when the view has them on,
       and fall back to the sky or probe where a ray misses. */
    if (shading == Shading::LIT && !corners) b.reflectionMode(filamat::MaterialBuilder::ReflectionMode::SCREEN_SPACE);
    /* Bounce light: the probe grids, and sky light that indoor openness can
       dim (ambient occlusion also dims the sky's reflections). */
    if (shading == Shading::LIT) {
        part_param(b, "ES_GI", "bounce");
        b.parameter("gi", backend::SamplerType::SAMPLER_3D);
        b.parameter("giVol", 80, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH);
        b.parameter("giCount", backend::UniformType::FLOAT);
        b.specularAmbientOcclusion(filamat::MaterialBuilder::SpecularAmbientOcclusion::SIMPLE);
    }
    if (shading == Shading::LIT && std::strstr(code, "esContactShadow")) {
        b.customSurfaceShading(true);
        part_param(b, "ES_CONTACT", "contactOn");
        b.parameter("contact", backend::UniformType::FLOAT4);
        b.parameter("cloudA", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH);
        b.parameter("cloudB", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH);
        if (!std::strstr(code, "#define ES_CLOUD_MATH")) {
            b.parameter("cloudN", backend::SamplerType::SAMPLER_2D);
            /* picture materials fill all 16 texture units of level 1 */
            if (sampler) b.featureLevel(backend::FeatureLevel::FEATURE_LEVEL_3);
        }
        water_params(b);
    }
    if (uv) b.require(VertexAttribute::UV0);
    if (std::strstr(code, "getColor()")) b.require(VertexAttribute::COLOR);
    /* Custom material.normal needs a tangent frame or bumps look painted-on. */
    if (uv && shading == Shading::LIT && sampler)
        b.require(VertexAttribute::TANGENTS);
    if (sampler && shading != Shading::LIT)
        b.parameter("image", backend::SamplerType::SAMPLER_2D);
    if (shading == Shading::LIT && !sampler) {
        b.parameter("baseColor", backend::UniformType::FLOAT4);
        b.parameter("roughness", backend::UniformType::FLOAT);
        b.parameter("metallic", backend::UniformType::FLOAT);
        b.parameter("reflectance", backend::UniformType::FLOAT);
        b.parameter("emissive", backend::UniformType::FLOAT4);
    } else if (shading == Shading::LIT && sampler) {
        b.parameter("albedo", backend::SamplerType::SAMPLER_2D);
        b.parameter("normalMap", backend::SamplerType::SAMPLER_2D);
        b.parameter("roughMetalMap", backend::SamplerType::SAMPLER_2D);
        b.parameter("baseColor", backend::UniformType::FLOAT4);
        b.parameter("roughness", backend::UniformType::FLOAT);
        b.parameter("metallic", backend::UniformType::FLOAT);
        b.parameter("bumpScale", backend::UniformType::FLOAT);
        b.parameter("tile", backend::UniformType::FLOAT);
        b.parameter("emissive", backend::UniformType::FLOAT4);
        b.parameter("emissiveMap", backend::SamplerType::SAMPLER_2D);
        /* height (parallax depth and self-shadow) and ambient occlusion;
           pom = (depth in tiles, self-shadow 0..1, AO on, 0) */
        b.parameter("heightMap", backend::SamplerType::SAMPLER_2D);
        b.parameter("aoMap", backend::SamplerType::SAMPLER_2D);
        b.parameter("pom", backend::UniformType::FLOAT4);
    } else if (!sampler) {
        b.parameter("color", backend::UniformType::FLOAT4);
    } else if (std::strcmp(name, "EyescireSprite") == 0 || std::strcmp(name, "EyescireMirror") == 0) {
        b.parameter("color", backend::UniformType::FLOAT4);
        /* sprites: x how far toward adding light (rain), y brightness */
        if (std::strcmp(name, "EyescireSprite") == 0) b.parameter("spriteMode", backend::UniformType::FLOAT2);
    } else if (std::strcmp(name, "EyescireSpriteBatch") == 0) {
        b.parameter("spriteMode", backend::UniformType::FLOAT2);
    }
    char opts[160];
    std::snprintf(opts, sizeof(opts), "|%d|%d|%d|%d|%d|%d|%d|%d|%d|", (int)shading, (int)blend, depthWrite ? 1 : 0,
                  depthCull ? 1 : 0, (int)domain, uv ? 1 : 0, sampler ? 1 : 0, objVary ? 1 : 0, (int)cull);
    return build_package_keyed(b, std::string("mat|") + name + opts + pkg_key_hash(code) + "|" + pkg_key_hash(vcode));
}

#include "filament_water.inl"

/* Water: unlit, shaded by hand. The vertex stage lifts the grid into a few
   long swells; the fragment stage adds fine ripples that drift with the
   flow. Under the surface it shows the scene behind it (Filament's
   screen-space refraction copy), bent by the ripples, and fades that to
   the deep color by how far the eye looks through water (the depth pass
   gives what lies below). Over that go the live reflection (bent too) and
   a sun glint by a Fresnel term. The material is blended so the depth pass
   leaves it out, but refraction puts it in its own pass after the opaque
   scene, and it writes depth for what is drawn after it. */
Material* make_water_mat() {
    /* Shared by both stages: height (x) and slope (yz) of the swells at p,
       in world units along the surface's own axes. */
    static const char* swell =
        "vec3 eyescireSwell(vec2 p, float t) {"
        "  vec3 r = vec3(0.0);"
        "  float base = atan(materialParams.flow.y, materialParams.flow.x);"
        "  for (int i = 0; i < 4; ++i) {"
        "    float fi = float(i);"
        "    float ang = base + (fi - 1.5) * 0.55;"
        "    vec2 d = vec2(cos(ang), sin(ang));"
        "    float L = 14.0 / (1.0 + fi * 0.65);"
        /* Waves shorter than a few grid cells would only flicker. */
        "    float keep = smoothstep(3.0, 6.0, L / max(materialParams.wave.w, 1e-3));"
        "    float k = 6.2831853 / L;"
        "    float w = sqrt(9.8 * k) * materialParams.wave.y;"
        "    float a = materialParams.wave.x * keep / (1.0 + fi * 0.6);"
        "    float ph = k * dot(d, p) - w * t + fi * 1.7;"
        "    r.x += a * sin(ph);"
        "    r.yz += a * k * cos(ph) * d;"
        "  }"
        "  return r;"
        "}"
        /* Ocean: how deep it is under p (m) and how far behind the open sea
           the swell runs there (m), from the engine's depth map */
        "vec2 esShoreAt(vec2 p) {"
        "  vec2 uv = p / materialParams.halfSize * 0.5 + 0.5;"
        "  vec2 s = textureLod(materialParams_ocShore, uv, 0.0).rg;"
        "  return vec2(s.x * s.x * 64.0, s.y * 4.0 * materialParams.ocean.y);"
        "}"
        /* The engine's wave trains (water_waves.inl runs the same sums):
           sideways shift (xy) and height (z) at p; sl gets the slope (xy)
           and how much the surface bunches into a crest (z). Waves shorter
           than a few cells (or pixels) fade, and each calms where the water
           is shallow for its length. */
        "float esFoldMax = 0.0;"
        "float esFoldBig = 0.0;"
        "vec3 esOcean(vec2 p, float t, float cell, vec2 sh, out vec3 sl) {"
        "  vec3 r = vec3(0.0); sl = vec3(0.0); esFoldMax = 0.0; esFoldBig = 0.0;"
        "  float lagPh = 6.2831853 * sh.y / max(materialParams.ocean.y, 1e-3);"
        "  for (int i = 0; i < 10; ++i) {"
        "    highp vec4 A = materialParams.ocWaves[i * 2];"
        "    highp vec4 B = materialParams.ocWaves[i * 2 + 1];"
        "    float keep = smoothstep(2.5, 5.0, B.z / max(cell, 1e-4)) * smoothstep(0.0, 0.3, sh.x / B.z);"
        "    float a = B.x * keep;"
        "    highp float ph = A.z * dot(A.xy, p) - A.w * t + float(i) * 1.7 + lagPh;"
        "    float c = cos(ph), s = sin(ph);"
        "    r.xy += B.y * a * c * A.xy;"
        "    r.z += a * s;"
        "    sl.xy += A.xy * (A.z * a * c);"
        "    sl.z += B.y * A.z * a * s;"
        "    esFoldMax += B.y * A.z * a;"
        "    esFoldBig += B.y * A.z * a * smoothstep(0.2, 0.45, B.z / materialParams.ocean.y);"
        "  }"
        "  return r;"
        "}";
    std::string vcode = std::string(swell) +
        "void materialVertex(inout MaterialVertexInputs material) {"
        /* Ocean: the mesh is rings round the point under the eye, fine near
           it and coarse far off (x: 0..1 out to the far corner, y: angle),
           clipped to the surface. */
        "  if (materialParams.ocean.x > 0.5) {"
        "    vec2 sp = getPosition().xy;"
        "    float r = materialParams.ocean.z * (exp(sp.x * materialParams.ocean.w) - 1.0);"
        "    float th = sp.y * 6.2831853;"
        "    vec2 hs = materialParams.halfSize;"
        "    vec2 p = clamp(materialParams.ocCam.xy + r * vec2(cos(th), sin(th)), -hs, hs);"
        "    float cell = max(max((r + materialParams.ocean.z) * materialParams.ocean.w / 160.0, r * 6.2831853 / 96.0), 0.01);"
        "    vec3 sl;"
        "    vec3 o = esOcean(p, materialParams.time, cell, esShoreAt(p), sl);"
        "    vec2 q = clamp(p + o.xy, -hs, hs);"
        "    material.worldPosition = getWorldFromModelMatrix() * vec4(q / hs, o.z / materialParams.ocCam.z, 1.0);"
        "    material.wavePos = vec4(p, o.z, sl.z);"
        "    return;"
        "  }"
        "  vec2 p = getPosition().xy * materialParams.halfSize;"
        "  vec3 s = eyescireSwell(p, materialParams.time);"
        "  material.worldPosition.xyz += materialParams.axisN * s.x;"
        "  material.wavePos = vec4(p, s.x, 0.0);"
        "}";
    /* view depth (m) of the opaque scene at a viewport point; far when it
       is sky or the depth pass is missing */
    /* (depth-only and reflection variants have neither buffer) */
    static const char* sceneZ =
        "\n#if defined(VARIANT_DEPTH) || defined(VARIANT_HAS_SSR)\n"
        "float esSceneZ(vec2 uv) { return 1e6; }"
        "vec3 esSeen(vec2 uv) { return vec3(0.0); }"
        "vec2 esPx() { return vec2(1e-3); }"
        "\n#else\n"
        "float esSceneZ(vec2 uv) {"
        "  highp float zb = textureLod(sampler0_structure, uvToRenderTargetUV(uv), 0.0).r;"
        "  if (zb >= 0.99999 || zb <= 0.0) return 1e6;"
        "  highp mat4 pm = getViewFromClipMatrix();"
        "  return -(zb * pm[2].z + pm[3].z) / max(zb * pm[2].w + pm[3].w, 1.0 / 16777216.0);"
        "}"
        "vec3 esSeen(vec2 uv) { return textureLod(sampler0_ssr, vec3(uvToRenderTargetUV(uv), 0.0), 0.0).rgb; }"
        "vec2 esPx() { return 1.0 / vec2(textureSize(sampler0_structure, 0).xy); }"
        "\n#endif\n"
        /* where this pixel is in those pictures: Filament pads them to whole
           blocks, which getNormalizedViewportCoord leaves out */
        "highp vec2 esUV() { return gl_FragCoord.xy * frameUniforms.resolution.zw; }";
    /* foam: drifting value noise, in meters on the surface */
    static const char* foamGlsl =
        "float esFH(vec2 p) { p = fract(p * vec2(0.1031, 0.1030)); p += dot(p, p.yx + 33.33); return fract((p.x + p.y) * p.x); }"
        "float esFN(vec2 p) {"
        "  vec2 i = floor(p); vec2 f = fract(p); f = f * f * (3.0 - 2.0 * f);"
        "  return mix(mix(esFH(i), esFH(i + vec2(1.0, 0.0)), f.x), mix(esFH(i + vec2(0.0, 1.0)), esFH(i + vec2(1.0, 1.0)), f.x), f.y);"
        "}"
        "float esFoamTex(vec2 p, float t) {"
        "  return esFN(p * 2.2 + vec2(t * 0.13, -t * 0.11)) * 0.55"
        "       + esFN(p * 5.3 - vec2(t * 0.21, t * 0.07)) * 0.3"
        "       + esFN(p * 12.0 + t * 0.3) * 0.15;"
        "}"
        /* vertical water depth (m) under a surface point, from the depth pass */
        "float esDepthAt(highp vec3 w, highp mat4 vw, highp mat4 cw, float VoN, float front) {"
        "  highp vec4 c = cw * vec4(w, 1.0);"
        "  if (c.w <= 0.0) return 1e3;"
        "  vec2 u = c.xy / c.w * 0.5 + 0.5;"
        "  if (any(lessThan(u, vec2(0.0))) || any(greaterThan(u, vec2(1.0)))) return 1e3;"
        "  highp vec3 v = (vw * vec4(w, 1.0)).xyz;"
        "  float sz = max(-v.z, 1e-3);"
        "  float zs = esSceneZ(u);"
        /* the deeper of two nearby reads, so a thin blade standing in the
           water does not pass for the bottom */
        "  float z2 = esSceneZ(u + esPx() * vec2(3.0, -2.0));"
        "  if (zs >= sz - front && z2 >= sz - front && z2 < 9e5) zs = max(zs, z2);"
        /* well in front of the water: something between it and the eye, not
           standing in it */
        "  if (zs < sz - front) return 1e3;"
        "  return max(zs - sz, 0.0) * length(v) / sz * VoN;"
        "}";
    std::string fcode = std::string(swell) + sceneZ + foamGlsl + kWaterFine +
        "void material(inout MaterialInputs material) {"
        "  prepareMaterial(material);"
        "  vec2 p = variable_wavePos.xy;"
        "  float t = materialParams.time;"
        "  vec2 g;"
        "  float ocFold = 0.0;"
        "  float ocSteep = 0.0;"
        "  esDx = dFdx(p); esDy = dFdy(p);"
        "  float pix = max(length(esDx), length(esDy));"
        "  esFoamLod = log2(max(sqrt(length(esDx) * length(esDy)) * 256.0, 1e-3));"
        "  float var = 0.0;"         /* slopes too fine to see one by one */
        "  vec2 wdir = materialParams.flow.xy;"
        "  if (materialParams.ocean.x > 0.5) {"
        "    wdir = materialParams.ocWaves[0].xy;"
        "    vec3 sl;"
        "    esOcean(p, t, pix * 1.2, esShoreAt(p), sl);"
        "    g = sl.xy / max(1.0 - sl.z, 0.2);"
        /* how sharp the crest is, against the waves seen at this size */
        "    ocFold = sl.z / max(esFoldMax, 0.02);"
        /* and only where the waves are steep at all (not in the shallows) */
        "    ocSteep = esFoldBig / max(materialParams.ocCam.w, 0.05);"
        "  } else {"
        /* the crests wander a little and rise and fall along their length */
        "    vec2 wn = vec2(esFN(p * 0.11 + 3.7), esFN(p * 0.11 + 19.1)) - 0.5;"
        "    g = eyescireSwell(p + wn * 3.0, t).yz * (0.55 + 0.9 * esFN(p * 0.07 + 41.0));"
        "    g *= 1.0 - smoothstep(0.8, 3.0, pix);"
        "  }"
        "  var += 0.012 * materialParams.wave.z * materialParams.wave.z * smoothstep(0.5, 3.0, pix);"
        "  vec2 q = p - materialParams.flow.xy * materialParams.flow.z * t;"
        /* wind ripples in three sizes; gusts leave calmer and rougher patches */
        "  {"
        "    float gust = 0.6 * esFN(p * 0.045 - wdir * t * 0.03) + 0.4 * esFN(p * 0.17 - wdir * t * 0.09 + 7.0);"
        "    float rms = (0.015 + 0.2 * materialParams.wave.z) * mix(0.55, 1.4, gust);"
        /* the ripple picture repeats: bend it slowly so its squares never line up */
        "    vec2 rq = q + 7.0 * (vec2(esFN(q * 0.055 + 5.3), esFN(q * 0.055 + 27.9)) - 0.5);"
        "    float wa = atan(wdir.y, wdir.x);"
        "    esRipLayer(rq, 13.3, rms * 0.6, wa + 0.35, pix, g, var);"
        "    esRipLayer(rq, 4.7, rms * 0.6, wa - 0.45, pix, g, var);"
        "    esRipLayer(rq, 1.55, rms * 0.5, wa + 0.1, pix, g, var);"
        "  }"
        /* rings: from splashes and wakes (the engine's list), and rain */
        "  float ripFoam = 0.0;"
        "  {"
        "    float rpix = max(length(dFdx(p)), length(dFdy(p)));"
        "    float ramt = materialParams.ripInfo.z;"
        "    int nr = int(materialParams.ripInfo.x + 0.5);"
        "    for (int i = 0; i < 24; ++i) {"
        "      if (i >= nr) break;"
        "      highp vec4 RA = materialParams.rip[i * 2];"
        "      vec4 RB = materialParams.rip[i * 2 + 1];"
        "      float age = t - RA.z;"
        "      if (age < 0.0 || age > 5.0) continue;"
        "      float rsz = RB.x;"
        "      bool splash = RB.y < 0.5;"
        "      vec2 dp = p - RA.xy;"
        "      float rd = length(dp);"
        /* a ring that spreads and fades, its waves about a hand to an arm
           apart by the size of what made it */
        "      float lam = 0.16 + 0.1 * rsz;"
        "      float R = rsz * 0.3 + (0.55 + 0.2 * rsz) * age;"
        "      float rx = (rd - R) / lam;"
        "      float fade = exp(-age * (splash ? 0.7 : 1.2)) / (1.0 + R * 0.25);"
        "      if (abs(rx) < 3.0) {"
        "        float env = exp(-rx * rx * 0.8);"
        "        float sl = RA.w * ramt * 2.2 * fade * env * sin(6.2831853 * rx) * smoothstep(1.0, 4.0, lam / max(rpix, 1e-4));"
        "        g += sl * dp / max(rd, 1e-3);"
        "        ripFoam = max(ripFoam, RA.w * fade * exp(-rx * rx * 4.0) * (splash ? 0.9 * materialParams.ripInfo.w : 0.35 * ramt));"
        "      }"
        /* where it went in: a patch of foam that spreads and fades */
        "      if (splash) {"
        "        float pr = rsz * 0.55 + age * 0.35;"
        "        float fpatch = (1.0 - smoothstep(pr * 0.4, pr, rd)) * exp(-age * 0.7) * min(RA.w, 1.2);"
        "        ripFoam = max(ripFoam, fpatch * materialParams.ripInfo.w);"
        "      }"
        "    }"
        /* rain: drops landing all over, each a small quick ring */
        "    float rain = materialParams.ripInfo.y * ramt;"
        "    float rfade = 1.0 - smoothstep(0.02, 0.07, rpix);"
        "    if (rain > 0.001 && rfade < 1.0) {"
        "      vec2 rq = p * 9.0 + vec2(t * 3.7, -t * 2.9);"
        "      vec2 rn = vec2(esFN(rq) - esFN(rq + vec2(0.37, 0.0)), esFN(rq) - esFN(rq + vec2(0.0, 0.37)));"
        "      g += rn * rain * 0.9 * (1.0 - rfade);"
        "    }"
        "    if (rain > 0.001 && rfade > 0.0) {"
        "      for (int L = 0; L < 2; ++L) {"
        "        vec2 q = p * 2.4 + float(L) * vec2(7.31, 3.17);"
        "        vec2 ci = floor(q);"
        "        for (int j = -1; j <= 1; ++j)"
        "          for (int k = -1; k <= 1; ++k) {"
        "            vec2 c = ci + vec2(float(k), float(j));"
        "            float h0 = esFH(c * 1.13 + float(L) * 5.7);"
        "            float cyc = t / 0.85 + h0;"
        "            float n = floor(cyc);"
        "            float ph = cyc - n;"
        "            vec2 hc = c + n * vec2(1.37, 2.71);"
        "            if (esFH(hc + 9.1) > rain * 0.9 + 0.05) continue;"
        "            vec2 ctr = c + 0.15 + 0.7 * vec2(esFH(hc + 3.3), esFH(hc + 17.9));"
        "            vec2 dq = q - ctr;"
        "            float dd = length(dq) / 2.4;"
        "            float rr = 0.02 + ph * 0.3;"
        "            float xx = (dd - rr) / (0.03 + 0.02 * ph);"
        "            if (abs(xx) > 3.0) continue;"
        "            float env = exp(-xx * xx) * (1.0 - ph) * (1.0 - ph);"
        "            g += dq / max(length(dq), 1e-4) * sin(xx * 2.2) * env * 1.3 * rfade;"
        "            ripFoam = max(ripFoam, exp(-xx * xx * 2.0) * (1.0 - ph) * (1.0 - ph) * 0.22 * rfade);"
        "          }"
        "      }"
        "    }"
        "  }"
        "  vec3 N = normalize(materialParams.axisN - materialParams.axisX * g.x - materialParams.axisY * g.y);"
        "  vec3 V = normalize(getWorldCameraPosition() - getWorldPosition());"
        "  float side = dot(V, materialParams.axisN) < 0.0 ? -1.0 : 1.0;"
        "  N *= side;"
        /* a wave's far side cannot be seen: tip it just into view */
        "  float nv = dot(N, V);"
        "  if (nv < 0.04) N = normalize(N + V * (0.04 - nv));"
        "  float NoV = clamp(dot(N, V), 0.0, 1.0);"
        /* Fresnel, averaged over the waves too fine to see (Bruneton) */
        "  float sig = sqrt(var);"
        "  float F = 0.02 + 0.98 * pow(1.0 - NoV, 5.0 * exp(-2.69 * sig)) / (1.0 + 22.7 * sig * sqrt(sig));"
        "  vec3 refl = materialParams.sky.rgb;"
        "  if (materialParams.hasRefl > 0.5) {"
        /* follow the reflected ray a way out and see where the mirror view
           has that point: this draws reflections long, toward the eye */
        "    vec3 wn = materialParams.axisN * side;"
        "    vec3 rr = reflect(-V, N);"
        "    float up = dot(rr, wn);"
        "    rr += wn * (max(abs(up), 0.01) - up);"
        "    vec3 md = rr - 2.0 * dot(rr, wn) * wn;"
        "    highp vec3 wp0 = getWorldPosition();"
        "    float reach = 3.0 + 0.5 * length(getWorldCameraPosition() - wp0);"
        "    highp vec4 rc = getClipFromWorldMatrix() * vec4(wp0 + md * reach, 1.0);"
        "    vec2 uv0 = esUV();"
        "    vec2 uv = rc.w > 0.05 ? rc.xy / rc.w * 0.5 + 0.5 : uv0;"
        /* the mirror view knows no distance: when something nearer than this
           water lies on the way there, it is that thing's reflection, which
           belongs in front of it and not behind */
        "    float myZ = -(getViewFromWorldMatrix() * vec4(wp0, 1.0)).z;"
        "    for (int i = 1; i <= 4; ++i)"
        "      if (esSceneZ(clamp(mix(uv0, uv, float(i) * 0.25), vec2(0.001), vec2(0.999))) < myZ * 0.98 - 0.05) { uv = uv0; break; }"
        "    uv = uv * frameUniforms.logicalViewportScale + frameUniforms.logicalViewportOffset;"
        "    uv.x = 1.0 - uv.x;"
        "    float spread = 0.008 + min(sig * 0.3, 0.05);"
        /* each read is as blurred as the gap to the next, or they show as
           separate copies: a hatched, streaky reflection */
        "    float lod = log2(max(0.5 * spread * float(textureSize(materialParams_image, 0).y), 1.0));"
        "    vec3 sum = vec3(0.0); float wsum = 0.0;"
        "    for (int i = -2; i <= 2; ++i) {"
        "      float o = float(i) * 0.5;"
        "      float w = exp(-o * o * 1.8);"
        "      vec2 u = uv + vec2(0.5 * o * (abs(o) > 0.5 ? 1.0 : -1.0), o) * spread;"
        "      u = 1.0 - abs(1.0 - abs(u));"          /* fold back at the edges */
        "      sum += w * textureLod(materialParams_image, clamp(u, vec2(0.001), vec2(0.999)), lod).rgb;"
        "      wsum += w;"
        "    }"
        "    refl = sum / wsum;"
        "  }"
        "  vec3 L = -materialParams.sunDir.xyz;"
        "  float lit = 0.35 + 0.65 * clamp(dot(materialParams.axisN, L), 0.0, 1.0);"
        "  vec3 sunC = materialParams.sunCol.rgb;"
        "  float sunOn = step(1e-3, sunC.r + sunC.g + sunC.b);"
        "  vec3 H = normalize(L + V);"
        /* the sun: sharp sparkles up close, one long glitter path far off */
        "  float NoH = clamp(dot(N, H), 0.01, 1.0);"
        "  float m2 = var + 0.0016;"
        "  float tan2 = (1.0 - NoH * NoH) / (NoH * NoH);"
        "  float FoH = 0.02 + 0.98 * pow(1.0 - clamp(dot(V, H), 0.0, 1.0), 5.0);"
        "  float D = exp(-tan2 / m2) / (3.1416 * m2 * NoH * NoH * NoH * NoH);"
        "  vec3 spec = sunC * min(FoH * D / (4.0 * max(NoV, 0.12)), 14.0) * sunOn;"
        /* how far the eye looks through water to what lies below */
        "  highp vec3 wp = getWorldPosition();"
        "  highp mat4 vw = getViewFromWorldMatrix();"
        "  highp mat4 cv = getClipFromViewMatrix();"
        "  highp vec3 vp = (vw * vec4(wp, 1.0)).xyz;"
        "  float surfZ = max(-vp.z, 1e-3);"
        "  float toEye = length(vp) / surfZ;"
        "  bool above = dot(V, materialParams.axisN) > 0.0;"
        "  vec2 uv = esUV();"
        "  float z0 = esSceneZ(uv);"
        "  float thick0 = max(z0 - surfZ, 0.0);"
        /* the bend: the ripples' tilt, seen from the camera, pushes the
           lookup further the more water there is to look through */
        "  vec3 tilt = N - materialParams.axisN * dot(N, materialParams.axisN);"
        "  vec3 tv = mat3(vw) * tilt;"
        "  float shift = materialParams.look.y * 0.6 * min(thick0, 3.0);"
        "  vec2 uvR = uv + vec2(cv[0][0] * tv.x, cv[1][1] * tv.y) * (0.5 * shift / surfZ);"
        "  uvR = clamp(uvR, vec2(0.002), vec2(0.998));"
        "  float zR = esSceneZ(uvR);"
        /* never bend in something that is in front of the water */
        "  if (zR < surfZ) { uvR = uv; zR = z0; }"
        "  float path = above ? max(zR - surfZ, 0.0) * toEye : 0.0;"
        "  vec3 seen = esSeen(uvR);"
        /* murk: what lies below fades to the deep color; red goes first
           when the deep color is blue */
        "  vec3 deep = materialParams.deep.rgb;"
        "  vec3 dn = deep / max(max(deep.r, deep.g), max(deep.b, 1e-3));"
        "  vec3 ext = materialParams.deep.w * mix(vec3(1.35), vec3(0.7), dn);"
        "  vec3 T = exp(-ext * path);"
        "  vec3 deepLit = deep * mix(vec3(0.45), sunC * lit + materialParams.sky.rgb * 0.25, sunOn);"
        "  vec3 shallow = mix(vec3(1.0), materialParams.tint.rgb / max(max(materialParams.tint.r, materialParams.tint.g), max(materialParams.tint.b, 1e-3)), (1.0 - materialParams.flow.w) * 0.5);"
        /* light inside the waves: brighter on slopes turned to the sun, and
           glowing through the tops when the sun is behind them */
        "  float facing = clamp(1.0 + 1.6 * (dot(N, L) - dot(materialParams.axisN, L)) * side, 0.4, 1.8);"
        "  float facing0 = mix(1.0, facing, 0.35);"
        "  float top = clamp(variable_wavePos.z / max(materialParams.ocean.x > 0.5 ? materialParams.ocCam.z * 0.5 : materialParams.wave.x * 2.0, 0.05), 0.0, 1.0);"
        "  float thru = pow(clamp(dot(-V, L), 0.0, 1.0), 3.0) * (0.25 + top);"
        "  vec3 glow = mix(deep, materialParams.tint.rgb, 0.6) * sunC * (0.35 * thru + 0.12 * top) * sunOn;"
        "  vec3 body = seen * T * shallow + (deepLit * facing + glow) * (1.0 - T);"
        /* a soft shoreline: no sheen where the water is a film */
        "  float film = above ? smoothstep(0.0, 0.12, path) : 1.0;"
        "  F *= film; spec *= film;"
        "  vec3 col = body * (1.0 - F) + refl * F + spec;"
        /* foam: along the shore and round anything in the water, on the
           crests of choppy waves, and trailing downstream in a flow */
        "  float fAmt = materialParams.foam.x;"
        "  if (fAmt > 0.0) {"
        "    float fw = materialParams.foam.y;"
        "    float VoN = max(dot(V, materialParams.axisN), 0.0);"
        "    vec2 fp = p - materialParams.flow.xy * materialParams.flow.z * t;"
        "    float tex = esFoamTex(fp, t);"
        "    float lap = 0.0;"
        "    float foam = 0.0;"
        "    if (above && z0 < 9e5) {"
        /* the bottom here: the deepest of a few nearby reads, past any blade
           tips; and whether this is a sliver of water seen between blades
           standing in it (a flooded meadow is not surf) */
        "      vec2 suv = esUV();"
        "      vec2 px = 3.0 * esPx();"
        "      float occ = 0.0;"
        "      float zf = z0;"
        "      for (int k = 0; k < 4; ++k) {"
        "        vec2 o = k == 0 ? vec2(px.x, 0.0) : k == 1 ? vec2(-px.x, 0.0) : k == 2 ? vec2(0.0, px.y) : vec2(0.0, -px.y);"
        "        float zk = esSceneZ(suv + o);"
        "        if (zk < surfZ - 0.05) occ += 1.0;"
        "        else if (zk < 9e5) zf = max(zf, zk);"
        "      }"
        "      float dv = max(zf - surfZ, 0.0) * toEye * VoN * 1.5;"
        /* how far to the nearest shore: here, or a step away where the
           bottom comes up or something stands through the surface */
        "      highp mat4 cwS = getClipFromWorldMatrix();"
        "      float rot = esFN(p * 2.3) * 6.2831853;"
        /* how much of the ring is solid, not just the nearest sample, so a
           shore or a block counts in full and scattered blades barely */
        "      float ring = 0.0;"
        "      for (int k = 0; k < 6; ++k) {"
        "        float a = rot + float(k) * 2.3999632;"
        "        float r = fw * (k < 3 ? 0.45 : 0.95);"
        "        vec3 off = (materialParams.axisX * cos(a) + materialParams.axisY * sin(a)) * r;"
        "        ring += 1.0 - clamp((r * 0.6 + esDepthAt(wp + off, vw, cwS, VoN, 0.6)) / fw, 0.0, 1.0);"
        "      }"
        "      ring = clamp(ring * 0.8, 0.0, 1.0);"
        "      float dv0 = dv;"
        "      dv = min(fw * (1.0 - ring), max(dv, fw * (1.0 - ring) * 0.75));"
        "      float shore = 1.0 - clamp(dv / fw, 0.0, 1.0);"
        /* thin lines of it wash in; the water's edge keeps a frothy rim */
        "      lap = 0.5 + 0.5 * sin(6.2831853 * (shore * 1.4 - t * 0.16 + 0.8 * esFN(p * 0.6)));"
        "      float cov = shore * sqrt(shore) * (0.2 + 0.45 * lap) * (0.5 + tex);"
        "      cov = max(cov, 0.65 * (1.0 - smoothstep(0.0, 0.03 + fw * 0.08, dv0)) * (0.5 + tex));"
        "      foam = esLace(fp, t, clamp(cov, 0.0, 0.9));"
        "      foam *= 1.0 - 0.9 * smoothstep(1.0, 3.0, occ);"
        "    }"
        "    float waveAmt = clamp((materialParams.wave.z - 0.12) / 0.88, 0.0, 1.0);"
        "    float crest = smoothstep(0.42, 1.0, variable_wavePos.z / max(materialParams.wave.x * 2.0, 1e-3));"
        "    float crestGate = smoothstep(0.45, 0.85, waveAmt);"
        /* ocean: whitecaps where the swell bunches into a sharp crest */
        "    if (materialParams.ocean.x > 0.5) {"
        "      crest = smoothstep(0.15, 0.55, ocFold) * smoothstep(0.08, 0.3, ocSteep);"
        "      crestGate = smoothstep(0.25, 0.7, waveAmt);"
        "    }"
        "    float tex2 = esFoamTex(fp * 0.7 + 17.0, t * 1.3);"
        "    float cf = esLace(fp, t, clamp((tex2 - (1.0 - crest * 0.85)) * 2.0, 0.0, 0.9));"
        "    foam = max(foam, cf * 0.9 * crestGate);"
        "    float fl = materialParams.flow.z;"
        "    if (fl > 0.02 && above) {"
        "      highp mat4 cw = getClipFromWorldMatrix();"
        "      vec3 fdir = materialParams.axisX * materialParams.flow.x + materialParams.axisY * materialParams.flow.y;"
        "      float wake = 0.0;"
        "      vec2 fx = vec2(-materialParams.flow.y, materialParams.flow.x);"
        "      vec3 sdir = materialParams.axisX * fx.x + materialParams.axisY * fx.y;"
        "      for (int k = 1; k <= 6; ++k) {"
        /* upstream, fanning out a little to either side */
        "        float dd = 0.8 * float(k) * (0.7 + fl * 0.2);"
        "        float lat = ((k & 1) == 1 ? 0.18 : -0.18) * dd;"
        "        vec2 pu = p - materialParams.flow.xy * dd + fx * lat;"
        "        if (any(greaterThan(abs(pu), materialParams.halfSize))) break;"
        "        float du = esDepthAt(wp - fdir * dd + sdir * lat, vw, cw, VoN, 8.0);"
        "        wake = max(wake, (1.0 - clamp(du / max(fw, 0.3), 0.0, 1.0)) * (1.0 - float(k) * 0.13));"
        "      }"
        "      vec2 ax = vec2(dot(p, materialParams.flow.xy), dot(p, vec2(-materialParams.flow.y, materialParams.flow.x)));"
        "      float tex3 = esFoamTex(vec2((ax.x - fl * 1.5 * t) * 0.5, ax.y * 1.1), t) * 0.7 + tex * 0.3;"
        "      foam = max(foam, esLace(fp, t, clamp((tex3 - (1.0 - wake)) * 2.5, 0.0, 0.9)) * smoothstep(0.0, 0.6, fl));"
        "    }"
        "    foam = clamp(foam * fAmt * 1.6, 0.0, 1.0);"
        "    vec3 foamLit = vec3(0.9) * mix(vec3(0.5), sunC * lit + materialParams.sky.rgb * 0.35, sunOn);"
        "    col = mix(col, foamLit * (0.75 + 0.25 * foam) * facing0, foam * 0.92);"
        "  }"
        /* splash foam and ring foam */
        "  if (ripFoam > 0.002) {"
        "    vec3 rfl = vec3(0.9) * mix(vec3(0.5), sunC * lit + materialParams.sky.rgb * 0.35, sunOn);"
        "    col = mix(col, rfl, max(esLace(p, t, clamp(ripFoam * 1.1, 0.0, 0.92)), 0.35 * clamp(ripFoam, 0.0, 1.0)) * 0.9);"
        "  }"
        "  material.baseColor = vec4(col, 1.0);"
        "}";
    filamat::MaterialBuilder b;
    b.name("EyescireWater")
        .shading(Shading::UNLIT)
        .blending(BlendingMode::TRANSPARENT)
        .culling(backend::CullingMode::NONE)
        .doubleSided(true)
        .depthWrite(true)
        .depthCulling(true)
        .refractionMode(filamat::MaterialBuilder::RefractionMode::SCREEN_SPACE)
        .vertexDomain(VertexDomain::OBJECT)
        .platform(kMatPlatform)
        .shadowFarAttenuation(true)   /* shadows fade out before the shadow distance */
        .targetApi(filamat::MaterialBuilder::TargetApi::OPENGL)
        .optimization(kMatOptimize)
        .variable(filamat::MaterialBuilder::Variable::CUSTOM0, "wavePos")
        .parameter("image", backend::SamplerType::SAMPLER_2D)
        .parameter("ripTex", backend::SamplerType::SAMPLER_2D_ARRAY)
        .parameter("foamTex", backend::SamplerType::SAMPLER_2D)
        .parameter("time", backend::UniformType::FLOAT)
        .parameter("halfSize", backend::UniformType::FLOAT2)
        .parameter("axisX", backend::UniformType::FLOAT3)
        .parameter("axisY", backend::UniformType::FLOAT3)
        .parameter("axisN", backend::UniformType::FLOAT3)
        .parameter("wave", backend::UniformType::FLOAT4)
        .parameter("flow", backend::UniformType::FLOAT4)
        .parameter("tint", backend::UniformType::FLOAT4)
        .parameter("sky", backend::UniformType::FLOAT4)
        .parameter("sunDir", backend::UniformType::FLOAT4)
        .parameter("sunCol", backend::UniformType::FLOAT4)
        .parameter("hasRefl", backend::UniformType::FLOAT)
        .parameter("deep", backend::UniformType::FLOAT4)
        .parameter("look", backend::UniformType::FLOAT4)
        .parameter("foam", backend::UniformType::FLOAT4)
        /* ocean: x on, y longest wave (m), z, w ring spacing; ocCam: the
           point under the eye on the surface (xy), vertical scale of the
           mesh box (z), crest sharpness (w); 10 waves of 2 vec4 */
        .parameter("ocean", backend::UniformType::FLOAT4)
        .parameter("ocCam", backend::UniformType::FLOAT4)
        .parameter("ocWaves", 20, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("ocShore", backend::SamplerType::SAMPLER_2D)
        /* rings: 24 of 2 vec4 (where, start time, strength; size, kind) and
           ripInfo (how many, rain 0..1, ripples, splashes) */
        .parameter("rip", 48, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("ripInfo", backend::UniformType::FLOAT4)
        .materialVertex(vcode.c_str())
        .material(fcode.c_str());
    return build_package_keyed(b, "water|" + pkg_key_hash(vcode.c_str()) + "|" + pkg_key_hash(fcode.c_str()));
}

Texture* solid_tex(unsigned char r, unsigned char g, unsigned char b, bool srgb) {
    auto* bytes = new std::vector<unsigned char>{ r, g, b, 255 };
    Texture* t = Texture::Builder()
        .width(1).height(1).levels(1)
        .sampler(Texture::Sampler::SAMPLER_2D)
        .format(srgb ? Texture::InternalFormat::SRGB8_A8 : Texture::InternalFormat::RGBA8)
        .build(*A->engine);
    if (!t) { delete bytes; return nullptr; }
    t->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(
        bytes->data(), bytes->size(),
        Texture::Format::RGBA, Texture::Type::UBYTE,
        free_buf, bytes));
    return t;
}

mat4f mat_from(const float* m) {
    if (!m) return mat4f();
    mat4f M(mat4f::NO_INIT);
    M[0] = float4{ m[0], m[1], m[2], m[3] };
    M[1] = float4{ m[4], m[5], m[6], m[7] };
    M[2] = float4{ m[8], m[9], m[10], m[11] };
    M[3] = float4{ m[12], m[13], m[14], m[15] };
    return M;
}

float3 norm3(float x, float y, float z) {
    float l = std::sqrt(x * x + y * y + z * z);
    if (l < 1e-8f) return float3{ 0, 0, 1 };
    return float3{ x / l, y / l, z / l };
}

/* Build tangent-space quaternions so normal maps light correctly. Prefer
   per-triangle UV derivatives (reliable on procedural spheres); fall back to
   Filament SurfaceOrientation when UVs are missing. */
void build_tangents(const float* pos, const float* nrm, const float* uv, int count,
                    std::vector<quatf>& quats) {
    quats.assign((size_t)count, quatf(1, 0, 0, 0));
    if (!pos || !nrm || count < 1) return;
    if (uv && count >= 3 && count % 3 == 0) {
        for (int t = 0; t + 2 < count; t += 3) {
            float3 p0{ pos[t * 3], pos[t * 3 + 1], pos[t * 3 + 2] };
            float3 p1{ pos[(t + 1) * 3], pos[(t + 1) * 3 + 1], pos[(t + 1) * 3 + 2] };
            float3 p2{ pos[(t + 2) * 3], pos[(t + 2) * 3 + 1], pos[(t + 2) * 3 + 2] };
            float2 u0{ uv[t * 2], uv[t * 2 + 1] };
            float2 u1{ uv[(t + 1) * 2], uv[(t + 1) * 2 + 1] };
            float2 u2{ uv[(t + 2) * 2], uv[(t + 2) * 2 + 1] };
            float3 e1 = p1 - p0, e2 = p2 - p0;
            float2 d1 = u1 - u0, d2 = u2 - u0;
            float det = d1.x * d2.y - d2.x * d1.y;
            float3 T, B;
            if (std::fabs(det) > 1e-8f) {
                float r = 1.0f / det;
                T = (e1 * d2.y - e2 * d1.y) * r;
                B = (e2 * d1.x - e1 * d2.x) * r;
            } else {
                float3 Nf = norm3(nrm[t * 3], nrm[t * 3 + 1], nrm[t * 3 + 2]);
                T = std::fabs(Nf.y) < 0.9f ? float3{ 0, 1, 0 } : float3{ 1, 0, 0 };
                T = normalize(cross(Nf, T));
                B = cross(Nf, T);
            }
            for (int k = 0; k < 3; ++k) {
                int i = t + k;
                float3 N = norm3(nrm[i * 3], nrm[i * 3 + 1], nrm[i * 3 + 2]);
                float3 tvec = T - N * dot(N, T);
                float tl = length(tvec);
                if (tl < 1e-8f) {
                    tvec = std::fabs(N.y) < 0.9f ? float3{ 0, 1, 0 } : float3{ 1, 0, 0 };
                    tvec = normalize(cross(N, tvec));
                } else {
                    tvec = tvec * (1.0f / tl);
                }
                float3 bvec = cross(N, tvec);
                if (dot(bvec, B) < 0.f) bvec = -bvec;
                quats[(size_t)i] = mat3f::packTangentFrame(mat3f{ tvec, bvec, N });
            }
        }
        return;
    }
    std::vector<float3> P((size_t)count), N((size_t)count);
    for (int i = 0; i < count; ++i) {
        P[(size_t)i] = float3{ pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2] };
        N[(size_t)i] = norm3(nrm[i * 3], nrm[i * 3 + 1], nrm[i * 3 + 2]);
    }
    geometry::SurfaceOrientation::Builder b;
    b.vertexCount((size_t)count).normals(N.data()).positions(P.data());
    geometry::SurfaceOrientation* so = b.build();
    if (!so) return;
    so->getQuats(quats.data(), (size_t)count);
    delete so;
}

IndexBuffer* make_ib(uint32_t count) {
    std::vector<uint32_t> idx(count);
    for (uint32_t i = 0; i < count; ++i) idx[i] = i;
    auto* heap = new std::vector<unsigned char>((unsigned char*)idx.data(),
        (unsigned char*)idx.data() + idx.size() * sizeof(uint32_t));
    IndexBuffer* ib = IndexBuffer::Builder()
        .indexCount(count)
        .bufferType(IndexBuffer::IndexType::UINT)
        .build(*A->engine);
    if (!ib) { delete heap; return nullptr; }
    ib->setBuffer(*A->engine, IndexBuffer::BufferDescriptor(
        heap->data(), heap->size(), free_buf, heap));
    return ib;
}

/* Pending bones for the next fb_model (fb_skin). */
struct SkinPending {
    const unsigned short* jo = nullptr;
    const float* we = nullptr;
    const float* mats = nullptr;
    int n = 0;
};
SkinPending g_skin;

VertexBuffer* make_vb(const float* pos, const quatf* quat, const float* uv, int count, bool needUv,
                      const SkinPending* skin = nullptr) {
    struct V { float p[3]; float q[4]; float u, v; };
    auto* heap = new std::vector<unsigned char>((size_t)count * sizeof(V));
    auto* v = reinterpret_cast<V*>(heap->data());
    for (int i = 0; i < count; ++i) {
        v[i].p[0] = pos[i * 3];
        v[i].p[1] = pos[i * 3 + 1];
        v[i].p[2] = pos[i * 3 + 2];
        v[i].q[0] = quat[i].x;
        v[i].q[1] = quat[i].y;
        v[i].q[2] = quat[i].z;
        v[i].q[3] = quat[i].w;
        v[i].u = uv ? uv[i * 2] : 0;
        v[i].v = uv ? uv[i * 2 + 1] : 0;
    }
    struct B { unsigned short j[4]; float w[4]; };
    VertexBuffer::Builder vbb;
    vbb.vertexCount((uint32_t)count)
        .bufferCount(skin ? 2 : 1)
        .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, sizeof(V))
        .attribute(VertexAttribute::TANGENTS, 0, VertexBuffer::AttributeType::FLOAT4, 12, sizeof(V))
        .attribute(VertexAttribute::UV0, 0, VertexBuffer::AttributeType::FLOAT2, 28, sizeof(V));
    if (skin)
        vbb.attribute(VertexAttribute::BONE_INDICES, 1, VertexBuffer::AttributeType::USHORT4, 0, sizeof(B))
            .attribute(VertexAttribute::BONE_WEIGHTS, 1, VertexBuffer::AttributeType::FLOAT4, 8, sizeof(B));
    VertexBuffer* vb = vbb.build(*A->engine);
    if (!vb) { delete heap; return nullptr; }
    (void)needUv;
    if (skin) {
        auto* bones = new std::vector<unsigned char>((size_t)count * sizeof(B));
        auto* b = reinterpret_cast<B*>(bones->data());
        for (int i = 0; i < count * 4; ++i) { b[i / 4].j[i % 4] = skin->jo[i]; b[i / 4].w[i % 4] = skin->we[i]; }
        vb->setBufferAt(*A->engine, 1, VertexBuffer::BufferDescriptor(bones->data(), bones->size(), free_buf, bones));
    }
    vb->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(
        heap->data(), heap->size(), free_buf, heap));
    return vb;
}

VertexBuffer* make_pos_vb(const float* pos, int count) {
    auto* heap = new std::vector<unsigned char>((unsigned char*)pos,
        (unsigned char*)pos + (size_t)count * 12);
    VertexBuffer* vb = VertexBuffer::Builder()
        .vertexCount((uint32_t)count)
        .bufferCount(1)
        .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, 12)
        .build(*A->engine);
    if (!vb) { delete heap; return nullptr; }
    vb->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(
        heap->data(), heap->size(), free_buf, heap));
    return vb;
}

void track_entity(utils::Entity e) { A->ents.push_back(e); }

bool g_noReceive = false;   /* add_mesh: the next mesh takes no shadows (unlit water) */
const Box* g_meshBox = nullptr;   /* add_mesh: how far the next mesh really reaches */

void add_mesh(VertexBuffer* vb, IndexBuffer* ib, uint32_t count, const mat4f& xf,
              MaterialInstance* mi, int castShadow, int priority, bool keep, int layer,
              const SkinPending* skin = nullptr) {
    bool receive = !g_noReceive;
    g_noReceive = false;
    auto& em = utils::EntityManager::get();
    utils::Entity e = em.create();
    A->engine->getTransformManager().create(e, {}, xf);
    RenderableManager::Builder rb(1);
    /* middle and half size (not two corners): unit shapes reach 0.5 each way */
    rb.boundingBox(g_meshBox ? *g_meshBox : Box{ { 0, 0, 0 }, float3{ A->meshCull ? 0.51f : 1.f } })
        .material(0, mi)
        .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, vb, ib, 0, count)
        .culling(A->meshCull || g_meshBox)
        .castShadows(castShadow != 0)
        .receiveShadows(receive)
        .priority((uint8_t)priority)
        .layerMask(0xFF, (uint8_t)layer);
    g_meshBox = nullptr;
    if (skin) rb.skinning((size_t)skin->n, reinterpret_cast<const mat4f*>(skin->mats));
#ifdef __EMSCRIPTEN__
    if (skin) g_progSkin.insert(e.getId());
#endif
    rb.build(*A->engine, e);
    A->scene->addEntity(e);
    if (A->giActive && A->giScene && (layer & 1)) A->giScene->addEntity(e);
    track_entity(e);
    A->mats.push_back(mi);
    if (!keep) {
        A->dynVb.push_back(vb);
        A->dynIb.push_back(ib);
    }
}

/* Per-draw material scalars (set via fb_mat_params before prim/model). */
static float g_matRough = 0.55f;
static float g_matMetal = 0.0f;
static float g_matBump = 1.0f;
static float g_matTile = 4.0f;
static float g_matTri = 0.0f;
/* fb_mat_params was called for the next draw. Plain (untextured) lit draws
   only use roughness and metallic then; gizmos and other plain draws keep
   the old fixed look. Cleared with the glow after each draw. */
static bool g_matSet = false;
/* Depth of the next mapped draw's height map, and its AO map
   (fb_mat_surface). Cleared with the glow after each draw. */
struct SurfPending {
    float depth = 0.f, shadow = 0.f;
    const unsigned char* ao = nullptr;
    int aw = 0, ah = 0;
};
static SurfPending g_surf;

/* Pending glow for the next lit draw (fb_emissive). */
struct EmisPending {
    float r = 0, g = 0, b = 0;
    const unsigned char* map = nullptr;
    int w = 0, h = 0;
};
static EmisPending g_emis;
static bool emis_map_pending() { return g_emis.map && g_emis.w > 0 && g_emis.h > 0; }
/* Clears the pending glow when a draw entry point returns, on every path. */
struct EmisScope { ~EmisScope() { g_emis = EmisPending{}; g_matSet = false; g_surf = SurfPending{}; g_skin = SkinPending{}; } };

Texture* cached_rgb(const void* key, const unsigned char* rgb, int w, int h, bool srgb);

void gi_bind(MaterialInstance* mi);   /* filament_gi.inl */
void cloud_bind(MaterialInstance* mi);   /* filament_sky.inl */

MaterialInstance* lit_mi(int r, int g, int b, int a, int textured) {
    bool fade = a < 250;
    Material* mat = textured ? (fade ? A->texFade : A->tex) : (fade ? A->litFade : A->lit);
    Material* corners = vtx_mat(textured != 0, fade);
    if (corners) mat = corners;
    MaterialInstance* mi = part_mi(mat, g_skin.n > 0);
    if (corners) vtx_add(mi);
    float4 c{ r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f };
    mi->setParameter("baseColor", RgbaType::sRGB, c);
    bool own = textured || g_matSet;
    mi->setParameter("roughness", own ? g_matRough : 0.72f);
    mi->setParameter("metallic", own ? g_matMetal : 0.0f);
    mi->setParameter("emissive", float4{ g_emis.r, g_emis.g, g_emis.b, 0.f });
    if (!textured) mi->setParameter("reflectance", 0.5f);
    else {
        /* White metal and roughness stand in for a missing map, so the
           scalar factor is what you get. Flat normal is (0, 0, 1). */
        mi->setParameter("bumpScale", g_matBump);
        mi->setParameter("tile", g_matTile);
        mi->setParameter("albedo", A->white, A->samp);
        mi->setParameter("normalMap", A->flatN, A->samp);
        mi->setParameter("roughMetalMap", A->white, A->samp);
        Texture* em = emis_map_pending()
            ? cached_rgb(g_emis.map, g_emis.map, g_emis.w, g_emis.h, true) : nullptr;
        mi->setParameter("emissiveMap", em ? em : A->white, A->samp);
        mi->setParameter("heightMap", A->white, A->samp);
        Texture* ao = (g_surf.ao && g_surf.aw > 0 && g_surf.ah > 0)
            ? cached_rgb(g_surf.ao, g_surf.ao, g_surf.aw, g_surf.ah, false) : nullptr;
        mi->setParameter("aoMap", ao ? ao : A->white, A->samp);
        mi->setParameter("pom", float4{ 0.f, 0.f, ao ? 1.f : 0.f, 0.f });
    }
    gi_bind(mi);
    mi->setParameter("contact", A->contactParam);
    cloud_bind(mi);
    return mi;
}

MaterialInstance* unlit_mi(int r, int g, int b, int a, int front) {
    Material* mat = front ? A->unlitFront : A->unlit;
    MaterialInstance* mi = mat->createInstance();
    mi->setParameter("color", RgbaType::sRGB, float4{ r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f });
    return mi;
}

/* Selection hull: opaque so it sorts before the mesh it surrounds, front faces
   culled so only the enlarged back faces show, as a rim past the silhouette.
   A transparent hull draws after every opaque mesh and paints over its owner. */
MaterialInstance* hull_mi(int r, int g, int b) {
    MaterialInstance* mi = A->hull->createInstance();
    mi->setParameter("color", RgbaType::sRGB, float4{ r / 255.0f, g / 255.0f, b / 255.0f, 1.0f });
    return mi;
}

Texture* upload_rgb(const unsigned char* rgb, int w, int h, bool srgb, bool bottomUp) {
    if (!rgb || w < 1 || h < 1) return nullptr;
    auto* bytes = new std::vector<unsigned char>((size_t)w * h * 4);
    for (int y = 0; y < h; ++y) {
        int sy = bottomUp ? (h - 1 - y) : y;
        for (int x = 0; x < w; ++x) {
            const unsigned char* s = rgb + ((size_t)sy * w + x) * 3;
            unsigned char* d = bytes->data() + ((size_t)y * w + x) * 4;
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255;
        }
    }
    /* Without mips a tiled 2K map shimmers into speckle at grazing angles. */
    uint8_t levels = 1;
    for (int s = w > h ? w : h; s > 1; s >>= 1) ++levels;
    Texture* t = Texture::Builder()
        .width((uint32_t)w).height((uint32_t)h).levels(levels)
        .sampler(Texture::Sampler::SAMPLER_2D)
        .format(srgb ? Texture::InternalFormat::SRGB8_A8 : Texture::InternalFormat::RGBA8)
        .usage(Texture::Usage::DEFAULT | Texture::Usage::GEN_MIPMAPPABLE)
        .build(*A->engine);
    if (!t) { delete bytes; return nullptr; }
    t->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(
        bytes->data(), bytes->size(),
        Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, bytes));
    if (levels > 1) t->generateMipmaps(*A->engine);
    return t;
}

Texture* cached_rgb(const void* key, const unsigned char* rgb, int w, int h, bool srgb) {
    if (!key || !rgb) return nullptr;
    const uint64_t print = pic_print(rgb, (size_t)w * h * 3);
    auto it = A->textures.find(key);
    if (it != A->textures.end() && it->second.w == w && it->second.h == h && it->second.print == print) return it->second.tex;
    Texture* t = upload_rgb(rgb, w, h, srgb, true);
    if (!t) return nullptr;
    /* something drawn earlier this frame may still show the old one */
    if (it != A->textures.end() && it->second.tex) A->junkTex.push_back(it->second.tex);
    A->textures[key] = TexRec{ t, w, h, print };
    return t;
}

/* Roughness (R) and metallic (G) in one texture: the textured material
   would otherwise be over the 8 samplers it may have. A missing one is
   white, so its scalar factor is what you get. */
struct RmRec { Texture* tex; int w, h; uint64_t print; };
std::map<std::pair<const void*, const void*>, RmRec> g_rmTex;

Texture* cached_rough_metal(const unsigned char* rough, int rw, int rh,
                            const unsigned char* metal, int mw, int mh) {
    auto key = std::make_pair((const void*)rough, (const void*)metal);
    int w = rough ? rw : mw, h = rough ? rh : mh;
    const uint64_t print = pic_print(rough, (size_t)rw * rh * 3) * 31 + pic_print(metal, (size_t)mw * mh * 3);
    auto it = g_rmTex.find(key);
    if (it != g_rmTex.end() && it->second.w == w && it->second.h == h && it->second.print == print) return it->second.tex;
    std::vector<unsigned char> rgb((size_t)w * h * 3);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            unsigned char* d = rgb.data() + ((size_t)y * w + x) * 3;
            d[0] = rough ? rough[((size_t)y * w + x) * 3] : 255;
            if (metal) {
                int mx = std::min(mw - 1, x * mw / w), my = std::min(mh - 1, y * mh / h);
                d[1] = metal[((size_t)my * mw + mx) * 3];
            } else d[1] = 255;
            d[2] = 0;
        }
    Texture* t = upload_rgb(rgb.data(), w, h, false, true);
    if (!t) return nullptr;
    if (it != g_rmTex.end() && it->second.tex) A->junkTex.push_back(it->second.tex);
    g_rmTex[key] = RmRec{ t, w, h, print };
    return t;
}

static void apply_maps(MaterialInstance* mi,
                       const unsigned char* albedo, int aw, int ah,
                       const unsigned char* normal, int nw, int nh,
                       const unsigned char* metal, int mw, int mh,
                       const unsigned char* rough, int rw, int rh,
                       const unsigned char* height, int hw, int hh) {
    if (!mi) return;
    if (albedo && aw > 0 && ah > 0) {
        Texture* al = cached_rgb(albedo, albedo, aw, ah, true);
        if (al) mi->setParameter("albedo", al, A->samp);
    }
    if (normal && nw > 0 && nh > 0) {
        Texture* nt = cached_rgb(normal, normal, nw, nh, false);
        if (nt) mi->setParameter("normalMap", nt, A->samp);
    }
    bool hasR = rough && rw > 0 && rh > 0, hasM = metal && mw > 0 && mh > 0;
    if (hasR || hasM) {
        Texture* rm = cached_rough_metal(hasR ? rough : nullptr, rw, rh, hasM ? metal : nullptr, mw, mh);
        if (rm) mi->setParameter("roughMetalMap", rm, A->samp);
    }
    if (height && hw > 0 && hh > 0 && g_surf.depth > 0.f) {
        Texture* ht = cached_rgb(height, height, hw, hh, false);
        if (ht) {
            mi->setParameter("heightMap", ht, A->samp);
            mi->setParameter("pom", float4{ g_surf.depth, g_surf.shadow,
                                            (g_surf.ao && g_surf.aw > 0) ? 1.f : 0.f, 0.f });
        }
    }
}

/* This frame's water, for the next frame's materials (kCloudShader's
   esWaterAt): the four pools nearest the camera. */
void water_collect() {
    struct Pool { float dist; float4 v[5]; };
    std::vector<Pool> pools;
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - A->t0).count();
    float t = (float)std::fmod(secs, 3600.0);
    auto lin = [](float c) { float v = c / 255.f; return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
    for (const App::MirrorReq& m : A->mirrors) {
        if (!m.water) continue;
        float3 X{ m.xf[0].x, m.xf[0].y, m.xf[0].z };
        float3 Y{ m.xf[1].x, m.xf[1].y, m.xf[1].z };
        float3 c{ m.xf[3].x, m.xf[3].y, m.xf[3].z };
        float hx = std::max(length(X), 1e-4f), hy = std::max(length(Y), 1e-4f);
        float3 e{ (float)A->eye.x, (float)A->eye.y, (float)A->eye.z };
        float3 r = e - c;
        float u = std::max(std::fabs(dot(r, X / hx)) - hx, 0.f);
        float w = std::max(std::fabs(dot(r, Y / hy)) - hy, 0.f);
        float n = dot(r, normalize(cross(X, Y)));
        Pool p;
        p.dist = std::sqrt(u * u + w * w + n * n);
        /* caustics need waves to make them; still water keeps a little */
        float caus = m.caustic * (0.35f + 0.65f * m.wave);
        p.v[0] = float4{ c, m.depth };
        p.v[1] = float4{ X / (hx * hx), caus };
        p.v[2] = float4{ Y / (hy * hy), 2.3f / std::max(m.vis, 0.5f) };
        p.v[3] = float4{ lin(m.deep[0]), lin(m.deep[1]), lin(m.deep[2]),
                         std::fmod(t * (0.4f + 1.4f * m.speed), 3000.f) };
        /* waves and a wide foam line wet the shore higher */
        p.v[4] = float4{ m.wet ? 0.12f + 0.5f * m.wave + 0.3f * m.foamW : 0.f, 0, 0, 0 };
        pools.push_back(p);
    }
    std::sort(pools.begin(), pools.end(), [](const Pool& a, const Pool& b) { return a.dist < b.dist; });
    int n = std::min((int)pools.size(), 4);
    for (int i = 0; i < 20; ++i) g_water[i] = float4{ 0, 0, 0, 0 };
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < 5; ++k) g_water[i * 5 + k] = pools[i].v[k];
    g_waterT = float4{ t, (float)n, 0, 0 };
}

void destroy_frame() {
    if (!A || !A->engine) return;
    for (utils::Entity e : A->ents) {
        A->scene->remove(e);
        if (A->giScene) A->giScene->remove(e);
        A->engine->destroy(e);
        utils::EntityManager::get().destroy(e);
    }
    A->ents.clear();
    for (utils::Entity e : A->uiEnts) {
        if (A->uiScene) A->uiScene->remove(e);
        A->engine->destroy(e);
        utils::EntityManager::get().destroy(e);
    }
    A->uiEnts.clear();
    for (MaterialInstance* mi : A->mats) A->engine->destroy(mi);
    A->mats.clear();
    for (VertexBuffer* vb : A->dynVb) A->engine->destroy(vb);
    A->dynVb.clear();
    for (IndexBuffer* ib : A->dynIb) A->engine->destroy(ib);
    A->dynIb.clear();
    A->lines.clear();
    water_collect();
    A->mirrors.clear();
    A->sunCol[0] = A->sunCol[1] = A->sunCol[2] = 0.f;
    for (Texture* t : A->junkTex) A->engine->destroy(t);
    A->junkTex.clear();
}

void destroy_mesh(GpuMesh& m) {
    if (!A || !A->engine) return;
    if (m.vb) A->engine->destroy(m.vb);
    if (m.ib) A->engine->destroy(m.ib);
    m = {};
}

bool cache_mesh(GpuMesh& dst, const float* pos, const float* nrm, const float* uv, int count,
                const SkinPending* skin = nullptr) {
    if (dst.vb) return true;
    if (!pos || !nrm || count < 3) return false;
    std::vector<quatf> q;
    build_tangents(pos, nrm, uv, count, q);
    dst.vb = make_vb(pos, q.data(), uv, count, uv != nullptr, skin);
    dst.ib = make_ib((uint32_t)count);
    dst.count = (uint32_t)count;
    dst.lo = dst.hi = float3{ pos[0], pos[1], pos[2] };
    for (int i = 1; i < count; ++i) {
        float3 p{ pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2] };
        dst.lo = min(dst.lo, p);
        dst.hi = max(dst.hi, p);
    }
    if (!dst.vb || !dst.ib) {
        destroy_mesh(dst);
        return false;
    }
    return true;
}

void push8(std::vector<float>& v, float x, float y, float z, float nx, float ny, float nz, float u, float vv) {
    float s[8] = { x, y, z, nx, ny, nz, u, vv };
    v.insert(v.end(), s, s + 8);
}

static const float kBoxFace[6][4][3] = {
    { { .5f,-.5f,-.5f},{ .5f, .5f,-.5f},{ .5f, .5f, .5f},{ .5f,-.5f, .5f} },
    { {-.5f,-.5f, .5f},{-.5f, .5f, .5f},{-.5f, .5f,-.5f},{-.5f,-.5f,-.5f} },
    { {-.5f, .5f,-.5f},{-.5f, .5f, .5f},{ .5f, .5f, .5f},{ .5f, .5f,-.5f} },
    { {-.5f,-.5f, .5f},{-.5f,-.5f,-.5f},{ .5f,-.5f,-.5f},{ .5f,-.5f, .5f} },
    { {-.5f,-.5f, .5f},{ .5f,-.5f, .5f},{ .5f, .5f, .5f},{-.5f, .5f, .5f} },
    { { .5f,-.5f,-.5f},{-.5f,-.5f,-.5f},{-.5f, .5f,-.5f},{ .5f, .5f,-.5f} },
};
static const float kBoxNormal[6][3] = { {1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1} };
static const float kBoxUv[4][2] = { {0,0},{0,1},{1,1},{1,0} };
constexpr int kCylSides = 40;

void build_units() {
    std::vector<float> box, sphere, cyl;
    auto tri = [&](std::vector<float>& dst, const float* a, const float* b, const float* c) {
        push8(dst, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
        push8(dst, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
        push8(dst, c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7]);
    };
    for (int f = 0; f < 6; ++f) {
        float q[4][8];
        for (int i = 0; i < 4; ++i) {
            q[i][0] = kBoxFace[f][i][0]; q[i][1] = kBoxFace[f][i][1]; q[i][2] = kBoxFace[f][i][2];
            q[i][3] = kBoxNormal[f][0]; q[i][4] = kBoxNormal[f][1]; q[i][5] = kBoxNormal[f][2];
            /* the +Z and -Z faces run their first edge along x, so swap
               u and v there: every side face then has v up */
            q[i][6] = f >= 4 ? kBoxUv[i][1] : kBoxUv[i][0];
            q[i][7] = f >= 4 ? kBoxUv[i][0] : kBoxUv[i][1];
        }
        tri(box, q[0], q[1], q[2]);
        tri(box, q[0], q[2], q[3]);
    }
    const int SEG = 32, RING = 16;
    for (int j = 0; j < RING; ++j) {
        for (int i = 0; i < SEG; ++i) {
            float th0 = (float)j / RING * 3.14159265f;
            float th1 = (float)(j + 1) / RING * 3.14159265f;
            float ph0 = (float)i / SEG * 6.2831853f;
            float ph1 = (float)(i + 1) / SEG * 6.2831853f;
            auto at = [&](float th, float ph, float* o) {
                float x = std::sin(th) * std::cos(ph), y = std::cos(th), z = std::sin(th) * std::sin(ph);
                o[0] = x * .5f; o[1] = y * .5f; o[2] = z * .5f;
                o[3] = x; o[4] = y; o[5] = z;
                o[6] = ph / 6.2831853f; o[7] = 1.f - th / 3.14159265f;
            };
            float a[8], b[8], c[8], d[8];
            at(th0, ph0, a); at(th0, ph1, b); at(th1, ph1, c); at(th1, ph0, d);
            /* One cube face for the whole quad. Latitude-longitude UVs pinch
               every meridian into the pole, and blending the three faces
               smears the texture into stripes between them. */
            float fnx = a[3] + b[3] + c[3] + d[3];
            float fny = a[4] + b[4] + c[4] + d[4];
            float fnz = a[5] + b[5] + c[5] + d[5];
            float ax = std::fabs(fnx), ay = std::fabs(fny), az = std::fabs(fnz);
            auto putuv = [&](float* o) {
                if (ax >= ay && ax >= az) {
                    float s = fnx >= 0.f ? 1.f : -1.f;
                    o[6] = s * o[2] + 0.5f;
                    o[7] = o[1] + 0.5f;
                } else if (ay >= az) {
                    float s = fny >= 0.f ? 1.f : -1.f;
                    o[6] = o[0] + 0.5f;
                    o[7] = s * o[2] + 0.5f;
                } else {
                    float s = fnz >= 0.f ? 1.f : -1.f;
                    o[6] = s * o[0] + 0.5f;
                    o[7] = o[1] + 0.5f;
                }
            };
            putuv(a); putuv(b); putuv(c); putuv(d);
            tri(sphere, a, b, c);
            tri(sphere, a, c, d);
        }
    }
    const int CS = kCylSides;
    for (int i = 0; i < CS; ++i) {
        float a0 = (float)i / CS * 6.2831853f;
        float a1 = (float)(i + 1) / CS * 6.2831853f;
        float u0 = (float)i / CS, u1 = (float)(i + 1) / CS;
        float x0 = std::cos(a0), z0 = std::sin(a0), x1 = std::cos(a1), z1 = std::sin(a1);
        float p0[8] = { x0 * .5f, .5f, z0 * .5f, x0, 0, z0, u0, 1 };
        float p1[8] = { x0 * .5f, -.5f, z0 * .5f, x0, 0, z0, u0, 0 };
        float p2[8] = { x1 * .5f, .5f, z1 * .5f, x1, 0, z1, u1, 1 };
        float p3[8] = { x1 * .5f, -.5f, z1 * .5f, x1, 0, z1, u1, 0 };
        tri(cyl, p0, p2, p3);
        tri(cyl, p0, p3, p1);
    }
    for (int cap = 0; cap < 2; ++cap) {
        float y = cap == 0 ? .5f : -.5f;
        float ny = cap == 0 ? 1.f : -1.f;
        float center[8] = { 0, y, 0, 0, ny, 0, .5f, .5f };
        for (int i = 0; i < CS; ++i) {
            float a0 = (float)i / CS * 6.2831853f;
            float a1 = (float)(i + 1) / CS * 6.2831853f;
            float p0[8] = { std::cos(a0) * .5f, y, std::sin(a0) * .5f, 0, ny, 0,
                            std::cos(a0) * .5f + .5f, std::sin(a0) * .5f + .5f };
            float p1[8] = { std::cos(a1) * .5f, y, std::sin(a1) * .5f, 0, ny, 0,
                            std::cos(a1) * .5f + .5f, std::sin(a1) * .5f + .5f };
            if (cap == 0) tri(cyl, center, p1, p0);
            else tri(cyl, center, p0, p1);
        }
    }
    auto split = [](const std::vector<float>& src, std::vector<float>& p, std::vector<float>& n, std::vector<float>& uv) {
        int nv = (int)src.size() / 8;
        p.resize((size_t)nv * 3);
        n.resize((size_t)nv * 3);
        uv.resize((size_t)nv * 2);
        for (int i = 0; i < nv; ++i) {
            p[i * 3] = src[i * 8]; p[i * 3 + 1] = src[i * 8 + 1]; p[i * 3 + 2] = src[i * 8 + 2];
            n[i * 3] = src[i * 8 + 3]; n[i * 3 + 1] = src[i * 8 + 4]; n[i * 3 + 2] = src[i * 8 + 5];
            uv[i * 2] = src[i * 8 + 6]; uv[i * 2 + 1] = src[i * 8 + 7];
        }
    };
    std::vector<float> p, n, uv;
    split(box, p, n, uv); cache_mesh(A->unit[1], p.data(), n.data(), uv.data(), (int)p.size() / 3);
    split(sphere, p, n, uv); cache_mesh(A->unit[2], p.data(), n.data(), uv.data(), (int)p.size() / 3);
    split(cyl, p, n, uv); cache_mesh(A->unit[3], p.data(), n.data(), uv.data(), (int)p.size() / 3);
}

void flush_lines() {
    if (A->lines.empty() || !A->unlit) return;
    /* Depth lives in the high half. Alpha 255 already sets bit 31 of the color
       word, so packing depth there made every shaft depth-tested and the ones
       inside a mesh vanished. */
    std::unordered_map<uint64_t, std::vector<float>> groups;
    for (const LineRec& L : A->lines) {
        uint64_t key = ((uint32_t)L.r) | ((uint32_t)L.g << 8) | ((uint32_t)L.bcol << 16)
            | ((uint32_t)L.alpha << 24);
        if (L.depth) key |= (uint64_t)1 << 32;
        auto& v = groups[key];
        v.insert(v.end(), L.a, L.a + 3);
        v.insert(v.end(), L.b, L.b + 3);
    }
    for (auto& kv : groups) {
        const std::vector<float>& pos = kv.second;
        int n = (int)pos.size() / 3;
        if (n < 2) continue;
        VertexBuffer* vb = make_pos_vb(pos.data(), n);
        IndexBuffer* ib = make_ib((uint32_t)n);
        if (!vb || !ib) {
            if (vb) A->engine->destroy(vb);
            if (ib) A->engine->destroy(ib);
            continue;
        }
        uint32_t rgba = (uint32_t)kv.first;
        int front = (kv.first & ((uint64_t)1 << 32)) ? 0 : 1;
        MaterialInstance* mi = unlit_mi(rgba & 255, (rgba >> 8) & 255, (rgba >> 16) & 255, (rgba >> 24) & 255, front);
        auto& em = utils::EntityManager::get();
        utils::Entity e = em.create();
        A->engine->getTransformManager().create(e, {}, mat4f());
        RenderableManager::Builder(1)
            .boundingBox({ { -1, -1, -1 }, { 1, 1, 1 } })
            .material(0, mi)
            .geometry(0, RenderableManager::PrimitiveType::LINES, vb, ib, 0, (uint32_t)n)
            .culling(false)
            .castShadows(false)
            .receiveShadows(false)
            .priority(front ? 7 : 6)
            .layerMask(0xFF, 2)
            .build(*A->engine, e);
        A->scene->addEntity(e);
        track_entity(e);
        A->mats.push_back(mi);
        A->dynVb.push_back(vb);
        A->dynIb.push_back(ib);
    }
    A->lines.clear();
}

/* The film grain of every part, over the 3D picture and under the interface. */
void draw_grain() {
    if (A->grain.empty() || !A->grainMat || !A->uiScene) { A->grain.clear(); return; }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const float t = (float)std::fmod(std::floor(secs * 24.0), 997.0);
    for (const App::Grain& g : A->grain) {
        struct V { float p[3]; float u, v; };
        auto* heap = new std::vector<unsigned char>(6 * sizeof(V));
        auto* v = reinterpret_cast<V*>(heap->data());
        static const int at[6][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };
        for (int i = 0; i < 6; ++i)
            v[i] = { { at[i][0] ? g.x1 : g.x0, at[i][1] ? g.y1 : g.y0, 0.f }, at[i][0] * g.cells[0], at[i][1] * g.cells[1] };
        VertexBuffer* vb = VertexBuffer::Builder()
            .vertexCount(6).bufferCount(1)
            .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, sizeof(V))
            .attribute(VertexAttribute::UV0, 0, VertexBuffer::AttributeType::FLOAT2, 12, sizeof(V))
            .build(*A->engine);
        IndexBuffer* ib = make_ib(6);
        vb->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(heap->data(), heap->size(), free_buf, heap));
        MaterialInstance* mi = A->grainMat->createInstance();
        mi->setParameter("grain", float2{ t, g.amount * 0.34f });
        auto& em = utils::EntityManager::get();
        utils::Entity e = em.create();
        A->engine->getTransformManager().create(e, {}, mat4f());
        RenderableManager::Builder(1)
            .boundingBox({ { -1, -1, -1 }, { 1, 1, 1 } })
            .material(0, mi)
            .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, vb, ib, 0, 6)
            .culling(false).castShadows(false).receiveShadows(false)
            .priority(0)
            .build(*A->engine, e);
        A->uiScene->addEntity(e);
        A->uiEnts.push_back(e);
        A->mats.push_back(mi);
        A->dynVb.push_back(vb);
        A->dynIb.push_back(ib);
    }
    A->grain.clear();
}

void draw_overlay() {
    if (!A->haveOverlay || !A->ovTex || !A->overlayMat) return;
    float pos[18] = {
        -1, -1, 0,  1, -1, 0,  1, 1, 0,
        -1, -1, 0,  1, 1, 0,  -1, 1, 0
    };
    /* Materials flip V (filamat flipUV), so v = 1 at the top reads row 0,
       the top row of the HUD image. */
    float uv[12] = { 0, 0,  1, 0,  1, 1,  0, 0,  1, 1,  0, 1 };
    struct V { float p[3]; float u, v; };
    auto* heap = new std::vector<unsigned char>(6 * sizeof(V));
    auto* v = reinterpret_cast<V*>(heap->data());
    for (int i = 0; i < 6; ++i) {
        v[i].p[0] = pos[i * 3]; v[i].p[1] = pos[i * 3 + 1]; v[i].p[2] = pos[i * 3 + 2];
        v[i].u = uv[i * 2]; v[i].v = uv[i * 2 + 1];
    }
    VertexBuffer* vb = VertexBuffer::Builder()
        .vertexCount(6).bufferCount(1)
        .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, sizeof(V))
        .attribute(VertexAttribute::UV0, 0, VertexBuffer::AttributeType::FLOAT2, 12, sizeof(V))
        .build(*A->engine);
    IndexBuffer* ib = make_ib(6);
    if (!vb || !ib) {
        delete heap;
        if (vb) A->engine->destroy(vb);
        if (ib) A->engine->destroy(ib);
        return;
    }
    vb->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(
        heap->data(), heap->size(), free_buf, heap));
    MaterialInstance* mi = A->overlayMat->createInstance();
    mi->setParameter("image", A->ovTex, A->sampEdge);
    auto& em = utils::EntityManager::get();
    utils::Entity e = em.create();
    A->engine->getTransformManager().create(e, {}, mat4f());
    RenderableManager::Builder(1)
        .boundingBox({ { -1, -1, -1 }, { 1, 1, 1 } })
        .material(0, mi)
        .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, vb, ib, 0, 6)
        .culling(false)
        .castShadows(false)
        .receiveShadows(false)
        .priority(7)
        .build(*A->engine, e);
    if (A->uiScene) {
        A->uiScene->addEntity(e);
        A->uiEnts.push_back(e);
    } else {
        A->scene->addEntity(e);
        track_entity(e);
    }
    A->mats.push_back(mi);
    A->dynVb.push_back(vb);
    A->dynIb.push_back(ib);
}

float lin(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

} // namespace

namespace {

constexpr int kProbeDelay = 20;     /* frames after a load, so the sky and textures arrive first */
constexpr uint32_t kProbeSize = 256;

uint8_t mip_levels(uint32_t s) {
    uint8_t n = 1;
    while (s > 1) { s >>= 1; ++n; }
    return n;
}

/* Six RGBA8 faces, top row first, already sized s x s. */
Texture* upload_cube(std::vector<unsigned char>* faces[6], uint32_t s, bool mips) {
    uint8_t levels = mips ? mip_levels(s) : 1;
    Texture* t = Texture::Builder()
        .width(s).height(s).levels(levels)
        .sampler(Texture::Sampler::SAMPLER_CUBEMAP)
        .format(Texture::InternalFormat::SRGB8_A8)
        .usage(Texture::Usage::DEFAULT | Texture::Usage::GEN_MIPMAPPABLE)
        .build(*A->engine);
    if (!t) {
        for (int f = 0; f < 6; ++f) delete faces[f];
        return nullptr;
    }
    for (int f = 0; f < 6; ++f) {
        t->setImage(*A->engine, 0, 0, 0, (uint32_t)f, s, s, 1,
            Texture::PixelBufferDescriptor(faces[f]->data(), faces[f]->size(),
                Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, faces[f]));
    }
    if (levels > 1) t->generateMipmaps(*A->engine);
    return t;
}

/* The sky's faces, box-filtered down to at most 256 and mipmapped, so rough
   surfaces get a blurrier sky. Rows flip the same way as the skybox upload. */
void build_sky_refl(const unsigned char* const faces[6], int w, int h) {
    if (A->skyRefl) { A->deadTex.push_back(A->skyRefl); A->skyRefl = nullptr; }
    if (w != h || w < 1) return;
    int f = 1;
    while (w / f > (int)kProbeSize) f *= 2;
    uint32_t s = (uint32_t)(w / f);
    if (s < 1) return;
    std::vector<unsigned char>* out[6];
    for (int face = 0; face < 6; ++face) {
        out[face] = new std::vector<unsigned char>((size_t)s * s * 4);
        for (uint32_t y = 0; y < s; ++y) {
            for (uint32_t x = 0; x < s; ++x) {
                int acc[3] = { 0, 0, 0 };
                for (int yy = 0; yy < f; ++yy) {
                    int sy = h - 1 - (int)(y * f + yy);
                    const unsigned char* row = faces[face] + (size_t)sy * w * 3;
                    for (int xx = 0; xx < f; ++xx) {
                        const unsigned char* px = row + (size_t)(x * f + xx) * 3;
                        acc[0] += px[0]; acc[1] += px[1]; acc[2] += px[2];
                    }
                }
                unsigned char* d = out[face]->data() + ((size_t)y * s + x) * 4;
                int n = f * f;
                d[0] = (unsigned char)(acc[0] / n);
                d[1] = (unsigned char)(acc[1] / n);
                d[2] = (unsigned char)(acc[2] / n);
                d[3] = 255;
            }
        }
    }
    A->skyRefl = upload_cube(out, s, true);
}

/* What shiny surfaces reflect: the probe, else the sky when that is on.
   Called by fb_ambient after the old light is gone. */
Texture* refl_source() {
    if (A->probeOn && A->probeTex) return A->probeTex;
    if (!A->reflSky) return nullptr;
    if (A->sky && A->skyTex) return A->skyRefl;
    int key = A->clear8[0] | (A->clear8[1] << 8) | (A->clear8[2] << 16);
    if (!A->clearRefl || key != A->clearReflKey) {
        if (A->clearRefl) A->engine->destroy(A->clearRefl);
        std::vector<unsigned char>* faces[6];
        for (int f = 0; f < 6; ++f) {
            faces[f] = new std::vector<unsigned char>(4 * 4 * 4);
            for (int i = 0; i < 16; ++i) {
                (*faces[f])[i * 4] = A->clear8[0];
                (*faces[f])[i * 4 + 1] = A->clear8[1];
                (*faces[f])[i * 4 + 2] = A->clear8[2];
                (*faces[f])[i * 4 + 3] = 255;
            }
        }
        A->clearRefl = upload_cube(faces, 4, false);
        A->clearReflKey = key;
    }
    return A->clearRefl;
}

void view_like_main(View* v) {
    v->setScene(A->scene);
    v->setPostProcessingEnabled(false);
    v->setVisibleLayers(0xFF, 0x1);
    v->setShadowingEnabled(A->shadows != 0);
    v->setFogOptions(A->fog);
#ifdef __EMSCRIPTEN__
    v->setShadowType(A->view->getShadowType());   /* the main view's programs do for it too */
#endif
}

/* Six 90-degree views from the probe into one HDR cubemap. Each face uses
   the GL cube convention (+X looks down +x with -y up, and so on). */
void probe_capture() {
    const uint32_t S = kProbeSize;
    Texture* tex = Texture::Builder()
        .width(S).height(S).levels(mip_levels(S))
        .sampler(Texture::Sampler::SAMPLER_CUBEMAP)
        .format(Texture::InternalFormat::RGBA16F)
        .usage(Texture::Usage::COLOR_ATTACHMENT | Texture::Usage::SAMPLEABLE | Texture::Usage::GEN_MIPMAPPABLE)
        .build(*A->engine);
    if (!tex) return;
    if (!A->probeDepth) {
        A->probeDepth = Texture::Builder()
            .width(S).height(S).levels(1)
            .sampler(Texture::Sampler::SAMPLER_2D)
            .format(Texture::InternalFormat::DEPTH24)
            .usage(Texture::Usage::DEPTH_ATTACHMENT)
            .build(*A->engine);
        if (!A->probeDepth) { A->engine->destroy(tex); return; }
    }
    static const double kDir[6][6] = {
        {  1, 0, 0,   0, -1, 0 },
        { -1, 0, 0,   0, -1, 0 },
        {  0, 1, 0,   0, 0, 1 },
        {  0, -1, 0,  0, 0, -1 },
        {  0, 0, 1,   0, -1, 0 },
        {  0, 0, -1,  0, -1, 0 },
    };
    double3 pos{ A->probePos[0], A->probePos[1], A->probePos[2] };
    for (int f = 0; f < 6; ++f) {
        if (!A->probeView[f]) {
            A->probeCamEnt[f] = utils::EntityManager::get().create();
            A->probeCam[f] = A->engine->createCamera(A->probeCamEnt[f]);
            A->probeView[f] = A->engine->createView();
            A->probeView[f]->setCamera(A->probeCam[f]);
        }
        View* v = A->probeView[f];
        Camera* c = A->probeCam[f];
        view_like_main(v);
        v->setViewport({ 0, 0, S, S });
        c->setExposure(8.0f, 1.0f / 125.0f, 100.0f);
        c->setProjection(90.0, 1.0, (double)A->camNear, (double)A->camFar, Camera::Fov::VERTICAL);
        double3 dir{ kDir[f][0], kDir[f][1], kDir[f][2] };
        double3 up{ kDir[f][3], kDir[f][4], kDir[f][5] };
        c->lookAt(pos, pos + dir, up);
        A->probeRT[f] = RenderTarget::Builder()
            .texture(RenderTarget::AttachmentPoint::COLOR0, tex)
            .face(RenderTarget::AttachmentPoint::COLOR0, (Texture::CubemapFace)f)
            .mipLevel(RenderTarget::AttachmentPoint::COLOR0, 0)
            .texture(RenderTarget::AttachmentPoint::DEPTH, A->probeDepth)
            .build(*A->engine);
        v->setRenderTarget(A->probeRT[f]);
        A->renderer->render(v);
    }
    A->probeNext = tex;
}

/* After endFrame: blur the capture down its mips and free the targets. */
void probe_finish() {
    for (int f = 0; f < 6; ++f) {
        if (A->probeView[f]) A->probeView[f]->setRenderTarget(nullptr);
        if (A->probeRT[f]) { A->engine->destroy(A->probeRT[f]); A->probeRT[f] = nullptr; }
    }
    if (A->probeNext) A->probeNext->generateMipmaps(*A->engine);
}

double sgn(double v) { return v > 0 ? 1.0 : (v < 0 ? -1.0 : 0.0); }

int mirror_levels(int w, int h) { return std::clamp((int)std::log2((float)std::max(std::min(w, h), 1)), 1, 6); }

/* mips: water blurs its reflection with them */
void mirror_slot_size(App::MirrorSlot& s, int w, int h) {
    if (s.rt && s.w == w && s.h == h) return;
    if (s.view) s.view->setRenderTarget(nullptr);
    if (s.rt) A->engine->destroy(s.rt);
    if (s.color) A->engine->destroy(s.color);
    if (s.depth) A->engine->destroy(s.depth);
    s.rt = nullptr; s.color = nullptr; s.depth = nullptr;
    s.w = s.h = 0;
    s.color = Texture::Builder()
        .width((uint32_t)w).height((uint32_t)h).levels((uint8_t)mirror_levels(w, h))
        .sampler(Texture::Sampler::SAMPLER_2D)
        .format(Texture::InternalFormat::RGBA16F)
        .usage(Texture::Usage::COLOR_ATTACHMENT | Texture::Usage::SAMPLEABLE | Texture::Usage::GEN_MIPMAPPABLE)
        .build(*A->engine);
    s.depth = Texture::Builder()
        .width((uint32_t)w).height((uint32_t)h).levels(1)
        .sampler(Texture::Sampler::SAMPLER_2D)
        .format(Texture::InternalFormat::DEPTH24)
        .usage(Texture::Usage::DEPTH_ATTACHMENT)
        .build(*A->engine);
    if (!s.color || !s.depth) return;
    s.rt = RenderTarget::Builder()
        .texture(RenderTarget::AttachmentPoint::COLOR0, s.color)
        .texture(RenderTarget::AttachmentPoint::DEPTH, s.depth)
        .build(*A->engine);
    s.w = w;
    s.h = h;
}

/* Glass that has no reflection view of its own: polished metal, so it
   still shows the sky or probe. */
void mirror_fallback(const App::MirrorReq& m) {
    if (!A->quad.vb) return;
    MaterialInstance* mi = lit_mi(m.r, m.g, m.b, 255, 0);
    mi->setParameter("roughness", 0.05f);
    mi->setParameter("metallic", 1.0f);
    add_mesh(A->quad.vb, A->quad.ib, A->quad.count, m.xf, mi, 0, 4, true, 4);
}

/* Adds a water surface (layer 4, so no reflection view sees it). refl is
   the live reflection of its plane, or nullptr to reflect a flat sky. */
void water_draw(const App::MirrorReq& m, Texture* refl) {
    if (!A->waterMat || !A->grid.vb || !water_textures()) {
        if (!A->quad.vb) return;
        int a = 255 - (int)(m.clarity * 150.f);
        MaterialInstance* mi = lit_mi(m.r, m.g, m.b, a, 0);
        mi->setParameter("roughness", 0.08f);
        mi->setParameter("metallic", 0.0f);
        add_mesh(A->quad.vb, A->quad.ib, A->quad.count, m.xf, mi, 0, 4, true, 4);
        return;
    }
    float3 X{ m.xf[0].x, m.xf[0].y, m.xf[0].z };
    float3 Y{ m.xf[1].x, m.xf[1].y, m.xf[1].z };
    float hx = std::max(length(X), 1e-4f), hy = std::max(length(Y), 1e-4f);
    float3 N = normalize(cross(X, Y));
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - A->t0).count();
    float t = m.time >= 0.f ? m.time : (float)std::fmod(secs, 3600.0);
    float fr = m.flowDeg * 0.017453293f;
    auto lin = [](int c) { float v = c / 255.f; return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
    MaterialInstance* mi = A->waterMat->createInstance();
    mi->setParameter("image", refl ? refl : A->black, TextureSampler(TextureSampler::MinFilter::LINEAR_MIPMAP_LINEAR,
        TextureSampler::MagFilter::LINEAR, TextureSampler::WrapMode::CLAMP_TO_EDGE));
    TextureSampler rep(TextureSampler::MinFilter::LINEAR_MIPMAP_LINEAR, TextureSampler::MagFilter::LINEAR,
                       TextureSampler::WrapMode::REPEAT);
    rep.setAnisotropy(2.f);
    mi->setParameter("ripTex", g_wtex.rip, rep);
    mi->setParameter("foamTex", g_wtex.foam, rep);
    mi->setParameter("time", t);
    mi->setParameter("halfSize", float2{ hx, hy });
    mi->setParameter("axisX", X / hx);
    mi->setParameter("axisY", Y / hy);
    mi->setParameter("axisN", N);
    /* amplitude (units), speed, ripple strength, grid cell (units) */
    mi->setParameter("wave", float4{ m.wave * 0.6f, 0.2f + 1.6f * m.speed, 0.12f + 0.88f * m.wave,
                                     2.f * std::max(hx, hy) / 128.f });
    mi->setParameter("flow", float4{ std::cos(fr), std::sin(fr), m.flow * 3.f, m.clarity });
    mi->setParameter("tint", float4{ lin(m.r), lin(m.g), lin(m.b), 1.f });
    mi->setParameter("sky", float4{ lin(A->clear8[0]), lin(A->clear8[1]), lin(A->clear8[2]), 1.f });
    mi->setParameter("sunDir", float4{ A->sunDir[0], A->sunDir[1], A->sunDir[2], 0.f });
    mi->setParameter("sunCol", float4{ A->sunCol[0], A->sunCol[1], A->sunCol[2], 0.f });
    mi->setParameter("hasRefl", refl ? 1.f : 0.f);
    mi->setParameter("deep", float4{ lin((int)m.deep[0]), lin((int)m.deep[1]), lin((int)m.deep[2]),
                                     2.3f / std::max(m.vis, 0.5f) });
    mi->setParameter("look", float4{ m.caustic, m.bend, m.depth, 0.f });
    mi->setParameter("foam", float4{ m.foam, std::max(m.foamW, 0.02f), 0.f, 0.f });
    mi->setParameter("ocShore", m.shore ? m.shore : A->white, A->sampSprite);
    {
        float4 rv[48] = {};
        for (int i = 0; i < m.nRip && i < 24; ++i) {
            const float* r = m.rip + i * 8;
            rv[i * 2] = float4{ r[0], r[1], r[2], r[3] };
            rv[i * 2 + 1] = float4{ r[4], r[5], r[6], r[7] };
        }
        mi->setParameter("rip", rv, 48);
        mi->setParameter("ripInfo", float4{ (float)m.nRip, m.rain, m.ripAmt, m.splAmt });
    }
    bool ocean = m.ocean && m.nWaves > 0 && A->oceanMesh.vb;
    mat4f xf = m.xf;
    if (ocean) {
        float4 wv[20] = {};
        float amp = 0.f;
        for (int i = 0; i < m.nWaves && i < 10; ++i) {
            const float* w = m.waves + i * 8;
            wv[i * 2] = float4{ w[0], w[1], w[2], w[3] };
            wv[i * 2 + 1] = float4{ w[4], w[5], w[6], w[7] };
            amp += std::fabs(w[4]) * (1.f + std::fabs(w[5]));
        }
        mi->setParameter("ocWaves", wv, 20);
        /* the rings centre on the point under the eye (kept on the surface)
           and reach the far corner; the first ring is finer the lower the eye */
        float3 O{ m.xf[3].x, m.xf[3].y, m.xf[3].z };
        float3 e{ (float)A->eye.x, (float)A->eye.y, (float)A->eye.z };
        float3 r = e - O;
        float cx = std::clamp(dot(r, X / hx), -hx, hx);
        float cy = std::clamp(dot(r, Y / hy), -hy, hy);
        float hgt = std::fabs(dot(r, N));
        float far = 0.f;
        for (int c = 0; c < 4; ++c) {
            float dx = ((c & 1) ? hx : -hx) - cx, dy = ((c & 2) ? hy : -hy) - cy;
            far = std::max(far, std::sqrt(dx * dx + dy * dy));
        }
        float r0 = std::clamp(hgt * 0.3f, 0.3f, 50.f);
        float lnK = std::log(far / r0 + 1.f) + 1e-3f;
        /* the mesh box must hold the highest crest and deepest trough */
        float zs = std::max(1.f, amp * 1.3f + 0.5f);
        xf[2] = xf[2] * zs;
        mi->setParameter("ocean", float4{ 1.f, m.Lp, r0, lnK });
        mi->setParameter("ocCam", float4{ cx, cy, zs, m.qTot });
    } else {
        mi->setParameter("ocean", float4{ 0.f, 30.f, 1.f, 1.f });
        mi->setParameter("ocCam", float4{ 0.f, 0.f, 1.f, 0.5f });
    }
    /* unlit: no shadows to take, and as a receiver it would stretch the
       sun's shadow map */
    g_noReceive = true;
    if (ocean) add_mesh(A->oceanMesh.vb, A->oceanMesh.ib, A->oceanMesh.count, xf, mi, 0, 4, true, 4);
    else add_mesh(A->grid.vb, A->grid.ib, A->grid.count, xf, mi, 0, 4, true, 4);
}

/* Picks the mirrors to render this frame and adds their glass to the scene.
   Each chosen mirror gets a camera reflected in its plane, with the near
   plane bent onto the glass (Lengyel's oblique projection) so nothing
   behind the mirror leaks into the reflection. */
void mirror_prepare() {
    for (auto& s : A->mslot) s.used = false;
    if (A->mirrors.empty()) return;
    const double nearZ = A->camNear, farZ = A->camFar;
    mat4 P = Camera::projection(Camera::Fov::VERTICAL, A->fov, A->aspect, nearZ, farZ);
    mat4 VP = P * A->camera->getViewMatrix();
    struct Cand { int i; double dist; double3 p, n; };
    std::vector<Cand> cands;
    for (int i = 0; i < (int)A->mirrors.size(); ++i) {
        const mat4f& xf = A->mirrors[i].xf;
        double3 X{ xf[0].x, xf[0].y, xf[0].z };
        double3 Y{ xf[1].x, xf[1].y, xf[1].z };
        double3 p{ xf[3].x, xf[3].y, xf[3].z };
        double3 n = cross(X, Y);
        double nl = length(n);
        if (nl < 1e-9) continue;
        n = n / nl;
        bool water = A->mirrors[i].water != 0;
        if (dot(A->eye - p, n) <= 1e-3) {           /* seen from behind: no glass */
            if (water) water_draw(A->mirrors[i], nullptr);   /* from under the water */
            continue;
        }
        int out[5] = { 0, 0, 0, 0, 0 };
        for (int k = 0; k < 4; ++k) {
            double3 c = p + X * ((k & 1) ? 1.0 : -1.0) + Y * ((k & 2) ? 1.0 : -1.0);
            double4 q = VP * double4{ c, 1.0 };
            if (q.x < -q.w) ++out[0];
            if (q.x > q.w) ++out[1];
            if (q.y < -q.w) ++out[2];
            if (q.y > q.w) ++out[3];
            if (q.w <= 0) ++out[4];
        }
        bool hidden = false;
        for (int k = 0; k < 5; ++k) if (out[k] == 4) hidden = true;
        if (hidden) continue;
        /* A big lake is near when the camera is just above it, even far
           from its middle. */
        double dist = length(A->eye - p);
        if (water) dist = std::min(dist, dot(A->eye - p, n));
        cands.push_back({ i, dist, p, n });
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.dist < b.dist; });
    int used = 0;
    for (const Cand& c : cands) {
        const App::MirrorReq& m = A->mirrors[c.i];
        auto fallback = [&]() { if (m.water) water_draw(m, nullptr); else mirror_fallback(m); };
        if (used >= 4 || !A->mirrorMat || !A->quad.vb) { fallback(); continue; }
        App::MirrorSlot& s = A->mslot[used];
        /* ripples blur what water reflects: a quarter of the pixels is plenty */
        int mw = m.water ? std::max(A->width / 2, 1) : A->width;
        int mh = m.water ? std::max(A->height / 2, 1) : A->height;
        mirror_slot_size(s, mw, mh);
        if (!s.rt) { fallback(); continue; }
        if (!s.view) {
            s.camEnt = utils::EntityManager::get().create();
            s.cam = A->engine->createCamera(s.camEnt);
            s.view = A->engine->createView();
            s.view->setCamera(s.cam);
        }
        view_like_main(s.view);
        /* ripples hide what shadows do to a reflection, and they cost as much
           as the whole view's own */
        if (m.water) s.view->setShadowingEnabled(false);
        s.view->setViewport({ 0, 0, (uint32_t)mw, (uint32_t)mh });
        s.view->setRenderTarget(s.rt);
        s.cam->setExposure(8.0f, 1.0f / 125.0f, 100.0f);
        auto reflP = [&](double3 v) { return v - c.n * (2.0 * dot(v - c.p, c.n)); };
        auto reflD = [&](double3 v) { return v - c.n * (2.0 * dot(v, c.n)); };
        s.cam->lookAt(reflP(A->eye), reflP(A->target), reflD(A->up));
        /* Clip plane a hair in front of the glass, so the mirror's own frame
           does not speckle the edge of the reflection. */
        double3 onGlass = c.p + c.n * 0.002;
        double4 Cw{ c.n, -dot(c.n, onGlass) };
        mat4 Vr = s.cam->getViewMatrix();
        double4 Cv = transpose(inverse(Vr)) * Cw;
        mat4 Po = P;
        double4 q{ (sgn(Cv.x) + Po[2][0]) / Po[0][0], (sgn(Cv.y) + Po[2][1]) / Po[1][1],
                   -1.0, (1.0 + Po[2][2]) / Po[3][2] };
        double denom = dot(Cv, q);
        if (std::fabs(denom) > 1e-12) {
            double4 cc = Cv * (2.0 / denom);
            Po[0][2] = cc.x;
            Po[1][2] = cc.y;
            Po[2][2] = cc.z + 1.0;
            Po[3][2] = cc.w;
        }
        s.cam->setCustomProjection(Po, P, nearZ, farZ);
        s.used = true;
        s.blur = m.water != 0;
        ++used;
        if (m.water) { water_draw(m, s.color); continue; }
        MaterialInstance* mi = A->mirrorMat->createInstance();
        mi->setParameter("image", s.color, A->sampSprite);
        mi->setParameter("color", RgbaType::sRGB, float4{ m.r / 255.f, m.g / 255.f, m.b / 255.f, 1.f });
        add_mesh(A->quad.vb, A->quad.ib, A->quad.count, m.xf, mi, 0, 4, true, 4);
    }
}

void refl_shutdown() {
    for (Texture* t : A->deadTex) A->engine->destroy(t);
    A->deadTex.clear();
    Texture* ts[] = { A->skyRefl, A->clearRefl, A->probeTex, A->probeNext, A->probeDepth };
    for (Texture* t : ts) if (t) A->engine->destroy(t);
    A->skyRefl = A->clearRefl = A->probeTex = A->probeNext = A->probeDepth = nullptr;
    for (int f = 0; f < 6; ++f) {
        if (A->probeRT[f]) A->engine->destroy(A->probeRT[f]);
        if (A->probeView[f]) A->engine->destroy(A->probeView[f]);
        if (A->probeCam[f]) {
            A->engine->destroyCameraComponent(A->probeCamEnt[f]);
            utils::EntityManager::get().destroy(A->probeCamEnt[f]);
        }
        A->probeRT[f] = nullptr; A->probeView[f] = nullptr; A->probeCam[f] = nullptr;
    }
    for (auto& s : A->mslot) {
        if (s.view) { s.view->setRenderTarget(nullptr); A->engine->destroy(s.view); }
        if (s.rt) A->engine->destroy(s.rt);
        if (s.color) A->engine->destroy(s.color);
        if (s.depth) A->engine->destroy(s.depth);
        if (s.cam) {
            A->engine->destroyCameraComponent(s.camEnt);
            utils::EntityManager::get().destroy(s.camEnt);
        }
        s = App::MirrorSlot{};
    }
}

#include "filament_scatter.inl"
#include "filament_trees.inl"
#include "filament_gi.inl"
#include "filament_vertex.inl"
#include "filament_vfog.inl"
#include "filament_bounce.inl"
#include "filament_trail.inl"
#include "filament_fx.inl"
#include "filament_terrain.inl"
#include "filament_plants.inl"
#include "filament_sky.inl"
#include "filament_glass.inl"

} // namespace

extern "C" void fb_sky_live(const float* p, int n) {
    if (!A || !A->engine || !A->scene) return;
    sky_live_frame(p, n);
}

/* The weather on surfaces: 16 numbers (see esWeatherApply) and the
   shelter map, occN x occN RGB, sent again only when rev changes. */
extern "C" void fb_weather(const float* p, int n, const unsigned char* occ, int occN, unsigned rev) {
    if (!A || !A->engine) return;
    float v[16] = {};
    for (int i = 0; i < 16 && i < n && p; ++i) v[i] = p[i];
    for (int i = 0; i < 4; ++i) g_wthr[i] = float4{ v[i * 4], v[i * 4 + 1], v[i * 4 + 2], v[i * 4 + 3] };
    if (!occ || occN < 1 || rev == g_rainOccRev) return;
    g_rainOccRev = rev;
    if (g_rainOcc && g_rainOccN != occN) { A->engine->destroy(g_rainOcc); g_rainOcc = nullptr; }
    if (!g_rainOcc) {
        g_rainOcc = Texture::Builder()
            .width((uint32_t)occN).height((uint32_t)occN).levels(1)
            .sampler(Texture::Sampler::SAMPLER_2D)
            .format(Texture::InternalFormat::RGBA8)
            .build(*A->engine);
        g_rainOccN = occN;
        if (!g_rainOcc) return;
    }
    auto* bytes = new std::vector<unsigned char>((size_t)occN * occN * 4);
    for (size_t k = 0; k < (size_t)occN * occN; ++k) {
        (*bytes)[k * 4] = occ[k * 3];
        (*bytes)[k * 4 + 1] = occ[k * 3 + 1];
        (*bytes)[k * 4 + 2] = occ[k * 3 + 2];
        (*bytes)[k * 4 + 3] = 255;
    }
    g_rainOcc->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(
        bytes->data(), bytes->size(), Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, bytes));
}

/* The next mapped draw: how deep its height map looks (in texture
   repeats, 0 flat) and how much it shadows itself, and an AO map that
   darkens only the light from the sky and the room. */
/* Glass for this frame: see filament_bridge.h. */
extern "C" void fb_glass(int id, int kind, const float* pos, const float* nrm, int count, const float xform[16],
                         int r, int g, int b, const float* p, int np,
                         const unsigned char* crack, int cn, unsigned rev) {
    glass_submit(id, kind, pos, nrm, count, xform, r, g, b, p, np, crack, cn, rev);
}

extern "C" void fb_skin(const unsigned short* joints, const float* weights, const float* matrices, int n) {
    g_skin.jo = joints;
    g_skin.we = weights;
    g_skin.mats = matrices;
    g_skin.n = n;
}

extern "C" void fb_mat_surface(float depth, float shadow, const unsigned char* ao, int aw, int ah) {
    g_surf.depth = depth < 0.f ? 0.f : (depth > 0.2f ? 0.2f : depth);
    g_surf.shadow = shadow < 0.f ? 0.f : (shadow > 1.f ? 1.f : shadow);
    g_surf.ao = ao;
    g_surf.aw = ao ? aw : 0;
    g_surf.ah = ao ? ah : 0;
}

extern "C" void fb_mat_params(float roughness, float metallic, float bump, float tile, float triplanar) {
    g_matRough = roughness < 0.04f ? 0.04f : (roughness > 1.f ? 1.f : roughness);
    g_matMetal = metallic < 0.f ? 0.f : (metallic > 1.f ? 1.f : metallic);
    g_matBump = bump < 0.f ? 0.f : (bump > 4.f ? 4.f : bump);
    g_matTile = tile < 0.25f ? 0.25f : (tile > 32.f ? 32.f : tile);
    g_matTri = triplanar > 0.5f ? 1.f : 0.f;
    g_matSet = true;
}

extern "C" const char* fb_last_error(void) { return g_err.c_str(); }
extern "C" int fb_ok(void) { return A && A->engine ? 1 : 0; }

/* The view of a part of the window, made when it is first needed. */
static void part_view(int i) {
    View*& v = A->views[i];
    if (!v) {
        v = A->engine->createView();
        v->setCamera(A->camera);
        v->setScene(A->scene);
        v->setPostProcessingEnabled(true);
        v->setShadowingEnabled(true);
        v->setVisibleLayers(0xFF, 0xF | kLayerEye);
        if (A->grading[i]) v->setColorGrading(A->grading[i]);
    }
    A->view = v;
}

#ifdef __EMSCRIPTEN__
static EMSCRIPTEN_WEBGL_CONTEXT_HANDLE g_webgl = 0;
/* WebGL 2 on the page's canvas, for Filament to find. */
static bool web_context(const char* canvas) {
    if (g_webgl <= 0) {
        EmscriptenWebGLContextAttributes at;
        emscripten_webgl_init_context_attributes(&at);
        at.majorVersion = 2;
        at.alpha = at.antialias = at.stencil = EM_FALSE;
        at.depth = EM_TRUE;
        at.powerPreference = EM_WEBGL_POWER_PREFERENCE_HIGH_PERFORMANCE;
        g_webgl = emscripten_webgl_create_context(canvas, &at);
    }
    return g_webgl > 0 && emscripten_webgl_make_context_current(g_webgl) == EMSCRIPTEN_RESULT_SUCCESS;
}
#endif

extern "C" int fb_init(void* hwnd) {
    if (A) fb_shutdown();
    g_err.clear();
    if (!hwnd) { set_err("no window"); return 0; }
    A = new App();
    A->hwnd = hwnd;
    A->samp = TextureSampler(TextureSampler::MinFilter::LINEAR_MIPMAP_LINEAR, TextureSampler::MagFilter::LINEAR,
                             TextureSampler::WrapMode::REPEAT);
    A->samp.setAnisotropy(8.0f);
    A->sampGround = A->samp;
    A->sampGround.setAnisotropy(8.f);
    A->sampEdge = TextureSampler(TextureSampler::MagFilter::NEAREST, TextureSampler::WrapMode::CLAMP_TO_EDGE);
    A->sampSprite = TextureSampler(TextureSampler::MinFilter::LINEAR, TextureSampler::MagFilter::LINEAR,
                                   TextureSampler::WrapMode::CLAMP_TO_EDGE);
    try {
        filamat::MaterialBuilder::init();
        /* a frame of a big scene holds many small GPU objects; past this room
           Filament falls back to the slow system heap for each one */
        Engine::Config cfg;
        cfg.driverHandleArenaSizeMB = 32;
        if (!g_platform) {   /* outlives every engine */
            g_platform = new EsPlatform();
            /* Filament asks for a stored copy of each program just before it
               makes one: there is none, but that is how they are counted */
            g_platform->setBlobFunc({}, [](const void*, size_t, void*, size_t) -> size_t { ++g_programs; return 0; });
        }
        pace_all_done();
#ifdef __EMSCRIPTEN__
        if (!web_context((const char*)hwnd)) { set_err("this browser has no WebGL 2"); fb_shutdown(); return 0; }
#endif
        if (g_bakeDir) A->engine = Engine::create(Engine::Backend::NOOP);
        else A->engine = Engine::Builder().backend(Engine::Backend::OPENGL).platform(g_platform).config(&cfg).build();
        if (!A->engine) { set_err("Engine::create failed"); fb_shutdown(); return 0; }
        if (g_glVersion < ES_MIN_GL) {
            const int has = g_glVersion, needs = ES_MIN_GL;
            char msg[160];
            std::snprintf(msg, sizeof(msg), "the graphics driver has OpenGL %d.%d and 3D needs %d.%d (a newer driver may help)",
                          has / 100, has / 10 % 10, needs / 100, needs / 10 % 10);
            fb_shutdown();
            set_err(msg);
            return 0;
        }
#ifdef __EMSCRIPTEN__
        A->engine->setActiveFeatureLevel(backend::FeatureLevel::FEATURE_LEVEL_1);
#else
        A->engine->setActiveFeatureLevel(A->engine->getSupportedFeatureLevel());
#endif
        A->swap = A->engine->createSwapChain(hwnd, SwapChain::CONFIG_READABLE);
        A->renderer = A->engine->createRenderer();
        A->scene = A->engine->createScene();
        A->cameraEntity = utils::EntityManager::get().create();
        A->camera = A->engine->createCamera(A->cameraEntity);
        part_view(0);
        /* UI view: no post-processing, blended over the 3D view. The overlay
           quad is in the device domain, so its camera is only a placeholder. */
        A->uiScene = A->engine->createScene();
        A->uiView = A->engine->createView();
        A->uiCameraEntity = utils::EntityManager::get().create();
        A->uiCamera = A->engine->createCamera(A->uiCameraEntity);
        A->uiCamera->setProjection(Camera::Projection::ORTHO, -1, 1, -1, 1, 0, 1);
        A->uiView->setCamera(A->uiCamera);
        A->uiView->setScene(A->uiScene);
        A->uiView->setPostProcessingEnabled(false);
        A->uiView->setShadowingEnabled(false);
        A->uiView->setBlendMode(View::BlendMode::TRANSLUCENT);
        A->blankScene = A->engine->createScene();
        A->blankView = A->engine->createView();
        A->blankView->setCamera(A->uiCamera);
        A->blankView->setScene(A->blankScene);
        A->blankView->setViewport({ 0, 0, 1, 1 });
        A->blankView->setPostProcessingEnabled(false);
        A->blankView->setShadowingEnabled(false);
        A->blankView->setBlendMode(View::BlendMode::TRANSLUCENT);
        Renderer::ClearOptions clear;
        clear.clear = true;
        clear.clearColor = { 0, 0, 0, 1 };
        A->renderer->setClearOptions(clear);

        const std::string litStr = std::string(kGiShader) + kCloudShader + kContactShader +
            "void material(inout MaterialInputs material) {"
            "  prepareMaterial(material);"
            "  material.baseColor = materialParams.baseColor;"
            "  material.roughness = materialParams.roughness;"
            "  material.metallic = materialParams.metallic;"
            "  material.reflectance = materialParams.reflectance;"
            "  material.emissive = vec4(materialParams.emissive.rgb, 0.0);"
            "  if (ES_GI) giApply(material);"
            "  esWaterApply(material);"
            "}";
        const char* litCode = litStr.c_str();
        /* Filament's lit path: tangent-space normal before prepareMaterial,
           then the standard inputs. prepareMaterial turns that normal into the
           shading normal with the mesh tangent frame. A missing map is a
           white or flat texture, so the factors still apply. Height is not a
           material input; the mesh vertices are already displaced. */
        const bool manyTex = A->engine->getActiveFeatureLevel() >= backend::FeatureLevel::FEATURE_LEVEL_3;
        const std::string texStr = std::string(manyTex ? "" : "#define ES_CLOUD_MATH\n") + kGiShader + kCloudShader + kContactShader +
            "void material(inout MaterialInputs material) {"
            "  vec2 uv = getUV0() * max(materialParams.tile, 0.25);"
            "  float selfSh = 0.0;"
            /* Parallax: march the eye ray down into the height map (white
               is the top) so grooves sink and the near side of a bump hides
               what is behind it; then from that point toward the sun, and
               where a higher bump is in the way, that spot is in its shadow.
               Fades out where a texel gets smaller than a pixel. */
            "  if (materialParams.pom.x > 0.0) {"
            "    vec2 gx = dFdx(uv), gy = dFdy(uv);"
            "    float foot = max(length(gx), length(gy));"
            "    float pf = 1.0 - smoothstep(0.004, 0.02, foot);"
            "    mat3 tbn = getWorldTangentFrame();"
            "    vec3 Vw = normalize(getWorldCameraPosition() - getWorldPosition());"
            "    vec3 tv = vec3(dot(Vw, tbn[0]), dot(Vw, tbn[1]), dot(Vw, tbn[2]));"
            "    if (pf > 0.0 && tv.z > 0.02) {"
            "      float depth = materialParams.pom.x * pf;"
            "      float nS = mix(32.0, 10.0, tv.z);"
            "      vec2 stepUV = tv.xy / max(tv.z, 0.15) * depth / nS;"
            "      float lay = 0.0, dl = 1.0 / nS;"
            "      vec2 cuv = uv;"
            "      float d = 1.0 - textureGrad(materialParams_heightMap, cuv, gx, gy).r;"
            "      float dPrev = d;"
            "      for (int i = 0; i < 32; ++i) {"
            "        if (lay >= d) break;"
            "        cuv -= stepUV;"
            "        lay += dl;"
            "        dPrev = d;"
            "        d = 1.0 - textureGrad(materialParams_heightMap, cuv, gx, gy).r;"
            "      }"
            /* between the last two steps, where the ray met the surface */
            "      float a0 = d - lay, a1 = dPrev - (lay - dl);"
            "      float wgt = a0 / min(a0 - a1, -1e-4);"
            "      uv = mix(cuv, cuv + stepUV, clamp(wgt, 0.0, 1.0));"
            "      if (materialParams.pom.y > 0.0) {"
            "        vec3 tl = vec3(dot(frameUniforms.lightDirection, tbn[0]),"
            "                       dot(frameUniforms.lightDirection, tbn[1]),"
            "                       dot(frameUniforms.lightDirection, tbn[2]));"
            "        if (tl.z > 0.0) {"
            "          float h0 = textureGrad(materialParams_heightMap, uv, gx, gy).r;"
            "          vec2 ls = tl.xy / max(tl.z, 0.12) * depth / 12.0;"
            "          float hh = h0, occ = 0.0;"
            "          for (int j = 1; j <= 12; ++j) {"
            "            hh += 1.0 / 12.0;"
            "            float hs = textureGrad(materialParams_heightMap, uv + ls * float(j), gx, gy).r;"
            "            occ = max(occ, (hs - hh) * 6.0 * (1.0 - float(j) / 13.0));"
            "          }"
            "          selfSh = clamp(occ, 0.0, 1.0) * materialParams.pom.y * pf * smoothstep(0.0, 0.25, tl.z);"
            "        }"
            "      }"
            "    }"
            "  }"
            "  vec3 n = texture(materialParams_normalMap, uv).xyz * 2.0 - 1.0;"
            "  n.xy *= materialParams.bumpScale;"
            "  material.normal = n;"
            "  prepareMaterial(material);"
            "  material.baseColor = texture(materialParams_albedo, uv) * materialParams.baseColor;"
            "  material.baseColor.rgb *= 1.0 - 0.6 * selfSh;"
            "  if (materialParams.pom.z > 0.5) material.ambientOcclusion = texture(materialParams_aoMap, uv).r;"
            "  vec2 rmv = texture(materialParams_roughMetalMap, uv).rg;"
            "  material.roughness = rmv.x * materialParams.roughness;"
            "  material.metallic = rmv.y * materialParams.metallic;"
            "  material.reflectance = 0.5;"
            "  material.emissive = vec4(materialParams.emissive.rgb * texture(materialParams_emissiveMap, uv).rgb, 0.0);"
            "  if (ES_GI) giApply(material);"
            "  esWaterApply(material);"
            "}";
        const char* texCode = texStr.c_str();
        const char* unlitCode =
            "void material(inout MaterialInputs material) {"
            "  prepareMaterial(material);"
            "  material.baseColor = materialParams.color;"
            "}";
        const char* spriteCode =
            "void material(inout MaterialInputs material) {"
            "  prepareMaterial(material);"
            "  vec4 c = texture(materialParams_image, getUV0()) * materialParams.color;"
            /* Filament's transparent blend is premultiplied (src = ONE). A straight-alpha
               sprite would add its full color on every soft edge and bloom into a blob. */
            "  vec2 m = materialParams.spriteMode;"
            "  material.baseColor = vec4(c.rgb * c.a * m.y, c.a * (1.0 - m.x));"
            "}";
        /* The mirror's view is rendered from the camera reflected in the glass,
           which flips it left to right; reading x mirrored lines it up again. */
        const char* mirrorCode =
            "void material(inout MaterialInputs material) {"
            "  prepareMaterial(material);"
            "  vec2 uv = getNormalizedViewportCoord().xy;"
            "  uv.x = 1.0 - uv.x;"
            "  material.baseColor = vec4(texture(materialParams_image, uv).rgb * materialParams.color.rgb, 1.0);"
            "}";
        const char* overCode =
            "void material(inout MaterialInputs material) {"
            "  prepareMaterial(material);"
            "  material.baseColor = texture(materialParams_image, getUV0());"
            "}";
        A->lit = make_mat("EyescireLit", Shading::LIT, BlendingMode::OPAQUE, true, true, VertexDomain::OBJECT, false, false, litCode);
        A->litFade = make_mat("EyescireLitFade", Shading::LIT, BlendingMode::TRANSPARENT, false, true, VertexDomain::OBJECT, false, false, litCode);
        A->tex = make_mat("EyescireTex", Shading::LIT, BlendingMode::OPAQUE, true, true, VertexDomain::OBJECT, true, true, texCode);
        A->texFade = make_mat("EyescireTexFade", Shading::LIT, BlendingMode::TRANSPARENT, false, true, VertexDomain::OBJECT, true, true, texCode);
        A->unlit = make_mat("EyescireUnlit", Shading::UNLIT, BlendingMode::TRANSPARENT, false, true, VertexDomain::OBJECT, false, false, unlitCode);
        A->unlitFront = make_mat("EyescireFront", Shading::UNLIT, BlendingMode::TRANSPARENT, false, false, VertexDomain::OBJECT, false, false, unlitCode);
        A->hull = make_mat("EyescireHull", Shading::UNLIT, BlendingMode::OPAQUE, true, true, VertexDomain::OBJECT, false, false, unlitCode,
                           nullptr, false, backend::CullingMode::FRONT);
        /* the batch: the sprite's own color comes in with each corner */
        const char* batchCode =
            "void material(inout MaterialInputs material) {"
            "  prepareMaterial(material);"
            "  vec4 v = getColor();"
            "  vec4 c = texture(materialParams_image, getUV0()) * vec4(pow(v.rgb, vec3(2.2)), v.a);"
            "  vec2 m = materialParams.spriteMode;"
            "  material.baseColor = vec4(c.rgb * c.a * m.y, c.a * (1.0 - m.x));"
            "}";
        A->spriteBatch = make_mat("EyescireSpriteBatch", Shading::UNLIT, BlendingMode::TRANSPARENT, false, true, VertexDomain::OBJECT, true, true, batchCode);
        A->sprite = make_mat("EyescireSprite", Shading::UNLIT, BlendingMode::TRANSPARENT, false, true, VertexDomain::OBJECT, true, true, spriteCode);
        A->overlayMat = make_mat("EyescireOverlay", Shading::UNLIT, BlendingMode::TRANSPARENT, false, false, VertexDomain::DEVICE, true, true, overCode);
        /* Optional: a speck of light or dark for every cell, new ones 24 times a second. */
        const char* grainCode =
            "float speck(vec2 c, float t) {"
            "  vec3 p = fract(vec3(c.xyx) * 0.1031 + t * 0.0973);"
            "  p += dot(p, p.yzx + 33.33);"
            "  return fract((p.x + p.y) * p.z);"
            "}"
            "void material(inout MaterialInputs material) {"
            "  prepareMaterial(material);"
            "  vec2 c = getUV0();"
            "  float t = materialParams.grain.x;"
            "  vec2 f = fract(c); vec2 i = floor(c);"
            "  float fine = speck(i, t);"
            "  float soft = mix(mix(fine, speck(i + vec2(1.0, 0.0), t), f.x),"
            "                   mix(speck(i + vec2(0.0, 1.0), t), speck(i + vec2(1.0, 1.0), t), f.x), f.y);"
            "  float n = (soft + speck(i + 57.0, t)) - 1.0;"
            "  float a = min(abs(n) * materialParams.grain.y, 1.0);"
            "  if (n > 0.0) a *= 0.7;"
            "  material.baseColor = vec4(vec3(n > 0.0 ? a : 0.0), a);"
            "}";
        A->grainMat = make_mat("EyescireGrain", Shading::UNLIT, BlendingMode::TRANSPARENT, false, false, VertexDomain::DEVICE, true, false, grainCode,
                               nullptr, false, backend::CullingMode::NONE, true);
        /* Optional: without it mirrors fall back to shiny metal. */
        A->mirrorMat = make_mat("EyescireMirror", Shading::UNLIT, BlendingMode::OPAQUE, true, true, VertexDomain::OBJECT, false, true, mirrorCode);
        if (g_bakeDir) {   /* and the ones that wait until a scene needs them */
            make_water_mat();
            make_grass_mat();
            make_lawn_mat();
            make_rock_mat();
            make_tree_mat(false);
            make_tree_mat(true);
            make_plant_mat(false);
            make_plant_mat(true);
            sky_make_mat();
            terr_make_mat();
            vtx_make();
            terr_make_mat(true);
            make_fog_mat();
            glass_ready();
            fx_ready();
            trail_ready();
            fb_shutdown();
            return 1;
        }
        if (!A->lit || !A->litFade || !A->tex || !A->texFade || !A->unlit || !A->unlitFront || !A->hull || !A->sprite || !A->overlayMat) {
            set_err("material compile failed");
            fb_shutdown();
            return 0;
        }
        A->white = solid_tex(255, 255, 255, true);
        A->black = solid_tex(0, 0, 0, false);
        A->flatN = solid_tex(128, 128, 255, false);
        if (!A->white || !A->black || !A->flatN) {
            set_err("default textures failed");
            fb_shutdown();
            return 0;
        }
#ifndef __EMSCRIPTEN__
        /* Falling rain and snow, sparks and lightning show up long after a game
           has begun. Their shaders are made now, or the first drop would stop
           the game while the driver works. */
        {
            auto ahead = [&](Material* m, UserVariantFilterMask with) {
                if (m) m->compile(backend::CompilerPriorityQueue::HIGH, with);
            };
            const auto fog = (UserVariantFilterMask)UserVariantFilterBit::FOG;
            ahead(A->spriteBatch, fog);
            ahead(A->sprite, fog);
            if (trail_ready()) ahead(g_trail.unlit, fog);
        }
#endif
        build_units();
        {
            float qp[18] = { -1, -1, 0,  1, -1, 0,  1, 1, 0,  -1, -1, 0,  1, 1, 0,  -1, 1, 0 };
            float qn[18] = { 0, 0, 1,  0, 0, 1,  0, 0, 1,  0, 0, 1,  0, 0, 1,  0, 0, 1 };
            float qu[12] = { 0, 0,  1, 0,  1, 1,  0, 0,  1, 1,  0, 1 };
            cache_mesh(A->quad, qp, qn, qu, 6);
        }
        /* Optional: without it water is a flat see-through glossy sheet. */
        A->waterMat = make_water_mat();
        if (A->waterMat) {
            const int G = 128;
            std::vector<float> gp, gn, gu;
            gp.reserve((size_t)G * G * 18); gn.reserve((size_t)G * G * 18); gu.reserve((size_t)G * G * 12);
            auto vert = [&](int i, int j) {
                float u = (float)i / G, v = (float)j / G;
                gp.insert(gp.end(), { u * 2.f - 1.f, v * 2.f - 1.f, 0.f });
                gn.insert(gn.end(), { 0.f, 0.f, 1.f });
                gu.insert(gu.end(), { u, v });
            };
            for (int j = 0; j < G; ++j)
                for (int i = 0; i < G; ++i) {
                    vert(i, j); vert(i + 1, j); vert(i + 1, j + 1);
                    vert(i, j); vert(i + 1, j + 1); vert(i, j + 1);
                }
            cache_mesh(A->grid, gp.data(), gn.data(), gu.data(), (int)(gp.size() / 3));
            /* ocean rings: x = 0..1 outward, y = 0..1 round */
            const int R = 160, S = 96;
            gp.clear(); gn.clear(); gu.clear();
            auto ring = [&](int i, int j) {
                float u = (float)i / R, v = (float)j / S;
                gp.insert(gp.end(), { u, v, 0.f });
                gn.insert(gn.end(), { 0.f, 0.f, 1.f });
                gu.insert(gu.end(), { u, v });
            };
            for (int i = 0; i < R; ++i)
                for (int j = 0; j < S; ++j) {
                    ring(i, j); ring(i + 1, j); ring(i + 1, j + 1);
                    ring(i, j); ring(i + 1, j + 1); ring(i, j + 1);
                }
            cache_mesh(A->oceanMesh, gp.data(), gn.data(), gu.data(), (int)(gp.size() / 3));
        }
        if (!A->unit[1].vb || !A->unit[2].vb || !A->unit[3].vb) {
            set_err("unit meshes failed");
            fb_shutdown();
            return 0;
        }
        note("filament bridge ready");
        return 1;
    } catch (const std::exception& ex) {
        set_err(ex.what());
        fb_shutdown();
        return 0;
    } catch (...) {
        set_err("filament init failed");
        fb_shutdown();
        return 0;
    }
}

/* fb_tris geometry by content: the editor sends the same triangles (nav
   sheets, sense cones, capsules) frame after frame. Building tangents and
   uploading new buffers each time showed in every frame; the same data
   now reuses the buffers from the frame before. Dropped after 3 frames
   unused. */
struct TriGeo { VertexBuffer* vb = nullptr; IndexBuffer* ib = nullptr; int last = 0; };
static std::unordered_map<uint64_t, TriGeo> g_triCache;

static uint64_t tri_hash(const float* pos, const float* nrm, int count, int lit) {
    uint64_t h = 0x9E3779B97F4A7C15ull ^ ((uint64_t)count << 1) ^ (uint64_t)lit;
    auto mix = [&](const void* data, size_t bytes) {
        const unsigned char* p = (const unsigned char*)data;
        size_t i = 0;
        for (; i + 8 <= bytes; i += 8) {
            uint64_t v;
            std::memcpy(&v, p + i, 8);
            h ^= v;
            h *= 0xFF51AFD7ED558CCDull;
            h ^= h >> 32;
        }
        for (; i < bytes; ++i) { h ^= p[i]; h *= 0x100000001B3ull; }
    };
    mix(pos, (size_t)count * 3 * sizeof(float));
    if (nrm) mix(nrm, (size_t)count * 3 * sizeof(float));
    return h;
}

static void tris_gc() {
    for (auto it = g_triCache.begin(); it != g_triCache.end();) {
        if (A->frameNo - it->second.last > 3) {
            if (it->second.vb) A->engine->destroy(it->second.vb);
            if (it->second.ib) A->engine->destroy(it->second.ib);
            it = g_triCache.erase(it);
        } else ++it;
    }
}

static void tris_shutdown() {
    for (auto& kv : g_triCache) {
        if (kv.second.vb) A->engine->destroy(kv.second.vb);
        if (kv.second.ib) A->engine->destroy(kv.second.ib);
    }
    g_triCache.clear();
}

extern "C" void fb_shutdown(void) {
    if (!A) return;
    if (A->engine) {
        destroy_frame();
        for (int i = 1; i <= 3; ++i) destroy_mesh(A->unit[i]);
        destroy_mesh(A->quad);
        destroy_mesh(A->grid);
        destroy_mesh(A->oceanMesh);
        for (auto& st : A->shoreTex) {
            if (st.tex) A->engine->destroy(st.tex);
            st = App::ShoreTex{};
        }
        refl_shutdown();
        scatter_shutdown();
        tree_shutdown();
        fog_shutdown();
        trail_shutdown();
        fx_shutdown();
        plant_shutdown();
        terrain_shutdown();
        sky_live_shutdown();
        glass_shutdown();
        if (g_rainOcc) { A->engine->destroy(g_rainOcc); g_rainOcc = nullptr; }
        g_rainOccN = 0; g_rainOccRev = 0xffffffffu;
        gi_shutdown();
        tris_shutdown();
        for (auto& kv : A->models) destroy_mesh(kv.second);
        A->models.clear();
        for (auto& kv : A->textures) if (kv.second.tex) A->engine->destroy(kv.second.tex);
        A->textures.clear();
        for (auto& kv : g_rmTex) if (kv.second.tex) A->engine->destroy(kv.second.tex);
        g_rmTex.clear();
        if (A->sky) { A->scene->setSkybox(nullptr); A->engine->destroy(A->sky); A->sky = nullptr; }
        if (A->skyTex) { A->engine->destroy(A->skyTex); A->skyTex = nullptr; }
        if (A->ibl) { A->scene->setIndirectLight(nullptr); A->engine->destroy(A->ibl); A->ibl = nullptr; }
        if (A->ovTex) { A->engine->destroy(A->ovTex); A->ovTex = nullptr; }
#ifdef __EMSCRIPTEN__
        parts_free();
#endif
        vtx_shutdown();
        Material* ms[] = { A->lit, A->litFade, A->tex, A->texFade, A->unlit, A->unlitFront, A->hull, A->sprite, A->spriteBatch, A->overlayMat, A->grainMat };
        for (Material* m : ms) if (m) A->engine->destroy(m);
        if (A->mirrorMat) A->engine->destroy(A->mirrorMat);
        if (A->waterMat) A->engine->destroy(A->waterMat);
        water_textures_free();
        Texture* ts[] = { A->white, A->flatN, A->black, nullptr };
        for (int i = 0; ts[i]; ++i) A->engine->destroy(ts[i]);
        for (ColorGrading*& cg : A->grading) if (cg) { A->engine->destroy(cg); cg = nullptr; }
        if (A->uiCamera) A->engine->destroyCameraComponent(A->uiCameraEntity);
        utils::EntityManager::get().destroy(A->uiCameraEntity);
        if (A->uiView) A->engine->destroy(A->uiView);
        if (A->uiScene) A->engine->destroy(A->uiScene);
        if (A->camera) A->engine->destroyCameraComponent(A->cameraEntity);
        utils::EntityManager::get().destroy(A->cameraEntity);
        for (View*& v : A->views) if (v) { A->engine->destroy(v); v = nullptr; }
        A->view = nullptr;
        if (A->blankView) A->engine->destroy(A->blankView);
        if (A->blankScene) A->engine->destroy(A->blankScene);
        A->blankView = nullptr;
        A->blankScene = nullptr;
        if (A->scene) A->engine->destroy(A->scene);
        if (A->renderer) A->engine->destroy(A->renderer);
        if (A->swap) A->engine->destroy(A->swap);
        A->engine->flushAndWait();
        Engine::destroy(&A->engine);
        filamat::MaterialBuilder::shutdown();
    }
    delete A;
    A = nullptr;
}

/* The next fb_begin draws part i of n, x y (from the top left) in a window of
   W by H. Without it a frame is one part that fills the window. */
extern "C" void fb_view(int i, int n, int x, int y, int W, int H) {
    if (!A || i < 0 || i >= 4) return;
    A->nextPart = App::Part{ i, std::clamp(n, 1, 4), x, y, W, H };
}

extern "C" void fb_begin(float ex, float ey, float ez,
                         float tx, float ty, float tz,
                         float ux, float uy, float uz,
                         float fov_deg, float aspect,
                         int w, int h,
                         int br, int bg, int bb,
                         int aa, int shadows,
                         int fog, int fog_r, int fog_g, int fog_b, float fog_dist) {
    if (!A || !A->engine) return;
    destroy_frame();
    A->part = A->nextPart;
    A->nextPart = App::Part{};
    part_view(A->part.i);
    if (A->part.i == 0) {
#ifdef __EMSCRIPTEN__
        g_partMissing = false;
        for (auto& s : A->mslot) s.skip = false;
#endif
        A->grain.clear();
        ++A->frameNo;
        tris_gc();
        scatter_gc();
        terrain_gc();
        plant_gc();
        tree_gc();
        fx_gc();
    }
#ifdef __EMSCRIPTEN__
    g_progSkin.clear();
    g_progSuns = 0;
    g_progCast = false;
#endif
    g_fog.on = false;
    g_fog.volCount = 0;
    g_fog.lamps.clear();
    vtx_frame();
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (A->part.n < 2) A->part = App::Part{ 0, 1, 0, 0, w, h };
    /* Keep the child window's client size exact. A mismatch stretches the
       swap chain relative to the editor overlay and shifts every 2D gizmo. */
#ifdef _WIN32
    if (A->hwnd) {   /* on Linux the engine has just sized it */
        RECT cr{};
        GetClientRect((HWND)A->hwnd, &cr);
        if (cr.right != A->part.W || cr.bottom != A->part.H) {
            SetWindowPos((HWND)A->hwnd, nullptr, 0, 0, A->part.W, A->part.H,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
#endif
    A->width = w;
    A->height = h;
    A->shadows = shadows ? 1 : 0;
    A->aa = aa ? 1 : 0;
    A->clearR = lin(br / 255.0f);
    A->clearG = lin(bg / 255.0f);
    A->clearB = lin(bb / 255.0f);
    A->clear8[0] = (unsigned char)std::clamp(br, 0, 255);
    A->clear8[1] = (unsigned char)std::clamp(bg, 0, 255);
    A->clear8[2] = (unsigned char)std::clamp(bb, 0, 255);
    A->drawLayer = 1;
    if (aspect < 0.01f) aspect = (float)w / (float)h;
    double3 eye{ ex, ey, ez };
    double3 target{ tx, ty, tz };
    double3 up{ ux, uy, uz };
    if (length(target - eye) < 1e-4) target = eye + double3{ 0, 0, -1 };
    if (length(up) < 1e-4) up = double3{ 0, 1, 0 };
    /* f/8 keeps a sun of a few tens of thousands of lux in the same range
       the editor's colors were authored for. f/16 left the view nearly black. */
    A->camera->setExposure(8.0f, 1.0f / 125.0f, 100.0f);
    A->camNear = 0.05f;
    A->camFar = 16000.f;
    A->camera->setProjection(fov_deg, aspect, (double)A->camNear, (double)A->camFar, Camera::Fov::VERTICAL);
    A->camera->lookAt(eye, target, up);
    A->fov = fov_deg;
    A->aspect = aspect;
    A->eye = eye;
    A->target = target;
    A->up = up;
    A->view->setViewport({ A->part.x, A->part.H - A->part.y - h, (uint32_t)w, (uint32_t)h });
    if (A->uiView) A->uiView->setViewport({ 0, 0, (uint32_t)A->part.W, (uint32_t)A->part.H });
    A->view->setShadowingEnabled(shadows != 0);
    MultiSampleAntiAliasingOptions msaa;
    msaa.enabled = aa != 0;
    msaa.sampleCount = 4;
    A->view->setMultiSampleAntiAliasingOptions(msaa);
    A->view->setAntiAliasing(AntiAliasing::NONE);
    FogOptions fo;
    fo.enabled = fog && fog_dist > 0.01f;
    fo.distance = fog_dist * 0.25f;
    fo.maximumOpacity = 1.0f;
    fo.heightFalloff = 0.0f;
    fo.density = fog_dist > 0.01f ? 2.2f / fog_dist : 0.0f;
    fo.color = { lin(fog_r / 255.0f), lin(fog_g / 255.0f), lin(fog_b / 255.0f) };
    A->view->setFogOptions(fo);
    A->fog = fo;
    float lr = A->clearR, lg = A->clearG, lb = A->clearB;
    if (A->sky && A->skyTex) {
        /* A cubemap sky replaces the flat clear. */
    } else {
        if (A->sky) { A->scene->setSkybox(nullptr); A->engine->destroy(A->sky); A->sky = nullptr; }
        A->sky = Skybox::Builder().color({ lr, lg, lb, 1 }).build(*A->engine);
        A->scene->setSkybox(A->sky);
    }
}

namespace {

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* Builds the grading for a tone mapper and grade, or returns nullptr for
   Filament's default look (ACES legacy, no grade), which the view already
   uses with no ColorGrading set. */
/* The look's colors go last, over the picture as the screen shows it. quick: a
   small table, a sixth of the time and a little rough in smooth skies. */
ColorGrading* build_grading(int tone, float exposure, float contrast, float saturation, const float* look, bool quick) {
    bool colors = false;
    for (int i = LOOK_CONTRAST; i <= LOOK_FADE; ++i) colors = colors || std::fabs(look[i]) > 1e-4f;
    exposure = clampf(exposure + look[LOOK_EXPOSURE], -6.f, 6.f);
    bool plain = !colors && tone == 0 && std::fabs(exposure) < 1e-3f &&
                 std::fabs(contrast - 1.f) < 1e-3f && std::fabs(saturation - 1.f) < 1e-3f;
    if (plain) return nullptr;
    ToneMapper* tm = nullptr;
    switch (tone) {
    case 1: tm = new ACESToneMapper(); break;
    case 2: tm = new FilmicToneMapper(); break;
    case 3: tm = new AgxToneMapper(); break;
    case 4: tm = new PBRNeutralToneMapper(); break;
    case 5: tm = new LinearToneMapper(); break;
    default: tm = new ACESLegacyToneMapper(); break;
    }
    /* The tone mapper only has to live until build(), which bakes it into a LUT. */
    ColorGrading::Builder b;
    b.toneMapper(tm).exposure(exposure).contrast(contrast).saturation(saturation);
    if (quick) b.dimensions(16);
    if (colors) {
        const int N = quick ? 16 : 24;
        utils::FixedCapacityVector<float3> lut(N * N * N);
        for (int i = 0; i < N * N * N; ++i) {
            float c[3] = { (i % N) / (N - 1.f), (i / N % N) / (N - 1.f), (i / (N * N)) / (N - 1.f) };
            look_apply(look, c);
            lut[i] = { c[0], c[1], c[2] };
        }
        b.customLut(std::move(lut), (uint8_t)N);
    }
    ColorGrading* cg = b.build(*A->engine);
    delete tm;
    return cg;
}

} // namespace

extern "C" void fb_post(const float* v, int n) {
    if (!A || !A->engine || !A->view) return;
    float p[FB_POST_COUNT] = { 0, 0.10f, 0, 0.5f, 1.f, 0, 0, 1.f, 1.f, 0, 0, 0, 0, 10.f };
    const float* look = p + FB_POST_LOOK;
    if (v) for (int i = 0; i < n && i < FB_POST_COUNT; ++i) p[i] = v[i];

    BloomOptions bo;
    bo.strength = p[FB_POST_BLOOM] > 0.5f ? clampf(p[FB_POST_BLOOM_STRENGTH], 0.f, 1.f) : 0.f;
    /* A look's soft glow is the whole picture blurred over itself, the
       project's bloom is light around bright things. Filament does one of them,
       so on the way into a look bloom goes down first, then the glow comes up. */
    const float glow = clampf(look[LOOK_GLOW], 0.f, 1.f);
    const float give = bo.strength > 0.f ? 0.03f : 0.f;
    if (glow > give) {
        bo.strength = (glow - give) * 0.9f;
        bo.blendMode = BloomOptions::BlendMode::INTERPOLATE;
        bo.threshold = false;
    } else if (give > 0.f) bo.strength *= 1.f - glow / give;
    bo.enabled = p[FB_POST_BLOOM] > 0.5f || bo.strength > 0.001f;
    bo.quality = QualityLevel::MEDIUM;
    A->view->setBloomOptions(bo);

    AmbientOcclusionOptions ao;
    ao.enabled = p[FB_POST_AO] > 0.5f;
    ao.radius = clampf(p[FB_POST_AO_RADIUS], 0.05f, 10.f);
    ao.intensity = clampf(p[FB_POST_AO_INTENSITY], 0.f, 3.f);
    ao.quality = QualityLevel::MEDIUM;
    /* The depth copy behind AO is also what contact shadows march through;
       at half size its stair-steps read as speckled self-shadow on floors. */
    ao.resolution = 1.0f;
    A->view->setAmbientOcclusionOptions(ao);

    /* Strength pulls the dark edge in from the corners. Full strength is
       Filament's default vignette; past that it swallows the picture. */
    float vig = 1.f - (1.f - clampf(p[FB_POST_VIGNETTE], 0.f, 1.f)) * (1.f - clampf(look[LOOK_VIGNETTE], 0.f, 1.f));
    VignetteOptions vo;
    vo.enabled = vig > 0.001f;
    vo.midPoint = 1.f - 0.5f * vig;
    vo.roundness = 0.5f;
    vo.feather = 0.5f;
    A->view->setVignetteOptions(vo);

    /* fb_begin already set MSAA from the aa switch. FXAA alone and TAA replace it. */
    int mode = (int)std::lround(p[FB_POST_AA_MODE]);
    TemporalAntiAliasingOptions taa;
    taa.enabled = A->aa && mode == 2;
    A->view->setTemporalAntiAliasingOptions(taa);
    if (A->aa && mode != 0) {
        MultiSampleAntiAliasingOptions msaa;
        msaa.enabled = false;
        A->view->setMultiSampleAntiAliasingOptions(msaa);
    }
    /* MSAA only smooths the edges of solid shapes. Leaves are cut out of
       pictures and far grass is thinner than a pixel, so FXAA goes over it. */
    A->view->setAntiAliasing(A->aa && mode != 2 ? AntiAliasing::FXAA : AntiAliasing::NONE);

    A->reflSky = p[FB_POST_REFL_SKY] > 0.5f ? 1 : 0;
    ScreenSpaceReflectionsOptions ssr;
    ssr.enabled = p[FB_POST_SSR] > 0.5f;
    ssr.maxDistance = clampf(p[FB_POST_SSR_DIST], 0.5f, 100.f);
    /* Filament's defaults (0.1 thick, 0.01 bias, stride 2) leave a crosshatch
       on glossy floors where rays hit the surface they start from. These keep
       the floor clean at the scale of an Eyescire scene (32 px a unit). */
    ssr.thickness = 0.3f;
    ssr.bias = 0.2f;
    ssr.stride = 1.0f;
    A->view->setScreenSpaceReflectionsOptions(ssr);

    int tone = (int)std::lround(clampf(p[FB_POST_TONE], 0.f, 5.f));
    const int part = std::clamp(A->part.i, 0, 3);
    float key[4 + LOOK_COUNT] = { (float)tone,
                     clampf(p[FB_POST_EXPOSURE], -3.f, 3.f),
                     clampf(p[FB_POST_CONTRAST], 0.f, 2.f),
                     clampf(p[FB_POST_SATURATION], 0.f, 2.f) };
    for (int i = 0; i <= LOOK_FADE; ++i) key[4 + i] = look[i];   /* the rest is not in the table */
    /* While a look fades every frame needs another table: quick ones, and the
       full one when it has come to rest. */
    const bool moved = std::memcmp(key, A->gradeKey[part], sizeof key) != 0;
    A->gradeStill[part] = moved ? 0 : A->gradeStill[part] + 1;
    if (!A->gradeBuilt[part] || moved || (A->gradeBuilt[part] == 2 && A->gradeStill[part] >= 3)) {
        const bool quick = moved && A->gradeBuilt[part];
        ColorGrading* old = A->grading[part];
        ColorGrading* cg = nullptr;
        try { cg = build_grading(tone, key[1], key[2], key[3], key + 4, quick); } catch (...) { cg = nullptr; }
        A->view->setColorGrading(cg);
        if (old) A->engine->destroy(old);
        A->grading[part] = cg;
        std::memcpy(A->gradeKey[part], key, sizeof key);
        A->gradeBuilt[part] = quick ? 2 : 1;
    }
    if (look[LOOK_GRAIN] > 0.002f) {
        const float W = (float)std::max(1, A->part.W), H = (float)std::max(1, A->part.H);
        const float cell = std::max(1.f, H / 760.f);   /* as coarse on a big screen as on a small one */
        A->grain.push_back({ A->part.x / W * 2.f - 1.f, 1.f - (A->part.y + A->height) / H * 2.f,
                             (A->part.x + A->width) / W * 2.f - 1.f, 1.f - A->part.y / H * 2.f,
                             clampf(look[LOOK_GRAIN], 0.f, 1.f), { A->width / cell, A->height / cell } });
    }
}

extern "C" void fb_emissive(float r, float g, float b, const unsigned char* map, int mw, int mh) {
    g_emis.r = r > 0.f ? r : 0.f;
    g_emis.g = g > 0.f ? g : 0.f;
    g_emis.b = b > 0.f ? b : 0.f;
    g_emis.map = map;
    g_emis.w = map ? mw : 0;
    g_emis.h = map ? mh : 0;
}

extern "C" void fb_layer(int layer) {
    if (A) A->drawLayer = layer == 2 ? 2 : 1;
}

extern "C" void fb_probe(int on, float x, float y, float z, int serial) {
    if (!A || !A->engine) return;
    if (!on) {
        A->probeOn = 0;
        A->probeWait = 0;
        A->probeDue = false;
        return;
    }
    if (!A->probeOn || serial != A->probeSerial) A->probeWait = kProbeDelay;
    A->probeOn = 1;
    A->probePos[0] = x;
    A->probePos[1] = y;
    A->probePos[2] = z;
    A->probeSerial = serial;
}

extern "C" void fb_mirror(const float xform[16], int r, int g, int b) {
    if (!A || !A->engine || !xform) return;
    A->mirrors.push_back({ mat_from(xform), std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b, 0, 255) });
}

extern "C" void fb_water(const float xform[16], int r, int g, int b,
                         float clarity, float wave, float speed, float flow_deg, float flow) {
    if (!A || !A->engine || !xform) return;
    App::MirrorReq m{ mat_from(xform), std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b, 0, 255) };
    m.water = 1;
    m.clarity = std::clamp(clarity, 0.f, 1.f);
    m.wave = std::clamp(wave, 0.f, 1.f);
    m.speed = std::clamp(speed, 0.f, 1.f);
    m.flowDeg = flow_deg;
    m.flow = std::clamp(flow, 0.f, 1.f);
    A->mirrors.push_back(m);
    g_depthWanted = true;   /* the water looks through to the depth pass */
}

extern "C" void fb_water_look(const float* v, int n) {
    if (!A || !A->engine || !v || A->mirrors.empty() || !A->mirrors.back().water) return;
    App::MirrorReq& m = A->mirrors.back();
    for (int i = 0; i < 3 && i < n; ++i) m.deep[i] = std::clamp(v[i], 0.f, 255.f);
    if (n > 3) m.vis = std::clamp(v[3], 0.5f, 200.f);
    if (n > 4) m.caustic = std::clamp(v[4], 0.f, 1.f);
    if (n > 5) m.bend = std::clamp(v[5], 0.f, 1.f);
    if (n > 6) m.depth = std::max(v[6], 0.f);
    if (n > 7) m.foam = std::clamp(v[7], 0.f, 1.f);
    if (n > 8) m.foamW = std::clamp(v[8], 0.f, 5.f);
    if (n > 9) m.wet = v[9] > 0.5f ? 1 : 0;
}

extern "C" void fb_water_ripples(const float* v, int n, const float* info, int ni) {
    if (!A || !A->engine || A->mirrors.empty() || !A->mirrors.back().water) return;
    App::MirrorReq& m = A->mirrors.back();
    m.nRip = (v && n > 0) ? std::min(n, 24) : 0;
    if (m.nRip) std::memcpy(m.rip, v, sizeof(float) * 8 * m.nRip);
    if (info && ni >= 4) {
        m.rain = std::clamp(info[1], 0.f, 1.f);
        m.ripAmt = std::clamp(info[2], 0.f, 1.f);
        m.splAmt = std::clamp(info[3], 0.f, 1.f);
    }
}

extern "C" void fb_water_waves(const float* hdr, int nh, const float* waves, int nw,
                               const unsigned char* shore, int sn, unsigned rev) {
    if (!A || !A->engine || !hdr || nh < 1 || A->mirrors.empty() || !A->mirrors.back().water) return;
    App::MirrorReq& m = A->mirrors.back();
    m.time = hdr[0];
    if (nh < 4 || hdr[1] < 0.5f || !waves || nw <= 0) return;
    m.ocean = 1;
    m.Lp = std::max(hdr[2], 0.5f);
    m.qTot = hdr[3];
    m.nWaves = std::min(nw, 10);
    std::memcpy(m.waves, waves, sizeof(float) * 8 * m.nWaves);
    if (!shore || sn <= 0 || sn > 1024) return;
    /* the depth map: reuse the texture that holds this revision, else load
       it into the one used longest ago */
    App::ShoreTex* hit = nullptr;
    for (auto& st : A->shoreTex)
        if (st.tex && st.rev == rev && st.n == sn) { hit = &st; break; }
    if (!hit) {
        hit = &A->shoreTex[0];
        for (auto& st : A->shoreTex)
            if (st.used < hit->used) hit = &st;
        if (!hit->tex || hit->n != sn) {
            if (hit->tex) A->engine->destroy(hit->tex);
            hit->tex = Texture::Builder()
                .width((uint32_t)sn).height((uint32_t)sn).levels(1)
                .sampler(Texture::Sampler::SAMPLER_2D)
                .format(Texture::InternalFormat::RGBA8)
                .build(*A->engine);
            hit->n = sn;
        }
        if (!hit->tex) { hit->rev = 0; return; }
        auto* bytes = new std::vector<unsigned char>(shore, shore + (size_t)sn * sn * 4);
        hit->tex->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(
            bytes->data(), bytes->size(), Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, bytes));
        hit->rev = rev;
    }
    hit->used = ++A->shoreUse;
    m.shore = hit->tex;
}

extern "C" void fb_wind(float strength, float dir_x, float dir_z) {
    if (!A) return;
    A->windStr = std::clamp(strength, 0.f, 1.4f);   /* above 1 in gusts */
    auto now = std::chrono::steady_clock::now();
    double dt = A->windAt.time_since_epoch().count() ? std::chrono::duration<double>(now - A->windAt).count() : 0.0;
    dt = std::min(dt, 0.25);
    A->windAt = now;
    /* wrapped where the shaders' waves (1 and 0.43 times the roll) both close */
    A->windRoll = std::fmod(A->windRoll + dt * (1.0 + 2.0 * A->windStr), 6.283185307179586 * 100.0);
    A->windFlut = std::fmod(A->windFlut + dt * (3.0 + 4.0 * A->windStr), 6.283185307179586);
    A->windFog = std::fmod(A->windFog + dt * (0.15 + 1.6 * A->windStr), 3600.0);
    float l = std::sqrt(dir_x * dir_x + dir_z * dir_z);
    if (l > 1e-5f) { A->windDir[0] = dir_x / l; A->windDir[1] = dir_z / l; }
}

extern "C" void fb_benders(const float* xyzr, int count) {
    if (!A) return;
    A->benderCount = 0;
    if (!xyzr) return;
    for (int i = 0; i < count && i < 8; ++i) {
        for (int k = 0; k < 4; ++k) A->benders[i][k] = xyzr[i * 4 + k];
        ++A->benderCount;
    }
}

extern "C" void fb_scatter(int id, const float xform[16], const unsigned char* mask,
                           int mw, int mh, int rev, const float p[8]) {
    if (!A || !A->engine || !xform || !p) return;
    bk_grass(id, xform, mask, mw, mh, rev, p);
    scatter_draw(id, xform, mask, mw, mh, rev, p);
}

extern "C" void fb_tree(int id, const float xform[16], const float p[8]) {
    if (!A || !A->engine || !xform || !p) return;
    tree_one(id, xform, p);
}

extern "C" void fb_forest(int id, const float xform[16], const float* inst, int n, int rev) {
    if (!A || !A->engine || !xform) return;
    if (n > 0 && !inst) return;
    tree_forest(id, xform, inst, n, rev, 6);
}

/* Volumetric fog for this frame; see fb_vfog in filament_bridge.h. */
extern "C" void fb_vfog(const float* p, int n) {
    if (!A || !p || n < 14) return;
    for (int i = 0; i < 16; ++i) g_fog.p[i] = i < n ? p[i] : 0.f;
    g_fog.on = true;
}

/* A fog volume for this frame: xform maps the -1..1 box to world. */
extern "C" void fb_trail(const float* pos, const float* nrm, const float* rgba, int count,
                         int lit, float glow, float additive) {
    trail_submit(pos, nrm, rgba, count, lit, glow, additive);
}

extern "C" void fb_terrain(int id, const float xform[16], const float* heights, int n, int rev,
                           const unsigned char* splat, int splat_rev, const float p[8],
                           const unsigned char* const* layer_rgb, const int* layer_wh) {
    if (!A || !A->engine || !xform || !heights || !p || n < 3) return;
    terrain_submit(id, xform, heights, n, rev, splat, splat_rev, p, layer_rgb, layer_wh);
}

extern "C" void fb_terrain_maps(const unsigned char* const* px, const int* wh) {
    if (!A || !px || !wh) return;
    for (int i = 0; i < 10; ++i) {
        g_terr.maps.px[5 + i] = px[i];
        g_terr.maps.wh[10 + i * 2] = wh[i * 2];
        g_terr.maps.wh[11 + i * 2] = wh[i * 2 + 1];
    }
}

extern "C" int fb_plants(unsigned long long key, const unsigned char* bytes, size_t n, const float p[4]) {
    if (!A || !A->engine || !A->camera || !p || p[0] <= 0.f) return 1;
    return plants_submit(key, bytes, n, p);
}

extern "C" void fb_forest2(int id, const float xform[16], const float* inst, int n, int rev) {
    if (!A || !A->engine || !xform) return;
    if (n > 0 && !inst) return;
    tree_forest(id, xform, inst, n, rev, 7);
}

extern "C" void fb_fog_volume(const float xform[16], float r, float g, float b, float density, float edge) {
    if (!A || !xform || g_fog.volCount >= kFogMaxVol || density <= 0.f) return;
    mat4f m;
    for (int c = 0; c < 4; ++c)
        for (int r2 = 0; r2 < 4; ++r2) m[c][r2] = xform[c * 4 + r2];
    mat4f inv = inverse(m);
    int i = g_fog.volCount++;
    /* world -> -0.5..0.5: half of world -> -1..1 */
    for (int row = 0; row < 3; ++row)
        g_fog.vol[i * 4 + row] = float4{ inv[0][row], inv[1][row], inv[2][row], inv[3][row] } * 0.5f;
    g_fog.vol[i * 4 + 3] = float4{ r, g, b, density };
    g_fog.edge[i] = std::clamp(edge, 0.001f, 0.5f);
}

extern "C" void fb_season(float season, float snow) {
    if (!A) return;
    g_tree.season = season - std::floor(season);
    g_tree.snow = std::clamp(snow, 0.f, 1.f);
}

/* Bounce light. Once a frame: fb_gi_begin2 with the scene serial (a new scene
   forgets every volume) and the bake serial (a new one re-bakes them all),
   then fb_gi_volume2 for each volume: xform maps the -1..1 box to world, p is
   strength (1 = 100%), live (0/1), detail (1..3); key changes when what is in
   the volume changes, which re-bakes it. fb_gi_load hands in a saved bake
   (used when id, key and grid match); fb_gi_export reads a finished one out.
   fb_gi_show draws a volume's probes this frame (editor). */
extern "C" void fb_gi_begin2(int serial, int bakeSerial) {
    if (!A || !A->engine) return;
    ++g_gi.frame;
    g_gi.show.clear();
    g_gi.solids.clear();
    g_gi.boxes.clear();
    g_gi.following = false;
    bk_frame();
    if (serial != g_gi.serial) {
        for (GiRead* r : g_gi.reads) r->gen = -1;   /* still arriving: ignored */
        for (const GiVol& v : g_gi.vols) gi_stash(v);
        g_gi.vols.clear();
        g_bk.batch.reset();                  /* light of the old scene */
        g_gi.serial = serial;
    }
    for (GiVol& v : g_gi.vols)
        if (!v.follow && v.bakeSerial != bakeSerial) { if (v.bakeSerial >= 0) gi_restart(v); v.bakeSerial = bakeSerial; }
    /* volumes gone for a while are dropped (their bake kept aside) */
    for (const GiVol& v : g_gi.vols) if (g_gi.frame - v.lastFrame > 120) gi_stash(v);
    g_gi.vols.erase(std::remove_if(g_gi.vols.begin(), g_gi.vols.end(),
        [](const GiVol& v) { return g_gi.frame - v.lastFrame > 120; }), g_gi.vols.end());
    g_gi.rowsFrame = -1;
    A->giActive = false;
}

extern "C" void fb_gi_volume2(int id, const float xform[16], const float p[4], unsigned long long key) {
    if (!A || !A->engine || !xform || !p || !gi_ready()) return;
    int active = 0;
    for (const GiVol& v : g_gi.vols) if (v.lastFrame == g_gi.frame) ++active;
    if (active >= kGiMaxVol) return;
    GiVol* v = nullptr;
    for (GiVol& x : g_gi.vols) if (x.id == id) { v = &x; break; }
    bool fresh = false;
    if (!v) { g_gi.vols.push_back(GiVol{}); v = &g_gi.vols.back(); v->id = id; fresh = true; }
    v->lastFrame = g_gi.frame;
    A->giActive = A->giScene != nullptr;
    v->strength = std::max(0.f, p[0]);
    v->live = p[1] > 0.5f ? 1 : 0;
    int detail = std::clamp((int)std::lround(p[2]), 1, 3);
    /* moving, resizing or a new detail rebuilds the grid */
    uint64_t sk = 1469598103934665603ull;
    auto mix = [&](const void* d, size_t n) {
        const unsigned char* c = (const unsigned char*)d;
        for (size_t i = 0; i < n; ++i) { sk ^= c[i]; sk *= 1099511628211ull; }
    };
    for (int i = 0; i < 16; ++i) { float q = std::round(xform[i] * 1000.f); mix(&q, sizeof q); }
    mix(&detail, sizeof detail);
    bool rebuilt = false;
    if (sk != v->shapeKey || v->sh.empty()) {
        int oldZ = v->n[2];
        v->shapeKey = sk;
        v->detail = detail;
        v->xf = mat_from(xform);
        v->inv = inverse(v->xf);
        gi_size(*v, float3{ length(v->xf[0].xyz), length(v->xf[1].xyz), length(v->xf[2].xyz) });
        gi_alloc(*v);
        if (v->n[2] != oldZ) v->zOff = -1;
        rebuilt = true;
    }
    if (v->zOff < 0 && !gi_place(*v)) return;
    if (rebuilt || key != v->contentKey) {
        bool first = rebuilt || fresh;
        v->contentKey = key;
        if (!gi_adopt_saved(*v) && !first) gi_restart(*v);
    }
}

/* A grid of n probes that stays around a point near the camera (the scene's Bounce Light).
   p: strength (1 = 100%), units between probes, a game is running (0/1), the
   point (x, y, z). */
extern "C" void fb_gi_follow(int id, const int n[3], const float p[6]) {
    if (!A || !A->engine || !n || !p || p[1] <= 0.f || !gi_ready()) return;
    int active = 0;
    for (const GiVol& v : g_gi.vols) if (v.lastFrame == g_gi.frame) ++active;
    if (active >= kGiMaxVol) return;
    GiVol* v = nullptr;
    for (GiVol& x : g_gi.vols) if (x.id == id) { v = &x; break; }
    if (!v) { g_gi.vols.push_back(GiVol{}); v = &g_gi.vols.back(); v->id = id; }
    v->lastFrame = g_gi.frame;
    v->follow = true;
    v->live = 1;
    v->strength = std::max(0.f, p[0]);
    v->cell = p[1];
    v->playing = p[2] > 0.5f;
    for (int a = 0; a < 3; ++a) v->n[a] = std::clamp(n[a], 2, kGiAxis);
    v->eye = float3{ p[3], p[4], p[5] };
    if (v->zOff < 0 && !gi_place(*v)) return;
    g_gi.following = true;
    gi_follow_eye(*v);
}

extern "C" void fb_gi_load(int id, unsigned long long key, const int n[3], const float* data, int floats) {
    if (!A || !n || !data || floats <= 0) return;
    GiSaved s;
    s.key = key;
    s.n[0] = n[0]; s.n[1] = n[1]; s.n[2] = n[2];
    s.data.assign(data, data + floats);
    g_gi.saved[id] = std::move(s);
    /* a volume already here takes it at once */
    for (GiVol& v : g_gi.vols)
        if (v.id == id && v.contentKey == key) gi_adopt_saved(v);
}

/* A finished bake: returns the float count (kGiFloats a probe) and fills key
   and n; writes into out only when it has room. 0 = nothing finished. */
extern "C" int fb_gi_export(int id, unsigned long long* key, int n[3], float* out, int cap) {
    if (!A) return 0;
    for (const GiVol& v : g_gi.vols) {
        if (v.id != id || v.pass < kGiDone || !v.hasData) continue;
        int count = gi_count(v);
        int floats = count * kGiFloats;
        if (key) *key = v.contentKey;
        if (n) { n[0] = v.n[0]; n[1] = v.n[1]; n[2] = v.n[2]; }
        if (out && cap >= floats) {
            for (int i = 0; i < count; ++i) {
                float* d = out + (size_t)i * kGiFloats;
                std::copy(v.sh.begin() + (ptrdiff_t)i * 16, v.sh.begin() + (ptrdiff_t)i * 16 + 16, d);
                std::copy(v.reach.begin() + (ptrdiff_t)i * 6, v.reach.begin() + (ptrdiff_t)i * 6 + 6, d + 16);
                d[22] = v.valid[(size_t)i] ? 1.f : 0.f;
                d[23] = 0.f;
            }
        }
        return floats;
    }
    return 0;
}

/* 0..100 while baking, 100 when done (and live), -1 when unknown. */
extern "C" int fb_gi_progress(int id) {
    if (!A) return -1;
    for (const GiVol& v : g_gi.vols) {
        if (v.id != id) continue;
        if (v.pass >= kGiDone) return 100;
        int count = std::max(1, gi_count(v));
        int start = v.startPass;
        int total = (std::max(kGiPasses + 1, v.pass + 1) - start) * count;   /* most bakes settle by then */
        int done = (v.pass - start) * count + v.cursor;
        return std::clamp(done * 100 / std::max(1, total), 0, 99);
    }
    return -1;
}

/* Live volumes: something changed in this world-space box (a light moved,
   a lamp changed color, a crate was pushed). Probes there, plus a margin of
   reach, are captured first; the rest catch up in the background. */
extern "C" void fb_gi_dirty(int id, const float lo[3], const float hi[3], float reach) {
    if (!A || !lo || !hi) return;
    for (GiVol& v : g_gi.vols) {
        if (v.id != id || !v.live || v.pass < kGiDone) continue;
        float3 c{ (lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f };
        float r = 0.5f * length(float3{ hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2] }) + std::max(0.f, reach);
        if (v.follow) { gi_change_follow(v, c, r); continue; }
        gi_mark_dirty(v, c, r);
    }
}

extern "C" void fb_gi_show(int id) {
    if (!A) return;
    g_gi.show.push_back(id);
}

extern "C" void fb_sun(float dx, float dy, float dz, float r, float g, float b, float lux, int shadows) {
    if (!A || !A->engine) return;
    float3 d = norm3(dx, dy, dz);
    /* Water's sun glint uses the first sun of the frame. */
    if (A->sunCol[0] + A->sunCol[1] + A->sunCol[2] <= 0.f) {
        float m = std::max(std::max(r, g), std::max(b, 1e-4f));
        float k = std::clamp(lux / 32000.f, 0.f, 2.f) / m;
        A->sunDir[0] = d.x; A->sunDir[1] = d.y; A->sunDir[2] = d.z;
        A->sunCol[0] = std::max(r * k, 1e-4f); A->sunCol[1] = g * k; A->sunCol[2] = b * k;
    }
    auto& em = utils::EntityManager::get();
    utils::Entity e = em.create();
    float soft = A->nextSoft;
    int want = A->nextCast;
    A->nextCast = -1;
    A->nextSoft = 1.f;
    LightManager::ShadowOptions so;
    /* Shadows reach shDist meters and fade out over the last tenth (the
       materials are built with shadowFarAttenuation). Cascades split that
       reach; the first covers only the nearest few meters, where the camera
       is, so close shadows stay sharp. */
    const int q = A->shQuality;
    /* Soft shadows keep four 16-bit moments per texel plus mips, so a 4096
       map set runs to most of a gigabyte; High tightens the cascades instead. */
    so.mapSize = q >= 1 ? 2048 : 1024;
    so.shadowCascades = q == 0 ? 3 : 4;
    float far = std::clamp(A->shDist, 10.f, A->camFar);
    so.shadowFar = far;
    float zn = A->camNear;
    float span = std::max(far - zn, 1.f);
    const float split4[3] = { q >= 2 ? 0.02f : 0.035f, q >= 2 ? 0.08f : 0.13f, q >= 2 ? 0.3f : 0.4f };
    const float split3[2] = { 0.07f, 0.3f };
    float prev = 0.001f;
    for (int i = 0; i < so.shadowCascades - 1; ++i) {
        float c = so.shadowCascades == 4 ? split4[i] : split3[i];
        /* the first cascade never shrinks below 3 m (2 m on High) or grows past 12 m */
        float m = far * c;
        if (i == 0) m = std::clamp(m, q >= 2 ? 2.f : 3.f, 12.f);
        float t = (m - zn) / span;
        if (t < prev + 0.001f) t = prev + 0.001f;
        if (t > 0.9f) t = 0.9f;
        so.cascadeSplitPositions[i] = t;
        prev = t;
    }
    so.shadowNearHint = 1.0f;
    so.shadowFarHint = std::min(far, 90.f);
    /* snap the maps to whole texels, so edges do not crawl as the camera moves */
    so.stable = q >= 1;
    /* contact shadows are kContactShader's, not Filament's */
    so.screenSpaceContactShadows = false;
    /* Soft edges: the blur grows by this much per meter between the object
       and where its shadow lands. The real sun (half a degree) gives 1 cm a
       meter, which reads as hard-edged in a game; sky light softens real
       shadows further, so 1 = 4 cm a meter. */
    so.shadowBulbRadius = 0.04f * std::max(soft, 0.01f);
    so.maxPenumbraRatio = 25.f;
    so.normalBias = 1.5f;
    bool cast = shadows && A->shadows && want != 0;
    bk_sun(d, r, g, b, lux, cast);
#ifdef __EMSCRIPTEN__
    ++g_progSuns;
    g_progCast |= cast;
#endif
    LightManager::Builder(cast ? LightManager::Type::SUN : LightManager::Type::DIRECTIONAL)
        .color(LinearColor{ r, g, b })
        .intensity(lux > 1.f ? lux : 1.f)
        .direction(d)
        .castShadows(cast)
        .shadowOptions(so)
        .lightChannel(1, true)   /* volumetric fog listens on channel 1 */
        .build(*A->engine, e);
    A->scene->addEntity(e);
    track_entity(e);
    if (A->giActive && A->giScene) {
        if (!cast) { A->giScene->addEntity(e); return; }
        /* the captures' sun: one 1024 map over the near 60 units */
        LightManager::ShadowOptions gso;
        gso.mapSize = 1024;
        gso.shadowCascades = 1;
        gso.shadowNearHint = 0.5f;
        gso.shadowFarHint = 60.0f;
        utils::Entity ge = em.create();
        LightManager::Builder(LightManager::Type::DIRECTIONAL)
            .color(LinearColor{ r, g, b })
            .intensity(lux > 1.f ? lux : 1.f)
            .direction(d)
            .castShadows(true)
            .shadowOptions(gso)
            .build(*A->engine, ge);
        A->giScene->addEntity(ge);
        track_entity(ge);
    }
}

/* Shadow options for a point or spot light, from fb_light_shadow; clears it. */
static bool g_lampCast = false;
static LightManager::ShadowOptions lamp_shadow_options() {
    LightManager::ShadowOptions so;
    float soft = A->nextSoft;
    g_lampCast = A->nextCast == 1 && A->shadows;
    A->nextCast = -1;
    A->nextSoft = 1.f;
    so.mapSize = A->shQuality == 0 ? 512 : 1024;
    so.shadowNearHint = 0.05f;
    /* a bulb a few centimeters across, scaled by softness */
    so.shadowBulbRadius = 0.05f * std::max(soft, 0.01f);
    so.maxPenumbraRatio = 4.f;
    so.normalBias = 1.5f;
    return so;
}

extern "C" void fb_light_shadow(int cast, float soft) {
    if (!A) return;
    A->nextCast = cast;
    A->nextSoft = std::clamp(soft, 0.f, 8.f);
}

/* Vertex lighting for this frame's objects: see filament_vertex.inl. cell: the
   widest gap between corners on boxes and cylinders, in meters. */
extern "C" void fb_vertex(int on, float cell) {
    g_vtx.on = on != 0;
    g_vtx.cell = std::clamp(cell, 0.1f, 100.f);
}

extern "C" void fb_shadows(const float* v, int n) {
    if (!A || !A->engine || !A->view) return;
    float p[5] = { 1.f, 1.f, 150.f, 1.f, 0.3f };
    if (v) for (int i = 0; i < n && i < 5; ++i) p[i] = v[i];
    A->shQuality = std::clamp((int)std::lround(p[0]), 0, 2);
    A->shSoft = std::clamp(p[1], 0.f, 8.f);
    A->shDist = std::clamp(p[2], 10.f, 4000.f);
    A->shContact = p[3] > 0.5f ? 1 : 0;
    A->shReach = std::clamp(p[4], 0.02f, 5.f);
    /* contact shadows fade out by 40 m, or the shadow distance if nearer */
    A->contactParam = A->shContact && A->shadows
        ? float4{ 1.f, A->shReach, A->shQuality >= 2 ? 20.f : (A->shQuality == 1 ? 12.f : 8.f), std::min(40.f, A->shDist) }
        : float4{ 0, 0, 0, 0 };
    /* Low keeps the hard-edged PCF maps. Medium and High use PCSS: sharp
       where an object meets the ground, softer as the shadow stretches away. */
    bool soft = A->shQuality >= 1 && A->shSoft > 0.01f;
    A->view->setShadowType(soft ? ShadowType::PCSS : ShadowType::PCF);
    if (soft) {
        SoftShadowOptions sso;
        sso.penumbraScale = A->shSoft;
        A->view->setSoftShadowOptions(sso);
        /* Smooth the outlines drawn into the maps. The blur is only a texel or
           two wide close up, so without this their stairs show as waves. */
        VsmShadowOptions vso;
        vso.msaaSamples = g_glOnD3D12 ? 1 : 4;   /* that driver returns empty maps, so all is in shadow */
        A->view->setVsmShadowOptions(vso);
    }
}

extern "C" void fb_point(float x, float y, float z, float r, float g, float b, float candela, float radius) {
    if (!A || !A->engine) return;
    if (radius < 0.05f) radius = 0.05f;
    LightManager::ShadowOptions lso = lamp_shadow_options();
    bool lamp_cast = g_lampCast;
    auto& em = utils::EntityManager::get();
    utils::Entity e = em.create();
    LightManager::Builder(LightManager::Type::POINT)
        .color(LinearColor{ r, g, b })
        .intensityCandela(candela > 1.f ? candela : 1.f)
        .position(float3{ x, y, z })
        .falloff(radius)
        .castShadows(lamp_cast)
        .shadowOptions(lso)
        .build(*A->engine, e);
    A->scene->addEntity(e);
    if (A->giActive && A->giScene) A->giScene->addEntity(e);
    track_entity(e);
    float k = candela > 1.f ? candela : 1.f;
    g_fog.lamps.push_back({ float3{ x, y, z }, float3{ 0, -1, 0 }, float3{ r * k, g * k, b * k }, radius, 1.f, -2.f });
    vtx_lamp({ float3{ x, y, z }, float3{ 0, -1, 0 }, float3{ r * k, g * k, b * k }, radius, 1.f, -2.f, lamp_cast });
}

extern "C" void fb_spot(float x, float y, float z, float dx, float dy, float dz,
                        float r, float g, float b, float candela, float radius,
                        float inner_rad, float outer_rad) {
    if (!A || !A->engine) return;
    if (radius < 0.05f) radius = 0.05f;
    if (outer_rad < inner_rad) outer_rad = inner_rad;
    LightManager::ShadowOptions lso = lamp_shadow_options();
    bool lamp_cast = g_lampCast;
    auto& em = utils::EntityManager::get();
    utils::Entity e = em.create();
    LightManager::Builder(LightManager::Type::SPOT)
        .color(LinearColor{ r, g, b })
        .intensityCandela(candela > 1.f ? candela : 1.f)
        .position(float3{ x, y, z })
        .direction(norm3(dx, dy, dz))
        .falloff(radius)
        .spotLightCone(inner_rad, outer_rad)
        .castShadows(lamp_cast)
        .shadowOptions(lso)
        .build(*A->engine, e);
    A->scene->addEntity(e);
    if (A->giActive && A->giScene) A->giScene->addEntity(e);
    track_entity(e);
    float k = candela > 1.f ? candela : 1.f;
    g_fog.lamps.push_back({ float3{ x, y, z }, norm3(dx, dy, dz), float3{ r * k, g * k, b * k }, radius,
                            std::max(std::cos(inner_rad), std::cos(outer_rad) + 1e-3f), std::cos(outer_rad) });
    vtx_lamp({ float3{ x, y, z }, norm3(dx, dy, dz), float3{ r * k, g * k, b * k }, radius,
               std::cos(inner_rad), std::cos(outer_rad), lamp_cast });
}

extern "C" void fb_ambient(float r, float g, float b) {
    if (!A || !A->engine) return;
    /* Same scale as fb_sun (32000 lux per unit of light color, Lambert 1/pi),
       so ambient 0.42 here matches ambient 0.42 in the OpenGL path. A flat
       ambient ignores the surface normal and leaves normal maps invisible
       outside direct light; the y term makes it a sky above / ground below. */
    const float scale = 32000.0f / 3.14159265f;
    float3 base{ r, g, b };
    g_fog.amb[0] = r; g_fog.amb[1] = g; g_fog.amb[2] = b;
    g_bk.ambient = base;
    float3 sh[4] = { base, base * 0.35f, float3{ 0, 0, 0 }, float3{ 0, 0, 0 } };
    if (A->ibl) {
        A->scene->setIndirectLight(nullptr);
        A->engine->destroy(A->ibl);
        A->ibl = nullptr;
    }
    /* Nothing holds these any more: swap in a fresh probe capture, drop
       textures that were replaced while the old light still used them. */
    for (Texture* t : A->deadTex) A->engine->destroy(t);
    A->deadTex.clear();
    if (A->probeNext) {
        if (A->probeOn) {
            if (A->probeTex) A->engine->destroy(A->probeTex);
            A->probeTex = A->probeNext;
        } else {
            A->engine->destroy(A->probeNext);
        }
        A->probeNext = nullptr;
    }
    if (!A->probeOn && A->probeTex) { A->engine->destroy(A->probeTex); A->probeTex = nullptr; }
    /* The sky and the probe are stored as they look on screen, and the light's
       intensity times the camera exposure is about 1, so a reflection is as
       bright as the thing it shows. */
    IndirectLight::Builder ib;
    ib.irradiance(2, sh).intensity(scale);
    if (Texture* refl = refl_source()) ib.reflections(refl);
    A->ibl = ib.build(*A->engine);
    A->scene->setIndirectLight(A->ibl);
}

extern "C" void fb_sky(const unsigned char* const faces[6], const int wh[12], const char* stamp) {
    if (!A || !A->engine) return;
    if (!faces || !wh) {
        if (!A->skyTex) return;
        if (A->sky) { A->scene->setSkybox(nullptr); A->engine->destroy(A->sky); A->sky = nullptr; }
        A->engine->destroy(A->skyTex);
        A->skyTex = nullptr;
        A->skyStamp.clear();
        if (A->skyRefl) { A->deadTex.push_back(A->skyRefl); A->skyRefl = nullptr; }
        if (A->probeOn) A->probeWait = kProbeDelay;
        A->sky = Skybox::Builder().color({ A->clearR, A->clearG, A->clearB, 1 }).build(*A->engine);
        A->scene->setSkybox(A->sky);
        return;
    }
    std::string mark = stamp ? stamp : "";
    if (A->skyTex && mark == A->skyStamp) return;
    int w = wh[0], h = wh[1];
    if (w < 1 || h < 1) return;
    for (int i = 0; i < 6; ++i) {
        if (!faces[i] || wh[i * 2] != w || wh[i * 2 + 1] != h) return;
    }
    Texture* tex = Texture::Builder()
        .width((uint32_t)w).height((uint32_t)h).levels(1)
        .sampler(Texture::Sampler::SAMPLER_CUBEMAP)
        .format(Texture::InternalFormat::SRGB8)
        .build(*A->engine);
    if (!tex) return;
    for (int face = 0; face < 6; ++face) {
        auto* bytes = new std::vector<unsigned char>((size_t)w * h * 3);
        for (int y = 0; y < h; ++y) {
            const unsigned char* src = faces[face] + (size_t)(h - 1 - y) * w * 3;
            std::memcpy(bytes->data() + (size_t)y * w * 3, src, (size_t)w * 3);
        }
        tex->setImage(*A->engine, 0, 0, 0, (uint32_t)face, (uint32_t)w, (uint32_t)h, 1,
            Texture::PixelBufferDescriptor(bytes->data(), bytes->size(),
                Texture::Format::RGB, Texture::Type::UBYTE, free_buf, bytes));
    }
    Skybox* sky = Skybox::Builder().environment(tex).showSun(false).build(*A->engine);
    if (!sky) { A->engine->destroy(tex); return; }
    if (A->sky) { A->scene->setSkybox(nullptr); A->engine->destroy(A->sky); }
    if (A->skyTex) A->engine->destroy(A->skyTex);
    A->sky = sky;
    A->skyTex = tex;
    A->skyStamp = mark;
    A->scene->setSkybox(sky);
    build_sky_refl(faces, w, h);
    if (A->probeOn) A->probeWait = kProbeDelay;
}

extern "C" void fb_prim(int kind, const float xform[16], int r, int g, int b, int a,
                        int cast_shadow, int mode) {
    EmisScope emisScope;
    if (!A || !A->engine || kind < 1 || kind > 3 || !A->unit[kind].vb) return;
    if (a < 8) return;
    /* mode 2 is a selection hull (see hull_mi). mode 1 is an unlit depth-tested mesh. */
    MaterialInstance* mi = mode == 0 ? lit_mi(r, g, b, a, 0) : mode == 2 ? hull_mi(r, g, b) : unlit_mi(r, g, b, a, 0);
    int cast = (mode == 0 && a >= 250) ? cast_shadow : 0;
    int pri = mode == 2 ? 3 : mode == 0 ? (a < 250 ? 5 : 4) : 6;
    if (mode == 0 && a >= 250 && (A->drawLayer & 1)) gi_note_solid(kind, xform);
    if (mode == 0) {
        gi_note_box(xform, float3{ -0.5f }, float3{ 0.5f });
        bk_note(kind, xform, float3{ -0.5f }, float3{ 0.5f }, r, g, b, a, cast != 0, float3{ 1.f });
    }
    const GpuMesh* fine = mode == 0 ? vtx_shape(kind, mat_from(xform)) : nullptr;
    const GpuMesh& shape = fine ? *fine : A->unit[kind];
    A->meshCull = true;                      /* unit shapes fill the bounds add_mesh gives */
    add_mesh(shape.vb, shape.ib, shape.count, mat_from(xform), mi, cast, pri, true,
             mode == 0 ? A->drawLayer : 2);
    A->meshCull = false;
}

extern "C" void fb_prim_maps(int kind, const float xform[16], int r, int g, int b, int a,
                             int cast_shadow, int mode,
                             const unsigned char* albedo, int aw, int ah,
                             const unsigned char* normal, int nw, int nh,
                             const unsigned char* metal, int mw, int mh,
                             const unsigned char* rough, int rw, int rh,
                             const unsigned char* height, int hw, int hh) {
    EmisScope emisScope;
    if (!A || !A->engine || kind < 1 || kind > 3 || !A->unit[kind].vb) return;
    if (a < 8) return;
    if (mode != 0) {
        fb_prim(kind, xform, r, g, b, a, cast_shadow, mode);
        return;
    }
    bool mapped = (albedo && aw > 0 && ah > 0)
               || (normal && nw > 0 && nh > 0)
               || (metal && mw > 0 && mh > 0)
               || (rough && rw > 0 && rh > 0)
               || (height && hw > 0 && hh > 0)
               || emis_map_pending();
    if (!mapped) {
        fb_prim(kind, xform, r, g, b, a, cast_shadow, mode);
        return;
    }
    static const unsigned char kWhite[3] = { 255, 255, 255 };
    if (!(albedo && aw > 0 && ah > 0)) { albedo = kWhite; aw = 1; ah = 1; }
    MaterialInstance* mi = lit_mi(r, g, b, a, 1);
    apply_maps(mi, albedo, aw, ah, normal, nw, nh, metal, mw, mh, rough, rw, rh, height, hw, hh);
    int cast = a >= 250 ? cast_shadow : 0;
    if (a >= 250 && (A->drawLayer & 1)) gi_note_solid(kind, xform);
    gi_note_box(xform, float3{ -0.5f }, float3{ 0.5f });
    if (g_gi.following) bk_note(kind, xform, float3{ -0.5f }, float3{ 0.5f }, r, g, b, a, cast != 0, bk_average(albedo, aw, ah));
    const GpuMesh* fine = vtx_shape(kind, mat_from(xform));
    const GpuMesh& shape = fine ? *fine : A->unit[kind];
    A->meshCull = true;
    add_mesh(shape.vb, shape.ib, shape.count, mat_from(xform), mi, cast,
             a < 250 ? 5 : 4, true, A->drawLayer);
    A->meshCull = false;
}

extern "C" void fb_model(const void* key,
                         const float* pos, const float* nrm, const float* uv, int count,
                         const float xform[16], int r, int g, int b, int a, int cast_shadow,
                         const unsigned char* albedo, int aw, int ah,
                         const unsigned char* normal, int nw, int nh,
                         const unsigned char* metal, int mw, int mh,
                         const unsigned char* rough, int rw, int rh,
                         const unsigned char* height, int hw, int hh) {
    EmisScope emisScope;
    if (!A || !A->engine || !key || count < 3 || a < 8) return;
    GpuMesh& mesh = A->models[key];
    const SkinPending* skin = g_skin.jo && g_skin.we && g_skin.mats && g_skin.n > 0 && g_skin.n <= 255 ? &g_skin : nullptr;
    if (!cache_mesh(mesh, pos, nrm, uv, count, skin)) return;
    bool mapped = (albedo && aw > 0 && ah > 0)
               || (normal && nw > 0 && nh > 0)
               || (metal && mw > 0 && mh > 0)
               || (rough && rw > 0 && rh > 0)
               || (height && hw > 0 && hh > 0)
               || (emis_map_pending() && uv);
    static const unsigned char kWhite[3] = { 255, 255, 255 };
    if (mapped && !(albedo && aw > 0 && ah > 0)) { albedo = kWhite; aw = 1; ah = 1; }
    MaterialInstance* mi = lit_mi(r, g, b, a, mapped ? 1 : 0);
    if (mapped)
        apply_maps(mi, albedo, aw, ah, normal, nw, nh, metal, mw, mh, rough, rw, rh, height, hw, hh);
    int cast = a >= 250 ? cast_shadow : 0;
    gi_note_box(xform, mesh.lo, mesh.hi);
    if (g_gi.following && !skin)
        bk_note(5, xform, mesh.lo, mesh.hi, r, g, b, a, cast != 0, float3{ 1.f },
                bk_mesh((uint64_t)(uintptr_t)key, pos, nrm, uv, count, mapped ? albedo : nullptr, aw, ah, std::max(g_matTile, 0.25f)));
    /* a model standing still has known bounds; a posed one may reach outside them */
    const Box box{ (mesh.lo + mesh.hi) * 0.5f, (mesh.hi - mesh.lo) * 0.5f + 0.01f };
    if (!skin) g_meshBox = &box;
    add_mesh(mesh.vb, mesh.ib, mesh.count, mat_from(xform), mi, cast, a < 250 ? 5 : 4, true, A->drawLayer, skin);
}

extern "C" void fb_sheet(const void* key, const float* pos, int cols, int rows,
                         int r, int g, int b, int a, int cast_shadow,
                         const unsigned char* albedo, int aw, int ah,
                         const unsigned char* normal, int nw, int nh,
                         const unsigned char* metal, int mw, int mh,
                         const unsigned char* rough, int rw, int rh,
                         const unsigned char* height, int hw, int hh) {
    EmisScope emisScope;
    if (!A || !A->engine || !key || !pos || cols < 2 || rows < 2 || a < 8) return;
    const size_t n = (size_t)cols * rows;
    GpuMesh& m = A->models[key];
    if (m.vb && (m.cols != cols || m.sheet.size() != n * 3)) destroy_mesh(m);
    const bool fresh = !m.vb;
    struct V { float p[3]; float q[4]; float u, v; };
    if (fresh) {
        m.vb = VertexBuffer::Builder()
            .vertexCount((uint32_t)n).bufferCount(1)
            .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, sizeof(V))
            .attribute(VertexAttribute::TANGENTS, 0, VertexBuffer::AttributeType::FLOAT4, 12, sizeof(V))
            .attribute(VertexAttribute::UV0, 0, VertexBuffer::AttributeType::FLOAT2, 28, sizeof(V))
            .build(*A->engine);
        auto* idx = new std::vector<unsigned char>((size_t)(cols - 1) * (rows - 1) * 6 * sizeof(uint32_t));
        auto* o = reinterpret_cast<uint32_t*>(idx->data());
        for (int j = 0; j + 1 < rows; ++j) for (int i = 0; i + 1 < cols; ++i) {
            const uint32_t p = (uint32_t)(j * cols + i), q = p + cols;
            const uint32_t t[6] = { p, q, q + 1, p, q + 1, p + 1 };
            for (uint32_t v : t) *o++ = v;
        }
        m.count = (uint32_t)(idx->size() / sizeof(uint32_t));
        m.ib = IndexBuffer::Builder().indexCount(m.count).bufferType(IndexBuffer::IndexType::UINT).build(*A->engine);
        if (!m.vb || !m.ib) { delete idx; destroy_mesh(m); return; }
        m.ib->setBuffer(*A->engine, IndexBuffer::BufferDescriptor(idx->data(), idx->size(), free_buf, idx));
        m.cols = cols;
    }
    if (fresh || std::memcmp(m.sheet.data(), pos, n * 12) != 0) {
        m.sheet.assign(pos, pos + n * 3);
        auto* heap = new std::vector<unsigned char>(n * sizeof(V));
        auto* o = reinterpret_cast<V*>(heap->data());
        auto at = [&](int i, int j) { const float* p = pos + ((size_t)j * cols + i) * 3; return float3{ p[0], p[1], p[2] }; };
        m.lo = m.hi = at(0, 0);
        for (int j = 0; j < rows; ++j) for (int i = 0; i < cols; ++i, ++o) {
            const float3 p = at(i, j);
            const float3 across = at(std::min(i + 1, cols - 1), j) - at(std::max(i - 1, 0), j);
            const float3 up = at(i, std::max(j - 1, 0)) - at(i, std::min(j + 1, rows - 1));
            float3 N = cross(across, up);
            const float nl = length(N);
            N = nl > 1e-12f ? N * (1.f / nl) : float3{ 0, 0, 1 };
            float3 T = across - N * dot(N, across);
            const float tl = length(T);
            T = tl > 1e-9f ? T * (1.f / tl) : normalize(cross(std::fabs(N.y) < 0.9f ? float3{ 0, 1, 0 } : float3{ 1, 0, 0 }, N));
            const quatf q = mat3f::packTangentFrame(mat3f{ T, cross(N, T), N });
            *o = V{ { p.x, p.y, p.z }, { q.x, q.y, q.z, q.w }, (float)i / (cols - 1), 1.f - (float)j / (rows - 1) };
            m.lo = min(m.lo, p);
            m.hi = max(m.hi, p);
        }
        m.vb->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(heap->data(), heap->size(), free_buf, heap));
    }
    const bool mapped = (albedo && aw > 0 && ah > 0) || (normal && nw > 0 && nh > 0) || (metal && mw > 0 && mh > 0)
                     || (rough && rw > 0 && rh > 0) || (height && hw > 0 && hh > 0) || emis_map_pending();
    static const unsigned char kWhite[3] = { 255, 255, 255 };
    if (mapped && !(albedo && aw > 0 && ah > 0)) { albedo = kWhite; aw = 1; ah = 1; }
    MaterialInstance* mi = lit_mi(r, g, b, a, mapped ? 1 : 0);
    if (mapped)
        apply_maps(mi, albedo, aw, ah, normal, nw, nh, metal, mw, mh, rough, rw, rh, height, hw, hh);
    const Box box{ (m.lo + m.hi) * 0.5f, (m.hi - m.lo) * 0.5f + 0.01f };
    g_meshBox = &box;
    add_mesh(m.vb, m.ib, m.count, mat4f(), mi, a >= 250 ? cast_shadow : 0, a < 250 ? 5 : 4, true, A->drawLayer);
}

/* Drop the GPU copy cached for key so the next fb_model uploads new vertices. */
extern "C" void fb_model_forget(const void* key) {
    if (!A || !A->engine || !key) return;
    auto it = A->models.find(key);
    if (it == A->models.end()) return;
    destroy_mesh(it->second);
    A->models.erase(it);
    g_bk.meshes.clear();                     /* a new model may get this address */
}

extern "C" void fb_tris(const float* pos, const float* nrm, int count, const float xform[16],
                        int r, int g, int b, int a,
                        int lit, int depth_test, int depth_write, int cast_shadow) {
    EmisScope emisScope;
    if (!A || !A->engine || !pos || count < 3 || a < 1) return;
    (void)depth_write;
    const bool litMesh = lit && nrm;
    const uint64_t key = tri_hash(pos, litMesh ? nrm : nullptr, count, litMesh ? 1 : 0);
    auto hit = g_triCache.find(key);
    const bool reuse = hit != g_triCache.end();   /* renderables can share buffers */
    VertexBuffer* vb = nullptr;
    IndexBuffer* ib = nullptr;
    if (reuse) {
        vb = hit->second.vb;
        ib = hit->second.ib;
    } else {
        if (litMesh) {
            std::vector<quatf> q;
            build_tangents(pos, nrm, nullptr, count, q);
            vb = make_vb(pos, q.data(), nullptr, count, false);
        } else {
            vb = make_pos_vb(pos, count);
        }
        ib = make_ib((uint32_t)count);
        if (!vb || !ib) {
            if (vb) A->engine->destroy(vb);
            if (ib) A->engine->destroy(ib);
            return;
        }
    }
    const bool cached = true;   /* the cache owns the buffers */
    g_triCache[key] = TriGeo{ vb, ib, A->frameNo };
    if (litMesh) {
        MaterialInstance* mi = lit_mi(r, g, b, a, 0);
        if (g_gi.following) {
            float3 lo{ pos[0], pos[1], pos[2] }, hi = lo;
            for (int i = 1; i < count; ++i) {
                float3 p{ pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2] };
                lo = min(lo, p);
                hi = max(hi, p);
            }
            gi_note_box(xform, lo, hi);
            bk_note(5, xform, lo, hi, r, g, b, a, a >= 250 && cast_shadow, float3{ 1.f }, bk_mesh(key, pos, nrm, nullptr, count, nullptr, 0, 0, 1.f));
        }
        add_mesh(vb, ib, (uint32_t)count, mat_from(xform), mi, a >= 250 ? cast_shadow : 0, a < 250 ? 5 : 4, cached,
                 A->drawLayer);
        return;
    }
    int front = depth_test ? 0 : 1;
    int pri = depth_test == 2 ? 3 : front ? 6 : 5;
    MaterialInstance* mi = depth_test == 2 ? hull_mi(r, g, b) : unlit_mi(r, g, b, a, front);
    add_mesh(vb, ib, (uint32_t)count, mat_from(xform), mi, 0, pri, cached, 2);
}

extern "C" void fb_line(float x1, float y1, float z1, float x2, float y2, float z2,
                        int r, int g, int b, int a, int depth_test) {
    if (!A || a < 1) return;
    LineRec L;
    L.a[0] = x1; L.a[1] = y1; L.a[2] = z1;
    L.b[0] = x2; L.b[1] = y2; L.b[2] = z2;
    L.r = (uint8_t)r; L.g = (uint8_t)g; L.bcol = (uint8_t)b; L.alpha = (uint8_t)a;
    L.depth = depth_test ? 1 : 0;
    A->lines.push_back(L);
}

/* Rain: sprites after this add light rather than cover what is behind
   (add 0..1, gain the brightness); fb_sprite_add(0, 1) for normal again. */
float g_spriteAdd = 0.f, g_spriteGain = 1.f;
extern "C" void fb_sprite_add(float add, float gain) {
    g_spriteAdd = std::clamp(add, 0.f, 1.f);
    g_spriteGain = std::max(gain, 0.f);
}

/* The picture behind a sprite key, uploaded once. */
static Texture* sprite_tex(const void* key, const unsigned char* rgba, int tw, int th) {
    const uint64_t print = pic_print(rgba, (size_t)tw * th * 4);
    auto it = A->textures.find(key);
    if (it != A->textures.end() && it->second.w == tw && it->second.h == th && it->second.print == print) return it->second.tex;
    auto* bytes = new std::vector<unsigned char>(rgba, rgba + (size_t)tw * th * 4);
    Texture* tex = Texture::Builder()
        .width((uint32_t)tw).height((uint32_t)th).levels(1)
        .sampler(Texture::Sampler::SAMPLER_2D)
        .format(Texture::InternalFormat::SRGB8_A8)
        .build(*A->engine);
    if (!tex) { delete bytes; return nullptr; }
    tex->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(
        bytes->data(), bytes->size(), Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, bytes));
    if (it != A->textures.end() && it->second.tex) A->junkTex.push_back(it->second.tex);
    A->textures[key] = TexRec{ tex, tw, th, print };
    return tex;
}

extern "C" void fb_particles(unsigned long long id, int count, const float* p, int np, const float* data, int rev,
                             const void* key, const unsigned char* rgba, int tw, int th) {
    if (!A || !A->engine) return;
    Texture* image = key && rgba && tw > 0 && th > 0 ? sprite_tex(key, rgba, tw, th) : nullptr;
    fx_submit(id, count, p, np, data, rev, image);
}

/* n sprites of one picture in one draw (rain, snow): pos is 4 corners
   each (n * 12, in the order of fb_sprite's uv 0,1 1,1 1,0 0,0), col RGBA
   bytes each. Unsorted among themselves, so only for sprites alike. */
extern "C" void fb_sprite_batch(const void* key, const unsigned char* rgba, int tw, int th,
                                const float* pos, const unsigned char* col, int n,
                                float add, float gain) {
    if (!A || !A->engine || !A->spriteBatch || !key || !rgba || !pos || !col || n < 1 || tw < 1 || th < 1) return;
    Texture* tex = sprite_tex(key, rgba, tw, th);
    if (!tex) return;
    struct V { float p[3]; float u, v; unsigned char c[4]; };
    static const float kUv[8] = { 0, 1, 1, 1, 1, 0, 0, 0 };
    static const int kOrder[6] = { 0, 1, 2, 0, 2, 3 };
    uint32_t count = (uint32_t)n * 6;
    auto* heap = new std::vector<unsigned char>(count * sizeof(V));
    auto* verts = reinterpret_cast<V*>(heap->data());
    for (int s = 0; s < n; ++s)
        for (int i = 0; i < 6; ++i) {
            int k = kOrder[i];
            V& o = verts[s * 6 + i];
            o.p[0] = pos[s * 12 + k * 3]; o.p[1] = pos[s * 12 + k * 3 + 1]; o.p[2] = pos[s * 12 + k * 3 + 2];
            o.u = kUv[k * 2]; o.v = kUv[k * 2 + 1];
            for (int c = 0; c < 4; ++c) o.c[c] = col[s * 4 + c];
        }
    VertexBuffer* vb = VertexBuffer::Builder()
        .vertexCount(count).bufferCount(1)
        .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, sizeof(V))
        .attribute(VertexAttribute::UV0, 0, VertexBuffer::AttributeType::FLOAT2, 12, sizeof(V))
        .attribute(VertexAttribute::COLOR, 0, VertexBuffer::AttributeType::UBYTE4, 20, sizeof(V))
        .normalized(VertexAttribute::COLOR)
        .build(*A->engine);
    IndexBuffer* ib = make_ib(count);
    if (!vb || !ib) {
        delete heap;
        if (vb) A->engine->destroy(vb);
        if (ib) A->engine->destroy(ib);
        return;
    }
    vb->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(heap->data(), heap->size(), free_buf, heap));
    MaterialInstance* mi = A->spriteBatch->createInstance();
    mi->setParameter("image", tex, A->sampSprite);
    mi->setParameter("spriteMode", float2{ std::clamp(add, 0.f, 1.f), add > 0.f ? std::max(gain, 0.f) : 1.f });
    g_noReceive = true;   /* and so no shadows thrown either */
    add_mesh(vb, ib, count, mat4f(), mi, 0, 5, false, A->drawLayer);
}

extern "C" void fb_sprite(const void* key, const unsigned char* rgba, int tw, int th,
                          const float pos[12], const float uv[8],
                          int r, int g, int b, int a) {
    if (!A || !A->engine || !key || !rgba || !pos || !uv || tw < 1 || th < 1 || a < 1) return;
    Texture* tex = nullptr;
    const uint64_t print = pic_print(rgba, (size_t)tw * th * 4);
    auto it = A->textures.find(key);
    if (it != A->textures.end() && it->second.w == tw && it->second.h == th && it->second.print == print) tex = it->second.tex;
    else {
        auto* bytes = new std::vector<unsigned char>(rgba, rgba + (size_t)tw * th * 4);
        tex = Texture::Builder()
            .width((uint32_t)tw).height((uint32_t)th).levels(1)
            .sampler(Texture::Sampler::SAMPLER_2D)
            .format(Texture::InternalFormat::SRGB8_A8)
            .build(*A->engine);
        if (!tex) { delete bytes; return; }
        tex->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(
            bytes->data(), bytes->size(),
            Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, bytes));
        if (it != A->textures.end() && it->second.tex) A->junkTex.push_back(it->second.tex);
        A->textures[key] = TexRec{ tex, tw, th, print };
    }
    float triP[18], triU[12];
    int order[6] = { 0, 1, 2, 0, 2, 3 };
    for (int i = 0; i < 6; ++i) {
        int k = order[i];
        triP[i * 3] = pos[k * 3]; triP[i * 3 + 1] = pos[k * 3 + 1]; triP[i * 3 + 2] = pos[k * 3 + 2];
        triU[i * 2] = uv[k * 2]; triU[i * 2 + 1] = uv[k * 2 + 1];
    }
    struct V { float p[3]; float u, v; };
    auto* heap = new std::vector<unsigned char>(6 * sizeof(V));
    auto* verts = reinterpret_cast<V*>(heap->data());
    for (int i = 0; i < 6; ++i) {
        verts[i].p[0] = triP[i * 3]; verts[i].p[1] = triP[i * 3 + 1]; verts[i].p[2] = triP[i * 3 + 2];
        verts[i].u = triU[i * 2]; verts[i].v = triU[i * 2 + 1];
    }
    VertexBuffer* vb = VertexBuffer::Builder()
        .vertexCount(6).bufferCount(1)
        .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, sizeof(V))
        .attribute(VertexAttribute::UV0, 0, VertexBuffer::AttributeType::FLOAT2, 12, sizeof(V))
        .build(*A->engine);
    IndexBuffer* ib = make_ib(6);
    if (!vb || !ib) {
        delete heap;
        if (vb) A->engine->destroy(vb);
        if (ib) A->engine->destroy(ib);
        return;
    }
    vb->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(
        heap->data(), heap->size(), free_buf, heap));
    MaterialInstance* mi = A->sprite->createInstance();
    mi->setParameter("color", RgbaType::sRGB, float4{ r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f });
    mi->setParameter("image", tex, A->sampSprite);
    mi->setParameter("spriteMode", float2{ g_spriteAdd, g_spriteAdd > 0.f ? g_spriteGain : 1.f });
    /* with receivers as casters a sprite that took shadows would also
       throw them: every raindrop a dark streak on the ground */
    g_noReceive = true;
    add_mesh(vb, ib, 6, mat4f(), mi, 0, 5, false, A->drawLayer);
}

extern "C" int fb_project(float wx, float wy, float wz, float* sx, float* sy) {
    if (!A || !A->camera || A->width < 1 || A->height < 1) return 0;
    mat4 view = A->camera->getViewMatrix();
    mat4 proj = A->camera->getProjectionMatrix();
    mat4 vp = proj * view;
    double4 c = vp * double4{ wx, wy, wz, 1.0 };
    if (c.w <= 1e-8 && c.w >= -1e-8) return 0;
    double inv = 1.0 / c.w;
    double ndcX = c.x * inv;
    double ndcY = c.y * inv;
    /* Filament's clip w is positive in front with its projection; reject behind. */
    if (c.w < 0.0) return 0;
    if (sx) *sx = (float)((ndcX * 0.5 + 0.5) * (double)A->width);
    if (sy) *sy = (float)((1.0 - (ndcY * 0.5 + 0.5)) * (double)A->height);
    return 1;
}

extern "C" void fb_screen(float x0, float y0, float x1, float y1, int r, int g, int b, int a) {
    if (!A || a < 1) return;
    float pos[18] = {
        x0, y0, 0,  x1, y0, 0,  x1, y1, 0,
        x0, y0, 0,  x1, y1, 0,  x0, y1, 0
    };
    /* y0/y1 are already clip space. Unlit front material ignores depth.
       Device domain would be better, but the camera is perspective, so this
       quad is submitted in clip space through the overlay material instead
       when we only have a color. A tiny unlit mesh in NDC needs the device
       domain. Use the overlay material's domain by drawing with unlitFront
       in object space and an identity camera... that would be wrong.
       Submit through a device-space color path: reuse unlitFront only if the
       view is orthographic. Screen tints are rare; draw them as a device quad
       by temporarily using the overlay shader's domain via a dedicated call
       that builds a device-space vertex buffer and a color instance. */
    VertexBuffer* vb = make_pos_vb(pos, 6);
    IndexBuffer* ib = make_ib(6);
    if (!vb || !ib) {
        if (vb) A->engine->destroy(vb);
        if (ib) A->engine->destroy(ib);
        return;
    }
    /* unlitFront is object-space. A fullscreen tint in clip space needs the
       device domain. Build it on the overlay material by tinting in the
       instance... overlay samples a texture. Fall back to object-space unlit
       with depth off, positioned in clip space, which is only correct if the
       projection is identity. Set a custom path: the glue passes clip coords
       and we draw them with VertexDomain::DEVICE by using overlayMat's sibling
       unlitFront compiled as DEVICE. unlitFront is OBJECT. Recompile is done.
       Draw with unlitFront and rely on the caller passing world positions.
       The glue converts pixels to clip and we switch the material.
       Practical fix: use the device-domain overlay material only for images.
       For a flat tint, upload a 1x1 texture of that color and draw a device quad. */
    A->engine->destroy(vb);
    A->engine->destroy(ib);
    unsigned char px[4] = { (unsigned char)r, (unsigned char)g, (unsigned char)b, (unsigned char)a };
    /* 1x1 is cached per color by stashing it in the dynamic path each time.
       A handful of tints per frame is fine. */
    auto* bytes = new std::vector<unsigned char>(px, px + 4);
    Texture* tex = Texture::Builder().width(1).height(1).levels(1)
        .sampler(Texture::Sampler::SAMPLER_2D)
        .format(Texture::InternalFormat::SRGB8_A8)
        .build(*A->engine);
    if (!tex) { delete bytes; return; }
    tex->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(
        bytes->data(), bytes->size(), Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, bytes));
    float clip[18] = {
        x0, y0, 0, x1, y0, 0, x1, y1, 0,
        x0, y0, 0, x1, y1, 0, x0, y1, 0
    };
    float uvs[12] = { 0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1 };
    struct V { float p[3]; float u, v; };
    auto* heap = new std::vector<unsigned char>(6 * sizeof(V));
    auto* verts = reinterpret_cast<V*>(heap->data());
    for (int i = 0; i < 6; ++i) {
        verts[i].p[0] = clip[i * 3]; verts[i].p[1] = clip[i * 3 + 1]; verts[i].p[2] = 0;
        verts[i].u = uvs[i * 2]; verts[i].v = uvs[i * 2 + 1];
    }
    vb = VertexBuffer::Builder().vertexCount(6).bufferCount(1)
        .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, sizeof(V))
        .attribute(VertexAttribute::UV0, 0, VertexBuffer::AttributeType::FLOAT2, 12, sizeof(V))
        .build(*A->engine);
    ib = make_ib(6);
    if (!vb || !ib) {
        delete heap;
        A->engine->destroy(tex);
        if (vb) A->engine->destroy(vb);
        if (ib) A->engine->destroy(ib);
        return;
    }
    vb->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(
        heap->data(), heap->size(), free_buf, heap));
    MaterialInstance* mi = A->overlayMat->createInstance();
    mi->setParameter("image", tex, A->sampEdge);
    add_mesh(vb, ib, 6, mat4f(), mi, 0, 7, false, 2);
    A->junkTex.push_back(tex);
}

extern "C" void fb_overlay(const void* bgra, int w, int h) {
    if (!A || !A->engine) return;
    A->haveOverlay = 0;
    if (!bgra || w < 1 || h < 1) return;
    auto* bytes = new std::vector<unsigned char>((size_t)w * h * 4);
    const unsigned char* s = (const unsigned char*)bgra;
    for (int i = 0; i < w * h; ++i) {
        (*bytes)[i * 4] = s[i * 4 + 2];
        (*bytes)[i * 4 + 1] = s[i * 4 + 1];
        (*bytes)[i * 4 + 2] = s[i * 4];
        (*bytes)[i * 4 + 3] = s[i * 4 + 3];
    }
    if (!A->ovTex || A->ovW != w || A->ovH != h) {
        if (A->ovTex) A->engine->destroy(A->ovTex);
        A->ovTex = Texture::Builder()
            .width((uint32_t)w).height((uint32_t)h).levels(1)
            .sampler(Texture::Sampler::SAMPLER_2D)
            .format(A->uiView ? Texture::InternalFormat::RGBA8 : Texture::InternalFormat::SRGB8_A8)
            .build(*A->engine);
        A->ovW = w;
        A->ovH = h;
    }
    if (!A->ovTex) { delete bytes; return; }
    A->ovTex->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(
        bytes->data(), bytes->size(),
        Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, bytes));
    A->haveOverlay = 1;
}

extern "C" void fb_vsync(int on) { g_swapWant = on ? 1 : 0; }

extern "C" int fb_prepare(int* programs, int* ms) {
#ifdef __EMSCRIPTEN__
    /* the last frame was left out, and the next one is as soon as this gives 0 */
    if (A && A->renderer && g_partMissing) { A->renderer->skipFrame(); A->engine->flush(); A->engine->pumpMessageQueues(); }
    progs_poll();
    if (g_partBusy == 0) g_partMissing = false;
    if (programs) *programs = (int)g_progs.size() + 1;
    if (ms) *ms = g_partMissing ? (int)std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now() - g_partSince).count() : 0;
    return g_partMissing ? 1 : 0;
#endif
    std::lock_guard<std::mutex> l(g_paceLock);
    const int left = (int)(g_framesSent - g_framesDone);
    if (programs) *programs = g_programs;
    if (ms) *ms = left > 0 ? (int)std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - g_frameSince).count() : 0;
    return left;
}
/* Makes every shader the renderer can ask for, for browsers, into a folder.
   Needs no window or graphics card. How many were made is returned. */
extern "C" int fb_bake(const char* dir) {
    if (A) return 0;
    kMatPlatform = filamat::MaterialBuilder::Platform::MOBILE;
    kMatOptimize = filamat::MaterialBuilder::Optimization::PERFORMANCE;
    g_bakeDir = dir;
    g_baked = 0;
    fb_init((void*)1);
    tree_bake();
    return g_baked;
}
extern "C" void fb_build_note(void (*fn)(void)) { g_buildNote = fn; }

/* The view is about to change size. Wait for the GPU here, and for the frames
   in which Filament drops its old buffers: freeing them while they are still
   read crashes some drivers (seen with NVIDIA under WSL, where the whole
   graphics driver restarts and the view stays black). */
static int g_settle = 0;
static bool g_settleLate = false;   /* a frame that is building shaders: waited for before the next one */
extern "C" void fb_resizing(void) {
    if (g_framesSent == 0) return;   /* nothing was drawn yet */
    g_settle = 12;
    if (A && A->engine) { A->engine->flushAndWait(); pace_all_done(); }
}

static bool g_partCaptured = false;   /* the reflection probe was drawn this frame */

/* Draws what was submitted since fb_begin into its part of the window. What a
   frame does once (baking, light and reflection captures) goes with part 0. */
static bool part_draw() {
    const bool first = A->part.i == 0;
    if (first) {
        if (g_settleLate) { g_settleLate = false; A->engine->flushAndWait(); pace_all_done(); }
        bk_step();
        gi_collect();
    }
    gi_draw_probes();
    fog_emit();
    if (A->shContact && A->shadows) g_depthWanted = true;
    depth_helper_emit();
    flush_lines();
    vtx_send();
    mirror_prepare();
    if (first && A->probeOn && A->probeWait > 0 && --A->probeWait == 0) A->probeDue = true;
    /* Each part is a frame for Filament, which hands materials to the graphics
       card only when a frame begins. false only means the GPU is still busy;
       pace_wait keeps the queue short. */
#ifdef __EMSCRIPTEN__
    progs_lamp();
    if (!progs_frame(first)) return false;
#endif
    A->renderer->beginFrame(A->swap);
    if (!first) {
        /* The first view of a frame clears the window, and the parts before this
           one are in it. So an empty one goes first, told not to; the real one
           still clears the pictures it is made in. */
        Renderer::ClearOptions keep;
        keep.clear = keep.discard = false;
        A->renderer->setClearOptions(keep);
        A->renderer->render(A->blankView);
        Renderer::ClearOptions clear;
        clear.clear = true;
        clear.clearColor = { 0, 0, 0, 1 };
        A->renderer->setClearOptions(clear);
    }
    if (first) g_partCaptured = false;
#ifdef __EMSCRIPTEN__
    if (first && g_progHid.empty()) {   /* not while things are missing in it */
#else
    if (first) {
#endif
        if (A->probeOn && A->probeDue && !A->probeNext) {
            probe_capture();
            g_partCaptured = true;
            A->probeDue = false;
        }
        gi_capture();
    }
    for (auto& s : A->mslot) if (s.used && s.view && !s.skip) {
        A->renderer->render(s.view);
        if (s.blur && s.color->getLevels() > 1) s.color->generateMipmaps(*A->engine);
    }
    A->renderer->render(A->view);
#ifdef __EMSCRIPTEN__
    progs_after();
#endif
    return true;
}

/* Split screen: every part but the last, which fb_draw draws. */
extern "C" void fb_part_done(void) {
    if (!A || !A->renderer || !A->swap || A->part.i >= A->part.n - 1) return;
#ifdef __EMSCRIPTEN__
    if (g_partMissing) return;
#endif
    if (!part_draw()) return;
    {
        std::lock_guard<std::mutex> l(g_paceLock);
        g_showNext.push_back(false);
    }
    A->renderer->endFrame();
}

extern "C" int fb_draw(int capture) {
    if (!A || !A->renderer || !A->swap) return 0;
    bool drawn = false;
#ifdef __EMSCRIPTEN__
    if (!g_partMissing)
#endif
    {
        draw_grain();
        draw_overlay();
        drawn = part_draw();
    }
    if (!drawn) {   /* once its shaders are there: fb_prepare tells (browsers) */
#ifdef __EMSCRIPTEN__
        g_partSince = std::chrono::steady_clock::now();
#endif
        A->engine->flush();
        return 1;
    }
    if (A->uiView && !A->uiEnts.empty()) A->renderer->render(A->uiView);
    if (capture && A->part.W > 0 && A->part.H > 0) {
        int w = A->part.W, h = A->part.H;
        auto* bytes = new std::vector<unsigned char>((size_t)w * h * 4);
        A->renderer->readPixels(0, 0, (uint32_t)w, (uint32_t)h,
            Texture::PixelBufferDescriptor(bytes->data(), bytes->size(),
                Texture::Format::RGBA, Texture::Type::UBYTE,
                [](void* buf, size_t, void* user) {
                    auto* pix = static_cast<std::vector<unsigned char>*>(user);
                    if (A) {
                        A->capture.swap(*pix);
                        A->capReady = 1;
                    }
                    delete pix;
                    (void)buf;
                }, bytes));
        A->capW = w;
        A->capH = h;
        A->capReady = 0;
    }
    pace_send();
    A->renderer->endFrame();
    if (g_partCaptured) { g_partCaptured = false; probe_finish(); }
    A->engine->flush();
    pace_wait();
    if (g_settle > 0) {
        --g_settle;
        std::unique_lock<std::mutex> l(g_paceLock);
        g_settleLate = !g_paceCv.wait_for(l, std::chrono::milliseconds(250), [] { return g_framesDone == g_framesSent; });
        l.unlock();
        if (!g_settleLate) { A->engine->flushAndWait(); pace_all_done(); }
    }
    if (capture) {
        // readPixels finishes on the GL thread and only then queues the user
        // callback. flushAndWait runs that finish and then drains the callback,
        // so fb_take_capture sees the buffer before it returns.
        A->engine->flushAndWait();
        pace_all_done();
    }
    return 1;
}

extern "C" int fb_take_capture(unsigned char* dst, int bytes, int* w, int* h) {
    if (!A || !A->capReady || A->capture.empty()) return 0;
    int n = A->capW * A->capH * 4;
    if (!dst || bytes < n) return 0;
    std::memcpy(dst, A->capture.data(), (size_t)n);
    if (w) *w = A->capW;
    if (h) *h = A->capH;
    A->capReady = 0;
    return 1;
}
