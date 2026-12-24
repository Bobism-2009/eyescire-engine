/* Search through every script of a project. The editor names the files; the
   result is a list of rows: one per file that has matches, then its lines. */

namespace {
struct SsFile { fs::file_time_type time; uintmax_t size = 0; std::vector<std::string> lines; };
struct SsRow { std::string path, text; int line = 0, col = 0, at = 0; };   /* line 0: a file, col: its matches */

static std::unordered_map<std::string, SsFile> g_ssFiles;   /* read again only when they change */
static std::vector<SsRow> g_ssRows;
static std::string g_ssText;
static bool g_ssCase = false, g_ssWord = false;
static int g_ssHits = 0, g_ssCount = 0;
constexpr int kSsMaxHits = 2000;

static const std::vector<std::string>& ss_lines(const std::string& path) {
    static const std::vector<std::string> none;
    if (!g.tePath.empty() && !g.teLines.empty() && be_same(g.tePath, path)) return g.teLines;   /* unsaved text counts */
    std::error_code e1, e2;
    auto time = fs::last_write_time(path, e1);
    auto size = fs::file_size(path, e2);
    if (e1 || e2) { g_ssFiles.erase(path); return none; }
    auto it = g_ssFiles.find(path);
    if (it == g_ssFiles.end() || it->second.time != time || it->second.size != size) {
        it = g_ssFiles.insert_or_assign(path, SsFile{ time, size, be_read(path) }).first;
    }
    return it->second.lines;
}
static const SsRow* ss_row(int i) { return i >= 0 && i < (int)g_ssRows.size() ? &g_ssRows[i] : nullptr; }
} // namespace

extern "C" void engine_search_begin(const char* text, int match_case, int whole_word) {
    g_ssText = text ? text : "";
    g_ssCase = match_case != 0;
    g_ssWord = whole_word != 0;
    g_ssRows.clear();
    g_ssHits = g_ssCount = 0;
}
extern "C" void engine_search_file(const char* path) {
    if (ext_block("engine_search_file")) return;
    if (!path || g_ssText.empty() || g_ssHits >= kSsMaxHits) return;
    const std::vector<std::string>& lines = ss_lines(path);
    size_t head = g_ssRows.size();
    int before = g_ssHits;
    std::vector<int> cols;
    for (int l = 0; l < (int)lines.size() && g_ssHits < kSsMaxHits; ++l) {
        const std::string& s = lines[l];
        cols.clear();
        te_line_hits(s, g_ssText, g_ssCase, g_ssWord, cols);
        for (int c : cols) {
            if (g_ssRows.size() == head) {
                SsRow f;
                f.path = path;
                f.text = be_name(path);
                g_ssRows.push_back(f);
            }
            /* shown without the spaces in front, and only the part around the match when it is long */
            int from = std::min(te_lead(s), c);
            if (c - from > 100) from = c - 40;
            while (from > 0 && from < (int)s.size() && te_is_cont(s[from])) --from;
            int to = std::min((int)s.size(), std::max(from + 240, c + (int)g_ssText.size()));
            while (to < (int)s.size() && te_is_cont(s[to])) ++to;
            SsRow r;
            r.path = path;
            r.line = l + 1;
            r.col = c;
            r.at = c - from;
            r.text = s.substr(from, to - from);
            for (char& ch : r.text) if (ch == '\t' || ch == '\r') ch = ' ';
            g_ssRows.push_back(r);
            if (++g_ssHits >= kSsMaxHits) break;
        }
    }
    if (g_ssHits > before) {
        g_ssRows[head].col = g_ssHits - before;
        ++g_ssCount;
    }
}
extern "C" int engine_search_hits() { return g_ssHits; }
extern "C" int engine_search_files() { return g_ssCount; }
extern "C" int engine_search_rows() { return (int)g_ssRows.size(); }
extern "C" const char* engine_search_row_path(int i) { const SsRow* r = ss_row(i); return r ? r->path.c_str() : ""; }
extern "C" const char* engine_search_row_text(int i) { const SsRow* r = ss_row(i); return r ? r->text.c_str() : ""; }
/* what: 0 the line from 1 (0: this row is a file), 1 the match's column (a
   file: how many matches), 2 where the match starts in the row's text */
extern "C" int engine_search_row(int i, int what) {
    const SsRow* r = ss_row(i);
    if (!r) return 0;
    return what == 0 ? r->line : what == 1 ? r->col : r->at;
}
