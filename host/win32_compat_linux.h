// =============================================================================
// Eyescire Engine - minimal Win32 type/macro shims for Linux builds of
// host/engine.cpp. Included ONLY when !defined(_WIN32).
// =============================================================================

#pragma once

#if !defined(_WIN32)

#if defined(__EMSCRIPTEN__)
#include "platform_web.h"
#else
#include "platform_linux.h"
#endif

#include <strings.h>
#include <time.h>
#include <cstdint>

using BYTE     = unsigned char;
using BOOLEAN  = unsigned char;
using WORD     = unsigned short;
using DWORD    = unsigned int;
using UINT     = unsigned int;
using LONG     = long;
using ULONG    = unsigned long;
using PVOID    = void*;
using ULONG_PTR = uintptr_t;
using LRESULT  = intptr_t;
using WPARAM   = uintptr_t;
using LPARAM   = intptr_t;
using BOOL     = int;
using COLORREF = uint32_t;

#ifndef APIENTRY
#define APIENTRY
#endif
#ifndef FILE_ATTRIBUTE_TEMPORARY
#define FILE_ATTRIBUTE_TEMPORARY 0x100
#define FILE_ATTRIBUTE_HIDDEN    0x02
#endif

using HWND    = void*;
using HDC     = void*;
using HBITMAP = void*;
using HBRUSH  = void*;
using HFONT   = void*;
using HICON   = void*;
using HCURSOR = void*;
using HRGN    = void*;
using HGDIOBJ = void*;
using HMODULE = void*;
using HINSTANCE = void*;
using HGLRC   = void*;
using FARPROC = void*;

union LARGE_INTEGER {
    long long QuadPart;
};

#ifndef MAX_PATH
#define MAX_PATH 4096
#endif

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

struct POINT { LONG x; LONG y; };
struct SIZE  { LONG cx; LONG cy; };
struct RECT  { LONG left; LONG top; LONG right; LONG bottom; };

inline COLORREF RGB(int r, int g, int b) {
    return (COLORREF)(((r & 0xFF)) | ((g & 0xFF) << 8) | ((b & 0xFF) << 16));
}
inline int GetRValue(COLORREF c) { return (int)(c & 0xFF); }
inline int GetGValue(COLORREF c) { return (int)((c >> 8) & 0xFF); }
inline int GetBValue(COLORREF c) { return (int)((c >> 16) & 0xFF); }

inline void Sleep(unsigned int ms) { usleep((useconds_t)ms * 1000u); }
inline int _stricmp(const char* a, const char* b) { return strcasecmp(a, b); }
inline int _strnicmp(const char* a, const char* b, size_t n) { return strncasecmp(a, b, n); }

inline HMODULE LoadLibraryA(const char* path) { return dlopen(path, RTLD_NOW | RTLD_LOCAL); }
inline void*   GetProcAddress(HMODULE m, const char* sym) { return m ? dlsym(m, sym) : nullptr; }
inline int     FreeLibrary(HMODULE m) { return m ? (dlclose(m) == 0) : 0; }
inline HMODULE GetModuleHandleA(const char*) { return nullptr; }
inline DWORD   GetModuleFileNameA(HMODULE, char* out, DWORD size) {
    if (!out || size == 0) return 0;
#ifdef __EMSCRIPTEN__
    return (DWORD)std::snprintf(out, size, "/game/player");
#endif
    ssize_t n = readlink("/proc/self/exe", out, size - 1);
    if (n <= 0) { out[0] = '\0'; return 0; }
    out[n] = '\0';
    return (DWORD)n;
}
inline DWORD GetTickCount() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (DWORD)(ts.tv_sec * 1000ull + ts.tv_nsec / 1000000ull);
}
inline uint64_t GetTickCount64() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000ull);
}
inline DWORD GetCurrentProcessId() { return (DWORD)getpid(); }
inline BOOL  QueryPerformanceCounter(LARGE_INTEGER* out) {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    if (out) out->QuadPart = (long long)ts.tv_sec * 1000000000LL + (long long)ts.tv_nsec;
    return 1;
}
inline BOOL  QueryPerformanceFrequency(LARGE_INTEGER* out) {
    if (out) out->QuadPart = 1000000000LL;
    return 1;
}
inline DWORD GetTempPathA(DWORD size, char* out) {
    const char* t = std::getenv("TMPDIR");
    if (!t || !*t) t = "/tmp/";
    std::string s(t);
    if (!s.empty() && s.back() != '/') s.push_back('/');
    if (s.size() >= size) return 0;
    std::memcpy(out, s.c_str(), s.size() + 1);
    return (DWORD)s.size();
}
inline UINT GetTempFileNameA(const char* dir, const char* prefix, UINT, char* out) {
    static unsigned s_seq = 0;
    std::snprintf(out, MAX_PATH, "%s%s_%d_%u.tmp", dir ? dir : "/tmp/", prefix ? prefix : "tmp", (int)getpid(), ++s_seq);
    return 1;
}
inline BOOL DeleteFileA(const char* p) { return (p && unlink(p) == 0) ? 1 : 0; }
inline BOOL SetFileAttributesA(const char*, DWORD) { return 1; }

inline int fopen_s(FILE** out, const char* path, const char* mode) {
    if (!out) return 1;
    *out = std::fopen(path, mode);
    return *out ? 0 : 1;
}
template<size_t N>
inline int strncpy_s(char (&dst)[N], const char* src, size_t count) {
    if (!src) { dst[0] = '\0'; return 0; }
    size_t n = std::min(count, N - 1);
    std::strncpy(dst, src, n);
    dst[n] = '\0';
    return 0;
}
#ifndef sscanf_s
#define sscanf_s sscanf
#endif

// Common Win32 virtual key constants used in engine.cpp
#ifndef VK_BACK
#define VK_BACK    0x08
#define VK_TAB     0x09
#define VK_RETURN  0x0D
#define VK_SHIFT   0x10
#define VK_CONTROL 0x11
#define VK_MENU    0x12
#define VK_ESCAPE  0x1B
#define VK_SPACE   0x20
#define VK_PRIOR   0x21
#define VK_NEXT    0x22
#define VK_END     0x23
#define VK_HOME    0x24
#define VK_LEFT    0x25
#define VK_UP      0x26
#define VK_RIGHT   0x27
#define VK_DOWN    0x28
#define VK_DELETE  0x2E
#define VK_F1      0x70
#define VK_F11     0x7A
#define VK_F12     0x7B
#endif

#endif // !defined(_WIN32)
