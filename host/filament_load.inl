/* Loads the Filament bridge (filament_bridge.dll, libfilament_bridge.so) from
   beside the engine library. This file only calls it through the C API. */

static HMODULE g_filMod = nullptr;
static int g_filTried = 0;

static int (*p_fb_init)(void*) = nullptr;
static void (*p_fb_shutdown)() = nullptr;
static int (*p_fb_ok)() = nullptr;
static const char* (*p_fb_last_error)() = nullptr;
static void (*p_fb_begin)(float, float, float, float, float, float, float, float, float,
                          float, float, int, int, int, int, int, int, int, int, int, int, int, float) = nullptr;
static void (*p_fb_sun)(float, float, float, float, float, float, float, int) = nullptr;
static void (*p_fb_point)(float, float, float, float, float, float, float, float) = nullptr;
static void (*p_fb_spot)(float, float, float, float, float, float, float, float, float, float, float, float, float) = nullptr;
static void (*p_fb_ambient)(float, float, float) = nullptr;
static void (*p_fb_sky)(const unsigned char* const*, const int*, const char*) = nullptr;
static void (*p_fb_prim)(int, const float*, int, int, int, int, int, int) = nullptr;
static void (*p_fb_mat_params)(float, float, float, float, float) = nullptr;
static void (*p_fb_skin)(const unsigned short*, const float*, const float*, int) = nullptr;
static void (*p_fb_mat_surface)(float, float, const unsigned char*, int, int) = nullptr;
static void (*p_fb_glass)(int, int, const float*, const float*, int, const float*, int, int, int,
                          const float*, int, const unsigned char*, int, unsigned) = nullptr;
static void (*p_fb_sprite_add)(float, float) = nullptr;
static void (*p_fb_sprite_batch)(const void*, const unsigned char*, int, int, const float*, const unsigned char*, int, float, float) = nullptr;
static void (*p_fb_weather)(const float*, int, const unsigned char*, int, unsigned) = nullptr;
static void (*p_fb_prim_maps)(int, const float*, int, int, int, int, int, int,
                              const unsigned char*, int, int, const unsigned char*, int, int,
                              const unsigned char*, int, int, const unsigned char*, int, int,
                              const unsigned char*, int, int) = nullptr;
static void (*p_fb_model)(const void*, const float*, const float*, const float*, int, const float*,
                          int, int, int, int, int, const unsigned char*, int, int,
                          const unsigned char*, int, int, const unsigned char*, int, int,
                          const unsigned char*, int, int, const unsigned char*, int, int) = nullptr;
static void (*p_fb_model_forget)(const void*) = nullptr;
static void (*p_fb_sheet)(const void*, const float*, int, int, int, int, int, int, int,
                          const unsigned char*, int, int, const unsigned char*, int, int,
                          const unsigned char*, int, int, const unsigned char*, int, int,
                          const unsigned char*, int, int) = nullptr;
static void (*p_fb_tris)(const float*, const float*, int, const float*, int, int, int, int, int, int, int, int) = nullptr;
static void (*p_fb_line)(float, float, float, float, float, float, int, int, int, int, int) = nullptr;
static void (*p_fb_sprite)(const void*, const unsigned char*, int, int, const float*, const float*, int, int, int, int) = nullptr;
static void (*p_fb_screen)(float, float, float, float, int, int, int, int) = nullptr;
static int (*p_fb_project)(float, float, float, float*, float*) = nullptr;
static void (*p_fb_overlay)(const void*, int, int) = nullptr;
static int (*p_fb_draw)(int) = nullptr;
static void (*p_fb_vsync)(int) = nullptr;   /* optional: older bridges always wait */
static void (*p_fb_resizing)() = nullptr;   /* optional */
static void (*p_fb_view)(int, int, int, int, int, int) = nullptr;   /* optional: split screen */
static void (*p_fb_part_done)() = nullptr;
static int (*p_fb_prepare)(int*, int*) = nullptr;   /* optional: without it no "Preparing shaders" */
static void (*p_fb_build_note)(void (*)()) = nullptr;   /* optional */
static int (*p_fb_take_capture)(unsigned char*, int, int*, int*) = nullptr;
static void (*p_fb_post)(const float*, int) = nullptr;  /* optional: older bridges lack it */
static void (*p_fb_emissive)(float, float, float, const unsigned char*, int, int) = nullptr;  /* optional */
static void (*p_fb_probe)(int, float, float, float, int) = nullptr;            /* optional */
static void (*p_fb_mirror)(const float*, int, int, int) = nullptr;             /* optional */
static void (*p_fb_water)(const float*, int, int, int,
                          float, float, float, float, float) = nullptr;          /* optional */
static void (*p_fb_water_look)(const float*, int) = nullptr;                     /* optional */
static void (*p_fb_water_ripples)(const float*, int, const float*, int) = nullptr;  /* optional */
static void (*p_fb_water_waves)(const float*, int, const float*, int,
                                const unsigned char*, int, unsigned) = nullptr;  /* optional */
static void (*p_fb_wind)(float, float, float) = nullptr;                         /* optional */
static void (*p_fb_benders)(const float*, int) = nullptr;                        /* optional */
static void (*p_fb_scatter)(int, const float*, const unsigned char*, int, int, int,
                            const float*) = nullptr;                             /* optional */
static void (*p_fb_tree)(int, const float*, const float*) = nullptr;            /* optional */
static void (*p_fb_forest)(int, const float*, const float*, int, int) = nullptr; /* optional */
static void (*p_fb_season)(float, float) = nullptr;                             /* optional */
static void (*p_fb_light_shadow)(int, float) = nullptr;                       /* optional */
static void (*p_fb_shadows)(const float*, int) = nullptr;                    /* optional */
static void (*p_fb_vertex)(int, float) = nullptr;                            /* optional */
static void (*p_fb_vfog)(const float*, int) = nullptr;                          /* optional */
static void (*p_fb_fog_volume)(const float*, float, float, float, float, float) = nullptr; /* optional */
static void (*p_fb_trail)(const float*, const float*, const float*, int, int, float, float) = nullptr; /* optional */
static void (*p_fb_particles)(unsigned long long, int, const float*, int, const float*, int,
                              const void*, const unsigned char*, int, int) = nullptr; /* optional */
static void (*p_fb_terrain)(int, const float*, const float*, int, int, const unsigned char*, int, const float*,
                            const unsigned char* const*, const int*) = nullptr; /* optional */
static void (*p_fb_terrain_maps)(const unsigned char* const*, const int*) = nullptr; /* optional */
static int (*p_fb_plants)(unsigned long long, const unsigned char*, size_t, const float*) = nullptr; /* optional */
static void (*p_fb_forest2)(int, const float*, const float*, int, int) = nullptr; /* optional */
static void (*p_fb_sky_live)(const float*, int) = nullptr;                          /* optional */
static void (*p_fb_layer)(int) = nullptr;                                      /* optional */
static void (*p_fb_gi_begin2)(int, int) = nullptr;                             /* optional */
static void (*p_fb_gi_volume2)(int, const float*, const float*, unsigned long long) = nullptr; /* optional */
static void (*p_fb_gi_load)(int, unsigned long long, const int*, const float*, int) = nullptr; /* optional */
static int (*p_fb_gi_export)(int, unsigned long long*, int*, float*, int) = nullptr; /* optional */
static int (*p_fb_gi_progress)(int) = nullptr;                                 /* optional */
static void (*p_fb_gi_dirty)(int, const float*, const float*, float) = nullptr;   /* optional */
static void (*p_fb_gi_follow)(int, const int*, const float*) = nullptr;         /* optional */
static void (*p_fb_gi_show)(int) = nullptr;                                    /* optional */

static int fil_bind() {
    if (g_filMod) return p_fb_init ? 1 : 0;
    if (g_filTried) return 0;
    g_filTried = 1;
#ifdef _WIN32
    wchar_t path[MAX_PATH];
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)(void*)&fil_bind, &self))
        return 0;
    DWORD n = GetModuleFileNameW(self, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return 0;
    wchar_t* slash = wcsrchr(path, L'\\');
    if (!slash) return 0;
    slash[1] = 0;
    size_t used = (size_t)(slash - path) + 1;
    if (used + 22 >= MAX_PATH) return 0;
    wcscpy(path + used, L"filament_bridge.dll");
    g_filMod = LoadLibraryW(path);
#elif defined(__EMSCRIPTEN__)
    g_filMod = dlopen(nullptr, RTLD_NOW);   /* the 3D player has the renderer in it, the 2D one does not */
#else
    Dl_info self{};
    std::string dir = eyescire_linux::exe_dir();
    if (dladdr((void*)&fil_bind, &self) && self.dli_fname && std::strrchr(self.dli_fname, '/'))
        dir.assign(self.dli_fname, std::strrchr(self.dli_fname, '/'));
    g_filMod = LoadLibraryA((dir + "/libfilament_bridge.so").c_str());
    if (!g_filMod) if (const char* why = dlerror()) std::fprintf(stderr, "[eyescire] %s\n", why);
#endif
    if (!g_filMod) return 0;
    auto sym = [](const char* name) { return GetProcAddress(g_filMod, name); };
    p_fb_init = (decltype(p_fb_init))sym("fb_init");
    p_fb_shutdown = (decltype(p_fb_shutdown))sym("fb_shutdown");
    p_fb_ok = (decltype(p_fb_ok))sym("fb_ok");
    p_fb_last_error = (decltype(p_fb_last_error))sym("fb_last_error");
    p_fb_begin = (decltype(p_fb_begin))sym("fb_begin");
    p_fb_sun = (decltype(p_fb_sun))sym("fb_sun");
    p_fb_point = (decltype(p_fb_point))sym("fb_point");
    p_fb_spot = (decltype(p_fb_spot))sym("fb_spot");
    p_fb_ambient = (decltype(p_fb_ambient))sym("fb_ambient");
    p_fb_sky = (decltype(p_fb_sky))sym("fb_sky");
    p_fb_prim = (decltype(p_fb_prim))sym("fb_prim");
    p_fb_mat_params = (decltype(p_fb_mat_params))sym("fb_mat_params");
    p_fb_skin = (decltype(p_fb_skin))sym("fb_skin");
    p_fb_mat_surface = (decltype(p_fb_mat_surface))sym("fb_mat_surface");
    p_fb_glass = (decltype(p_fb_glass))sym("fb_glass");
    p_fb_weather = (decltype(p_fb_weather))sym("fb_weather");
    p_fb_sprite_add = (decltype(p_fb_sprite_add))sym("fb_sprite_add");
    p_fb_sprite_batch = (decltype(p_fb_sprite_batch))sym("fb_sprite_batch");
    p_fb_prim_maps = (decltype(p_fb_prim_maps))sym("fb_prim_maps");
    p_fb_model = (decltype(p_fb_model))sym("fb_model");
    p_fb_model_forget = (decltype(p_fb_model_forget))sym("fb_model_forget");
    p_fb_sheet = (decltype(p_fb_sheet))sym("fb_sheet");
    p_fb_tris = (decltype(p_fb_tris))sym("fb_tris");
    p_fb_line = (decltype(p_fb_line))sym("fb_line");
    p_fb_sprite = (decltype(p_fb_sprite))sym("fb_sprite");
    p_fb_screen = (decltype(p_fb_screen))sym("fb_screen");
    p_fb_project = (decltype(p_fb_project))sym("fb_project");
    p_fb_overlay = (decltype(p_fb_overlay))sym("fb_overlay");
    p_fb_draw = (decltype(p_fb_draw))sym("fb_draw");
    p_fb_vsync = (decltype(p_fb_vsync))sym("fb_vsync");
    p_fb_resizing = (decltype(p_fb_resizing))sym("fb_resizing");
    p_fb_view = (decltype(p_fb_view))sym("fb_view");
    p_fb_part_done = (decltype(p_fb_part_done))sym("fb_part_done");
    p_fb_prepare = (decltype(p_fb_prepare))sym("fb_prepare");
    p_fb_build_note = (decltype(p_fb_build_note))sym("fb_build_note");
    p_fb_take_capture = (decltype(p_fb_take_capture))sym("fb_take_capture");
    p_fb_post = (decltype(p_fb_post))sym("fb_post");
    p_fb_emissive = (decltype(p_fb_emissive))sym("fb_emissive");
    p_fb_probe = (decltype(p_fb_probe))sym("fb_probe");
    p_fb_mirror = (decltype(p_fb_mirror))sym("fb_mirror");
    p_fb_water = (decltype(p_fb_water))sym("fb_water");
    p_fb_water_look = (decltype(p_fb_water_look))sym("fb_water_look");
    p_fb_water_waves = (decltype(p_fb_water_waves))sym("fb_water_waves");
    p_fb_water_ripples = (decltype(p_fb_water_ripples))sym("fb_water_ripples");
    p_fb_wind = (decltype(p_fb_wind))sym("fb_wind");
    p_fb_benders = (decltype(p_fb_benders))sym("fb_benders");
    p_fb_scatter = (decltype(p_fb_scatter))sym("fb_scatter");
    p_fb_tree = (decltype(p_fb_tree))sym("fb_tree");
    p_fb_forest = (decltype(p_fb_forest))sym("fb_forest");
    p_fb_season = (decltype(p_fb_season))sym("fb_season");
    p_fb_vfog = (decltype(p_fb_vfog))sym("fb_vfog");
    p_fb_light_shadow = (decltype(p_fb_light_shadow))sym("fb_light_shadow");
    p_fb_shadows = (decltype(p_fb_shadows))sym("fb_shadows");
    p_fb_vertex = (decltype(p_fb_vertex))sym("fb_vertex");
    p_fb_fog_volume = (decltype(p_fb_fog_volume))sym("fb_fog_volume");
    p_fb_trail = (decltype(p_fb_trail))sym("fb_trail");
    p_fb_particles = (decltype(p_fb_particles))sym("fb_particles");
    p_fb_terrain = (decltype(p_fb_terrain))sym("fb_terrain");
    p_fb_terrain_maps = (decltype(p_fb_terrain_maps))sym("fb_terrain_maps");
    p_fb_plants = (decltype(p_fb_plants))sym("fb_plants");
    p_fb_forest2 = (decltype(p_fb_forest2))sym("fb_forest2");
    p_fb_sky_live = (decltype(p_fb_sky_live))sym("fb_sky_live");
    p_fb_layer = (decltype(p_fb_layer))sym("fb_layer");
    p_fb_gi_begin2 = (decltype(p_fb_gi_begin2))sym("fb_gi_begin2");
    p_fb_gi_volume2 = (decltype(p_fb_gi_volume2))sym("fb_gi_volume2");
    p_fb_gi_load = (decltype(p_fb_gi_load))sym("fb_gi_load");
    p_fb_gi_export = (decltype(p_fb_gi_export))sym("fb_gi_export");
    p_fb_gi_progress = (decltype(p_fb_gi_progress))sym("fb_gi_progress");
    p_fb_gi_dirty = (decltype(p_fb_gi_dirty))sym("fb_gi_dirty");
    p_fb_gi_follow = (decltype(p_fb_gi_follow))sym("fb_gi_follow");
    p_fb_gi_show = (decltype(p_fb_gi_show))sym("fb_gi_show");
    if (!p_fb_init || !p_fb_shutdown || !p_fb_begin || !p_fb_draw || !p_fb_prim || !p_fb_model) {
        FreeLibrary(g_filMod);
        g_filMod = nullptr;
        return 0;
    }
    return 1;
}

static void fil_shutdown() {
    if (p_fb_shutdown) p_fb_shutdown();
}

static void prep_building();   /* prepare.inl */
static int fil_init(void* hwnd) {
    if (!fil_bind()) return 0;
    if (p_fb_build_note) p_fb_build_note(prep_building);
    return p_fb_init(hwnd);
}

static const char* fil_error() {
    if (p_fb_last_error) return p_fb_last_error();
#ifdef _WIN32
    if (!g_filMod) return "filament_bridge.dll was not next to engine.dll";
#else
    if (!g_filMod) return "libfilament_bridge.so did not load";
#endif
    return "filament bridge failed";
}
