// The programs that build scripts: NexaC, and the clang++ it uses.
//
// Right after they were installed, a running program (or one the installer
// started) still has the PATH from before. So when one is not found, the PATH is
// read again from where the system keeps it.

namespace {

bool tool_found(const char* name) {
#ifdef _WIN32
    char at[MAX_PATH];
    return SearchPathA(nullptr, name, ".exe", sizeof at, at, nullptr) > 0;
#else
    const char* path = std::getenv("PATH");
    std::istringstream in(path ? path : "");
    std::string dir;
    while (std::getline(in, dir, ':')) if (!dir.empty() && access((dir + "/" + name).c_str(), X_OK) == 0) return true;
    return false;
#endif
}

/* Adds what is missing behind what is there; what is there keeps its order. */
void path_read_again() {
#ifdef _WIN32
    auto env = [](const wchar_t* name) {
        std::wstring v(32767, L'\0');
        v.resize(GetEnvironmentVariableW(name, &v[0], (DWORD)v.size()));
        return v;
    };
    std::wstring now = env(L"PATH");
    auto same = [](std::wstring a, std::wstring b) {
        while (!a.empty() && a.back() == L'\\') a.pop_back();
        while (!b.empty() && b.back() == L'\\') b.pop_back();
        return _wcsicmp(a.c_str(), b.c_str()) == 0;
    };
    auto add = [&](const std::wstring& list) {
        std::wistringstream in(list);
        std::wstring dir, have;
        while (std::getline(in, dir, L';')) {
            if (dir.empty()) continue;
            bool there = false;
            std::wistringstream old(now);
            while (!there && std::getline(old, have, L';')) there = same(have, dir);
            if (!there && now.size() + dir.size() < 32000) now += (now.empty() || now.back() == L';' ? L"" : L";") + dir;
        }
    };
    const struct { HKEY root; const wchar_t* key; } at[] = {
        { HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment" },
        { HKEY_CURRENT_USER, L"Environment" },
    };
    for (auto& a : at) {
        std::wstring v(32767, L'\0');
        DWORD bytes = (DWORD)(v.size() * sizeof(wchar_t));
        if (RegGetValueW(a.root, a.key, L"Path", RRF_RT_REG_SZ, nullptr, &v[0], &bytes) != ERROR_SUCCESS) continue;
        add(v.c_str());
    }
    add(env(L"LOCALAPPDATA") + L"\\Programs\\NexaC\\bin");
    SetEnvironmentVariableW(L"PATH", now.c_str());
#else
    const char* home = std::getenv("HOME");
    const char* path = std::getenv("PATH");
    if (!home) return;
    const std::string mine = std::string(home) + "/.local/bin", now = path ? path : "";
    if ((":" + now + ":").find(":" + mine + ":") == std::string::npos) setenv("PATH", (now + ":" + mine).c_str(), 1);
#endif
}

const char* tool_missing() {
    if (!tool_found("NexaC")) return "NexaC";
#ifndef _WIN32
    if (const char* own = std::getenv("CXX")) if (*own) return "";
#endif
    return tool_found("clang++") ? "" : "clang++";
}

}  // namespace

/* "" when scripts can be built, else the name of the program that is missing. */
extern "C" const char* engine_build_tools_missing() {
    static bool all = false;
    if (all) return "";
    const char* m = tool_missing();
    if (*m) { path_read_again(); m = tool_missing(); }
    all = !*m;
    return m;
}

/* Opens a page in the user's browser. Only https. */
extern "C" int engine_open_web(const char* url) {
    if (!url || std::strncmp(url, "https://", 8) != 0 || ext_block("engine_open_web")) return 0;
    for (const char* c = url; *c; ++c) if (!std::isalnum((unsigned char)*c) && !std::strchr(":/.-_?=&#%", *c)) return 0;
#ifdef _WIN32
    return (INT_PTR)ShellExecuteA(nullptr, "open", url, nullptr, nullptr, SW_SHOWNORMAL) > 32 ? 1 : 0;
#else
    return engine_launch((std::string("xdg-open '") + url + "'").c_str(), nullptr);
#endif
}
