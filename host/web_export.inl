// Web exports: the compiler for a game's scripts, and the files a web page loads.
//
// A browser loads nothing but scripts from a folder on disk, so a game's files go
// into data/0.js, data/1.js and so on, as text. export/web/index.html reads them.

/* Emscripten's em++, or "" when this computer has none. */
extern "C" const char* engine_web_compiler() {
    static std::string found;
    std::error_code ec;
    if (!found.empty() && fs::exists(found, ec)) return found.c_str();
    found.clear();
    std::vector<fs::path> dirs;
    const char* sdk = std::getenv("EMSDK");
#ifdef _WIN32
    const char* home = std::getenv("USERPROFILE");
    const char* names[] = { "em++.exe", "em++.bat" };
    const char split = ';';
#else
    const char* home = std::getenv("HOME");
    const char* names[] = { "em++" };
    const char split = ':';
#endif
    if (sdk && *sdk) dirs.push_back(fs::path(sdk) / "upstream" / "emscripten");
    if (home && *home) dirs.push_back(fs::path(home) / "emsdk" / "upstream" / "emscripten");
    if (const char* path = std::getenv("PATH")) {
        std::istringstream in(path);
        for (std::string dir; std::getline(in, dir, split);) if (!dir.empty()) dirs.push_back(dir);
    }
    for (const fs::path& d : dirs)
        for (const char* n : names)
            if (fs::is_regular_file(d / n, ec)) {
                found = (d / n).string();
#ifdef _WIN32
                /* it needs Python, and brings one that only its own shell knows of */
                if (!std::getenv("EMSDK_PYTHON"))
                    for (fs::directory_iterator it(d.parent_path().parent_path() / "python", ec), end; !ec && it != end; it.increment(ec))
                        if (fs::exists(it->path() / "python.exe", ec)) _putenv_s("EMSDK_PYTHON", (it->path() / "python.exe").string().c_str());
#endif
                return found.c_str();
            }
    return "";
}

namespace {

std::string web_json(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        char hex[8];
        if (c == '"' || c == '\\') { out += '\\'; out += (char)c; }
        else if (c < 32 || c == '<') { std::snprintf(hex, sizeof hex, "\\u%04x", c); out += hex; }
        else out += (char)c;
    }
    return out + "\"";
}

bool web_write_base64(const fs::path& at, const std::string& in) {
    static const char kSet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out = "eyesBytes(\"";
    out.reserve(in.size() * 4 / 3 + 32);
    for (size_t i = 0; i < in.size(); i += 3) {
        const size_t n = std::min<size_t>(3, in.size() - i);
        const unsigned v = (unsigned char)in[i] << 16 | (n > 1 ? (unsigned char)in[i + 1] << 8 : 0) | (n > 2 ? (unsigned char)in[i + 2] : 0);
        out += kSet[v >> 18];
        out += kSet[v >> 12 & 63];
        out += n > 1 ? kSet[v >> 6 & 63] : '=';
        out += n > 2 ? kSet[v & 63] : '=';
    }
    out += "\");\n";
    std::ofstream f(at, std::ios::binary | std::ios::trunc);
    f.write(out.data(), (std::streamsize)out.size());
    f.close();
    return (bool)f;
}

}  // namespace

/* Packs every file under from into web_dir/data, with the game's title and the
   player it needs. 1 when it all was written. */
extern "C" int engine_web_pack(const char* from, const char* web_dir, const char* title, const char* player) {
    if (!from || !web_dir || !title || !player || ext_block("engine_web_pack")) return 0;
    OS_PATH(from); OS_PATH(web_dir);
    constexpr size_t kPart = 6u << 20;   /* a browser reads each text in one piece */
    const fs::path data = fs::path(web_dir) / "data";
    std::error_code ec;
    fs::create_directories(data, ec);
    std::string pack, sizes;
    int count = 0;
    bool ok = true;
    auto flush = [&] {
        if (pack.empty()) return;
        ok = ok && web_write_base64(data / (std::to_string(count++) + ".js"), pack);
        sizes += (sizes.empty() ? "" : ",") + std::to_string(pack.size());
        pack.clear();
    };
    auto num = [&](size_t v) { for (int i = 0; i < 4; ++i) pack += (char)(v >> (8 * i) & 255); };
    std::vector<fs::path> files;
    for (fs::recursive_directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec)) files.push_back(it->path());
    std::sort(files.begin(), files.end());
    std::string part;
    for (const fs::path& p : files) {
        const auto u8 = fs::relative(p, from, ec).generic_u8string();
        const std::string name(u8.begin(), u8.end());
        const size_t size = (size_t)fs::file_size(p, ec);
        std::ifstream in(p, std::ios::binary);
        if (ec || !in || size > 0xFFFFFFFFu) { ok = false; break; }
        size_t at = 0;
        do {
            const size_t n = std::min(kPart, size - at);
            if (pack.size() + n + name.size() + 12 > kPart) flush();
            part.resize(n);
            if (n && !in.read(&part[0], (std::streamsize)n)) { ok = false; break; }
            num(name.size()); num(at); num(n);
            pack += name;
            pack += part;
            at += n;
        } while (at < size);
        if (!ok) break;
    }
    flush();
    const auto player_size = fs::file_size(fs::path(web_dir) / (std::string(player) + ".wasm.js"), ec);
    std::ofstream f(data / "game.js", std::ios::binary | std::ios::trunc);
    f << "window.EYESCIRE_GAME = {\"title\":" << web_json(title) << ",\"player\":" << web_json(player)
      << ",\"player_size\":" << (ec ? 1 : player_size) << ",\"sizes\":[" << sizes << "]};\n";
    f.close();
    return ok && count > 0 && f ? 1 : 0;
}
