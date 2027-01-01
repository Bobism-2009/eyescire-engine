// =============================================================================
// Looks: the colors of the whole 3D picture (film, horror, dream ...).
//
// A scene has one look, and a Look Zone (kind "look_zone") has its own, for
// whoever is inside its box. The smallest box wins. By default that goes by
// the camera; with zoneWho set, by the objects whose names start with one of
// those (commas between them), and in split screen only by that player's.
//
// A look is kept as text: "Horror;80" is its name and how strong it is, and
// "Horror;80;..." has every slider after it, once one was moved. Scenes save
// the line "LOOK <text>" and, per object, the fields 298 (text) and 299 (the
// seconds a zone takes to fade, in tenths).
//
// fil_post asks look_now for each part of the screen and hands the numbers of
// look_math.h to the bridge. Scripts change the scene's look with set_look,
// only until Play stops.
// =============================================================================

namespace {

enum { LK_BRIGHT, LK_CONTRAST, LK_COLOR, LK_WARMTH, LK_TINT, LK_DARKHUE, LK_DARK, LK_LIGHTHUE, LK_LIGHT,
       LK_FADE, LK_EDGES, LK_GRAIN, LK_GLOW, LK_COUNT };

struct LookDef { const char* name; int v[LK_COUNT]; };
/*   brightness, contrast, color, warmth, tint, dark hue and amount, light hue and amount, faded, dark edges, grain, glow */
const LookDef kLooks[] = {
    { "Film",            {   4,  15,  -8,   8,   0, 200,  25,  40,  22, 14, 28, 20,  8 } },
    { "Blockbuster",     { 4,  30,  -4,   6,   0, 192,  70,  30,  60,  0, 32,  6,  6 } },
    { "Black and White", {   6,  28,-100,   0,   0,   0,   0,   0,   0,  0, 24, 14,  0 } },
    { "Old Film",        {  12,  14,-100,   0,   0,  34,  55,  42,  70, 32, 60, 42, 12 } },
    { "Horror",          { -45,  30, -55, -14, -22, 150,  35, 185,  15,  0, 78, 38,  0 } },
    { "Night",           { -150,  16, -58, -34,   0, 226,  50, 212,  25,  0, 52, 12,  6 } },
    { "Gritty",          {   0,  60, -52,   6,   0,  60,  15,  45,  18,  0, 38, 34,  0 } },
    { "Noir",            { -20,  80,-100,   0,   0,   0,   0,   0,   0,  0, 74, 34, 10 } },
    { "Dream",           {  12,   2,  14,   6,  10, 310,  26,  42,  28, 14,  0,  0, 62 } },
    { "Golden Hour",     {  10,  12,  14,  42,   4,  18,  30,  42,  55,  5, 18,  0, 24 } },
    { "Vivid",           {   5,  26,  48,   0,   0,   0,   0,   0,   0,  0, 10,  0,  4 } },
    { "Pastel",          {  34,  -8,   4,   4,   6, 320,  18,  50,  16, 28,  0,  0, 30 } },
    { "Cold Winter",     {  12,  12, -34, -32,   0, 216,  45, 200,  25, 10, 18,  0, 16 } },
    { "Desert Heat",     {  15,  24, -10,  38,  -6,  24,  40,  46,  50,  6, 24,  8, 16 } },
    { "Toxic",           { -12,  30, -24,   8, -34, 120,  50,  72,  60,  0, 50, 18, 16 } },
    { "Neon",            { -10,  40,  42,  -6,  30, 290,  90, 186,  55,  0, 42,  0, 42 } },
};
constexpr int kLookCount = (int)(sizeof kLooks / sizeof kLooks[0]);

struct Look {
    int base = -1;              /* kLooks, or -1: no look */
    int strength = 100;
    bool own = false;           /* a slider was moved: v counts, not the preset */
    int v[LK_COUNT] = {};
    const int* vals() const { return own || base < 0 ? v : kLooks[base].v; }
};

int look_find(const std::string& name) {
    for (int i = 0; i < kLookCount; ++i) if (eq_i(name, kLooks[i].name)) return i;
    return -1;
}
void look_range(int k, int& lo, int& hi) {
    lo = k <= LK_TINT ? -100 : 0;
    hi = k == LK_DARKHUE || k == LK_LIGHTHUE ? 360 : 100;
    if (k == LK_BRIGHT) { lo = -200; hi = 200; }
}
Look look_read(const std::string& text) {
    Look l;
    std::istringstream f(text);
    std::string part;
    std::getline(f, part, ';');
    l.base = look_find(trim_copy(part));
    if (l.base < 0) return l;
    if (std::getline(f, part, ';')) l.strength = std::clamp(std::atoi(part.c_str()), 0, 100);
    std::copy(kLooks[l.base].v, kLooks[l.base].v + LK_COUNT, l.v);
    for (int k = 0; k < LK_COUNT && std::getline(f, part, ';'); ++k) {
        int lo, hi;
        look_range(k, lo, hi);
        l.v[k] = std::clamp(std::atoi(part.c_str()), lo, hi);
        l.own = true;
    }
    return l;
}
std::string look_text(const Look& l) {
    if (l.base < 0) return "";
    std::string s = std::string(kLooks[l.base].name) + ";" + std::to_string(l.strength);
    if (l.own) for (int v : l.v) s += ";" + std::to_string(v);
    return s;
}

/* The numbers of look_math.h; weaker ones are on the way to all zeros. */
void look_numbers(const Look& l, float* o) {
    std::fill(o, o + LOOK_COUNT, 0.f);
    if (l.base < 0) return;
    const int* v = l.vals();
    const float s = l.strength / 100.f;
    o[LOOK_EXPOSURE] = v[LK_BRIGHT] / 100.f;
    o[LOOK_CONTRAST] = v[LK_CONTRAST] / 100.f;
    o[LOOK_SATURATION] = v[LK_COLOR] / 100.f;
    o[LOOK_WARMTH] = v[LK_WARMTH] / 100.f;
    o[LOOK_TINT] = v[LK_TINT] / 100.f;
    look_hue((float)v[LK_DARKHUE], v[LK_DARK] / 100.f, o + LOOK_DARK_R);
    look_hue((float)v[LK_LIGHTHUE], v[LK_LIGHT] / 100.f, o + LOOK_LIGHT_R);
    o[LOOK_FADE] = v[LK_FADE] / 100.f;
    o[LOOK_VIGNETTE] = v[LK_EDGES] / 100.f;
    o[LOOK_GRAIN] = v[LK_GRAIN] / 100.f;
    o[LOOK_GLOW] = v[LK_GLOW] / 100.f;
    for (int i = 0; i < LOOK_COUNT; ++i) o[i] *= s;
}

std::string g_look;                       /* the scene's, as text */
bool g_lookRun = false;                   /* a script chose another one, until Play stops */
std::string g_lookRunText;
float g_lookRunFade = 1.f;
int g_lookRunRev = 0;

/* Where a part of the screen is on its way from one look to the next. */
struct LookFade {
    bool live = false;
    std::string want;
    int zone = 0, rev = 0;                /* the zone it is from (entity id), and which set_look */
    float from[LOOK_COUNT] = {}, now[LOOK_COUNT] = {};
    double start = 0.0, secs = 0.0;
};
LookFade g_lookFade[4];

/* Is that zone about this view? */
bool look_inside(const Entity& zone, const r3d::V3& eye, int player) {
    const ZoneBox box = zone_box(zone);
    if (trim_copy(zone.zoneWho).empty() || !g_actPlay) {
        const r3d::V3 d = r3d::v3(eye.x - box.c.x, eye.y - box.c.y, eye.z - box.c.z);
        for (int i = 0; i < 3; ++i) if (std::fabs(zone_dot(d, box.ax[i])) > box.half[i]) return false;
        return true;
    }
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || e.id == zone.id || !zone_named(zone.zoneWho, e.name) || engine_entity_is_ui(s)) continue;
        if (player > 0) { const int p = engine_entity_player_of(s); if (p > 0 && p != player) continue; }
        if (zone_touch(box, zone_box(e))) return true;
    }
    return false;
}

}  // namespace

/* The look of one part of the screen right now. The eye is in scene px, with
   y and z turned round as zone_box has them. */
static const float* look_now(int part, float ex, float ey, float ez) {
    const r3d::V3 eye = r3d::v3(ex, ey, ez);
    LookFade& f = g_lookFade[std::clamp(part, 0, 3)];
    const int player = engine_split_count() > 1 ? engine_split_player(part) : 0;
    int best = -1;
    double room = 0.0;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || e.kind != "look_zone" || !entity_shown(s) || !look_inside(e, eye, player)) continue;
        const double size = (double)std::max(1, e.w) * std::max(1, e.h) * std::max(1, r3d::depth_of(e));
        if (best < 0 || size < room) { best = s; room = size; }
    }
    const std::string& want = best >= 0 ? g.entities[best].look : (g_lookRun ? g_lookRunText : g_look);
    const int zone = best >= 0 ? g.entities[best].id : 0;
    const double t = engine_now_ms() / 1000.0;
    if (!f.live || want != f.want || zone != f.zone) {
        /* zones fade in and out at their own pace; sliders and the editor do not wait */
        double secs = 0.0;
        if (f.live && g_actPlay) {
            if (zone != f.zone) {
                const int z = zone ? best : engine_entity_find_by_id(f.zone);
                secs = z >= 0 ? g.entities[z].lookFade / 10.0 : 1.0;
            } else if (!zone && f.rev != g_lookRunRev) secs = g_lookRunFade;
        }
        std::copy(f.now, f.now + LOOK_COUNT, f.from);
        f.start = t;
        f.secs = secs;
        f.want = want;
        f.zone = zone;
        f.live = true;
    }
    f.rev = g_lookRunRev;
    float to[LOOK_COUNT];
    look_numbers(look_read(f.want), to);
    float k = f.secs > 0.001 ? (float)std::clamp((t - f.start) / f.secs, 0.0, 1.0) : 1.f;
    k = k * k * (3.f - 2.f * k);
    for (int i = 0; i < LOOK_COUNT; ++i) f.now[i] = f.from[i] + (to[i] - f.from[i]) * k;
    return f.now;
}

static void looks_play_hook() {
    g_lookRun = false;
    g_lookRunText.clear();
    for (LookFade& f : g_lookFade) f = LookFade{};
}
static void looks_settings_reset() { g_look.clear(); g_lookRun = false; for (LookFade& f : g_lookFade) f = LookFade{}; }
static void looks_settings_save(std::ostream& f) { if (!g_look.empty()) f << "LOOK " << g_look << "\n"; }
static bool looks_settings_line(const std::string& line) {
    if (line.rfind("LOOK ", 0) != 0) return false;
    g_look = look_text(look_read(line.substr(5)));
    return true;
}

/* --- for scripts and the editor. s: a Look Zone, or -1 for the scene --- */

static std::string* look_of(int s) {
    if (s == -1) return &g_look;
    return active_slot(s) && g.entities[s].kind == "look_zone" ? &g.entities[s].look : nullptr;
}
extern "C" int engine_look_count() { return kLookCount; }
extern "C" const char* engine_look_name(int i) { return i >= 0 && i < kLookCount ? kLooks[i].name : ""; }
/* "" for none */
extern "C" const char* engine_look_get(int s) {
    const std::string* t = look_of(s);
    return t ? engine_look_name(look_read(*t).base) : "";
}
/* A name that is not there is no look at all. Keeps the strength, drops changed sliders. */
extern "C" void engine_look_set(int s, const char* name) {
    std::string* t = look_of(s);
    if (!t) return;
    const Look was = look_read(*t);
    Look l;
    l.base = look_find(trim_copy(name ? name : ""));
    if (was.base >= 0) l.strength = was.strength;
    *t = look_text(l);
}
extern "C" int engine_look_strength(int s) { const std::string* t = look_of(s); return t ? look_read(*t).strength : 0; }
extern "C" void engine_look_set_strength(int s, int v) {
    std::string* t = look_of(s);
    if (!t) return;
    Look l = look_read(*t);
    l.strength = std::clamp(v, 0, 100);
    *t = look_text(l);
}
/* The sliders, in the order of LK_*. which: 0 the value, 1 lowest, 2 highest, 3 the preset's */
extern "C" int engine_look_value(int s, int k, int which) {
    if (k < 0 || k >= LK_COUNT) return 0;
    int lo, hi;
    look_range(k, lo, hi);
    if (which == 1) return lo;
    if (which == 2) return hi;
    const std::string* t = look_of(s);
    const Look l = t ? look_read(*t) : Look{};
    if (l.base < 0) return 0;
    return which == 3 ? kLooks[l.base].v[k] : l.vals()[k];
}
extern "C" void engine_look_set_value(int s, int k, int v) {
    std::string* t = look_of(s);
    if (!t || k < 0 || k >= LK_COUNT) return;
    Look l = look_read(*t);
    if (l.base < 0) return;
    int lo, hi;
    look_range(k, lo, hi);
    l.v[k] = std::clamp(v, lo, hi);
    l.own = !std::equal(l.v, l.v + LK_COUNT, kLooks[l.base].v);
    *t = look_text(l);
}
extern "C" int engine_look_changed(int s) { const std::string* t = look_of(s); return t && look_read(*t).own ? 1 : 0; }
extern "C" int engine_entity_look_fade(int s) { return active_slot(s) ? g.entities[s].lookFade : 0; }
extern "C" void engine_entity_set_look_fade(int s, int v) { if (active_slot(s)) g.entities[s].lookFade = std::clamp(v, 0, 100); }

/* For the whole scene, until Play stops. Look Zones still win. */
extern "C" void engine_look_play(const char* name, int strength, float secs) {
    Look l;
    l.base = look_find(trim_copy(name ? name : ""));
    l.strength = std::clamp(strength, 0, 100);
    if (l.base < 0 && name && *name && !eq_i(name, "None")) {
        static std::string said;
        if (said != name) { said = name; engine_log(("[look] there is no look named " + said).c_str()); }
    }
    const std::string text = look_text(l);
    if (!g_actPlay) { g_look = text; return; }
    if (g_lookRun && text == g_lookRunText) return;      /* asked again every frame */
    if (!g_lookRun && text == g_look) return;
    g_lookRun = true;
    g_lookRunText = text;
    g_lookRunFade = std::clamp(secs, 0.f, 60.f);
    ++g_lookRunRev;
}
/* What the (first) view shows: a zone's look, a script's or the scene's. */
extern "C" const char* engine_look_current() {
    return engine_look_name(look_read(g_lookFade[0].live ? g_lookFade[0].want : (g_lookRun ? g_lookRunText : g_look)).base);
}

/* One dot of a preview in the editor: a few typical colors seen through a look.
   which: 0 sky, 1 skin, 2 grass, 3 shade. Gives 0xRRGGBB. */
extern "C" int engine_look_swatch(int i, int which) {
    static const float kSee[4][3] = { { .55f, .75f, .95f }, { .86f, .64f, .50f }, { .36f, .56f, .24f }, { .15f, .15f, .18f } };
    float c[3];
    std::copy(kSee[which & 3], kSee[which & 3] + 3, c);
    if (i >= 0 && i < kLookCount) {
        Look l;
        l.base = i;
        float v[LOOK_COUNT];
        look_numbers(l, v);
        const float e = std::pow(2.f, v[LOOK_EXPOSURE] / 2.2f);
        for (float& x : c) x = look_clamp(x * e);
        look_apply(v, c);
    }
    return (int)(c[0] * 255.f + .5f) << 16 | (int)(c[1] * 255.f + .5f) << 8 | (int)(c[2] * 255.f + .5f);
}
