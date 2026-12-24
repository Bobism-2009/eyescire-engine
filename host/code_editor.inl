/* Opens a script in VS Code or Cursor, when they are installed. */

namespace {
static std::string ca_env(const char* name) { const char* v = std::getenv(name); return v ? v : ""; }

/* The program to start, or "". app: 0 VS Code, 1 Cursor. */
static std::string ca_find(int app) {
    std::error_code ec;
    std::vector<fs::path> tries;
#ifdef _WIN32
    const char* dir = app ? "cursor" : "Microsoft VS Code";
    const char* exe = app ? "Cursor.exe" : "Code.exe";
    std::string local = ca_env("LOCALAPPDATA");
    if (!local.empty()) tries.push_back(fs::path(local) / "Programs" / dir / exe);
    for (const char* v : { "ProgramFiles", "ProgramFiles(x86)" }) {
        std::string base = ca_env(v);
        if (!base.empty()) tries.push_back(fs::path(base) / dir / exe);
    }
    const char* cmd = app ? "cursor.cmd" : "code.cmd";
    const char sep = ';';
#else
    const char* cmd = app ? "cursor" : "code";
    const char sep = ':';
#endif
    std::stringstream path(ca_env("PATH"));
    for (std::string d; std::getline(path, d, sep);) {
        if (d.empty()) continue;
        fs::path f = fs::path(d) / cmd;
#ifdef _WIN32
        /* bin\code.cmd sits below the program (Cursor: resources\app\bin) */
        if (!fs::is_regular_file(f, ec)) continue;
        fs::path up = fs::path(d);
        for (int i = 0; i < 4 && up.has_parent_path(); ++i) { tries.push_back(up / exe); up = up.parent_path(); }
#else
        tries.push_back(f);
#endif
    }
    for (const fs::path& f : tries) if (fs::is_regular_file(f, ec)) return f.string();
    return "";
}
static const std::string& ca_app(int app) {
    static std::string found[2];
    static bool looked = false;
    if (!looked) { looked = true; found[0] = ca_find(0); found[1] = ca_find(1); }
    return found[app ? 1 : 0];
}
} // namespace

extern "C" int engine_code_app(int app) { return ca_app(app).empty() ? 0 : 1; }

/* Shows the folder there, with the file open at a line and column from 1. */
extern "C" int engine_code_open(int app, const char* folder, const char* file, int line, int col) {
    if (ext_block("engine_code_open") || !file || !*file) return 0;
    const std::string& exe = ca_app(app);
    if (exe.empty()) return 0;
    std::string dir = folder ? fs::path(folder).make_preferred().string() : "";
    while (dir.size() > 3 && (dir.back() == '/' || dir.back() == '\\')) dir.pop_back();
    std::string at = fs::path(file).make_preferred().string() + ":" + std::to_string(std::max(1, line)) + ":" + std::to_string(std::max(1, col));
#ifdef _WIN32
    std::string cmd = "\"" + exe + "\"";
    if (!dir.empty()) cmd += " \"" + dir + "\"";
    cmd += " --goto \"" + at + "\"";
    /* set when the editor itself was started from VS Code: it would run as plain Node */
    SetEnvironmentVariableA("ELECTRON_RUN_AS_NODE", nullptr);
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return 0;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
#else
    pid_t pid = fork();
    if (pid < 0) return 0;
    if (pid == 0) {
        if (fork() == 0) {   /* a grandchild, so nothing has to wait for it */
            unsetenv("ELECTRON_RUN_AS_NODE");
            if (dir.empty()) execl(exe.c_str(), exe.c_str(), "--goto", at.c_str(), (char*)nullptr);
            else execl(exe.c_str(), exe.c_str(), dir.c_str(), "--goto", at.c_str(), (char*)nullptr);
        }
        _exit(0);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    return 1;
#endif
}
