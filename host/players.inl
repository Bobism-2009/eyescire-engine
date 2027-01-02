// =============================================================================
// Players on one PC: split screen, who has which controls, and joining.
//
// An object can belong to a player (Details > Player, 1 to 4). That does:
//   - a camera: the player's part of the screen. When the scene has cameras
//     for two or more players, the screen splits. The main camera is player
//     1's when no other camera is.
//   - anything else: its script and blueprint hear only that player's keys,
//     mouse and gamepad, get that player's camera as the main camera, and
//     have values of their own (a second copy of the script's library, see
//     player_script). So a copy of a character with its camera is a second
//     player, without a change to the script.
//   - an interface element: shown in that player's part of the screen.
// Children belong to the same player as their parent.
//
// A player who has not joined is not there: their objects are put aside
// (parked: kept in their slot, but not active) until they join.
//
// Devices: 0 none yet, 1 keyboard and mouse, 2 the left side of the keyboard
// with the mouse, 3 the right side (arrows, Enter, number pad), 4..7 gamepads.
// The first button pressed on one gives it to the next player without.
//
// 3D scenes only; a scene with cameras for fewer than two players has none
// of this (g_multi is false) and every script hears everything.
// =============================================================================

namespace {

const int kPlayerMax = 4;
enum { kDevNone = 0, kDevKeys = 1, kDevLeft = 2, kDevRight = 3, kDevPad = 4 };

struct PlayerState {
    bool in = false;
    bool now = false, soon = false;    /* joined this frame / is to be told next frame */
    bool quiet = false;                /* the press that joined is still held */
    int dev = kDevNone;
};
PlayerState g_player[kPlayerMax + 1];
int g_playerMask = 0;                  /* bit p: the scene has a camera for player p */
bool g_playerPark = false;             /* somebody left: put their objects aside */
const int kPlayerSetCount = 3;
const int kPlayerDef[kPlayerSetCount] = { 0, 0, 1 };
int g_playerSet[kPlayerSetCount] = { 0, 0, 1 };   /* join by pressing a button, two views one above the other, share the keyboard */

bool player_slot_used(const Entity& e) { return e.active || e.parked; }

/* The player an object or its nearest ancestor with a number belongs to, or 0. */
int player_of(int slot) {
    for (int guard = 0; slot >= 0 && slot < (int)g.entities.size() && player_slot_used(g.entities[slot]) && guard < 64; ++guard) {
        if (g.entities[slot].player > 0) return g.entities[slot].player;
        slot = g.entities[slot].parentSlot;
    }
    return 0;
}

bool player_is_camera(const Entity& e) { return e.isCamera || e.kind == "camera"; }

/* The camera of a player: one with their number, or for player 1 the main one. */
int player_camera(int p) {
    int main = -1;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || !player_is_camera(e)) continue;
        const int of = player_of(s);
        if (of == p && entity_shown(s)) return s;
        if (of == 0 && e.isCamera && main < 0) main = s;
    }
    return p == 1 ? main : -1;
}

void player_scan() {
    g_playerMask = 0;
    bool main = false;
    if (g_actPlay && g.render3d)
        for (int s = 0; s < (int)g.entities.size(); ++s) {
            const Entity& e = g.entities[s];
            if (!player_slot_used(e) || !player_is_camera(e)) continue;
            const int p = player_of(s);
            if (p) g_playerMask |= 1 << p;
            else if (e.isCamera) main = true;
        }
    if (main) g_playerMask |= 2;
    g_multi = (g_playerMask & (g_playerMask - 1)) != 0;
}

/* Objects of players who are not in the game are put aside, the others are back. */
void player_park() {
    bool any = false;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        Entity& e = g.entities[s];
        if (!player_slot_used(e)) continue;
        const int p = player_of(s);
        const bool out = g_multi && p > 0 && !g_player[p].in;
        if (out == e.parked) continue;
        any = true;
        if (out) {
            jolt_destroy_body(e);
            e.parked = true;
            e.active = false;
        } else {
            e.parked = false;
            e.active = true;
            ++g.entities.names;
            jolt_rebuild_body(s);
        }
    }
    if (any) r3d::ent_maps_invalidate();
    g_playerPark = false;
}

/* Keys of the right side of a keyboard, for the second of two players on it. */
bool key_on_right(int vk) {
    return vk == 13 || (vk >= 33 && vk <= 40) || vk == 45 || vk == 46 || (vk >= 96 && vk <= 111) || vk == 161 || vk == 163
        || (vk >= 186 && vk <= 191) || (vk >= 219 && vk <= 222);
}
int player_free() {
    for (int p = 1; p <= kPlayerMax; ++p) if ((g_playerMask >> p & 1) && g_player[p].in && g_player[p].dev == kDevNone) return p;
    return 0;
}
int player_out() {
    for (int p = 1; p <= kPlayerMax; ++p) if ((g_playerMask >> p & 1) && !g_player[p].in) return p;
    return 0;
}
int player_with(int dev) {
    for (int p = 1; p <= kPlayerMax; ++p) if (g_player[p].in && g_player[p].dev == dev) return p;
    return 0;
}

void player_enter(int p, bool at_once) {
    PlayerState& s = g_player[p];
    if (s.in) return;
    s = PlayerState{};
    s.in = true;
    (at_once ? s.now : s.soon) = true;
    player_park();
}

/* A button was pressed on a device nobody has. */
int player_claim(int dev, bool may_join) {
    int p = player_free();
    if (!p && may_join) {
        p = player_out();
        if (p) { player_enter(p, true); g_player[p].quiet = true; }
    }
    if (!p) return 0;
    g_player[p].dev = dev;
    return p;
}

bool player_dev_still(int dev) {
    if (dev >= kDevPad) {
        for (int b = 0; b < kPadButtons; ++b) if (engine_pad_down(dev - kDevPad, b)) return false;
        return true;
    }
    for (int i = 5; i < 256; ++i) if (g.keyDown[i] && (dev == kDevKeys || key_on_right(i) == (dev == kDevRight))) return false;
    return dev == kDevRight || !(g.mouseDown[0] || g.mouseDown[1] || g.mouseDown[2]);
}

void player_devices() {
    for (int i = 0; i < kPadMax; ++i) {
        if (!engine_pad_connected(i) || player_with(kDevPad + i)) continue;
        bool press = false, stick = false;
        for (int b = 0; b < kPadButtons; ++b) press = press || engine_pad_pressed(i, b);
        for (int a = 0; a < 6; ++a) stick = stick || std::fabs(engine_pad_axis(i, a)) >= 0.5f;
        if (press || stick) player_claim(kDevPad + i, press);   /* a stick alone may drift: it lets nobody in */
    }
    const int keys = player_with(kDevKeys);
    if (!keys && !player_with(kDevLeft) && !player_with(kDevRight)) {
        bool press = g.mousePressed[0] || g.mousePressed[1] || g.mousePressed[2];
        for (int vk = 8; vk < 160 && !press; ++vk)   /* not Alt, Esc, the Windows and the F keys */
            press = g.keyPressed[vk] && vk != 18 && vk != 27 && !(vk >= 91 && vk <= 93) && !(vk >= 112 && vk <= 135);
        if (press) player_claim(kDevKeys, true);
    } else if (keys && g_playerSet[2] && g.keyPressed[13]) {   /* Enter: a second player on the keyboard */
        if (player_claim(kDevRight, true)) g_player[keys].dev = kDevLeft;
    }
}

/* Whose controls the running script hears: a device, or -1 for all of them. */
int input_scope_now() {
    if (!active_slot(g.selfSlot)) return -1;
    const int p = player_of(g.selfSlot);
    if (!p) return -1;
    return player_scope(p);
}

}  // namespace

/* What the right side does for the usual actions when a project gives them no key there. */
static int key_right_for(const std::string& action) {
    static const struct { const char* name; int vk; } k[] = {
        { "Left", 37 }, { "Right", 39 }, { "Forward", 38 }, { "Back", 40 }, { "Jump", 13 }, { "Use", 191 }, { "Attack", 190 }, { "Run", 161 },
    };
    for (const auto& a : k) if (eq_i(action, a.name)) return a.vk;
    return 0;
}

static int player_scope(int p) { return g_player[p].in && !g_player[p].quiet ? g_player[p].dev : 0; }
static int input_scope() { return g_multi && g.selfSlot >= 0 ? input_scope_now() : -1; }

/* The key to look at for a script that asks for vk, or 0 when it is not its player's.
   Shift and Ctrl are on both sides. */
static int input_key(int vk, int scope) {
    if (scope == -1 || scope == kDevKeys) return vk;
    if (scope != kDevLeft && scope != kDevRight) return 0;
    if (vk == 16) return scope == kDevLeft ? 160 : 161;
    if (vk == 17) return scope == kDevLeft ? 162 : 163;
    return key_on_right(vk) == (scope == kDevRight) ? vk : 0;
}

/* The number a running script's library needs a copy for: players 2 to 4. */
static int script_player() {
    if (!g_multi || !active_slot(g.selfSlot)) return 0;
    const int p = player_of(g.selfSlot);
    return p > 1 ? p : 0;
}

/* -1: not split, so the usual main camera. */
static int players_main_camera() {
    if (!g_multi) return -1;
    const int p = g.selfSlot >= 0 ? player_of(g.selfSlot) : 0;
    if (p && g_player[p].in) { const int c = player_camera(p); if (c >= 0) return c; }
    for (int i = 1; i <= kPlayerMax; ++i) if (g_player[i].in) { const int c = player_camera(i); if (c >= 0) return c; }
    return -1;
}

/* After input was read, before the actions are. */
static void players_tick() {
    if (!g_actPlay) return;
    for (PlayerState& s : g_player) { s.now = s.soon; s.soon = false; }
    player_scan();
    if (g_playerPark) player_park();
    if (!g_multi) return;
    player_devices();
    for (PlayerState& s : g_player) if (s.quiet && player_dev_still(s.dev)) s.quiet = false;
}

/* A scene was loaded, or Play began. Who is in stays in, with their device. */
static void players_scene() {
    player_scan();
    if (!g_actPlay) return;
    if (g_multi) {
        bool any = false;
        for (int p = 1; p <= kPlayerMax; ++p) {
            if (!(g_playerMask >> p & 1)) continue;
            if (!g_playerSet[0]) g_player[p].in = true;
            any = any || g_player[p].in;
        }
        for (int p = 1; p <= kPlayerMax && !any; ++p) if (g_playerMask >> p & 1) { g_player[p].in = true; any = true; }   /* somebody has to be looked at */
    }
    player_park();
}

static void players_play_hook(bool on) {
    for (PlayerState& s : g_player) s = PlayerState{};
    g_multi = false;
    g_playerMask = 0;
    if (on) players_scene();
}

static void players_settings_reset() { for (int i = 0; i < kPlayerSetCount; ++i) g_playerSet[i] = kPlayerDef[i]; }
static void players_settings_save(std::ostream& f) {
    bool same = true;
    for (int i = 0; i < kPlayerSetCount; ++i) same = same && g_playerSet[i] == kPlayerDef[i];
    if (!same) f << "PLAYERS " << g_playerSet[0] << " " << g_playerSet[1] << " " << g_playerSet[2] << "\n";
}
static bool players_settings_line(const std::string& line) {
    if (line.rfind("PLAYERS ", 0) != 0) return false;
    std::istringstream f(line.substr(8));
    for (int i = 0, v; i < kPlayerSetCount && f >> v; ++i) g_playerSet[i] = v ? 1 : 0;
    return true;
}

/* --- the parts of the screen --- */

static int split_list(int* who) {
    int n = 0;
    if (g_multi) for (int p = 1; p <= kPlayerMax; ++p) if (g_player[p].in && player_camera(p) >= 0) who[n++] = p;
    return n;
}
/* The cameras to hear from: none when the usual main camera does. */
static int sfx_players(int cams[4]) {
    int n = 0;
    if (g_multi) for (int p = 1; p <= kPlayerMax; ++p) { const int c = g_player[p].in ? player_camera(p) : -1; if (c >= 0) cams[n++] = c; }
    return n;
}
/* How many parts the screen has: 2 to 4, or 1 when it is not split. */
extern "C" int engine_split_count() {
    int who[kPlayerMax];
    return std::max(1, split_list(who));
}
extern "C" int engine_split_player(int i) {
    int who[kPlayerMax];
    return i >= 0 && i < split_list(who) ? who[i] : 0;
}
/* A part of a view of w by h: 0 x, 1 y, 2 w, 3 h. All parts are the same size;
   with three players the last quarter stays empty. */
extern "C" int engine_split_rect(int i, int which, int w, int h) {
    const int n = engine_split_count();
    const int gap = 4;
    if (n < 2) return which == 2 ? w : (which == 3 ? h : 0);
    const bool across = n > 2 || !g_playerSet[1], down = n > 2 || g_playerSet[1];
    const int pw = across ? (w - gap) / 2 : w, ph = down ? (h - gap) / 2 : h;
    const int cx = across ? (n == 2 ? i : i % 2) : 0, cy = down ? (n == 2 ? i : i / 2) : 0;
    if (which == 0) return cx ? w - pw : 0;
    if (which == 1) return cy ? h - ph : 0;
    return which == 2 ? pw : ph;
}

/* --- for scripts and the editor --- */

extern "C" int engine_entity_player(int s) { return active_slot(s) ? g.entities[s].player : 0; }
extern "C" void engine_entity_set_player(int s, int p) {
    if (!active_slot(s)) return;
    g.entities[s].player = std::clamp(p, 0, kPlayerMax);
    if (g_actPlay) { player_scan(); g_playerPark = true; }
}
/* With the parent's when it has none of its own. */
extern "C" int engine_entity_player_of(int s) { return player_of(s); }
extern "C" int engine_player_setting(int which) { return which >= 0 && which < kPlayerSetCount ? g_playerSet[which] : 0; }
extern "C" void engine_player_set_setting(int which, int v) { if (which >= 0 && which < kPlayerSetCount) g_playerSet[which] = v ? 1 : 0; }
extern "C" int engine_player_in(int p) {
    if (!g_multi) return g_actPlay && p == 1 ? 1 : 0;
    return p >= 1 && p <= kPlayerMax && (g_playerMask >> p & 1) && g_player[p].in ? 1 : 0;
}
extern "C" int engine_player_now(int p) { return engine_player_in(p) && g_player[p].now ? 1 : 0; }
extern "C" int engine_player_count() {
    int n = 0;
    for (int p = 1; p <= kPlayerMax; ++p) n += engine_player_in(p);
    return n;
}
extern "C" int engine_player_max() {
    int n = 0;
    for (int p = 1; p <= kPlayerMax; ++p) n += g_playerMask >> p & 1;
    return std::max(1, n);
}
/* Lets the next one in. Their number, or 0 when the scene has no more. */
extern "C" int engine_player_add() {
    const int p = g_actPlay && g_multi ? player_out() : 0;
    if (p) player_enter(p, false);
    return p;
}
/* The last one cannot leave. Their objects go at the start of the next frame. */
extern "C" int engine_player_remove(int p) {
    if (!g_multi || !engine_player_in(p) || engine_player_count() < 2) return 0;
    const int dev = g_player[p].dev;
    g_player[p] = PlayerState{};
    if (dev == kDevLeft || dev == kDevRight) {   /* the other one has the whole keyboard again */
        const int o = player_with(dev == kDevLeft ? kDevRight : kDevLeft);
        if (o) g_player[o].dev = kDevKeys;
    }
    g_playerPark = true;
    return 1;
}
extern "C" int engine_player_device(int p) { return engine_player_in(p) ? g_player[p].dev : 0; }
/* Whoever had the device is without one. */
extern "C" int engine_player_set_device(int p, int dev) {
    if (!g_multi || !engine_player_in(p) || dev < 0 || dev >= kDevPad + kPadMax) return 0;
    for (int o = 1; dev && o <= kPlayerMax; ++o) {
        if (o == p || !g_player[o].in) continue;
        const int had = g_player[o].dev;
        const bool keys = dev <= kDevRight && had >= kDevKeys && had <= kDevRight;
        if (had == dev || (keys && (dev == kDevKeys || had == kDevKeys))) g_player[o].dev = kDevNone;
    }
    g_player[p].dev = dev;
    return 1;
}
extern "C" int engine_player_camera(int p) { return g_multi && p >= 1 && p <= kPlayerMax ? player_camera(p) : engine_find_main_camera(); }

/* --- scripts: a library of their own for players 2 to 4 --- */

struct PlayerLib { int handle = 0; std::string temp; };
static std::unordered_map<long long, PlayerLib> g_playerLibs;   /* library and player */

static std::string lib_path_of(int handle) {
    for (const auto& kv : g.dllByPath) if (kv.second == handle) return kv.first;
    return "";
}

/* The copy of a script's library that player p's objects run, so they do not
   share its values with player 1. The script's own script_init runs in it once. */
static int player_script(int handle, int p) {
    const long long key = (long long)handle * 8 + p;
    auto it = g_playerLibs.find(key);
    if (it != g_playerLibs.end()) return it->second.handle;
    PlayerLib lib;
    lib.handle = handle;              /* when it cannot be copied, they share */
    const std::string path = lib_path_of(handle);
    DllEntry entry;
#ifdef _WIN32
    if (content_is_encrypted(path)) {
        std::vector<uint8_t> bytes = content_read_bytes(path);
        if (!bytes.empty()) {
            entry.mem = mem_module::load(bytes.data(), bytes.size());
            content_crypt::wipe(bytes.data(), bytes.size());
        }
    }
#endif
    if (!entry.mem && !path.empty() && !content_is_encrypted(path)) {
        static int serial = 0;
#ifdef _WIN32
        const int pid = (int)GetCurrentProcessId();
#else
        const int pid = (int)getpid();
#endif
        std::error_code ec;
        if (serial == 0) {   /* what a game that was ended from outside left behind */
            const std::string mine = "_" + std::to_string(pid) + "_";
            std::vector<fs::path> old;
            for (fs::directory_iterator it(fs::temp_directory_path(ec), ec), end; !ec && it != end; it.increment(ec)) {
                const std::string name = it->path().filename().string();
                if (name.rfind("eyescire_p", 0) == 0 && it->path().extension() == kScriptBinExt && name.find(mine) == std::string::npos) old.push_back(it->path());
            }
            for (const fs::path& p2 : old) fs::remove(p2, ec);   /* one in use stays on Windows, and does not need its file on Linux */
            ec.clear();
        }
        fs::path to = fs::temp_directory_path(ec) / ("eyescire_p" + std::to_string(p) + "_" + std::to_string(pid) + "_"
                                                     + std::to_string(++serial) + kScriptBinExt);
        fs::copy_file(path, to, fs::copy_options::overwrite_existing, ec);
        if (!ec) {
            lib.temp = to.string();
            entry.real = LoadLibraryA(lib.temp.c_str());
            if (!entry.real) { fs::remove(to, ec); lib.temp.clear(); }
        }
    }
    if (entry.mem || entry.real) {
        lib.handle = g.nextDllHandle++;
        g.dlls[lib.handle] = entry;
        engine_content_guard_watch(dll_entry_base(entry));
    } else engine_log(("[players] player " + std::to_string(p) + " shares the values of " + fs::path(path).filename().string()).c_str());
    g_playerLibs[key] = lib;
    if (lib.handle != handle) {
        const int self = g.selfSlot, trust = g_ext_tls_trust;
        g.selfSlot = -1;
        engine_dll_call(lib.handle, "script_init");
        g.selfSlot = self;
        g_ext_tls_trust = trust;
    }
    return lib.handle;
}

/* A library is unloaded: so are its copies. -1 for all that are left. */
static void player_scripts_drop(int handle) {
    for (auto it = g_playerLibs.begin(); it != g_playerLibs.end(); ) {
        if (handle >= 0 && it->first / 8 != handle) { ++it; continue; }
        const PlayerLib lib = it->second;
        const int of = (int)(it->first / 8);
        it = g_playerLibs.erase(it);
        if (lib.handle != of) {
            auto d = g.dlls.find(lib.handle);
            if (d != g.dlls.end()) {
                engine_content_guard_unwatch(dll_entry_base(d->second));
                dll_entry_free(d->second);
                g.dlls.erase(d);
            }
        }
        std::error_code ec;
        if (!lib.temp.empty()) fs::remove(lib.temp, ec);
    }
}
