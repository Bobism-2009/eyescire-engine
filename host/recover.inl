// Crash recovery and closing the window with unsaved work.
//
// While a project is open the editor keeps a copy of whatever is not saved yet:
// the scene, and the script or blueprint that is open. The copies never touch
// the project. They live in the editor's own data folder:
//
//   recovery/<session>.lock     held open for as long as that editor runs
//   recovery/<session>/scene    the scene, if it differs from its file
//   recovery/<session>/code     the open script or blueprint, if unsaved
//   recovery/replaced/          files as they were before a restore
//
// A copy goes away when its file is saved and when the editor closes normally,
// so one whose lock nobody holds was left by an editor that crashed.
//
// Each copy starts with six lines: a mark, project folder, project name, kind
// (scene, script, blueprint), the file it belongs to, and when it was made.
//
// Nothing here runs in an exported game: only the editor calls recover_start.

#ifdef _WIN32
#include <io.h>
#endif

namespace {

const char* const kRecMark = "EYESCIRE RECOVERY 1";
const int kRecKeepDays = 30;

struct RecLock {
#ifdef _WIN32
    HANDLE h = INVALID_HANDLE_VALUE;
    bool held() const { return h != INVALID_HANDLE_VALUE; }
#else
    int fd = -1;
    bool held() const { return fd >= 0; }
#endif
    std::string path;
};

/* False while another editor holds it. The system lets go of it by itself when
   that editor is gone, however it ended. */
bool rec_lock(RecLock& l, const std::string& path) {
#ifdef _WIN32
    l.h = CreateFileW(fs::path(path).c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
#else
    l.fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    struct flock f{};
    f.l_type = F_WRLCK;
    f.l_whence = SEEK_SET;
    if (l.fd >= 0 && fcntl(l.fd, F_SETLK, &f) != 0) { close(l.fd); l.fd = -1; }
#endif
    l.path = path;
    return l.held();
}

void rec_unlock(RecLock& l) {
    if (!l.held()) return;
#ifdef _WIN32
    CloseHandle(l.h);
    l.h = INVALID_HANDLE_VALUE;
#else
    unlink(l.path.c_str());
    close(l.fd);
    l.fd = -1;
#endif
}

struct RecCopy {
    bool there = false;
    std::string root, name, kind, path, data;
    long long made = 0;      /* seconds since 1970 */
    bool fileNewer = false;  /* the real file was written after the copy */
    std::string fileTime;    /* "" when the real file is gone */
};

/* What this editor keeps. */
struct RecSlot {
    std::string path;        /* the copy on disk, "" for none */
    size_t hash = 0;         /* of what it holds */
};

std::string g_recDir;              /* <data>/recovery, "" when off */
std::string g_recOwn;              /* this session's folder */
RecLock g_recLock;
RecSlot g_recSlot[2];              /* scene, code */
std::future<bool> g_recWrite;      /* the copy being written */
std::string g_recScene;            /* the scene file the next line is about */
size_t g_recSceneSaved = 0;        /* what that file holds */
bool g_recSceneKnown = false;
bool g_recTouched = false;
int g_recMode = 0;                 /* the last `scene` of recover_tick */
double g_recWait = 0.0, g_recIdle = 0.0;

/* What a crashed one left: being offered to the user now. */
std::string g_recFound;
RecLock g_recFoundLock;
RecCopy g_recCopy[2];
std::set<std::string> g_recLater;  /* left for another time */
std::string g_recText;

size_t rec_hash(const std::string& s) { return std::hash<std::string>()(s); }

std::string rec_clock(long long at) {
    std::time_t t = (std::time_t)at, now = std::time(nullptr);
    std::tm a = *std::localtime(&t), b = *std::localtime(&now);
    char clock[32], day[32];
    int hour = a.tm_hour % 12;
    std::snprintf(clock, sizeof clock, "%d:%02d %s", hour ? hour : 12, a.tm_min, a.tm_hour < 12 ? "AM" : "PM");
    if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) return clock;
    std::strftime(day, sizeof day, a.tm_year == b.tm_year ? "%b %d, " : "%b %d %Y, ", &a);
    return std::string(day) + clock;
}

/* Runs beside the editor, so a slow disk is not felt. */
bool rec_write(const std::string& path, const std::string& text) {
    const std::string tmp = path + ".tmp";
#ifdef _WIN32
    FILE* f = _wfopen(fs::path(tmp).c_str(), L"wb");
#else
    FILE* f = std::fopen(tmp.c_str(), "wb");
#endif
    if (!f) return false;
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size() && std::fflush(f) == 0;
#ifdef _WIN32
    if (ok) ok = FlushFileBuffers((HANDLE)_get_osfhandle(_fileno(f))) != 0;
#else
    if (ok) ok = fsync(fileno(f)) == 0;
#endif
    if (std::fclose(f) != 0) ok = false;
    std::error_code ec;
    if (ok) fs::rename(tmp, path, ec);
    if (!ok || ec) { std::error_code e; fs::remove(tmp, e); return false; }
    return true;
}

bool rec_busy() {
    return g_recWrite.valid() && g_recWrite.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
}
/* A copy that could not be written is tried again. */
void rec_settle() {
    if (g_recWrite.valid() && !g_recWrite.get()) for (RecSlot& s : g_recSlot) s.hash = 0;
}

void rec_drop(int which) {
    RecSlot& s = g_recSlot[which];
    if (s.path.empty()) return;
    rec_settle();
    std::error_code ec;
    fs::remove(s.path, ec);
    s = RecSlot{};
}

bool rec_own_folder() {
    if (!g_recOwn.empty()) return true;
    std::error_code ec;
    fs::create_directories(g_recDir, ec);
    const long long stamp = (long long)std::chrono::system_clock::now().time_since_epoch().count();
    const std::string own = (fs::path(g_recDir) / std::to_string(stamp)).string();
    if (!rec_lock(g_recLock, own + ".lock")) return false;   /* first, so no one takes the folder for a leftover */
    fs::create_directories(own, ec);
    if (ec) { rec_unlock(g_recLock); return false; }
    g_recOwn = own;
    return true;
}

void rec_keep(int which, const char* kind, const std::string& path, const std::string& data) {
    RecSlot& s = g_recSlot[which];
    const size_t h = rec_hash(path + "\n" + data);
    if (!s.path.empty() && s.hash == h) return;
    if (!rec_own_folder()) return;
    rec_settle();
    s.path = (fs::path(g_recOwn) / (which == 0 ? "scene" : "code")).string();
    s.hash = h;
    std::string text = std::string(kRecMark) + "\n" + g.projRoot + "\n" + engine_project_name() + "\n" + kind + "\n"
                     + path + "\n" + std::to_string((long long)std::time(nullptr)) + "\n";
    text += data;
    g_recWrite = std::async(std::launch::async, rec_write, s.path, std::move(text));
}

bool rec_read(const std::string& file, RecCopy& c) {
    c = RecCopy{};
    const std::string all = read_bin(file);
    std::string line[6];
    size_t at = 0;
    for (std::string& l : line) {
        const size_t e = all.find('\n', at);
        if (e == std::string::npos) return false;
        l = all.substr(at, e - at);
        at = e + 1;
    }
    if (line[0] != kRecMark || line[4].empty()) return false;
    c.root = line[1]; c.name = line[2]; c.kind = line[3]; c.path = line[4];
    c.made = std::atoll(line[5].c_str());
    c.data = all.substr(at);
    std::string now = read_bin(c.path);
    if (c.kind == "script") {   /* the editor keeps its lines without the return */
        now.erase(std::remove(now.begin(), now.end(), '\r'), now.end());
        std::string mine = c.data;
        mine.erase(std::remove(mine.begin(), mine.end(), '\r'), mine.end());
        if (mine == now) return false;
    }
    if (now == c.data) return false;   /* it was saved after all */
    std::error_code ec;
    const auto wrote = fs::last_write_time(c.path, ec);
    if (!ec) {
        const auto ago = std::chrono::duration_cast<std::chrono::seconds>(fs::file_time_type::clock::now() - wrote).count();
        const long long when = (long long)std::time(nullptr) - (long long)ago;
        c.fileTime = rec_clock(when);
        c.fileNewer = when > c.made + 2;
    }
    return c.there = true;
}

/* A name with a slash or "..", from a damaged file, has no business here. */
void rec_remove_folder(const std::string& dir) {
    std::error_code ec;
    for (const char* f : { "scene", "code", "scene.tmp", "code.tmp" }) fs::remove(fs::path(dir) / f, ec);
    fs::remove(dir, ec);   /* only when that was all it held */
}

void rec_forget_found() {
    rec_unlock(g_recFoundLock);
    g_recFound.clear();
    for (RecCopy& c : g_recCopy) c = RecCopy{};
}

/* The file as it is now, kept before the copy takes its place. */
void rec_keep_replaced(const RecCopy& c) {
    std::error_code ec;
    if (!fs::exists(c.path, ec)) return;
    const fs::path dir = fs::path(g_recDir) / "replaced";
    fs::create_directories(dir, ec);
    const fs::path to = dir / (std::to_string((long long)std::time(nullptr)) + "-" + fs::path(c.path).filename().string());
    fs::copy_file(c.path, to, fs::copy_options::overwrite_existing, ec);
    if (!ec) log_push("[recovery] " + fs::path(c.path).filename().string() + " as it was before is kept in " + to.string());
}

}  // namespace

static void recover_scene_saved(const char* path, const std::string& text) {
    if (g_recDir.empty() || !g_recSceneKnown || !engine_paths_same(path, g_recScene.c_str())) return;
    g_recSceneSaved = rec_hash(text);
    rec_drop(0);
}

static void recover_scene_loaded(const char* path) {
    if (!g_recDir.empty() && engine_paths_same(path, g_recScene.c_str())) g_recSceneKnown = false;
}

/* Turns recovery on. `data` is the editor's data folder. */
extern "C" void engine_recover_start(const char* data) {
    OS_PATH(data);
    if (!data || !data[0]) return;
    g_recDir = (fs::path(data) / "recovery").string();
    g_lastChance = [] { engine_recover_tick(g_recMode, 1); };
    /* what was restored long ago is not needed any more */
    std::error_code ec;
    const auto old = fs::file_time_type::clock::now() - std::chrono::hours(24 * kRecKeepDays);
    std::vector<fs::path> gone;
    for (fs::directory_iterator it(fs::path(g_recDir) / "replaced", ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e;
        if (fs::is_regular_file(it->path(), e) && fs::last_write_time(it->path(), e) < old && !e) gone.push_back(it->path());
    }
    for (const fs::path& p : gone) fs::remove(p, ec);
}

/* Call once a frame. scene: 1 the scene is being edited, 0 it is not the one in
   the file (Play), 2 leave it for now (something is being placed). */
extern "C" void engine_recover_tick(int scene, int now) {
    if (g_recDir.empty() || !g.projLoaded) return;
    g_recMode = scene;
    for (int i = 0; i < 3; ++i) g_recTouched = g_recTouched || g.mousePressed[i] || g.mouseReleased[i];
    for (int i = 0; i < 256 && !g_recTouched; ++i) g_recTouched = g.keyPressed[i];

    const int active = engine_project_active_scene();
    const std::string file = scene == 0 || active < 0 || engine_project_scene_count() <= 0 ? "" : engine_project_scene_abs(active);
    if (file != g_recScene) {
        g_recScene = file;
        g_recSceneKnown = false;
    }
    if (!file.empty() && !g_recSceneKnown && scene == 1) {
        g_recSceneSaved = rec_hash(scene_text());
        g_recSceneKnown = true;
        rec_drop(0);
    }

    const double dt = g.dtSeconds;
    g_recWait -= dt;
    g_recIdle += dt;
    if (!now && (g_recWait > 0.0 || g.mouseDown[0] || g.mouseDown[1] || rec_busy())) return;
    const auto from = std::chrono::steady_clock::now();

    /* Something other than the mouse and keys (an AI assistant, an extension)
       may have changed the scene, so look now and then anyway. */
    if (scene == 1 && g_recSceneKnown && (now || g_recTouched || g_recIdle > 15.0)) {
        g_recTouched = false;
        g_recIdle = 0.0;
        const std::string text = scene_text();
        if (rec_hash(text) == g_recSceneSaved) rec_drop(0);
        else rec_keep(0, "scene", g_recScene, text);
    }

    if (g_bp.open && g_bp.dirty) {
        BpDoc d = g_bp;
        rec_keep(1, "blueprint", d.path, doc_file(d));
    } else if (!g_bp.open && g.teDirty && !g.tePath.empty()) {
        rec_keep(1, "script", g.tePath, te_lines_text(g.teLines));
    } else rec_drop(1);

    /* a huge scene takes longer to look through: do it less often */
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
    g_recWait = std::max(2.0, std::min(20.0, took * 100.0));
    if (now) rec_settle();
}

/* A normal close: nothing is unsaved any more. A scene that could not be saved
   (a full disk) is the exception; its copy stays for the next start. */
extern "C" void engine_recover_clear() {
    if (g_recDir.empty()) return;
    rec_drop(1);
    rec_settle();
    const bool stuck = !g_recSlot[0].path.empty();
    g_recScene.clear();
    g_recSceneKnown = false;
    if (g_recOwn.empty()) return;
    if (!stuck) rec_remove_folder(g_recOwn);
    g_recSlot[0] = RecSlot{};
    g_recOwn.clear();
    rec_unlock(g_recLock);
}

/* Looks for work a crashed editor left behind, in one project or ("") in any.
   1 when there is some; the functions below are then about it. */
extern "C" int engine_recover_find(const char* root) {
    OS_PATH(root);
    if (g_recDir.empty()) return 0;
    rec_forget_found();
    std::error_code ec;
    std::vector<std::string> dirs;
    for (fs::directory_iterator it(g_recDir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e;
        const std::string name = it->path().filename().string();
        if (fs::is_directory(it->path(), e) && !name.empty() && name.find_first_not_of("0123456789") == std::string::npos)
            dirs.push_back(it->path().string());
    }
    std::sort(dirs.rbegin(), dirs.rend());   /* the newest first */
    for (const std::string& d : dirs) {
        if (d == g_recOwn || (g_recLater.count(d) && !(root && root[0]))) continue;
        if (!rec_lock(g_recFoundLock, d + ".lock")) continue;   /* that editor is still running */
        bool any = false;
        for (int i = 0; i < 2; ++i) any = rec_read((fs::path(d) / (i == 0 ? "scene" : "code")).string(), g_recCopy[i]) || any;
        const RecCopy& c = g_recCopy[0].there ? g_recCopy[0] : g_recCopy[1];
        const bool old = any && (long long)std::time(nullptr) - c.made > 86400LL * kRecKeepDays;
        if (!any || old) rec_remove_folder(d);
        else {
            const bool here = root && root[0] ? engine_paths_same(root, c.root.c_str()) != 0
                                              : fs::exists(fs::path(c.root) / "project.eye", ec);
            if (here) { g_recFound = d; return 1; }
        }
        rec_forget_found();
    }
    return 0;
}

extern "C" const char* engine_recover_root() { return (g_recCopy[0].there ? g_recCopy[0] : g_recCopy[1]).root.c_str(); }
extern "C" const char* engine_recover_project() { return (g_recCopy[0].there ? g_recCopy[0] : g_recCopy[1]).name.c_str(); }
/* which: 0 the scene, 1 the script or blueprint. "" when there is none. */
extern "C" const char* engine_recover_kind(int which) { return which >= 0 && which < 2 ? g_recCopy[which].kind.c_str() : ""; }
extern "C" const char* engine_recover_path(int which) { return which >= 0 && which < 2 ? g_recCopy[which].path.c_str() : ""; }
extern "C" const char* engine_recover_time(int which) {
    g_recText = which >= 0 && which < 2 && g_recCopy[which].there ? rec_clock(g_recCopy[which].made) : "";
    return g_recText.c_str();
}
extern "C" const char* engine_recover_file_time(int which) { return which >= 0 && which < 2 ? g_recCopy[which].fileTime.c_str() : ""; }
extern "C" int engine_recover_file_newer(int which) { return which >= 0 && which < 2 && g_recCopy[which].fileNewer ? 1 : 0; }

/* Puts a copy into the editor, still unsaved. For the scene, its project must be
   open with that scene active. */
extern "C" int engine_recover_take(int which) {
    if (which < 0 || which > 1 || !g_recCopy[which].there || !g.projLoaded) return 0;
    const RecCopy& c = g_recCopy[which];
    if (c.kind == "scene") {
        const std::string tmp = (fs::path(g_recFound) / "scene.tmp").string();
        if (!write_file_safe(tmp, c.data, false)) return 0;
        g_sceneLightFrom = c.path;   /* its baked light is still beside the real file */
        const int ok = engine_scene_load(tmp.c_str());
        g_sceneLightFrom.clear();
        if (!ok) return 0;
        rec_keep_replaced(c);
        g_recScene = engine_project_scene_abs(engine_project_active_scene());
        g_recSceneSaved = 0;         /* not what the file holds */
        g_recSceneKnown = true;
        g_recTouched = true;
        return 1;
    }
    if (c.kind == "blueprint") {
        BpDoc d;
        if (!load_bytes(d, c.data, c.path)) return 0;
        rec_keep_replaced(c);
        engine_te_clear();
        std::error_code ec;
        if (fs::exists(c.path, ec) && engine_bp_open(c.path.c_str())) engine_bp_commit();   /* undo goes back to the file */
        g_bp = std::move(d);
        g_bp.dirty = true;
        return 1;
    }
    rec_keep_replaced(c);
    engine_bp_close();
    engine_te_load(c.path.c_str());
    std::vector<std::string> lines;
    std::istringstream in(c.data);
    std::string line;
    while (std::getline(in, line)) lines.push_back(line);
    if (lines.empty() || c.data.back() == '\n') lines.push_back("");
    te_take(lines);                  /* one step to undo */
    g.teDirty = true;
    return 1;
}

/* Done with what was found. keep: 1 leave it for another time, 0 delete it. */
extern "C" void engine_recover_done(int keep) {
    if (g_recFound.empty()) return;
    if (keep) g_recLater.insert(g_recFound);
    else rec_remove_folder(g_recFound);
    rec_forget_found();
}

/* ---------- closing the window ---------- */

/* On: closing the window only asks, and the program decides. */
extern "C" void engine_close_hold(int on) { g_closeHold = on != 0; }
extern "C" int engine_close_asked() {
    const int r = g_closeAsked ? 1 : 0;
    g_closeAsked = false;
    return r;
}

/* ---------- a dialog over everything ---------- */

/* Between on and off, nothing sees the mouse or the keys: what is under a dialog
   is drawn but cannot be used. */
namespace {
struct HeldInput {
    bool on = false;
    int x = 0, y = 0, wheel = 0;
    bool md[3]{}, mp[3]{}, mr[3]{}, kd[256]{}, kp[256]{}, kr[256]{};
} g_held;
}
extern "C" void engine_input_hold(int on) {
    HeldInput& h = g_held;
    if ((on != 0) == h.on) return;
    h.on = g_inputHeld = on != 0;
    if (on) {
        h.x = g.mouseX; h.y = g.mouseY; h.wheel = g.mouseWheelAccum;
        std::memcpy(h.md, g.mouseDown, sizeof h.md); std::memcpy(h.mp, g.mousePressed, sizeof h.mp);
        std::memcpy(h.mr, g.mouseReleased, sizeof h.mr); std::memcpy(h.kd, g.keyDown, sizeof h.kd);
        std::memcpy(h.kp, g.keyPressed, sizeof h.kp); std::memcpy(h.kr, g.keyReleased, sizeof h.kr);
        std::memset(g.mouseDown, 0, sizeof h.md); std::memset(g.mousePressed, 0, sizeof h.mp);
        std::memset(g.mouseReleased, 0, sizeof h.mr); std::memset(g.keyDown, 0, sizeof h.kd);
        std::memset(g.keyPressed, 0, sizeof h.kp); std::memset(g.keyReleased, 0, sizeof h.kr);
        g.mouseX = g.mouseY = -10000;
        g.mouseWheelAccum = 0;
        g.typedHead = g.typedTail;
        return;
    }
    g.mouseX = h.x; g.mouseY = h.y; g.mouseWheelAccum = h.wheel;
    std::memcpy(g.mouseDown, h.md, sizeof h.md); std::memcpy(g.mousePressed, h.mp, sizeof h.mp);
    std::memcpy(g.mouseReleased, h.mr, sizeof h.mr); std::memcpy(g.keyDown, h.kd, sizeof h.kd);
    std::memcpy(g.keyPressed, h.kp, sizeof h.kp); std::memcpy(g.keyReleased, h.kr, sizeof h.kr);
}
