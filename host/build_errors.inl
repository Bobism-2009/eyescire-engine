/* Turns what the compiler prints into short lines like
       player.nxa:12: error: Expected ';'
   that say where in the script the problem is, and finds that place again
   when such a line is clicked in the console. */

namespace {
struct BuildError { std::string file; int line = 0; std::string msg; };

static std::vector<std::string> be_split(const std::string& s) {
    std::vector<std::string> v(1);
    for (char c : s) {
        if (c == '\n') v.emplace_back();
        else if (c != '\r') v.back() += c;
    }
    return v;
}
static std::string be_trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
static std::vector<std::string> be_read(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return be_split(std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()));
}
static bool be_ends(const std::string& s, const char* tail) {
    size_t n = std::strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}
static bool be_same(const std::string& a, const std::string& b) {
    std::error_code ec;
    return fs::equivalent(a, b, ec) && !ec;
}
/* scripts by their name in scripts/, other project files from the project's
   folder, anything else in full */
static std::string be_name(const std::string& path) {
    std::error_code ec;
    if (!g.projRoot.empty()) {
        for (fs::path base : { fs::path(g.projRoot) / "scripts", fs::path(g.projRoot) }) {
            fs::path r = fs::relative(path, base, ec);
            if (!ec && !r.empty() && *r.begin() != ".." && !r.is_absolute()) return r.generic_string();
        }
    }
    return fs::path(path).generic_string();
}
/* "path:12:5: error: text" from clang or gcc */
static bool be_parse_cpp(const std::string& s, BuildError& e) {
    size_t at = s.find(": error: "), skip = 9;
    if (at == std::string::npos) { at = s.find(": fatal error: "); skip = 15; }
    if (at == std::string::npos) return false;
    e.msg = s.substr(at + skip);
    std::string head = s.substr(0, at);
    int num[2] = { 0, 0 }, n = 0;
    while (n < 2) {
        size_t c = head.rfind(':');
        if (c == std::string::npos || c + 1 >= head.size() || head.size() - c > 8) break;
        if (head.find_first_not_of("0123456789", c + 1) != std::string::npos) break;
        num[n++] = std::atoi(head.c_str() + c + 1);
        head.resize(c);
    }
    if (!n) return false;
    e.line = num[n - 1];
    e.file = head;
    return true;
}
static bool be_word(char c) { return std::isalnum((unsigned char)c) || c == '_'; }
/* Where a whole word starts in s, or -1. */
static int be_word_at(const std::string& s, const std::string& w) {
    for (size_t i = s.find(w); !w.empty() && i != std::string::npos; i = s.find(w, i + 1)) {
        bool a = i == 0 || !be_word(s[i - 1]) || !be_word(w[0]);
        bool b = i + w.size() >= s.size() || !be_word(s[i + w.size()]) || !be_word(w.back());
        if (a && b) return (int)i;
    }
    return -1;
}
static bool be_has_word(const std::string& s, const std::string& w) { return be_word_at(s, w) >= 0; }
/* The first thing an error message has in quotes. */
static std::string be_quoted(const std::string& msg) {
    size_t a = msg.find('\''), b = a == std::string::npos ? a : msg.find('\'', a + 1);
    return b == std::string::npos ? "" : msg.substr(a + 1, b - a - 1);
}
/* Nexa names no line for some errors, only a variable or function in quotes.
   The line that declares it, or else the first that uses it; 0 if none. */
static int be_find_name(const std::vector<std::string>& src, const std::string& msg) {
    std::string w = be_quoted(msg);
    if (w.empty()) return 0;
    int used = 0;
    for (size_t i = 0; i < src.size(); ++i) {
        std::string s = be_trim(src[i]);
        if (s.compare(0, 2, "//") == 0 || !be_has_word(s, w)) continue;
        if (be_has_word(s, "let " + w)) return (int)i + 1;
        if (!used) used = (int)i + 1;
    }
    return used;
}
/* A missing ';' is reported on the line after it. */
static int be_semicolon_line(const std::vector<std::string>& src, int line) {
    for (int i = line - 2; i >= 0 && i < (int)src.size(); --i) {
        std::string s = src[i];
        size_t c = s.find("//");
        if (c != std::string::npos) s.resize(c);
        s = be_trim(s);
        if (s.empty()) continue;
        if (s[0] == '#' || std::strchr(";{},(*/", s.back())) return line;
        return i + 1;
    }
    return line;
}

static std::vector<BuildError> be_collect(const std::string& out, const std::string& script) {
    std::vector<BuildError> list;
    std::vector<std::string> lines = be_split(out);
    auto add = [&](const BuildError& e) {
        for (const BuildError& o : list) if (o.line == e.line && o.msg == e.msg && o.file == e.file) return;
        list.push_back(e);
    };
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string& s = lines[i];
        BuildError e;
        const std::string tag = "[Nexa] Error: ";
        if (s.compare(0, tag.size(), tag) == 0) {
            e.msg = s.substr(tag.size());
            std::error_code ec;
            for (;;) {   /* the file, and the files it includes on the way to the error */
                size_t p = e.msg.find(".nxa: ");
                if (p == std::string::npos || !fs::is_regular_file(e.msg.substr(0, p + 4), ec)) break;
                e.file = e.msg.substr(0, p + 4);
                e.msg.erase(0, p + 6);
            }
            if (e.file.empty()) continue;
            std::vector<std::string> src = be_read(e.file);
            size_t p = e.msg.rfind(" at line ");
            if (p != std::string::npos && p + 9 < e.msg.size()
                && e.msg.find_first_not_of("0123456789", p + 9) == std::string::npos) {
                e.line = std::atoi(e.msg.c_str() + p + 9);
                e.msg.resize(p);
                if (e.msg == "Expected ';'") e.line = be_semicolon_line(src, e.line);
            } else {
                e.line = be_find_name(src, e.msg);
            }
            if (e.line > (int)src.size()) e.line = (int)src.size();
            add(e);
        } else if (be_parse_cpp(s, e) && (be_ends(e.file, ".nxa") || be_same(e.file, script))) {
            /* inside inline_cpp! the count can be off by one: go by the text
               the compiler shows below the error */
            size_t bar = i + 1 < lines.size() ? lines[i + 1].find(" | ") : std::string::npos;
            if (bar != std::string::npos) {
                std::string want = be_trim(lines[i + 1].substr(bar + 3));
                std::vector<std::string> src = be_read(e.file);
                for (int d : { 0, -1, 1, -2, 2 }) {
                    int l = e.line + d;
                    if (l < 1 || l > (int)src.size() || want.empty() || be_trim(src[l - 1]) != want) continue;
                    e.line = l;
                    break;
                }
            }
            add(e);
        }
    }
    return list;
}

/* ---- the errors of the last builds, marked in the text ---- */

struct BeMark {
    std::string from;         /* the script whose build gave it (it may be in a file that one includes) */
    std::string file, msg;
    std::string text;         /* the line it is about, without the spaces around it: a changed line is not marked */
    int said = 0;             /* the line the compiler named, from 1 */
    int line = 0;             /* where it is now, from 0 */
    bool here = false;        /* in the open script */
};
static std::vector<BeMark> g_beMarks;
static uint64_t g_beLoads = 0;   /* the loaded text the marks were matched to; 0: match again */

/* Matches the marks to the open script when another one was loaded or built. */
static std::vector<BeMark>& be_marks() {
    if (g_beLoads == g_teLoads) return g_beMarks;
    g_beLoads = g_teLoads;
    for (BeMark& m : g_beMarks) {
        m.here = !g.tePath.empty() && be_same(g.tePath, m.file);
        if (!m.here) continue;
        /* the nearest line with that text: the open one may have unsaved changes */
        int n = (int)g.teLines.size(), at = m.line;
        for (int d = 0; d < n + at; ++d) {
            if (at - d >= 0 && at - d < n && be_trim(g.teLines[at - d]) == m.text) { m.line = at - d; break; }
            if (at + d < n && be_trim(g.teLines[at + d]) == m.text) { m.line = at + d; break; }
        }
    }
    return g_beMarks;
}
static bool be_shown(const BeMark& m, int line) {
    return m.here && m.line == line && line >= 0 && line < (int)g.teLines.size() && be_trim(g.teLines[line]) == m.text;
}
/* The part of the line to underline: what the message names, else all of it. */
static void be_span(const BeMark& m, int& a, int& b) {
    const std::string& s = g.teLines[m.line];
    std::string w = m.msg.compare(0, 8, "Expected") == 0 ? "" : be_quoted(m.msg);
    a = be_word_at(s, w);
    if (a >= 0) { b = a + (int)w.size(); return; }
    a = te_lead(s);
    b = a + (int)m.text.size();
}
} // namespace

namespace {
/* Lines l0 to l1 of the open script were replaced by now lines. */
static void be_marks_edit(int l0, int l1, int now) {
    if (g_beLoads != g_teLoads) return;   /* matched to the new text when they are needed */
    for (BeMark& m : g_beMarks) {
        if (!m.here || m.line < l0) continue;
        if (m.line > l1) { m.line += now - (l1 - l0 + 1); continue; }
        int best = -1;
        for (int i = l0; i < l0 + now; ++i) {
            if (be_trim(g.teLines[i]) == m.text && (best < 0 || std::abs(i - m.line) < std::abs(best - m.line))) best = i;
        }
        m.line = best >= 0 ? best : std::min(m.line, l0 + now - 1);
    }
}
} // namespace

/* What is wrong in a line of the open script, or "". */
extern "C" const char* engine_te_error(int line) {
    static std::string text;
    text.clear();
    for (const BeMark& m : be_marks()) {
        if (!be_shown(m, line) || text.find(m.msg) != std::string::npos) continue;
        if (!text.empty()) text += "   |   ";
        text += m.msg;
    }
    return text.c_str();
}
/* The columns to underline there: from (0) and to (1). -1 when it has no error. */
extern "C" int engine_te_error_span(int line, int what) {
    int a = -1, b = -1;
    for (const BeMark& m : be_marks()) {
        if (!be_shown(m, line)) continue;
        int x, y;
        be_span(m, x, y);
        a = a < 0 ? x : std::min(a, x);
        b = std::max(b, y);
    }
    return what ? b : a;
}

/* The errors in a compiler's output, one per line. Empty when it has none that
   can be traced to a script. They are marked in the text too, in place of the
   ones the script had before: with no output that only clears them. */
extern "C" const char* engine_build_errors(const char* output, const char* script) {
    static std::string text;
    text.clear();
    int n = 0;
    std::string from = script ? script : "";
    g_beMarks.erase(std::remove_if(g_beMarks.begin(), g_beMarks.end(), [&](const BeMark& m) { return m.from == from; }), g_beMarks.end());
    g_beLoads = 0;
    for (const BuildError& e : be_collect(output ? output : "", from)) {
        if (++n > 12) break;
        std::vector<std::string> src = e.line > 0 ? be_read(e.file) : std::vector<std::string>();
        if (e.line > 0 && e.line <= (int)src.size()) {
            BeMark m;
            m.from = from;
            m.file = e.file;
            m.msg = e.msg;
            m.text = be_trim(src[e.line - 1]);
            m.said = e.line;
            m.line = e.line - 1;
            if (!m.text.empty()) g_beMarks.push_back(m);
        }
        if (!text.empty()) text += '\n';
        text += be_name(e.file);
        if (e.line > 0) text += ":" + std::to_string(e.line);
        text += ": error: " + e.msg;
    }
    return text.c_str();
}

/* The file a console line points to ("player.nxa:12: ..."), or "". */
extern "C" const char* engine_log_link(int i) {
    static std::string path;
    path.clear();
    if (i < 0 || i >= (int)g.log.size() || g.projRoot.empty()) return "";
    std::string s = be_trim(g.log[i]);
    size_t p = s.find(": error: ");
    if (p == std::string::npos) return "";
    s.resize(p);
    size_t c = s.rfind(':');
    if (c != std::string::npos && c + 1 < s.size() && s.find_first_not_of("0123456789", c + 1) == std::string::npos) s.resize(c);
    if (!be_ends(s, ".nxa") && !be_ends(s, ".cpp")) return "";
    std::error_code ec;
    fs::path root(g.projRoot);
    for (fs::path f : { root / "scripts" / s, root / s }) {   /* a full path stays as it is */
        if (!fs::is_regular_file(f, ec)) continue;
        path = f.string();
        break;
    }
    return path.c_str();
}
/* The line number in it, 0 when it has none. When the script was edited since,
   the line that error is on now. */
extern "C" int engine_log_link_line(int i) {
    if (i < 0 || i >= (int)g.log.size()) return 0;
    const std::string& s = g.log[i];
    size_t p = s.find(": error: ");
    size_t c = p == std::string::npos || p == 0 ? p : s.rfind(':', p - 1);
    int line = c == std::string::npos || c == 0 ? 0 : std::atoi(s.c_str() + c + 1);
    std::string path = line > 0 ? engine_log_link(i) : "";
    if (path.empty()) return line;
    for (const BeMark& m : be_marks()) {
        if (m.said == line && s.compare(p + 9, std::string::npos, m.msg) == 0 && be_same(m.file, path)) return m.line + 1;
    }
    return line;
}
