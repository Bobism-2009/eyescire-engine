// =============================================================================
// Game UI looks: named themes, per-element style overrides, gradient fills,
// box glow, nine-slice pictures, custom fonts and text outline / shadow / glow.
//
// Themes live in ui_themes.cfg beside project.eye (shipped with exports). An
// element uses the theme named in uiTheme, or its parent's ("" = inherit,
// "-" = none). A theme gives colors per kind of element (panel, button,
// accent for bars / sliders / checks / toggles / fields, track behind them,
// text), corners, border, font and effects. A value set on the element itself
// wins (-1 = not set; uiOwnFill = the element's own fill color wins).
//
// Scene fields 227..243.
// =============================================================================

namespace {

struct UiTheme {
    std::string name;
    /* 0 panel, 1 button, 2 accent, 3 track, 4 text, 5 radius, 6 border,
       7 border color, 8 gradient dir, 9 gradient shade, 10 text outline,
       11 outline color, 12 text effect (0 none, 1 shadow, 2 glow),
       13 effect color, 14 effect size, 15 box glow, 16 glow color */
    /* default = the Dark preset: the editor's own grays and blue */
    int v[17] = { 0x242424, 0x383838, 0x0070E0, 0x0F0F0F, 0xE1E1E1, 4, 1, 0x464646,
                  0, -10, 0, 0x000000, 0, 0x000000, 4, 0, 0x0070E0 };
    std::string font;
};
static const int kUiThemeFields = 17;
static const int kUiThemeLo[kUiThemeFields] = { 0, 0, 0, 0, 0, -1, -1, -1, 0, -100, 0, 0, 0, 0, 0, 0, 0 };
static const int kUiThemeHi[kUiThemeFields] = { 0xFFFFFF, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF, 200, 20, 0xFFFFFF,
                                                3, 100, 20, 0xFFFFFF, 2, 0xFFFFFF, 40, 60, 0xFFFFFF };
static std::vector<UiTheme> g_uiThemes;
static const int kUiThemeMax = 64;

static int ui_clamp_rgb(int c) { return c < 0 ? -1 : (c > 0xFFFFFF ? 0xFFFFFF : c); }

static std::string ui_theme_clean(std::string s) {
    for (char& c : s) if (c == '|' || c == '\n' || c == '\r') c = '_';
    return s;
}

static std::string ui_themes_text() {
    std::ostringstream f;
    f << "EYESCIRE_UI_THEMES 1\n";
    for (const UiTheme& t : g_uiThemes) {
        f << "theme " << ui_theme_clean(t.name);
        for (int i = 0; i < kUiThemeFields; ++i) f << "|" << t.v[i];
        f << "|" << ui_theme_clean(t.font) << "\n";
    }
    return f.str();
}

static void ui_theme_save() {
    if (!g.projLoaded) return;
    write_file_safe(proj_join(g.projRoot, "ui_themes.cfg"), ui_themes_text(), false);
}

static void ui_themes_reset() { g_uiThemes.clear(); }

static void ui_themes_parse(const std::string& text) {
    ui_themes_reset();
    std::istringstream f(text);
    std::string line;
    bool header = false;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("EYESCIRE_UI_THEMES", 0) == 0) { header = true; continue; }
        if (!header || line.rfind("theme ", 0) != 0 || (int)g_uiThemes.size() >= kUiThemeMax) continue;
        std::vector<std::string> p;
        std::string cur;
        for (char c : line.substr(6)) {
            if (c == '|') { p.push_back(cur); cur.clear(); } else cur += c;
        }
        p.push_back(cur);
        if (p.empty() || p[0].empty()) continue;
        UiTheme t;
        t.name = p[0];
        for (int i = 0; i < kUiThemeFields && i + 1 < (int)p.size(); ++i) {
            try { t.v[i] = std::clamp(std::stoi(p[i + 1]), kUiThemeLo[i], kUiThemeHi[i]); } catch (...) {}
        }
        if ((int)p.size() > kUiThemeFields + 1) t.font = p[kUiThemeFields + 1];
        g_uiThemes.push_back(std::move(t));
    }
}

static void ui_themes_load() {
    ui_themes_reset();
    if (!g.projLoaded) return;
    auto bytes = content_read_bytes(proj_join(g.projRoot, "ui_themes.cfg"));
    if (!bytes.empty()) ui_themes_parse(std::string(bytes.begin(), bytes.end()));
}

static int ui_theme_find(const std::string& name) {
    for (int i = 0; i < (int)g_uiThemes.size(); ++i)
        if (g_uiThemes[i].name == name) return i;
    return -1;
}

/* The theme an element draws with: its own, else the nearest parent's. */
static int ui_theme_of(int s) {
    int guard = 0;
    while (active_slot(s) && guard++ < 64) {
        const std::string& n = g.entities[s].uiTheme;
        if (n == "-") return -1;
        if (!n.empty()) return ui_theme_find(n);
        s = g.entities[s].parentSlot;
    }
    return -1;
}

/* 0 own color, 1 panel, 2 button, 3 accent, 4 text (labels color their words). */
static int ui_style_role(const Entity& e) {
    const std::string& k = e.kind;
    auto is = [&](const char* n) { return k == n || k == std::string("ui_") + n; };
    if (k == "label" || k == "ui_label") return 4;
    if (is("panel")) return 1;
    if (is("button")) return 2;
    /* these draw on the track color; their own color is the accent */
    if (is("dropdown") || is("tabs") || is("slot") || is("radial")) return 3;
    if (is("bar") || is("slider") || is("checkbox") || is("toggle") || is("field")) return 3;
    return 0;
}

static void ui_unpack(int c, int& r, int& g_, int& b) { r = (c >> 16) & 255; g_ = (c >> 8) & 255; b = c & 255; }
static int ui_pack(int r, int g_, int b) {
    auto cl = [](int v) { return v < 0 ? 0 : v > 255 ? 255 : v; };
    return (cl(r) << 16) | (cl(g_) << 8) | cl(b);
}

/* The element's base fill (before hover / press). */
static void ui_style_base_rgb(int s, int& r, int& g_, int& b) {
    const Entity& e = g.entities[s];
    r = e.r; g_ = e.g; b = e.b;
    if (e.uiOwnFill) return;
    int role = ui_style_role(e);
    if (role == 0) return;
    int t = ui_theme_of(s);
    if (t < 0) return;
    const UiTheme& th = g_uiThemes[t];
    int c = role == 1 ? th.v[0] : role == 2 ? th.v[1] : role == 3 ? th.v[2] : th.v[4];
    ui_unpack(c, r, g_, b);
}

static int ui_style_pick(int own, int t, int field) {
    if (own >= 0) return own;
    if (t >= 0) return g_uiThemes[t].v[field];
    return -1;
}

/* which: 0 fill rgb, 1 text rgb (-1 = the widget's default), 2 radius,
   3 border, 4 border rgb (-1 auto), 5 track rgb (-1 default), 6 gradient
   dir, 7 gradient second rgb, 8 text outline, 9 outline rgb, 10 text effect,
   11 effect rgb, 12 effect size, 13 box glow, 14 glow rgb, 15 theme index. */
static int ui_style_value(int s, int which) {
    if (!active_slot(s)) return -1;
    const Entity& e = g.entities[s];
    int t = ui_theme_of(s);
    switch (which) {
    case 0: { int r, gg, b; ui_style_base_rgb(s, r, gg, b); return ui_pack(r, gg, b); }
    case 1: return ui_style_pick(e.uiText, t, 4);
    case 2: return ui_style_pick(e.uiRadius, t, 5);
    case 3: return ui_style_pick(e.uiBorder, t, 6);
    case 4: return t >= 0 ? g_uiThemes[t].v[7] : -1;
    case 5: return t >= 0 ? g_uiThemes[t].v[3] : -1;
    case 6: { int d = ui_style_pick(e.uiGradDir, t, 8); return d < 0 ? 0 : d; }
    case 7: {
        if (e.uiGrad2 >= 0) return e.uiGrad2;
        int r, gg, b;
        ui_style_base_rgb(s, r, gg, b);
        int shade = (e.uiGradDir < 0 && t >= 0) ? g_uiThemes[t].v[9] : -14;
        if (shade == 0) shade = -14;
        /* darker: a share of the color; lighter: a share of the way to white */
        auto sh = [&](int c) { return shade < 0 ? c + c * shade / 100 : c + (255 - c) * shade / 100; };
        return ui_pack(sh(r), sh(gg), sh(b));
    }
    case 8: { int v = ui_style_pick(e.uiTxtOutline, t, 10); return v < 0 ? 0 : v; }
    case 9: { int v = ui_style_pick(e.uiTxtOutlineC, t, 11); return v < 0 ? 0 : v; }
    case 10: { int v = ui_style_pick(e.uiTxtFx, t, 12); return v < 0 ? 0 : v; }
    case 11: { int v = ui_style_pick(e.uiTxtFxC, t, 13); return v < 0 ? 0 : v; }
    case 12: { int v = ui_style_pick(e.uiTxtFxSize, t, 14); return v < 0 ? 6 : v; }
    case 13: { int v = ui_style_pick(e.uiGlow, t, 15); return v < 0 ? 0 : v; }
    case 14: {
        int v = ui_style_pick(e.uiGlowC, t, 16);
        if (v >= 0) return v;
        int r, gg, b; ui_style_base_rgb(s, r, gg, b); return ui_pack(r, gg, b);
    }
    case 15: return t;
    default: return -1;
    }
}

/* The font file an element's words use ("" = the built-in face). */
static std::string ui_style_font(int s) {
    if (!active_slot(s)) return {};
    const Entity& e = g.entities[s];
    if (!e.uiFont.empty()) return e.uiFont == "-" ? std::string() : e.uiFont;
    if ((e.kind == "label" || e.kind == "ui_label") && path_is_font_file(e.sprite)) return e.sprite;
    int t = ui_theme_of(s);
    if (t >= 0) return g_uiThemes[t].font;
    return {};
}

static int* ui_style_field(int s, int which, int* lo, int* hi) {
    if (!active_slot(s)) return nullptr;
    Entity& e = g.entities[s];
    struct F { int Entity::*m; int lo, hi; };
    static const F f[] = {
        { &Entity::uiNine, 0, 1 },        { &Entity::uiNineL, 0, 4096 },   { &Entity::uiNineR, 0, 4096 },
        { &Entity::uiNineT, 0, 4096 },    { &Entity::uiNineB, 0, 4096 },   { &Entity::uiGradDir, -1, 3 },
        { &Entity::uiGrad2, -1, 0xFFFFFF }, { &Entity::uiTxtOutline, -1, 20 }, { &Entity::uiTxtOutlineC, -1, 0xFFFFFF },
        { &Entity::uiTxtFx, -1, 2 },      { &Entity::uiTxtFxC, -1, 0xFFFFFF }, { &Entity::uiTxtFxSize, -1, 40 },
        { &Entity::uiGlow, -1, 60 },      { &Entity::uiGlowC, -1, 0xFFFFFF }, { &Entity::uiOwnFill, 0, 1 },
    };
    if (which < 0 || which >= (int)(sizeof(f) / sizeof(f[0]))) return nullptr;
    if (lo) *lo = f[which].lo;
    if (hi) *hi = f[which].hi;
    return &(e.*(f[which].m));
}

/* Starting looks for a new theme. */
static UiTheme ui_theme_preset(int preset) {
    UiTheme t;
    switch (preset) {
    case 1: /* Light: white cards, thin gray borders, blue accent */
        t.v[0] = 0xF3F3F3; t.v[1] = 0xFFFFFF; t.v[2] = 0x0070E0; t.v[3] = 0xDEDEDE; t.v[4] = 0x1E1E1E;
        t.v[5] = 4; t.v[6] = 1; t.v[7] = 0xC8C8C8; t.v[16] = 0x0070E0;
        break;
    case 2: /* Fantasy: dark leather, muted gold, a soft text shadow */
        t.v[0] = 0x231D18; t.v[1] = 0x3A2F26; t.v[2] = 0xC9A45C; t.v[3] = 0x16120F; t.v[4] = 0xEDE2CC;
        t.v[5] = 3; t.v[6] = 1; t.v[7] = 0x6E5A40; t.v[8] = 1; t.v[9] = -12;
        t.v[12] = 1; t.v[13] = 0x000000; t.v[14] = 3; t.v[16] = 0xC9A45C;
        break;
    case 3: /* Sci-fi: deep navy, square corners, thin teal lines */
        t.v[0] = 0x0D141B; t.v[1] = 0x142230; t.v[2] = 0x46C8E8; t.v[3] = 0x0A1016; t.v[4] = 0xD4ECF3;
        t.v[5] = 2; t.v[6] = 1; t.v[7] = 0x2B5568; t.v[8] = 1; t.v[16] = 0x46C8E8;
        break;
    default: break; /* Dark: the built-in look */
    }
    return t;
}

} // namespace

/* project open / close (declared beside splash_load) */
static void ui_theme_load() { ui_themes_load(); }
static void ui_theme_reset() { ui_themes_reset(); }

/* Undo (scene_settings_text / _apply): the themes as text, and back. */
static std::string ui_theme_text() { return ui_themes_text(); }
static void ui_theme_apply_text(const std::string& text) {
    if (text == ui_themes_text()) return;
    std::vector<std::string> before;
    for (const UiTheme& t : g_uiThemes) before.push_back(t.name);
    ui_themes_parse(text);
    std::vector<std::string> gone, added;
    for (const std::string& n : before) if (ui_theme_find(n) < 0) gone.push_back(n);
    for (const UiTheme& t : g_uiThemes)
        if (std::find(before.begin(), before.end(), t.name) == before.end()) added.push_back(t.name);
    /* undoing or redoing a rename: elements follow the name, as rename did */
    if (gone.size() == 1 && added.size() == 1)
        for (Entity& e : g.entities)
            if (e.active && e.uiTheme == gone[0]) e.uiTheme = added[0];
    ui_theme_save();
}

/* ---- themes ------------------------------------------------------------- */
extern "C" int engine_ui_theme_count() { return (int)g_uiThemes.size(); }
extern "C" const char* engine_ui_theme_name(int i) {
    static std::string s;
    s = (i >= 0 && i < (int)g_uiThemes.size()) ? g_uiThemes[i].name : std::string();
    return s.c_str();
}
extern "C" int engine_ui_theme_find(const char* name) { return name ? ui_theme_find(name) : -1; }
/* Adds a theme from a preset (0 dark, 1 light, 2 fantasy, 3 sci-fi), or a
   copy of theme copy_of when that is >= 0. Returns its index. */
extern "C" int engine_ui_theme_add(const char* name, int preset, int copy_of) {
    if (!name || !*name || (int)g_uiThemes.size() >= kUiThemeMax) return -1;
    std::string base = ui_theme_clean(name);
    if (base == "-") base = "Theme";
    std::string n = base;
    for (int k = 2; ui_theme_find(n) >= 0; ++k) n = base + " " + std::to_string(k);
    UiTheme t = (copy_of >= 0 && copy_of < (int)g_uiThemes.size()) ? g_uiThemes[copy_of] : ui_theme_preset(preset);
    t.name = n;
    g_uiThemes.push_back(std::move(t));
    ui_theme_save();
    return (int)g_uiThemes.size() - 1;
}
/* Renames a theme and every element that used the old name. */
extern "C" int engine_ui_theme_rename(int i, const char* name) {
    if (i < 0 || i >= (int)g_uiThemes.size() || !name || !*name) return 0;
    std::string n = ui_theme_clean(name);
    if (n == "-" || (ui_theme_find(n) >= 0 && ui_theme_find(n) != i)) return 0;
    std::string old = g_uiThemes[i].name;
    g_uiThemes[i].name = n;
    for (Entity& e : g.entities) if (e.active && e.uiTheme == old) e.uiTheme = n;
    ui_theme_save();
    return 1;
}
extern "C" void engine_ui_theme_remove(int i) {
    if (i < 0 || i >= (int)g_uiThemes.size()) return;
    g_uiThemes.erase(g_uiThemes.begin() + i);
    ui_theme_save();
}
extern "C" int engine_ui_theme_get(int i, int field) {
    if (i < 0 || i >= (int)g_uiThemes.size() || field < 0 || field >= kUiThemeFields) return 0;
    return g_uiThemes[i].v[field];
}
extern "C" void engine_ui_theme_set(int i, int field, int v) {
    if (i < 0 || i >= (int)g_uiThemes.size() || field < 0 || field >= kUiThemeFields) return;
    v = std::clamp(v, kUiThemeLo[field], kUiThemeHi[field]);
    if (g_uiThemes[i].v[field] == v) return;
    g_uiThemes[i].v[field] = v;
    ui_theme_save();
}
extern "C" const char* engine_ui_theme_font(int i) {
    static std::string s;
    s = (i >= 0 && i < (int)g_uiThemes.size()) ? g_uiThemes[i].font : std::string();
    return s.c_str();
}
extern "C" void engine_ui_theme_set_font(int i, const char* path) {
    if (i < 0 || i >= (int)g_uiThemes.size()) return;
    g_uiThemes[i].font = ui_theme_clean(path ? path : "");
    ui_theme_save();
}

/* ---- per element -------------------------------------------------------- */
/* which: 0 nine-slice on, 1..4 slice left / right / top / bottom (picture
   px), 5 gradient dir (-1 theme, 0 none, 1 down, 2 across, 3 diagonal),
   6 gradient 2nd color (-1 auto), 7 text outline px, 8 outline color,
   9 text effect (-1 theme, 0 none, 1 shadow, 2 glow), 10 effect color,
   11 effect size, 12 box glow px, 13 glow color, 14 own fill color. */
extern "C" int engine_entity_ui_style(int s, int which) {
    int* f = ui_style_field(s, which, nullptr, nullptr);
    return f ? *f : 0;
}
extern "C" void engine_entity_set_ui_style(int s, int which, int v) {
    int lo = 0, hi = 0;
    int* f = ui_style_field(s, which, &lo, &hi);
    if (f) *f = std::clamp(v, lo, hi);
}
extern "C" const char* engine_entity_ui_theme(int s) {
    static std::string r;
    r = active_slot(s) ? g.entities[s].uiTheme : std::string();
    return r.c_str();
}
extern "C" void engine_entity_set_ui_theme(int s, const char* name) {
    if (active_slot(s)) g.entities[s].uiTheme = ui_theme_clean(name ? name : "");
}
extern "C" const char* engine_entity_ui_font(int s) {
    static std::string r;
    r = active_slot(s) ? g.entities[s].uiFont : std::string();
    return r.c_str();
}
extern "C" void engine_entity_set_ui_font(int s, const char* path) {
    if (active_slot(s)) g.entities[s].uiFont = ui_theme_clean(path ? path : "");
}
/* Resolved looks (theme + element), see ui_style_value. */
extern "C" int engine_ui_style(int s, int which) { return ui_style_value(s, which); }
extern "C" const char* engine_ui_style_font(int s) {
    static std::string r;
    r = ui_style_font(s);
    return r.c_str();
}
/* While set, eng_set_font uses this font file instead of the face asked for. */
extern "C" void engine_ui_font_use(const char* path) {
    g_uiFontOverride = path ? path : "";
}
/* Picture size of the element's sprite (0 when it has none): 0 w, 1 h. */
extern "C" int engine_entity_sprite_size(int s, int which) {
    if (!active_slot(s)) return 0;
    Entity& e = g.entities[s];
    if (e.sprite.empty()) return 0;
    int id = e.spriteId ? e.spriteId : engine_image_load_cached(asset_resolve(e.sprite).c_str());
    return which == 0 ? engine_image_w(id) : engine_image_h(id);
}

/* The element's picture drawn plainly into a rect (the nine-slice editor). */
extern "C" int engine_entity_blit_sprite_plain(int s, int x, int y, int w, int h) {
    if (!active_slot(s) || w <= 0 || h <= 0) return 0;
    Entity& e = g.entities[s];
    if (e.sprite.empty()) return 0;
    int id = e.spriteId ? e.spriteId : engine_image_load_cached(asset_resolve(e.sprite).c_str());
    if (engine_image_w(id) <= 0) return 0;
    engine_image_blit_scaled(id, x, y, w, h);
    return 1;
}
/* Font files in the project's assets (.ttf / .otf), as project paths. i = 0
   reads the folder again; then 1, 2, ... until "" . */
extern "C" const char* engine_ui_font_file(int i) {
    static std::vector<std::string> list;
    static std::string out;
    if (i == 0) {
        list.clear();
        if (g.projLoaded) {
            std::error_code ec;
            fs::path root = fs::path(g.projRoot) / "assets";
            for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (!it->is_regular_file(ec)) continue;
                std::string rel = "assets/" + fs::relative(it->path(), root, ec).generic_string();
                if (path_is_font_file(rel)) list.push_back(rel);
                if (list.size() > 200) break;
            }
            std::sort(list.begin(), list.end());
        }
    }
    out = (i >= 0 && i < (int)list.size()) ? list[i] : std::string();
    return out.c_str();
}

/* ---- shared by both systems ----------------------------------------------- */

/* Premultiplied pixels laid over part of a 3D view's HUD, x0..x1, y0..y1 of
   the back buffer: over pixels already drawn normally, over the see-through
   key into g_ovSoft (render3d.inl), so they keep their soft alpha there. */
static void ov_soft_rows(const uint8_t* srcPx, ptrdiff_t srcStride, uint32_t* dstPx, int dstW, int x0, int y0, int x1, int y1) {
    const int vx0 = r3d::C.sx, vy0 = r3d::C.sy, vx1 = vx0 + r3d::T.w, vy1 = vy0 + r3d::T.h;
    const int rw = x1 - x0, rh = y1 - y0;
    if (g_ovSoftW != g.width || g_ovSoftH != g.height) {
        g_ovSoftW = g.width; g_ovSoftH = g.height;
        g_ovSoft.assign((size_t)g_ovSoftW * g_ovSoftH, 0u);
        g_ovSoftBox = RECT{ 0, 0, 0, 0 };
    }
    uint32_t key = ((uint32_t)g_frameClearR << 16) | ((uint32_t)g_frameClearG << 8) | (uint32_t)g_frameClearB;
    bool soft = false;
    for (int yy = 0; yy < rh; ++yy) {
        const uint32_t* src = (const uint32_t*)(srcPx + yy * srcStride);
        uint32_t* dst = dstPx + (size_t)yy * dstW;
        int by = y0 + yy;
        bool rowIn = by >= vy0 && by < vy1;
        for (int xx = 0; xx < rw; ++xx) {
            uint32_t sp = src[xx], sa = sp >> 24;
            if (!sa) continue;
            int bx = x0 + xx;
            uint32_t d = dst[xx] & 0x00FFFFFFu, ia = 255 - sa;
            auto over = [&](uint32_t base) {
                uint32_t r = ((sp >> 16) & 255) + ((base >> 16) & 255) * ia / 255;
                uint32_t gg = ((sp >> 8) & 255) + ((base >> 8) & 255) * ia / 255;
                uint32_t b = (sp & 255) + (base & 255) * ia / 255;
                return (std::min(r, 255u) << 16) | (std::min(gg, 255u) << 8) | std::min(b, 255u);
            };
            if (rowIn && bx >= vx0 && bx < vx1 && d == key) {
                if (g_ovSoftMul < 255) {
                    const uint32_t m = (uint32_t)g_ovSoftMul;
                    sp = (sa * m / 255) << 24 | (((sp >> 16) & 255) * m / 255) << 16 |
                         (((sp >> 8) & 255) * m / 255) << 8 | (sp & 255) * m / 255;
                    sa = sp >> 24;
                    ia = 255 - sa;
                }
                uint32_t& q = g_ovSoft[(size_t)by * g_ovSoftW + bx];
                uint32_t qa = q >> 24;
                q = ((sa + qa * ia / 255) << 24) | over(q);
                soft = true;
            } else if (ov_stack(bx, by, d, std::min(255u, ((sp >> 16) & 255) * 255 / sa),
                                std::min(255u, ((sp >> 8) & 255) * 255 / sa), std::min(255u, (sp & 255) * 255 / sa), sa)) {
                dst[xx] = d;
            } else {
                uint32_t v = over(d);
                if (v == key) v ^= 1u;  /* must not turn see-through */
                dst[xx] = v;
            }
        }
    }
    if (soft) {
        RECT& b = g_ovSoftBox;
        if (b.right <= b.left) b = RECT{ x0, y0, x1, y1 };
        else { b.left = std::min<LONG>(b.left, x0); b.top = std::min<LONG>(b.top, y0);
               b.right = std::max<LONG>(b.right, x1); b.bottom = std::max<LONG>(b.bottom, y1); }
    }
}

namespace {
struct TextFx { int on = 0, outline = 0, oc = 0, mode = 0, fc = 0, size = 0, alpha = 255; };
static TextFx g_tfx;
static bool g_tfxBusy = false;

/* Box blur in place (one axis), radius r. */
static void tfx_blur_axis(std::vector<float>& a, int w, int h, int r, bool horiz) {
    if (r < 1) return;
    std::vector<float> line(horiz ? w : h), out(horiz ? w : h);
    int n = horiz ? w : h, m = horiz ? h : w;
    float inv = 1.f / (2 * r + 1);
    for (int k = 0; k < m; ++k) {
        for (int i = 0; i < n; ++i) line[i] = horiz ? a[k * w + i] : a[i * w + k];
        float acc = 0;
        for (int i = -r; i <= r; ++i) acc += line[std::clamp(i, 0, n - 1)];
        for (int i = 0; i < n; ++i) {
            out[i] = acc * inv;
            acc += line[std::min(i + r + 1, n - 1)] - line[std::max(i - r, 0)];
        }
        for (int i = 0; i < n; ++i) (horiz ? a[k * w + i] : a[i * w + k]) = out[i];
    }
}

/* The effects under the words, premultiplied, from the words' coverage. */
static void tfx_pixels(int rw, int rh, const std::vector<float>& A, PixImage& out) {
    std::vector<float> O;
    const std::vector<float>* base = &A;
    if (g_tfx.outline > 0) {
        float t = (float)g_tfx.outline;
        int ti = g_tfx.outline + 1;
        struct Off { int dx, dy; float w; };
        std::vector<Off> offs;
        for (int dy = -ti; dy <= ti; ++dy)
            for (int dx = -ti; dx <= ti; ++dx) {
                float d = sqrtf((float)(dx * dx + dy * dy));
                float wgt = std::clamp(t + 0.5f - d, 0.f, 1.f);
                if (wgt > 0) offs.push_back({ dx, dy, wgt });
            }
        O.assign(A.size(), 0.f);
        for (int y = 0; y < rh; ++y)
            for (int x = 0; x < rw; ++x) {
                float v = A[y * rw + x];
                if (v <= 0) continue;
                for (const Off& o : offs) {
                    int X = x + o.dx, Y = y + o.dy;
                    if (X < 0 || Y < 0 || X >= rw || Y >= rh) continue;
                    float& d = O[Y * rw + X];
                    float c = v * o.w;
                    if (c > d) d = c;
                }
            }
        base = &O;
    }
    std::vector<float> S;
    int sdx = 0, sdy = 0;
    float gain = 1.f;
    if (g_tfx.mode > 0) {
        S = *base;
        int r = g_tfx.mode == 2 ? std::max(1, g_tfx.size) : std::max(1, g_tfx.size / 2);
        int r3 = std::max(1, r * 2 / 3);
        for (int pass = 0; pass < 3; ++pass) {
            tfx_blur_axis(S, rw, rh, r3, true);
            tfx_blur_axis(S, rw, rh, r3, false);
        }
        if (g_tfx.mode == 1) { sdx = sdy = std::max(1, g_tfx.size / 3); gain = 0.6f; }
        else gain = 0.95f;
    }
    out.w = rw;
    out.h = rh;
    out.px.resize((size_t)rw * rh);
    int orr, og, ob, fr, fg, fb;
    ui_unpack(g_tfx.oc, orr, og, ob);
    ui_unpack(g_tfx.fc, fr, fg, fb);
    float alpha = std::clamp(g_tfx.alpha, 0, 255) / 255.f;
    for (int y = 0; y < rh; ++y) {
        uint32_t* row = &out.px[(size_t)y * rw];
        for (int x = 0; x < rw; ++x) {
            float pr = 0, pg = 0, pb = 0, pa = 0;
            if (!S.empty()) {
                int X = x - sdx, Y = y - sdy;
                float s = (X >= 0 && Y >= 0 && X < rw && Y < rh) ? S[Y * rw + X] * gain : 0.f;
                s = std::min(1.f, s) * alpha;
                pr = fr * s; pg = fg * s; pb = fb * s; pa = s;
            }
            if (!O.empty()) {
                float o = O[y * rw + x] * alpha;
                pr = orr * o + pr * (1 - o); pg = og * o + pg * (1 - o); pb = ob * o + pb * (1 - o);
                pa = o + pa * (1 - o);
            }
            row[x] = ((uint32_t)(pa * 255.f + 0.5f) << 24) | ((uint32_t)(pr + 0.5f) << 16) |
                     ((uint32_t)(pg + 0.5f) << 8) | (uint32_t)(pb + 0.5f);
        }
    }
}
} // namespace

#ifdef _WIN32
/* ---- drawing (GDI+) ----------------------------------------------------- */
/* image_gfx leaves the shared context on half-pixel offsets; a 1 px outline
   drawn next would then smear over two pixels. Put it back. */
static void ui_gfx_restore(Gdiplus::Graphics* gfx) {
    gfx->SetPixelOffsetMode(Gdiplus::PixelOffsetModeDefault);
    gfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
}
extern "C" void engine_fill_round_grad(int x, int y, int w, int h, int radius,
                                       int c1, int c2, int a, int dir) {
    if (!g.backDC || w <= 0 || h <= 0) return;
    if (dir <= 0) { int r, gg, b; ui_unpack(c1, r, gg, b); engine_fill_round_a(x, y, w, h, radius, r, gg, b, a); return; }
    a = std::clamp(a, 0, 255);
    Gdiplus::Graphics* gfx = round_gfx();
    if (!gfx) return;
    Gdiplus::GraphicsPath path;
    gdip_add_round_rect(path, x, y, w, h, radius);
    int r1, g1, b1, r2, g2, b2;
    ui_unpack(c1, r1, g1, b1);
    ui_unpack(c2, r2, g2, b2);
    Gdiplus::PointF p0((Gdiplus::REAL)x, (Gdiplus::REAL)y);
    Gdiplus::PointF p1 = dir == 1 ? Gdiplus::PointF((Gdiplus::REAL)x, (Gdiplus::REAL)(y + h))
                       : dir == 2 ? Gdiplus::PointF((Gdiplus::REAL)(x + w), (Gdiplus::REAL)y)
                                  : Gdiplus::PointF((Gdiplus::REAL)(x + w), (Gdiplus::REAL)(y + h));
    /* a hair past the ends so the first and last rows are the exact colors */
    if (dir == 1) { p0.Y -= 0.5f; p1.Y += 0.5f; } else { p0.X -= 0.5f; p1.X += 0.5f; }
    Gdiplus::LinearGradientBrush brush(p0, p1,
        Gdiplus::Color((BYTE)a, (BYTE)r1, (BYTE)g1, (BYTE)b1),
        Gdiplus::Color((BYTE)a, (BYTE)r2, (BYTE)g2, (BYTE)b2));
    gfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    gfx->FillPath(&brush, &path);
    g_gdipDirty = 1;
}

/* A soft halo size px wide around a rounded rect. Built once per size and
   color into a bitmap, then blitted. */
/* Draw a premultiplied bitmap 1:1 at (x, y). Inside a 3D view (the HUD goes
   out through a keyed overlay) blend it by hand: over pixels already drawn
   normally, over the see-through key into g_ovSoft (render3d.inl), so a glow
   over the 3D picture keeps its soft alpha. False: not in a 3D view, the
   caller draws it as usual. */
static bool ov_soft_draw(Gdiplus::Bitmap* bmp, int x, int y, int w, int h) {
    if (!g_glFrame || !g.backDC || g.width <= 0 || g.height <= 0) return false;
    int vx0 = r3d::C.sx, vy0 = r3d::C.sy, vx1 = vx0 + r3d::T.w, vy1 = vy0 + r3d::T.h;
    if (x >= vx1 || y >= vy1 || x + w <= vx0 || y + h <= vy0) return false;
    RECT cb{ 0, 0, g.width, g.height };
    if (g_clipRgn) GetRgnBox(g_clipRgn, &cb);
    int x0 = std::max({ x, (int)cb.left, 0 }), y0 = std::max({ y, (int)cb.top, 0 });
    int x1 = std::min({ x + w, (int)cb.right, g.width }), y1 = std::min({ y + h, (int)cb.bottom, g.height });
    if (x1 <= x0 || y1 <= y0) return true;
    int rw = x1 - x0, rh = y1 - y0;
    /* straight in the back buffer when it can be reached, else through a copy */
    const bool direct = g.backBits && x1 <= g.backW && y1 <= g.backH;
    static HDC tdc = nullptr; static HBITMAP tbmp = nullptr; static void* tbits = nullptr;
    static int tw = 0, th = 0;
    if (!direct && (!tdc || rw > tw || rh > th)) {
        if (tbmp) DeleteObject(tbmp);
        if (!tdc) tdc = CreateCompatibleDC(nullptr);
        tw = std::max(rw, tw); th = std::max(rh, th);
        BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = tw; bi.bmiHeader.biHeight = -th;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        tbmp = CreateDIBSection(tdc, &bi, DIB_RGB_COLORS, &tbits, nullptr, 0);
        if (!tbmp) { tw = th = 0; return false; }
        SelectObject(tdc, tbmp);
    }
    Gdiplus::BitmapData bd;
    Gdiplus::Rect lr(x0 - x, y0 - y, rw, rh);
    if (bmp->LockBits(&lr, Gdiplus::ImageLockModeRead, PixelFormat32bppPARGB, &bd) != Gdiplus::Ok) return false;
    if (direct) gdip_flush();
    int saved = direct ? 0 : SaveDC(g.backDC);
    if (!direct) {
        SelectClipRgn(g.backDC, nullptr);
        BitBlt(tdc, 0, 0, rw, rh, g.backDC, x0, y0, SRCCOPY);
    }
    GdiFlush();
    ov_soft_rows((const uint8_t*)bd.Scan0, bd.Stride, direct ? g.backBits + (size_t)y0 * g.backW + x0 : (uint32_t*)tbits,
                 direct ? g.backW : tw, x0, y0, x1, y1);
    bmp->UnlockBits(&bd);
    if (!direct) {
        BitBlt(g.backDC, x0, y0, rw, rh, tdc, 0, 0, SRCCOPY);
        RestoreDC(g.backDC, saved);
    }
    return true;
}

static std::unordered_map<std::string, Gdiplus::Bitmap*> g_glowCache;
extern "C" void engine_glow_round(int x, int y, int w, int h, int radius, int size, int rgb, int a) {
    if (!g.backDC || w <= 0 || h <= 0 || size <= 0 || a <= 0) return;
    if (w > 4096 || h > 4096) return;
    char key[96];
    std::snprintf(key, sizeof(key), "%d|%d|%d|%d|%d|%d", w, h, radius, size, rgb, a);
    Gdiplus::Bitmap* bmp = nullptr;
    auto it = g_glowCache.find(key);
    if (it != g_glowCache.end()) {
        bmp = it->second;
    } else {
        int bw = w + size * 2, bh = h + size * 2;
        bmp = new Gdiplus::Bitmap(bw, bh, PixelFormat32bppPARGB);
        {
            Gdiplus::Graphics gb(bmp);
            gb.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            gb.Clear(Gdiplus::Color(0, 0, 0, 0));
            int r, gg, b;
            ui_unpack(rgb, r, gg, b);
            int steps = std::min(size, 16);
            for (int i = steps; i >= 1; --i) {
                float grow = (float)size * i / steps;
                float t = 1.f - (float)(i - 1) / steps;
                int la = (int)(a * 0.30f * t * t / steps * 3.f);
                if (la < 1) continue;
                if (la > 255) la = 255;
                Gdiplus::GraphicsPath path;
                int gi = (int)(grow + 0.5f);
                gdip_add_round_rect(path, size - gi, size - gi, w + gi * 2, h + gi * 2, radius + gi);
                Gdiplus::SolidBrush brush(Gdiplus::Color((BYTE)la, (BYTE)r, (BYTE)gg, (BYTE)b));
                gb.FillPath(&brush, &path);
            }
        }
        if (g_glowCache.size() > 256) {
            for (auto& kv : g_glowCache) delete kv.second;
            g_glowCache.clear();
        }
        g_glowCache[key] = bmp;
    }
    if (ov_soft_draw(bmp, x - size, y - size, w + size * 2, h + size * 2)) return;
    Gdiplus::Graphics* gfx = image_gfx(Gdiplus::InterpolationModeNearestNeighbor);
    if (!gfx) return;
    gfx->DrawImage(bmp, Gdiplus::Rect(x - size, y - size, w + size * 2, h + size * 2),
                   0, 0, w + size * 2, h + size * 2, Gdiplus::UnitPixel);
    ui_gfx_restore(gfx);
}

/* The element's picture cut in nine: corners keep their size (scale1000 /
   1000 screen px per picture px), edges stretch one way, the middle both. */
extern "C" int engine_entity_blit_nine(int s, int x, int y, int w, int h, int scale1000) {
    if (!active_slot(s) || w <= 0 || h <= 0 || !g.backDC) return 0;
    Entity& e = g.entities[s];
    if (e.sprite.empty()) return 0;
    int id = e.spriteId ? e.spriteId : engine_image_load_cached(asset_resolve(e.sprite).c_str());
    auto it = g.images.find(id);
    if (it == g.images.end() || !it->second.bmp) return 0;
    int iw = it->second.w, ih = it->second.h;
    if (iw < 1 || ih < 1) return 0;
    int l = std::clamp(e.uiNineL, 0, iw), r = std::clamp(e.uiNineR, 0, iw - l);
    int t = std::clamp(e.uiNineT, 0, ih), b = std::clamp(e.uiNineB, 0, ih - t);
    float sc = scale1000 / 1000.f;
    float dl = l * sc, dr = r * sc, dt = t * sc, db = b * sc;
    if (dl + dr > w) { float f = w / (dl + dr); dl *= f; dr *= f; }
    if (dt + db > h) { float f = h / (dt + db); dt *= f; db *= f; }
    int X[4] = { x, x + (int)lroundf(dl), x + w - (int)lroundf(dr), x + w };
    int Y[4] = { y, y + (int)lroundf(dt), y + h - (int)lroundf(db), y + h };
    int SX[4] = { 0, l, iw - r, iw };
    int SY[4] = { 0, t, ih - b, ih };
    Gdiplus::Graphics* gfx = image_gfx(e.pixel ? Gdiplus::InterpolationModeNearestNeighbor
                                               : Gdiplus::InterpolationModeBilinear);
    if (!gfx) return 0;
    Gdiplus::ImageAttributes attr;
    attr.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
    if (e.a < 255) {
        Gdiplus::ColorMatrix cm{};
        cm.m[0][0] = cm.m[1][1] = cm.m[2][2] = cm.m[4][4] = 1.f;
        cm.m[3][3] = std::clamp(e.a, 0, 255) / 255.f;
        attr.SetColorMatrix(&cm, Gdiplus::ColorMatrixFlagsDefault, Gdiplus::ColorAdjustTypeBitmap);
    }
    for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 3; ++i) {
            int dw = X[i + 1] - X[i], dh = Y[j + 1] - Y[j];
            int sw = SX[i + 1] - SX[i], sh = SY[j + 1] - SY[j];
            if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) continue;
            gfx->DrawImage(it->second.bmp, Gdiplus::Rect(X[i], Y[j], dw, dh),
                           SX[i], SY[j], sw, sh, Gdiplus::UnitPixel, &attr);
        }
    }
    ui_gfx_restore(gfx);
    return 1;
}

/* ---- text outline, shadow and glow --------------------------------------
   The words are drawn white into a mask the size of the back buffer, then
   grown (outline) and blurred (shadow / glow), colored, and laid under the
   words. Results are cached, so still text costs one blit a frame. */
namespace {
static HDC g_tfxDC = nullptr;
static HBITMAP g_tfxBmp = nullptr;
static HGDIOBJ g_tfxOld = nullptr;
static uint32_t* g_tfxBits = nullptr;
static int g_tfxW = 0, g_tfxH = 0;
static std::unordered_map<std::string, Gdiplus::Bitmap*> g_tfxCache;

static bool tfx_mask_ensure(int w, int h) {
    if (g_tfxDC && g_tfxW == w && g_tfxH == h) return true;
    if (g_tfxDC) {
        SelectObject(g_tfxDC, g_tfxOld);
        DeleteObject(g_tfxBmp);
        DeleteDC(g_tfxDC);
        g_tfxDC = nullptr;
    }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    g_tfxDC = CreateCompatibleDC(screen);
    g_tfxBmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!g_tfxDC || !g_tfxBmp) return false;
    g_tfxOld = SelectObject(g_tfxDC, g_tfxBmp);
    g_tfxBits = (uint32_t*)bits;
    g_tfxW = w;
    g_tfxH = h;
    return true;
}

static void tfx_cache_clear() {
    for (auto& kv : g_tfxCache) delete kv.second;
    g_tfxCache.clear();
}

static Gdiplus::Bitmap* tfx_build(int rw, int rh, const std::vector<float>& A) {
    PixImage p;
    tfx_pixels(rw, rh, A, p);
    auto* bmp = new Gdiplus::Bitmap(rw, rh, PixelFormat32bppPARGB);
    Gdiplus::BitmapData bd;
    Gdiplus::Rect lr(0, 0, rw, rh);
    if (bmp->LockBits(&lr, Gdiplus::ImageLockModeWrite, PixelFormat32bppPARGB, &bd) != Gdiplus::Ok) {
        delete bmp;
        return nullptr;
    }
    for (int y = 0; y < rh; ++y)
        std::memcpy((uint8_t*)bd.Scan0 + y * bd.Stride, &p.px[(size_t)y * rw], (size_t)rw * 4);
    bmp->UnlockBits(&bd);
    return bmp;
}

} // namespace

namespace {
static bool tfx_wants() {
    return g_tfx.on && !g_tfxBusy && g.backDC && fabsf(g_spinDeg) < 0.05f && g.width > 0 && g.height > 0;
}

/* The words themselves in one color, from their coverage. */
static Gdiplus::Bitmap* tfx_build_plain(int rw, int rh, const std::vector<float>& A, int rgb) {
    auto* bmp = new Gdiplus::Bitmap(rw, rh, PixelFormat32bppPARGB);
    Gdiplus::BitmapData bd;
    Gdiplus::Rect lr(0, 0, rw, rh);
    if (bmp->LockBits(&lr, Gdiplus::ImageLockModeWrite, PixelFormat32bppPARGB, &bd) != Gdiplus::Ok) {
        delete bmp;
        return nullptr;
    }
    int r, gg, b;
    ui_unpack(rgb, r, gg, b);
    for (int y = 0; y < rh; ++y) {
        uint32_t* row = (uint32_t*)((uint8_t*)bd.Scan0 + y * bd.Stride);
        for (int x = 0; x < rw; ++x) {
            const float a = A[(size_t)y * rw + x];
            row[x] = ((uint32_t)(a * 255.f + 0.5f) << 24) | ((uint32_t)(r * a + 0.5f) << 16) |
                     ((uint32_t)(gg * a + 0.5f) << 8) | (uint32_t)(b * a + 0.5f);
        }
    }
    bmp->UnlockBits(&bd);
    return bmp;
}

/* kind 0 engine_text, 1 engine_text_box, 2 engine_text_box_align, 3 engine_text_px */
static void tfx_draw_as(int kind, int x, int y, int w, int h, const char* s, int ha, int va, int scale, int plain,
                        int bw = 0, int bh = 0);
static void tfx_draw(int kind, int x, int y, int w, int h, const char* s, int ha, int va, int scale) {
    if (tfx_wants()) tfx_draw_as(kind, x, y, w, h, s, ha, va, scale, -1);
}

/* Words over the 3D view. Drawn straight into the back buffer their
   soft edges would mix with the see-through key color and stay behind as a
   thick dark rim, so they go out with their own alpha (ov_soft_draw).
   False: nothing see-through under them, draw as usual. */
static bool text_over_3d(int kind, int x, int y, int w, int h, const char* s, int rgb, int ha, int va) {
    if (!g_glFrame || g_tfxBusy || !g.backBits || !s || !*s) return false;
    int bw = w, bh = h;
    if (kind != 2) {
        /* the same words come back every frame: measure them once */
        static std::unordered_map<std::string, SIZE> sizes;
        char head[64];
        std::snprintf(head, sizeof(head), "%d|%d|%p|", kind, kind == 0 ? 0 : w, (void*)GetCurrentObject(g.backDC, OBJ_FONT));
        std::string key = std::string(head) + g.fontFace + std::to_string(g.fontSize) + "|" + s;
        auto it = sizes.find(key);
        if (it == sizes.end()) {
            RECT rc{ 0, 0, kind == 0 ? 1 << 20 : w, 0 };
            std::wstring ws = utf8_to_wide(s);
            DrawTextW(g.backDC, ws.c_str(), (int)ws.size(), &rc,
                      DT_LEFT | DT_TOP | DT_NOPREFIX | DT_CALCRECT | (kind == 0 ? DT_SINGLELINE : DT_WORDBREAK));
            if (sizes.size() > 1000) sizes.clear();
            it = sizes.emplace(std::move(key), SIZE{ rc.right, rc.bottom }).first;
        }
        bw = it->second.cx;
        bh = kind == 0 ? (int)it->second.cy : std::min(h, (int)it->second.cy);
        if (bw <= 0 || bh <= 0) return false;
    }
    const int x0 = std::max({ x, r3d::C.sx, 0 }), y0 = std::max({ y, r3d::C.sy, 0 });
    const int x1 = std::min({ x + bw, r3d::C.sx + r3d::T.w, g.backW }), y1 = std::min({ y + bh, r3d::C.sy + r3d::T.h, g.backH });
    if (x1 <= x0 || y1 <= y0) return false;
    gdip_flush();
    GdiFlush();
    const uint32_t key = ((uint32_t)g_frameClearR << 16) | ((uint32_t)g_frameClearG << 8) | (uint32_t)g_frameClearB;
    bool clear = false;
    for (int yy = y0; yy < y1 && !clear; ++yy) {
        const uint32_t* row = g.backBits + (size_t)yy * g.backW;
        for (int xx = x0; xx < x1; ++xx) if ((row[xx] & 0x00FFFFFFu) == key) { clear = true; break; }
    }
    if (!clear) return false;
    tfx_draw_as(kind, x, y, w, h, s, ha, va, 0, rgb & 0xFFFFFF, bw, bh);
    return true;
}

/* plain: -1 the effects under the words, else the words themselves in that color. */
static void tfx_draw_as(int kind, int x, int y, int w, int h, const char* s, int ha, int va, int scale, int plain,
                        int bw, int bh) {
    if (!s || !*s) return;
    HFONT font = (HFONT)GetCurrentObject(g.backDC, OBJ_FONT);
    int bx = x, by = y;
    const bool measured = bw > 0;   /* the caller knows the size */
    if (!measured) { bw = w; bh = h; }
    std::wstring ws;
    if (!measured && kind < 2) ws = utf8_to_wide(s);
    if (measured) {
    } else if (kind == 0) {
        SIZE sz{};
        GetTextExtentPoint32W(g.backDC, ws.c_str(), (int)ws.size(), &sz);
        bw = sz.cx; bh = sz.cy;
    } else if (kind == 1) {
        RECT rc{ x, y, x + w, y + h };
        DrawTextW(g.backDC, ws.c_str(), (int)ws.size(), &rc, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
        bh = std::min(h, (int)(rc.bottom - y));
        bw = std::min(w, (int)(rc.right - x));
    } else if (kind == 3) {
        bw = (int)strlen(s) * 6 * scale; bh = 7 * scale;
    }
    if (bw <= 0 || bh <= 0) return;
    int M = plain >= 0 ? 2 : g_tfx.outline + (g_tfx.mode ? g_tfx.size * 2 + g_tfx.size / 2 + 2 : 0) + 2;
    int rx = bx - M, ry = by - M, rw = bw + 2 * M, rh = bh + 2 * M;
    int cx0 = std::max(rx, 0), cy0 = std::max(ry, 0);
    int cx1 = std::min(rx + rw, g.width), cy1 = std::min(ry + rh, g.height);
    if (cx1 <= cx0 || cy1 <= cy0) return;
    bool whole = cx0 == rx && cy0 == ry && cx1 == rx + rw && cy1 == ry + rh;
    char head[256];
    std::snprintf(head, sizeof(head), "%d|%d|%d|%d|%d|%d|%d|%p|%d|%d|%d|%d|%d|%d|%d|%d|%d|",
                  plain,
                  kind, w, h, ha, va, scale, (void*)font, g_tfx.outline, g_tfx.oc, g_tfx.mode,
                  g_tfx.fc, g_tfx.size, g_tfx.alpha, bw, bh, M);
    std::string key = std::string(head) + g.fontFace + std::to_string(g.fontSize) + "|" + s;
    Gdiplus::Bitmap* bmp = nullptr;
    bool owned = false;
    auto hit = whole ? g_tfxCache.find(key) : g_tfxCache.end();
    if (hit != g_tfxCache.end()) {
        bmp = hit->second;
    } else {
        if (!tfx_mask_ensure(g.width, g.height)) return;
        int qw = cx1 - cx0, qh = cy1 - cy0;
        for (int yy = cy0; yy < cy1; ++yy) memset(g_tfxBits + (size_t)yy * g_tfxW + cx0, 0, (size_t)qw * 4);
        round_gfx_drop();
        HDC saved = g.backDC;
        HRGN savedClip = g_clipRgn;
        g_clipRgn = nullptr;
        g.backDC = g_tfxDC;
        SelectClipRgn(g_tfxDC, nullptr);
        SelectObject(g_tfxDC, font);
        SetBkMode(g_tfxDC, TRANSPARENT);
        g_tfxBusy = true;
        if (kind == 0) engine_text(x, y, s, 255, 255, 255);
        else if (kind == 1) engine_text_box(x, y, w, h, s, 255, 255, 255);
        else if (kind == 2) engine_text_box_align(x, y, w, h, s, 255, 255, 255, ha, va);
        else engine_text_px(x, y, s, 255, 255, 255, scale);
        g_tfxBusy = false;
        round_gfx_drop();
        g.backDC = saved;
        g_clipRgn = savedClip;
        GdiFlush();
        std::vector<float> A((size_t)rw * rh, 0.f);
        for (int yy = cy0; yy < cy1; ++yy) {
            const uint32_t* src = g_tfxBits + (size_t)yy * g_tfxW;
            for (int xx = cx0; xx < cx1; ++xx) {
                uint32_t p = src[xx];
                if (plain >= 0) {
                    /* the three subpixels' share, evened out */
                    A[(size_t)(yy - ry) * rw + (xx - rx)] =
                        (((p >> 16) & 255) + ((p >> 8) & 255) + (p & 255)) / 765.f;
                    continue;
                }
                int c = std::max({ (int)((p >> 16) & 255), (int)((p >> 8) & 255), (int)(p & 255) });
                A[(size_t)(yy - ry) * rw + (xx - rx)] = c / 255.f;
            }
        }
        bmp = plain >= 0 ? tfx_build_plain(rw, rh, A, plain) : tfx_build(rw, rh, A);
        if (!bmp) return;
        if (whole) {
            if (g_tfxCache.size() > 400) tfx_cache_clear();
            g_tfxCache[key] = bmp;
        } else {
            owned = true;
        }
    }
    Gdiplus::Graphics* gfx = ov_soft_draw(bmp, rx, ry, rw, rh) ? nullptr
                           : image_gfx(Gdiplus::InterpolationModeNearestNeighbor);
    if (gfx) {
        gfx->DrawImage(bmp, Gdiplus::Rect(rx, ry, rw, rh), 0, 0, rw, rh, Gdiplus::UnitPixel);
        if (owned) gfx->Flush(Gdiplus::FlushIntentionSync);
        ui_gfx_restore(gfx);
    }
    if (owned) delete bmp;
    clip_hold();
}
} // namespace


#else
/* ---- drawing (Cairo) ---------------------------------------------------- */

extern "C" void engine_fill_round_grad(int x, int y, int w, int h, int radius, int c1, int c2, int a, int dir) {
    if (w <= 0 || h <= 0) return;
    int r1, g1, b1, r2, g2, b2;
    ui_unpack(c1, r1, g1, b1);
    ui_unpack(c2, r2, g2, b2);
    if (dir <= 0) { engine_fill_round_a(x, y, w, h, radius, r1, g1, b1, a); return; }
    cairo_t* cr = lx_begin(); if (!cr) return;
    const double al = std::clamp(a, 0, 255) / 255.0;
    cairo_pattern_t* p = cairo_pattern_create_linear(x, y, dir == 1 ? x : x + w, dir == 2 ? y : y + h);
    cairo_pattern_add_color_stop_rgba(p, 0, r1 / 255.0, g1 / 255.0, b1 / 255.0, al);
    cairo_pattern_add_color_stop_rgba(p, 1, r2 / 255.0, g2 / 255.0, b2 / 255.0, al);
    lx_round_path(cr, x + 0.5, y + 0.5, w, h, radius);
    cairo_set_source(cr, p);
    cairo_fill(cr);
    cairo_pattern_destroy(p);
    cairo_restore(cr);
}

/* A premultiplied picture 1:1 at (x, y), over a 3D view's HUD or anything else. */
static void lx_soft_draw(const PixImage& img, int x, int y) {
    const int vx0 = r3d::C.sx, vy0 = r3d::C.sy;
    if (!g_glFrame || g.width != g.backW || g.height != g.backH ||
        x >= vx0 + r3d::T.w || y >= vy0 + r3d::T.h || x + img.w <= vx0 || y + img.h <= vy0) { pix_draw(&img, x, y); return; }
    int x0 = std::max(x, 0), y0 = std::max(y, 0), x1 = std::min(x + img.w, g.backW), y1 = std::min(y + img.h, g.backH);
    if (g_clipBox.on) {
        x0 = std::max(x0, g_clipBox.x0); y0 = std::max(y0, g_clipBox.y0);
        x1 = std::min(x1, g_clipBox.x1); y1 = std::min(y1, g_clipBox.y1);
    }
    if (x0 >= x1 || y0 >= y1) return;
    ov_soft_rows((const uint8_t*)(img.px.data() + (size_t)(y0 - y) * img.w + (x0 - x)), (ptrdiff_t)img.w * 4,
                 g.backBits + (size_t)y0 * g.backW + x0, g.backW, x0, y0, x1, y1);
}

/* A soft halo size px wide around a rounded rect, built once per size and color. */
extern "C" void engine_glow_round(int x, int y, int w, int h, int radius, int size, int rgb, int a) {
    if (!g.backBits || w <= 0 || h <= 0 || size <= 0 || a <= 0 || w > 4096 || h > 4096) return;
    static std::unordered_map<std::string, PixImage> cache;
    char key[96];
    std::snprintf(key, sizeof(key), "%d|%d|%d|%d|%d|%d", w, h, radius, size, rgb, a);
    auto it = cache.find(key);
    if (it == cache.end()) {
        PixImage img;
        img.w = w + size * 2;
        img.h = h + size * 2;
        img.px.assign((size_t)img.w * img.h, 0);
        cairo_surface_t* s = cairo_image_surface_create_for_data((unsigned char*)img.px.data(), CAIRO_FORMAT_ARGB32, img.w, img.h, img.w * 4);
        cairo_t* cr = cairo_create(s);
        int r, gg, b;
        ui_unpack(rgb, r, gg, b);
        const int steps = std::min(size, 16);
        for (int i = steps; i >= 1; --i) {
            const float t = 1.f - (float)(i - 1) / steps;
            const int la = std::min(255, (int)(a * 0.30f * t * t / steps * 3.f));
            if (la < 1) continue;
            const int gi = (int)((float)size * i / steps + 0.5f);
            lx_round_path(cr, size - gi, size - gi, w + gi * 2, h + gi * 2, radius + gi);
            lx_color(cr, r, gg, b, la);
            cairo_fill(cr);
        }
        cairo_destroy(cr);
        cairo_surface_destroy(s);
        if (cache.size() > 256) cache.clear();
        it = cache.emplace(key, std::move(img)).first;
    }
    lx_soft_draw(it->second, x - size, y - size);
}

/* The element's picture cut in nine: corners keep their size (scale1000 /
   1000 screen px per picture px), edges stretch one way, the middle both. */
extern "C" int engine_entity_blit_nine(int s, int x, int y, int w, int h, int scale1000) {
    if (!active_slot(s) || w <= 0 || h <= 0) return 0;
    Entity& e = g.entities[s];
    if (e.sprite.empty()) return 0;
    Image* im = lx_image(e.spriteId ? e.spriteId : engine_image_load_cached(asset_resolve(e.sprite).c_str()));
    if (!im) return 0;
    const int iw = im->w, ih = im->h;
    const int l = std::clamp(e.uiNineL, 0, iw), r = std::clamp(e.uiNineR, 0, iw - l);
    const int t = std::clamp(e.uiNineT, 0, ih), b = std::clamp(e.uiNineB, 0, ih - t);
    const float sc = scale1000 / 1000.f;
    float dl = l * sc, dr = r * sc, dt = t * sc, db = b * sc;
    if (dl + dr > w) { float f = w / (dl + dr); dl *= f; dr *= f; }
    if (dt + db > h) { float f = h / (dt + db); dt *= f; db *= f; }
    const int X[4] = { x, x + (int)lroundf(dl), x + w - (int)lroundf(dr), x + w };
    const int Y[4] = { y, y + (int)lroundf(dt), y + h - (int)lroundf(db), y + h };
    const int SX[4] = { 0, l, iw - r, iw };
    const int SY[4] = { 0, t, ih - b, ih };
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i) {
            const int sw = SX[i + 1] - SX[i], sh = SY[j + 1] - SY[j];
            if (sw > 0 && sh > 0)
                image_blit_rot(im->bmp, iw, ih, X[i], Y[j], X[i + 1] - X[i], Y[j + 1] - Y[j], 0, std::clamp(e.a, 0, 255),
                               e.pixel ? 1 : 0, SX[i], SY[j], sw, sh);
        }
    return 1;
}

namespace {
static bool tfx_wants() { return g_tfx.on && g.backBits && !lx_turned(); }

/* Outline, shadow and glow under the words, made from the words' own mask and kept.
   kind 0 engine_text, 2 engine_text_box_align, 3 engine_text_px */
static void tfx_draw(int kind, int x, int y, int w, int h, const char* s, int ha, int va, int scale) {
    if (!s || !*s) return;
    static std::unordered_map<std::string, PixImage> cache;
    const LxWords* W = kind == 3 ? nullptr : &lx_words(s, kind == 0 ? -1 : w, w, ha);
    int ox = 0, oy = 0, mw = (int)strlen(s) * 6 * scale, mh = 8 * scale;
    if (W) {
        if (W->a.empty()) return;
        ox = W->ox; oy = W->oy; mw = W->mw; mh = W->mh;
        if (kind == 2) y += lx_text_down(va, h, W->h);
    }
    const int M = g_tfx.outline + (g_tfx.mode ? g_tfx.size * 2 + g_tfx.size / 2 + 2 : 0) + 2;
    const int rw = mw + 2 * M, rh = mh + 2 * M;
    if ((size_t)rw * rh > (size_t)16 << 20) return;
    char head[200];
    std::snprintf(head, sizeof(head), "%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|%d|", kind, kind == 2 ? w : 0, ha, scale, lx_font().id,
                  g_tfx.outline, g_tfx.oc, g_tfx.mode, g_tfx.fc, g_tfx.size, g_tfx.alpha);
    const std::string key = std::string(head) + s;
    auto it = cache.find(key);
    if (it == cache.end()) {
        std::vector<float> A((size_t)rw * rh, 0.f);
        if (W) {
            for (int j = 0; j < mh; ++j)
                for (int i = 0; i < mw; ++i) A[(size_t)(j + M) * rw + i + M] = W->a[(size_t)j * W->stride + i] / 255.f;
        } else {
            pixel_font_walk(M, M, s, scale, [&](int px, int py, int sz) {
                for (int j = std::max(py, 0); j < std::min(py + sz, rh); ++j)
                    for (int i = std::max(px, 0); i < std::min(px + sz, rw); ++i) A[(size_t)j * rw + i] = 1.f;
            });
        }
        PixImage img;
        tfx_pixels(rw, rh, A, img);
        if (cache.size() > 400) cache.clear();
        it = cache.emplace(key, std::move(img)).first;
    }
    lx_soft_draw(it->second, x + ox - M, y + oy - M);
}
static bool text_over_3d(int, int, int, int, int, const char*, int, int, int) { return false; }   /* words blend themselves here */
} // namespace
#endif

extern "C" void engine_text_fx(int outline, int outline_rgb, int mode, int fx_rgb, int size, int alpha) {
    g_tfx.outline = std::clamp(outline, 0, 40);
    g_tfx.oc = outline_rgb < 0 ? 0 : outline_rgb;
    g_tfx.mode = std::clamp(mode, 0, 2);
    g_tfx.fc = fx_rgb < 0 ? 0 : fx_rgb;
    g_tfx.size = std::clamp(size, 0, 80);
    g_tfx.alpha = std::clamp(alpha, 0, 255);
    g_tfx.on = (g_tfx.outline > 0 || g_tfx.mode > 0) ? 1 : 0;
}
extern "C" void engine_text_fx_off() { g_tfx.on = 0; }
