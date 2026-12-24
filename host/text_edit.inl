// =============================================================================
// Script text buffer: one open file, a cursor, a selection, undo / redo and
// the clipboard. The editor's script view and the Extension Developer draw it
// and send it keys (text_editor_* in examples/editor_body.nxa).
//
// Every change goes through te_edit(): replace a range with text. The step it
// records can be played backwards and forwards. Typing joins into one step per
// word, and so does holding Backspace or Delete.
//
// Lines hold UTF-8. Columns are byte offsets and always sit between whole
// characters. Included by engine.cpp.
// =============================================================================

namespace {

struct TePos { int line = 0, col = 0; };
static bool operator<(const TePos& a, const TePos& b) { return a.line != b.line ? a.line < b.line : a.col < b.col; }
static bool operator==(const TePos& a, const TePos& b) { return a.line == b.line && a.col == b.col; }

enum { TE_OTHER = 0, TE_TYPE, TE_BACK, TE_DEL };

struct TeStep {
    TePos at;                     /* where the change starts */
    std::string removed, added;
    TePos cursor, anchor;         /* before the change, put back by undo */
    bool sel = false;
    int kind = TE_OTHER;
    uint64_t id = 0;
    bool keep = false;            /* redo puts the cursor and selection here */
    TePos to, toAnchor;           /* instead of after the added text */
    bool toSel = false;
};

static std::deque<TeStep> g_teUndo;
static std::vector<TeStep> g_teRedo;
static size_t g_teUndoBytes = 0;
static const size_t kTeUndoSteps = 5000, kTeUndoBytes = 32u << 20;
static uint64_t g_teNextId = 1;
static uint64_t g_teBase = 0;     /* the text's state when the undo list is empty */
static uint64_t g_teSaved = 0;    /* the state last saved or loaded */
static bool g_teMerge = false;    /* the next key may join the last step */
static bool g_teSel = false;
static TePos g_teAnchor;
static uint64_t g_teRev = 1;      /* goes up with every change to the lines */
static int g_teWantCol = -1;      /* column to return to while moving up and down */

static bool te_is_cont(char c) { return ((unsigned char)c & 0xC0) == 0x80; }

static TePos te_clamp(TePos p) {
    p.line = std::clamp(p.line, 0, (int)g.teLines.size() - 1);
    const std::string& s = g.teLines[p.line];
    p.col = std::clamp(p.col, 0, (int)s.size());
    while (p.col > 0 && p.col < (int)s.size() && te_is_cont(s[p.col])) --p.col;
    return p;
}
static void te_clamp_cursor() {
    if (g.teLines.empty()) g.teLines.push_back("");
    TePos p = te_clamp({ g.teCursorLine, g.teCursorCol });
    g.teCursorLine = p.line;
    g.teCursorCol = p.col;
    g_teAnchor = te_clamp(g_teAnchor);
}
static TePos te_cursor() { return { g.teCursorLine, g.teCursorCol }; }
static void te_put_cursor(TePos p) { g.teCursorLine = p.line; g.teCursorCol = p.col; }

static TePos te_left_of(TePos p) {
    if (p.col > 0) {
        const std::string& s = g.teLines[p.line];
        do --p.col; while (p.col > 0 && te_is_cont(s[p.col]));
    } else if (p.line > 0) {
        --p.line;
        p.col = (int)g.teLines[p.line].size();
    }
    return p;
}
static TePos te_right_of(TePos p) {
    const std::string& s = g.teLines[p.line];
    if (p.col < (int)s.size()) {
        do ++p.col; while (p.col < (int)s.size() && te_is_cont(s[p.col]));
    } else if (p.line + 1 < (int)g.teLines.size()) {
        ++p.line;
        p.col = 0;
    }
    return p;
}

/* 0 space, 1 word, 2 anything else */
static int te_class(char c) {
    if (c == ' ' || c == '\t' || c == '\n') return 0;
    return (isalnum((unsigned char)c) || c == '_' || (unsigned char)c >= 0x80) ? 1 : 2;
}

static bool te_sel_range(TePos& a, TePos& b) {
    te_clamp_cursor();
    a = g_teAnchor;
    b = te_cursor();
    if (!g_teSel || a == b) return false;
    if (b < a) std::swap(a, b);
    return true;
}

static std::string te_text(TePos a, TePos b) {
    if (a.line == b.line) return g.teLines[a.line].substr(a.col, b.col - a.col);
    std::string out = g.teLines[a.line].substr(a.col);
    for (int i = a.line + 1; i < b.line; ++i) { out += '\n'; out += g.teLines[i]; }
    out += '\n';
    out.append(g.teLines[b.line], 0, b.col);
    return out;
}

/* Where text put at p ends. */
static TePos te_end_of(TePos p, const std::string& text) {
    size_t nl = text.rfind('\n');
    if (nl == std::string::npos) { p.col += (int)text.size(); return p; }
    p.line += (int)std::count(text.begin(), text.end(), '\n');
    p.col = (int)(text.size() - nl - 1);
    return p;
}

/* build_errors.inl: keeps error marks on their lines */
static void be_marks_edit(int l0, int l1, int now);
static uint64_t g_teLoads = 1;    /* goes up when other text is loaded */

static void te_splice(TePos a, TePos b, const std::string& text) {
    ++g_teRev;
    std::string tail = g.teLines[b.line].substr(b.col);
    std::vector<std::string> add;
    size_t from = 0;
    for (;;) {
        size_t nl = text.find('\n', from);
        add.push_back(text.substr(from, nl == std::string::npos ? nl : nl - from));
        if (nl == std::string::npos) break;
        from = nl + 1;
    }
    add.front().insert(0, g.teLines[a.line], 0, a.col);
    add.back() += tail;
    int had = b.line - a.line + 1, now = (int)add.size(), both = std::min(had, now);
    std::move(add.begin(), add.begin() + both, g.teLines.begin() + a.line);
    auto at = g.teLines.begin() + a.line + both;
    if (had > both) g.teLines.erase(at, at + (had - both));
    else if (now > both)
        g.teLines.insert(at, std::make_move_iterator(add.begin() + both), std::make_move_iterator(add.end()));
    be_marks_edit(a.line, b.line, now);
}

static uint64_t te_state() { return g_teUndo.empty() ? g_teBase : g_teUndo.back().id; }
static void te_dirty_update() { g.teDirty = te_state() != g_teSaved; }
static void te_mark_saved() { g_teSaved = te_state(); g_teMerge = false; g.teDirty = false; }

static void te_history_reset() {
    ++g_teLoads;
    ++g_teRev;
    g_teUndo.clear();
    g_teRedo.clear();
    g_teUndoBytes = 0;
    g_teBase = g_teSaved = g_teNextId++;
    g_teMerge = g_teSel = false;
    g_teWantCol = -1;
}

/* Joins a one-character change onto the last step when it carries it on. A
   new word starts a new step. */
static bool te_join(TePos a, TePos b, const std::string& removed, const std::string& text, int kind) {
    if (!g_teMerge || kind == TE_OTHER || g_teUndo.empty()) return false;
    TeStep& s = g_teUndo.back();
    if (s.kind != kind || s.id == g_teSaved) return false;
    if (removed.find('\n') != std::string::npos) return false;
    if (kind == TE_TYPE) {
        if (!removed.empty() || s.added.empty() || !(te_end_of(s.at, s.added) == a)) return false;
        if (te_class(s.added.back()) == 0 && te_class(text[0]) != 0) return false;
        s.added += text;
    } else if (kind == TE_BACK) {
        if (!(b == s.at) || s.removed.empty()) return false;
        if (te_class(s.removed[0]) != 0 && te_class(removed[0]) == 0) return false;
        s.removed.insert(0, removed);
        s.at = a;
    } else {
        if (!(a == s.at) || s.removed.empty()) return false;
        if (te_class(s.removed.back()) == 0 && te_class(removed[0]) != 0) return false;
        s.removed += removed;
    }
    g_teUndoBytes += removed.size() + text.size();
    return true;
}

static void te_edit(TePos a, TePos b, const std::string& text, int kind) {
    std::string removed = te_text(a, b);
    if (removed.empty() && text.empty()) return;
    g_teRedo.clear();
    if (!te_join(a, b, removed, text, kind)) {
        TeStep s;
        s.at = a;
        s.added = text;
        s.cursor = te_cursor();
        s.anchor = g_teAnchor;
        s.sel = g_teSel;
        s.kind = kind;
        s.id = g_teNextId++;
        g_teUndoBytes += removed.size() + text.size();
        s.removed = std::move(removed);
        g_teUndo.push_back(std::move(s));
        while (g_teUndo.size() > 1 && (g_teUndo.size() > kTeUndoSteps || g_teUndoBytes > kTeUndoBytes)) {
            const TeStep& old = g_teUndo.front();
            g_teUndoBytes -= old.removed.size() + old.added.size();
            g_teBase = old.id;
            g_teUndo.pop_front();
        }
    }
    te_splice(a, b, text);
    te_put_cursor(te_end_of(a, text));
    g_teSel = false;
    g_teWantCol = -1;
    g_teMerge = kind != TE_OTHER;
    te_dirty_update();
}

static void te_replace_sel(const std::string& text, int kind) {
    TePos a, b;
    if (!te_sel_range(a, b)) a = b = te_cursor();
    te_edit(a, b, text, kind);
}

/* Replaces whole lines as one step, then puts the cursor and selection where
   they belong in the new text (undo and redo do too). */
static void te_edit_lines(int l0, int l1, const std::string& text, TePos cursor, TePos anchor, bool sel) {
    TePos a{ l0, 0 }, b{ l1, (int)g.teLines[l1].size() };
    if (te_text(a, b) == text) return;
    te_edit(a, b, text, TE_OTHER);
    TeStep& s = g_teUndo.back();
    s.keep = true;
    s.to = te_clamp(cursor);
    s.toAnchor = te_clamp(anchor);
    s.toSel = sel;
    te_put_cursor(s.to);
    g_teAnchor = s.toAnchor;
    g_teSel = sel;
}

/* The lines the selection touches (or the cursor's). A selection that ends
   at the very start of a line leaves that line out. */
static void te_sel_lines(int& l0, int& l1) {
    TePos a, b;
    if (!te_sel_range(a, b)) a = b = te_cursor();
    l0 = a.line;
    l1 = b.line > a.line && b.col == 0 ? b.line - 1 : b.line;
}

struct TeLineFix { int at = 0, cut = 0; std::string add; };   /* at a column: drop cut bytes, put add */

static void te_fix_lines(int l0, const std::vector<TeLineFix>& fix) {
    TePos p[2] = { te_cursor(), g_teAnchor };
    bool sel = engine_te_has_sel() != 0;
    std::string text;
    for (size_t i = 0; i < fix.size(); ++i) {
        std::string s = g.teLines[l0 + i];
        s.replace(fix[i].at, fix[i].cut, fix[i].add);
        if (i) text += '\n';
        text += s;
    }
    for (TePos& q : p) {
        if (q.line < l0 || q.line >= l0 + (int)fix.size()) continue;
        const TeLineFix& f = fix[q.line - l0];
        if (q.col < f.at || (sel && q.col == 0)) continue;   /* a selection from the line's start keeps it */
        q.col = std::max(f.at, q.col - f.cut) + (int)f.add.size();
    }
    te_edit_lines(l0, l0 + (int)fix.size() - 1, text, p[0], p[1], sel);
}

static int te_lead(const std::string& s) {   /* leading spaces */
    int n = 0;
    while (n < (int)s.size() && (s[n] == ' ' || s[n] == '\t')) ++n;
    return n;
}

static void te_moved() { g_teMerge = false; g_teWantCol = -1; }

static void te_move_lines(int dl) {
    te_clamp_cursor();
    int want = g_teWantCol >= 0 ? g_teWantCol : g.teCursorCol;
    te_put_cursor(te_clamp({ g.teCursorLine + dl, want }));
    g_teMerge = false;
    g_teWantCol = want;
}

/* ---- clipboard ---- */

#ifdef _WIN32
static bool te_clip_open() {
    for (int i = 0; i < 8; ++i) {   /* another program can hold it for a moment */
        if (OpenClipboard(g.hwnd)) return true;
        Sleep(5);
    }
    return false;
}
static bool te_clip_set(const std::string& text) {
    std::string crlf;
    crlf.reserve(text.size() + text.size() / 16);
    for (char c : text) { if (c == '\n') crlf += '\r'; crlf += c; }
    UINT cp = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    int n = MultiByteToWideChar(cp, flags, crlf.c_str(), -1, nullptr, 0);
    if (n <= 0) {   /* an old file that is not UTF-8 */
        cp = CP_ACP;
        flags = 0;
        n = MultiByteToWideChar(cp, flags, crlf.c_str(), -1, nullptr, 0);
    }
    HGLOBAL mem = n > 0 ? GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)n * sizeof(wchar_t)) : nullptr;
    if (!mem) return false;
    wchar_t* w = (wchar_t*)GlobalLock(mem);
    if (w) MultiByteToWideChar(cp, flags, crlf.c_str(), -1, w, n);
    GlobalUnlock(mem);
    if (!w || !te_clip_open()) { GlobalFree(mem); return false; }
    EmptyClipboard();
    bool ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
    if (!ok) GlobalFree(mem);
    CloseClipboard();
    return ok;
}
static std::string te_clip_get() {
    std::string out;
    if (!te_clip_open()) return out;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const wchar_t* w = (const wchar_t*)GlobalLock(h)) {
            int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
            if (n > 1) {
                out.resize((size_t)n - 1);
                WideCharToMultiByte(CP_UTF8, 0, w, -1, &out[0], n, nullptr, nullptr);
            }
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return out;
}
#else
/* xclip when it is installed; copy and paste inside the editor work without it. */
static std::string g_teClip;
static bool te_clip_set(const std::string& text) {
    g_teClip = text;
    if (FILE* p = popen("command -v xclip >/dev/null 2>&1 && xclip -i -selection clipboard >/dev/null 2>&1", "w")) {
        void (*old)(int) = signal(SIGPIPE, SIG_IGN);
        std::fwrite(text.data(), 1, text.size(), p);
        pclose(p);
        signal(SIGPIPE, old);
    }
    return true;
}
static std::string te_clip_get() {
    std::string out;
    FILE* p = popen("command -v xclip >/dev/null 2>&1 && xclip -o -selection clipboard 2>/dev/null", "r");
    if (!p) return g_teClip;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, p)) > 0) out.append(buf, n);
    return pclose(p) == 0 ? out : g_teClip;
}
#endif

} // namespace

/* ---- file ---- */

namespace {
/* What the file held when it was last loaded or saved here, to notice when
   another program changed it. */
static fs::file_time_type g_teDiskTime{};
static uintmax_t g_teDiskSize = 0;
static size_t g_teDiskHash = 0;
static bool g_teConflict = false;   /* it changed while there were unsaved changes here */

static std::string te_lines_text(const std::vector<std::string>& lines) {
    std::string out;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) out += '\n';
        out += lines[i];
    }
    return out;
}
static bool te_read(const std::string& path, std::vector<std::string>& lines) {
    lines.clear();
    std::ifstream f(path, std::ios::binary);
    bool found = (bool)f;
    std::string line;
    while (found && std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    /* getline drops the empty line after a last newline; put it back so that
       opening and saving a file does not eat it */
    if (found && !lines.empty()) {
        f.clear();
        f.seekg(-1, std::ios::end);
        if (f.get() == '\n') lines.push_back("");
    }
    if (lines.empty()) lines.push_back("");
    return found;
}
/* 1 when the file's time or size is new since the last look, -1 when it is gone. */
static int te_disk_look() {
    std::error_code e1, e2;
    auto time = fs::last_write_time(g.tePath, e1);
    auto size = fs::file_size(g.tePath, e2);
    if (e1 || e2) return -1;
    if (time == g_teDiskTime && size == g_teDiskSize) return 0;
    g_teDiskTime = time;
    g_teDiskSize = size;
    return 1;
}
static void te_disk_same() {   /* the file holds the text that is here */
    g_teDiskHash = std::hash<std::string>()(te_lines_text(g.teLines));
    g_teConflict = false;
    te_disk_look();
}

/* Takes over the file's text as one undo step. Only the lines that differ
   change, so the cursor, scrolling and error marks stay where they were. */
static void te_take(const std::vector<std::string>& lines) {
    te_clamp_cursor();
    int had = (int)g.teLines.size(), now = (int)lines.size(), a = 0, z = 0;
    while (a < had && a < now && g.teLines[a] == lines[a]) ++a;
    while (z < had - a && z < now - a && g.teLines[had - 1 - z] == lines[now - 1 - z]) ++z;
    if (a < had || a < now) {
        if (had - a - z == 0 || now - a - z == 0) { if (a > 0) --a; else --z; }   /* whole lines on both sides */
        int from = had - z, to = now - z;
        TePos p[2] = { te_cursor(), g_teAnchor };
        bool sel = engine_te_has_sel() != 0;
        for (TePos& q : p) {
            if (q.line >= from) q.line += to - from;
            else if (q.line >= a) { q.line = std::min(q.line, to - 1); sel = false; }
        }
        if (g.teScrollY >= from) g.teScrollY += to - from;
        te_edit_lines(a, from - 1, te_lines_text(std::vector<std::string>(lines.begin() + a, lines.begin() + to)), p[0], p[1], sel);
    }
    te_mark_saved();
    te_disk_same();
}
} // namespace

/* Loading the open file again keeps the cursor and undo steps when the text
   on disk is what the buffer already holds. */
extern "C" int engine_te_load(const char* path) {
    if (!path) return 0;
    std::vector<std::string> lines;
    bool found = te_read(path, lines);
    if (found && g.tePath == path && lines == g.teLines) {
        te_mark_saved();
        te_disk_same();
        return 1;
    }
    g.teLines = std::move(lines);
    g.teCursorLine = 0;
    g.teCursorCol  = 0;
    g.teScrollY    = 0;
    g.teDirty      = false;
    g.tePath       = path;
    te_history_reset();
    te_disk_same();
    return found ? 1 : 0;
}

/* Looks whether another program changed the open file. 0: no, 1: it did and
   the new text was taken over, 2: it did, but there are unsaved changes here
   too, so one of the two below has to be called. */
extern "C" int engine_te_watch() {
    if (g.tePath.empty()) return 0;
    int look = te_disk_look();
    if (look < 0 || (look == 0 && !g_teConflict)) return 0;
    if (look == 0 && g.teDirty) return 2;
    std::vector<std::string> lines;
    if (!te_read(g.tePath, lines)) return 0;
    if (std::hash<std::string>()(te_lines_text(lines)) == g_teDiskHash) { g_teConflict = false; return 0; }
    if (g.teDirty && lines != g.teLines) { g_teConflict = true; return 2; }
    bool same = lines == g.teLines;
    te_take(lines);
    return same ? 0 : 1;
}
extern "C" int  engine_te_conflict() { return g_teConflict && !g.tePath.empty() ? 1 : 0; }
extern "C" void engine_te_take_outside() {
    std::vector<std::string> lines;
    if (!g.tePath.empty() && te_read(g.tePath, lines)) te_take(lines);
    g_teConflict = false;
}
extern "C" void engine_te_keep_mine() {
    std::vector<std::string> lines;
    if (!g.tePath.empty() && te_read(g.tePath, lines)) g_teDiskHash = std::hash<std::string>()(te_lines_text(lines));
    g_teConflict = false;
}

/* When the file was changed by another program too, that version is kept next
   to it first, as <name>.outside. */
extern "C" int engine_te_save() {
    if (g.tePath.empty()) return 0;
    if (g_teConflict || te_disk_look() == 1) {
        std::vector<std::string> lines;
        if (te_read(g.tePath, lines) && lines != g.teLines && std::hash<std::string>()(te_lines_text(lines)) != g_teDiskHash) {
            std::error_code ec;
            fs::path keep = g.tePath + ".outside";
            fs::copy_file(g.tePath, keep, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                log_push("[script] not saved: " + g.tePath + " was changed by another program, and that version could not be kept");
                g_teConflict = true;
                return 0;
            }
            log_push("[script] " + fs::path(g.tePath).filename().string() + " was changed by another program too; that version is in " + keep.filename().string());
        }
    }
    if (!write_file_safe(g.tePath, te_lines_text(g.teLines))) return 0;
    te_mark_saved();
    te_disk_same();
    return 1;
}

extern "C" int engine_te_save_as(const char* path) {
    if (!path) return 0;
    g.tePath = path;
    g_teConflict = false;
    te_disk_look();
    return engine_te_save();
}

extern "C" void engine_te_clear() {
    g.teLines.assign(1, "");
    g.teCursorLine = 0;
    g.teCursorCol  = 0;
    g.teScrollY    = 0;
    g.teDirty      = false;
    g.tePath.clear();
    te_history_reset();
}

extern "C" const char* engine_te_path() { return g.tePath.c_str(); }
extern "C" int         engine_te_dirty() { return g.teDirty ? 1 : 0; }
extern "C" int         engine_te_line_count() { return (int)g.teLines.size(); }
extern "C" const char* engine_te_line(int i) {
    if (i < 0 || i >= (int)g.teLines.size()) return "";
    return g.teLines[i].c_str();
}

/* ---- cursor ---- */

extern "C" int  engine_te_cursor_line() { return g.teCursorLine; }
extern "C" int  engine_te_cursor_col()  { return g.teCursorCol; }
extern "C" void engine_te_set_cursor(int line, int col) {
    te_put_cursor({ line, col });
    te_clamp_cursor();
    te_moved();
}
extern "C" void engine_te_move_cursor(int dl, int dc) {
    if (dl) te_move_lines(dl);
    if (!dc) return;
    te_clamp_cursor();
    TePos p = te_cursor();
    for (; dc < 0; ++dc) p = te_left_of(p);
    for (; dc > 0; --dc) p = te_right_of(p);
    te_put_cursor(p);
    te_moved();
}
extern "C" void engine_te_home() { te_clamp_cursor(); g.teCursorCol = 0; te_moved(); }
extern "C" void engine_te_end()  {
    te_clamp_cursor();
    g.teCursorCol = (int)g.teLines[g.teCursorLine].size();
    te_moved();
}
extern "C" void engine_te_page(int dir) { te_move_lines(dir); }
/* To the start of the previous word (-1) or the next one (1). */
extern "C" void engine_te_word(int dir) {
    te_clamp_cursor();
    TePos p = te_cursor();
    const std::string& s = g.teLines[p.line];
    int n = (int)s.size();
    if (dir < 0) {
        if (p.col == 0) p = te_left_of(p);
        else {
            while (p.col > 0 && te_class(s[p.col - 1]) == 0) --p.col;
            int k = p.col > 0 ? te_class(s[p.col - 1]) : 0;
            while (p.col > 0 && k && te_class(s[p.col - 1]) == k) --p.col;
        }
    } else if (p.col == n) {
        p = te_right_of(p);
    } else {
        int k = te_class(s[p.col]);
        while (p.col < n && k && te_class(s[p.col]) == k) ++p.col;
        while (p.col < n && te_class(s[p.col]) == 0) ++p.col;
    }
    te_put_cursor(p);
    te_moved();
}

/* ---- changing the text ---- */

extern "C" void engine_te_insert_char(int c) {
    if (c == '\r' || c == '\n') { engine_te_newline(); return; }
    if (c <= 0 || c > 255) return;
    te_replace_sel(std::string(1, (char)c), TE_TYPE);
}
extern "C" void engine_te_insert_text(const char* s) {
    if (!s) return;
    std::string t;
    for (; *s; ++s) {
        if (*s == '\r') { t += '\n'; if (s[1] == '\n') ++s; }
        else t += *s;
    }
    te_replace_sel(t, TE_OTHER);
}
extern "C" void engine_te_newline() {
    TePos a, b;
    if (!te_sel_range(a, b)) a = te_cursor();
    /* auto indent: start the new line with this line's leading spaces */
    const std::string& cur = g.teLines[a.line];
    int n = 0;
    while (n < a.col && (cur[n] == ' ' || cur[n] == '\t')) ++n;
    te_replace_sel("\n" + cur.substr(0, n), TE_OTHER);
}
extern "C" void engine_te_backspace() {
    TePos a, b;
    if (te_sel_range(a, b)) te_edit(a, b, "", TE_OTHER);
    else te_edit(te_left_of(te_cursor()), te_cursor(), "", TE_BACK);
}
extern "C" void engine_te_delete() {
    TePos a, b;
    if (te_sel_range(a, b)) te_edit(a, b, "", TE_OTHER);
    else te_edit(te_cursor(), te_right_of(te_cursor()), "", TE_DEL);
}

/* ---- selection ---- */

/* Before moving the cursor: 1 keeps or starts a selection, 0 drops it. */
extern "C" void engine_te_sel_extend(int on) {
    te_clamp_cursor();
    if (on && !g_teSel) g_teAnchor = te_cursor();
    g_teSel = on != 0;
    g_teMerge = false;
}
extern "C" int engine_te_has_sel() {
    TePos a, b;
    return te_sel_range(a, b) ? 1 : 0;
}
/* Drops the selection and leaves the cursor at its start (-1) or end (1).
   0 when nothing was selected. */
extern "C" int engine_te_sel_collapse(int dir) {
    TePos a, b;
    bool had = te_sel_range(a, b);
    g_teSel = false;
    if (!had) return 0;
    te_put_cursor(dir < 0 ? a : b);
    te_moved();
    return 1;
}
extern "C" void engine_te_select_all() {
    te_clamp_cursor();
    g_teAnchor = {};
    g_teSel = true;
    te_put_cursor({ (int)g.teLines.size() - 1, 1 << 30 });
    te_clamp_cursor();
    te_moved();
}
extern "C" void engine_te_select_word(int line, int col) {
    te_clamp_cursor();
    TePos p = te_clamp({ line, col });
    const std::string& s = g.teLines[p.line];
    int a = p.col, b = p.col, n = (int)s.size();
    if (n > 0) {
        /* right after a word still means that word */
        if (a == n || (a > 0 && te_class(s[a]) != 1 && te_class(s[a - 1]) == 1)) --a;
        int k = te_class(s[a]);
        b = a + 1;
        if (k != 2) {
            while (a > 0 && te_class(s[a - 1]) == k) --a;
            while (b < n && te_class(s[b]) == k) ++b;
        }
    }
    g_teAnchor = { p.line, a };
    g_teSel = true;
    te_put_cursor({ p.line, b });
    te_moved();
}
extern "C" void engine_te_select_line(int line) {
    te_clamp_cursor();
    g_teAnchor = te_clamp({ line, 0 });
    g_teSel = true;
    te_put_cursor(g_teAnchor.line + 1 < (int)g.teLines.size() ? TePos{ g_teAnchor.line + 1, 0 }
                                                              : TePos{ g_teAnchor.line, 1 << 30 });
    te_clamp_cursor();
    te_moved();
}
/* The selected columns of a line: which 0 first, 1 past the last. -1 when none
   of it is selected; past the last is one beyond the end when the line break
   is selected too. */
extern "C" int engine_te_sel_span(int line, int which) {
    TePos a, b;
    if (!te_sel_range(a, b) || line < a.line || line > b.line) return -1;
    if (which == 0) return line == a.line ? a.col : 0;
    return line == b.line ? b.col : (int)g.teLines[line].size() + 1;
}

/* ---- clipboard, undo ---- */

extern "C" int engine_te_copy() {
    TePos a, b;
    return te_sel_range(a, b) && te_clip_set(te_text(a, b)) ? 1 : 0;
}
extern "C" int engine_te_cut() {
    if (!engine_te_copy()) return 0;   /* never delete what was not copied */
    engine_te_delete();
    return 1;
}
extern "C" int engine_te_paste() {
    std::string t = te_clip_get();
    if (t.empty()) return 0;
    engine_te_insert_text(t.c_str());
    return 1;
}

extern "C" int engine_te_can_undo() { return g_teUndo.empty() ? 0 : 1; }
extern "C" int engine_te_can_redo() { return g_teRedo.empty() ? 0 : 1; }
extern "C" int engine_te_undo() {
    if (g_teUndo.empty()) return 0;
    TeStep s = std::move(g_teUndo.back());
    g_teUndo.pop_back();
    g_teUndoBytes -= s.removed.size() + s.added.size();
    te_splice(s.at, te_end_of(s.at, s.added), s.removed);
    te_put_cursor(s.cursor);
    g_teAnchor = s.anchor;
    te_moved();
    g_teSel = s.sel;
    g_teRedo.push_back(std::move(s));
    te_dirty_update();
    return 1;
}
extern "C" int engine_te_redo() {
    if (g_teRedo.empty()) return 0;
    TeStep s = std::move(g_teRedo.back());
    g_teRedo.pop_back();
    te_splice(s.at, te_end_of(s.at, s.removed), s.added);
    te_put_cursor(s.keep ? s.to : te_end_of(s.at, s.added));
    te_moved();
    g_teSel = s.keep && s.toSel;
    if (g_teSel) g_teAnchor = s.toAnchor;
    g_teUndoBytes += s.removed.size() + s.added.size();
    g_teUndo.push_back(std::move(s));
    te_dirty_update();
    return 1;
}

/* ---- indent and comment ---- */

/* 1 moves the selected lines (or the cursor's line) in by 4 spaces, -1 back out. */
extern "C" void engine_te_indent(int dir) {
    te_clamp_cursor();
    int l0, l1;
    te_sel_lines(l0, l1);
    std::vector<TeLineFix> fix;
    for (int i = l0; i <= l1; ++i) {
        const std::string& s = g.teLines[i];
        TeLineFix f;
        if (dir > 0) {
            if (!s.empty() || l0 == l1) f.add = "    ";
        } else if (!s.empty() && s[0] == '\t') {
            f.cut = 1;
        } else {
            while (f.cut < 4 && f.cut < (int)s.size() && s[f.cut] == ' ') ++f.cut;
        }
        fix.push_back(f);
    }
    te_fix_lines(l0, fix);
}

/* Turns the selected lines (or the cursor's line) into // comments, or back
   when all of them already are. */
extern "C" void engine_te_toggle_comment() {
    te_clamp_cursor();
    int l0, l1;
    te_sel_lines(l0, l1);
    bool all = true, any = false;
    int col = 1 << 30;
    for (int i = l0; i <= l1; ++i) {
        const std::string& s = g.teLines[i];
        int n = te_lead(s);
        if (n == (int)s.size()) continue;
        any = true;
        col = std::min(col, n);
        if (s.compare(n, 2, "//") != 0) all = false;
    }
    std::vector<TeLineFix> fix;
    for (int i = l0; i <= l1; ++i) {
        const std::string& s = g.teLines[i];
        int n = te_lead(s);
        TeLineFix f;
        if (!any) {                          /* only empty lines: start a comment on a single one */
            f.at = n;
            if (l0 == l1) f.add = "// ";
        } else if (n < (int)s.size()) {
            f.at = all ? n : col;
            if (all) f.cut = s.compare(n, 3, "// ") == 0 ? 3 : 2;
            else f.add = "// ";
        }
        fix.push_back(f);
    }
    te_fix_lines(l0, fix);
}

/* ---- find and replace ---- */

namespace {
static std::string g_teFind;
static bool g_teFindCase = false, g_teFindWord = false;
static std::vector<TePos> g_teHits;   /* every match, in order */
static uint64_t g_teHitsRev = 0;      /* the text they belong to; 0 = look again */

static bool te_same(char a, char b, bool match_case) {
    if (a == b) return true;
    return !match_case && (unsigned char)a < 128 && (unsigned char)b < 128 && tolower(a) == tolower(b);
}
/* The columns where text is found in a line, without overlaps. */
static void te_line_hits(const std::string& s, const std::string& text, bool match_case, bool word, std::vector<int>& out) {
    int n = (int)text.size(), size = (int)s.size();
    for (int i = 0; n && i + n <= size;) {
        int k = 0;
        while (k < n && te_same(s[i + k], text[k], match_case)) ++k;
        bool hit = k == n;
        if (hit && word) {
            if (i > 0 && te_class(s[i - 1]) == 1 && te_class(s[i]) == 1) hit = false;
            if (i + n < size && te_class(s[i + n]) == 1 && te_class(s[i + n - 1]) == 1) hit = false;
        }
        if (hit) out.push_back(i);
        i += hit ? n : 1;
    }
}
static const std::vector<TePos>& te_hits() {
    if (g_teHitsRev == g_teRev) return g_teHits;
    g_teHitsRev = g_teRev;
    g_teHits.clear();
    std::vector<int> cols;
    for (int l = 0; l < (int)g.teLines.size(); ++l) {
        cols.clear();
        te_line_hits(g.teLines[l], g_teFind, g_teFindCase, g_teFindWord, cols);
        for (int c : cols) g_teHits.push_back({ l, c });
    }
    return g_teHits;
}
/* The match that is selected right now, or -1. */
static int te_hit_selected() {
    TePos a, b;
    if (!te_sel_range(a, b) || a.line != b.line || b.col - a.col != (int)g_teFind.size()) return -1;
    const auto& h = te_hits();
    auto it = std::lower_bound(h.begin(), h.end(), a);
    return it != h.end() && *it == a ? (int)(it - h.begin()) : -1;
}
} // namespace

extern "C" void engine_te_find_set(const char* text, int match_case, int whole_word) {
    std::string t = text ? text : "";
    if (t == g_teFind && g_teFindCase == (match_case != 0) && g_teFindWord == (whole_word != 0)) return;
    g_teFind = t;
    g_teFindCase = match_case != 0;
    g_teFindWord = whole_word != 0;
    g_teHitsRev = 0;
}
extern "C" int engine_te_find_count() { return (int)te_hits().size(); }
/* Which match is selected, counting from 1; 0 when none is. */
extern "C" int engine_te_find_index() { return te_hit_selected() + 1; }
/* Selects the next match (1), the previous one (-1) or the first one from the
   selection's start on (0). Goes round at the end. 0 when there is none. */
extern "C" int engine_te_find(int dir) {
    const auto& h = te_hits();
    if (h.empty()) return 0;
    TePos a, b;
    if (!te_sel_range(a, b)) a = b = te_cursor();
    int i;
    if (dir < 0) i = (int)(std::lower_bound(h.begin(), h.end(), a) - h.begin()) - 1;
    else i = (int)(std::lower_bound(h.begin(), h.end(), dir ? b : a) - h.begin());
    if (i < 0) i = (int)h.size() - 1;
    if (i >= (int)h.size()) i = 0;
    g_teAnchor = h[i];
    g_teSel = true;
    te_put_cursor({ h[i].line, h[i].col + (int)g_teFind.size() });
    te_moved();
    return 1;
}
/* For drawing: where the first match at or after a column of a line starts, or -1. */
extern "C" int engine_te_find_on_line(int line, int from) {
    const auto& h = te_hits();
    auto it = std::lower_bound(h.begin(), h.end(), TePos{ line, from });
    return it != h.end() && it->line == line ? it->col : -1;
}
/* Replaces the selected match and goes to the next one; with none selected it
   only goes there. 1 when something was replaced. */
extern "C" int engine_te_replace(const char* with) {
    bool had = te_hit_selected() >= 0;
    if (had) engine_te_insert_text(with ? with : "");
    engine_te_find(1);
    return had ? 1 : 0;
}
/* Replaces every match as one undo step. Returns how many. */
extern "C" int engine_te_replace_all(const char* with) {
    std::vector<TePos> h = te_hits();
    if (h.empty()) return 0;
    std::string w = with ? with : "", text;
    int l0 = h.front().line, l1 = h.back().line, n = (int)g_teFind.size();
    size_t k = 0;
    for (int l = l0; l <= l1; ++l) {
        const std::string& s = g.teLines[l];
        int at = 0;
        if (l > l0) text += '\n';
        for (; k < h.size() && h[k].line == l; ++k) {
            text.append(s, at, h[k].col - at);
            text += w;
            at = h[k].col + n;
        }
        text.append(s, at, std::string::npos);
    }
    TePos p = te_cursor();
    te_edit_lines(l0, l1, text, p, p, false);
    return (int)h.size();
}

/* ---- matching brackets ---- */

namespace {
struct TePair { TePos at, to; };      /* to.line -1: nothing matches it */
static std::vector<TePair> g_tePairs; /* every bracket outside strings and comments, in order */
static uint64_t g_tePairsRev = 0;

static void te_pairs_build() {
    if (g_tePairsRev == g_teRev) return;
    g_tePairsRev = g_teRev;
    g_tePairs.clear();
    std::vector<std::pair<char, int>> open;   /* the bracket that would close it, its index */
    bool block = false;                       /* inside a block comment */
    for (int l = 0; l < (int)g.teLines.size(); ++l) {
        const std::string& s = g.teLines[l];
        int n = (int)s.size();
        for (int i = 0; i < n; ++i) {
            char c = s[i], d = i + 1 < n ? s[i + 1] : 0;
            if (block) {
                if (c == '*' && d == '/') { block = false; ++i; }
            } else if (c == '/' && d == '/') {
                break;
            } else if (c == '/' && d == '*') {
                block = true;
                ++i;
            } else if (c == '"') {
                for (++i; i < n && s[i] != '"'; ++i) if (s[i] == '\\') ++i;
            } else if (c == '\'') {            /* a character such as '{' in inline C++ */
                if (d == '\\' && i + 3 < n && s[i + 3] == '\'') i += 3;
                else if (i + 2 < n && s[i + 2] == '\'') i += 2;
            } else if (c == '(' || c == '[' || c == '{') {
                open.push_back({ c == '(' ? ')' : c == '[' ? ']' : '}', (int)g_tePairs.size() });
                g_tePairs.push_back({ { l, i }, { -1, -1 } });
            } else if (c == ')' || c == ']' || c == '}') {
                TePair p{ { l, i }, { -1, -1 } };
                int k = (int)open.size() - 1;
                while (k >= 0 && open[k].first != c) --k;
                if (k >= 0) {                 /* the ones skipped were never closed */
                    TePair& o = g_tePairs[open[k].second];
                    p.to = o.at;
                    o.to = p.at;
                    open.resize(k);
                }
                g_tePairs.push_back(p);
            }
        }
    }
}
} // namespace

/* The bracket at the cursor (after it, or else before it) and its partner.
   what: 0 its line, 1 its column, 2 and 3 the partner's. -1 when there is none. */
extern "C" int engine_te_bracket(int what) {
    te_pairs_build();
    TePos c = te_cursor();
    for (int back = 0; back < 2; ++back) {
        TePos p{ c.line, c.col - back };
        auto it = std::lower_bound(g_tePairs.begin(), g_tePairs.end(), p, [](const TePair& a, const TePos& b) { return a.at < b; });
        if (it == g_tePairs.end() || !(it->at == p)) continue;
        return what == 0 ? it->at.line : what == 1 ? it->at.col : what == 2 ? it->to.line : it->to.col;
    }
    return -1;
}

/* ---- drawing and mouse ---- */

/* Width of a piece of a line in the current font, counting whole characters. */
extern "C" int engine_te_text_width(const char* s) {
#ifdef _WIN32
    if (!g.backDC || !s) return 0;
    std::wstring w = utf8_to_wide(s);
    SIZE sz{};
    if (!w.empty()) GetTextExtentPoint32W(g.backDC, w.c_str(), (int)w.size(), &sz);
    return sz.cx;
#else
    return engine_text_width(s);
#endif
}
/* The column nearest to px pixels from the start of a line. */
extern "C" int engine_te_col_at(int line, int px) {
    if (line < 0 || line >= (int)g.teLines.size() || px <= 0) return 0;
    const std::string& s = g.teLines[line];
    int n = (int)s.size(), col = 0, x = 0;
    while (col < n) {
        int next = col + 1;
        while (next < n && te_is_cont(s[next])) ++next;
        int x2 = engine_te_text_width(s.substr(0, next).c_str());
        if (px < (x + x2) / 2) break;
        col = next;
        x = x2;
    }
    return col;
}

extern "C" int  engine_te_scroll_y() { return g.teScrollY; }
extern "C" void engine_te_set_scroll_y(int v) { g.teScrollY = v < 0 ? 0 : v; }
