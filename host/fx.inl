/* Particle effects for 3D scenes: what an effect is made of.

   An emitter object (or a call to play_effect) plays an effect of up to
   kFxLayers layers, such as flames, smoke and sparks. A layer is a list of
   whole numbers (kFxKeys), a name, a picture and five curves over a
   particle's life. It is kept as text, in the object's fx:

     name=Flames;shape=flame;rate=45;color=0:ffe2a0,0.4:ff8a1e,1:400800~name=Smoke;...

   with "~" between layers and only what differs from the default written.
   Lengths are pixels (32 to a metre), times milliseconds, shares percent.

   fx_presets.inl has the ready-made ones, fx_draw.inl hands them to the
   renderer, and filament_fx.inl moves the particles on the graphics card. */

static const int kFxLayers = 12;
static const int kFxPoints = 16;

struct FxPoint { float x; float v[3]; };   /* a curve uses v[0], in percent; color all three, 0..255 */
using FxLine = std::vector<FxPoint>;

enum { FX_COLOR, FX_FADE, FX_GROW, FX_PACE, FX_SHINE, FX_CURVES };
static const char* const kFxCurveKey[FX_CURVES] = { "color", "fade", "grow", "pace", "shine" };

enum { FXS_GLOW, FXS_DOT, FXS_SMOKE, FXS_FLAME, FXS_SPARK, FXS_STAR, FXS_RING, FXS_LEAF, FXS_BUBBLE,
       FXS_PAPER, FXS_HEART, FXS_PICTURE, FXS_LIGHT, FXS_COUNT };
static const char* const kFxShape[FXS_COUNT] = { "glow", "dot", "smoke", "flame", "spark", "star", "ring", "leaf",
                                                 "bubble", "paper", "heart", "picture", "light" };
static const char* const kFxFrom[] = { "point", "ball", "box", "disc", "ring" };
static const char* const kFxDir[] = { "up", "out", "in", "any" };
static const char* const kFxFace[] = { "camera", "ground", "object" };
static const char* const kFxHit[] = { "no", "bounce", "stick", "vanish" };

struct FxLayer {
    std::string name = "Particles", image;
    int on = 1;
    int shape = 0, add = 0, bright = 100, lit = 0, face = 0, flicker = 0, hue = 0, hueall = 0;
    int burst = 0, rate = 40, count = 60, over = 0, again = 0, delay = 0, life = 1500, lifevar = 30, warm = 0;
    int from = 0, sx = 16, sy = 16, sz = 16, shell = 0, ox = 0, oy = 0, oz = 0, mx = 0, my = 0, mz = 0;
    int dir = 0, speed = 60, speedvar = 30, spread = 20, grav = 0, drag = 0, wind = 0;
    int stir = 0, stirsize = 60, stirspeed = 100, swirl = 0, pull = 0, hit = 0, bounce = 40, follow = 0;
    int size = 20, sizevar = 30, turn = 1, spin = 0, stretch = 0, range = 200;
    FxLine line[FX_CURVES];
    int imageId = 0;            /* runtime */
};

struct FxKey { const char* key; int FxLayer::*at; int lo, hi, def; const char* const* names; int nameN; };
#define FXN(a) a, (int)(sizeof(a) / sizeof(a[0]))
static const FxKey kFxKeys[] = {
    { "on", &FxLayer::on, 0, 1, 1, nullptr, 0 },
    { "shape", &FxLayer::shape, 0, FXS_COUNT - 1, 0, kFxShape, FXS_COUNT },
    { "add", &FxLayer::add, 0, 100, 0, nullptr, 0 },
    { "bright", &FxLayer::bright, 0, 3000, 100, nullptr, 0 },
    { "lit", &FxLayer::lit, 0, 100, 0, nullptr, 0 },
    { "face", &FxLayer::face, 0, 2, 0, FXN(kFxFace) },
    { "flicker", &FxLayer::flicker, 0, 100, 0, nullptr, 0 },
    { "hue", &FxLayer::hue, 0, 100, 0, nullptr, 0 },
    { "hueall", &FxLayer::hueall, 0, 100, 0, nullptr, 0 },
    { "burst", &FxLayer::burst, 0, 1, 0, nullptr, 0 },
    { "rate", &FxLayer::rate, 1, 100000, 40, nullptr, 0 },
    { "count", &FxLayer::count, 1, 200000, 60, nullptr, 0 },
    { "over", &FxLayer::over, 0, 30000, 0, nullptr, 0 },
    { "again", &FxLayer::again, 0, 60000, 0, nullptr, 0 },
    { "delay", &FxLayer::delay, 0, 30000, 0, nullptr, 0 },
    { "life", &FxLayer::life, 20, 60000, 1500, nullptr, 0 },
    { "lifevar", &FxLayer::lifevar, 0, 95, 30, nullptr, 0 },
    { "warm", &FxLayer::warm, 0, 1, 0, nullptr, 0 },
    { "from", &FxLayer::from, 0, 4, 0, FXN(kFxFrom) },
    { "sx", &FxLayer::sx, 0, 20000, 16, nullptr, 0 },
    { "sy", &FxLayer::sy, 0, 20000, 16, nullptr, 0 },
    { "sz", &FxLayer::sz, 0, 20000, 16, nullptr, 0 },
    { "shell", &FxLayer::shell, 0, 100, 0, nullptr, 0 },
    { "ox", &FxLayer::ox, -20000, 20000, 0, nullptr, 0 },
    { "oy", &FxLayer::oy, -20000, 20000, 0, nullptr, 0 },
    { "oz", &FxLayer::oz, -20000, 20000, 0, nullptr, 0 },
    { "mx", &FxLayer::mx, -20000, 20000, 0, nullptr, 0 },
    { "my", &FxLayer::my, -20000, 20000, 0, nullptr, 0 },
    { "mz", &FxLayer::mz, -20000, 20000, 0, nullptr, 0 },
    { "dir", &FxLayer::dir, 0, 3, 0, FXN(kFxDir) },
    { "speed", &FxLayer::speed, 0, 10000, 60, nullptr, 0 },
    { "speedvar", &FxLayer::speedvar, 0, 100, 30, nullptr, 0 },
    { "spread", &FxLayer::spread, 0, 180, 20, nullptr, 0 },
    { "grav", &FxLayer::grav, -3000, 3000, 0, nullptr, 0 },
    { "drag", &FxLayer::drag, 0, 2000, 0, nullptr, 0 },
    { "wind", &FxLayer::wind, 0, 200, 0, nullptr, 0 },
    { "stir", &FxLayer::stir, 0, 2000, 0, nullptr, 0 },
    { "stirsize", &FxLayer::stirsize, 5, 2000, 60, nullptr, 0 },
    { "stirspeed", &FxLayer::stirspeed, 0, 500, 100, nullptr, 0 },
    { "swirl", &FxLayer::swirl, -1440, 1440, 0, nullptr, 0 },
    { "pull", &FxLayer::pull, -3000, 3000, 0, nullptr, 0 },
    { "hit", &FxLayer::hit, 0, 3, 0, FXN(kFxHit) },
    { "bounce", &FxLayer::bounce, 0, 100, 40, nullptr, 0 },
    { "follow", &FxLayer::follow, 0, 1, 0, nullptr, 0 },
    { "size", &FxLayer::size, 1, 5000, 20, nullptr, 0 },
    { "sizevar", &FxLayer::sizevar, 0, 95, 30, nullptr, 0 },
    { "turn", &FxLayer::turn, 0, 1, 1, nullptr, 0 },
    { "spin", &FxLayer::spin, 0, 1440, 0, nullptr, 0 },
    { "stretch", &FxLayer::stretch, 0, 500, 0, nullptr, 0 },
    { "range", &FxLayer::range, 10, 5000, 200, nullptr, 0 },
};
#undef FXN

static const FxKey* fx_key(const std::string& k) {
    static const std::unordered_map<std::string, const FxKey*> by = [] {
        std::unordered_map<std::string, const FxKey*> m;
        for (const FxKey& f : kFxKeys) m[f.key] = &f;
        return m;
    }();
    auto it = by.find(k);
    return it == by.end() ? nullptr : it->second;
}

static FxLine fx_flat(int curve) {
    FxLine l;
    if (curve == FX_COLOR) l.push_back({ 0.f, { 255, 255, 255 } });
    else if (curve == FX_FADE) { l.push_back({ 0.f, { 100, 0, 0 } }); l.push_back({ 1.f, { 0, 0, 0 } }); }
    else l.push_back({ 0.f, { 100, 0, 0 } });
    return l;
}

static std::string fx_line_text(int curve, const FxLine& l) {
    std::string o;
    char b[48];
    for (const FxPoint& p : l) {
        if (!o.empty()) o += ',';
        if (curve == FX_COLOR)
            std::snprintf(b, sizeof(b), "%.4g:%02x%02x%02x", p.x, (int)p.v[0] & 255, (int)p.v[1] & 255, (int)p.v[2] & 255);
        else std::snprintf(b, sizeof(b), "%.4g:%.4g", p.x, p.v[0]);
        o += b;
    }
    return o;
}

static void fx_line_sort(FxLine& l) {
    std::stable_sort(l.begin(), l.end(), [](const FxPoint& a, const FxPoint& b) { return a.x < b.x; });
}

static FxLine fx_line_read(int curve, const std::string& t) {
    FxLine l;
    std::istringstream in(t);
    std::string one;
    while (std::getline(in, one, ',') && (int)l.size() < kFxPoints) {
        size_t c = one.find(':');
        if (c == std::string::npos) continue;
        FxPoint p{};
        p.x = std::clamp((float)std::atof(one.substr(0, c).c_str()), 0.f, 1.f);
        std::string v = one.substr(c + 1);
        if (curve == FX_COLOR) {
            if (!v.empty() && v[0] == '#') v.erase(0, 1);
            unsigned long n = std::strtoul(v.c_str(), nullptr, 16);
            p.v[0] = (float)((n >> 16) & 255); p.v[1] = (float)((n >> 8) & 255); p.v[2] = (float)(n & 255);
        } else p.v[0] = std::clamp((float)std::atof(v.c_str()), 0.f, 1000.f);
        if (!std::isfinite(p.x) || !std::isfinite(p.v[0])) continue;
        l.push_back(p);
    }
    if (l.empty()) return fx_flat(curve);
    fx_line_sort(l);
    return l;
}

/* The curve at x: straight between colors; smooth, and never past its
   points, between numbers. */
static void fx_line_at(int curve, const FxLine& l, float x, float out[3]) {
    const int n = (int)l.size();
    out[0] = out[1] = out[2] = 0.f;
    if (!n) return;
    if (x <= l[0].x || n == 1) { for (int k = 0; k < 3; ++k) out[k] = l[0].v[k]; return; }
    if (x >= l[n - 1].x) { for (int k = 0; k < 3; ++k) out[k] = l[n - 1].v[k]; return; }
    int i = 0;
    while (i + 2 < n && l[i + 1].x <= x) ++i;
    const float h = l[i + 1].x - l[i].x;
    const float t = h > 1e-6f ? (x - l[i].x) / h : 1.f;
    if (curve == FX_COLOR) {
        for (int k = 0; k < 3; ++k) out[k] = l[i].v[k] + (l[i + 1].v[k] - l[i].v[k]) * t;
        return;
    }
    auto slope = [&](int a) {
        float d = l[a + 1].x - l[a].x;
        return d > 1e-6f ? (l[a + 1].v[0] - l[a].v[0]) / d : 0.f;
    };
    auto tangent = [&](int a) {
        if (a == 0) return slope(0);
        if (a == n - 1) return slope(n - 2);
        float p = slope(a - 1), q = slope(a);
        if (p * q <= 0.f) return 0.f;
        return 2.f * p * q / (p + q);
    };
    const float a = l[i].v[0], b = l[i + 1].v[0], ma = tangent(i) * h, mb = tangent(i + 1) * h;
    const float t2 = t * t, t3 = t2 * t;
    float v = a * (2 * t3 - 3 * t2 + 1) + ma * (t3 - 2 * t2 + t) + b * (3 * t2 - 2 * t3) + mb * (t3 - t2);
    out[0] = std::max(0.f, v);
}

static std::string fx_clean(std::string s) {
    for (char& c : s) if (c == ';' || c == '~' || c == '\n' || c == '\r') c = ' ';
    return s;
}

static std::string fx_write(const std::vector<FxLayer>& ls) {
    std::string o;
    for (const FxLayer& l : ls) {
        if (!o.empty()) o += '~';
        o += "name=" + fx_clean(l.name);
        for (const FxKey& f : kFxKeys) {
            int v = l.*(f.at);
            if (v == f.def) continue;
            o += std::string(";") + f.key + "=" + (f.names ? std::string(f.names[v]) : std::to_string(v));
        }
        if (!l.image.empty()) o += ";image=" + fx_clean(l.image);
        for (int c = 0; c < FX_CURVES; ++c) {
            std::string t = fx_line_text(c, l.line[c]);
            if (t != fx_line_text(c, fx_flat(c))) o += std::string(";") + kFxCurveKey[c] + "=" + t;
        }
    }
    return o;
}

static bool fx_put(FxLayer& l, const std::string& k, const std::string& v) {
    if (k == "name") { l.name = fx_clean(v); return true; }
    if (k == "image") { l.image = fx_clean(v); l.imageId = 0; return true; }
    for (int c = 0; c < FX_CURVES; ++c)
        if (k == kFxCurveKey[c]) { l.line[c] = fx_line_read(c, v); return true; }
    const FxKey* f = fx_key(k);
    if (!f) return false;
    int n = 0;
    bool named = false;
    for (int i = 0; i < f->nameN; ++i) if (v == f->names[i]) { n = i; named = true; }
    if (!named) {
        try { n = std::stoi(v); } catch (...) { return false; }
    }
    l.*(f->at) = std::clamp(n, f->lo, f->hi);
    return true;
}

static std::vector<FxLayer> fx_read(const std::string& text) {
    std::vector<FxLayer> ls;
    std::istringstream in(text);
    std::string one, kv;
    while (std::getline(in, one, '~') && (int)ls.size() < kFxLayers) {
        if (one.empty()) continue;
        FxLayer l;
        for (int c = 0; c < FX_CURVES; ++c) l.line[c] = fx_flat(c);
        std::istringstream f(one);
        while (std::getline(f, kv, ';')) {
            size_t q = kv.find('=');
            if (q == std::string::npos) continue;
            size_t a = kv.find_first_not_of(" \t\n");
            fx_put(l, kv.substr(a, q - a), kv.substr(q + 1));
        }
        ls.push_back(std::move(l));
    }
    return ls;
}

#include "fx_presets.inl"

static const FxPreset* fx_preset(const std::string& name) {
    auto low = [](std::string s) {
        std::string o;
        for (char c : s) if (c != ' ' && c != '_' && c != '-') o += (char)std::tolower((unsigned char)c);
        return o;
    };
    std::string want = low(name);
    for (const FxPreset& p : kFxPresets) if (low(p.name) == want) return &p;
    return nullptr;
}

/* An emitter from before there were layers: its picture, falling as it did. */
static FxLayer fx_legacy(const Entity& e) {
    FxLayer l;
    for (int c = 0; c < FX_CURVES; ++c) l.line[c] = fx_flat(c);
    const bool hd = e.emitHD != 0;
    l.shape = FXS_PICTURE;
    l.image = e.sprite;
    l.rate = std::max(1, e.emitRate * (hd ? 4 : 1));
    l.life = std::clamp(e.emitLife, 20, 60000);
    l.lifevar = 0;
    l.speed = e.emitSpeed;
    l.speedvar = 0;
    l.spread = std::clamp(e.emitSpread, 0, 180);
    l.grav = 420;
    l.size = std::max(1, hd ? e.emitSize * 27 / 20 : e.emitSize);
    l.sizevar = 0;
    l.turn = 0;
    l.line[FX_COLOR] = { { 0.f, { (float)e.r, (float)e.g, (float)e.b } } };
    l.line[FX_FADE] = { { 0.f, { e.a / 2.55f * (hd ? 0.4f : 1.f), 0, 0 } }, { 1.f, { 0, 0, 0 } } };
    return l;
}

/* The layers of an object, read again only when its text changed. */
struct FxCache { std::string from; std::vector<FxLayer> layers; int rev = 0; bool ok = false; };
static std::unordered_map<int, FxCache> g_fxCache;   /* by slot */
static int g_fxRev = 0;

static FxCache& fx_of(int s) {
    const Entity& e = g.entities[s];
    FxCache& c = g_fxCache[s];
    std::string old;
    const std::string* from = &e.fx;
    if (e.fx.empty()) {
        char b[160];
        std::snprintf(b, sizeof(b), "?%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,", e.emitRate, e.emitLife, e.emitSpeed, e.emitSpread, e.emitSize,
                      e.emitHD, e.r, e.g, e.b, e.a);
        old = b + e.sprite;
        from = &old;
    }
    if (c.ok && c.from == *from) return c;
    c.layers = e.fx.empty() ? std::vector<FxLayer>{ fx_legacy(e) } : fx_read(e.fx);
    c.from = *from;
    c.ok = true;
    c.rev = ++g_fxRev;
    return c;
}

/* Playing: one for each emitter that is shown, and one for each play_effect. */
struct FxRun {
    int uid = 0;
    int entity = 0;             /* id of the object, 0 for play_effect */
    int slot = -1;
    double start = 0, stop = -1;
    int turn = 0;               /* how many times it was played */
    unsigned seen = 0;
    bool dead = false;
    /* play_effect: its own copy */
    std::vector<FxLayer> own;
    int rev = 0;
    float x = 0, y = 0, z = 0;
    float scale = 1.f, amount = 1.f;
    /* where the object has been, newest last (world metres) */
    struct At { double t; float p[3]; };
    std::vector<At> been;
    /* heights of the ground round it, metres */
    std::vector<float> ground;
    float gx = 0, gz = 0, gcell = 0;
    int gnext = 0, gmade = 0;
    double gat = -1e9;
    std::vector<float> data[kFxLayers];
    int dataRev[kFxLayers] = {};
    int lineRev[kFxLayers] = {};
    bool moved = false;
};
static std::vector<std::unique_ptr<FxRun>> g_fxRuns;
static double g_fxNow = 1e6;   /* seconds; not from 0, so that long ago can be written */
static int g_fxUid = 0;

static int fx_life(const FxLayer& l) { return l.life; }

/* how long a burst effect lasts, in seconds; below 0 when it never ends */
static double fx_length(const std::vector<FxLayer>& ls) {
    double end = 0;
    for (const FxLayer& l : ls) {
        if (!l.on) continue;
        if (!l.burst || l.again > 0) return -1.0;
        end = std::max(end, (l.delay + l.over + fx_life(l)) / 1000.0);
    }
    return end;
}

static const std::vector<FxLayer>& fx_layers(const FxRun& r) {
    if (r.entity && r.slot >= 0 && r.slot < (int)g.entities.size()) return fx_of(r.slot).layers;
    return r.own;
}

static FxRun* fx_run_of(int slot) {
    if (!active_slot(slot)) return nullptr;
    const int id = g.entities[slot].id;
    for (auto& r : g_fxRuns) if (r->entity == id && r->slot == slot) return r.get();
    return nullptr;
}

static void fx_restart(FxRun& r) {
    r.start = g_fxNow;
    r.stop = -1;
    ++r.turn;
}

static void fx_reset() {
    g_fxRuns.clear();
    g_fxCache.clear();
}

/* Once a frame: which effects play, and how old they are. */
static void fx_tick() {
    float dt = (float)g.dtSeconds;
    if (dt < 0.f) dt = 0.f;
    if (dt > 0.1f) dt = 0.1f;
    if (g_gamePaused) dt = 0.f;
    g_fxNow += dt;
    static unsigned frame = 0;
    ++frame;
    const bool playing = engine_ui_playing() != 0;
    static bool was = false;
    if (was != playing) { was = playing; g_fxRuns.clear(); }
    if (g.render3d) {
        for (int s = 0; s < (int)g.entities.size(); ++s) {
            Entity& e = g.entities[s];
            if (!e.active || e.kind != "emitter" || !entity_shown(s)) continue;
            FxRun* r = fx_run_of(s);
            if (!r) {
                auto n = std::make_unique<FxRun>();
                n->uid = ++g_fxUid;
                n->entity = e.id;
                n->slot = s;
                n->start = g_fxNow;
                n->turn = n->uid * 7;
                if (playing && !e.fxAuto) n->stop = g_fxNow - 1e5;   /* long over */
                r = n.get();
                g_fxRuns.push_back(std::move(n));
            }
            r->seen = frame;
            r->scale = e.fxScale / 100.f;
            r->amount = e.fxAmount / 100.f;
            if (!playing) {
                /* the editor shows a burst again and again while it is selected */
                if (r->stop >= 0) fx_restart(*r);
                double len = fx_length(fx_of(s).layers);
                if (e.selected && len >= 0 && g_fxNow - r->start > len + 0.7) fx_restart(*r);
            }
        }
    }
    for (size_t i = 0; i < g_fxRuns.size();) {
        FxRun& r = *g_fxRuns[i];
        bool gone = r.dead;
        if (r.entity) gone = gone || r.seen != frame;
        else {
            double len = fx_length(r.own);
            if (len >= 0 && g_fxNow - r.start > len + 0.1) gone = true;
            if (r.stop >= 0) {
                int most = 0;
                for (const FxLayer& l : r.own) most = std::max(most, l.life);
                if (g_fxNow - r.stop > most / 1000.0 + 0.1) gone = true;
            }
        }
        if (gone) {
            g_fxRuns[i] = std::move(g_fxRuns.back());
            g_fxRuns.pop_back();
        } else ++i;
    }
}

/* ---- for the editor, scripts and tools ---- */

static bool fx_slot(int s) { return active_slot(s) && g.entities[s].kind == "emitter"; }

static FxLayer* fx_layer(int s, int i) {
    if (!fx_slot(s)) return nullptr;
    auto& l = fx_of(s).layers;
    return i >= 0 && i < (int)l.size() ? &l[i] : nullptr;
}

/* after a change: back into the object's text */
static void fx_store(int s) {
    FxCache& c = g_fxCache[s];
    g.entities[s].fx = fx_write(c.layers);
    c.from = g.entities[s].fx;
    c.rev = ++g_fxRev;
}

extern "C" const char* engine_entity_fx(int s) { return active_slot(s) ? g.entities[s].fx.c_str() : ""; }
extern "C" void engine_entity_set_fx(int s, const char* t) {
    if (!active_slot(s)) return;
    g.entities[s].fx = t && *t ? fx_write(fx_read(t)) : std::string();
}
extern "C" int engine_entity_fx_auto(int s) { return active_slot(s) ? g.entities[s].fxAuto : 1; }
extern "C" void engine_entity_set_fx_auto(int s, int v) { if (active_slot(s)) g.entities[s].fxAuto = v ? 1 : 0; }
extern "C" int engine_entity_fx_amount(int s) { return active_slot(s) ? g.entities[s].fxAmount : 100; }
extern "C" void engine_entity_set_fx_amount(int s, int v) { if (active_slot(s)) g.entities[s].fxAmount = std::clamp(v, 0, 1000); }
extern "C" int engine_entity_fx_scale(int s) { return active_slot(s) ? g.entities[s].fxScale : 100; }
extern "C" void engine_entity_set_fx_scale(int s, int v) { if (active_slot(s)) g.entities[s].fxScale = std::clamp(v, 5, 2000); }

extern "C" int engine_fx_preset_count() { return (int)(sizeof(kFxPresets) / sizeof(kFxPresets[0])); }
extern "C" const char* engine_fx_preset_name(int i) { return i >= 0 && i < engine_fx_preset_count() ? kFxPresets[i].name : ""; }
extern "C" int engine_fx_preset_group(int i) { return i >= 0 && i < engine_fx_preset_count() ? kFxPresets[i].group : 0; }
extern "C" int engine_entity_fx_use(int s, const char* name) {
    const FxPreset* p = name ? fx_preset(name) : nullptr;
    if (!p || !fx_slot(s)) return 0;
    g.entities[s].fx = fx_write(fx_read(p->text));
    if (FxRun* r = fx_run_of(s)) fx_restart(*r);
    return 1;
}

extern "C" int engine_fx_layers(int s) { return fx_slot(s) ? (int)fx_of(s).layers.size() : 0; }
/* which: 0 add one, 1 copy it, 2 take it away, 3 up, 4 down. Gives the layer to show next. */
extern "C" int engine_fx_layer_do(int s, int i, int which) {
    if (!fx_slot(s)) return 0;
    auto& ls = fx_of(s).layers;
    const int n = (int)ls.size();
    if (which == 0 || which == 1) {
        if (n >= kFxLayers) return i;
        FxLayer l;
        for (int c = 0; c < FX_CURVES; ++c) l.line[c] = fx_flat(c);
        if (which == 1 && i >= 0 && i < n) l = ls[i];
        l.name = which == 1 ? l.name + " 2" : "Layer " + std::to_string(n + 1);
        int at = which == 1 ? i + 1 : n;
        ls.insert(ls.begin() + at, std::move(l));
        fx_store(s);
        return at;
    }
    if (i < 0 || i >= n) return 0;
    if (which == 2) {
        if (n < 2) return i;
        ls.erase(ls.begin() + i);
        fx_store(s);
        return std::min(i, n - 2);
    }
    int j = which == 3 ? i - 1 : i + 1;
    if (j < 0 || j >= n) return i;
    std::swap(ls[i], ls[j]);
    fx_store(s);
    return j;
}
extern "C" int engine_fx_get(int s, int i, const char* key) {
    FxLayer* l = fx_layer(s, i);
    const FxKey* f = key ? fx_key(key) : nullptr;
    return l && f ? l->*(f->at) : 0;
}
extern "C" void engine_fx_set(int s, int i, const char* key, int v) {
    FxLayer* l = fx_layer(s, i);
    const FxKey* f = key ? fx_key(key) : nullptr;
    if (!l || !f) return;
    v = std::clamp(v, f->lo, f->hi);
    if (l->*(f->at) == v) return;
    l->*(f->at) = v;
    fx_store(s);
}
/* which: 0 lowest, 1 highest, 2 default */
extern "C" int engine_fx_limit(const char* key, int which) {
    const FxKey* f = key ? fx_key(key) : nullptr;
    return !f ? 0 : which == 0 ? f->lo : which == 1 ? f->hi : f->def;
}
extern "C" const char* engine_fx_word(int s, int i, int which) {   /* 0 name, 1 picture */
    FxLayer* l = fx_layer(s, i);
    return !l ? "" : which ? l->image.c_str() : l->name.c_str();
}
extern "C" void engine_fx_set_word(int s, int i, int which, const char* t) {
    FxLayer* l = fx_layer(s, i);
    if (!l || !t) return;
    fx_put(*l, which ? "image" : "name", which ? proj_relativise(t) : std::string(t));
    fx_store(s);
}
extern "C" int engine_fx_points(int s, int i, int c) {
    FxLayer* l = fx_layer(s, i);
    return l && c >= 0 && c < FX_CURVES ? (int)l->line[c].size() : 0;
}
static FxPoint* fx_point(int s, int i, int c, int k) {
    return k >= 0 && k < engine_fx_points(s, i, c) ? &fx_layer(s, i)->line[c][k] : nullptr;
}
static int fx_rgb(const float v[3]) {
    auto b = [](float x) { return std::clamp((int)(x + 0.5f), 0, 255); };
    return b(v[0]) << 16 | b(v[1]) << 8 | b(v[2]);
}
extern "C" int engine_fx_point_x(int s, int i, int c, int k) {   /* 0..1000 */
    FxPoint* p = fx_point(s, i, c, k);
    return p ? (int)(p->x * 1000.f + 0.5f) : 0;
}
extern "C" int engine_fx_point_v(int s, int i, int c, int k) {   /* percent, or 0xRRGGBB */
    FxPoint* p = fx_point(s, i, c, k);
    return !p ? 0 : c == FX_COLOR ? fx_rgb(p->v) : (int)(p->v[0] + 0.5f);
}
static void fx_point_put(FxPoint& p, int c, int x, int v) {
    p.x = std::clamp(x / 1000.f, 0.f, 1.f);
    if (c == FX_COLOR) { p.v[0] = (float)((v >> 16) & 255); p.v[1] = (float)((v >> 8) & 255); p.v[2] = (float)(v & 255); }
    else p.v[0] = (float)std::clamp(v, 0, 1000);
}
/* Moves a point, between its neighbours. */
extern "C" void engine_fx_point_set(int s, int i, int c, int k, int x, int v) {
    FxPoint* p = fx_point(s, i, c, k);
    if (!p) return;
    const int n = engine_fx_points(s, i, c);
    if (k > 0) x = std::max(x, engine_fx_point_x(s, i, c, k - 1) + 1);
    if (k + 1 < n) x = std::min(x, engine_fx_point_x(s, i, c, k + 1) - 1);
    fx_point_put(*p, c, x, v);
    fx_store(s);
}
extern "C" int engine_fx_point_add(int s, int i, int c, int x, int v) {
    FxLayer* l = fx_layer(s, i);
    if (!l || c < 0 || c >= FX_CURVES || (int)l->line[c].size() >= kFxPoints) return -1;
    FxPoint p{};
    fx_point_put(p, c, x, v);
    FxLine& n = l->line[c];
    size_t at = 0;
    while (at < n.size() && n[at].x <= p.x) ++at;
    n.insert(n.begin() + (long)at, p);
    fx_store(s);
    return (int)at;
}
extern "C" void engine_fx_point_remove(int s, int i, int c, int k) {
    if (!fx_point(s, i, c, k) || engine_fx_points(s, i, c) < 2) return;
    FxLine& n = fx_layer(s, i)->line[c];
    n.erase(n.begin() + k);
    fx_store(s);
}
extern "C" int engine_fx_curve_at(int s, int i, int c, int x) {
    FxLayer* l = fx_layer(s, i);
    if (!l || c < 0 || c >= FX_CURVES) return 0;
    float v[3];
    fx_line_at(c, l->line[c], x / 1000.f, v);
    return c == FX_COLOR ? fx_rgb(v) : (int)(v[0] + 0.5f);
}
/* back to how it starts out */
extern "C" void engine_fx_curve_reset(int s, int i, int c) {
    FxLayer* l = fx_layer(s, i);
    if (!l || c < 0 || c >= FX_CURVES) return;
    l->line[c] = fx_flat(c);
    fx_store(s);
}

extern "C" void engine_particles_start(int s) {
    if (!fx_slot(s)) return;
    if (FxRun* r = fx_run_of(s)) { fx_restart(*r); return; }
    auto n = std::make_unique<FxRun>();
    n->uid = ++g_fxUid;
    n->entity = g.entities[s].id;
    n->slot = s;
    n->start = g_fxNow;
    n->turn = n->uid * 7;
    g_fxRuns.push_back(std::move(n));
}
extern "C" void engine_particles_stop(int s) {
    FxRun* r = fx_run_of(s);
    if (r && r->stop < 0) r->stop = g_fxNow;
}
extern "C" int engine_particles_on(int s) {
    FxRun* r = fx_run_of(s);
    if (!r || r->stop >= 0) return 0;
    double len = fx_length(fx_of(s).layers);
    return len < 0 || g_fxNow - r->start < len ? 1 : 0;
}

/* Plays an effect once at a place: a ready-made one, or the settings of the
   emitter of that name. Gives a number for engine_effect_stop, 0 if there is
   no such effect. */
extern "C" int engine_play_effect(const char* name, float x, float y, float z, int percent) {
    if (!name || !*name || !g.render3d || g_fxRuns.size() >= 256) return 0;
    auto n = std::make_unique<FxRun>();
    int s = engine_entity_find_by_name(name);
    if (s >= 0 && fx_slot(s)) {
        n->own = fx_of(s).layers;
        n->scale = g.entities[s].fxScale / 100.f;
        n->amount = g.entities[s].fxAmount / 100.f;
    } else if (const FxPreset* p = fx_preset(name)) n->own = fx_read(p->text);
    else {
        static std::string said;
        if (said != name) { said = name; log_push(std::string("play_effect: there is no effect called ") + name); }
        return 0;
    }
    n->scale *= std::clamp(percent, 5, 2000) / 100.f;
    n->uid = ++g_fxUid;
    n->rev = ++g_fxRev;
    n->start = g_fxNow;
    n->turn = n->uid * 7;
    n->x = x; n->y = y; n->z = z;
    const int id = n->uid;
    g_fxRuns.push_back(std::move(n));
    return id;
}
extern "C" void engine_effect_stop(int id) {
    for (auto& r : g_fxRuns) if (!r->entity && r->uid == id && r->stop < 0) r->stop = g_fxNow;
}
namespace r3d { static int depth_of(const Entity& e); }
extern "C" int engine_play_effect_on(int s, const char* name, int percent) {
    if (!active_slot(s)) return 0;
    const Entity& e = g.entities[s];
    return engine_play_effect(name, e.x + e.w * 0.5f, e.y + e.h * 0.5f, e.z + r3d::depth_of(e) * 0.5f, percent);
}
