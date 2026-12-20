// =============================================================================
// Eyescire Player Launcher (Linux)
// Loads libEyescirePlayer.so from next to this executable and calls player_run().
// =============================================================================

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <limits.h>
#include <string>
#include <unistd.h>

static std::string exe_dir() {
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return ".";
    buf[n] = '\0';
    std::string p(buf);
    size_t s = p.find_last_of('/');
    return (s == std::string::npos) ? "." : p.substr(0, s);
}

int main() {
    std::string dir = exe_dir();
    std::string lib = dir + "/libEyescirePlayer.so";
    void* mod = dlopen(lib.c_str(), RTLD_NOW | RTLD_GLOBAL);
    if (!mod) {
        std::fprintf(stderr, "[EyescirePlayer] Could not load %s: %s\n",
                     lib.c_str(), dlerror() ? dlerror() : "unknown error");
        return 1;
    }
    typedef int (*player_run_fn)();
    player_run_fn run = (player_run_fn)dlsym(mod, "player_run");
    if (!run) {
        std::fprintf(stderr, "[EyescirePlayer] %s does not export player_run()\n", lib.c_str());
        dlclose(mod);
        return 2;
    }
    int r = run();
    if (r == 0) {
        std::fprintf(stderr, "[EyescirePlayer] No project.eye found next to %s.\n", dir.c_str());
    } else if (r == -3) {
        std::fprintf(stderr, "[EyescirePlayer] Found project.eye in %s, but proj_open() failed.\n", dir.c_str());
    } else if (r == -4) {
        std::fprintf(stderr, "[EyescirePlayer] Could not create the game window (check DISPLAY / X11).\n");
    }
    dlclose(mod);
    return r > 0 ? 0 : 1;
}
