// =============================================================================
// Saved games and player settings.
//
// A game keeps named values (save_set) in memory; save_game writes them to a
// numbered save together with the scene and every object that has "Keep in
// saves" on: where it is, how it looks, how it moves, the values and the
// state of its blueprint, and whether it is gone. load_game brings all of that
// back. Settings (setting_set) belong to the player, not to one save.
//
// Files: %LOCALAPPDATA%\Eyescire\saves\<game>\save<N>.sav and settings.sav, or
// $XDG_DATA_HOME/eyescire/saves on Linux. Lines of tab separated text; a file
// without its END line is broken, and the copy before it (.bak) is used.
// =============================================================================

namespace {

struct SaveVal { bool text = false; double n = 0; std::string s; };
typedef std::map<std::string, SaveVal> SaveVals;

SaveVals g_saveVals;       /* this playthrough */
SaveVals g_saveSettings;   /* the player */
bool g_saveSettingsDirty = false;
double g_saveSettingsAt = 0;
std::vector<int> g_saveTracked;      /* ids of kept objects the scene started with */

struct SaveObj {
    int id = 0;
    std::string kind, text;
    double pos[3] = {};
    int rx = 0, ry = 0, rz = 0, w = 0, h = 0, d = 0, vis = 1, r = 0, g = 0, b = 0, a = 255, used = 0, look = 0;
    double yaw = 0, pitch = 0, vel[3] = {};
    int motionOn = 0;
    double motionT = 0, motionRate = 1;
};
struct SaveFile {
    std::string scene;
    long long when = 0;
    double clock = 0;
    SaveVals vals;
    std::vector<SaveObj> objs;
    std::vector<int> gone;
    std::vector<std::array<double, 3>> flow;                /* id, key, value */
    struct Held { int id = 0, at = 0, type = 0; double n = 0; std::string s; };
    std::vector<Held> held;
};
std::unique_ptr<SaveFile> g_savePending;   /* its scene opens once no script is running */

std::string save_esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n";
        else if (c == '\t') o += "\\t";
        else if (c != '\r') o += c;
    }
    return o;
}
std::string save_unesc(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 >= s.size()) { o += s[i]; continue; }
        const char c = s[++i];
        o += c == 'n' ? '\n' : c == 't' ? '\t' : c;
    }
    return o;
}
std::string save_num(double v) {
    char b[40];
    std::snprintf(b, sizeof(b), "%.10g", std::isfinite(v) ? v : 0.0);
    return b;
}
std::vector<std::string> save_split(const std::string& line) {
    std::vector<std::string> p;
    size_t at = 0;
    for (;;) {
        size_t t = line.find('\t', at);
        p.push_back(line.substr(at, t == std::string::npos ? t : t - at));
        if (t == std::string::npos) return p;
        at = t + 1;
    }
}
std::string save_key(const char* name) {
    std::string s = name ? name : "";
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

/* Where this game's files go; made when it is missing. "" when there is none. */
std::string save_dir(bool make) {
    if (!g.projLoaded) return "";
    fs::path base;
#ifdef _WIN32
    const char* local = std::getenv("LOCALAPPDATA");
    if (!local || !*local) return "";
    base = fs::path(local) / "Eyescire" / "saves";
#else
    const char* data = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    if ((!data || !*data) && (!home || !*home)) return "";
    base = (data && *data ? fs::path(data) : fs::path(home) / ".local" / "share") / "eyescire" / "saves";
#endif
    std::string name;
    for (unsigned char c : g.projName) name += (c < 32 || std::strchr("<>:\"/\\|?*", c)) ? '_' : (char)c;
    while (!name.empty() && (name.back() == '.' || name.back() == ' ')) name.pop_back();
    while (!name.empty() && name[0] == ' ') name.erase(0, 1);
    if (name.empty() || name[0] == '.') name = "Game" + name;
    base /= name;
    std::error_code ec;
    if (make) fs::create_directories(base, ec);
    return base.string();
}
std::string save_path(int slot) {
    const std::string dir = save_dir(false);
    return dir.empty() || slot < 0 || slot > 999 ? "" : proj_join(dir, "save" + std::to_string(slot) + ".sav");
}

std::string save_vals_text(const SaveVals& vals) {
    std::string o;
    for (const auto& kv : vals)
        o += (kv.second.text ? "T\t" : "N\t") + save_esc(kv.first) + "\t" + (kv.second.text ? save_esc(kv.second.s) : save_num(kv.second.n)) + "\n";
    return o;
}

bool save_write(const std::string& name, const std::string& body) {
    const std::string dir = save_dir(true);
    if (dir.empty()) return false;
    const std::string path = proj_join(dir, name);
    std::error_code ec;
    if (fs::exists(path, ec)) fs::copy_file(path, path + ".bak", fs::copy_options::overwrite_existing, ec);
    return write_file_safe(path, "EYESCIRE_SAVE 1\n" + body + "END\n");
}

bool save_read_one(const std::string& path, SaveFile& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string line;
    if (!std::getline(in, line) || line.rfind("EYESCIRE_SAVE", 0) != 0) return false;
    auto num = [](const std::vector<std::string>& p, size_t i) {
        const double v = i < p.size() ? std::strtod(p[i].c_str(), nullptr) : 0.0;
        return std::isfinite(v) ? v : 0.0;
    };
    auto whole = [&](const std::vector<std::string>& p, size_t i) { return (int)std::clamp(num(p, i), -2e9, 2e9); };
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "END") return true;
        const std::vector<std::string> p = save_split(line);
        const std::string& k = p[0];
        if (p.size() < 2) continue;
        if (k == "SCENE") out.scene = save_unesc(p[1]);
        else if (k == "TIME") out.when = std::atoll(p[1].c_str());
        else if (k == "CLOCK") out.clock = num(p, 1);
        else if (k == "N" && p.size() > 2) { SaveVal v; v.n = num(p, 2); out.vals[save_unesc(p[1])] = v; }
        else if (k == "T" && p.size() > 2) { SaveVal v; v.text = true; v.s = save_unesc(p[2]); out.vals[save_unesc(p[1])] = v; }
        else if (k == "GONE") out.gone.push_back(whole(p, 1));
        else if (k == "FLOW" && p.size() > 3) out.flow.push_back({ num(p, 1), num(p, 2), num(p, 3) });
        else if (k == "VALUE" && p.size() > 4) {
            SaveFile::Held h;
            h.id = whole(p, 1); h.at = whole(p, 2); h.type = whole(p, 3);
            if (h.type == 3) h.s = save_unesc(p[4]); else h.n = num(p, 4);
            out.held.push_back(h);
        } else if (k == "OBJECT" && p.size() > 28) {
            SaveObj o;
            o.id = whole(p, 1);
            o.kind = save_unesc(p[2]);
            for (int i = 0; i < 3; ++i) { o.pos[i] = num(p, 3 + i); o.vel[i] = num(p, 21 + i); }
            int* f[] = { &o.rx, &o.ry, &o.rz, &o.w, &o.h, &o.d, &o.vis, &o.r, &o.g, &o.b, &o.a, &o.used, &o.look };
            for (int i = 0; i < 13; ++i) *f[i] = whole(p, 6 + i);
            o.yaw = num(p, 19); o.pitch = num(p, 20);
            o.motionOn = whole(p, 24); o.motionT = num(p, 25); o.motionRate = num(p, 26);
            o.text = save_unesc(p[28]);
            out.objs.push_back(o);
        }
    }
    return false;   /* cut short */
}
bool save_read(const std::string& path, SaveFile& out) {
    if (path.empty()) return false;
    if (save_read_one(path, out)) return true;
    std::error_code ec;
    if (!fs::exists(path, ec)) return false;
    out = SaveFile{};
    if (!save_read_one(path + ".bak", out)) return false;
    engine_log("[save] the save was damaged, so the one before it was used");
    return true;
}

void save_track_scene() {
    g_saveTracked.clear();
    for (const Entity& e : g.entities) if (e.active && e.keepSaved) g_saveTracked.push_back(e.id);
}

int save_depth(int s) {
    int n = 0;
    for (int p = g.entities[s].parentSlot; p >= 0 && active_slot(p) && n < 64; p = g.entities[p].parentSlot) ++n;
    return n;
}

void save_settings_flush() {
    if (!g_saveSettingsDirty || !g.projLoaded) return;
    g_saveSettingsDirty = false;
    save_write("settings.sav", save_vals_text(g_saveSettings));
}

/* Puts the kept objects of a scene that was just opened back as they were. */
void save_apply_objects(const SaveFile& f) {
    for (int id : f.gone) {
        const int s = engine_entity_find_by_id(id);
        if (s >= 0 && g.entities[s].keepSaved) engine_entity_destroy(s);
    }
    std::vector<std::pair<int, const SaveObj*>> order;   /* parents first: they take their children along */
    std::unordered_set<int> back;
    for (const SaveObj& o : f.objs) {
        const int s = engine_entity_find_by_id(o.id);
        if (s < 0 || !g.entities[s].keepSaved || g.entities[s].kind != o.kind) continue;
        order.push_back({ s, &o });
        back.insert(o.id);
    }
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return save_depth(a.first) < save_depth(b.first); });
    for (const auto& it : order) {
        const int s = it.first;
        const SaveObj& o = *it.second;
        Entity& e = g.entities[s];
        e.rotX = wrap360(o.rx); e.rotY = wrap360(o.ry); e.rotDeg = wrap360(o.rz);
        e.w = std::max(1, o.w); e.h = std::max(1, o.h); e.depth = std::max(0, o.d);
        e.visible = o.vis != 0;
        e.r = clamp_ch(o.r); e.g = clamp_ch(o.g); e.b = clamp_ch(o.b); e.a = clamp_ch(o.a);
        e.text = o.text;
        e.animTime = o.motionT; e.motionOn = o.motionOn; e.motionRate = (float)o.motionRate;
        if (o.look) engine_entity_set_look(s, (float)o.yaw, (float)o.pitch);
        engine_entity_set_exact(s, (float)o.pos[0], (float)o.pos[1], (float)o.pos[2]);
        if (e.hasBody && engine_physics_active()) {
            physics_rebuild_body(s);   /* its size and turn may have changed */
            if (e.bodyType != 0) engine_entity_set_velocity3(s, (float)o.vel[0], (float)o.vel[1], (float)o.vel[2]);
        }
        if (o.used) zone_restore_used(e.id);
    }
    /* The blueprint goes on where it was: On Start does not run again. */
    for (const auto& v : f.flow) if (back.count((int)v[0])) g_bpState[(int)v[0]][(int)v[1]] = (float)v[2];
    for (const auto& v : f.flow) if (back.count((int)v[0])) g_bpState[(int)v[0]][-8] = 1.f;   /* see bp_begin */
    for (const SaveFile::Held& h : f.held) {
        if (!back.count(h.id) || h.at < 0 || h.at > 31) continue;
        std::vector<BpHeld>& vec = g_bpHeld[h.id];
        if ((int)vec.size() <= h.at) vec.resize(h.at + 1);
        BpHeld& b = vec[h.at];
        if (h.type == 1) { b.hasB = true; b.b = h.n != 0; }
        else if (h.type == 2) { b.hasF = true; b.f = (float)h.n; }
        else if (h.type == 3) { b.hasS = true; b.s = h.s; }
    }
    if (f.clock > 0) g_bpClockStart = engine_now_ms() - f.clock;   /* waits and timers count on from there */
}

}  // namespace

static void save_play_hook(bool on) {
    save_settings_flush();
    g_savePending.reset();
    g_saveVals.clear();
    if (!on) return;
    SaveFile f;
    g_saveSettings.clear();
    if (save_read(proj_join(save_dir(false), "settings.sav"), f)) g_saveSettings = f.vals;
    save_track_scene();
}
static void save_scene_hook() { save_track_scene(); }
static void save_quit_hook() { save_settings_flush(); }

/* Between frames, when no script is running. */
static void save_step_hook() {
    if (g_saveSettingsDirty && engine_now_ms() - g_saveSettingsAt > 700.0) save_settings_flush();
    if (!g_savePending) return;
    std::unique_ptr<SaveFile> f = std::move(g_savePending);
    if (engine_scene_load(proj_join(g.projRoot, f->scene).c_str())) save_apply_objects(*f);
}

static void save_val_set(SaveVals& in, const char* name, const SaveVal& v) {
    const std::string k = save_key(name);
    if (!k.empty()) in[k] = v;
}
static const SaveVal* save_val_get(const SaveVals& in, const char* name) {
    auto it = in.find(save_key(name));
    return it == in.end() ? nullptr : &it->second;
}
static double save_as_number(const SaveVal* v, double none) {
    if (!v) return none;
    return v->text ? std::strtod(v->s.c_str(), nullptr) : v->n;
}
static const char* save_as_text(const SaveVal* v, const char* none) {
    static std::string r;
    r = !v ? (none ? none : "") : v->text ? v->s : save_num(v->n);
    return r.c_str();
}

/* where: 0 this playthrough, 1 the player's settings */
extern "C" void engine_save_value(int where, const char* name, double v) {
    if (!std::isfinite(v)) v = 0;
    const SaveVal* had = where ? save_val_get(g_saveSettings, name) : nullptr;
    if (had && !had->text && had->n == v) return;
    SaveVal x; x.n = v;
    save_val_set(where ? g_saveSettings : g_saveVals, name, x);
    if (where) { if (!g_saveSettingsDirty) g_saveSettingsAt = engine_now_ms(); g_saveSettingsDirty = true; }
}
extern "C" void engine_save_value_text(int where, const char* name, const char* v) {
    const SaveVal* had = where ? save_val_get(g_saveSettings, name) : nullptr;
    if (had && had->text && v && had->s == v) return;
    SaveVal x; x.text = true; x.s = v ? v : "";
    save_val_set(where ? g_saveSettings : g_saveVals, name, x);
    if (where) { if (!g_saveSettingsDirty) g_saveSettingsAt = engine_now_ms(); g_saveSettingsDirty = true; }
}
extern "C" double engine_saved_value(int where, const char* name, double none) {
    return save_as_number(save_val_get(where ? g_saveSettings : g_saveVals, name), none);
}
extern "C" const char* engine_saved_value_text(int where, const char* name, const char* none) {
    return save_as_text(save_val_get(where ? g_saveSettings : g_saveVals, name), none);
}
extern "C" int engine_save_has(const char* name) { return save_val_get(g_saveVals, name) ? 1 : 0; }
extern "C" void engine_save_remove(const char* name) { g_saveVals.erase(save_key(name)); }
extern "C" void engine_save_clear() { g_saveVals.clear(); }

extern "C" int engine_save_game(int slot) {
    if (!g.projLoaded || slot < 0 || slot > 999) return 0;
    if (g_savePending) return 0;   /* another save is just being loaded */
    std::string o;
    if (g.projActiveScene >= 0 && g.projActiveScene < (int)g.projScenes.size())
        o += "SCENE\t" + save_esc(g.projScenes[g.projActiveScene]) + "\n";
    o += "TIME\t" + std::to_string((long long)std::time(nullptr)) + "\n";
    o += "CLOCK\t" + save_num(engine_bp_clock_ms()) + "\n";
    o += save_vals_text(g_saveVals);
    for (int id : g_saveTracked) if (engine_entity_find_by_id(id) < 0) o += "GONE\t" + std::to_string(id) + "\n";
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& live = g.entities[s];
        if (!live.active || !live.keepSaved) continue;
        double at[3];
        for (int i = 0; i < 3; ++i) at[i] = engine_entity_exact(s, i);
        Entity bare;
        if (live.poseOn) {   /* its keyframes are added to where it really is */
            bare = live;
            pose_off(bare);
            at[0] = bare.x; at[1] = bare.y; at[2] = bare.z;
        }
        const Entity& e = live.poseOn ? bare : live;
        o += "OBJECT\t" + std::to_string(e.id) + "\t" + save_esc(e.kind);
        for (double v : at) o += "\t" + save_num(v);
        for (int v : { e.rotX, e.rotY, e.rotDeg, e.w, e.h, e.depth, e.visible ? 1 : 0, e.r, e.g, e.b, e.a, zone_used(e.id) ? 1 : 0, e.lookFine ? 1 : 0 })
            o += "\t" + std::to_string(v);
        const bool moves = e.hasBody && e.bodyType != 0 && engine_physics_active();
        for (double v : { (double)e.lookYaw, (double)e.lookPitch, moves ? (double)engine_entity_velocity_x(s) : 0.0,
                          moves ? (double)engine_entity_velocity_y(s) : 0.0, moves ? (double)engine_entity_velocity_z(s) : 0.0 })
            o += "\t" + save_num(v);
        o += "\t" + std::to_string(e.motionOn) + "\t" + save_num(e.animTime) + "\t" + save_num(e.motionRate) + "\t0\t" + save_esc(e.text) + "\n";
        auto st = g_bpState.find(e.id);
        if (st != g_bpState.end())
            for (const auto& kv : st->second)
                o += "FLOW\t" + std::to_string(e.id) + "\t" + std::to_string(kv.first) + "\t" + save_num(kv.second) + "\n";
        auto hv = g_bpHeld.find(e.id);
        if (hv == g_bpHeld.end()) continue;
        for (size_t i = 0; i < hv->second.size(); ++i) {
            const BpHeld& h = hv->second[i];
            const std::string head = "VALUE\t" + std::to_string(e.id) + "\t" + std::to_string(i) + "\t";
            if (h.hasB) o += head + "1\t" + std::to_string(h.b) + "\n";
            if (h.hasF) o += head + "2\t" + save_num(h.f) + "\n";
            if (h.hasS) o += head + "3\t" + save_esc(h.s) + "\n";
        }
    }
    save_settings_flush();
    return save_write("save" + std::to_string(slot) + ".sav", o) ? 1 : 0;
}

/* The values are there at once; its scene opens at the end of the frame. */
extern "C" int engine_load_game(int slot) {
    std::unique_ptr<SaveFile> f(new SaveFile);
    if (!save_read(save_path(slot), *f)) return 0;
    if (!f->scene.empty()) {
        if (std::find(g.projScenes.begin(), g.projScenes.end(), f->scene) == g.projScenes.end()) {
            engine_log(("[save] this save is in " + f->scene + ", which the game no longer has").c_str());
            return 0;
        }
    }
    g_saveVals = f->vals;
    if (!f->scene.empty()) g_savePending = std::move(f);
    return 1;
}

extern "C" int engine_save_exists(int slot) {
    std::error_code ec;
    const std::string p = save_path(slot);
    return !p.empty() && fs::exists(p, ec) ? 1 : 0;
}
extern "C" void engine_save_delete(int slot) {
    const std::string p = save_path(slot);
    if (p.empty()) return;
    std::error_code ec;
    fs::remove(p, ec);
    fs::remove(p + ".bak", ec);
}
/* which: 0 when it was made, 1 its scene */
extern "C" const char* engine_save_info(int slot, int which) {
    static std::string r;
    r.clear();
    if (!engine_save_exists(slot)) return r.c_str();
    SaveFile f;
    if (!save_read(save_path(slot), f)) return r.c_str();
    if (which == 1) r = f.scene;
    else if (f.when > 0) {
        const std::time_t t = (std::time_t)f.when;
        char b[64] = "";
        if (const std::tm* tm = std::localtime(&t)) std::strftime(b, sizeof(b), "%Y-%m-%d %H:%M", tm);
        r = b;
    }
    return r.c_str();
}

/* For the editor. */
extern "C" const char* engine_save_folder() {
    static std::string r;
    r = save_dir(true);
    return r.c_str();
}
extern "C" int engine_save_delete_all() {
    const std::string dir = save_dir(false);
    if (dir.empty()) return 0;
    int n = 0;
    std::error_code ec;
    for (const auto& f : fs::directory_iterator(dir, ec)) {
        const std::string name = f.path().filename().string();
        const bool ours = name.size() > 4 && (ends_with(name, ".sav") || ends_with(name, ".sav.bak"));
        std::error_code e2;
        if (ours && fs::remove(f.path(), e2) && ends_with(name, ".sav")) ++n;
        if (name == "controls.cfg") fs::remove(f.path(), e2);   /* actions.inl */
    }
    g_saveSettings.clear();
    g_saveSettingsDirty = false;
    return n;
}

extern "C" int engine_entity_keep_saved(int s) { return active_slot(s) ? g.entities[s].keepSaved : 0; }
extern "C" void engine_entity_set_keep_saved(int s, int on) { if (active_slot(s)) g.entities[s].keepSaved = on != 0; }
