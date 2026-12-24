// =============================================================================
// Game UI widgets: dropdowns, tabs, tooltips, dialogs, disabled elements and
// button pictures per state. Included by engine.cpp after ui_behave.inl.
//
// The drawing and the mouse / keyboard handling live in engine/ui_canvas.nxa
// (the editor, the desktop players and Linux) and export/web/EyescirePlayer.js
// (the web player). This file keeps the data and the pieces they share.
// =============================================================================

namespace {

/* 0 dialog, 1 disabled */
static int* ui_widget_field(int s, int which, int* lo, int* hi) {
    if (!active_slot(s)) return nullptr;
    Entity& e = g.entities[s];
    int* f = nullptr;
    switch (which) {
    case 0: f = &e.uiDialog; break;
    case 1: f = &e.uiDisabled; break;
    default: return nullptr;
    }
    if (lo) *lo = 0;
    if (hi) *hi = 1;
    return f;
}

/* 0 options, 1 tooltip, 2 hover picture, 3 pressed picture, 4 disabled
   picture, 5 icon */
static std::string* ui_widget_text(int s, int which) {
    if (!active_slot(s)) return nullptr;
    Entity& e = g.entities[s];
    switch (which) {
    case 0: return &e.uiOptions;
    case 1: return &e.uiTooltip;
    case 2: return &e.uiImgHover;
    case 3: return &e.uiImgPress;
    case 4: return &e.uiImgOff;
    case 5: return &e.uiIcon;
    default: return nullptr;
    }
}

static bool ui_named_kind(const Entity& e, const char* n) {
    return e.kind == n || e.kind == std::string("ui_") + n;
}

/* ---- options (dropdown choices, tab names), one per line ---- */

static void ui_options_split(const std::string& all, std::vector<std::string>& out) {
    out.clear();
    std::string cur;
    for (char c : all) {
        if (c == '\r') continue;
        if (c == '\n') { out.push_back(cur); cur.clear(); continue; }
        cur.push_back(c);
    }
    if (!cur.empty() || !out.empty()) out.push_back(cur);
    while (!out.empty() && out.back().empty()) out.pop_back();
}

/* ---- tabs: tab i shows the i-th child and hides the others ---- */

static void ui_tab_children(int s, std::vector<int>& out) {
    out.clear();
    for (int c = 0; c < (int)g.entities.size(); ++c)
        if (active_slot(c) && c != s && g.entities[c].parentSlot == s) out.push_back(c);
}

static void ui_tabs_apply(int s) {
    if (!active_slot(s) || !ui_named_kind(g.entities[s], "tabs")) return;
    std::vector<int> kids;
    ui_tab_children(s, kids);
    int pick = g.entities[s].uiValue;
    for (int i = 0; i < (int)kids.size(); ++i) {
        bool on = i == pick;
        if (g_uiPlay) ui_show_slot(kids[i], on);
        else g.entities[kids[i]].visible = on;
    }
}

/* ---- dialogs ---- */

static std::vector<int> g_uiDialogs;   /* ids, in the order they opened; last on top */
static int g_uiDialogFocusFrom = 0;    /* id focused before the top dialog opened */
static int g_uiDialogSeen = 0;         /* id of the top dialog last tick */

static bool ui_dialog_open_slot(int s) {
    if (!active_slot(s)) return false;
    const Entity& e = g.entities[s];
    return e.uiDialog && ui_shown(s) && !ui_leaving(s);
}

static int ui_dialog_top() {
    for (size_t i = 0; i < g_uiDialogs.size();) {
        int s = ui_slot_by_id(g_uiDialogs[i]);
        if (s < 0 || !ui_dialog_open_slot(s)) g_uiDialogs.erase(g_uiDialogs.begin() + i);
        else ++i;
    }
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (!ui_dialog_open_slot(s)) continue;
        int id = g.entities[s].id;
        if (std::find(g_uiDialogs.begin(), g_uiDialogs.end(), id) == g_uiDialogs.end())
            g_uiDialogs.push_back(id);
    }
    if (g_uiDialogs.empty()) return -1;
    return ui_slot_by_id(g_uiDialogs.back());
}

/* Focus moves into a dialog when it opens and back where it was when it
   closes. Called each Play frame from ui_behave_tick. */
static void ui_widgets_tick() {
    int top = ui_dialog_top();
    int topId = top >= 0 ? g.entities[top].id : 0;
    if (topId == g_uiDialogSeen) return;
    if (topId != 0) {
        if (g_uiDialogSeen == 0) g_uiDialogFocusFrom = ui_slot(g_uiNav) ? g.entities[g_uiNav].id : 0;
        if (g_uiNav >= 0 && !ui_is_under(g_uiNav, top)) {
            g_uiNav = -1;
            g_uiNavId = 0;
        }
    } else {
        int back = ui_slot_by_id(g_uiDialogFocusFrom);
        if (back >= 0 && g_uiNavShow) ui_nav_set(back);
        else { g_uiNav = -1; g_uiNavId = 0; }
        g_uiDialogFocusFrom = 0;
    }
    g_uiDialogSeen = topId;
}

/* ---- the quick dialog a script opens: dialog(title, text, buttons) ---- */

static int         g_qdOpen = 0;
static std::string g_qdTitle, g_qdText, g_qdButtons;   /* buttons: "OK,Cancel" */
static std::string g_qdAnswer;
static int         g_qdHasAnswer = 0;

static void ui_widgets_reset() {
    g_qdOpen = 0;
    g_qdHasAnswer = 0;
    g_qdAnswer.clear();
    g_uiDialogs.clear();
    g_uiDialogFocusFrom = 0;
    g_uiDialogSeen = 0;
}

/* ---- button pictures per state ---- */

/* While a state picture is drawn, the element's picture is swapped for it,
   so the plain and nine-slice drawing both use it unchanged. */
static std::string g_uiSwapSprite;
static int g_uiSwapId = 0;
static int g_uiSwapSlot = -1;

// =============================================================================
// C ABI
// =============================================================================

}  // namespace

extern "C" int engine_entity_ui_widget(int s, int which) {
    int* f = ui_widget_field(s, which, nullptr, nullptr);
    return f ? *f : 0;
}
extern "C" void engine_entity_set_ui_widget(int s, int which, int v) {
    int lo = 0, hi = 0;
    int* f = ui_widget_field(s, which, &lo, &hi);
    if (f) *f = std::clamp(v, lo, hi);
}
extern "C" const char* engine_entity_ui_widget_text(int s, int which) {
    static std::string out;
    std::string* f = ui_widget_text(s, which);
    out = f ? *f : std::string();
    return out.c_str();
}
extern "C" void engine_entity_set_ui_widget_text(int s, int which, const char* v) {
    std::string* f = ui_widget_text(s, which);
    if (!f) return;
    std::string t = v ? v : "";
    if (which >= 2 && !t.empty()) t = proj_relativise(t);
    *f = t;
}

extern "C" int engine_ui_option_count(int s) {
    if (!active_slot(s)) return 0;
    std::vector<std::string> o;
    ui_options_split(g.entities[s].uiOptions, o);
    return (int)o.size();
}
extern "C" const char* engine_ui_option(int s, int i) {
    static std::string out;
    out.clear();
    if (!active_slot(s)) return "";
    std::vector<std::string> o;
    ui_options_split(g.entities[s].uiOptions, o);
    if (i >= 0 && i < (int)o.size()) out = o[i];
    return out.c_str();
}

/* Pick option / tab i (tabs also show their i-th child). */
extern "C" void engine_ui_select(int s, int i) {
    if (!active_slot(s)) return;
    int n = engine_ui_option_count(s);
    if (n > 0) i = std::clamp(i, 0, n - 1);
    else i = std::max(0, i);
    g.entities[s].uiValue = std::clamp(i, 0, 100);
    ui_tabs_apply(s);
}
extern "C" void engine_ui_tabs_apply(int s) { ui_tabs_apply(s); }

extern "C" int engine_ui_dialog_top() { return ui_dialog_top(); }

extern "C" int engine_entity_is_under(int s, int top) { return ui_is_under(s, top) ? 1 : 0; }

/* state 1 hover, 2 pressed, 3 disabled. Returns 1 when a picture was swapped
   in (pair with engine_ui_state_image_end). */
extern "C" int engine_ui_state_image_begin(int s, int state) {
    if (!active_slot(s) || g_uiSwapSlot >= 0) return 0;
    Entity& e = g.entities[s];
    const std::string* p = nullptr;
    if (state == 1) p = &e.uiImgHover;
    else if (state == 2) p = e.uiImgPress.empty() ? &e.uiImgHover : &e.uiImgPress;
    else if (state == 3) p = &e.uiImgOff;
    if (!p || p->empty()) return 0;
    g_uiSwapSprite = e.sprite;
    g_uiSwapId = e.spriteId;
    g_uiSwapSlot = s;
    e.sprite = *p;
    e.spriteId = 0;
    return 1;
}
extern "C" void engine_ui_state_image_end() {
    if (!active_slot(g_uiSwapSlot)) { g_uiSwapSlot = -1; return; }
    Entity& e = g.entities[g_uiSwapSlot];
    e.sprite = g_uiSwapSprite;
    e.spriteId = g_uiSwapId;
    g_uiSwapSlot = -1;
    g_uiSwapSprite.clear();
    g_uiSwapId = 0;
}

/* The quick dialog. buttons is a comma list ("" = "OK"). */
extern "C" void engine_ui_qdialog(const char* title, const char* text, const char* buttons) {
    g_qdTitle = title ? title : "";
    g_qdText = text ? text : "";
    g_qdButtons = (buttons && *buttons) ? buttons : "OK";
    g_qdOpen = 1;
    g_qdHasAnswer = 0;
    g_qdAnswer.clear();
}
extern "C" int engine_ui_qdialog_open() { return g_qdOpen; }
/* 0 title, 1 text, 2 buttons */
extern "C" const char* engine_ui_qdialog_text(int which) {
    if (which == 0) return g_qdTitle.c_str();
    if (which == 1) return g_qdText.c_str();
    return g_qdButtons.c_str();
}
/* Close it with the button pressed (its label is the answer). */
extern "C" void engine_ui_qdialog_close(const char* answer) {
    if (!g_qdOpen) return;
    g_qdOpen = 0;
    g_qdAnswer = answer ? answer : "";
    g_qdHasAnswer = 1;
}
/* The button pressed, once ("" until then and after it was read). */
extern "C" const char* engine_ui_qdialog_answer() {
    static std::string out;
    out.clear();
    if (g_qdHasAnswer) { out = g_qdAnswer; g_qdHasAnswer = 0; g_qdAnswer.clear(); }
    return out.c_str();
}
