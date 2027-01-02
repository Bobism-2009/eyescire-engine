/* Day/night and rain/snow. Scene-level state driven from play (physics_step)
   and script APIs; the 3D view applies wetness/snow tint to meshes. */

/* Volumetric fog settings, by index: 0 on, 1 haze (0..100), 2 ground fog
   (0..100), 3 ground fog height (0..100), 4 fog floor offset (units, -100..
   100, from the automatic floor: the top of the biggest ground object),
   5..7 color, 8 light it scatters (0..300 %), 9 sun beams (0..100),
   10 patchiness (0..100), 11 reach (20..1000 units). */
constexpr int kVfogCount = 12;
static const int kVfogDef[kVfogCount] = { 0, 10, 20, 25, 0, 205, 212, 222, 100, 50, 40, 200 };
static const int kVfogLo[kVfogCount] = { 0, 0, 0, 0, -100, 0, 0, 0, 0, 0, 0, 20 };
static const int kVfogHi[kVfogCount] = { 1, 100, 100, 100, 100, 255, 255, 255, 300, 100, 100, 1000 };
/* Scene shadows (Filament); see engine_shadow_set. 0 softness (100 = natural),
   1 distance in meters, 2 contact shadows on, 3 contact reach in cm. */
constexpr int kShadCount = 4;
static const int kShadDef[kShadCount] = { 100, 150, 1, 40 };
static const int kShadLo[kShadCount] = { 0, 10, 0, 20 };
static const int kShadHi[kShadCount] = { 400, 2000, 1, 300 };

/* Bounce light everywhere (Filament): 0 on, 1 strength in %. */
constexpr int kBounceCount = 2;
static const int kBounceDef[kBounceCount] = { 0, 100 };
static const int kBounceHi[kBounceCount] = { 1, 300 };

/* Vertex lighting (Filament), the look of older games: 0 on, 1 the widest gap
   between lit corners on boxes and cylinders, in cm. */
constexpr int kVertexCount = 2;
static const int kVertexDef[kVertexCount] = { 0, 200 };
static const int kVertexLo[kVertexCount] = { 0, 25 };
static const int kVertexHi[kVertexCount] = { 1, 1000 };

/* Live sky clouds (Filament; skyMode 5), by index: 0 cover (0..100),
   1 density (0..100), 2 cloud base height in meters (200..6000), 3 drift
   speed (0..300 % of the wind), 4..6 tint, 7 quality (0 flat layer, 1
   medium, 2 high), 8 how much the cover changes by itself (0..100), 9 cloud
   shadows on the ground (0..100), 10 moon phase (-1 by the days, else 0..100,
   50 full). */
constexpr int kCloudCount = 11;
static const int kCloudDef[kCloudCount] = { 45, 70, 1500, 100, 255, 255, 255, 1, 40, 70, -1 };
static const int kCloudLo[kCloudCount] = { 0, 0, 200, 0, 0, 0, 0, 0, 0, 0, -1 };
static const int kCloudHi[kCloudCount] = { 100, 100, 6000, 300, 255, 255, 255, 2, 100, 100, 100 };

/* Weather (Filament), 0..100 unless noted: 0 puddles, 1 snow (how deep it
   can build), 2 speed (how fast things get wet, snow builds, and dry or
   melt), 3 storms (lightning and thunder in rain), 4 gusts, 5 weather cycle
   (0/1), 6 cycle seconds (20..900, roughly how long each spell lasts),
   7 shelter (0/1: no rain or snow under roofs), 8 haze (heavy rain and snow
   fade the distance), 9 sounds (rain, wind and thunder volume). */
constexpr int kWxCount = 10;
static const int kWxDef[kWxCount] = { 50, 70, 50, 0, 40, 0, 120, 1, 50, 70 };
static const int kWxLo[kWxCount] = { 0, 0, 0, 0, 0, 0, 20, 0, 0, 0 };
static const int kWxHi[kWxCount] = { 100, 100, 100, 100, 100, 1, 900, 1, 100, 100 };

struct EnvState {
    int dayCycle = 0;
    int dayPaused = 0;
    float dayTime = 0.35f;   /* 0 midnight .. 0.25 sunrise .. 0.5 noon .. 0.75 sunset */
    float dayLength = 120.f; /* seconds for a full loop */

    int weather = 0;           /* 0 none, 1 rain, 2 snow */
    int weatherIntensity = 50; /* 0..100 */
    float wetness = 0.f;       /* 0..1, lerps toward rain */
    float snowCover = 0.f;     /* 0..1, lerps toward snow */

    float camSx = 640.f, camSy = 360.f, camSz = 0.f; /* last 3D focus, scene px */
    float camFx = 0.f, camFz = -1.f;                 /* view direction, render x and z */
    int rainImg = 0;
    int snowImg = 0;
    float weatherAcc = 0.f;

    /* Wind for grass (Filament): 0..100, and the direction it blows in
       degrees (0 = +x, 90 = into the scene). */
    int windStrength = 30;
    int windDir = 45;
    /* Season for trees (Filament): 0..100 round the year, 0 spring, 25
       summer, 50 autumn, 75 winter. */
    int season = 30;
    /* Volumetric fog and light beams (Filament); see engine_vfog. */
    int vfog[kVfogCount] = { 0, 10, 20, 25, 0, 205, 212, 222, 100, 50, 40, 200 };
    int shad[kShadCount] = { 100, 150, 1, 40 };
    int vertex[kVertexCount] = { 0, 200 };
    int bounce[kBounceCount] = { 0, 100 };
    int cloud[kCloudCount] = { 45, 70, 1500, 100, 255, 255, 255, 1, 40, 70, -1 };
    int dayCount = 0;   /* whole days gone round since load (moon phases) */
    int wx[kWxCount] = { 50, 70, 50, 0, 40, 0, 120, 1, 50, 70 };

    /* What the weather is doing now (the settings, or the cycle, reached
       smoothly): kind and how hard, and how stormy. */
    int curType = 0;
    float curInt = 0.f;
    float storm = 0.f;
    float puddle = 0.f;     /* 0..1 how full the puddles are */
    float gust = 0.f;       /* 0..1 the gust blowing now */
    float cloudy = 0.f;     /* 0..1 extra cloud from the cycle */
    /* lightning */
    float strikeIn = 6.f;
    float boltAge = 99.f;   /* seconds since the last strike */
    float bolt[3] = { 0.f, 0.f, 0.f };   /* where it came down (render m) */
    unsigned boltSeed = 1;
    float thunderIn = -1.f;
    float thunderGain = 0.f;
    int thunderNear = 0;
    /* the cycle */
    float cycT = -1.f;
    int cycType = 0;
    float cycInt = 0.f, cycStorm = 0.f, cycCloud = 0.f;
    unsigned rng = 12345u;
    double lastStep = -1.0;  /* when Play last stepped the weather */
    int rainVoice = -1, windVoice = -1;
};

static EnvState g_env;

/* A script's say over the day cycle's light: how much of the sun and of the
   sky's light is left, 1 = all. Back to 1 when Play stops. */
static float g_dayLight[2] = { 1.f, 1.f };
/* Thin high haze in the live sky, 0..1 (engine_set_sky_haze); 0 when Play stops. */
static float g_skyHaze = 0.f;
/* Metres round the camera without the even haze (engine_set_fog_clear); 0 when Play stops. */
static float g_fogClear = 0.f;

static float env_clampf(float v, float a, float b) {
    if (v < a) return a;
    if (v > b) return b;
    return v;
}

static float env_lerp(float a, float b, float t) {
    return a + (b - a) * env_clampf(t, 0.f, 1.f);
}

static void env_lerp3(int& r, int& g, int& b, int r0, int g0, int b0, int r1, int g1, int b1, float t) {
    r = (int)std::lround(env_lerp((float)r0, (float)r1, t));
    g = (int)std::lround(env_lerp((float)g0, (float)g1, t));
    b = (int)std::lround(env_lerp((float)b0, (float)b1, t));
}

/* Keyframes: midnight, sunrise, noon, sunset, midnight. */
static void env_day_sample(float t, int& sunR, int& sunG, int& sunB, int& sunI,
                           int& ambR, int& ambG, int& ambB, int& ambI,
                           int& clearR, int& clearG, int& clearB,
                           float& rotDeg, float& tilt) {
    while (t < 0.f) t += 1.f;
    while (t >= 1.f) t -= 1.f;
    struct Key {
        float u;
        int sr, sg, sb, si;
        int ar, ag, ab, ai;
        int cr, cg, cb;
        float rot, tilt;
    };
    static const Key keys[] = {
        { 0.00f,  40,  50,  90,  8,   20,  28,  48,  35,  12,  16,  28,  180.f, -25.f },
        { 0.22f, 255, 160,  90, 45,   70,  55,  80,  45,  70,  55,  90,  100.f,   8.f },
        { 0.35f, 255, 230, 180, 70,   90, 100, 120,  55, 140, 176, 214,  150.f,  35.f },
        { 0.50f, 255, 244, 214, 85,  110, 120, 140,  60, 160, 190, 230,  180.f,  70.f },
        { 0.65f, 255, 210, 150, 70,   95, 100, 120,  55, 150, 160, 190,  210.f,  35.f },
        { 0.78f, 255, 120,  70, 40,   80,  50,  60,  45,  90,  45,  55,  260.f,   8.f },
        { 0.90f,  50,  55,  95, 12,   25,  30,  50,  38,  18,  20,  36,  300.f, -15.f },
        { 1.00f,  40,  50,  90,  8,   20,  28,  48,  35,  12,  16,  28,  180.f, -25.f },
    };
    const int n = (int)(sizeof(keys) / sizeof(keys[0]));
    int i = 0;
    while (i + 1 < n && t > keys[i + 1].u) ++i;
    const Key& a = keys[i];
    const Key& b = keys[i + 1 < n ? i + 1 : i];
    float span = b.u - a.u;
    float u = span > 1e-5f ? (t - a.u) / span : 0.f;
    env_lerp3(sunR, sunG, sunB, a.sr, a.sg, a.sb, b.sr, b.sg, b.sb, u);
    env_lerp3(ambR, ambG, ambB, a.ar, a.ag, a.ab, b.ar, b.ag, b.ab, u);
    env_lerp3(clearR, clearG, clearB, a.cr, a.cg, a.cb, b.cr, b.cg, b.cb, u);
    sunI = (int)std::lround(env_lerp((float)a.si, (float)b.si, u));
    ambI = (int)std::lround(env_lerp((float)a.ai, (float)b.ai, u));
    rotDeg = env_lerp(a.rot, b.rot, u);
    tilt = env_lerp(a.tilt, b.tilt, u);
}

static int env_find_kind(const char* kind) {
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (!g.entities[s].active) continue;
        if (g.entities[s].kind == kind) return s;
    }
    return -1;
}

static void env_live_path(float t, float sun[3], float moon[3]);

static void env_apply_day() {
    if (!g_env.dayCycle) return;
    int sunR, sunG, sunB, sunI, ambR, ambG, ambB, ambI, cr, cg, cb;
    float rot, tilt;
    env_day_sample(g_env.dayTime, sunR, sunG, sunB, sunI, ambR, ambG, ambB, ambI, cr, cg, cb, rot, tilt);

    /* Weather dims the sun a bit. */
    float dim = 1.f - 0.35f * g_env.wetness - 0.15f * g_env.snowCover;
    sunI = (int)std::lround(sunI * dim);
    if (sunI < 0) sunI = 0;

    /* The live sky moves the sun along a real arc, east to west and over
       the top at noon, and hands the light to the moon at night. */
    if (g.skyMode == 5) {
        float sd[3], md[3];
        env_live_path(g_env.dayTime, sd, md);
        float w = env_clampf((sd[1] + 0.1f) / 0.15f, 0.f, 1.f);
        w = w * w * (3.f - 2.f * w);
        float d[3] = { md[0] + (sd[0] - md[0]) * w, md[1] + (sd[1] - md[1]) * w, md[2] + (sd[2] - md[2]) * w };
        float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l < 1e-5f) { d[0] = 0; d[1] = 1; d[2] = 0; l = 1; }
        rot = std::atan2(d[0] / l, d[1] / l) * 57.29578f;
        tilt = std::asin(env_clampf(d[2] / l, -1.f, 1.f)) * 57.29578f;
        sunI = (int)std::lround(sunI * (0.35f + 0.65f * std::fabs(2.f * w - 1.f)));
    }
    int sun = env_find_kind("light_directional");
    if (sun >= 0) {
        Entity& e = g.entities[sun];
        e.r = sunR; e.g = sunG; e.b = sunB;
        e.lightIntensity = (int)std::lround(sunI * g_dayLight[0]);
        e.rotDeg = (int)std::lround(rot) % 360;
        if (e.rotDeg < 0) e.rotDeg += 360;
        e.lightTilt = (int)std::lround(tilt);
        if (e.lightTilt < -90) e.lightTilt = -90;
        if (e.lightTilt > 90) e.lightTilt = 90;
    }
    int amb = env_find_kind("light_ambient");
    if (amb >= 0) {
        Entity& e = g.entities[amb];
        e.r = ambR; e.g = ambG; e.b = ambB;
        e.lightIntensity = (int)std::lround(ambI * g_dayLight[1]);
    }
    /* Continuous sky while the cycle runs. The live sky follows the sun by
       itself, so it stays. */
    if (g.skyMode == 5) return;
    g.skyMode = 4;
    g.clearR = cr; g.clearG = cg; g.clearB = cb;
    if (g_env.wetness > 0.05f) {
        float w = g_env.wetness;
        g.clearR = (int)std::lround(env_lerp((float)g.clearR, 70.f, w * 0.55f));
        g.clearG = (int)std::lround(env_lerp((float)g.clearG, 80.f, w * 0.55f));
        g.clearB = (int)std::lround(env_lerp((float)g.clearB, 95.f, w * 0.55f));
    }
    if (g_env.snowCover > 0.05f) {
        float s = g_env.snowCover;
        g.clearR = (int)std::lround(env_lerp((float)g.clearR, 200.f, s * 0.45f));
        g.clearG = (int)std::lround(env_lerp((float)g.clearG, 210.f, s * 0.45f));
        g.clearB = (int)std::lround(env_lerp((float)g.clearB, 220.f, s * 0.45f));
    }
}

static int env_make_rgba_image(int w, int h, const std::vector<unsigned char>& rgba) {
    if (w < 1 || h < 1 || (int)rgba.size() < w * h * 4) return 0;
#ifdef _WIN32
    Gdiplus::Bitmap* bmp = new Gdiplus::Bitmap(w, h, PixelFormat32bppARGB);
    if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok) { delete bmp; return 0; }
    Gdiplus::BitmapData bd{};
    Gdiplus::Rect rc(0, 0, w, h);
    if (bmp->LockBits(&rc, Gdiplus::ImageLockModeWrite, PixelFormat32bppARGB, &bd) != Gdiplus::Ok) {
        delete bmp;
        return 0;
    }
    for (int y = 0; y < h; ++y) {
        unsigned char* row = (unsigned char*)bd.Scan0 + y * bd.Stride;
        for (int x = 0; x < w; ++x) {
            size_t p = ((size_t)y * w + x) * 4;
            row[x * 4 + 0] = rgba[p + 2];
            row[x * 4 + 1] = rgba[p + 1];
            row[x * 4 + 2] = rgba[p + 0];
            row[x * 4 + 3] = rgba[p + 3];
        }
    }
    bmp->UnlockBits(&bd);
#else
    cairo_surface_t* bmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    if (!bmp || cairo_surface_status(bmp) != CAIRO_STATUS_SUCCESS) {
        if (bmp) cairo_surface_destroy(bmp);
        return 0;
    }
    unsigned char* data = cairo_image_surface_get_data(bmp);
    int stride = cairo_image_surface_get_stride(bmp);
    for (int y = 0; y < h; ++y) {
        unsigned char* row = data + y * stride;
        for (int x = 0; x < w; ++x) {
            size_t p = ((size_t)y * w + x) * 4;
            unsigned char a = rgba[p + 3];
            row[x * 4 + 0] = (unsigned char)((rgba[p + 2] * a + 127) / 255);
            row[x * 4 + 1] = (unsigned char)((rgba[p + 1] * a + 127) / 255);
            row[x * 4 + 2] = (unsigned char)((rgba[p + 0] * a + 127) / 255);
            row[x * 4 + 3] = a;
        }
    }
    cairo_surface_mark_dirty(bmp);
#endif
    int id = g.nextImageId++;
    Image img;
    img.bmp = bmp;
    img.w = w;
    img.h = h;
    image_ensure_dib(img);
    g.images[id] = img;
    return id;
}

static int g_weatherSpriteVer = 0;

static void env_ensure_weather_sprites() {
    const int ver = 3;
    if (g_weatherSpriteVer != ver) {
        g_env.rainImg = 0;
        g_env.snowImg = 0;
        g_weatherSpriteVer = ver;
    }
    if (!g_env.rainImg) {
        /* Tall thin streak: opaque core, soft edges — reads as rain when stretched. */
        const int w = 6, h = 48;
        std::vector<unsigned char> px((size_t)w * h * 4, 0);
        for (int y = 0; y < h; ++y) {
            float along = (float)y / (float)(h - 1);
            float tip = 1.f - std::fabs(along - 0.5f) * 1.6f;
            if (tip < 0.f) tip = 0.f;
            for (int x = 0; x < w; ++x) {
                float across = 1.f - std::fabs((x + 0.5f) / w - 0.5f) * 2.f;
                float a = tip * across * across;
                int alpha = (int)(a * 210.f);
                if (alpha < 1) continue;
                size_t p = ((size_t)y * w + x) * 4;
                px[p] = 200; px[p + 1] = 215; px[p + 2] = 235; px[p + 3] = (unsigned char)alpha;
            }
        }
        g_env.rainImg = env_make_rgba_image(w, h, px);
    }
    if (!g_env.snowImg) {
        /* Soft flake with a brighter center. */
        const int w = 16, h = 16;
        std::vector<unsigned char> px((size_t)w * h * 4, 0);
        float cx = 7.5f, cy = 7.5f;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                float d = std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy));
                if (d > 7.2f) continue;
                float a = 1.f - d / 7.2f;
                a = a * a;
                size_t p = ((size_t)y * w + x) * 4;
                px[p] = 250; px[p + 1] = 252; px[p + 2] = 255;
                px[p + 3] = (unsigned char)(30 + 200 * a);
            }
        }
        g_env.snowImg = env_make_rgba_image(w, h, px);
    }
}

namespace r3d { static float rain_occ_top_scene(float sx, float sz); }   /* filament_draw.inl */
static float env_wind_now();

static void env_weather_spawn(float dt) {
    if (g_env.curType == 0 || g_env.curInt <= 0.01f) return;
    if (!g.render3d) return;
    env_ensure_weather_sprites();
    int img = g_env.curType == 2 ? g_env.snowImg : g_env.rainImg;
    if (!img) return;
    float inten = g_env.curInt;
    float rate = inten * (g_env.curType == 2 ? 140.f : 300.f);
    /* the wind carries it: scene px/s along the wind (x, and z into the scene) */
    float wa = g_env.windDir * 0.017453293f;
    float wv = env_wind_now();
    float wdx = std::cos(wa), wdz = std::sin(wa);
    g_env.weatherAcc += dt * rate;
    int guard = 32;
    int dim = 1;
    while (g_env.weatherAcc >= 1.f && guard-- > 0) {
        g_env.weatherAcc -= 1.f;
        if (part_slot() < 0) break;
        float rx = (part_rnd() - 0.5f) * 1100.f;
        float rz = (part_rnd() - 0.5f) * 1100.f;
        float ry = -280.f - part_rnd() * 120.f;
        float x = g_env.camSx + rx;
        float y = g_env.camSy + ry;
        float z = g_env.camSz + rz;
        /* start upwind, so the slant brings it over the camera */
        int pi = -1;
        if (g_env.curType == 2) {
            float size = 8.f + part_rnd() * 16.f;
            float push = wv * 160.f;
            float wind = (part_rnd() - 0.5f) * 55.f + wdx * push;
            float drift = (part_rnd() - 0.5f) * 45.f + wdz * push;
            float fall = 25.f + part_rnd() * 35.f;
            float life = 2.8f + part_rnd() * 2.2f;
            x -= wind * life * 0.5f; z -= drift * life * 0.5f;
            int a = 160 + (int)(part_rnd() * 70.f);
            pi = part_spawn_vel(img, -3, x, y, z, size, wind, fall, drift, life,
                                248, 250, 255, a, 1, dim, 0);
        } else {
            /* falls at the wind's slant; the streak follows its motion */
            float size = 55.f + part_rnd() * 45.f;
            float push = wv * 300.f;
            float wind = (part_rnd() - 0.5f) * 35.f + wdx * push;
            float side = (part_rnd() - 0.5f) * 10.f + wdz * push;
            float fall = 620.f + part_rnd() * 280.f;
            float life = 0.55f + part_rnd() * 0.35f;
            x -= wind * life * 0.5f; z -= side * life * 0.5f;
            int a = 140 + (int)(part_rnd() * 80.f);
            pi = part_spawn_vel(img, -2, x, y, z, size, wind, fall, side, life,
                                190, 205, 230, a, 0, dim, 1);
        }
        /* it stops on the first roof or ground below (when sheltering is
           on): where it lands, found from how long the fall takes */
        if (pi >= 0 && g_env.wx[7]) {
            const Part& q = g_part[pi];
            float top = r3d::rain_occ_top_scene(q.x, q.z);
            if (top < 1e29f && q.vy > 1.f) {
                float tf = std::max(0.f, (top - q.y) / q.vy);
                float top2 = r3d::rain_occ_top_scene(q.x + q.vx * tf, q.z + q.vz * tf);
                if (top2 < 1e29f) top = top2;
            }
            if (top < 1e29f) g_part[pi].killY = top;
        }
    }
}

static double env_clock();
static void env_lightning_strike();

static float env_rnd() {
    g_env.rng = g_env.rng * 1664525u + 1013904223u;
    return (g_env.rng >> 8) * (1.f / 16777216.f);
}

/* Rain or snow falling now, 0..1. */
static float env_rain_now() { return g_env.curType == 1 ? g_env.curInt : 0.f; }
static float env_snow_now() { return g_env.curType == 2 ? g_env.curInt : 0.f; }
/* Wind strength now, 0..2: the setting and the gust on top. */
static float env_wind_now() { return g_env.windStrength / 100.f * (1.f + 1.4f * g_env.gust) + 0.35f * g_env.gust; }

/* What the weather is heading for: the scene's settings, or the cycle. */
static void env_wx_target(int& type, float& inten, float& storm) {
    if (g_env.wx[5]) {
        type = g_env.cycType; inten = g_env.cycInt; storm = g_env.cycStorm;
    } else {
        type = g_env.weather; inten = g_env.weatherIntensity / 100.f; storm = g_env.wx[3] / 100.f;
    }
    if (type == 0) inten = 0.f;
}

/* The cycle picks the next spell: clear, cloudy, showers, a downpour or a
   storm; snow instead of rain in winter. Each lasts about the cycle time. */
static void env_cycle_next() {
    float r = env_rnd();
    int type = 0;
    float inten = 0.f, storm = 0.f, cloud = 0.f;
    if (r < 0.32f) { cloud = 0.f; }
    else if (r < 0.52f) { cloud = 0.6f; }
    else if (r < 0.72f) { type = 1; inten = 0.3f + 0.25f * env_rnd(); cloud = 0.7f; }
    else if (r < 0.88f) { type = 1; inten = 0.7f + 0.3f * env_rnd(); cloud = 1.f; }
    else { type = 1; inten = 0.85f + 0.15f * env_rnd(); storm = 0.5f + 0.5f * env_rnd(); cloud = 1.f; }
    bool winter = g_env.season >= 63 && g_env.season < 88;
    if (type == 1 && winter) { type = 2; storm = 0.f; }
    g_env.cycType = type; g_env.cycInt = inten; g_env.cycStorm = storm; g_env.cycCloud = cloud;
    g_env.cycT = g_env.wx[6] * (0.6f + 0.8f * env_rnd());
}

/* Wetness, puddles and snow build while it rains or snows and go again
   after, at the Speed setting; melting snow leaves things wet. */
static void env_weather_lerp(float dt) {
    if (g_env.wx[5]) {
        if (g_env.cycT < 0.f) {   /* just switched on: start from the settings */
            g_env.cycType = g_env.weather;
            g_env.cycInt = g_env.weatherIntensity / 100.f;
            g_env.cycStorm = g_env.wx[3] / 100.f;
            g_env.cycCloud = g_env.weather ? 0.8f : 0.f;
            g_env.cycT = g_env.wx[6] * (0.6f + 0.8f * env_rnd());
        }
        g_env.cycT -= dt;
        if (g_env.cycT <= 0.f) env_cycle_next();
    } else {
        g_env.cycT = -1.f;
    }
    int tt; float ti, ts;
    env_wx_target(tt, ti, ts);
    if (g_env.curType != tt) {
        /* the old kind tapers off before the new one starts */
        g_env.curInt -= dt * 0.3f;
        if (g_env.curInt <= 0.f) { g_env.curInt = 0.f; g_env.curType = tt; }
    } else {
        g_env.curInt += (ti - g_env.curInt) * std::min(1.f, dt * 0.2f);
    }
    g_env.storm += (ts - g_env.storm) * std::min(1.f, dt * 0.2f);
    float cloudT = g_env.wx[5] ? g_env.cycCloud : 0.f;
    g_env.cloudy += (cloudT - g_env.cloudy) * std::min(1.f, dt * 0.1f);

    float speed = std::pow(4.f, (g_env.wx[2] - 50) / 50.f);
    float rain = env_rain_now(), snow = env_snow_now();
    if (rain > 0.02f) {
        float tgt = std::min(1.f, 0.35f + rain);
        if (g_env.wetness < tgt) g_env.wetness = std::min(tgt, g_env.wetness + dt * speed * (0.2f + rain) / 12.f);
        g_env.puddle = std::min(1.f, g_env.puddle + dt * speed * rain / 40.f);
    } else {
        g_env.wetness = std::max(0.f, g_env.wetness - dt * speed / 90.f);
        g_env.puddle = std::max(0.f, g_env.puddle - dt * speed / 150.f);
    }
    float snowMax = g_env.wx[1] / 100.f;
    if (snow > 0.02f) {
        g_env.snowCover = std::min(snowMax, g_env.snowCover + dt * speed * (0.15f + snow) / 60.f);
    } else if (g_env.snowCover > 0.f) {
        g_env.snowCover = std::max(0.f, g_env.snowCover - dt * speed / 120.f);
        g_env.wetness = std::max(g_env.wetness, std::min(0.7f, g_env.snowCover * 3.f));
    }
    if (g_env.snowCover > snowMax) g_env.snowCover = std::max(snowMax, g_env.snowCover - dt * speed / 60.f);

    /* gusts: overlapping slow waves, sharpened into bursts */
    float t = (float)env_clock();
    float wave = std::sin(t * 0.23f) + 0.6f * std::sin(t * 0.71f + 2.f) + 0.4f * std::sin(t * 1.7f + 5.f);
    float burst = std::max(0.f, wave / 2.f);
    float amt = g_env.wx[4] / 100.f * (0.35f + 0.65f * std::max(rain, snow)) + 0.5f * g_env.storm * rain;
    g_env.gust = std::clamp(amt * burst * burst * 1.6f, 0.f, 1.f);

    /* lightning in stormy rain */
    g_env.boltAge += dt;
    if (rain > 0.2f && g_env.storm > 0.01f) {
        g_env.strikeIn -= dt;
        if (g_env.strikeIn <= 0.f) {
            env_lightning_strike();
            float gap = 40.f + (5.f - 40.f) * g_env.storm;
            g_env.strikeIn = gap * (0.4f + 1.2f * env_rnd());
        }
    }
}

/* A raindrop hitting a roof or the ground: a couple of tiny droplets
   jump up. Kept sparse so it never crowds out the rain. */
static void env_rain_splash(float x, float y, float z) {
    if (!g_env.snowImg || env_rnd() > 0.55f) return;
    int free = 0;
    for (int i = 0; i < kPartMax && free < 160; ++i) if (!g_part[i].alive) ++free;
    if (free < 160) return;
    int n = 1 + (env_rnd() < 0.5f ? 1 : 0);
    for (int k = 0; k < n; ++k) {
        float a = env_rnd() * 6.2831853f, sp = 25.f + 45.f * env_rnd();
        int pi = part_spawn_vel(g_env.snowImg, -5, x, y - 1.f, z, 3.f + 3.f * env_rnd(),
                                std::cos(a) * sp, -(70.f + 90.f * env_rnd()), std::sin(a) * sp,
                                0.35f, 215, 225, 240, 150, 1, 1, 0);
        if (pi >= 0) g_part[pi].killY = y;
    }
}

/* Where snow is carried: the wind, harder in a gust (scene px/s). */
static void env_snow_wind(float& vx, float& vz) {
    float wa = g_env.windDir * 0.017453293f;
    float push = env_wind_now() * 160.f;
    vx = std::cos(wa) * push;
    vz = std::sin(wa) * push;
}

/* Brightness of the lightning now: a quick flash with a flicker or two. */
static float env_flash() {
    float a = g_env.boltAge;
    if (a > 1.f) return 0.f;
    float f = std::exp(-a * 14.f);
    float b = (g_env.boltSeed & 1) ? std::exp(-std::fabs(a - 0.13f) * 30.f) * 0.8f : 0.f;
    float c = (g_env.boltSeed & 2) ? std::exp(-std::fabs(a - 0.28f) * 26.f) * 0.5f : 0.f;
    return std::min(1.f, f + b + c);
}

/* ---- weather sounds, made here rather than loaded ---- */

/* Brown noise (deep rumble) and a light lowpass, for thunder and wind. */
static std::vector<int16_t> env_synth_thunder(bool near_, unsigned seed) {
    const int rate = 22050;
    int n = (int)(rate * (near_ ? 5.5f : 6.5f));
    std::vector<int16_t> out((size_t)n * 2);
    unsigned r = seed * 2654435761u + 1u;
    auto rnd = [&]() { r = r * 1664525u + 1013904223u; return ((r >> 8) * (1.f / 16777216.f)) * 2.f - 1.f; };
    float bL = 0.f, bR = 0.f, lpL = 0.f, lpR = 0.f, crk = 0.f;
    /* a few rolling swells of the rumble */
    float sw[5], sd[5];
    for (int i = 0; i < 5; ++i) { sw[i] = 0.15f + i * 0.9f + rnd() * 0.4f; sd[i] = 0.5f + 0.5f * std::fabs(rnd()); }
    for (int i = 0; i < n; ++i) {
        float t = (float)i / rate;
        bL = (bL + 0.02f * rnd()) * 0.995f;
        bR = (bR + 0.02f * rnd()) * 0.995f;
        lpL += (bL - lpL) * 0.08f;
        lpR += (bR - lpR) * 0.08f;
        float env = 0.f;
        for (int k = 0; k < 5; ++k) {
            float d = t - sw[k];
            if (d > -0.4f) env += sd[k] * std::exp(-d * d / (d < 0.f ? 0.03f : 0.6f + k * 0.2f));
        }
        env *= std::exp(-t * 0.35f);
        float v = (lpL + lpR) * 0.5f;
        float l = lpL * env * 5.f, rr = lpR * env * 5.f;
        if (near_) {
            /* the crack: bright noise for a fraction of a second */
            crk = rnd() * std::exp(-t * 18.f) * (t < 0.02f ? t / 0.02f : 1.f);
            l += crk * 0.5f; rr += crk * 0.5f;
        }
        (void)v;
        out[(size_t)i * 2] = (int16_t)std::clamp((int)(l * 32767.f), -32767, 32767);
        out[(size_t)i * 2 + 1] = (int16_t)std::clamp((int)(rr * 32767.f), -32767, 32767);
    }
    return out;
}

/* A seamless loop: rain is hiss with patter, wind a slow moaning rush.
   The end fades into the start so it never clicks. */
static std::vector<int16_t> env_synth_loop(bool wind) {
    const int rate = 22050;
    int n = rate * 6, fade = rate / 2;
    std::vector<float> L((size_t)n + fade), Rv((size_t)n + fade);
    unsigned r = wind ? 777u : 4242u;
    auto rnd = [&]() { r = r * 1664525u + 1013904223u; return ((r >> 8) * (1.f / 16777216.f)) * 2.f - 1.f; };
    float a1 = 0.f, a2 = 0.f, b1 = 0.f, b2 = 0.f, hp1 = 0.f, hp2 = 0.f, pt = 0.f;
    for (int i = 0; i < n + fade; ++i) {
        float t = (float)i / rate;
        if (wind) {
            a1 = (a1 + 0.02f * rnd()) * 0.997f; a2 = (a2 + 0.02f * rnd()) * 0.997f;
            b1 += (a1 - b1) * 0.03f; b2 += (a2 - b2) * 0.03f;
            float sw = 0.6f + 0.4f * std::sin(t * 6.2831853f / 6.f) * std::sin(t * 6.2831853f / 3.f + 1.f);
            L[i] = b1 * 6.f * sw; Rv[i] = b2 * 6.f * sw;
        } else {
            float w1 = rnd(), w2 = rnd();
            hp1 = 0.85f * (hp1 + w1 - a1); a1 = w1;
            hp2 = 0.85f * (hp2 + w2 - a2); a2 = w2;
            b1 += (hp1 - b1) * 0.5f; b2 += (hp2 - b2) * 0.5f;
            /* drops: little clicks that ring off */
            if (rnd() > 0.9985f) pt = 0.5f + 0.5f * std::fabs(rnd());
            pt *= 0.996f;
            float drop = pt * std::sin(t * 9000.f + pt * 40.f) * 0.25f;
            L[i] = b1 * 0.22f + drop; Rv[i] = b2 * 0.22f + drop * 0.7f;
        }
    }
    std::vector<int16_t> out((size_t)n * 2);
    for (int i = 0; i < n; ++i) {
        float l = L[i], rr = Rv[i];
        if (i < fade) {
            float k = (float)i / fade;
            l = L[i] * k + L[(size_t)n + i] * (1.f - k);
            rr = Rv[i] * k + Rv[(size_t)n + i] * (1.f - k);
        }
        out[(size_t)i * 2] = (int16_t)std::clamp((int)(l * 32767.f), -32767, 32767);
        out[(size_t)i * 2 + 1] = (int16_t)std::clamp((int)(rr * 32767.f), -32767, 32767);
    }
    return out;
}

/* A strike somewhere around the camera: the flash now, thunder later (the
   further away, the later and quieter, and only rumble when far). */
static void env_lightning_strike() {
    g_env.boltAge = 0.f;
    g_env.boltSeed = (unsigned)(env_rnd() * 1e6f) + 1u;
    /* anywhere around, but more often where the camera looks */
    float a = env_rnd() < 0.6f ? std::atan2(g_env.camFz, g_env.camFx) + (env_rnd() - 0.5f) * 1.4f
                               : env_rnd() * 6.2831853f;
    float dist = 250.f + 1000.f * env_rnd() * env_rnd();
    const float u = 1.f / 32.f;
    float cx = g_env.camSx * u, cz = -g_env.camSz * u;
    g_env.bolt[0] = cx + std::cos(a) * dist;
    g_env.bolt[1] = -g_env.camSy * u;
    g_env.bolt[2] = cz + std::sin(a) * dist;
    g_env.thunderIn = std::min(dist / 343.f, 3.5f);
    g_env.thunderGain = std::clamp(1.2f - dist / 1300.f, 0.25f, 1.f);
    g_env.thunderNear = dist < 600.f ? 1 : 0;
}

/* Rain and wind loops follow the weather; thunder rolls in after a strike.
   Only while Play runs. */
static void env_weather_sounds(float dt) {
    float vol = g_env.wx[9] / 100.f;
    float rain = env_rain_now(), snow = env_snow_now();
    float rainG = vol * std::min(1.f, rain * 1.2f) * 0.9f;
    float windG = vol * std::min(1.f, (0.25f * g_env.windStrength / 100.f + 0.9f * g_env.gust)
                                      * std::max(rain, snow) * 1.3f) * 0.8f;
    auto loop = [](int& voice, const char* key, bool wind, float gain) {
        if (gain < 0.01f) {
            if (voice >= 0) { sfx_slot_stop(voice); voice = -1; }
            return;
        }
        if (!sfx_slot_is(voice, key)) {
            static std::vector<int16_t> rainPcm, windPcm;
            std::vector<int16_t>& pcm = wind ? windPcm : rainPcm;
            if (pcm.empty()) pcm = env_synth_loop(wind);
            voice = sfx_play_pcm(key, pcm, 22050, 1, gain);
        } else {
            sfx_slot_gain(voice, gain);
        }
    };
    loop(g_env.rainVoice, "<weather:rain>", false, rainG);
    loop(g_env.windVoice, "<weather:wind>", true, windG);
    if (g_env.thunderIn >= 0.f) {
        g_env.thunderIn -= dt;
        if (g_env.thunderIn < 0.f && vol > 0.01f) {
            static std::vector<int16_t> nearPcm[2], farPcm[2];
            int v = (int)(g_env.boltSeed % 2);
            std::vector<int16_t>& pcm = g_env.thunderNear ? nearPcm[v] : farPcm[v];
            if (pcm.empty()) pcm = env_synth_thunder(g_env.thunderNear != 0, 31u + v * 17u + g_env.thunderNear * 5u);
            std::string key = std::string("<weather:thunder") + (g_env.thunderNear ? "N" : "F") + std::to_string(v) + ">";
            sfx_play_pcm(key, pcm, 22050, 0, vol * g_env.thunderGain);
        }
    }
}

static void env_weather_sounds_stop() {
    if (g_env.rainVoice >= 0) { sfx_slot_stop(g_env.rainVoice); g_env.rainVoice = -1; }
    if (g_env.windVoice >= 0) { sfx_slot_stop(g_env.windVoice); g_env.windVoice = -1; }
    g_env.thunderIn = -1.f;
}

/* Outside Play (the editor) the weather does not run: show it as it would
   have settled, so wet, snowy and puddled scenes can be set up and seen.
   Called each frame by the renderer. */
static void env_weather_view() {
    double now = env_clock();
    /* Play is running (or only paused): leave the weather as it is */
    if (g_env.lastStep >= 0.0 && (now - g_env.lastStep < 0.3 || g_gamePaused)) return;
    g_env.lastStep = -1.0;
    if (g_env.rainVoice >= 0 || g_env.windVoice >= 0) env_weather_sounds_stop();
    g_env.cycT = -1.f;
    g_env.curType = g_env.weather;
    g_env.curInt = g_env.weather ? g_env.weatherIntensity / 100.f : 0.f;
    g_env.storm = g_env.wx[3] / 100.f;
    g_env.cloudy = 0.f;
    g_env.gust = 0.f;
    float rain = env_rain_now(), snow = env_snow_now();
    g_env.wetness = rain > 0.02f ? std::min(1.f, 0.35f + rain) : 0.f;
    g_env.puddle = rain > 0.02f ? std::min(1.f, 0.3f + rain) : 0.f;
    g_env.snowCover = snow > 0.02f ? g_env.wx[1] / 100.f * (0.5f + 0.5f * snow) : 0.f;
    /* a strike from the editor's Lightning button still plays out */
    static double lastView = -1.0;
    float dt = lastView < 0.0 ? 0.f : (float)std::clamp(now - lastView, 0.0, 0.1);
    lastView = now;
    g_env.boltAge = std::min(99.f, g_env.boltAge + dt);
}

/* Tint mesh albedo for wet / snow ground look. */
static void env_tint_rgb(int& r, int& g, int& b) {
    if (g_env.wetness > 0.001f) {
        float w = g_env.wetness;
        r = (int)std::lround(env_lerp((float)r, (float)r * 0.45f + 20.f, w));
        g = (int)std::lround(env_lerp((float)g, (float)g * 0.50f + 30.f, w));
        b = (int)std::lround(env_lerp((float)b, (float)b * 0.55f + 55.f, w));
    }
    if (g_env.snowCover > 0.001f) {
        float s = g_env.snowCover;
        r = (int)std::lround(env_lerp((float)r, 235.f, s * 0.75f));
        g = (int)std::lround(env_lerp((float)g, 240.f, s * 0.75f));
        b = (int)std::lround(env_lerp((float)b, 248.f, s * 0.75f));
    }
    if (r < 0) r = 0; if (r > 255) r = 255;
    if (g < 0) g = 0; if (g > 255) g = 255;
    if (b < 0) b = 0; if (b > 255) b = 255;
}

static void env_tint_rgb_f(float& r, float& g, float& b) {
    int ir = (int)std::lround(r * 255.f);
    int ig = (int)std::lround(g * 255.f);
    int ib = (int)std::lround(b * 255.f);
    env_tint_rgb(ir, ig, ib);
    r = ir / 255.f; g = ig / 255.f; b = ib / 255.f;
}

static void env_reset() {
    g_env.dayCycle = 0;
    g_dayLight[0] = g_dayLight[1] = 1.f;
    g_skyHaze = 0.f;
    g_fogClear = 0.f;
    g_env.dayPaused = 0;
    g_env.dayTime = 0.35f;
    g_env.dayLength = 120.f;
    g_env.weather = 0;
    g_env.weatherIntensity = 50;
    g_env.wetness = 0.f;
    g_env.snowCover = 0.f;
    g_env.weatherAcc = 0.f;
    g_env.windStrength = 30;
    g_env.windDir = 45;
    g_env.season = 30;
    for (int i = 0; i < kVfogCount; ++i) g_env.vfog[i] = kVfogDef[i];
    for (int i = 0; i < kShadCount; ++i) g_env.shad[i] = kShadDef[i];
    for (int i = 0; i < kVertexCount; ++i) g_env.vertex[i] = kVertexDef[i];
    for (int i = 0; i < kBounceCount; ++i) g_env.bounce[i] = kBounceDef[i];
    for (int i = 0; i < kCloudCount; ++i) g_env.cloud[i] = kCloudDef[i];
    g_env.dayCount = 0;
    for (int i = 0; i < kWxCount; ++i) g_env.wx[i] = kWxDef[i];
    g_env.curType = 0; g_env.curInt = 0.f; g_env.storm = 0.f; g_env.puddle = 0.f;
    g_env.gust = 0.f; g_env.cloudy = 0.f; g_env.boltAge = 99.f; g_env.cycT = -1.f;
    /* Keep procedural image ids; they live in g.images until cache clear. */
}

static void env_step(float dt) {
    if (dt < 0.f) dt = 0.f;
    if (dt > 0.05f) dt = 0.05f;
    if (g_env.lastStep < 0.0) env_weather_view();   /* Play has just started: begin from the settled look */
    g_env.lastStep = env_clock();
    env_weather_lerp(dt);
    env_weather_sounds(dt);
    if (g_env.dayCycle && !g_env.dayPaused && g_env.dayLength > 0.5f) {
        g_env.dayTime += dt / g_env.dayLength;
        while (g_env.dayTime >= 1.f) { g_env.dayTime -= 1.f; ++g_env.dayCount; }
    }
    if (g_env.dayCycle) env_apply_day();
    env_weather_spawn(dt);
}

/* ---- Live sky (skyMode 5) ----
   The sky's colour comes from where the sun is: blue by day, orange and
   purple round sunset, dark blue with stars at night. Clouds drift with the
   wind and thicken with rain and snow. Filament draws it per pixel
   (filament_sky.inl); here is what it needs each frame, and a small baked
   copy for reflections and the other renderers. */
struct SkyLive {
    float sun[3] = { 0.f, 1.f, 0.f };   /* toward the sun, world space (y up) */
    float cover = 0.45f;     /* 0..1 of the sky, after weather and drift */
    float density = 0.7f;    /* 0..1 how solid the clouds are */
    float overcast = 0.f;    /* 0..1 how grey the whole sky has gone */
    float dark = 0.f;        /* 0..1 storm darkness */
    float haze = 0.f;        /* 0..1 how much color thin haze takes out of the sky */
    float moon[3] = { 0.f, 1.f, 0.f };  /* toward the moon */
    float moonPhase = 0.5f;  /* 0 new .. 0.5 full .. 1 new */
    float starRot = 0.f;     /* radians the night sky has turned */
};

static double env_clock() {
    static const auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

static void env_sun_toward(float out[3]) {
    int s = env_find_kind("light_directional");
    float x = -0.45f, y = 1.f, z = 0.75f;   /* render3d's default light */
    if (s >= 0) {
        const Entity& e = g.entities[s];
        float r = e.rotDeg * 0.017453293f, t = e.lightTilt * 0.017453293f;
        x = std::sin(r) * std::cos(t);
        y = std::cos(r) * std::cos(t);
        z = std::sin(t);
    }
    float l = std::sqrt(x * x + y * y + z * z);
    if (l < 1e-6f) { x = 0; y = 1; z = 0; l = 1; }
    out[0] = x / l; out[1] = y / l; out[2] = z / l;
}

/* The moon rides opposite the sun, swung round by its phase and a little
   higher, so it is up for most of the night. */
static void env_moon_from(const float sun[3], float phase, float out[3]) {
    float ang = (phase - 0.5f) * 3.14159265f * 0.6f;
    float mx = -sun[0], my = -sun[1] + 0.15f, mz = -sun[2];
    float rx = mx * std::cos(ang) - mz * std::sin(ang), rz = mx * std::sin(ang) + mz * std::cos(ang);
    float l = std::sqrt(rx * rx + my * my + rz * rz);
    if (l < 1e-5f) { out[0] = 0; out[1] = 1; out[2] = 0; return; }
    out[0] = rx / l; out[1] = my / l; out[2] = rz / l;
}

static float env_moon_phase() {
    const int* c = g_env.cloud;
    float ph = c[10] >= 0 ? c[10] / 100.f : (float)(g_env.dayCount + g_env.dayTime) / 8.f + 0.5f;
    return ph - std::floor(ph);
}

/* Sun and moon for time of day t (0 midnight, 0.25 sunrise, 0.5 noon):
   up in the east (+x), highest at noon a little behind the usual camera
   (+z), down in the west. */
static void env_live_path(float t, float sun[3], float moon[3]) {
    float th = (t - 0.25f) * 6.2831853f;
    float x = std::cos(th), y = std::sin(th) * 0.92f, z = 0.42f;
    float l = std::sqrt(x * x + y * y + z * z);
    sun[0] = x / l; sun[1] = y / l; sun[2] = z / l;
    env_moon_from(sun, env_moon_phase(), moon);
}

static void env_sky_live(SkyLive& o) {
    const int* c = g_env.cloud;
    if (g_env.dayCycle) env_live_path(g_env.dayTime, o.sun, o.moon);
    else { env_sun_toward(o.sun); env_moon_from(o.sun, env_moon_phase(), o.moon); }
    /* weather comes and goes over a few seconds */
    static double last = -1.0;
    static float wx = 0.f;
    double now = env_clock();
    float target = g_env.curType ? 0.55f + 0.45f * g_env.curInt : 0.f;
    target = std::max(target, 0.75f * g_env.cloudy);
    if (last < 0.0) wx = target;
    else wx += (target - wx) * std::min(1.f, (float)(now - last) * 0.6f);
    last = now;
    /* cover wanders by itself: slow overlapping waves, minutes long */
    float t = (float)now;
    float wave = 0.5f * std::sin(t * 0.013f) + 0.3f * std::sin(t * 0.031f + 1.7f) + 0.2f * std::sin(t * 0.071f + 4.1f);
    float cover = c[0] / 100.f + wave * 0.3f * c[8] / 100.f;
    cover = env_clampf(cover, 0.f, 1.f);
    o.cover = env_lerp(cover, 1.f, wx);
    float dens = c[1] / 100.f;
    o.density = env_lerp(dens, std::max(dens, 0.95f), wx);
    float oc = env_clampf((o.cover - 0.72f) / 0.28f, 0.f, 1.f);
    o.haze = g_skyHaze;
    o.overcast = env_clampf(oc * oc * (3.f - 2.f * oc) * (0.4f + 0.6f * o.density), 0.f, 1.f);
    o.dark = wx * (g_env.curType == 2 ? 0.35f : 0.65f + 0.25f * g_env.storm);
    o.moonPhase = env_moon_phase();
    o.starRot = g_env.dayTime * 6.2831853f;
}

static float env_smooth(float a, float b, float x) {
    float t = env_clampf((x - a) / (b - a), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

/* The atmosphere on its own (no clouds, sun or stars), as display colour
   0..1. Same formula as filament_sky.inl's esAtmos. */
static void env_sky_atmos(const SkyLive& L, float dx, float dy, float dz, float rgb[3]) {
    const float* s = L.sun;
    float e = s[1];
    float y = env_clampf(dy, 0.f, 1.f);
    float day = env_smooth(-0.06f, 0.3f, e), dusk = env_smooth(-0.22f, 0.f, e);
    float twi = dusk * (1.f - env_smooth(0.f, 0.3f, e));
    float sl = std::sqrt(s[0] * s[0] + s[2] * s[2]), dl = std::sqrt(dx * dx + dz * dz);
    float face = (sl > 1e-4f && dl > 1e-4f) ? ((dx * s[0] + dz * s[2]) / (sl * dl)) * 0.5f + 0.5f : 0.5f;
    static const float zD[3] = { 0.20f, 0.42f, 0.80f }, hD[3] = { 0.66f, 0.80f, 0.94f };
    static const float zT[3] = { 0.17f, 0.21f, 0.31f }, hTS[3] = { 1.0f, 0.52f, 0.24f }, hTA[3] = { 0.43f, 0.40f, 0.47f };
    static const float zN[3] = { 0.05f, 0.08f, 0.18f }, hN[3] = { 0.10f, 0.12f, 0.20f };
    float grad = std::pow(1.f - y, 3.f);
    float mu = env_clampf(dx * s[0] + dy * s[1] + dz * s[2], 0.f, 1.f);
    float am = 1.f / (std::max(e, 0.f) + 0.15f * std::pow(93.885f - std::acos(env_clampf(e, 0.f, 1.f)) * 57.29578f, -1.253f));
    static const float kx[3] = { 0.021f, 0.052f, 0.12f };
    float sunUp = env_smooth(-0.12f, 0.02f, e);
    float glowK = 0.25f * std::pow(mu, 8.f) + 0.6f * std::pow(mu, 64.f) + 1.5f * twi * std::pow(mu, 4.f) * std::pow(1.f - y, 3.f);
    float lum = 0.f;
    for (int i = 0; i < 3; ++i) {
        float hT = hTA[i] + (hTS[i] - hTA[i]) * face * face;
        float zen = zN[i] + (zT[i] - zN[i]) * dusk; zen += (zD[i] - zen) * day;
        float hor = hN[i] + (hT - hN[i]) * dusk;   hor += (hD[i] - hor) * day;
        hor += (hT - hor) * twi * 0.85f;
        float v = zen + (hor - zen) * grad;
        v += glowK * std::exp(-kx[i] * am) * sunUp;
        if (dy < 0.f) v = hor * (0.9f - 0.25f * env_smooth(0.f, 0.2f, -dy));
        rgb[i] = v;
        lum += v * (i == 1 ? 0.6f : 0.2f);
    }
    /* overcast: a flat grey as bright as the day is, darker in storms */
    float grey = (0.06f + 0.62f * day + 0.12f * twi) * (1.f - 0.55f * L.dark) * (dy < 0.f ? 0.8f : 0.85f + 0.15f * y);
    for (int i = 0; i < 3; ++i) {
        float g2 = grey * (i == 2 ? 1.04f : (i == 0 ? 0.97f : 1.f));
        rgb[i] += (g2 - rgb[i]) * L.overcast;
    }
    (void)lum;
    /* thin high haze, as in esAtmos; the overcast sky has none left to take */
    float gs = rgb[0] * 0.25f + rgb[1] * 0.5f + rgb[2] * 0.25f;
    for (int i = 0; i < 3; ++i) rgb[i] += (gs * 1.06f * (i == 0 ? 0.96f : i == 2 ? 1.05f : 1.f) + 0.05f * day - rgb[i]) * L.haze * (1.f - L.overcast);
}

/* Baked copy for reflections and the GL / software views: atmosphere, sun
   and moon, and stars at night. */
static void env_sky_paint(const SkyLive& L, float dx, float dy, float dz, int& r, int& g, int& b) {
    float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len < 1e-6f) len = 1.f;
    dx /= len; dy /= len; dz /= len;
    float c[3];
    env_sky_atmos(L, dx, dy, dz, c);
    const float* s = L.sun;
    float mu = dx * s[0] + dy * s[1] + dz * s[2];
    float clear = 1.f - L.overcast;
    if (mu > 0.9990f && dy > -0.02f) for (int i = 0; i < 3; ++i) c[i] += (1.f - c[i]) * clear;
    float night = 1.f - env_smooth(-0.2f, 0.02f, s[1]);
    if (night > 0.01f && dy > 0.f) {
        int sx = (int)std::floor(dx * 160.f), sy = (int)std::floor(dy * 160.f), sz = (int)std::floor(dz * 160.f);
        float star = sky_hash(sx * 7 + sz, sy * 19 + sz * 3);
        if (star > 0.992f) {
            float k = (star - 0.992f) / 0.008f * night * clear * env_smooth(0.f, 0.15f, dy);
            for (int i = 0; i < 3; ++i) c[i] += (0.9f - c[i]) * k;
        }
    }
    r = sky_chan(c[0] * 255.f); g = sky_chan(c[1] * 255.f); b = sky_chan(c[2] * 255.f);
}

static SkyLive g_skyLiveNow;   /* the latest, for sky.inl's bake */

static std::string sky_live_stamp() {
    env_sky_live(g_skyLiveNow);
    const SkyLive& L = g_skyLiveNow;
    char buf[160];
    std::snprintf(buf, sizeof buf, "live %d %d %d %d %d %d", (int)std::lround(L.sun[0] * 60.f),
                  (int)std::lround(L.sun[1] * 60.f), (int)std::lround(L.sun[2] * 60.f),
                  (int)std::lround(L.overcast * 30.f), (int)std::lround(L.dark * 20.f), (int)std::lround(L.haze * 20.f));
    return buf;
}

static void sky_live_paint(float x, float y, float z, int& r, int& g, int& b) {
    env_sky_paint(g_skyLiveNow, x, y, z, r, g, b);
}

/* the six faces of the sky as it is now, painted on another thread */
static std::future<SkyCpu> sky_live_bake(const std::string& stamp) {
    return job::async(std::launch::async, [L = g_skyLiveNow, stamp] {
        SkyCpu out;
        out.stamp = stamp;
        const int n = 128;
        for (int f = 0; f < 6; ++f) {
            SkyImg& im = out.face[f];
            im.w = im.h = n;
            im.rgb.assign((size_t)n * n * 3, 0);
            for (int j = 0; j < n; ++j)
                for (int i = 0; i < n; ++i) {
                    float x, y, z;
                    sky_dir(f, ((i + 0.5f) / n) * 2.f - 1.f, ((j + 0.5f) / n) * 2.f - 1.f, x, y, z);
                    int r, g, b;
                    env_sky_paint(L, x, y, z, r, g, b);
                    unsigned char* p = &im.rgb[((size_t)j * n + i) * 3];
                    p[0] = (unsigned char)r; p[1] = (unsigned char)g; p[2] = (unsigned char)b;
                }
        }
        return out;
    });
}

/* ---- C API ---- */

extern "C" int engine_day_cycle() { return g_env.dayCycle ? 1 : 0; }
extern "C" void engine_set_day_cycle(int on) {
    g_env.dayCycle = on ? 1 : 0;
    if (g_env.dayCycle) env_apply_day();
}
extern "C" float engine_day_time() { return g_env.dayTime; }
extern "C" void engine_set_day_time(float t) {
    g_env.dayTime = env_clampf(t, 0.f, 0.9999f);
    if (g_env.dayCycle) env_apply_day();
}
extern "C" void engine_set_day_light(int sun, int sky) {
    g_dayLight[0] = env_clampf(sun / 100.f, 0.f, 4.f);
    g_dayLight[1] = env_clampf(sky / 100.f, 0.f, 4.f);
    if (g_env.dayCycle) env_apply_day();
}
extern "C" void engine_set_sky_haze(int v) { g_skyHaze = env_clampf(v / 100.f, 0.f, 1.f); }
extern "C" void engine_set_fog_clear(int v) { g_fogClear = env_clampf((float)v, 0.f, 2000.f); }
extern "C" float engine_day_length() { return g_env.dayLength; }
extern "C" void engine_set_day_length(float sec) {
    if (sec < 5.f) sec = 5.f;
    if (sec > 86400.f) sec = 86400.f;
    g_env.dayLength = sec;
}
extern "C" int engine_day_paused() { return g_env.dayPaused ? 1 : 0; }
extern "C" void engine_set_day_paused(int on) { g_env.dayPaused = on ? 1 : 0; }
extern "C" void engine_day_apply() { env_apply_day(); }

extern "C" int engine_weather() { return g_env.weather; }
extern "C" void engine_set_weather(int mode) {
    if (mode < 0) mode = 0;
    if (mode > 2) mode = 2;
    g_env.weather = mode;
}
extern "C" int engine_weather_intensity() { return g_env.weatherIntensity; }
extern "C" void engine_set_weather_intensity(int v) {
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    g_env.weatherIntensity = v;
}
extern "C" int engine_wx_get(int which) { return which >= 0 && which < kWxCount ? g_env.wx[which] : 0; }
extern "C" void engine_wx_set(int which, int v) {
    if (which < 0 || which >= kWxCount) return;
    g_env.wx[which] = v < kWxLo[which] ? kWxLo[which] : (v > kWxHi[which] ? kWxHi[which] : v);
}
/* A lightning strike now (thunder follows), whatever the weather. */
extern "C" void engine_weather_lightning() { env_lightning_strike(); }
/* What the weather is doing now: 0 clear, 1 rain, 2 snow, and how hard
   (0..100), puddles 0..100. With the cycle on these drift by themselves. */
extern "C" int engine_weather_now() { return g_env.curInt > 0.01f ? g_env.curType : 0; }
extern "C" int engine_weather_now_intensity() { return (int)std::lround(g_env.curInt * 100.f); }
extern "C" int engine_puddles_now() { return (int)std::lround(std::min(1.f, g_env.puddle) * 100.f); }
extern "C" float engine_wetness() { return g_env.wetness; }
extern "C" float engine_snow_cover() { return g_env.snowCover; }
extern "C" void engine_set_wetness(float v) { g_env.wetness = env_clampf(v, 0.f, 1.f); }
extern "C" void engine_set_snow_cover(float v) { g_env.snowCover = env_clampf(v, 0.f, 1.f); }

extern "C" int engine_wind_strength() { return g_env.windStrength; }
extern "C" void engine_set_wind_strength(int v) { g_env.windStrength = v < 0 ? 0 : (v > 100 ? 100 : v); }
extern "C" int engine_wind_dir() { return g_env.windDir; }
extern "C" void engine_set_wind_dir(int deg) { g_env.windDir = ((deg % 360) + 360) % 360; }
extern "C" int engine_vfog(int which) { return which >= 0 && which < kVfogCount ? g_env.vfog[which] : 0; }
extern "C" void engine_set_vfog(int which, int v) {
    if (which < 0 || which >= kVfogCount) return;
    g_env.vfog[which] = v < kVfogLo[which] ? kVfogLo[which] : (v > kVfogHi[which] ? kVfogHi[which] : v);
}
extern "C" int engine_shadow_get(int which) { return which >= 0 && which < kShadCount ? g_env.shad[which] : 0; }
extern "C" void engine_shadow_set(int which, int v) {
    if (which < 0 || which >= kShadCount) return;
    g_env.shad[which] = v < kShadLo[which] ? kShadLo[which] : (v > kShadHi[which] ? kShadHi[which] : v);
}
extern "C" int engine_vertex_light_get(int which) { return which >= 0 && which < kVertexCount ? g_env.vertex[which] : 0; }
extern "C" void engine_vertex_light_set(int which, int v) {
    if (which < 0 || which >= kVertexCount) return;
    g_env.vertex[which] = v < kVertexLo[which] ? kVertexLo[which] : (v > kVertexHi[which] ? kVertexHi[which] : v);
}
extern "C" int engine_bounce_get(int which) { return which >= 0 && which < kBounceCount ? g_env.bounce[which] : 0; }
extern "C" void engine_bounce_set(int which, int v) {
    if (which < 0 || which >= kBounceCount) return;
    g_env.bounce[which] = v < 0 ? 0 : (v > kBounceHi[which] ? kBounceHi[which] : v);
}
extern "C" int engine_cloud_get(int which) { return which >= 0 && which < kCloudCount ? g_env.cloud[which] : 0; }
extern "C" void engine_cloud_set(int which, int v) {
    if (which < 0 || which >= kCloudCount) return;
    g_env.cloud[which] = v < kCloudLo[which] ? kCloudLo[which] : (v > kCloudHi[which] ? kCloudHi[which] : v);
}
extern "C" int engine_season() { return g_env.season; }
extern "C" void engine_set_season(int v) { g_env.season = ((v % 100) + 100) % 100; }

extern "C" void engine_env_set_focus(float sx, float sy, float sz) {
    g_env.camSx = sx; g_env.camSy = sy; g_env.camSz = sz;
}

static void env_save_header(std::ostream& f) {
    if (g_env.dayCycle || g_env.dayTime != 0.35f || g_env.dayLength != 120.f || g_env.dayPaused)
        f << "DAYNIGHT " << (g_env.dayCycle ? 1 : 0) << " " << g_env.dayTime << " "
          << g_env.dayLength << " " << (g_env.dayPaused ? 1 : 0) << "\n";
    if (g_env.weather || g_env.weatherIntensity != 50)
        f << "WEATHER " << g_env.weather << " " << g_env.weatherIntensity << "\n";
    bool wxs = false;
    for (int i = 0; i < kWxCount; ++i) wxs = wxs || g_env.wx[i] != kWxDef[i];
    if (wxs) {
        f << "WXSET";
        for (int i = 0; i < kWxCount; ++i) f << " " << g_env.wx[i];
        f << "\n";
    }
    if (g_env.windStrength != 30 || g_env.windDir != 45)
        f << "WIND " << g_env.windStrength << " " << g_env.windDir << "\n";
    if (g_env.season != 30)
        f << "SEASON " << g_env.season << "\n";
    bool vf = false;
    for (int i = 0; i < kVfogCount; ++i) vf = vf || g_env.vfog[i] != kVfogDef[i];
    if (vf) {
        f << "VFOG";
        for (int i = 0; i < kVfogCount; ++i) f << " " << g_env.vfog[i];
        f << "\n";
    }
    bool cl = false;
    for (int i = 0; i < kCloudCount; ++i) cl = cl || g_env.cloud[i] != kCloudDef[i];
    if (cl) {
        f << "CLOUDS";
        for (int i = 0; i < kCloudCount; ++i) f << " " << g_env.cloud[i];
        f << "\n";
    }
    bool sh = false;
    for (int i = 0; i < kShadCount; ++i) sh = sh || g_env.shad[i] != kShadDef[i];
    if (sh) {
        f << "SHADOWS";
        for (int i = 0; i < kShadCount; ++i) f << " " << g_env.shad[i];
        f << "\n";
    }
    if (g_env.vertex[0] != kVertexDef[0] || g_env.vertex[1] != kVertexDef[1])
        f << "VERTEXLIGHT " << g_env.vertex[0] << " " << g_env.vertex[1] << "\n";
    if (g_env.bounce[0] != kBounceDef[0] || g_env.bounce[1] != kBounceDef[1])
        f << "BOUNCE " << g_env.bounce[0] << " " << g_env.bounce[1] << "\n";
}

static int env_try_load_line(const std::string& line) {
    if (line.rfind("DAYNIGHT ", 0) == 0) {
        std::istringstream ls(line.substr(9));
        int on = 0, paused = 0;
        float t = 0.35f, len = 120.f;
        ls >> on >> t >> len >> paused;
        g_env.dayCycle = on ? 1 : 0;
        g_env.dayTime = env_clampf(t, 0.f, 0.9999f);
        g_env.dayLength = len < 5.f ? 5.f : (len > 86400.f ? 86400.f : len);
        g_env.dayPaused = paused ? 1 : 0;
        if (g_env.dayCycle) env_apply_day();
        return 1;
    }
    if (line.rfind("WEATHER ", 0) == 0) {
        std::istringstream ls(line.substr(8));
        int mode = 0, inten = 50;
        ls >> mode >> inten;
        if (mode < 0) mode = 0;
        if (mode > 2) mode = 2;
        if (inten < 0) inten = 0;
        if (inten > 100) inten = 100;
        g_env.weather = mode;
        g_env.weatherIntensity = inten;
        return 1;
    }
    if (line.rfind("WXSET ", 0) == 0) {
        std::istringstream ls(line.substr(6));
        for (int i = 0; i < kWxCount; ++i) {
            int v = kWxDef[i];
            if (!(ls >> v)) break;
            engine_wx_set(i, v);
        }
        return 1;
    }
    if (line.rfind("CLOUDS ", 0) == 0) {
        std::istringstream ls(line.substr(7));
        for (int i = 0; i < kCloudCount; ++i) {
            int v = kCloudDef[i];
            if (!(ls >> v)) break;
            engine_cloud_set(i, v);
        }
        return 1;
    }
    if (line.rfind("VFOG ", 0) == 0) {
        std::istringstream ls(line.substr(5));
        for (int i = 0; i < kVfogCount; ++i) {
            int v = kVfogDef[i];
            if (!(ls >> v)) break;
            engine_set_vfog(i, v);
        }
        return 1;
    }
    if (line.rfind("SHADOWS ", 0) == 0) {
        std::istringstream ls(line.substr(8));
        for (int i = 0; i < kShadCount; ++i) {
            int v = kShadDef[i];
            if (!(ls >> v)) break;
            engine_shadow_set(i, v);
        }
        return 1;
    }
    if (line.rfind("VERTEXLIGHT ", 0) == 0) {
        std::istringstream ls(line.substr(12));
        for (int i = 0, v = 0; i < kVertexCount && (ls >> v); ++i) engine_vertex_light_set(i, v);
        return 1;
    }
    if (line.rfind("BOUNCE ", 0) == 0) {
        std::istringstream ls(line.substr(7));
        for (int i = 0; i < kBounceCount; ++i) {
            int v = kBounceDef[i];
            if (!(ls >> v)) break;
            engine_bounce_set(i, v);
        }
        return 1;
    }
    if (line.rfind("SEASON ", 0) == 0) {
        try { engine_set_season(std::stoi(line.substr(7))); } catch (...) {}
        return 1;
    }
    if (line.rfind("WIND ", 0) == 0) {
        std::istringstream ls(line.substr(5));
        int s = 30, d = 45;
        ls >> s >> d;
        engine_set_wind_strength(s);
        engine_set_wind_dir(d);
        return 1;
    }
    /* Ignore leftover SCATTER lines from older scenes. */
    if (line.rfind("SCATTER ", 0) == 0) return 1;
    return 0;
}
