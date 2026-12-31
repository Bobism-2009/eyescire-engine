// =============================================================================
// Game UI behavior: show / hide animations, tweens, screens with a back
// stack, and moving focus with the keyboard or a gamepad.
//
// Motion is visual only: an offset (canvas units), a scale and an opacity on
// top of where the layout puts an element. A parent's motion carries its
// children along (they move, scale and fade with it). ui_motion_apply() runs
// at the end of every layout, so drawing and clicking both see it.
//
// Animations and screens only run between engine_ui_play(1) and
// engine_ui_play(0) (Play in the editor, an exported game). Outside that,
// showing and hiding is instant and nothing moves.
//
// Scene fields 244..258 (see Entity in engine.cpp).
// =============================================================================

namespace {

/* What moves an element right now: a show / hide animation on top of the
   values tweens set (base). */
struct UiMo {
    int   id = 0;
    float box = 0, boy = 0, bsc = 1, bop = 1;   /* base, set by tweens */
    float aox = 0, aoy = 0, asc = 1, aop = 1;   /* from the animation */
    int   anim = 0;                             /* 0 none, 1 showing, 2 hiding */
    float t = 0;                                /* 0..1 */
    bool  preview = false;                      /* the editor's Preview: hiding does not hide */
};
static std::vector<UiMo> g_uiMo;

struct UiTween {
    int slot, id, prop, ease;
    float from, to, t, dur;
    int c0, c1;   /* colors, for prop 6 */
};
static std::vector<UiTween> g_uiTweens;

static std::vector<int> g_uiScreens;   /* entity ids; the last one is on top */
static std::map<int, int> g_uiScreenFocus;   /* screen id -> id focused when it was left */
static bool g_uiPlay = false;
static int  g_uiNav = -1;              /* focused slot, -1 none */
static int  g_uiNavId = 0;
static int  g_uiNavShow = 0;           /* 1: focus is shown (keyboard / gamepad in use) */

static int* ui_behave_field(int s, int which, int* lo, int* hi) {
    if (!active_slot(s)) return nullptr;
    Entity& e = g.entities[s];
    struct F { int Entity::*m; int lo, hi; };
    static const F f[] = {
        { &Entity::uiInFx, 0, 7 },     { &Entity::uiInMs, 0, 5000 },   { &Entity::uiInEase, 0, 5 },
        { &Entity::uiOutFx, -1, 7 },   { &Entity::uiOutMs, 0, 5000 },  { &Entity::uiOutEase, 0, 5 },
        { &Entity::uiAnimDist, 0, 4000 }, { &Entity::uiScreen, 0, 1 }, { &Entity::uiClickAct, 0, 3 },
    };
    if (which < 0 || which >= (int)(sizeof(f) / sizeof(f[0]))) return nullptr;
    if (lo) *lo = f[which].lo;
    if (hi) *hi = f[which].hi;
    return &(e.*(f[which].m));
}

/* 0 click target, 1 first focus, 2..5 focus up / down / left / right */
static std::string* ui_behave_text(int s, int which) {
    if (!active_slot(s)) return nullptr;
    Entity& e = g.entities[s];
    switch (which) {
    case 0: return &e.uiClickArg;
    case 1: return &e.uiFirstFocus;
    case 2: return &e.uiNavU;
    case 3: return &e.uiNavD;
    case 4: return &e.uiNavL;
    case 5: return &e.uiNavR;
    default: return nullptr;
    }
}

static float ui_ease(int k, float t) {
    t = std::clamp(t, 0.f, 1.f);
    switch (k) {
    case 0: return t;
    case 1: { float u = 1.f - t; return 1.f - u * u * u; }
    case 2: return t < 0.5f ? 4.f * t * t * t : 1.f - std::pow(-2.f * t + 2.f, 3.f) * 0.5f;
    case 3: { const float c1 = 1.70158f, c3 = c1 + 1.f; float u = t - 1.f; return 1.f + c3 * u * u * u + c1 * u * u; }
    case 4: {
        const float n = 7.5625f, d = 2.75f;
        if (t < 1.f / d) return n * t * t;
        if (t < 2.f / d) { t -= 1.5f / d; return n * t * t + 0.75f; }
        if (t < 2.5f / d) { t -= 2.25f / d; return n * t * t + 0.9375f; }
        t -= 2.625f / d; return n * t * t + 0.984375f;
    }
    case 5: return t * t * t;
    default: return t;
    }
}

static UiMo* ui_mo(int s, bool make) {
    if (!active_slot(s)) return nullptr;
    if ((int)g_uiMo.size() < (int)g.entities.size()) {
        if (!make) return nullptr;
        g_uiMo.resize(g.entities.size());
    }
    UiMo& m = g_uiMo[s];
    if (m.id != g.entities[s].id) {
        if (!make) return nullptr;
        m = UiMo{};
        m.id = g.entities[s].id;
    }
    return &m;
}

static int ui_fx_in(const Entity& e) { return e.uiInFx; }
static int ui_fx_out(const Entity& e) { return e.uiOutFx < 0 ? e.uiInFx : e.uiOutFx; }

/* Where the animation puts an element at k (0 = in place, 1 = fully away). */
static void ui_anim_pose(UiMo& m, int fx, float dist, float k) {
    m.aox = m.aoy = 0; m.asc = 1; m.aop = 1;
    switch (fx) {
    case 1: m.aop = 1.f - k; break;
    case 2: m.aox = -dist * k; m.aop = 1.f - k; break;
    case 3: m.aox = dist * k; m.aop = 1.f - k; break;
    case 4: m.aoy = -dist * k; m.aop = 1.f - k; break;
    case 5: m.aoy = dist * k; m.aop = 1.f - k; break;
    case 6: m.asc = 1.f - 0.2f * k; m.aop = 1.f - k; break;
    case 7: m.asc = 1.f + 0.2f * k; m.aop = 1.f - k; break;
    default: break;
    }
    m.aop = std::clamp(m.aop, 0.f, 1.f);
    if (m.asc < 0.f) m.asc = 0.f;
}

static void ui_anim_rest(UiMo& m) {
    m.anim = 0; m.t = 0; m.preview = false;
    m.aox = m.aoy = 0; m.asc = 1; m.aop = 1;
}

static void ui_nav_drop_hidden();
static void ui_nav_set(int s);

/* Show (on) or hide an element, playing its animation in Play. */
static void ui_show_slot(int s, bool on) {
    if (!active_slot(s)) return;
    Entity& e = g.entities[s];
    UiMo* m = ui_mo(s, g_uiPlay);
    if (on) {
        if (m && m->anim == 2) {            /* hiding: turn back from where it is */
            if (ui_fx_in(e) > 0 && e.uiInMs > 0) { m->anim = 1; m->t = std::clamp(1.f - m->t, 0.f, 1.f); }
            else ui_anim_rest(*m);
            e.visible = true;
            return;
        }
        if (e.visible) return;
        e.visible = true;
        if (m && g_uiPlay && ui_fx_in(e) > 0 && e.uiInMs > 0) {
            m->anim = 1; m->t = 0;
            ui_anim_pose(*m, ui_fx_in(e), (float)e.uiAnimDist, 1.f);
        }
    } else {
        if (!e.visible) return;
        if (m && m->anim == 2) return;
        if (m && g_uiPlay && ui_fx_out(e) > 0 && e.uiOutMs > 0) {
            float start = m->anim == 1 ? std::clamp(1.f - m->t, 0.f, 1.f) : 0.f;
            m->anim = 2; m->t = start;
            return;
        }
        if (m) ui_anim_rest(*m);
        e.visible = false;
    }
}

/* Is this element (or a parent) on its way in? */
static bool ui_entering(int s) {
    int guard = 0;
    while (active_slot(s) && guard++ < 64) {
        if (s < (int)g_uiMo.size() && g_uiMo[s].id == g.entities[s].id && g_uiMo[s].anim == 1) return true;
        s = g.entities[s].parentSlot;
    }
    return false;
}

/* Is this element (or a parent) on its way out? */
static bool ui_leaving(int s) {
    int guard = 0;
    while (active_slot(s) && guard++ < 64) {
        UiMo* m = ui_mo(s, false);
        if (m && m->anim == 2) return true;
        s = g.entities[s].parentSlot;
    }
    return false;
}

/* ---- tweens ---- */

/* 0 x, 1 y, 2 w, 3 h, 4 rot, 5 alpha (0..255), 6 color (0xRRGGBB), 7 value
   (bars, sliders 0..100), 8 offset x, 9 offset y, 10 scale, 11 opacity
   (0..1), 12 text size */
static int ui_tween_prop(const char* name) {
    if (!name) return -1;
    static const char* n[] = { "x", "y", "w", "h", "rot", "alpha", "color", "value",
                               "offset_x", "offset_y", "scale", "opacity", "text_size" };
    for (int i = 0; i < 13; ++i) if (std::strcmp(name, n[i]) == 0) return i;
    if (std::strcmp(name, "width") == 0) return 2;
    if (std::strcmp(name, "height") == 0) return 3;
    if (std::strcmp(name, "rotation") == 0) return 4;
    if (std::strcmp(name, "fade") == 0) return 11;
    if (std::strcmp(name, "size") == 0) return 12;
    return -1;
}

static int ui_ease_by_name(const char* n) {
    if (!n || !*n) return 1;
    std::string s(n);
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    if (s == "linear" || s == "even") return 0;
    if (s == "smooth" || s == "ease_out" || s == "out") return 1;
    if (s == "ease_in_out" || s == "in_out" || s == "smooth_both") return 2;
    if (s == "overshoot" || s == "back" || s == "pop") return 3;
    if (s == "bounce") return 4;
    if (s == "ease_in" || s == "in" || s == "speed_up") return 5;
    return 1;
}

static float ui_prop_get(int s, int prop) {
    Entity& e = g.entities[s];
    UiMo* m = ui_mo(s, true);
    switch (prop) {
    case 0: return (float)e.x;
    case 1: return (float)e.y;
    case 2: return (float)e.w;
    case 3: return (float)e.h;
    case 4: return (float)e.rotDeg;
    case 5: return (float)e.a;
    case 7: return (float)e.uiValue;
    case 8: return m ? m->box : 0.f;
    case 9: return m ? m->boy : 0.f;
    case 10: return m ? m->bsc : 1.f;
    case 11: return m ? m->bop : 1.f;
    case 12: return (float)e.fontPx;
    default: return 0.f;
    }
}

extern "C" void engine_entity_set_x(int s, int v);
extern "C" void engine_entity_set_y(int s, int v);
extern "C" void engine_entity_set_w(int s, int v);
extern "C" void engine_entity_set_h(int s, int v);
extern "C" void engine_entity_set_rot(int s, int v);
extern "C" void engine_entity_set_alpha(int s, int a);
extern "C" void engine_entity_set_color(int s, int r, int g_, int b);
extern "C" void engine_entity_set_ui_value(int s, int v);
extern "C" void engine_entity_set_font_px(int s, int v);

static void ui_prop_set(int s, int prop, float v, int c0, int c1, float k) {
    UiMo* m = ui_mo(s, true);
    int iv = (int)std::lround(v);
    switch (prop) {
    case 0: engine_entity_set_x(s, iv); break;
    case 1: engine_entity_set_y(s, iv); break;
    case 2: engine_entity_set_w(s, std::max(0, iv)); break;
    case 3: engine_entity_set_h(s, std::max(0, iv)); break;
    case 4: engine_entity_set_rot(s, iv); break;
    case 5: engine_entity_set_alpha(s, std::clamp(iv, 0, 255)); break;
    case 6: {
        auto ch = [&](int sh) {
            float a = (float)((c0 >> sh) & 255), b = (float)((c1 >> sh) & 255);
            return std::clamp((int)std::lround(a + (b - a) * k), 0, 255);
        };
        engine_entity_set_color(s, ch(16), ch(8), ch(0));
        g.entities[s].uiOwnFill = 1;   /* show it over the theme's color */
        break;
    }
    case 7: engine_entity_set_ui_value(s, std::clamp(iv, 0, 100)); break;
    case 8: if (m) m->box = v; break;
    case 9: if (m) m->boy = v; break;
    case 10: if (m) m->bsc = std::max(0.f, v); break;
    case 11: if (m) m->bop = std::clamp(v, 0.f, 1.f); break;
    case 12: engine_entity_set_font_px(s, std::max(1, iv)); break;
    default: break;
    }
}

static void ui_tween_start(int s, int prop, float to, float secs, int ease) {
    if (!active_slot(s) || prop < 0) return;
    for (size_t i = 0; i < g_uiTweens.size(); ++i)
        if (g_uiTweens[i].slot == s && g_uiTweens[i].prop == prop) { g_uiTweens.erase(g_uiTweens.begin() + i); break; }
    const Entity& e = g.entities[s];
    UiTween t{};
    t.slot = s; t.id = e.id; t.prop = prop; t.ease = ease;
    t.from = ui_prop_get(s, prop); t.to = to; t.t = 0; t.dur = secs;
    t.c0 = (std::clamp(e.r, 0, 255) << 16) | (std::clamp(e.g, 0, 255) << 8) | std::clamp(e.b, 0, 255);
    t.c1 = std::clamp((int)to, 0, 0xFFFFFF);
    if (secs <= 0.f) { ui_prop_set(s, prop, to, t.c0, t.c1, 1.f); return; }
    g_uiTweens.push_back(t);
}

/* ---- screens ---- */

static int ui_slot_by_id(int id) {
    if (id <= 0) return -1;
    for (int s = 0; s < (int)g.entities.size(); ++s)
        if (active_slot(s) && g.entities[s].id == id) return s;
    return -1;
}

static int ui_slot_by_name(const std::string& name, int within = -1) {
    if (name.empty()) return -1;
    int found = -1;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (!active_slot(s) || g.entities[s].name != name) continue;
        if (within >= 0) {
            int p = s, guard = 0;
            bool in = false;
            while (active_slot(p) && guard++ < 64) { if (p == within) { in = true; break; } p = g.entities[p].parentSlot; }
            if (in) return s;
            if (found < 0) found = s;
            continue;
        }
        return s;
    }
    return found;
}

static bool ui_is_under(int s, int top) {
    int guard = 0;
    while (active_slot(s) && guard++ < 64) {
        if (s == top) return true;
        s = g.entities[s].parentSlot;
    }
    return false;
}

static void ui_screens_prune() {
    for (size_t i = 0; i < g_uiScreens.size();) {
        int s = ui_slot_by_id(g_uiScreens[i]);
        if (s < 0) g_uiScreens.erase(g_uiScreens.begin() + i);
        else ++i;
    }
}

/* Open a screen: every other open screen hides, this one shows on top. */
static void ui_screen_open(int s) {
    if (!active_slot(s)) return;
    for (int o = 0; o < (int)g.entities.size(); ++o) {
        if (o == s || !active_slot(o) || !g.entities[o].uiScreen || !g.entities[o].visible) continue;
        if (ui_is_under(s, o) || ui_is_under(o, s)) continue;
        ui_show_slot(o, false);
    }
    ui_show_slot(s, true);
    int id = g.entities[s].id;
    /* remember what was focused on the screen being left, for Back */
    ui_screens_prune();
    if (!g_uiScreens.empty() && g_uiNav >= 0 && active_slot(g_uiNav))
        g_uiScreenFocus[g_uiScreens.back()] = g.entities[g_uiNav].id;
    g_uiScreens.erase(std::remove(g_uiScreens.begin(), g_uiScreens.end(), id), g_uiScreens.end());
    g_uiScreens.push_back(id);
    g_uiNav = -1;
}

/* Back to the screen opened before the top one. 0 when there is none. */
static int ui_screen_back() {
    ui_screens_prune();
    if (g_uiScreens.size() < 2) return 0;
    int top = ui_slot_by_id(g_uiScreens.back());
    g_uiScreens.pop_back();
    int prev = ui_slot_by_id(g_uiScreens.back());
    if (top >= 0) ui_show_slot(top, false);
    if (prev >= 0) ui_show_slot(prev, true);
    g_uiNav = -1;
    auto it = g_uiScreenFocus.find(g_uiScreens.back());
    if (it != g_uiScreenFocus.end()) {
        int f = ui_slot_by_id(it->second);
        if (f >= 0) ui_nav_set(f);
    }
    return 1;
}

static int ui_screen_top() {
    ui_screens_prune();
    for (int i = (int)g_uiScreens.size() - 1; i >= 0; --i) {
        int s = ui_slot_by_id(g_uiScreens[i]);
        if (s >= 0 && g.entities[s].visible && !ui_leaving(s)) return s;
    }
    return -1;
}

/* ---- focus ---- */

static bool ui_focus_kind(const Entity& e) {
    const std::string& k = e.kind;
    static const char* w[] = { "button", "checkbox", "toggle", "slider", "field", "dropdown", "tabs", "slot" };
    for (const char* n : w)
        if (k == n || k == std::string("ui_") + n) return true;
    return false;
}

static bool ui_focusable(int s, int scope) {
    if (!ui_slot(s) || !ui_focus_kind(g.entities[s]) || !ui_shown(s) || ui_leaving(s)) return false;
    if (g.entities[s].uiDisabled) return false;
    if (scope >= 0 && !ui_is_under(s, scope)) return false;
    if (s >= (int)g_uiR.size()) return false;
    const UiR& r = g_uiR[s];
    if (r.w < 1.f || r.h < 1.f) return false;
    if (r.op < 0.05f && !ui_entering(s)) return false;   /* faded out by a tween */
    if (r.clipped) {
        float x0 = std::max(r.x, r.cx), x1 = std::min(r.x + r.w, r.cx + r.cw);
        float y0 = std::max(r.y, r.cy), y1 = std::min(r.y + r.h, r.cy + r.ch);
        if (x1 - x0 < 2.f || y1 - y0 < 2.f) return false;
    }
    return true;
}

/* An open dialog keeps focus inside it; otherwise the screen on top. */
static int ui_nav_scope() {
    int d = ui_dialog_top();
    return d >= 0 ? d : ui_screen_top();
}

/* The element focused first: the screen's choice, else the top-left one. */
static int ui_nav_first(int scope) {
    if (scope >= 0) {
        int f = ui_slot_by_name(g.entities[scope].uiFirstFocus, scope);
        if (f >= 0 && ui_focusable(f, scope)) return f;
    }
    int best = -1;
    float bk = 0;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (!ui_focusable(s, scope)) continue;
        const UiR& r = g_uiR[s];
        float k = std::floor((r.y + r.h * 0.5f) / 24.f) * 100000.f + (r.x + r.w * 0.5f);
        if (best < 0 || k < bk) { best = s; bk = k; }
    }
    return best;
}

/* The next element that way: dir 0 up, 1 down, 2 left, 3 right. */
static int ui_nav_pick(int from, int dir, int scope) {
    if (!ui_focusable(from, scope)) return ui_nav_first(scope);
    const std::string* over = ui_behave_text(from, 2 + dir);
    if (over && !over->empty()) {
        int t = ui_slot_by_name(*over, scope);
        if (t >= 0 && ui_focusable(t, scope)) return t;
    }
    const UiR& a = g_uiR[from];
    float ax = a.x + a.w * 0.5f, ay = a.y + a.h * 0.5f;
    int best = -1;
    float bs = 0;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (s == from || !ui_focusable(s, scope)) continue;
        const UiR& b = g_uiR[s];
        float bx = b.x + b.w * 0.5f, by = b.y + b.h * 0.5f;
        float along, across;
        switch (dir) {
        case 0: along = ay - by; across = std::fabs(bx - ax); break;
        case 1: along = by - ay; across = std::fabs(bx - ax); break;
        case 2: along = ax - bx; across = std::fabs(by - ay); break;
        default: along = bx - ax; across = std::fabs(by - ay); break;
        }
        if (along < 1.f) continue;
        /* sideways counts double, so a row or a column is followed first */
        float sc = along + across * 2.f;
        if (best < 0 || sc < bs) { best = s; bs = sc; }
    }
    return best >= 0 ? best : from;
}

/* Tab order: reading order (rows, then left to right). */
static int ui_nav_step(int from, int step, int scope) {
    std::vector<std::pair<float, int>> list;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (!ui_focusable(s, scope)) continue;
        const UiR& r = g_uiR[s];
        list.push_back({ std::floor((r.y + r.h * 0.5f) / 24.f) * 100000.f + (r.x + r.w * 0.5f), s });
    }
    if (list.empty()) return -1;
    std::sort(list.begin(), list.end());
    int at = -1;
    for (int i = 0; i < (int)list.size(); ++i) if (list[i].second == from) at = i;
    if (at < 0) return step >= 0 ? list.front().second : list.back().second;
    int n = (int)list.size();
    return list[((at + step) % n + n) % n].second;
}

static void ui_nav_drop_hidden() {
    if (g_uiNav < 0) return;
    if (!active_slot(g_uiNav) || g.entities[g_uiNav].id != g_uiNavId || !ui_focusable(g_uiNav, ui_nav_scope())) g_uiNav = -1;
}

static void ui_nav_set(int s) {
    g_uiNav = active_slot(s) ? s : -1;
    g_uiNavId = g_uiNav >= 0 ? g.entities[g_uiNav].id : 0;
}

/* ---- the per-frame step ---- */

static bool ui_any_preview() {
    for (const UiMo& m : g_uiMo) if (m.preview && m.anim != 0) return true;
    return false;
}

static void ui_behave_tick(float dt) {
    if (!g_uiPlay && !ui_any_preview()) return;
    if (dt < 0.f) dt = 0.f;
    if (dt > 0.1f) dt = 0.1f;
    /* tweens */
    for (size_t i = 0; i < g_uiTweens.size();) {
        UiTween& t = g_uiTweens[i];
        if (!active_slot(t.slot) || g.entities[t.slot].id != t.id) { g_uiTweens.erase(g_uiTweens.begin() + i); continue; }
        t.t += dt / std::max(0.001f, t.dur);
        float p = std::min(1.f, t.t);
        float k = ui_ease(t.ease, p);
        ui_prop_set(t.slot, t.prop, t.from + (t.to - t.from) * k, t.c0, t.c1, k);
        if (p >= 1.f) { g_uiTweens.erase(g_uiTweens.begin() + i); continue; }
        ++i;
    }
    /* show / hide animations */
    for (int s = 0; s < (int)g_uiMo.size() && s < (int)g.entities.size(); ++s) {
        UiMo& m = g_uiMo[s];
        if (m.anim == 0) continue;
        if (!active_slot(s) || g.entities[s].id != m.id) { m = UiMo{}; continue; }
        Entity& e = g.entities[s];
        bool in = m.anim == 1;
        float ms = (float)(in ? e.uiInMs : e.uiOutMs);
        m.t += dt * 1000.f / std::max(1.f, ms);
        float p = std::min(1.f, m.t);
        float k = in ? 1.f - ui_ease(e.uiInEase, p) : ui_ease(e.uiOutEase, p);
        ui_anim_pose(m, in ? ui_fx_in(e) : ui_fx_out(e), (float)e.uiAnimDist, k);
        if (p >= 1.f) {
            bool keep = m.preview;
            ui_anim_rest(m);
            if (!in && !keep) e.visible = false;
        }
    }
    ui_widgets_tick();
    ui_nav_drop_hidden();
    /* keyboard / gamepad in use: a newly opened screen gets its first focus */
    if (g_uiNavShow && g_uiNav < 0 && g_uiR.size() == g.entities.size()) {
        int f = ui_nav_first(ui_nav_scope());
        if (f >= 0) ui_nav_set(f);
    }
}

/* Turn the layout's rects into what is on screen: each element's motion,
   and its parents', moves and scales it. Opacity multiplies down. */
static void ui_motion_apply() {
    if (g_uiMo.empty()) return;
    const int n = (int)g.entities.size();
    if ((int)g_uiR.size() != n) return;
    bool any = false;
    for (int s = 0; s < n && s < (int)g_uiMo.size(); ++s) {
        const UiMo& m = g_uiMo[s];
        if (!active_slot(s) || m.id != g.entities[s].id) continue;
        if (m.box != 0 || m.boy != 0 || m.bsc != 1 || m.bop != 1 || m.anim != 0 ||
            m.aox != 0 || m.aoy != 0 || m.asc != 1 || m.aop != 1) { any = true; break; }
    }
    if (!any) return;
    /* p -> a * p + (bx, by), and the opacity; worked out parents first */
    struct Map { float a = 1, bx = 0, by = 0, op = 1; int state = 0; };
    std::vector<Map> mp(n);
    std::function<void(int)> solve = [&](int s) {
        Map& M = mp[s];
        if (M.state == 2) return;
        if (M.state == 1) { M.state = 2; return; }   /* a loop in the parents */
        M.state = 1;
        Map P;
        int p = g.entities[s].parentSlot;
        if (ui_slot(p) && p != s) { solve(p); P = mp[p]; }
        float sc = 1, ox = 0, oy = 0, op = 1;
        if (s < (int)g_uiMo.size() && g_uiMo[s].id == g.entities[s].id) {
            const UiMo& m = g_uiMo[s];
            sc = m.bsc * m.asc; ox = m.box + m.aox; oy = m.boy + m.aoy; op = m.bop * m.aop;
        }
        const UiR& r = g_uiR[s];
        float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
        /* own: p -> sc * p + (cx (1 - sc) + ox); then the parent's */
        float la = sc, lbx = cx * (1.f - sc) + ox, lby = cy * (1.f - sc) + oy;
        M.a = P.a * la;
        M.bx = P.a * lbx + P.bx;
        M.by = P.a * lby + P.by;
        M.op = P.op * op;
        M.state = 2;
    };
    for (int s = 0; s < n; ++s) if (ui_slot(s)) solve(s);
    for (int s = 0; s < n; ++s) {
        if (!ui_slot(s)) continue;
        UiR& r = g_uiR[s];
        const Map& M = mp[s];
        r.x = M.a * r.x + M.bx; r.y = M.a * r.y + M.by;
        r.w *= M.a; r.h *= M.a;
        r.sc = M.a; r.op = M.op;
        if (r.clipped) {
            /* the clip belongs to a parent: move it with the parent */
            int p = g.entities[s].parentSlot;
            const Map& Q = ui_slot(p) ? mp[p] : M;
            r.cx = Q.a * r.cx + Q.bx; r.cy = Q.a * r.cy + Q.by;
            r.cw *= Q.a; r.ch *= Q.a;
        }
    }
}

static void ui_behave_reset() {
    ui_widgets_reset();
    g_uiScreenFocus.clear();
    g_uiMo.clear();
    g_uiTweens.clear();
    g_uiScreens.clear();
    g_uiNav = -1;
    g_uiNavId = 0;
    g_uiNavShow = 0;
}

/* Play begins: screens shown now are open (in depth order), and whatever is
   shown and has a show animation plays it. */
static void ui_behave_begin() {
    ui_behave_reset();
    std::vector<int> open;
    for (int s = 0; s < (int)g.entities.size(); ++s)
        if (ui_slot(s) && g.entities[s].uiScreen && ui_shown(s)) open.push_back(s);
    std::stable_sort(open.begin(), open.end(), [](int a, int b) { return g.entities[a].z < g.entities[b].z; });
    for (int s : open) g_uiScreens.push_back(g.entities[s].id);
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (!ui_slot(s) || !g.entities[s].visible) continue;
        const Entity& e = g.entities[s];
        if (ui_fx_in(e) <= 0 || e.uiInMs <= 0) continue;
        UiMo* m = ui_mo(s, true);
        m->anim = 1; m->t = 0;
        ui_anim_pose(*m, ui_fx_in(e), (float)e.uiAnimDist, 1.f);
    }
}

/* A scene was loaded: in Play, start over on the new scene. */
static void ui_behave_scene_loaded() {
    if (g_uiPlay) ui_behave_begin();
    else ui_behave_reset();
}

/* ---- fading one element: draw it, then mix it with what was under it ---- */

struct UiLayer {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0, a = 255;
    bool overlay = false;
    int softMul = 255;   /* what g_ovSoftMul was before */
    std::vector<uint32_t> under;
};
static std::vector<UiLayer> g_uiLayers;

}  // namespace

#ifdef _WIN32
extern "C" void engine_r3d_overlay_layer(int x0, int y0, int w, int h, int a, const uint32_t* under);
#endif

/* Begin drawing an element at opacity a (0..255) around back-buffer rect
   (x, y, w, h); room is kept for glows and shadows. End with
   engine_ui_layer_end(). */
extern "C" void engine_ui_layer_begin(int x, int y, int w, int h, int a) {
    UiLayer L;
    L.a = std::clamp(a, 0, 255);
    const int pad = 48;
    L.x0 = x - pad; L.y0 = y - pad; L.x1 = x + w + pad; L.y1 = y + h + pad;
#ifdef _WIN32
    /* over a 3D view the overlay fades just the pixels this element changes */
    if (g_glFrame) L.overlay = true;
    L.softMul = g_ovSoftMul;
    g_ovSoftMul = g_ovSoftMul * L.a / 255;
    if (!g.backBits) { g_uiLayers.push_back(std::move(L)); return; }
    L.x0 = std::max(0, L.x0); L.y0 = std::max(0, L.y0);
    L.x1 = std::min(g.backW, L.x1); L.y1 = std::min(g.backH, L.y1);
    if (L.x1 > L.x0 && L.y1 > L.y0) {
        gdip_flush();
        GdiFlush();
        int rw = L.x1 - L.x0;
        L.under.resize((size_t)rw * (L.y1 - L.y0));
        for (int yy = L.y0; yy < L.y1; ++yy)
            std::memcpy(&L.under[(size_t)(yy - L.y0) * rw], g.backBits + (size_t)yy * g.backW + L.x0, rw * sizeof(uint32_t));
    }
#else
    if (g.backDC) cairo_push_group((cairo_t*)g.backDC);
    L.overlay = g.backDC != nullptr;
#endif
    g_uiLayers.push_back(std::move(L));
}

extern "C" void engine_ui_layer_end() {
    if (g_uiLayers.empty()) return;
    UiLayer L = std::move(g_uiLayers.back());
    g_uiLayers.pop_back();
#ifdef _WIN32
    g_ovSoftMul = L.softMul;
    if (!g.backBits || L.under.empty() || L.a >= 255) return;
    gdip_flush();
    GdiFlush();
    if (L.overlay) {
        engine_r3d_overlay_layer(L.x0, L.y0, L.x1 - L.x0, L.y1 - L.y0, L.a, L.under.data());
        return;
    }
    const uint32_t a = (uint32_t)L.a, ia = 255u - a;
    int rw = L.x1 - L.x0;
    for (int yy = L.y0; yy < L.y1; ++yy) {
        uint32_t* row = g.backBits + (size_t)yy * g.backW + L.x0;
        const uint32_t* und = &L.under[(size_t)(yy - L.y0) * rw];
        for (int xx = 0; xx < rw; ++xx) {
            uint32_t n = row[xx], o = und[xx];
            if (n == o) continue;
            uint32_t rb = ((n & 0xFF00FFu) * a + (o & 0xFF00FFu) * ia) >> 8 & 0xFF00FFu;
            uint32_t gg = ((n & 0x00FF00u) * a + (o & 0x00FF00u) * ia) >> 8 & 0x00FF00u;
            row[xx] = rb | gg;
        }
    }
#else
    if (L.overlay && g.backDC) {
        cairo_t* cr = (cairo_t*)g.backDC;
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, L.a / 255.0);
    }
#endif
}

/* Play starts (1) or stops (0): animations, tweens, screens and focus. */
extern "C" void engine_ui_play(int on) {
    g_uiPlay = on != 0;
    if (g_uiPlay) ui_behave_begin();
    else ui_behave_reset();
}
extern "C" int engine_ui_playing() { return g_uiPlay ? 1 : 0; }
/* Run animations and tweens for dt seconds. */
extern "C" void engine_ui_behave_tick(float dt) { ui_behave_tick(dt); }

extern "C" int engine_entity_ui_behave(int s, int which) {
    int* f = ui_behave_field(s, which, nullptr, nullptr);
    return f ? *f : 0;
}
extern "C" void engine_entity_set_ui_behave(int s, int which, int v) {
    int lo = 0, hi = 0;
    int* f = ui_behave_field(s, which, &lo, &hi);
    if (f) *f = std::clamp(v, lo, hi);
}
extern "C" const char* engine_entity_ui_behave_text(int s, int which) {
    static std::string out;
    std::string* f = ui_behave_text(s, which);
    out = f ? *f : std::string();
    return out.c_str();
}
extern "C" void engine_entity_set_ui_behave_text(int s, int which, const char* v) {
    std::string* f = ui_behave_text(s, which);
    if (!f) return;
    std::string t = v ? v : "";
    for (char& c : t) if (c == '|' || c == '\n' || c == '\r') c = '_';
    *f = t;
}

/* The editor's Preview: play the show (hide 0) or hide (1) animation once,
   without changing whether it is shown. */
extern "C" void engine_ui_preview(int s, int hide) {
    if (!active_slot(s)) return;
    const Entity& e = g.entities[s];
    int fx = hide ? ui_fx_out(e) : ui_fx_in(e);
    if (fx <= 0) return;
    UiMo* m = ui_mo(s, true);
    m->anim = hide ? 2 : 1;
    m->t = 0;
    m->preview = true;
    ui_anim_pose(*m, fx, (float)e.uiAnimDist, hide ? 0.f : 1.f);
}

/* Show / hide with the element's animation (instant outside Play). */
extern "C" void engine_ui_show(int s, int on) { ui_show_slot(s, on != 0); }
/* 1 while showing or hiding. */
extern "C" int engine_ui_animating(int s) {
    UiMo* m = ui_mo(s, false);
    return m && m->anim != 0 ? 1 : 0;
}
extern "C" void engine_ui_tween(int s, const char* prop, float to, float secs, const char* ease) {
    ui_tween_start(s, ui_tween_prop(prop), to, secs, ui_ease_by_name(ease));
}
/* Stop the tweens on an element (prop "" = all), leaving it where it is. */
extern "C" void engine_ui_tween_stop(int s, const char* prop) {
    int p = (prop && *prop) ? ui_tween_prop(prop) : -1;
    for (size_t i = 0; i < g_uiTweens.size();) {
        if (g_uiTweens[i].slot == s && (p < 0 || g_uiTweens[i].prop == p)) g_uiTweens.erase(g_uiTweens.begin() + i);
        else ++i;
    }
}
extern "C" int engine_ui_tweening(int s) {
    for (const UiTween& t : g_uiTweens) if (t.slot == s) return 1;
    return 0;
}

extern "C" int engine_ui_open_screen(int s) {
    if (!active_slot(s)) return 0;
    ui_screen_open(s);
    return 1;
}
extern "C" int engine_ui_open_screen_named(const char* name) {
    int s = ui_slot_by_name(name ? name : "");
    if (s < 0) return 0;
    ui_screen_open(s);
    return 1;
}
extern "C" int engine_ui_screen_back() { return ui_screen_back(); }
/* The screen on top (slot), -1 when none is open. */
extern "C" int engine_ui_screen_top() { return ui_screen_top(); }
/* How many screens are open (the back stack). */
extern "C" int engine_ui_screen_depth() { ui_screens_prune(); return (int)g_uiScreens.size(); }
/* Show or hide the element with this name (on: 1 show, 0 hide, -1 flip). */
extern "C" int engine_ui_show_named(const char* name, int on) {
    int s = ui_slot_by_name(name ? name : "");
    if (s < 0) return 0;
    bool vis = g.entities[s].visible && !ui_leaving(s);
    ui_show_slot(s, on < 0 ? !vis : on != 0);
    return 1;
}

/* Focus. */
extern "C" int engine_ui_nav_focus() { ui_nav_drop_hidden(); return g_uiNav; }
extern "C" void engine_ui_nav_set(int s) { ui_nav_set(s); }
extern "C" int engine_ui_nav_shown() { return g_uiNavShow; }
extern "C" void engine_ui_nav_set_shown(int on) { g_uiNavShow = on ? 1 : 0; }
/* The element focus moves to (dir 0 up, 1 down, 2 left, 3 right; 4 next,
   5 previous in tab order), or the first one when nothing is focused. */
extern "C" int engine_ui_nav_move(int dir) {
    if (g_uiR.size() != g.entities.size()) ui_layout_all();
    int scope = ui_nav_scope();
    ui_nav_drop_hidden();
    int to;
    if (g_uiNav < 0) to = ui_nav_first(scope);
    else if (dir >= 4) to = ui_nav_step(g_uiNav, dir == 4 ? 1 : -1, scope);
    else to = ui_nav_pick(g_uiNav, dir, scope);
    ui_nav_set(to);
    return g_uiNav;
}
/* Where focus would start now (-1 nothing to focus). */
extern "C" int engine_ui_nav_first() {
    if (g_uiR.size() != g.entities.size()) ui_layout_all();
    return ui_nav_first(ui_nav_scope());
}
/* The screen focus stays inside (-1 = the whole UI). */
extern "C" int engine_ui_nav_scope() { return ui_nav_scope(); }
