/* In-memory DLL loader for protected games.

   Maps a decrypted script/extension DLL straight from memory and runs it, so
   the plaintext never touches the disk. Uses only documented APIs
   (VirtualAlloc, RtlAddFunctionTable, VirtualProtect, LoadLibrary for the
   module's own import dependencies).

   The modules it loads must be built with -femulated-tls so they carry no
   static thread-local storage: a from-scratch loader cannot register static
   TLS without undocumented ntdll internals. Export builds set NEXA_CXXFLAGS
   accordingly; see the editor's build/export code. Everything else a game DLL
   needs — base relocations, imports, section permissions, SEH/C++ exception
   tables, TLS callbacks and DllMain — is handled here.

   Included into engine.cpp. Non-Windows builds ship unencrypted and never use
   this; the stubs below keep the call sites simple. */

#ifdef _WIN32

namespace mem_module {

struct Module {
    uint8_t* base = nullptr;
    size_t image_size = 0;
    void* ftable = nullptr; /* RUNTIME_FUNCTION table registered for unwinding */
    bool entry_called = false;
};

static uint16_t mm_u16(const uint8_t* p) { uint16_t v; std::memcpy(&v, p, 2); return v; }
static uint32_t mm_u32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
static uint64_t mm_u64(const uint8_t* p) { uint64_t v; std::memcpy(&v, p, 8); return v; }

/* Map `data` (a full PE image, n bytes) into memory and run it. Returns a
   Module* or nullptr; on failure nothing is left mapped. */
static Module* load(const uint8_t* data, size_t n) {
    if (n < 0x40 || data[0] != 'M' || data[1] != 'Z') return nullptr;
    uint32_t nt = mm_u32(data + 0x3C);
    if ((size_t)nt + 24 > n || std::memcmp(data + nt, "PE\0\0", 4) != 0) return nullptr;
    const uint8_t* opt = data + nt + 24;
    uint16_t opt_size = mm_u16(data + nt + 20);
    uint16_t nsec = mm_u16(data + nt + 6);
    if ((size_t)(opt - data) + opt_size > n || mm_u16(opt) != 0x20B) return nullptr; /* PE32+ only */
    uint64_t img_base = mm_u64(opt + 24);
    uint32_t size_img = mm_u32(opt + 56);
    uint32_t size_hdr = mm_u32(opt + 60);
    uint32_t entry_rva = mm_u32(opt + 16);
    const uint8_t* dd = opt + 112; /* data directories (PE32+) */
    uint32_t exp_rva = mm_u32(dd + 0 * 8);
    uint32_t imp_rva = mm_u32(dd + 1 * 8);
    uint32_t exc_rva = mm_u32(dd + 3 * 8), exc_sz = mm_u32(dd + 3 * 8 + 4);
    uint32_t rel_rva = mm_u32(dd + 5 * 8), rel_sz = mm_u32(dd + 5 * 8 + 4);
    uint32_t tls_rva = mm_u32(dd + 9 * 8);
    const uint8_t* sh = opt + opt_size;
    if ((size_t)(sh - data) + (size_t)nsec * 40 > n || !size_img || size_hdr > n) return nullptr;

    uint8_t* base = (uint8_t*)VirtualAlloc((void*)img_base, size_img, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!base) base = (uint8_t*)VirtualAlloc(nullptr, size_img, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!base) return nullptr;

    std::memcpy(base, data, size_hdr);
    for (uint16_t i = 0; i < nsec; ++i) {
        const uint8_t* s = sh + (size_t)i * 40;
        uint32_t va = mm_u32(s + 12), raw_sz = mm_u32(s + 16), raw = mm_u32(s + 20), vsz = mm_u32(s + 8);
        size_t cpy = vsz ? std::min<size_t>(raw_sz, vsz) : raw_sz;
        if ((size_t)va + cpy > size_img || (size_t)raw + cpy > n) { VirtualFree(base, 0, MEM_RELEASE); return nullptr; }
        if (raw && cpy) std::memcpy(base + va, data + raw, cpy);
    }

    /* Base relocations. */
    int64_t delta = (int64_t)((uint64_t)(uintptr_t)base - img_base);
    if (delta && rel_sz) {
        const uint8_t* r = base + rel_rva;
        const uint8_t* rend = r + rel_sz;
        while (r + 8 <= rend) {
            uint32_t page = mm_u32(r), blk = mm_u32(r + 4);
            if (blk < 8 || r + blk > rend) break;
            for (const uint8_t* e = r + 8; e + 2 <= r + blk; e += 2) {
                uint16_t ent = mm_u16(e);
                int type = ent >> 12;
                uint32_t off = ent & 0xFFF;
                if (type == IMAGE_REL_BASED_DIR64) {
                    uint64_t v = mm_u64(base + page + off) + delta;
                    std::memcpy(base + page + off, &v, 8);
                } else if (type == IMAGE_REL_BASED_HIGHLOW) {
                    uint32_t v = mm_u32(base + page + off) + (uint32_t)delta;
                    std::memcpy(base + page + off, &v, 4);
                }
            }
            r += blk;
        }
    }

    /* Imports: load each dependency normally (engine.dll, libc++.dll, UCRT …
       — these are shipped alongside, not protected content) and fill the IAT. */
    if (imp_rva) {
        const uint8_t* imp = base + imp_rva;
        while (mm_u32(imp + 12)) {
            const char* dll_name = (const char*)(base + mm_u32(imp + 12));
            HMODULE dep = LoadLibraryA(dll_name);
            if (!dep) {
                engine_log((std::string("[content] in-memory load: missing dependency ") + dll_name).c_str());
                VirtualFree(base, 0, MEM_RELEASE);
                return nullptr;
            }
            uint32_t oft = mm_u32(imp + 0), ft = mm_u32(imp + 16);
            const uint8_t* lookup = base + (oft ? oft : ft);
            uint8_t* iat = base + ft;
            while (mm_u64(lookup)) {
                uint64_t e = mm_u64(lookup);
                FARPROC fn = (e & 0x8000000000000000ULL)
                    ? GetProcAddress(dep, (LPCSTR)(uintptr_t)(e & 0xFFFF))
                    : GetProcAddress(dep, (const char*)(base + (uint32_t)e + 2));
                uint64_t fv = (uint64_t)fn;
                std::memcpy(iat, &fv, 8);
                lookup += 8;
                iat += 8;
            }
            imp += 20;
        }
    }

    /* Section permissions. */
    for (uint16_t i = 0; i < nsec; ++i) {
        const uint8_t* s = sh + (size_t)i * 40;
        uint32_t va = mm_u32(s + 12), vsz = mm_u32(s + 8), raw_sz = mm_u32(s + 16), ch = mm_u32(s + 36);
        size_t sz = vsz ? vsz : raw_sz;
        if (!sz) continue;
        bool x = (ch & IMAGE_SCN_MEM_EXECUTE) != 0, w = (ch & IMAGE_SCN_MEM_WRITE) != 0;
        DWORD prot = x ? (w ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ) : (w ? PAGE_READWRITE : PAGE_READONLY);
        DWORD old;
        VirtualProtect(base + va, sz, prot, &old);
    }
    DWORD old;
    VirtualProtect(base, size_hdr, PAGE_READONLY, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);

    Module* m = new Module{ base, size_img, nullptr, false };

    /* Exception/unwind tables, so C++ exceptions thrown in the module work. */
    if (exc_rva && exc_sz) {
        m->ftable = base + exc_rva;
        RtlAddFunctionTable((PRUNTIME_FUNCTION)(base + exc_rva),
                            exc_sz / (uint32_t)sizeof(RUNTIME_FUNCTION), (DWORD64)(uintptr_t)base);
    }

    /* TLS callbacks (static TLS data is unused: modules are built -femulated-tls). */
    if (tls_rva) {
        const uint8_t* tls = base + tls_rva;
        uint64_t cbs = mm_u64(tls + 24); /* AddressOfCallBacks */
        if (cbs) {
            auto* cb = (PIMAGE_TLS_CALLBACK*)(uintptr_t)cbs;
            for (; *cb; ++cb) (*cb)(base, DLL_PROCESS_ATTACH, nullptr);
        }
    }

    /* DllMain. */
    if (entry_rva) {
        auto dllmain = (BOOL(WINAPI*)(HINSTANCE, DWORD, LPVOID))(base + entry_rva);
        m->entry_called = true;
        if (!dllmain((HINSTANCE)base, DLL_PROCESS_ATTACH, nullptr)) {
            if (m->ftable) RtlDeleteFunctionTable((PRUNTIME_FUNCTION)m->ftable);
            VirtualFree(base, 0, MEM_RELEASE);
            delete m;
            return nullptr;
        }
    }
    (void)exp_rva;
    return m;
}

static void* sym(Module* m, const char* name) {
    if (!m || !name) return nullptr;
    const uint8_t* b = m->base;
    uint32_t nt = mm_u32(b + 0x3C);
    const uint8_t* dd = b + nt + 24 + 112;
    uint32_t exp_rva = mm_u32(dd + 0);
    if (!exp_rva) return nullptr;
    const uint8_t* ex = b + exp_rva;
    uint32_t n_names = mm_u32(ex + 24);
    uint32_t funcs = mm_u32(ex + 28), names = mm_u32(ex + 32), ords = mm_u32(ex + 36);
    for (uint32_t i = 0; i < n_names; ++i) {
        const char* nm = (const char*)(b + mm_u32(b + names + i * 4));
        if (std::strcmp(nm, name) == 0) {
            uint16_t o = mm_u16(b + ords + i * 2);
            return (void*)(b + mm_u32(b + funcs + (size_t)o * 4));
        }
    }
    return nullptr;
}

static const uint8_t* module_base(Module* m) { return m ? m->base : nullptr; }

static void free_(Module* m) {
    if (!m) return;
    uint32_t nt = mm_u32(m->base + 0x3C);
    uint32_t entry_rva = mm_u32(m->base + nt + 24 + 16);
    if (m->entry_called && entry_rva) {
        auto dllmain = (BOOL(WINAPI*)(HINSTANCE, DWORD, LPVOID))(m->base + entry_rva);
        dllmain((HINSTANCE)m->base, DLL_PROCESS_DETACH, nullptr);
    }
    if (m->ftable) RtlDeleteFunctionTable((PRUNTIME_FUNCTION)m->ftable);
    VirtualFree(m->base, 0, MEM_RELEASE);
    delete m;
}

} // namespace mem_module

#endif /* _WIN32 */
