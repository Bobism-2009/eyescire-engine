/* Content encryption for shipped game files: format EYX2.

   AES-256-GCM through Windows CNG (hardware AES-NI), decrypt-once on load.
   Every encrypted file is authenticated end to end, and bound to its path
   inside the game folder, so files can't be edited, truncated or swapped.

   Tiers (pref export_protect):
     0 Off       plain files
     1 Standard  AES-256-GCM, key stored in the game .exe
     2 Strong    + key split between the .exe and engine.dll, per-file keys
     3 Secure    + .exe / engine.dll tamper check at startup

   This deters casual copying and editing. It can't stop someone determined:
   the game has to be able to decrypt its own files on the player's machine.

   The key trailer sits at the end of the .exe, before any Authenticode
   signature, so exported games can be code-signed afterwards. The Secure
   tamper check skips the fields signing changes (checksum, certificate).

   Included into engine.cpp. Linux exports aren't encrypted: there the
   functions below copy files and read them as they are. */

extern uint8_t g_eyescire_ksplit[32];
extern uint8_t g_eyescire_ksplit2[32];

#ifdef _WIN32
#include <bcrypt.h>
#include <functional>
#include <unordered_set>
#include <atomic>
#endif

namespace content_crypt {

static constexpr size_t kTagLen = 8;     /* per-file id, keyed */
static constexpr size_t kNonceLen = 12;
static constexpr size_t kMacLen = 16;    /* GCM tag */
static constexpr size_t kHeadLen = kTagLen + kNonceLen;

static int g_protect = 1; /* 0..3, set by the exporter */
static int g_key_ok = 0;
static std::string g_root; /* game folder, normalized: paths are bound relative to it */

static std::string lower_ascii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}

static std::string lower_ext(const std::string& path) {
    auto slash = path.find_last_of("/\\");
    auto pos = path.find_last_of('.');
    if (pos == std::string::npos || (slash != std::string::npos && pos < slash)) return "";
    return lower_ascii(path.substr(pos));
}

/* Absolute, normalized, forward slashes, lowercase. No disk access. */
static std::string norm_abs(const std::string& p) {
    std::error_code ec;
    fs::path a = fs::absolute(fs::path(p), ec);
    if (ec) a = fs::path(p);
    std::string s = lower_ascii(a.lexically_normal().generic_string());
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    return s;
}

/* The name a file is bound to: its path inside the game folder. */
static std::string rel_key(const std::string& path) {
    std::string s = norm_abs(path);
    if (!g_root.empty() && s.size() > g_root.size() + 1 &&
        s.compare(0, g_root.size(), g_root) == 0 && s[g_root.size()] == '/')
        return s.substr(g_root.size() + 1);
    auto slash = s.find_last_of('/');
    return slash == std::string::npos ? s : s.substr(slash + 1);
}

static int path_has_folder(const std::string& n, const char* folder) {
    std::string needle = std::string("/") + folder + "/";
    if (n.find(needle) != std::string::npos) return 1;
    return n.rfind(std::string(folder) + "/", 0) == 0 ? 1 : 0;
}

/* Files a protected export encrypts. A protected game refuses plain copies. */
static int path_is_payload(const std::string& path) {
    std::string n = lower_ascii(path);
    for (char& c : n) if (c == '\\') c = '/';
    auto slash = n.find_last_of('/');
    std::string base = (slash == std::string::npos) ? n : n.substr(slash + 1);
    if (base == "game.cfg" || base == "splash.cfg" || base == "extensions.cfg"
        || base == "input.cfg" || base == "ui_themes.cfg") return 1;
    std::string ext = lower_ext(n);
    if (ext == ".eye") return 1;
    if (path_has_folder(n, "scenes") || ext == ".scene") return 1;
    if (path_has_folder(n, "prefabs") || ext == ".prefab") return 1;
    if (path_has_folder(n, "assets")) return 1;
    if (path_has_folder(n, "bin") && ext == kScriptBinExt) return 1;
    if (path_has_folder(n, "extensions") && ext == kScriptBinExt) return 1;
    return 0;
}

static int path_is_ext_ship(const std::string& path) {
    /* Player builds: the library only — no extension.json / source metadata. */
    return lower_ext(path) == kScriptBinExt ? 1 : 0;
}

#ifdef _WIN32

/* ---------------------------------------------------------------- files */

static std::vector<uint8_t> read_raw(const std::string& path) {
    std::vector<uint8_t> out;
    HANDLE h = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return out;
    LARGE_INTEGER sz{};
    if (GetFileSizeEx(h, &sz) && sz.QuadPart > 0 && sz.QuadPart < 0x7FFFFFFF) {
        out.resize((size_t)sz.QuadPart);
        size_t got = 0;
        while (got < out.size()) {
            DWORD n = 0;
            DWORD want = (DWORD)std::min<size_t>(out.size() - got, 64u << 20);
            if (!ReadFile(h, out.data() + got, want, &n, nullptr) || n == 0) break;
            got += n;
        }
        out.resize(got);
    }
    CloseHandle(h);
    return out;
}

/* First n bytes only: enough to tell an encrypted file from a plain one. */
static size_t read_head(const std::string& path, uint8_t* dst, size_t n) {
    HANDLE h = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD got = 0;
    if (!ReadFile(h, dst, (DWORD)n, &got, nullptr)) got = 0;
    CloseHandle(h);
    return got;
}

static int write_raw(const std::string& path, const uint8_t* data, size_t n, DWORD attrs = FILE_ATTRIBUTE_NORMAL) {
    std::error_code ec;
    fs::path p(path);
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    HANDLE h = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, attrs, nullptr);
    if (h == INVALID_HANDLE_VALUE) return 0;
    size_t put = 0;
    bool ok = true;
    while (put < n) {
        DWORD w = 0;
        DWORD want = (DWORD)std::min<size_t>(n - put, 64u << 20);
        if (!WriteFile(h, data + put, want, &w, nullptr) || w == 0) { ok = false; break; }
        put += w;
    }
    CloseHandle(h);
    return ok ? 1 : 0;
}

/* Read-only view of a whole file. */
struct MappedFile {
    HANDLE file = INVALID_HANDLE_VALUE, map = nullptr;
    const uint8_t* data = nullptr;
    size_t size = 0;
    bool open(const wchar_t* path) {
        file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER sz{};
        if (!GetFileSizeEx(file, &sz) || sz.QuadPart <= 0) return false;
        size = (size_t)sz.QuadPart;
        map = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (!map) return false;
        data = (const uint8_t*)MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
        return data != nullptr;
    }
    ~MappedFile() {
        if (data) UnmapViewOfFile(data);
        if (map) CloseHandle(map);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }
};

static void wipe(void* p, size_t n) { SecureZeroMemory(p, n); }

static void put_u32(uint8_t* d, uint32_t v) { std::memcpy(d, &v, 4); }
static uint32_t get_u32(const uint8_t* d) { uint32_t v; std::memcpy(&v, d, 4); return v; }
static void put_u64(uint8_t* d, uint64_t v) { std::memcpy(d, &v, 8); }
static uint64_t get_u64(const uint8_t* d) { uint64_t v; std::memcpy(&v, d, 8); return v; }

static uint32_t crc32_bytes(const uint8_t* p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320u & (uint32_t)-(int)(c & 1u));
    }
    return ~c;
}

static uint32_t rotl32(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

/* Constants mixed at run time so the key never sits whole in the .exe.
   Obfuscation only: it raises the bar for casual digging, nothing more. */
static void host_mix(uint8_t out[32]) {
    static const uint32_t p0[] = { 0xA7B3C19Du, 0x51E60F2Au, 0x9C4D83E1u, 0x2F7A14B6u };
    static const uint32_t p1[] = { 0x6D28E5C3u, 0xF01A9B47u, 0x3C85D2E9u, 0x84B17F0Eu };
    static const uint32_t p2[] = { 0x19D4A6C8u, 0xE73B502Fu, 0x5A9EC174u, 0xC2F0683Bu };
    static const uint32_t p3[] = { 0x47E1B89Au, 0x0D5C3F6Eu, 0xB8A247D1u, 0x63F9C05Au };
    uint32_t w[8];
    for (int i = 0; i < 4; ++i) {
        w[i]     = p0[i] ^ rotl32(p1[i], 7)  ^ (p2[3 - i] + 0x9E3779B9u);
        w[4 + i] = p3[i] ^ rotl32(p2[i], 13) ^ (p0[i] * 0x01000193u);
    }
    for (int r = 0; r < 4; ++r)
        for (int i = 0; i < 8; ++i)
            w[i] = rotl32(w[i] + w[(i + 3) & 7] + 0x7F4A7C15u, (i & 3) + 5) ^ w[(i + 5) & 7];
    std::memcpy(out, w, 32);
}

/* ---------------------------------------------------------------- CNG */

struct Cng {
    BCRYPT_ALG_HANDLE aes = nullptr, hmac = nullptr, sha = nullptr;
    bool ok = false;
};

static Cng& cng() {
    static Cng c = [] {
        Cng x;
        bool ok = BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&x.aes, BCRYPT_AES_ALGORITHM, nullptr, 0)) &&
                  BCRYPT_SUCCESS(BCryptSetProperty(x.aes, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM,
                                                   sizeof(BCRYPT_CHAIN_MODE_GCM), 0)) &&
                  BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&x.hmac, BCRYPT_SHA256_ALGORITHM, nullptr,
                                                             BCRYPT_ALG_HANDLE_HMAC_FLAG)) &&
                  BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&x.sha, BCRYPT_SHA256_ALGORITHM, nullptr, 0));
        x.ok = ok;
        if (!ok) engine_log("[content] Windows cryptography (CNG) is unavailable");
        return x;
    }();
    return c;
}

/* System RNG. No fallback: a weak key is worse than a failed export. */
static bool fill_random(uint8_t* dst, size_t n) {
    return BCRYPT_SUCCESS(BCryptGenRandom(nullptr, dst, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

struct Bytes { const void* p; size_t n; };

static bool hmac_sha256(const uint8_t* key, size_t key_len, std::initializer_list<Bytes> parts, uint8_t out[32]) {
    if (!cng().ok) return false;
    BCRYPT_HASH_HANDLE h = nullptr;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(cng().hmac, &h, nullptr, 0, (PUCHAR)key, (ULONG)key_len, 0))) return false;
    bool ok = true;
    for (const Bytes& b : parts)
        if (b.n && !BCRYPT_SUCCESS(BCryptHashData(h, (PUCHAR)b.p, (ULONG)b.n, 0))) ok = false;
    if (ok) ok = BCRYPT_SUCCESS(BCryptFinishHash(h, out, 32, 0));
    BCryptDestroyHash(h);
    return ok;
}

/* Plain SHA-256 over several parts. */
static bool sha_hash(std::initializer_list<Bytes> parts, uint8_t out[32]) {
    if (!cng().ok) return false;
    BCRYPT_HASH_HANDLE h = nullptr;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(cng().sha, &h, nullptr, 0, nullptr, 0, 0))) return false;
    bool ok = true;
    for (const Bytes& b : parts)
        if (b.n && !BCRYPT_SUCCESS(BCryptHashData(h, (PUCHAR)b.p, (ULONG)b.n, 0))) ok = false;
    if (ok) ok = BCRYPT_SUCCESS(BCryptFinishHash(h, out, 32, 0));
    BCryptDestroyHash(h);
    return ok;
}

/* Per-build key pad. The old format masked the key with host_mix() alone — a
   constant baked into every engine.dll, so one recipe unwrapped every game.
   Now the pad is SHA-256 over this build's random schedule (stored in the
   trailer) with host_mix and the body length folded in, so it differs per
   build and there is no shared constant to subtract. The stored key material
   is XORed with this pad; load derives the same pad and XORs it back. */
static bool key_pad(const uint8_t* schedule, size_t sch_len, uint64_t body_len, uint8_t ks[32]) {
    uint8_t hm[32];
    host_mix(hm);
    uint8_t bl[8];
    put_u64(bl, body_len);
    uint8_t effmix[32];
    static const char kKs[] = "EYX2-ks";
    bool ok = sha_hash({ { schedule, sch_len }, { hm, 32 }, { bl, 8 } }, effmix) &&
              sha_hash({ { effmix, 32 }, { schedule, sch_len }, { kKs, sizeof(kKs) } }, ks);
    wipe(hm, 32);
    wipe(effmix, 32);
    return ok;
}

/* SHA-256 of data[0..n) with the given ranges read as zeros. */
static bool sha256_with_holes(const uint8_t* data, size_t n, std::vector<std::pair<size_t, size_t>> holes,
                              uint8_t out[32]) {
    if (!cng().ok) return false;
    BCRYPT_HASH_HANDLE h = nullptr;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(cng().sha, &h, nullptr, 0, nullptr, 0, 0))) return false;
    std::sort(holes.begin(), holes.end());
    static const uint8_t zeros[64] = {};
    size_t at = 0;
    bool ok = true;
    auto feed = [&](const uint8_t* p, size_t len) {
        while (ok && len) {
            ULONG step = (ULONG)std::min<size_t>(len, 1u << 30);
            ok = BCRYPT_SUCCESS(BCryptHashData(h, (PUCHAR)p, step, 0));
            p += step;
            len -= step;
        }
    };
    for (auto& hole : holes) {
        size_t start = std::min(hole.first, n), end = std::min(hole.first + hole.second, n);
        if (start < at) start = at;
        if (end <= start) continue;
        feed(data + at, start - at);
        for (size_t z = start; ok && z < end; z += 64)
            ok = BCRYPT_SUCCESS(BCryptHashData(h, (PUCHAR)zeros, (ULONG)std::min<size_t>(64, end - z), 0));
        at = end;
    }
    feed(data + at, n - at);
    if (ok) ok = BCRYPT_SUCCESS(BCryptFinishHash(h, out, 32, 0));
    BCryptDestroyHash(h);
    return ok;
}

/* AES-256-GCM. On decrypt, false means the tag didn't match: the file was
   changed, truncated, moved to another name, or made with another key. */
static bool aes_gcm(bool encrypt, const uint8_t key[32], const uint8_t nonce[kNonceLen],
                    const uint8_t* aad, size_t aad_len, const uint8_t* in, size_t n,
                    uint8_t* out, uint8_t mac[kMacLen]) {
    if (!cng().ok || n > 0xFFFFFFF0u) return false;
    BCRYPT_KEY_HANDLE k = nullptr;
    if (!BCRYPT_SUCCESS(BCryptGenerateSymmetricKey(cng().aes, &k, nullptr, 0, (PUCHAR)key, 32, 0))) return false;
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = (PUCHAR)nonce;
    info.cbNonce = (ULONG)kNonceLen;
    info.pbAuthData = (PUCHAR)aad;
    info.cbAuthData = (ULONG)aad_len;
    info.pbTag = mac;
    info.cbTag = (ULONG)kMacLen;
    uint8_t dummy = 0;
    ULONG done = 0;
    NTSTATUS st = encrypt
        ? BCryptEncrypt(k, n ? (PUCHAR)in : &dummy, (ULONG)n, &info, nullptr, 0, n ? out : &dummy, (ULONG)n, &done, 0)
        : BCryptDecrypt(k, n ? (PUCHAR)in : &dummy, (ULONG)n, &info, nullptr, 0, n ? out : &dummy, (ULONG)n, &done, 0);
    BCryptDestroyKey(k);
    return BCRYPT_SUCCESS(st) && done == n;
}

/* ---------------------------------------------------------------- key */

static uint8_t g_key_enc[32];  /* key XOR g_key_mask, so it isn't whole in memory */
static uint8_t g_key_mask[32];

static bool store_key(const uint8_t key[32]) {
    if (!fill_random(g_key_mask, 32)) return false;
    for (int i = 0; i < 32; ++i) g_key_enc[i] = key[i] ^ g_key_mask[i];
    g_key_ok = 1;
    return true;
}

static void reveal_key(uint8_t key[32]) {
    for (int i = 0; i < 32; ++i) key[i] = g_key_enc[i] ^ g_key_mask[i];
}

static const char kAadTag[] = "EYX2";

/* Per-file id (header), per-file key (Strong/Secure), and the GCM AAD.
   The AAD binds the tier and the file's path, so files can't be swapped. */
struct FileParams {
    uint8_t id[kTagLen];
    uint8_t key[32];
    std::string aad;
};

static bool file_params(const uint8_t master[32], int tier, const std::string& rel, FileParams& fp) {
    uint8_t mac[32];
    static const char kId[] = "EYX2-id";
    if (!hmac_sha256(master, 32, { { kId, sizeof(kId) }, { rel.data(), rel.size() } }, mac)) return false;
    std::memcpy(fp.id, mac, kTagLen);
    if (tier >= 2) {
        static const char kFile[] = "EYX2-file";
        if (!hmac_sha256(master, 32, { { kFile, sizeof(kFile) }, { rel.data(), rel.size() } }, fp.key)) return false;
    } else {
        std::memcpy(fp.key, master, 32);
    }
    fp.aad.assign(kAadTag, 4);
    fp.aad.push_back((char)tier);
    fp.aad += rel;
    wipe(mac, 32);
    return true;
}

/* 1 if b starts with this game's id for rel. Needs the key. */
static int has_file_id(const uint8_t* b, size_t n, const std::string& rel) {
    if (!g_key_ok || n < kHeadLen + kMacLen) return 0;
    uint8_t key[32];
    reveal_key(key);
    FileParams fp;
    bool ok = file_params(key, g_protect, rel, fp);
    wipe(key, 32);
    int hit = ok && std::memcmp(b, fp.id, kTagLen) == 0 ? 1 : 0;
    wipe(fp.key, 32);
    return hit;
}

static int looks_encrypted(const std::vector<uint8_t>& b, const std::string& path = {}) {
    if (path.empty()) return 0;
    return has_file_id(b.data(), b.size(), rel_key(path));
}

static std::unordered_set<std::string> g_warned;
static void warn_once(const std::string& msg) {
    if (g_warned.insert(msg).second) engine_log(msg.c_str());
}

/* In place: decrypt raw if it's one of this game's encrypted files.
   false = refused (failed check, or a plain file where an encrypted one
   belongs); raw is cleared then. */
static bool decode_in_place(const std::string& path, std::vector<uint8_t>& raw) {
    if (!g_key_ok || raw.empty()) return true; /* missing or empty: nothing to check */
    std::string rel = rel_key(path);
    if (!has_file_id(raw.data(), raw.size(), rel)) {
        if (path_is_payload(rel)) {
            warn_once("[content] refused unencrypted file in a protected game: " + rel);
            raw.clear();
            return false;
        }
        return true;
    }
    uint8_t key[32];
    reveal_key(key);
    FileParams fp;
    bool ok = file_params(key, g_protect, rel, fp);
    wipe(key, 32);
    size_t n = raw.size() - kHeadLen - kMacLen;
    if (ok) {
        /* In place: no second buffer, so peak memory stays at one copy. */
        uint8_t mac[kMacLen], nonce[kNonceLen];
        std::memcpy(mac, raw.data() + kHeadLen + n, kMacLen);
        std::memcpy(nonce, raw.data() + kTagLen, kNonceLen);
        ok = aes_gcm(false, fp.key, nonce, (const uint8_t*)fp.aad.data(), fp.aad.size(),
                     raw.data() + kHeadLen, n, raw.data() + kHeadLen, mac);
    }
    wipe(fp.key, 32);
    if (!ok) {
        warn_once("[content] integrity check failed: " + rel);
        raw.clear();
        return false;
    }
    std::memmove(raw.data(), raw.data() + kHeadLen, n);
    raw.resize(n);
    return true;
}

/* ---------------------------------------------------------------- temp files
   Things that need a real file (script DLLs, MCI music) get one in a private
   per-run folder: %TEMP%\eyx<pid>_<start time>. It's deleted when the game
   shuts down; folders left by a crash are swept when a protected game starts. */

static std::string g_runDir;
static std::unordered_map<std::string, std::string> g_tempByRel;

static uint64_t process_start_id(HANDLE proc) {
    FILETIME c{}, e{}, k{}, u{};
    if (!GetProcessTimes(proc, &c, &e, &k, &u)) return 0;
    return ((uint64_t)c.dwHighDateTime << 32) | c.dwLowDateTime;
}

static std::string temp_base() {
    char tmp[MAX_PATH];
    DWORD n = GetTempPathA(MAX_PATH, tmp);
    if (n == 0 || n >= MAX_PATH) return {};
    return std::string(tmp, n);
}

static void sweep_stale_runs() {
    static bool done = false;
    if (done) return;
    done = true;
    std::string base = temp_base();
    if (base.empty()) return;
    std::error_code ec;
    for (auto it = fs::directory_iterator(base, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::string name = it->path().filename().string();
        unsigned long pid = 0;
        unsigned long long start = 0;
        if (name.rfind("eyx", 0) != 0 || std::sscanf(name.c_str(), "eyx%lu_%llx", &pid, &start) != 2) continue;
        std::error_code dec;
        if (!it->is_directory(dec)) continue;
        bool alive = false;
        if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid)) {
            alive = process_start_id(p) == (uint64_t)start;
            CloseHandle(p);
        }
        if (!alive) {
            std::error_code rec;
            fs::remove_all(it->path(), rec);
        }
    }
}

static const std::string& run_dir() {
    if (!g_runDir.empty()) return g_runDir;
    sweep_stale_runs();
    std::string base = temp_base();
    if (base.empty()) return g_runDir;
    char name[64];
    std::snprintf(name, sizeof(name), "eyx%lu_%llx", (unsigned long)GetCurrentProcessId(),
                  (unsigned long long)process_start_id(GetCurrentProcess()));
    std::string dir = base + name;
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return g_runDir;
    SetFileAttributesA(dir.c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED);
    g_runDir = dir;
    return g_runDir;
}

static std::string materialize_temp(const std::string& rel, const std::vector<uint8_t>& plain) {
    auto it = g_tempByRel.find(rel);
    if (it != g_tempByRel.end()) {
        std::error_code ec;
        if (fs::exists(it->second, ec)) return it->second;
        g_tempByRel.erase(it);
    }
    const std::string& dir = run_dir();
    if (dir.empty()) return {};
    uint8_t r[8];
    if (!fill_random(r, sizeof(r))) return {};
    char name[32];
    std::snprintf(name, sizeof(name), "%02x%02x%02x%02x%02x%02x%02x%02x", r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
    std::string ext = lower_ext(rel);
    std::string out = dir + "\\" + name + (ext.empty() ? ".bin" : ext);
    if (!write_raw(out, plain.data(), plain.size(),
                   FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED))
        return {};
    g_tempByRel[rel] = out;
    return out;
}

/* Delete a temp file now while something still has it open (POSIX
   semantics, Windows 10+). Works for MCI; Windows refuses for loaded DLLs. */
static bool unlink_open_temp(const std::string& path) {
    HANDLE h = CreateFileA(path.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    struct { DWORD Flags; } info{ 0x1 /* DELETE */ | 0x2 /* POSIX_SEMANTICS */ };
    BOOL ok = SetFileInformationByHandle(h, (FILE_INFO_BY_HANDLE_CLASS)21 /* FileDispositionInfoEx */,
                                         &info, sizeof(info));
    CloseHandle(h);
    return ok != 0;
}

static void clear_temps() {
    g_tempByRel.clear();
    if (g_runDir.empty()) return;
    std::error_code ec;
    fs::remove_all(g_runDir, ec); /* a still-loaded DLL stays; the next start sweeps it */
    if (!fs::exists(g_runDir, ec)) g_runDir.clear();
}

/* ---------------------------------------------------------------- PE + trailer */

struct PeInfo {
    bool ok = false;
    size_t checksum_off = 0, secdir_off = 0;
    size_t cert_off = 0, cert_size = 0;
};

static PeInfo pe_info(const uint8_t* b, size_t n) {
    PeInfo pe;
    if (n < 0x40 || b[0] != 'M' || b[1] != 'Z') return pe;
    uint32_t nt = get_u32(b + 0x3C);
    if ((size_t)nt + 24 + 2 > n || std::memcmp(b + nt, "PE\0\0", 4) != 0) return pe;
    size_t opt = nt + 24;
    uint16_t magic = (uint16_t)(b[opt] | (b[opt + 1] << 8));
    size_t dd = magic == 0x20B ? opt + 112 : opt + 96;
    if (dd + 5 * 8 > n) return pe;
    pe.checksum_off = opt + 64;
    pe.secdir_off = dd + 4 * 8; /* IMAGE_DIRECTORY_ENTRY_SECURITY */
    pe.cert_off = get_u32(b + pe.secdir_off);
    pe.cert_size = get_u32(b + pe.secdir_off + 4);
    pe.ok = true;
    return pe;
}

/* Where the file's own bytes end: before an Authenticode signature, if any. */
static size_t content_end(const uint8_t* b, size_t n, const PeInfo& pe) {
    if (pe.ok && pe.cert_size && pe.cert_off && pe.cert_off + pe.cert_size == n && pe.cert_off <= n)
        return pe.cert_off;
    return n;
}

/* Trailer: schedule[64] mask[32] wrapped[32] seal[32] body_len[8] crc[4]
   stamp^crc[4] = 176. schedule is this build's random key-pad seed. */
static constexpr size_t kSchedLen = 64;
static constexpr size_t kTrOffMask = kSchedLen;        /* 64  */
static constexpr size_t kTrOffWrap = kTrOffMask + 32;  /* 96  */
static constexpr size_t kTrOffSeal = kTrOffWrap + 32;  /* 128 */
static constexpr size_t kTrOffBody = kTrOffSeal + 32;  /* 160 */
static constexpr size_t kTrOffCrc  = kTrOffBody + 8;   /* 168 */
static constexpr size_t kTrOffStmp = kTrOffCrc + 4;    /* 172 */
static constexpr size_t kTrailer   = kTrOffStmp + 4;   /* 176 */
static constexpr size_t kSealLen   = 96;               /* exe + engine.dll + player.dll */
static constexpr uint32_t kStamp[4] = { 0, 0x41D7E2B5u, 0x52E8F3C6u, 0x63F90417u };

/* Tier (1..3) and offset of the trailer, or 0. Allows up to 7 zero bytes of
   alignment padding that signing tools may add before the signature. */
static int find_trailer(const uint8_t* b, size_t n, size_t& t_off) {
    PeInfo pe = pe_info(b, n);
    size_t end = content_end(b, n, pe);
    for (size_t pad = 0; pad < 8; ++pad) {
        if (end < kTrailer + pad) break;
        if (pad && b[end - pad] != 0) break;
        size_t off = end - pad - kTrailer;
        const uint8_t* t = b + off;
        uint32_t crc = get_u32(t + kTrOffCrc);
        if (crc32_bytes(t, kTrOffCrc) != crc) continue;
        uint32_t stamp = get_u32(t + kTrOffStmp) ^ crc;
        for (int tier = 1; tier <= 3; ++tier) {
            if (stamp == kStamp[tier]) { t_off = off; return tier; }
        }
    }
    return 0;
}

/* Key-share slots in engine.dll: magic[16] + payload[16]. */
static size_t find_slot(const uint8_t* b, size_t n, const uint8_t magic[32]) {
    const uint8_t* hit = std::search(b, b + n, std::boyer_moore_horspool_searcher<const uint8_t*>(magic, magic + 16));
    return hit == b + n ? (size_t)-1 : (size_t)(hit - b);
}

/* Hash of a binary, skipping the fields signing changes (checksum, signature
   directory and any appended signature) and the engine.dll key-share slots. */
static bool seal_hash_one(const uint8_t* b, size_t n, bool mask_slots, uint8_t out[32]) {
    PeInfo pe = pe_info(b, n);
    size_t end = content_end(b, n, pe);
    std::vector<std::pair<size_t, size_t>> holes;
    if (pe.ok) { holes.push_back({ pe.checksum_off, 4 }); holes.push_back({ pe.secdir_off, 8 }); }
    if (mask_slots) {
        size_t s1 = find_slot(b, end, g_eyescire_ksplit);
        size_t s2 = find_slot(b, end, g_eyescire_ksplit2);
        if (s1 != (size_t)-1) holes.push_back({ s1 + 16, 16 });
        if (s2 != (size_t)-1) holes.push_back({ s2 + 16, 16 });
    }
    return sha256_with_holes(b, end, holes, out);
}

/* Secure seal input: hash of the .exe body, engine.dll, and EyescirePlayer.dll
   (2D games; a game without one hashes zero bytes there, same on both sides). */
static bool seal_hash(const uint8_t* exe, size_t exe_body, const uint8_t* dll, size_t dll_n,
                      const uint8_t* player, size_t player_n, uint8_t out[kSealLen]) {
    if (!seal_hash_one(exe, exe_body, false, out) ||
        !seal_hash_one(dll, dll_n, true, out + 32))
        return false;
    if (player && player_n) return seal_hash_one(player, player_n, false, out + 64);
    return sha_hash({}, out + 64); /* SHA-256 of nothing: fixed on both sides */
}

/* Keyed with the game's key, so a patched binary can't just be re-hashed. */
static bool seal_compute(const uint8_t key[32], const uint8_t h[kSealLen], uint8_t out[32]) {
    static const char kSeal[] = "EYX2-seal";
    return hmac_sha256(key, 32, { { kSeal, sizeof(kSeal) }, { h, kSealLen } }, out);
}

/* EyescirePlayer.dll next to the game .exe, or empty for a 3D game. */
static std::wstring player_dll_beside(const std::wstring& exe_path) {
    size_t slash = exe_path.find_last_of(L"/\\");
    std::wstring dir = slash == std::wstring::npos ? std::wstring() : exe_path.substr(0, slash + 1);
    std::wstring p = dir + L"EyescirePlayer.dll";
    std::error_code ec;
    return fs::exists(p, ec) ? p : std::wstring();
}

static std::wstring own_dll_path() {
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)&g_eyescire_ksplit, &m))
        return {};
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(m, buf, MAX_PATH);
    return (n == 0 || n >= MAX_PATH) ? std::wstring() : std::wstring(buf, n);
}

/* ------------------------------------------------------------- guard */
/* Secure: a background thread re-checks every 2.5 s that the .exe and
   engine.dll on disk still match the startup seal, and that their code in
   memory still matches those files. On a mismatch it wipes the key at once;
   the game thread then logs, deletes the temp copies and quits. If the game
   hasn't closed 5 s later, the process is ended. */

static constexpr DWORD kGuardIntervalMs = 2500;
static constexpr DWORD kGuardGraceMs = 5000;

static std::wstring g_guard_exe, g_guard_dll, g_guard_player;
static const uint8_t* g_guard_exe_base = nullptr;
static const uint8_t* g_guard_dll_base = nullptr;
static const uint8_t* g_guard_player_base = nullptr;
static size_t g_guard_exe_body = 0;
static uint8_t g_guard_hash[kSealLen];
static HANDLE g_guard_thread = nullptr;
static HANDLE g_guard_stop = nullptr;
static std::atomic<int> g_guard_tripped{ 0 };
static bool g_guard_handled = false;

/* Loaded game-code modules (script/blueprint DLLs) whose in-memory code the
   guard re-checks: a snapshot hash of each one's executable sections taken
   when it loaded, before any tampering. Guarded by a lock: the engine adds
   and removes on the game thread, the guard thread reads. */
struct CodeWatch {
    const uint8_t* base;
    std::vector<std::pair<uint32_t, uint32_t>> ranges; /* rva, size of exec sections */
    uint8_t hash[32];
};
static SRWLOCK g_watch_lock = SRWLOCK_INIT;
static std::vector<CodeWatch> g_watch;
static std::atomic<int> g_anticheat_debugger{ 0 };

static uint16_t get_u16(const uint8_t* d) { uint16_t v; std::memcpy(&v, d, 2); return v; }

/* True if every executable section of the module loaded at `base` matches
   the file's bytes, after applying the file's base relocations. The section
   table comes from the file (covered by the seal), not from memory. */
static bool code_matches_file(const uint8_t* file, size_t n, const uint8_t* base) {
    if (!base || n < 0x40 || file[0] != 'M' || file[1] != 'Z') return false;
    uint32_t nt = get_u32(file + 0x3C);
    if ((size_t)nt + 24 > n || std::memcmp(file + nt, "PE\0\0", 4) != 0) return false;
    uint16_t nsec = get_u16(file + nt + 6);
    uint16_t opt_size = get_u16(file + nt + 20);
    size_t opt = (size_t)nt + 24;
    if (opt + opt_size > n || opt_size < 112 + 6 * 8 || get_u16(file + opt) != 0x20B) return false;
    uint64_t delta = (uint64_t)(uintptr_t)base - get_u64(file + opt + 24);
    uint32_t reloc_rva = get_u32(file + opt + 112 + 5 * 8);
    uint32_t reloc_len = get_u32(file + opt + 112 + 5 * 8 + 4);
    size_t sh = opt + opt_size;
    if (sh + (size_t)nsec * 40 > n) return false;

    size_t reloc_off = 0, reloc_end = 0;
    if (delta && reloc_len) {
        for (uint16_t i = 0; i < nsec; ++i) {
            const uint8_t* s = file + sh + (size_t)i * 40;
            uint32_t va = get_u32(s + 12), raw_len = get_u32(s + 16), raw = get_u32(s + 20);
            if (reloc_rva >= va && reloc_rva - va < raw_len) {
                reloc_off = (size_t)raw + (reloc_rva - va);
                reloc_end = std::min(n, reloc_off + reloc_len);
                break;
            }
        }
        if (!reloc_end) return false;
    }

    bool any = false;
    std::vector<uint8_t> img;
    for (uint16_t i = 0; i < nsec; ++i) {
        const uint8_t* s = file + sh + (size_t)i * 40;
        if (!(get_u32(s + 36) & IMAGE_SCN_MEM_EXECUTE)) continue;
        uint32_t vsize = get_u32(s + 8), va = get_u32(s + 12);
        uint32_t raw_len = get_u32(s + 16), raw = get_u32(s + 20);
        if (!vsize) vsize = raw_len;
        size_t copy = std::min<size_t>(vsize, raw_len);
        if ((size_t)raw + copy > n) return false;
        img.assign(vsize, 0);
        std::memcpy(img.data(), file + raw, copy);
        for (size_t p = reloc_off; p + 8 <= reloc_end;) {
            uint32_t page = get_u32(file + p), block = get_u32(file + p + 4);
            if (block < 8 || p + block > reloc_end) break;
            for (size_t e = p + 8; e + 2 <= p + block; e += 2) {
                uint16_t ent = get_u16(file + e);
                uint32_t rva = page + (ent & 0xFFF);
                if (rva < va || rva - va >= vsize) continue;
                size_t o = rva - va;
                if ((ent >> 12) == IMAGE_REL_BASED_DIR64 && o + 8 <= vsize) {
                    uint64_t v = get_u64(&img[o]) + delta;
                    std::memcpy(&img[o], &v, 8);
                } else if ((ent >> 12) == IMAGE_REL_BASED_HIGHLOW && o + 4 <= vsize) {
                    uint32_t v = get_u32(&img[o]) + (uint32_t)delta;
                    std::memcpy(&img[o], &v, 4);
                }
            }
            p += block;
        }
        if (std::memcmp(img.data(), base + va, vsize) != 0) return false;
        any = true;
    }
    return any;
}

static const uint8_t* module_base_of(const void* addr) {
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)addr, &m))
        return nullptr;
    return (const uint8_t*)m;
}

/* Executable-section ranges (rva, size) of the PE image mapped at base. */
static std::vector<std::pair<uint32_t, uint32_t>> exec_ranges(const uint8_t* base) {
    std::vector<std::pair<uint32_t, uint32_t>> r;
    if (!base || base[0] != 'M' || base[1] != 'Z') return r;
    uint32_t nt = get_u32(base + 0x3C);
    if (std::memcmp(base + nt, "PE\0\0", 4) != 0) return r;
    uint16_t nsec = get_u16(base + nt + 6);
    uint16_t opt_size = get_u16(base + nt + 20);
    size_t sh = (size_t)nt + 24 + opt_size;
    for (uint16_t i = 0; i < nsec; ++i) {
        const uint8_t* s = base + sh + (size_t)i * 40;
        if (!(get_u32(s + 36) & IMAGE_SCN_MEM_EXECUTE)) continue;
        uint32_t vsize = get_u32(s + 8), va = get_u32(s + 12), raw_len = get_u32(s + 16);
        r.push_back({ va, vsize ? vsize : raw_len });
    }
    return r;
}

/* Hash the current bytes of the given exec ranges in the image at base. */
static bool hash_exec(const uint8_t* base, const std::vector<std::pair<uint32_t, uint32_t>>& ranges, uint8_t out[32]) {
    if (!cng().ok || !base) return false;
    BCRYPT_HASH_HANDLE h = nullptr;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(cng().sha, &h, nullptr, 0, nullptr, 0, 0))) return false;
    bool ok = true;
    for (auto& rg : ranges)
        if (rg.second && !BCRYPT_SUCCESS(BCryptHashData(h, (PUCHAR)(base + rg.first), rg.second, 0))) ok = false;
    if (ok) ok = BCRYPT_SUCCESS(BCryptFinishHash(h, out, 32, 0));
    BCryptDestroyHash(h);
    return ok;
}

/* Take a trusted snapshot of a loaded game-code module's executable sections,
   so the guard can tell later if its code was patched in memory. Called right
   after the module loads from authenticated bytes. */
static void guard_watch(const uint8_t* base) {
    if (!base || !g_guard_thread) return; /* only while the Secure guard runs */
    CodeWatch w;
    w.base = base;
    w.ranges = exec_ranges(base);
    if (w.ranges.empty() || !hash_exec(base, w.ranges, w.hash)) return;
    AcquireSRWLockExclusive(&g_watch_lock);
    for (auto& e : g_watch) if (e.base == base) { ReleaseSRWLockExclusive(&g_watch_lock); return; }
    g_watch.push_back(std::move(w));
    ReleaseSRWLockExclusive(&g_watch_lock);
}

static void guard_unwatch(const uint8_t* base) {
    AcquireSRWLockExclusive(&g_watch_lock);
    for (size_t i = 0; i < g_watch.size(); ++i)
        if (g_watch[i].base == base) { g_watch.erase(g_watch.begin() + i); break; }
    ReleaseSRWLockExclusive(&g_watch_lock);
}

static void guard_unwatch_all() {
    AcquireSRWLockExclusive(&g_watch_lock);
    g_watch.clear();
    ReleaseSRWLockExclusive(&g_watch_lock);
}

/* True if the in-memory code of every watched game-code module is unchanged. */
static bool watched_code_ok() {
    bool ok = true;
    AcquireSRWLockShared(&g_watch_lock);
    for (auto& w : g_watch) {
        uint8_t now[32];
        if (!hash_exec(w.base, w.ranges, now) || std::memcmp(now, w.hash, 32) != 0) { ok = false; break; }
    }
    ReleaseSRWLockShared(&g_watch_lock);
    return ok;
}

/* A user- or kernel-mode debugger attached to this process. */
static bool debugger_present() {
    if (IsDebuggerPresent()) return true;
    BOOL remote = FALSE;
    if (CheckRemoteDebuggerPresent(GetCurrentProcess(), &remote) && remote) return true;
    return false;
}

/* One pass. A file that can't be opened is allowed twice in a row (antivirus
   scans can hold it briefly); a third time counts as tampering. */
static bool guard_check(int& open_failures) {
    if (debugger_present()) { g_anticheat_debugger.store(1); return false; }
    MappedFile exe, dll;
    if (!exe.open(g_guard_exe.c_str()) || !dll.open(g_guard_dll.c_str()))
        return ++open_failures < 3;
    MappedFile player;
    const uint8_t* player_data = nullptr;
    size_t player_n = 0;
    if (!g_guard_player.empty()) {
        if (!player.open(g_guard_player.c_str())) return ++open_failures < 3;
        player_data = player.data;
        player_n = player.size;
    }
    open_failures = 0;
    if (g_guard_exe_body > exe.size) return false;
    uint8_t h[kSealLen];
    if (!seal_hash(exe.data, g_guard_exe_body, dll.data, dll.size, player_data, player_n, h)) return false;
    uint8_t diff = 0;
    for (size_t i = 0; i < kSealLen; ++i) diff |= h[i] ^ g_guard_hash[i];
    if (diff) return false;
    if (!code_matches_file(exe.data, exe.size, g_guard_exe_base) ||
        !code_matches_file(dll.data, dll.size, g_guard_dll_base))
        return false;
    if (g_guard_player_base && !code_matches_file(player_data, player_n, g_guard_player_base))
        return false;
    return watched_code_ok();
}

static DWORD WINAPI guard_main(void*) {
    int open_failures = 0;
    while (WaitForSingleObject(g_guard_stop, kGuardIntervalMs) == WAIT_TIMEOUT) {
        if (guard_check(open_failures)) continue;
        wipe(g_key_enc, 32);
        wipe(g_key_mask, 32);
        g_guard_tripped.store(1);
        if (WaitForSingleObject(g_guard_stop, kGuardGraceMs) == WAIT_TIMEOUT)
            TerminateProcess(GetCurrentProcess(), 3);
        break;
    }
    return 0;
}

static void guard_stop() {
    guard_unwatch_all();
    if (!g_guard_thread) return;
    SetEvent(g_guard_stop);
    if (GetCurrentThreadId() != GetThreadId(g_guard_thread))
        WaitForSingleObject(g_guard_thread, 10000);
    CloseHandle(g_guard_thread);
    CloseHandle(g_guard_stop);
    g_guard_thread = nullptr;
    g_guard_stop = nullptr;
}

/* Called while loading a Secure key: the files are mapped and the seal has
   just been verified. Checks the code in memory now, then remembers what the
   thread needs. Also watches EyescirePlayer.dll if it is loaded (2D games). */
static bool guard_prepare(const wchar_t* exe_path, const MappedFile& exe, size_t exe_body,
                          const std::wstring& dll_path, const MappedFile& dll,
                          const std::wstring& player_path, const MappedFile& player,
                          const uint8_t h[kSealLen]) {
    const uint8_t* exe_base = (const uint8_t*)GetModuleHandleW(nullptr);
    const uint8_t* dll_base = module_base_of(&g_eyescire_ksplit);
    if (!code_matches_file(exe.data, exe.size, exe_base) || !code_matches_file(dll.data, dll.size, dll_base))
        return false;
    const uint8_t* player_base = nullptr;
    if (!player_path.empty()) {
        player_base = (const uint8_t*)GetModuleHandleW(L"EyescirePlayer.dll");
        /* If it is already loaded, its in-memory code must match the file. If
           it is not loaded yet (launcher loads it later), engine_dll_load
           watches it then; here we only seal its on-disk bytes. */
        if (player_base && !code_matches_file(player.data, player.size, player_base)) return false;
    }
    g_guard_exe = exe_path;
    g_guard_dll = dll_path;
    g_guard_player = player_path;
    g_guard_exe_base = exe_base;
    g_guard_dll_base = dll_base;
    g_guard_player_base = player_base;
    g_guard_exe_body = exe_body;
    std::memcpy(g_guard_hash, h, kSealLen);
    return true;
}

static void guard_start() {
    guard_stop();
    g_guard_tripped.store(0);
    g_guard_handled = false;
    g_guard_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_guard_stop) return;
    g_guard_thread = CreateThread(nullptr, 64 * 1024, guard_main, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (g_guard_thread) SetThreadPriority(g_guard_thread, THREAD_PRIORITY_BELOW_NORMAL);
    else { CloseHandle(g_guard_stop); g_guard_stop = nullptr; }
}

/* Load the key from an exported game's .exe (the running one, normally).
   `self` is true for the running game: only then does Secure start the guard. */
static int load_key_from_exe(const wchar_t* exe_path, bool self) {
    if (!cng().ok) return 0;
    MappedFile exe;
    if (!exe.open(exe_path)) return 0;
    size_t t_off = 0;
    int tier = find_trailer(exe.data, exe.size, t_off);
    if (!tier) return 0;
    const uint8_t* t = exe.data + t_off;
    const uint8_t* mask = t + kTrOffMask;
    const uint8_t* wrapped = t + kTrOffWrap;
    uint64_t body = get_u64(t + kTrOffBody);
    uint8_t ks[32], key[32];
    if (!key_pad(t, kSchedLen, body, ks)) return 0;
    for (int i = 0; i < 16; ++i) key[i] = wrapped[i] ^ mask[i] ^ ks[i];
    if (tier == 1) {
        for (int i = 16; i < 32; ++i) key[i] = wrapped[i] ^ mask[i] ^ ks[i];
    } else {
        /* This engine.dll is the one the export patched: its slots hold the shares. */
        for (int i = 0; i < 16; ++i) {
            uint8_t s = g_eyescire_ksplit[16 + i];
            if (tier == 3) s ^= g_eyescire_ksplit2[16 + i];
            key[16 + i] = s ^ ks[16 + i];
        }
    }
    wipe(ks, 32);
    if (tier == 3) {
        MappedFile dll, player;
        std::wstring dll_path = own_dll_path();
        std::wstring player_path = player_dll_beside(exe_path);
        const uint8_t* player_data = nullptr;
        size_t player_n = 0;
        if (!player_path.empty() && player.open(player_path.c_str())) {
            player_data = player.data;
            player_n = player.size;
        }
        uint8_t h[kSealLen], seal[32];
        bool ok = body <= t_off && !dll_path.empty() && dll.open(dll_path.c_str()) &&
                  seal_hash(exe.data, (size_t)body, dll.data, dll.size, player_data, player_n, h) &&
                  seal_compute(key, h, seal);
        uint8_t diff = 0;
        for (int i = 0; ok && i < 32; ++i) diff |= seal[i] ^ t[kTrOffSeal + i];
        if (!ok || diff) {
            wipe(key, 32);
            engine_log("[content] Secure tamper check failed: the game's .exe, engine.dll or player was modified");
            return 0;
        }
        if (self && !guard_prepare(exe_path, exe, (size_t)body, dll_path, dll, player_path, player, h)) {
            wipe(key, 32);
            engine_log("[content] Secure tamper check failed: the game's code was modified in memory");
            return 0;
        }
    }
    bool stored = store_key(key);
    wipe(key, 32);
    if (!stored) return 0;
    g_protect = tier;
    sweep_stale_runs();
    if (tier == 3 && self) guard_start();
    return 1;
}

#endif /* _WIN32 */

} // namespace content_crypt

#ifdef _WIN32

extern "C" void engine_content_key_clear() {
    using namespace content_crypt;
    guard_stop();
    wipe(g_key_enc, 32);
    wipe(g_key_mask, 32);
    g_key_ok = 0;
    clear_temps();
}

/* Paths are bound relative to this folder: the export's dist folder when
   encrypting, the game folder when playing. */
extern "C" void engine_content_set_root(const char* dir) {
    content_crypt::g_root = (dir && *dir) ? content_crypt::norm_abs(dir) : std::string();
}

extern "C" void engine_content_set_protect(int level) {
    content_crypt::g_protect = level < 0 ? 0 : (level > 3 ? 3 : level);
}

extern "C" int engine_content_key_loaded() { return content_crypt::g_key_ok; }

extern "C" int engine_content_key_load(const char* exe_path) {
    using namespace content_crypt;
    engine_content_key_clear();
    if (!exe_path || !exe_path[0]) return 0;
    int n = MultiByteToWideChar(CP_ACP, 0, exe_path, -1, nullptr, 0);
    if (n <= 0) return 0;
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_ACP, 0, exe_path, -1, w.data(), n);
    return load_key_from_exe(w.c_str(), false);
}

extern "C" int engine_content_key_load_self() {
    using namespace content_crypt;
    engine_content_key_clear();
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return 0;
    return load_key_from_exe(path, true);
}

extern "C" int engine_content_key_generate() {
    using namespace content_crypt;
    engine_content_key_clear();
    if (!cng().ok) return 0;
    uint8_t key[32];
    bool ok = fill_random(key, 32) && store_key(key);
    wipe(key, 32);
    return ok ? 1 : 0;
}

/* Loose key files were the old format; keys only live inside the .exe now. */
extern "C" int engine_content_key_create(const char*) { return 0; }

extern "C" int engine_content_embed_key_ex(const char* exe_path, const char* dll_path) {
    using namespace content_crypt;
    if (!exe_path || !exe_path[0] || !g_key_ok) return 0;
    std::vector<uint8_t> b = read_raw(exe_path);
    if (b.empty()) return 0;
    size_t t_off = 0;
    if (find_trailer(b.data(), b.size(), t_off)) b.resize(t_off); /* re-export: drop the old one */
    while (!b.empty() && b.size() % 8 && b.back() == 0) b.pop_back();
    size_t body = b.size();

    int tier = g_protect < 1 ? 1 : g_protect;
    if (tier >= 2 && (!dll_path || !dll_path[0])) tier = 1;

    uint8_t key[32], ks[32], mask[32], t[kTrailer];
    uint8_t* sched = t;
    uint8_t* wrapped = t + kTrOffWrap;
    reveal_key(key);
    /* Per-build random schedule drives the key pad: no shared constant. */
    bool ok = fill_random(sched, kSchedLen) && fill_random(mask, 32) &&
              key_pad(sched, kSchedLen, body, ks);
    std::memcpy(t + kTrOffMask, mask, 32);
    for (int i = 0; i < 16; ++i) wrapped[i] = key[i] ^ mask[i] ^ ks[i];
    if (tier == 1) {
        for (int i = 16; i < 32; ++i) wrapped[i] = key[i] ^ mask[i] ^ ks[i];
    } else if (ok) {
        ok = fill_random(wrapped + 16, 16); /* filler where Standard keeps the second half */
        std::vector<uint8_t> dll = read_raw(dll_path);
        size_t s1 = find_slot(dll.data(), dll.size(), g_eyescire_ksplit);
        size_t s2 = find_slot(dll.data(), dll.size(), g_eyescire_ksplit2);
        if (dll.empty() || s1 == (size_t)-1 || (tier == 3 && s2 == (size_t)-1)) ok = false;
        if (ok) {
            uint8_t r[16];
            ok = fill_random(r, 16);
            for (int i = 0; i < 16; ++i) {
                uint8_t hi = key[16 + i] ^ ks[16 + i];
                if (tier == 3) {
                    dll[s1 + 16 + i] = hi ^ r[i];
                    dll[s2 + 16 + i] = r[i];
                } else {
                    dll[s1 + 16 + i] = hi;
                }
            }
            wipe(r, 16);
            ok = ok && write_raw(dll_path, dll.data(), dll.size());
        }
        if (ok && tier == 3) {
            /* Seal the exe, engine.dll, and EyescirePlayer.dll beside the exe. */
            int wn = MultiByteToWideChar(CP_ACP, 0, exe_path, -1, nullptr, 0);
            std::wstring exw((size_t)(wn > 0 ? wn : 1), L'\0');
            if (wn > 0) MultiByteToWideChar(CP_ACP, 0, exe_path, -1, exw.data(), wn);
            std::wstring pw = player_dll_beside(exw);
            std::vector<uint8_t> player;
            if (!pw.empty()) {
                MappedFile pf;
                if (pf.open(pw.c_str())) player.assign(pf.data, pf.data + pf.size);
            }
            uint8_t h[kSealLen];
            ok = seal_hash(b.data(), body, dll.data(), dll.size(),
                           player.empty() ? nullptr : player.data(), player.size(), h) &&
                 seal_compute(key, h, t + kTrOffSeal);
        } else if (ok) {
            ok = fill_random(t + kTrOffSeal, 32); /* Strong: seal slot is random filler */
        }
        if (s1 != (size_t)-1) wipe(dll.data() + s1 + 16, 16); /* our copy of the share */
        if (s2 != (size_t)-1) wipe(dll.data() + s2 + 16, 16);
    }
    if (tier == 1 && ok) ok = fill_random(t + kTrOffSeal, 32); /* Standard: seal slot is filler */
    wipe(key, 32);
    wipe(ks, 32);
    wipe(mask, 32);
    if (!ok) {
        engine_log("[content] could not embed the content key");
        return 0;
    }
    put_u64(t + kTrOffBody, body);
    uint32_t crc = crc32_bytes(t, kTrOffCrc);
    put_u32(t + kTrOffCrc, crc);
    put_u32(t + kTrOffStmp, kStamp[tier] ^ crc);
    /* Pad so the trailer ends 8-byte aligned: signing then adds no padding. */
    b.resize(body + ((8 - body % 8) % 8), 0);
    b.insert(b.end(), t, t + kTrailer);
    wipe(t, kTrailer);
    return write_raw(exe_path, b.data(), b.size());
}

extern "C" int engine_content_embed_key(const char* exe_path) {
    return engine_content_embed_key_ex(exe_path, nullptr);
}

extern "C" int engine_content_should_encrypt(const char* path) {
    return path ? content_crypt::path_is_payload(path) : 0;
}

extern "C" int engine_content_encrypt_file(const char* src, const char* dst) {
    using namespace content_crypt;
    if (!src || !dst || !g_key_ok) return 0;
    std::error_code ec;
    if (!fs::exists(src, ec)) return 0;
    std::vector<uint8_t> plain = read_raw(src);
    std::string rel = rel_key(dst);
    uint8_t key[32];
    reveal_key(key);
    FileParams fp;
    bool ok = file_params(key, g_protect, rel, fp);
    wipe(key, 32);
    std::vector<uint8_t> out(kHeadLen + plain.size() + kMacLen);
    if (ok) {
        std::memcpy(out.data(), fp.id, kTagLen);
        ok = fill_random(out.data() + kTagLen, kNonceLen) &&
             aes_gcm(true, fp.key, out.data() + kTagLen, (const uint8_t*)fp.aad.data(), fp.aad.size(),
                     plain.data(), plain.size(), out.data() + kHeadLen, out.data() + kHeadLen + plain.size());
    }
    wipe(fp.key, 32);
    if (!plain.empty()) wipe(plain.data(), plain.size());
    return ok ? write_raw(dst, out.data(), out.size()) : 0;
}

/* Read a game file, decrypting it if it's encrypted. Empty if it was refused. */
static std::vector<uint8_t> content_read_bytes(const std::string& path) {
    auto b = content_crypt::read_raw(path);
    content_crypt::decode_in_place(path, b);
    return b;
}

/* True if this file is one of the game's encrypted files (header check only). */
static bool content_is_encrypted(const std::string& path) {
    using namespace content_crypt;
    if (!g_key_ok) return false;
    uint8_t head[kHeadLen + kMacLen];
    size_t n = read_head(path, head, sizeof(head));
    return n && has_file_id(head, n, rel_key(path));
}

/* A plain file path for APIs that need one (DLLs, MCI). Unencrypted files
   come back unchanged; encrypted ones as a private temp copy. Empty if refused. */
static std::string content_resolve_path(const std::string& path) {
    using namespace content_crypt;
    if (!g_key_ok) return path; /* editor / unprotected game: no reads at all */
    std::string rel = rel_key(path);
    auto it = g_tempByRel.find(rel);
    if (it != g_tempByRel.end()) {
        std::error_code ec;
        if (fs::exists(it->second, ec)) return it->second;
    }
    uint8_t head[kHeadLen + kMacLen];
    size_t n = read_head(path, head, sizeof(head));
    if (n == 0) return path; /* missing or empty: the caller reports it */
    if (!has_file_id(head, n, rel)) {
        if (path_is_payload(rel)) {
            warn_once("[content] refused unencrypted file in a protected game: " + rel);
            return {};
        }
        return path;
    }
    auto b = read_raw(path);
    if (!decode_in_place(path, b)) return {};
    std::string out = materialize_temp(rel, b);
    if (!b.empty()) wipe(b.data(), b.size());
    return out;
}

/* Delete a temp copy from content_resolve_path once its user has it open. */
static void content_temp_release(const std::string& temp_path, const std::string& src_path) {
    using namespace content_crypt;
    if (temp_path.empty() || temp_path == src_path) return;
    if (unlink_open_temp(temp_path)) g_tempByRel.erase(rel_key(src_path));
}

static void content_temps_cleanup() {
    content_crypt::guard_stop();
    content_crypt::clear_temps();
}

/* Game thread, every pump: act on a failed Secure re-check. */
static void content_guard_tick() {
    using namespace content_crypt;
    if (!g_guard_tripped.load() || g_guard_handled) return;
    g_guard_handled = true;
    g_key_ok = 0;
    if (g_anticheat_debugger.load())
        engine_log("[content] Secure: a debugger was attached while running - closing");
    else
        engine_log("[content] Secure tamper check failed: the game's code changed while running - closing");
    clear_temps();
    engine_quit();
}

/* ---------------------------------------------------------- anti-cheat (opt-in)
   Lightweight, offline-only deterrents for value-editing cheats. These raise
   the bar against casual tools (Cheat Engine and the like); they do not stop a
   determined attacker, which needs server authority or a kernel anti-cheat. */

namespace content_crypt {
struct GInt { int64_t enc; int64_t mask; uint64_t sig; };
static std::unordered_map<int, GInt> g_gints;
static int g_gintNext = 1;
static std::atomic<int> g_valueTamper{ 0 };
static uint8_t g_gsalt[16];
static bool g_gsaltReady = false;

static uint64_t gint_sig(int handle, int64_t v) {
    if (!g_gsaltReady) { if (!fill_random(g_gsalt, 16)) std::memset(g_gsalt, 0xA5, 16); g_gsaltReady = true; }
    uint8_t buf[12];
    put_u32(buf, (uint32_t)handle);
    put_u64(buf + 4, (uint64_t)v);
    uint8_t o[32];
    if (!sha_hash({ { g_gsalt, 16 }, { buf, 12 } }, o)) return (uint64_t)v;
    uint64_t s;
    std::memcpy(&s, o, 8);
    return s;
}
} // namespace content_crypt

/* A debugger attached right now (live check, for scripts that want to react). */
extern "C" int engine_anticheat_debugger() {
    return content_crypt::debugger_present() ? 1 : 0;
}

/* True once any guarded value was found edited from outside, or a debugger
   was seen. Scripts can poll this and end the game their own way. */
extern "C" int engine_anticheat_tripped() {
    using namespace content_crypt;
    return (g_valueTamper.load() || g_anticheat_debugger.load() || debugger_present()) ? 1 : 0;
}

/* Guarded integer: stored masked with a checksum, so a tool that finds and
   edits the raw value in memory is detected on the next read. */
extern "C" int engine_guard_int_new(long long value) {
    using namespace content_crypt;
    int h = g_gintNext++;
    GInt g;
    uint8_t m[8];
    if (!fill_random(m, 8)) std::memset(m, 0x5C, 8);
    std::memcpy(&g.mask, m, 8);
    g.enc = (int64_t)value ^ g.mask;
    g.sig = gint_sig(h, (int64_t)value);
    g_gints[h] = g;
    return h;
}

extern "C" long long engine_guard_int_get(int handle) {
    using namespace content_crypt;
    auto it = g_gints.find(handle);
    if (it == g_gints.end()) return 0;
    int64_t v = it->second.enc ^ it->second.mask;
    if (gint_sig(handle, v) != it->second.sig) { g_valueTamper.store(1); }
    return (long long)v;
}

extern "C" void engine_guard_int_set(int handle, long long value) {
    using namespace content_crypt;
    auto it = g_gints.find(handle);
    if (it == g_gints.end()) return;
    it->second.enc = (int64_t)value ^ it->second.mask;
    it->second.sig = gint_sig(handle, (int64_t)value);
}

extern "C" void engine_guard_int_free(int handle) {
    content_crypt::g_gints.erase(handle);
}

/* Snapshot a just-loaded game-code module so the Secure guard re-checks its
   in-memory code. No-op unless a Secure game is running. */
extern "C" void engine_content_guard_watch(const void* module_base) {
    content_crypt::guard_watch((const uint8_t*)module_base);
}
extern "C" void engine_content_guard_unwatch(const void* module_base) {
    content_crypt::guard_unwatch((const uint8_t*)module_base);
}

#else /* Linux: exports ship unencrypted. */

namespace content_crypt {
static std::vector<uint8_t> read_raw(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
static int looks_encrypted(const std::vector<uint8_t>&, const std::string& = {}) { return 0; }
} // namespace content_crypt

extern "C" void engine_content_key_clear() {}
extern "C" void engine_content_set_root(const char*) {}
extern "C" void engine_content_set_protect(int) {}
extern "C" int engine_content_key_loaded() { return 0; }
extern "C" int engine_content_key_load(const char*) { return 0; }
extern "C" int engine_content_key_load_self() { return 0; }
extern "C" int engine_content_key_generate() { return 0; }
extern "C" int engine_content_key_create(const char*) { return 0; }
extern "C" int engine_content_embed_key_ex(const char*, const char*) { return 0; }
extern "C" int engine_content_embed_key(const char*) { return 0; }
extern "C" int engine_content_should_encrypt(const char* path) {
    return path ? content_crypt::path_is_payload(path) : 0;
}
extern "C" int engine_content_encrypt_file(const char*, const char*) { return 0; }
static std::vector<uint8_t> content_read_bytes(const std::string& path) { return content_crypt::read_raw(path); }
static bool content_is_encrypted(const std::string&) { return false; }
static std::string content_resolve_path(const std::string& path) { return path; }
static void content_temp_release(const std::string&, const std::string&) {}
static void content_temps_cleanup() {}
static void content_guard_tick() {}
extern "C" int engine_anticheat_debugger() { return 0; }
extern "C" int engine_anticheat_tripped() { return 0; }
/* Guarded numbers are kept masked, so a search of the memory does not find them. */
struct GuardInt { long long masked, mask; };
static std::unordered_map<int, GuardInt> g_guardInts;
extern "C" void engine_guard_int_set(int handle, long long value) {
    auto it = g_guardInts.find(handle);
    if (it == g_guardInts.end()) return;
    static std::mt19937_64 rng{ std::random_device{}() };
    it->second.mask = (long long)rng();
    it->second.masked = value ^ it->second.mask;
}
extern "C" int engine_guard_int_new(long long value) {
    static int next = 1;
    const int handle = next++;
    g_guardInts[handle] = {};
    engine_guard_int_set(handle, value);
    return handle;
}
extern "C" long long engine_guard_int_get(int handle) {
    auto it = g_guardInts.find(handle);
    return it == g_guardInts.end() ? 0 : it->second.masked ^ it->second.mask;
}
extern "C" void engine_guard_int_free(int handle) { g_guardInts.erase(handle); }
extern "C" void engine_content_guard_watch(const void*) {}
extern "C" void engine_content_guard_unwatch(const void*) {}

#endif

extern "C" int engine_content_ship_file(const char* src, const char* dst, int encrypt) {
    OS_PATH(src); OS_PATH(dst);
    if (!src || !dst) return 0;
    if (encrypt && engine_content_key_loaded() && content_crypt::path_is_payload(dst))
        return engine_content_encrypt_file(src, dst);
    std::error_code ec;
    fs::path d(dst);
    if (d.has_parent_path()) fs::create_directories(d.parent_path(), ec);
    fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
    return ec ? 0 : 1;
}

extern "C" int engine_content_ship_tree(const char* src, const char* dst, int encrypt) {
    OS_PATH(src); OS_PATH(dst);
    if (!src || !dst) return 0;
    std::error_code ec;
    if (!fs::exists(src, ec)) return 0;
    fs::create_directories(dst, ec);
    for (fs::recursive_directory_iterator it(src, ec), end; it != end; it.increment(ec)) {
        if (ec) { ec.clear(); continue; }
        const fs::path& p = it->path();
        std::error_code sec;
        if (!it->is_regular_file(sec)) continue;
        /* Left over from building scripts, here or for Linux: a game never reads them. */
        const std::string ext = p.extension().string();
        if (ext == ".lib" || ext == ".exp" || ext == ".so") continue;
        fs::path rel = fs::relative(p, src, ec);
        if (ec) { ec.clear(); continue; }
        std::string out = (fs::path(dst) / rel).string();
        if (!engine_content_ship_file(p.string().c_str(), out.c_str(), encrypt)) return 0;
    }
    return 1;
}

extern "C" int engine_content_ship_extensions(const char* src, const char* dst, int encrypt) {
    OS_PATH(src); OS_PATH(dst);
    if (!src || !dst) return 0;
    std::error_code ec;
    if (!fs::is_directory(src, ec)) return 0;
    fs::create_directories(dst, ec);
    for (auto& entry : fs::directory_iterator(src, ec)) {
        if (ec) { ec.clear(); continue; }
        if (!entry.is_directory()) continue;
        std::string id = entry.path().filename().string();
        std::string outDir = (fs::path(dst) / id).string();
        fs::create_directories(outDir, ec);
        for (auto& fent : fs::directory_iterator(entry.path(), ec)) {
            if (ec) { ec.clear(); continue; }
            if (!fent.is_regular_file()) continue;
            std::string name = fent.path().filename().string();
            if (!content_crypt::path_is_ext_ship(name)) continue;
            std::string out = (fs::path(outDir) / name).string();
            if (!engine_content_ship_file(fent.path().string().c_str(), out.c_str(), encrypt)) return 0;
        }
    }
    return 1;
}
