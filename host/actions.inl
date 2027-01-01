// =============================================================================
// Input actions: a name such as "Jump" with the keys, mouse buttons, gamepad
// buttons and sticks that do it.
//
// The project's own list is input.cfg beside project.eye (shipped with games):
//     EYESCIRE_INPUT 1
//     action Jump|key:32|pad:0
// key:<virtual key>, mouse:<0 left, 1 right, 2 middle>, pad:<button>, and
// axis:<axis><- or +> as numbered in gamepad.inl. Without the file a project
// has the usual ones (kActDefaults).
//
// A player can change them while the game runs (start_rebind). That is kept
// beside the saved games in controls.cfg, and forgotten for an action whose
// project list was changed since.
// =============================================================================

namespace {

struct InputAction {
    std::string name;
    std::vector<std::string> own;   /* what the project says */
    std::vector<std::string> use;   /* what counts now */
    struct State { float strength = 0.f; bool down = false, was = false; };
    State all;                      /* whoever does it */
    State by[5];                    /* players 1 to 4 of a split screen (players.inl) */
};
std::vector<InputAction> g_actions;
bool g_actPlay = false;
bool g_actQuiet = false;       /* until everything is let go: the key just picked is still held */
/* Waiting for a key: 1 the game changes a control, 2 the editor adds one. */
int g_actListen = 0, g_actListenAt = -1, g_actListenPad = 0;
bool g_actListenReady = false;
std::unordered_set<std::string> g_actUnknown;

const char* const kActDefaults =
    "action Left|key:65|key:37|axis:0-|pad:12\n"
    "action Right|key:68|key:39|axis:0+|pad:13\n"
    "action Forward|key:87|key:38|axis:1-|pad:10\n"
    "action Back|key:83|key:40|axis:1+|pad:11\n"
    "action Jump|key:32|pad:0\n"
    "action Use|key:69|pad:2\n"
    "action Attack|mouse:0|axis:5+\n"
    "action Run|key:16|pad:4\n"
    "action Pause|key:80|pad:7\n";
const int kActMax = 100, kActBindMax = 8;

struct ActKeyName { int vk; const char* name; };
const ActKeyName kActKeyNames[] = {
    { 8, "Backspace" }, { 9, "Tab" }, { 13, "Enter" }, { 16, "Shift" }, { 17, "Ctrl" }, { 18, "Alt" }, { 19, "Pause" },
    { 20, "Caps Lock" }, { 27, "Esc" }, { 32, "Space" }, { 33, "Page Up" }, { 34, "Page Down" }, { 35, "End" }, { 36, "Home" },
    { 37, "Left Arrow" }, { 38, "Up Arrow" }, { 39, "Right Arrow" }, { 40, "Down Arrow" }, { 45, "Insert" }, { 46, "Delete" },
    { 106, "Num *" }, { 107, "Num +" }, { 109, "Num -" }, { 110, "Num ." }, { 111, "Num /" }, { 186, ";" }, { 187, "=" },
    { 188, "Comma" }, { 189, "-" }, { 190, "Period" }, { 191, "/" }, { 192, "`" }, { 219, "[" }, { 220, "\\" }, { 221, "]" }, { 222, "'" },
};
const char* const kActMouse[3] = { "Left Mouse", "Right Mouse", "Middle Mouse" };
const char* const kActPad[14] = { "A", "B", "X", "Y", "Left Bumper", "Right Bumper", "Back", "Start", "Left Stick Press",
                                  "Right Stick Press", "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right" };
const char* const kActAxis[12] = { "Left Stick Left", "Left Stick Right", "Left Stick Up", "Left Stick Down", "Right Stick Left",
                                   "Right Stick Right", "Right Stick Up", "Right Stick Down", "", "Left Trigger", "", "Right Trigger" };

/* What a token stands for. type: 0 key, 1 mouse, 2 pad button, 3 pad axis; -1 broken. */
struct ActToken { int type = -1, n = 0, dir = 0; };
ActToken act_token(const std::string& t) {
    ActToken r;
    const size_t c = t.find(':');
    if (c == std::string::npos || c + 1 >= t.size() || t[c + 1] < '0' || t[c + 1] > '9') return r;
    const std::string kind = t.substr(0, c);
    const int n = std::atoi(t.c_str() + c + 1);
    r.n = n;
    if (kind == "key" && n > 0 && n < 256) r.type = 0;
    else if (kind == "mouse" && n < 3) r.type = 1;
    else if (kind == "pad" && n < kPadButtons) r.type = 2;
    else if (kind == "axis" && n < 6 && (t.back() == '-' || t.back() == '+') && !(n > 3 && t.back() == '-')) { r.type = 3; r.dir = t.back() == '-' ? -1 : 1; }
    return r;
}
bool act_is_pad(const std::string& t) { return act_token(t).type >= 2; }

std::string act_key_name(int vk) {
    if ((vk >= 48 && vk <= 57) || (vk >= 65 && vk <= 90)) return std::string(1, (char)vk);
    if (vk >= 96 && vk <= 105) return "Num " + std::to_string(vk - 96);
    if (vk >= 112 && vk <= 135) return "F" + std::to_string(vk - 111);
    for (const ActKeyName& k : kActKeyNames) if (k.vk == vk) return k.name;
    return "Key " + std::to_string(vk);
}
/* full: "Pad A", so that it cannot be taken for the A key */
std::string act_token_name(const std::string& t, bool full) {
    const ActToken k = act_token(t);
    if (k.type == 0) return act_key_name(k.n);
    if (k.type == 1) return kActMouse[k.n];
    if (k.type == 2) return std::string(full && k.n < 8 ? "Pad " : "") + kActPad[k.n];
    if (k.type == 3) return kActAxis[k.n * 2 + (k.dir > 0)];
    return "";
}
/* "key:32", or any name act_token_name gives. "" when it means nothing. */
std::string act_token_from(const std::string& text) {
    const std::string t = trim_copy(text);
    if (act_token(t).type >= 0) return t;
    for (int vk = 1; vk < 256; ++vk) if (eq_i(act_key_name(vk), t) || (vk >= 37 && vk <= 40 && eq_i(act_key_name(vk), t + " Arrow"))) return "key:" + std::to_string(vk);
    std::vector<std::string> all;
    for (int i = 0; i < 3; ++i) all.push_back("mouse:" + std::to_string(i));
    for (int i = 0; i < kPadButtons; ++i) all.push_back("pad:" + std::to_string(i));
    for (int i = 0; i < 6; ++i) { if (i < 4) all.push_back("axis:" + std::to_string(i) + "-"); all.push_back("axis:" + std::to_string(i) + "+"); }
    for (const std::string& a : all) if (eq_i(act_token_name(a, true), t)) return a;
    return "";
}

float act_token_strength(const std::string& t, int scope = -1) {
    ActToken k = act_token(t);
    if (scope != -1) {              /* one player's device */
        if (k.type == 0) { k.n = input_key(k.n, scope); if (!k.n) return 0.f; }
        if (k.type == 1 && scope != 1 && scope != 2) return 0.f;
        if (k.type >= 2) {
            const int p = scope - 4;
            if (p < 0) return 0.f;
            if (k.type == 2) return engine_pad_down(p, k.n) || engine_pad_pressed(p, k.n) ? 1.f : 0.f;
            return std::max(0.f, engine_pad_axis(p, k.n) * k.dir);
        }
    }
    if (k.type == 0) return g.keyDown[k.n] || g.keyPressed[k.n] ? 1.f : 0.f;
    if (k.type == 1) return g.mouseDown[k.n] || g.mousePressed[k.n] ? 1.f : 0.f;
    if (k.type == 2) return engine_pad_down(-1, k.n) || engine_pad_pressed(-1, k.n) ? 1.f : 0.f;
    float best = 0.f;
    if (k.type == 3) for (int i = 0; i < kPadMax; ++i) best = std::max(best, engine_pad_connected(i) ? engine_pad_axis(i, k.n) * k.dir : 0.f);
    return best;
}

std::string act_clean(const char* s) {
    std::string t = s ? s : "";
    for (char& c : t) if (c == '|' || (unsigned char)c < 32) c = ' ';
    t = trim_copy(t);
    if (t.size() > 40) t = trim_copy(t.substr(0, 40));
    return t;
}
std::string act_join(const std::vector<std::string>& v) {
    std::string o;
    for (const std::string& t : v) o += (o.empty() ? "" : "|") + t;
    return o;
}
std::vector<std::string> act_split(const std::string& s) {
    std::vector<std::string> v;
    std::istringstream f(s);
    std::string t;
    while (std::getline(f, t, '|'))
        if (act_token(t).type >= 0 && (int)v.size() < kActBindMax && std::find(v.begin(), v.end(), t) == v.end()) v.push_back(t);
    return v;
}
void act_parse(const std::string& text) {
    g_actions.clear();
    std::istringstream f(text);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("action ", 0) != 0 || (int)g_actions.size() >= kActMax) continue;
        const size_t bar = line.find('|');
        InputAction a;
        a.name = act_clean(line.substr(7, bar == std::string::npos ? bar : bar - 7).c_str());
        if (a.name.empty()) continue;
        if (bar != std::string::npos) a.own = act_split(line.substr(bar + 1));
        a.use = a.own;
        g_actions.push_back(a);
    }
}
void act_save_project() {
    if (!g.projLoaded) return;
    std::string o = "EYESCIRE_INPUT 1\n";
    for (const InputAction& a : g_actions) o += "action " + a.name + (a.own.empty() ? "" : "|" + act_join(a.own)) + "\n";
    write_file_safe(proj_join(g.projRoot, "input.cfg"), o, false);
}

int act_find(const std::string& name) {
    for (int i = 0; i < (int)g_actions.size(); ++i) if (eq_i(g_actions[i].name, name)) return i;
    return -1;
}
/* For scripts: says once that a name is not there. */
const InputAction* act_named(const char* name) {
    const std::string n = act_clean(name);
    const int i = act_find(n);
    if (i >= 0) return &g_actions[i];
    if (!n.empty() && g_actUnknown.insert(n).second)
        engine_log(("[input] there is no action named " + n + " (Project Settings, Controls)").c_str());
    return nullptr;
}

void act_player_save() {
    const std::string dir = save_dir(true);
    if (dir.empty()) return;
    std::string o = "EYESCIRE_CONTROLS 1\n";
    for (const InputAction& a : g_actions) if (a.use != a.own) o += a.name + "\t" + act_join(a.own) + "\t" + act_join(a.use) + "\n";
    write_file_safe(proj_join(dir, "controls.cfg"), o, false);
}
void act_player_load() {
    const std::string dir = save_dir(false);
    std::ifstream f(proj_join(dir, "controls.cfg"), std::ios::binary);
    std::string line;
    while (!dir.empty() && std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::vector<std::string> p = save_split(line);
        const int i = p.size() == 3 ? act_find(p[0]) : -1;
        if (i >= 0 && act_join(g_actions[i].own) == p[1]) g_actions[i].use = act_split(p[2]);
    }
}

bool act_all_let_go() {
    for (int i = 0; i < 256; ++i) if (g.keyDown[i] || g.keyPressed[i]) return false;
    for (int i = 0; i < 3; ++i) if (g.mouseDown[i] || g.mousePressed[i]) return false;
    for (int b = 0; b < kPadButtons; ++b) if (engine_pad_down(-1, b)) return false;
    for (int i = 0; i < kPadMax; ++i)
        for (int a = 0; a < 6; ++a) if (std::fabs(engine_pad_axis(i, a)) >= 0.5f) return false;
    return true;
}

/* What was pressed this frame. pads: 0 keyboard and mouse, 1 gamepad, 2 any. */
std::string act_caught(int pads) {
    if (pads != 1) {
        for (int vk = 5; vk < 256; ++vk) if (g.keyPressed[vk] && vk != 27 && !(vk >= 160 && vk <= 165)) return "key:" + std::to_string(vk);
        for (int i = 0; i < 3; ++i) if (g.mousePressed[i]) return "mouse:" + std::to_string(i);
    }
    if (pads) {
        for (int b = 0; b < kPadButtons; ++b) if (engine_pad_pressed(-1, b)) return "pad:" + std::to_string(b);
        for (int i = 0; i < kPadMax; ++i)
            for (int a = 0; a < 6; ++a) {
                const float v = engine_pad_connected(i) ? engine_pad_axis(i, a) : 0.f;
                if (std::fabs(v) >= 0.6f) return "axis:" + std::to_string(a) + (v < 0 ? "-" : "+");
            }
    }
    return "";
}

/* Gives an action a new control in place of its first one of that device.
   Whatever had it before gets the old one, so nothing is left without. */
void act_rebind(int at, const std::string& token) {
    InputAction& a = g_actions[at];
    const bool pad = act_is_pad(token);
    size_t i = 0;
    while (i < a.use.size() && act_is_pad(a.use[i]) != pad) ++i;
    const std::string old = i < a.use.size() ? a.use[i] : "";
    if (old == token) return;
    for (InputAction& o : g_actions)
        for (size_t k = 0; k < o.use.size(); ++k) {
            if (o.use[k] != token) continue;
            if (!old.empty() && std::find(o.use.begin(), o.use.end(), old) == o.use.end()) o.use[k] = old;
            else if (&o != &a || !old.empty()) { o.use.erase(o.use.begin() + k); break; }
        }
    i = 0;
    while (i < a.use.size() && a.use[i] != old) ++i;
    if (!old.empty() && i < a.use.size()) a.use[i] = token;
    else a.use.push_back(token);
}

void act_listen_end() {
    g_actListen = 0;
    g_actListenAt = -1;
    g_actQuiet = true;
}

void act_listen_tick() {
    if (!g_actListenReady) {
        g_actListenReady = act_all_let_go();
        if (!g.keyPressed[27]) return;
    }
    const std::string got = act_caught(g_actListenPad);
    if (got.empty() && !g.keyPressed[27]) return;
    if (!got.empty() && !g.keyPressed[27] && g_actListenAt < (int)g_actions.size()) {
        if (g_actListen == 1) {
            act_rebind(g_actListenAt, got);
            act_player_save();
        } else {
            InputAction& a = g_actions[g_actListenAt];
            if ((int)a.own.size() < kActBindMax && std::find(a.own.begin(), a.own.end(), got) == a.own.end()) {
                a.own.push_back(got);
                a.use = a.own;
                act_save_project();
            }
        }
    }
    act_listen_end();
    /* Nothing else is to act on this press: Escape would end the game. */
    std::fill(std::begin(g.keyPressed), std::end(g.keyPressed), false);
    std::fill(std::begin(g.mousePressed), std::end(g.mousePressed), false);
    g.typedHead = g.typedTail;
}

/* The key that does an action on the right side of a shared keyboard. */
int act_right_key(const InputAction& a) {
    for (const std::string& t : a.use) { const ActToken k = act_token(t); if (k.type == 0) if (const int vk = input_key(k.n, 3)) return vk; }
    return key_right_for(a.name);
}

}  // namespace

static bool action_known(const std::string& name) { return act_find(name) >= 0; }

/* After input was read, before scripts run. */
static void action_tick() {
    if (g_actListen) act_listen_tick();
    if (g_actQuiet && !g_actListen && act_all_let_go()) g_actQuiet = false;
    const bool off = !g_actPlay || g_actListen || g_actQuiet;
    for (InputAction& a : g_actions) {
        a.all.was = a.all.down;
        a.all.strength = 0.f;
        if (!off) for (const std::string& t : a.use) a.all.strength = std::max(a.all.strength, act_token_strength(t));
        a.all.down = a.all.strength >= 0.5f;
        for (int p = 1; p < 5; ++p) {
            InputAction::State& b = a.by[p];
            b.was = b.down;
            b.strength = 0.f;
            const int scope = off || !g_multi ? 0 : player_scope(p);
            if (scope > 0) for (const std::string& t : a.use) b.strength = std::max(b.strength, act_token_strength(t, scope));
            if (scope == 3 && b.strength < 1.f) {   /* the right side of the keyboard */
                const int vk = act_right_key(a);
                if (vk && (g.keyDown[vk] || g.keyPressed[vk])) b.strength = 1.f;
            }
            b.down = b.strength >= 0.5f;
        }
    }
}

static void action_load() {
    g_actListen = 0;
    const std::string path = proj_join(g.projRoot, "input.cfg");
    const auto bytes = content_read_bytes(path);
    const std::string text(bytes.begin(), bytes.end());
    act_parse(text.rfind("EYESCIRE_INPUT", 0) == 0 ? text : std::string(kActDefaults));
}
static void action_reset() { g_actions.clear(); g_actListen = 0; }

static void action_play_hook(bool on) {
    g_actPlay = on;
    g_actListen = 0;
    g_actQuiet = false;
    g_actUnknown.clear();
    for (InputAction& a : g_actions) { a.use = a.own; a.all = {}; for (auto& b : a.by) b = {}; }
    if (on) act_player_load();
}

/* --- for scripts --- */

/* What a script hears of an action: player p's, or with p 0 that of the player
   the script's own object belongs to, or everybody's. */
static const InputAction::State* act_state(const char* name, int p) {
    const InputAction* a = act_named(name);
    if (!a) return nullptr;
    if (p < 1 || p > 4) p = g_multi && g.selfSlot >= 0 ? engine_entity_player_of(g.selfSlot) : 0;
    return p && g_multi ? &a->by[p] : (p > 1 ? nullptr : &a->all);
}
extern "C" int engine_action_state(const char* name, int p, int which) {
    const InputAction::State* s = act_state(name, p);
    if (!s) return 0;
    return which == 0 ? s->down : (which == 1 ? s->down && !s->was : !s->down && s->was);
}
extern "C" float engine_player_action_strength(const char* name, int p) { const InputAction::State* s = act_state(name, p); return s ? s->strength : 0.f; }
extern "C" int engine_action_down(const char* name) { return engine_action_state(name, 0, 0); }
extern "C" int engine_action_pressed(const char* name) { return engine_action_state(name, 0, 1); }
extern "C" int engine_action_released(const char* name) { return engine_action_state(name, 0, 2); }
extern "C" float engine_action_strength(const char* name) { return engine_player_action_strength(name, 0); }

/* The control to show for an action: "Space", "A", "..." while it waits for a new one. */
extern "C" const char* engine_action_text(const char* name, int pad) {
    static std::string r;
    r.clear();
    const InputAction* a = act_named(name);
    if (!a) return r.c_str();
    if (g_actListen == 1 && a == &g_actions[g_actListenAt] && (pad != 0) == (g_actListenPad == 1)) r = "...";
    else if (!pad && input_scope() == 3) { if (const int vk = act_right_key(*a)) r = act_key_name(vk); }
    else for (const std::string& t : a->use) if (act_is_pad(t) == (pad != 0)) { r = act_token_name(t, false); break; }
    return r.c_str();
}
extern "C" int engine_action_rebind(const char* name, int pad) {
    const InputAction* a = act_named(name);
    if (!a || !g_actPlay) return 0;
    if (pad) {
        bool any = false;
        for (int i = 0; i < kPadMax; ++i) any |= engine_pad_connected(i) != 0;
        if (!any) return 0;
    }
    g_actListen = 1;
    g_actListenAt = (int)(a - g_actions.data());
    g_actListenPad = pad ? 1 : 0;
    g_actListenReady = false;
    return 1;
}
extern "C" int engine_action_rebinding() { return g_actListen == 1 ? 1 : 0; }
extern "C" void engine_action_listen_cancel() { if (g_actListen) act_listen_end(); }
extern "C" void engine_action_reset_player() {
    for (InputAction& a : g_actions) a.use = a.own;
    act_player_save();
}
extern "C" int engine_action_count() { return (int)g_actions.size(); }
extern "C" const char* engine_action_name(int i) { return i >= 0 && i < (int)g_actions.size() ? g_actions[i].name.c_str() : ""; }

/* --- the project's list, for the editor --- */
extern "C" int engine_action_add(const char* name) {
    std::string n = act_clean(name);
    if (n.empty()) {
        n = "Action";
        for (int k = 2; act_find(n) >= 0; ++k) n = "Action " + std::to_string(k);
    }
    if (!g.projLoaded || act_find(n) >= 0 || (int)g_actions.size() >= kActMax) return -1;
    InputAction a;
    a.name = n;
    g_actions.push_back(a);
    act_save_project();
    return (int)g_actions.size() - 1;
}
extern "C" int engine_action_rename(int i, const char* name) {
    const std::string n = act_clean(name);
    if (i < 0 || i >= (int)g_actions.size() || n.empty()) return 0;
    const int had = act_find(n);
    if (had >= 0 && had != i) return 0;
    if (g_actions[i].name == n) return 1;
    g_actions[i].name = n;
    act_save_project();
    return 1;
}
extern "C" void engine_action_remove(int i) {
    if (i < 0 || i >= (int)g_actions.size()) return;
    g_actListen = 0;
    g_actions.erase(g_actions.begin() + i);
    act_save_project();
}
extern "C" void engine_action_restore() {
    g_actListen = 0;
    act_parse(kActDefaults);
    act_save_project();
}
extern "C" int engine_action_bind_count(int i) { return i >= 0 && i < (int)g_actions.size() ? (int)g_actions[i].own.size() : 0; }
extern "C" const char* engine_action_bind_name(int i, int k) {
    static std::string r;
    r = k >= 0 && k < engine_action_bind_count(i) ? act_token_name(g_actions[i].own[k], true) : "";
    return r.c_str();
}
extern "C" void engine_action_bind_remove(int i, int k) {
    if (k < 0 || k >= engine_action_bind_count(i)) return;
    g_actions[i].own.erase(g_actions[i].own.begin() + k);
    g_actions[i].use = g_actions[i].own;
    act_save_project();
}
/* The next key, click or gamepad press is added to action i (Escape: none). */
extern "C" void engine_action_listen(int i) {
    if (i < 0 || i >= (int)g_actions.size() || engine_action_bind_count(i) >= kActBindMax) return;
    g_actListen = 2;
    g_actListenAt = i;
    g_actListenPad = 2;
    g_actListenReady = false;
}
extern "C" int engine_action_listening() { return g_actListen == 2 ? g_actListenAt : -1; }
/* Sets everything an action has: "Space, Pad A" or "key:32, pad:0". 0 and no
   change when one of them means nothing. */
extern "C" int engine_action_set_binds(int i, const char* list) {
    if (i < 0 || i >= (int)g_actions.size()) return 0;
    std::vector<std::string> v;
    std::istringstream f(list ? list : "");
    std::string t;
    while (std::getline(f, t, ',')) {
        if (trim_copy(t).empty()) continue;
        t = act_token_from(t);
        if (t.empty()) return 0;
        if (std::find(v.begin(), v.end(), t) == v.end()) v.push_back(t);
    }
    if ((int)v.size() > kActBindMax) return 0;
    g_actions[i].own = g_actions[i].use = v;
    act_save_project();
    return 1;
}
