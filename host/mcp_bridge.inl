// =============================================================================
// Eyescire Engine - Live MCP Localhost RPC Bridge (included at end of engine.cpp)
//
// Listens on 127.0.0.1:47621 (or $EYESCIRE_MCP_PORT) using non-blocking sockets.
// Ticked once per frame from engine_pump() so every engine query/mutation runs
// safely on the main UI thread with zero locking or races.
// Protocol: one JSON object per line ("\n"-delimited) in, one JSON object per
// line out.
// =============================================================================

#include <chrono>
#include <cmath>
#include <cstring>
#include <map>

#if !defined(_WIN32)
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <errno.h>
#ifndef __EMSCRIPTEN__
#include <link.h>
#endif
#endif

namespace mcp {

#ifdef _WIN32
using Sock = SOCKET;
static constexpr Sock kBadSock = INVALID_SOCKET;
static void sock_close(Sock s) { if (s != kBadSock) closesocket(s); }
static void sock_nonblock(Sock s) {
    u_long mode = 1;
    ioctlsocket(s, FIONBIO, &mode);
}
static bool sock_wouldblock() {
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINTR;
}
#else
using Sock = int;
static constexpr Sock kBadSock = -1;
static void sock_close(Sock s) { if (s >= 0) ::close(s); }
static void sock_nonblock(Sock s) {
    int fl = fcntl(s, F_GETFL, 0);
    if (fl >= 0) fcntl(s, F_SETFL, fl | O_NONBLOCK);
}
static bool sock_wouldblock() {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}
#endif

static Sock g_listen = kBadSock;
#ifdef _WIN32
/* Signalled when a client connects, sends or leaves (WSAEventSelect on every
   socket). Most frames nothing happened, and checking it costs no socket
   call at all; select() or accept() each frame showed in the profile. */
static WSAEVENT g_sockEvent = WSA_INVALID_EVENT;
#endif
static bool g_started = false;
/* Off until the editor calls engine_mcp_enable(1): exported games never listen. */
static bool g_enabled = false;
/* Set once by the players (engine_mcp_lockout) before any game DLL loads:
   from then on nothing in this process may turn the bridge on. */
static bool g_locked = false;
/* A blocked enable in a locked (player) process: close the game, and keep
   asking every frame in case something tries to clear the quit flag. */
static bool g_tampered = false;
/* Enabling is only allowed during startup, before the first engine_pump().
   The editor enables right after engine_init(); script and extension DLLs
   load later, so they can't get in even by faking their return address. */
static bool g_startup_over = false;

/* 1 if addr lies inside the process's main executable (not engine.dll, a
   script / extension DLL, or anything injected). */
static bool addr_in_main_exe(void* addr) {
#ifdef _WIN32
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)addr, &m))
        return false;
    return m != nullptr && m == GetModuleHandleW(nullptr);
#elif defined(__EMSCRIPTEN__)
    return true;   /* nothing else is in the page */
#else
    struct Probe { uintptr_t a; bool hit; } pr{ (uintptr_t)addr, false };
    /* The first object dl_iterate_phdr reports is the main program. */
    dl_iterate_phdr([](struct dl_phdr_info* info, size_t, void* data) -> int {
        Probe* p = (Probe*)data;
        for (int i = 0; i < info->dlpi_phnum; ++i) {
            const ElfW(Phdr)& ph = info->dlpi_phdr[i];
            if (ph.p_type != PT_LOAD) continue;
            uintptr_t lo = (uintptr_t)info->dlpi_addr + (uintptr_t)ph.p_vaddr;
            if (p->a >= lo && p->a < lo + (uintptr_t)ph.p_memsz) { p->hit = true; break; }
        }
        return 1; /* stop after the main program */
    }, &pr);
    return pr.hit;
#endif
}
static int  g_port = 47621;

static uint64_t g_frameCount = 0;
static int  g_playCmd = 0;     /* 1=start, 2=stop, 3=pause, 4=resume, 5=step */
static int  g_isPlaying = 0;
static int  g_isPaused  = 0;
static int  g_playStarting = 0; /* 1 while a start request is queued/compiling before playing==1 */
static int  g_playStopping = 0; /* 1 while a stop request is queued before playing==0 */
static bool g_playLoopSeen = false;
static int  g_compileActive = 0;
static std::string g_lastBuildError;

/* Virtual keyboard holds injected by MCP (persist across frames until released). */
static bool g_vkeyHeld[256] = {};
static int  g_vkeyTTL[256]  = {}; /* >0: auto-release after N frames */

static int parse_vk_name(const std::string& raw) {
    if (raw.empty()) return -1;
    std::string k = raw;
    for (char& c : k) if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (k.size() == 1) {
        unsigned char c = (unsigned char)k[0];
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return (int)c;
        if (c == ' ') return 0x20;
    }
    if (k == "SPACE") return 0x20;
    if (k == "ENTER" || k == "RETURN") return 0x0D;
    if (k == "ESC" || k == "ESCAPE") return 0x1B;
    if (k == "TAB") return 0x09;
    if (k == "BACKSPACE") return 0x08;
    if (k == "DELETE" || k == "DEL") return 0x2E;
    if (k == "SHIFT") return 0x10;
    if (k == "CTRL" || k == "CONTROL") return 0x11;
    if (k == "ALT") return 0x12;
    if (k == "LEFT" || k == "ARROWLEFT") return 0x25;
    if (k == "UP" || k == "ARROWUP") return 0x26;
    if (k == "RIGHT" || k == "ARROWRIGHT") return 0x27;
    if (k == "DOWN" || k == "ARROWDOWN") return 0x28;
    if (k.size() >= 2 && k[0] == 'F') {
        int fn = std::atoi(k.c_str() + 1);
        if (fn >= 1 && fn <= 12) return 0x70 + (fn - 1);
    }
    return -1;
}

struct Client {
    Sock sock = kBadSock;
    std::string inbuf;
    bool waiting = false;   /* a deferred editor operation owns this connection's reply */
};
static std::vector<Client> g_clients;

/* Project/scene operations need the editor's own functions, which only run on
   the editor's main thread. A request is parked here, the editor takes it right
   after engine_pump(), runs it, and engine_mcp_edit_done() sends the reply. */
static const char* kDeferred = "\x01" "deferred";
static const char* kDeferredShot = "\x01" "shot";
static const double kEditTimeoutSec = 20.0;
struct EditOp {
    bool pending = false;    /* a request is waiting for the editor */
    bool taken   = false;    /* the editor has picked it up */
    std::string op;
    std::string args[3];
    Sock waitSock = kBadSock;
    std::chrono::steady_clock::time_point since;
};
static EditOp g_edit;

/* 3D screenshots (Filament / Vulkan / GL 3.3) arm GPU readback on the next
   r3d::overlay_present(), then composite the 3D viewport + HUD into the PNG. */
struct ShotOp {
    bool pending = false;
    std::string path;
    Sock waitSock = kBadSock;
    int framesLeft = 0;
};
static ShotOp g_shot;

/* Script-published runtime state (eng_watch in scripts). Scripts are DLLs, so
   the engine cannot read their variables; instead each script pushes named
   values here and the agent reads them back through get_watches. */
struct WatchEntry {
    std::string value;
    uint64_t    frame = 0;
};
static std::map<std::string, WatchEntry> g_watches;

static std::string jesc(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    o.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n";  break;
            case '\r': o += "\\r";  break;
            case '\t': o += "\\t";  break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)c);
                    o += buf;
                } else {
                    o.push_back((char)c);
                }
        }
    }
    o.push_back('"');
    return o;
}

/* Minimal JSON flat-object field extractor (strings, ints, floats, bools). */
static bool jfind_val(const std::string& json, const char* key, size_t& pos) {
    std::string pat = std::string("\"") + key + "\"";
    size_t i = 0;
    while ((i = json.find(pat, i)) != std::string::npos) {
        size_t p = i + pat.size();
        while (p < json.size() && (json[p] == ' ' || json[p] == '\t')) ++p;
        if (p < json.size() && json[p] == ':') {
            ++p;
            while (p < json.size() && (json[p] == ' ' || json[p] == '\t')) ++p;
            pos = p;
            return true;
        }
        i = p;
    }
    return false;
}

static int jhex4(const std::string& s, size_t pos) {
    if (pos + 4 > s.size()) return -1;
    int v = 0;
    for (int i = 0; i < 4; ++i) {
        char c = s[pos + i];
        int d = -1;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = 10 + (c - 'a');
        else if (c >= 'A' && c <= 'F') d = 10 + (c - 'A');
        if (d < 0) return -1;
        v = (v << 4) | d;
    }
    return v;
}

static void jappend_utf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back((char)cp);
    } else if (cp <= 0x7FF) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back((char)(0xF0 | (cp >> 18)));
        out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    }
}

static bool jget_str(const std::string& json, const char* key, std::string& out) {
    size_t p = 0;
    if (!jfind_val(json, key, p) || p >= json.size() || json[p] != '"') return false;
    ++p;
    out.clear();
    while (p < json.size() && json[p] != '"') {
        if (json[p] == '\\' && p + 1 < json.size()) {
            char n = json[++p];
            if      (n == 'n')  out.push_back('\n');
            else if (n == 'r')  out.push_back('\r');
            else if (n == 't')  out.push_back('\t');
            else if (n == 'b')  out.push_back('\b');
            else if (n == 'f')  out.push_back('\f');
            else if (n == 'u') {
                int cp = jhex4(json, p + 1);
                if (cp >= 0) {
                    p += 4;
                    uint32_t u = (uint32_t)cp;
                    if (u >= 0xD800 && u <= 0xDBFF && p + 6 < json.size()
                        && json[p + 1] == '\\' && json[p + 2] == 'u') {
                        int lo = jhex4(json, p + 3);
                        if (lo >= 0xDC00 && lo <= 0xDFFF) {
                            u = 0x10000u + (((u - 0xD800u) << 10) | ((uint32_t)lo - 0xDC00u));
                            p += 6;
                        }
                    }
                    jappend_utf8(out, u);
                } else {
                    out.push_back(n);
                }
            }
            else                out.push_back(n);
        } else {
            out.push_back(json[p]);
        }
        ++p;
    }
    return true;
}

static bool jget_num(const std::string& json, const char* key, double& out) {
    size_t p = 0;
    if (!jfind_val(json, key, p) || p >= json.size()) return false;
    if (json[p] == 't') { out = 1.0; return true; }
    if (json[p] == 'f') { out = 0.0; return true; }
    if (json[p] != '-' && (json[p] < '0' || json[p] > '9')) return false;
    char* end = nullptr;
    out = std::strtod(json.c_str() + p, &end);
    return end != json.c_str() + p;
}

static bool jget_int(const std::string& json, const char* key, int& out) {
    double v = 0;
    if (!jget_num(json, key, v)) return false;
    out = (int)std::lround(v);
    return true;
}

static int resolve_slot(const std::string& req) {
    int slot = -1;
    if (jget_int(req, "slot", slot)) return active_slot(slot) ? slot : -1;
    std::string name;
    if (jget_str(req, "name", name) && !name.empty()) {
        return engine_entity_find_by_name(name.c_str());
    }
    int id = -1;
    if (jget_int(req, "id", id)) return engine_entity_find_by_id(id);
    return -1;
}

/* the sliders of a look, in the order of looks.inl */
static const char* kLookKeys[] = { "look_brightness", "look_contrast", "look_color", "look_warmth", "look_tint",
                                   "look_dark_hue", "look_dark_tint", "look_light_hue", "look_light_tint",
                                   "look_faded", "look_edges", "look_grain", "look_glow" };
/* s: a Look Zone, or -1 for the scene */
static std::string look_json(int s) {
    std::string o = ",\"look\":" + jesc(engine_look_get(s));
    if (!*engine_look_get(s)) return o;
    o += ",\"look_strength\":" + std::to_string(engine_look_strength(s));
    for (int k = 0; k < 13; ++k) o += ",\"" + std::string(kLookKeys[k]) + "\":" + std::to_string(engine_look_value(s, k, 0));
    return o;
}
static void look_from_json(int s, const std::string& req) {
    std::string sv;
    int iv = 0;
    if (jget_str(req, "look", sv)) engine_look_set(s, sv.c_str());
    if (jget_int(req, "look_strength", iv)) engine_look_set_strength(s, iv);
    for (int k = 0; k < 13; ++k) if (jget_int(req, kLookKeys[k], iv)) engine_look_set_value(s, k, iv);
}

static std::string entity_to_json(int s, bool full = false) {
    const Entity& e = g.entities[s];
    char buf[768];
    std::string o = "{";
    std::snprintf(buf, sizeof(buf),
        "\"slot\":%d,\"id\":%d,\"parent\":%d,\"x\":%d,\"y\":%d,\"z\":%d,"
        "\"w\":%d,\"h\":%d,\"depth\":%d,\"r\":%d,\"g\":%d,\"b\":%d,\"a\":%d,"
        "\"rot\":%d,\"rot_x\":%d,\"rot_y\":%d,\"selected\":%s,\"visible\":%s,\"shown\":%s,"
        "\"is_camera\":%s,\"has_body\":%s,\"body_type\":%d",
        s, e.id, e.parentSlot, e.x, e.y, e.z, e.w, e.h, e.depth,
        e.r, e.g, e.b, e.a, e.rotDeg, e.rotX, e.rotY,
        e.selected ? "true" : "false",
        e.visible ? "true" : "false",
        entity_shown(s) ? "true" : "false",
        e.isCamera ? "true" : "false",
        e.hasBody ? "true" : "false",
        e.bodyType);
    o += buf;
    o += ",\"name\":"   + jesc(e.name);
    o += ",\"kind\":"   + jesc(e.kind);
    o += ",\"text\":"   + jesc(e.text);
    o += ",\"script\":" + jesc(e.script);
    o += ",\"sprite\":" + jesc(e.sprite);
    o += ",\"model\":"  + jesc(e.model);

    if (full || e.hasBody) {
        double vx = (double)engine_entity_velocity_x(s);
        double vy = (double)engine_entity_velocity_y(s);
        double vz = (double)engine_entity_velocity_z(s);
        if (!std::isfinite(vx)) vx = 0.0;
        if (!std::isfinite(vy)) vy = 0.0;
        if (!std::isfinite(vz)) vz = 0.0;
        std::snprintf(buf, sizeof(buf),
            ",\"density\":%.3f,\"friction\":%.3f,\"restitution\":%.3f,"
            "\"gravity_scale\":%.3f,\"fixed_rotation\":%s,\"ccd\":%s,\"hitbox\":%d,"
            "\"vx\":%.3f,\"vy\":%.3f,\"vz\":%.3f,\"buoyancy\":%d,\"water_drag\":%d,"
            "\"soft_body\":%d,\"softness\":%d,\"soft_wobble\":%d",
            (double)e.density, (double)e.friction, (double)e.restitution,
            (double)e.gravityScale, e.fixedRotation ? "true" : "false",
            e.ccd ? "true" : "false", e.hitbox,
            vx, vy, vz, e.buoyancy, e.waterDrag, e.softOn, e.softness, e.softWobble);
        o += buf;
        if (e.kind == "cloth") {
            std::snprintf(buf, sizeof(buf), ",\"cloth_pin\":%d,\"cloth_weight\":%d,\"cloth_stiffness\":%d,\"cloth_wind\":%d,\"cloth_folds\":%d",
                          e.clothPin, e.clothWeight, e.clothStiff, e.clothWind, e.clothFolds);
            o += buf;
        }
        double wd = engine_entity_water_depth(s);
        if (wd > -1e8) {
            std::snprintf(buf, sizeof(buf), ",\"water_depth\":%.1f", wd);
            o += buf;
        }
    }

    bool is_light = e.kind.rfind("light_", 0) == 0;
    if (full || is_light) {
        std::snprintf(buf, sizeof(buf),
            ",\"light_intensity\":%d,\"light_range\":%d,\"light_angle\":%d,\"light_tilt\":%d",
            e.lightIntensity, e.lightRange, e.lightAngle, e.lightTilt);
        o += buf;
    }

    bool has_pbr = !e.texAlbedo.empty() || !e.texNormal.empty() || !e.texRough.empty() ||
                   !e.texMetal.empty() || !e.texHeight.empty() || !e.texAO.empty() ||
                   e.matRough != 55 || e.matMetal != 0 || e.matBump != 100 || e.matTile != 4 ||
                   e.matSurface != 0 || e.matDepth != 50 || e.matWear != 30 || e.matTint != 0;
    if (full || e.glass || e.glassBreak) {
        std::snprintf(buf, sizeof(buf),
            ",\"glass\":%d,\"glass_frost\":%d,\"glass_bend\":%d,\"glass_tint\":%d,"
            "\"glass_breakable\":%d,\"glass_strength\":%d,\"glass_shards\":%d,\"glass_stay\":%d,"
            "\"glass_broken\":%d,\"glass_damage\":%d",
            e.glass, e.glassFrost, e.glassBend, e.glassTint, e.glassBreak, e.glassStrength,
            e.glassShards, e.glassStay, e.glassBroken ? 1 : 0, engine_glass_damage(s));
        o += buf;
    }
    if (full || has_pbr) {
        std::snprintf(buf, sizeof(buf),
            ",\"mat_rough\":%d,\"mat_metal\":%d,\"mat_bump\":%d,\"mat_tile\":%d",
            e.matRough, e.matMetal, e.matBump, e.matTile);
        o += buf;
        o += ",\"surface\":" + jesc(engine_surface_name(e.matSurface));
        std::snprintf(buf, sizeof(buf), ",\"surface_depth\":%d,\"surface_wear\":%d,\"surface_tint\":%d",
                      e.matDepth, e.matWear, e.matTint);
        o += buf;
        o += ",\"tex_albedo\":" + jesc(e.texAlbedo);
        o += ",\"tex_normal\":" + jesc(e.texNormal);
        o += ",\"tex_rough\":"  + jesc(e.texRough);
        o += ",\"tex_metal\":"  + jesc(e.texMetal);
        o += ",\"tex_height\":" + jesc(e.texHeight);
        o += ",\"tex_ao\":"     + jesc(e.texAO);
    }

    if (full || e.emisStr > 0 || !e.texEmissive.empty()) {
        std::snprintf(buf, sizeof(buf),
            ",\"emis_r\":%d,\"emis_g\":%d,\"emis_b\":%d,\"emis_strength\":%d,\"emis_light\":%d",
            e.emisR, e.emisG, e.emisB, e.emisStr, e.emisLight);
        o += buf;
        o += ",\"tex_emissive\":" + jesc(e.texEmissive);
    }
    if (full || e.scatterOn) {
        std::snprintf(buf, sizeof(buf),
            ",\"scatter\":%d,\"grass_density\":%d,\"grass_height\":%d,\"grass_flowers\":%d,\"grass_dry\":%d,"
            "\"rock_density\":%d,\"rock_size\":%d,\"scatter_painted\":%d",
            e.scatterOn, e.grassDensity, e.grassHeight, e.flowerMix, e.dryMix, e.rockDensity, e.rockSize,
            e.scatterMask.empty() ? 0 : 1);
        o += buf;
        std::snprintf(buf, sizeof(buf),
            ",\"forest_trees\":%d,\"forest_bushes\":%d,\"forest_size\":%d,\"forest_kind\":%d,\"forest_painted\":%d",
            e.forestTrees, e.forestBushes, e.forestSize, e.forestKind, e.forestMask.empty() ? 0 : 1);
        o += buf;
    }
    if (full || e.kind == "tree") {
        std::snprintf(buf, sizeof(buf), ",\"tree_species\":%d,\"tree_look\":%d,\"tree_leaves\":%d",
                      e.treeSpecies, e.treeLook, e.treeLeaves);
        o += buf;
    }
    if (e.keepSaved) o += ",\"keep_in_save\":1";
    if (e.kind == "look_zone") {
        o += ",\"zone_who\":" + jesc(e.zoneWho) + ",\"look_fade\":" + std::to_string(e.lookFade) + look_json(s);
    }
    if (e.kind == "trigger_zone") {
        o += ",\"zone_who\":" + jesc(e.zoneWho) + ",\"zone_to\":" + jesc(e.zoneTo) + ",\"zone_enter\":" + jesc(e.zoneIn)
           + ",\"zone_leave\":" + jesc(e.zoneOut) + ",\"zone_once\":" + std::to_string(e.zoneOnce) + ",\"zone_inside\":[";
        for (int i = 0; i < engine_zone_count(s); ++i) {
            const int in = engine_zone_object(s, i);
            o += std::string(i ? "," : "") + jesc(in >= 0 ? g.entities[in].name : "");
        }
        o += "]";
    }
    if (full || e.kind == "fog_volume") {
        std::snprintf(buf, sizeof(buf), ",\"fog_density\":%d,\"fog_edge\":%d", e.fogDensity, e.fogEdge);
        o += buf;
    }
    if (full || e.kind == "trail3d") {
        std::snprintf(buf, sizeof(buf),
            ",\"trail_shape\":%d,\"trail_beam\":%d,\"trail_life\":%d,\"trail_width\":%d,\"trail_end_width\":%d,"
            "\"trail_end_r\":%d,\"trail_end_g\":%d,\"trail_end_b\":%d,\"trail_end_a\":%d,\"trail_glow\":%d,"
            "\"trail_lit\":%d,\"trail_min_speed\":%d,\"trail_soft\":%d,\"trail_length\":%d",
            e.trailShape, e.trailBeam, e.trailLife, e.trailWidth, e.trailTaper, e.trailEndR, e.trailEndG,
            e.trailEndB, e.trailEndA, e.trailGlow, e.trailLit, e.trailMinSpeed, e.trailSoft, e.trailLength);
        o += buf;
        o += ",\"trail_target\":" + jesc(e.trailTarget);
    }
    if (full || e.kind == "terrain") {
        std::snprintf(buf, sizeof(buf),
            ",\"terrain_detail\":%d,\"terrain_points\":%d,\"terrain_seed\":%d,\"terrain_style\":%d,"
            "\"terrain_rough\":%d,\"terrain_scale\":%d,\"terrain_erode\":%d,\"terrain_rock_slope\":%d,"
            "\"terrain_sand\":%d,\"terrain_snow\":%d,\"terrain_dirt\":%d,\"terrain_tile\":%d,\"terrain_vary\":%d",
            e.terrDetail, e.terrN, e.terrSeed, e.terrStyle, e.terrRough, e.terrScale, e.terrErode,
            e.terrRockSlope, e.terrSandLevel, e.terrSnowLevel, e.terrDirt, e.terrTile, e.terrVary);
        o += buf;
        for (int l = 0; l < 5; ++l) o += ",\"terrain_tex" + std::to_string(l) + "\":" + jesc(e.terrTex[l]);
    }
    if (full || e.kind == "light_directional" || e.kind == "light_point" || e.kind == "light_spot") {
        std::snprintf(buf, sizeof(buf), ",\"light_shadow\":%d,\"light_soft\":%d", e.lightShadow, e.lightSoft);
        o += buf;
    }
    if (full || e.kind == "light_probe_volume") {
        std::snprintf(buf, sizeof(buf), ",\"gi_strength\":%d,\"gi_live\":%d,\"gi_detail\":%d,\"gi_show\":%d,\"gi_progress\":%d",
                      e.giStrength, e.giLive, e.giDetail, e.giShow, r3d::fil_gi_progress(e.id));
        o += buf;
    }
    if (full || e.kind == "water") {
        std::snprintf(buf, sizeof(buf),
            ",\"water_clarity\":%d,\"water_waves\":%d,\"water_speed\":%d,\"water_flow_dir\":%d,\"water_flow\":%d"
            ",\"water_deep_r\":%d,\"water_deep_g\":%d,\"water_deep_b\":%d,\"water_visibility\":%d"
            ",\"water_caustics\":%d,\"water_bend\":%d,\"water_foam\":%d,\"water_foam_width\":%d,\"water_wet_shore\":%d"
            ",\"water_ocean\":%d,\"water_wind\":%d,\"water_wave_size\":%d"
            ",\"water_splashes\":%d,\"water_ripples\":%d,\"water_clear\":%d",
            e.waterClarity, e.waterWave, e.waterSpeed, e.waterFlowDir, e.waterFlow,
            e.waterDeepR, e.waterDeepG, e.waterDeepB, e.waterVis, e.waterCaustic, e.waterBend,
            e.waterFoam, e.waterFoamW, e.waterWet, e.waterOcean, e.waterWind, e.waterSize, e.waterSplash, e.waterRipple, e.waterClearOn);
        o += buf;
    }

    if (full || e.kind == "nav_area") {
        std::snprintf(buf, sizeof(buf),
            ",\"nav_cell\":%d,\"nav_radius\":%d,\"nav_height\":%d,\"nav_step\":%d,\"nav_slope\":%d"
            ",\"nav_show\":%d,\"nav_live\":%d",
            e.navCell, e.navRadius, e.navHeight, e.navStep, e.navSlope, e.navShow, e.navLive);
        o += buf;
        if (e.kind == "nav_area") {
            std::snprintf(buf, sizeof(buf), ",\"nav_walkable_cells\":%d,\"nav_islands\":%d,\"nav_cell_px\":%d",
                          engine_nav_area_info(s, 0), engine_nav_area_info(s, 1), engine_nav_area_info(s, 4));
            o += buf;
        }
    }
    if (full || e.navAgent) {
        std::snprintf(buf, sizeof(buf),
            ",\"nav_agent\":%d,\"nav_speed\":%d,\"nav_turn\":%d,\"nav_stop\":%d,\"nav_avoid\":%d"
            ",\"nav_face\":%d,\"nav_route_mode\":%d,\"nav_wait\":%d,\"nav_auto\":%d",
            e.navAgent, e.navSpeed, e.navTurn, e.navStop, e.navAvoid, e.navFace, e.navRouteMode, e.navWait, e.navAuto);
        o += buf;
        o += ",\"nav_route\":" + jesc(e.navRoute) + ",\"nav_follow\":" + jesc(e.navFollow);
    }
    if (full || e.senseOn) {
        std::snprintf(buf, sizeof(buf),
            ",\"sense_on\":%d,\"sense_view\":%d,\"sense_range\":%d,\"sense_hearing\":%d,\"sense_reaction\":%d"
            ",\"sense_notice\":%d,\"sense_search\":%d",
            e.senseOn, e.senseView, e.senseRange, e.senseHear, e.senseReact, e.senseNotice, e.senseSearch);
        o += buf;
        o += ",\"sense_watch\":" + jesc(e.senseWatch);
    }

    if (full || e.player) o += ",\"player\":" + std::to_string(e.player);
    if (full || !e.sound.empty()) {
        o += ",\"sound\":" + jesc(e.sound);
        std::snprintf(buf, sizeof(buf), ",\"sound_loop\":%s,\"sound_range\":%d",
            e.soundLoop ? "true" : "false", e.soundRange);
        o += buf;
    }

    if (full || e.kind == "emitter") {
        std::snprintf(buf, sizeof(buf),
            ",\"emit_rate\":%d,\"emit_life\":%d,\"emit_speed\":%d,"
            "\"emit_spread\":%d,\"emit_size\":%d,\"emit_hd\":%s",
            e.emitRate, e.emitLife, e.emitSpeed, e.emitSpread, e.emitSize,
            e.emitHD ? "true" : "false");
        o += buf;
        o += ",\"effect_layers\":" + jesc(e.fx) + ",\"effect_auto\":" + std::to_string(e.fxAuto)
           + ",\"effect_amount\":" + std::to_string(e.fxAmount) + ",\"effect_size\":" + std::to_string(e.fxScale);
    }

    if (e.kind == "model") {
        std::snprintf(buf, sizeof(buf), ",\"anim_play\":%d,\"anim_rate\":%d,\"anim_clip\":", e.animPlay, e.animRate);
        o += buf;
        o += jesc(e.animClip);
        if (r3d::AnimSet* a = r3d::anim_of(e)) {
            o += ",\"animations\":[";
            for (size_t i = 0; i < a->clips.size(); ++i) o += (i ? "," : "") + jesc(a->clips[i].name);
            o += "]";
        }
    }
    if (full || !e.animBone.empty()) o += ",\"anim_bone\":" + jesc(e.animBone);
    if (!e.animMotion.empty())
        o += ",\"keyframes\":" + jesc(e.animMotion) + ",\"keyframes_loop\":" + std::to_string(e.animLoop) +
             ",\"keyframes_wait\":" + std::to_string(e.motionWait);

    bool has_anim = e.pixel != 0 || e.aa != -1 || e.animCols != 1 || e.animRows != 1 ||
                    !e.animFrames.empty() || !e.animMotion.empty() || !e.animHover.empty();
    if (full || has_anim) {
        std::snprintf(buf, sizeof(buf),
            ",\"pixel\":%d,\"aa\":%d,\"anim_fps\":%d,\"anim_loop\":%s,\"anim_cols\":%d,\"anim_rows\":%d",
            e.pixel, e.aa, e.animFps, e.animLoop ? "true" : "false", e.animCols, e.animRows);
        o += buf;
        o += ",\"anim_frames\":" + jesc(e.animFrames);
        o += ",\"anim_motion\":" + jesc(e.animMotion);
        o += ",\"anim_hover\":"  + jesc(e.animHover);
    }

    bool has_ui = e.fontPx != 0 || e.uiValue != 0 || e.uiRadius != -1 || e.uiBorder != -1 ||
                  e.uiAlign != 0 || e.uiShadow != 0 || e.btnToggle != 0 || e.btnToggled != 0 ||
                  !e.btnScript.empty() || !e.btnFn.empty();
    if (full || has_ui) {
        std::snprintf(buf, sizeof(buf),
            ",\"font_px\":%d,\"ui_value\":%d,\"ui_radius\":%d,\"ui_border\":%d,"
            "\"ui_align\":%d,\"ui_shadow\":%d,\"btn_toggle\":%s,\"btn_toggled\":%s",
            e.fontPx, e.uiValue, e.uiRadius, e.uiBorder, e.uiAlign, e.uiShadow,
            e.btnToggle ? "true" : "false", e.btnToggled ? "true" : "false");
        o += buf;
        o += ",\"btn_script\":" + jesc(e.btnScript);
        o += ",\"btn_fn\":"     + jesc(e.btnFn);
    }
    if (ui_kind(e)) {
        /* layout, and where it really is on the screen canvas right now */
        engine_ui_relayout();
        std::snprintf(buf, sizeof(buf),
            ",\"ui_anchor_x\":%d,\"ui_anchor_y\":%d,\"ui_layout\":%d,\"ui_gap\":%d,\"ui_pad\":%d,"
            "\"ui_layout_align\":%d,\"ui_columns\":%d,\"ui_fill\":%d,\"ui_scroll\":%d,"
            "\"ui_rect\":[%.1f,%.1f,%.1f,%.1f],\"ui_placed_by_layout\":%s,\"ui_scroll_y\":%.1f",
            e.uiAnchorX, e.uiAnchorY, e.uiLayout, e.uiGap, e.uiPad, e.uiLayAlign, e.uiCols, e.uiFill, e.uiScroll,
            engine_ui_rect(s, 0), engine_ui_rect(s, 1), engine_ui_rect(s, 2), engine_ui_rect(s, 3),
            engine_ui_rect(s, 8) > 0.5f ? "true" : "false", e.uiScrollY);
        o += buf;
        /* looks: what is set on the element (-1 = from its theme), then what it draws with */
        std::snprintf(buf, sizeof(buf),
            ",\"ui_nine\":%d,\"ui_nine_left\":%d,\"ui_nine_right\":%d,\"ui_nine_top\":%d,\"ui_nine_bottom\":%d,"
            "\"ui_gradient\":%d,\"ui_gradient_color\":%d,\"ui_text_outline\":%d,\"ui_text_outline_color\":%d,"
            "\"ui_text_effect\":%d,\"ui_text_effect_color\":%d,\"ui_text_effect_size\":%d,"
            "\"ui_glow\":%d,\"ui_glow_color\":%d,\"ui_own_fill\":%d,"
            "\"ui_resolved\":{\"fill\":%d,\"text\":%d,\"radius\":%d,\"border\":%d,\"gradient\":%d,"
            "\"text_outline\":%d,\"text_effect\":%d,\"glow\":%d,\"theme_index\":%d}",
            e.uiNine, e.uiNineL, e.uiNineR, e.uiNineT, e.uiNineB, e.uiGradDir, e.uiGrad2,
            e.uiTxtOutline, e.uiTxtOutlineC, e.uiTxtFx, e.uiTxtFxC, e.uiTxtFxSize, e.uiGlow, e.uiGlowC, e.uiOwnFill,
            engine_ui_style(s, 0), engine_ui_style(s, 1), engine_ui_style(s, 2), engine_ui_style(s, 3),
            engine_ui_style(s, 6), engine_ui_style(s, 8), engine_ui_style(s, 10), engine_ui_style(s, 13),
            engine_ui_style(s, 15));
        o += buf;
        o += ",\"ui_theme\":" + jesc(e.uiTheme);
        o += ",\"ui_font\":" + jesc(e.uiFont);
        o += ",\"ui_font_used\":" + jesc(engine_ui_style_font(s));
        /* behavior: show / hide animations, screen, click action, focus */
        std::snprintf(buf, sizeof(buf),
            ",\"ui_show_anim\":%d,\"ui_show_ms\":%d,\"ui_show_ease\":%d,\"ui_hide_anim\":%d,"
            "\"ui_hide_ms\":%d,\"ui_hide_ease\":%d,\"ui_slide_by\":%d,\"ui_screen\":%d,\"ui_click_action\":%d,"
            "\"ui_opacity\":%.3f,\"ui_scale\":%.3f,\"ui_animating\":%d,\"ui_focused\":%s",
            e.uiInFx, e.uiInMs, e.uiInEase, e.uiOutFx, e.uiOutMs, e.uiOutEase, e.uiAnimDist, e.uiScreen, e.uiClickAct,
            engine_ui_rect(s, 10), engine_ui_rect(s, 11), engine_ui_animating(s),
            (engine_ui_nav_focus() == s && engine_ui_nav_shown()) ? "true" : "false");
        o += buf;
        o += ",\"ui_click_target\":" + jesc(e.uiClickArg);
        o += ",\"ui_first_focus\":" + jesc(e.uiFirstFocus);
        o += ",\"ui_focus_up\":" + jesc(e.uiNavU) + ",\"ui_focus_down\":" + jesc(e.uiNavD);
        o += ",\"ui_focus_left\":" + jesc(e.uiNavL) + ",\"ui_focus_right\":" + jesc(e.uiNavR);
        /* widgets: dropdown / tabs, tooltip, dialog, disabled, pictures */
        std::snprintf(buf, sizeof(buf), ",\"ui_dialog\":%d,\"ui_disabled\":%d,\"ui_selected\":%d,\"ui_dialog_open\":%s",
                      e.uiDialog, e.uiDisabled, e.uiValue, engine_ui_dialog_top() == s ? "true" : "false");
        o += buf;
        o += ",\"ui_options\":" + jesc(e.uiOptions);
        o += ",\"ui_selected_text\":" + jesc(engine_ui_option(s, e.uiValue));
        o += ",\"ui_tooltip\":" + jesc(e.uiTooltip);
        o += ",\"ui_image_hover\":" + jesc(e.uiImgHover) + ",\"ui_image_pressed\":" + jesc(e.uiImgPress);
        o += ",\"ui_image_disabled\":" + jesc(e.uiImgOff) + ",\"ui_icon\":" + jesc(e.uiIcon);
        std::snprintf(buf, sizeof(buf), ",\"ui_item_count\":%d,\"ui_stack_max\":%d,\"ui_radial_key\":%d,\"ui_radial_pad\":%d,\"ui_radial_open\":%s",
                      e.uiItemCount, e.uiStackMax, e.uiRadialKey, e.uiRadialPad, engine_ui_radial_open_slot() == s ? "true" : "false");
        o += buf;
        o += ",\"ui_item\":" + jesc(e.uiItem) + ",\"ui_item_image\":" + jesc(e.uiItemImg) + ",\"ui_item_name\":" + jesc(e.uiItemName);
    }

    o += "}";
    return o;
}

/* An integer, or a color written "#rrggbb" (packed as 0xRRGGBB). */
static bool mcp_color_or_int(const std::string& req, const char* key, int& out) {
    std::string sv;
    if (jget_str(req, key, sv) && sv.size() == 7 && sv[0] == '#') {
        char* end = nullptr;
        long v = std::strtol(sv.c_str() + 1, &end, 16);
        if (end && *end == 0) { out = (int)v; return true; }
    }
    return jget_int(req, key, out);
}

static void apply_entity_props(int s, const std::string& req) {
    int iv = 0; double dv = 0; std::string sv;
    if (jget_int(req, "rot", iv))            engine_entity_set_rot(s, iv);
    if (jget_int(req, "rot_x", iv))          engine_entity_set_rot_x(s, iv);
    if (jget_int(req, "rot_y", iv))          engine_entity_set_rot_y(s, iv);
    if (jget_int(req, "visible", iv))        engine_entity_set_visible(s, iv);
    if (jget_str(req, "text", sv))           engine_entity_set_text(s, sv.c_str());
    if (jget_str(req, "script", sv))         engine_entity_set_script(s, sv.c_str());
    if (jget_str(req, "sprite", sv))         engine_entity_set_sprite(s, sv.c_str());
    if (jget_str(req, "model", sv))          engine_entity_set_model(s, sv.c_str());
    /* Physics */
    if (jget_int(req, "has_body", iv))       engine_entity_set_body(s, iv);
    if (jget_int(req, "body_type", iv))      engine_entity_set_body_type(s, iv);
    if (jget_num(req, "density", dv))        engine_entity_set_density(s, (float)dv);
    if (jget_num(req, "friction", dv))       engine_entity_set_friction(s, (float)dv);
    if (jget_num(req, "restitution", dv))    engine_entity_set_restitution(s, (float)dv);
    if (jget_num(req, "gravity_scale", dv))  engine_entity_set_gravity_scale(s, (float)dv);
    if (jget_int(req, "fixed_rotation", iv)) engine_entity_set_fixed_rotation(s, iv);
    if (jget_int(req, "ccd", iv))            engine_entity_set_ccd(s, iv);
    if (jget_int(req, "buoyancy", iv))       engine_entity_set_buoyancy(s, iv);
    if (jget_int(req, "water_drag", iv))     engine_entity_set_water_drag(s, iv);
    if (jget_int(req, "softness", iv))       engine_entity_set_softness(s, iv);
    if (jget_int(req, "soft_wobble", iv))    engine_entity_set_soft_wobble(s, iv);
    if (jget_int(req, "soft_body", iv))      engine_entity_set_soft_body(s, iv);
    if (jget_int(req, "cloth_pin", iv))      engine_entity_set_cloth_pin(s, iv);
    if (jget_int(req, "cloth_weight", iv))   engine_entity_set_cloth_weight(s, iv);
    if (jget_int(req, "cloth_stiffness", iv)) engine_entity_set_cloth_stiffness(s, iv);
    if (jget_int(req, "cloth_wind", iv))     engine_entity_set_cloth_wind(s, iv);
    if (jget_int(req, "cloth_folds", iv))    engine_entity_set_cloth_folds(s, iv);
    if (jget_int(req, "hitbox", iv))         engine_entity_set_hitbox(s, iv);
    if (jget_int(req, "keep_in_save", iv))   engine_entity_set_keep_saved(s, iv);
    if (jget_int(req, "zone_once", iv))      engine_entity_set_zone_once(s, iv);
    static const char* zoneKeys[] = { "zone_who", "zone_to", "zone_enter", "zone_leave" };
    for (int k = 0; k < 4; ++k) if (jget_str(req, zoneKeys[k], sv)) engine_entity_set_zone(s, k, sv.c_str());
    double vx = 0, vy = 0, vz = 0;
    bool has_vx = jget_num(req, "vx", vx), has_vy = jget_num(req, "vy", vy), has_vz = jget_num(req, "vz", vz);
    if (has_vx || has_vy || has_vz) {
        if (has_vz) engine_entity_set_velocity3(s, (float)vx, (float)vy, (float)vz);
        else        engine_entity_set_velocity(s, (float)vx, (float)vy);
    }
    /* Camera & hierarchy */
    if (jget_int(req, "is_camera", iv))      engine_entity_set_camera(s, iv);
    if (jget_int(req, "parent", iv))         engine_entity_set_parent(s, iv);
    if (jget_int(req, "selected", iv))       engine_entity_set_selected(s, iv);
    /* Lights */
    if (jget_int(req, "light_intensity", iv))engine_entity_set_light_intensity(s, iv);
    if (jget_int(req, "light_range", iv))    engine_entity_set_light_range(s, iv);
    if (jget_int(req, "light_angle", iv))    engine_entity_set_light_angle(s, iv);
    if (jget_int(req, "light_tilt", iv))     engine_entity_set_light_tilt(s, iv);
    /* Materials / PBR */
    if (jget_str(req, "tex_albedo", sv))     engine_entity_set_tex_albedo(s, sv.c_str());
    if (jget_str(req, "tex_normal", sv))     engine_entity_set_tex_normal(s, sv.c_str());
    if (jget_str(req, "tex_rough", sv))      engine_entity_set_tex_rough(s, sv.c_str());
    if (jget_str(req, "tex_metal", sv))      engine_entity_set_tex_metal(s, sv.c_str());
    if (jget_str(req, "tex_height", sv))     engine_entity_set_tex_height(s, sv.c_str());
    if (jget_str(req, "tex_ao", sv))         engine_entity_set_tex_ao(s, sv.c_str());
    if (jget_int(req, "mat_rough", iv))      engine_entity_set_mat_rough(s, iv);
    if (jget_int(req, "mat_metal", iv))      engine_entity_set_mat_metal(s, iv);
    if (jget_int(req, "mat_bump", iv))       engine_entity_set_mat_bump(s, iv);
    if (jget_int(req, "mat_tile", iv))       engine_entity_set_mat_tile(s, iv);
    if (jget_str(req, "surface", sv)) {
        int sid = engine_surface_id(sv.c_str());
        if (sid >= 0) engine_entity_set_surface(s, 0, sid);
    }
    if (jget_int(req, "surface_depth", iv))  engine_entity_set_surface(s, 1, iv);
    if (jget_int(req, "surface_wear", iv))   engine_entity_set_surface(s, 2, iv);
    if (jget_int(req, "surface_tint", iv))   engine_entity_set_surface(s, 3, iv);
    /* Glass */
    if (jget_int(req, "glass", iv))           engine_entity_set_glass(s, 0, iv);
    if (jget_int(req, "glass_frost", iv))     engine_entity_set_glass(s, 1, iv);
    if (jget_int(req, "glass_bend", iv))      engine_entity_set_glass(s, 2, iv);
    if (jget_int(req, "glass_tint", iv))      engine_entity_set_glass(s, 3, iv);
    if (jget_int(req, "glass_breakable", iv)) engine_entity_set_glass(s, 4, iv);
    if (jget_int(req, "glass_strength", iv))  engine_entity_set_glass(s, 5, iv);
    if (jget_int(req, "glass_shards", iv))    engine_entity_set_glass(s, 6, iv);
    if (jget_int(req, "glass_stay", iv))      engine_entity_set_glass(s, 7, iv);
    if (jget_int(req, "glass_repair", iv) && iv) engine_glass_repair(s);
    if (jget_int(req, "glass_break", iv) && iv)  engine_glass_break(s);
    {
        double pw = 0;
        if (jget_num(req, "glass_hit", pw)) {
            /* at hit_x, hit_y, hit_z (scene px), else the middle */
            const Entity& ge = g.entities[s];
            double hx = ge.x + ge.w * 0.5, hy = ge.y + ge.h * 0.5, hz = ge.z + solid_depth(ge) * 0.5;
            jget_num(req, "hit_x", hx); jget_num(req, "hit_y", hy); jget_num(req, "hit_z", hz);
            engine_glass_hit(s, (float)hx, (float)hy, (float)hz, (float)pw);
        }
    }
    {
        const Entity& ce = g.entities[s];
        int er = ce.emisR, eg = ce.emisG, eb = ce.emisB;
        bool ec = false;
        if (jget_int(req, "emis_r", iv)) { er = iv; ec = true; }
        if (jget_int(req, "emis_g", iv)) { eg = iv; ec = true; }
        if (jget_int(req, "emis_b", iv)) { eb = iv; ec = true; }
        if (ec) engine_entity_set_emis_color(s, er, eg, eb);
    }
    if (jget_int(req, "emis_strength", iv))  engine_entity_set_emis_strength(s, iv);
    if (jget_int(req, "emis_light", iv))     engine_entity_set_emis_light(s, iv);
    if (jget_str(req, "tex_emissive", sv))   engine_entity_set_tex_emissive(s, sv.c_str());
    if (jget_int(req, "water_clarity", iv))  engine_entity_set_water(s, 0, iv);
    if (jget_int(req, "water_waves", iv))    engine_entity_set_water(s, 1, iv);
    if (jget_int(req, "water_speed", iv))    engine_entity_set_water(s, 2, iv);
    if (jget_int(req, "water_flow_dir", iv)) engine_entity_set_water(s, 3, iv);
    if (jget_int(req, "water_flow", iv))     engine_entity_set_water(s, 4, iv);
    if (jget_int(req, "water_deep_r", iv))   engine_entity_set_water(s, 5, iv);
    if (jget_int(req, "water_deep_g", iv))   engine_entity_set_water(s, 6, iv);
    if (jget_int(req, "water_deep_b", iv))   engine_entity_set_water(s, 7, iv);
    if (jget_int(req, "water_visibility", iv)) engine_entity_set_water(s, 8, iv);
    if (jget_int(req, "water_caustics", iv)) engine_entity_set_water(s, 9, iv);
    if (jget_int(req, "water_bend", iv))     engine_entity_set_water(s, 10, iv);
    if (jget_int(req, "water_foam", iv))     engine_entity_set_water(s, 11, iv);
    if (jget_int(req, "water_foam_width", iv)) engine_entity_set_water(s, 12, iv);
    if (jget_int(req, "water_wet_shore", iv)) engine_entity_set_water(s, 13, iv);
    if (jget_int(req, "water_ocean", iv))    engine_entity_set_water(s, 14, iv);
    if (jget_int(req, "water_wind", iv))     engine_entity_set_water(s, 15, iv);
    if (jget_int(req, "water_wave_size", iv)) engine_entity_set_water(s, 16, iv);
    if (jget_int(req, "water_splashes", iv)) engine_entity_set_water(s, 17, iv);
    if (jget_int(req, "water_ripples", iv))  engine_entity_set_water(s, 18, iv);
    if (jget_int(req, "water_clear", iv))    engine_entity_set_water(s, 19, iv);
    {
        static const char* navKeys[] = { "nav_cell", "nav_radius", "nav_height", "nav_step", "nav_slope", "nav_show",
                                         "nav_live", "nav_agent", "nav_speed", "nav_turn", "nav_stop", "nav_avoid",
                                         "nav_face", "nav_route_mode", "nav_wait", "nav_auto" };
        for (int k = 0; k < 16; ++k)
            if (jget_int(req, navKeys[k], iv)) engine_entity_set_nav(s, k, iv);
        if (jget_str(req, "nav_route", sv)) engine_entity_set_nav_route(s, sv.c_str());
        if (jget_str(req, "nav_follow", sv)) engine_entity_set_nav_follow(s, sv.c_str());
        if (jget_int(req, "nav_fit", iv) && iv) engine_nav_fit(s);
        static const char* senseKeys[] = { "sense_on", "sense_view", "sense_range", "sense_hearing",
                                           "sense_reaction", "sense_notice", "sense_search" };
        for (int k = 0; k < 7; ++k)
            if (jget_int(req, senseKeys[k], iv)) engine_entity_set_sense(s, k, iv);
        if (jget_str(req, "sense_watch", sv)) engine_entity_set_sense_watch(s, sv.c_str());
    }
    /* "x,z,strength;..." in scene px: splashes on whatever water is there */
    if (jget_str(req, "water_splash_at", sv) && !sv.empty()) {
        size_t p0 = 0;
        while (p0 < sv.size()) {
            size_t p1 = sv.find(';', p0);
            if (p1 == std::string::npos) p1 = sv.size();
            double v[3] = { 0, 0, 50 };
            if (std::sscanf(sv.substr(p0, p1 - p0).c_str(), "%lf,%lf,%lf", &v[0], &v[1], &v[2]) >= 2)
                engine_water_splash(v[0], v[1], (int)v[2]);
            p0 = p1 + 1;
        }
    }
    if (jget_int(req, "scatter", iv))        engine_entity_set_scatter(s, 0, iv);
    if (jget_int(req, "grass_density", iv))  engine_entity_set_scatter(s, 1, iv);
    if (jget_int(req, "grass_height", iv))   engine_entity_set_scatter(s, 2, iv);
    if (jget_int(req, "grass_flowers", iv))  engine_entity_set_scatter(s, 3, iv);
    if (jget_int(req, "grass_dry", iv))      engine_entity_set_scatter(s, 4, iv);
    if (jget_int(req, "rock_density", iv))   engine_entity_set_scatter(s, 5, iv);
    if (jget_int(req, "rock_size", iv))      engine_entity_set_scatter(s, 6, iv);
    if (jget_int(req, "forest_trees", iv))   engine_entity_set_scatter(s, 7, iv);
    if (jget_int(req, "forest_bushes", iv))  engine_entity_set_scatter(s, 8, iv);
    if (jget_int(req, "forest_size", iv))    engine_entity_set_scatter(s, 9, iv);
    if (jget_int(req, "forest_kind", iv))    engine_entity_set_scatter(s, 10, iv);
    if (jget_int(req, "tree_species", iv))   engine_entity_set_tree(s, 0, iv);
    if (jget_int(req, "tree_look", iv))      engine_entity_set_tree(s, 1, iv);
    if (jget_int(req, "tree_leaves", iv))    engine_entity_set_tree(s, 2, iv);
    if (jget_int(req, "fog_density", iv))    engine_entity_set_fog(s, 0, iv);
    if (jget_int(req, "fog_edge", iv))       engine_entity_set_fog(s, 1, iv);
    if (jget_int(req, "light_shadow", iv))   engine_entity_set_light_shadow(s, 0, iv);
    if (jget_int(req, "light_soft", iv))     engine_entity_set_light_shadow(s, 1, iv);
    /* Trail 3D: a preset first (it sets the color too, so a color sent
       with it is put back), then single settings on top */
    if (jget_int(req, "trail_preset", iv)) {
        engine_entity_trail_preset(s, iv);
        if (jget_int(req, "r", iv)) g.entities[s].r = std::clamp(iv, 0, 255);
        if (jget_int(req, "g", iv)) g.entities[s].g = std::clamp(iv, 0, 255);
        if (jget_int(req, "b", iv)) g.entities[s].b = std::clamp(iv, 0, 255);
        if (jget_int(req, "a", iv)) g.entities[s].a = std::clamp(iv, 0, 255);
        engine_entity_trail_clear(s);
    }
    {
        static const char* kTrailKeys[] = {
            "trail_shape", "trail_beam", "trail_life", "trail_width", "trail_end_width",
            "trail_end_r", "trail_end_g", "trail_end_b", "trail_end_a", "trail_glow",
            "trail_lit", "trail_min_speed", "trail_soft", "trail_length"
        };
        for (int t = 0; t < 14; ++t)
            if (jget_int(req, kTrailKeys[t], iv)) engine_entity_set_trail(s, t, iv);
        if (jget_str(req, "trail_target", sv)) engine_entity_set_trail_target(s, sv.c_str());
        if (jget_int(req, "trail_clear", iv) && iv) engine_entity_trail_clear(s);
    }
    /* Terrain: settings, then generate, sculpt and paint on top */
    {
        static const char* kTerrKeys[] = {
            "terrain_detail", "terrain_seed", "terrain_style", "terrain_rough", "terrain_scale",
            "terrain_erode", "terrain_rock_slope", "terrain_sand", "terrain_snow", "terrain_dirt", "terrain_tile", "terrain_vary"
        };
        for (int t = 0; t < 12; ++t)
            if (t != 0 && jget_int(req, kTerrKeys[t], iv)) engine_entity_set_terrain(s, t, iv);
        for (int l = 0; l < 5; ++l)
            if (jget_str(req, ("terrain_tex" + std::to_string(l)).c_str(), sv)) engine_entity_set_terrain_tex(s, l, sv.c_str());
        if (jget_int(req, "terrain_generate", iv) && iv) engine_terrain_generate(s);
        if (jget_int(req, "terrain_detail", iv)) engine_entity_set_terrain(s, 0, iv);
        if (jget_str(req, "terrain_heightmap", sv) && !sv.empty()) {
            int full = 1, smooth = 0;
            jget_int(req, "terrain_heightmap_full", full);
            jget_int(req, "terrain_heightmap_smooth", smooth);
            engine_terrain_load_heightmap(s, sv.c_str(), full, smooth);
        }
        if (jget_int(req, "terrain_fill", iv)) engine_terrain_fill(s, iv);
        /* "tool,x,z,radius,strength;..." in scene px; one stroke */
        if (jget_str(req, "terrain_brush", sv) && !sv.empty()) {
            engine_terrain_stroke(s);
            size_t p0 = 0;
            while (p0 < sv.size()) {
                size_t p1 = sv.find(';', p0);
                if (p1 == std::string::npos) p1 = sv.size();
                double v[5] = { 0, 0, 0, 64, 50 };
                int n = std::sscanf(sv.substr(p0, p1 - p0).c_str(), "%lf,%lf,%lf,%lf,%lf", &v[0], &v[1], &v[2], &v[3], &v[4]);
                if (n >= 3) engine_terrain_brush_at(s, (int)v[0], v[1], v[2], v[3], (int)v[4]);
                p0 = p1 + 1;
            }
        }
    }
    if (jget_int(req, "gi_strength", iv))    engine_entity_set_gi(s, 0, iv);
    if (jget_int(req, "gi_live", iv))        engine_entity_set_gi(s, 1, iv);
    if (jget_int(req, "gi_detail", iv))      engine_entity_set_gi(s, 2, iv);
    if (jget_int(req, "gi_show", iv))        engine_entity_set_gi(s, 3, iv);
    /* Audio */
    if (jget_str(req, "sound", sv))          engine_entity_set_sound(s, sv.c_str());
    if (jget_int(req, "sound_loop", iv))     engine_entity_set_sound_loop(s, iv);
    if (jget_int(req, "sound_range", iv))    engine_entity_set_sound_range(s, iv);
    /* Emitter */
    if (jget_int(req, "emit_rate", iv))      engine_entity_set_emit_rate(s, iv);
    if (jget_int(req, "emit_life", iv))      engine_entity_set_emit_life(s, iv);
    if (jget_int(req, "emit_speed", iv))     engine_entity_set_emit_speed(s, iv);
    if (jget_int(req, "emit_spread", iv))    engine_entity_set_emit_spread(s, iv);
    if (jget_int(req, "emit_size", iv))      engine_entity_set_emit_size(s, iv);
    if (jget_int(req, "emit_hd", iv))        engine_entity_set_emit_hd(s, iv);
    if (jget_str(req, "effect_layers", sv))  engine_entity_set_fx(s, sv.c_str());
    if (jget_str(req, "effect", sv))         engine_entity_fx_use(s, sv.c_str());
    if (jget_int(req, "effect_auto", iv))    engine_entity_set_fx_auto(s, iv);
    if (jget_int(req, "effect_amount", iv))  engine_entity_set_fx_amount(s, iv);
    if (jget_int(req, "effect_size", iv))    engine_entity_set_fx_scale(s, iv);
    if (jget_int(req, "player", iv))         engine_entity_set_player(s, iv);
    if (g.entities[s].kind == "look_zone") {
        look_from_json(s, req);
        if (jget_int(req, "look_fade", iv)) engine_entity_set_look_fade(s, iv);
    }
    /* Animation & rendering */
    if (jget_int(req, "anim_play", iv))      engine_entity_set_anim3d(s, 0, iv);
    if (jget_int(req, "anim_rate", iv))      engine_entity_set_anim3d(s, 1, iv);
    if (jget_str(req, "anim_clip", sv))      engine_entity_set_anim_clip(s, sv.c_str());
    if (jget_str(req, "anim_bone", sv))      engine_entity_set_anim_bone(s, sv.c_str());
    if (jget_int(req, "anim_bone_snap", iv) && iv) engine_entity_anim_snap(s);
    if (jget_str(req, "keyframes", sv))      engine_entity_set_anim_motion(s, sv.c_str());
    if (jget_int(req, "keyframes_loop", iv)) engine_entity_set_anim_loop(s, iv);
    if (jget_int(req, "keyframes_wait", iv)) engine_entity_set_motion_wait(s, iv);
    if (jget_int(req, "pixel", iv))          engine_entity_set_pixel(s, iv);
    if (jget_int(req, "aa", iv))             engine_entity_set_aa(s, iv);
    if (jget_int(req, "anim_fps", iv))       engine_entity_set_anim_fps(s, iv);
    if (jget_int(req, "anim_loop", iv))      engine_entity_set_anim_loop(s, iv);
    if (jget_int(req, "anim_cols", iv))      engine_entity_set_anim_cols(s, iv);
    if (jget_int(req, "anim_rows", iv))      engine_entity_set_anim_rows(s, iv);
    if (jget_str(req, "anim_frames", sv))    engine_entity_set_anim_frames(s, sv.c_str());
    if (jget_str(req, "anim_motion", sv))    engine_entity_set_anim_motion(s, sv.c_str());
    if (jget_str(req, "anim_hover", sv))     engine_entity_set_anim_hover(s, sv.c_str());
    /* UI / Buttons */
    if (jget_int(req, "font_px", iv))        engine_entity_set_font_px(s, iv);
    if (jget_int(req, "ui_value", iv))       engine_entity_set_ui_value(s, iv);
    if (jget_int(req, "ui_radius", iv))      engine_entity_set_ui_radius(s, iv);
    if (jget_int(req, "ui_border", iv))      engine_entity_set_ui_border(s, iv);
    if (jget_int(req, "ui_align", iv))       engine_entity_set_ui_align(s, iv);
    {
        static const char* layKeys[] = { "ui_anchor_x", "ui_anchor_y", "ui_layout", "ui_gap", "ui_pad",
                                         "ui_layout_align", "ui_columns", "ui_fill", "ui_scroll" };
        for (int k = 0; k < 9; ++k)
            if (jget_int(req, layKeys[k], iv)) engine_entity_set_ui_layout(s, k, iv);
        if (jget_num(req, "ui_scroll_y", dv)) engine_ui_set_scroll(s, 1, (float)dv);
        static const char* styleKeys[] = { "ui_nine", "ui_nine_left", "ui_nine_right", "ui_nine_top",
                                           "ui_nine_bottom", "ui_gradient", "ui_gradient_color",
                                           "ui_text_outline", "ui_text_outline_color", "ui_text_effect",
                                           "ui_text_effect_color", "ui_text_effect_size", "ui_glow",
                                           "ui_glow_color", "ui_own_fill" };
        for (int k = 0; k < 15; ++k) {
            int cv = 0;
            if (mcp_color_or_int(req, styleKeys[k], cv)) engine_entity_set_ui_style(s, k, cv);
        }
        if (jget_str(req, "ui_theme", sv)) engine_entity_set_ui_theme(s, sv.c_str());
        if (jget_str(req, "ui_font", sv)) engine_entity_set_ui_font(s, sv.c_str());
        static const char* behKeys[] = { "ui_show_anim", "ui_show_ms", "ui_show_ease", "ui_hide_anim",
                                         "ui_hide_ms", "ui_hide_ease", "ui_slide_by", "ui_screen", "ui_click_action" };
        for (int k = 0; k < 9; ++k)
            if (jget_int(req, behKeys[k], iv)) engine_entity_set_ui_behave(s, k, iv);
        static const char* behText[] = { "ui_click_target", "ui_first_focus", "ui_focus_up", "ui_focus_down",
                                         "ui_focus_left", "ui_focus_right" };
        for (int k = 0; k < 6; ++k)
            if (jget_str(req, behText[k], sv)) engine_entity_set_ui_behave_text(s, k, sv.c_str());
        if (jget_int(req, "ui_dialog", iv)) engine_entity_set_ui_widget(s, 0, iv);
        if (jget_int(req, "ui_disabled", iv)) engine_entity_set_ui_widget(s, 1, iv);
        static const char* widText[] = { "ui_options", "ui_tooltip", "ui_image_hover", "ui_image_pressed",
                                         "ui_image_disabled", "ui_icon" };
        for (int k = 0; k < 6; ++k)
            if (jget_str(req, widText[k], sv)) engine_entity_set_ui_widget_text(s, k, sv.c_str());
        if (jget_int(req, "ui_selected", iv)) engine_ui_select(s, iv);
        static const char* slotInt[] = { "ui_item_count", "ui_stack_max", "ui_radial_key", "ui_radial_pad" };
        for (int k = 0; k < 4; ++k)
            if (jget_int(req, slotInt[k], iv)) engine_entity_set_ui_widget(s, 2 + k, iv);
        static const char* slotText[] = { "ui_item", "ui_item_image", "ui_item_name" };
        for (int k = 0; k < 3; ++k)
            if (jget_str(req, slotText[k], sv)) engine_entity_set_ui_widget_text(s, 6 + k, sv.c_str());
    }
    if (jget_int(req, "ui_shadow", iv))      engine_entity_set_ui_shadow(s, iv);
    if (jget_int(req, "btn_toggle", iv))     engine_entity_set_button_toggle(s, iv);
    if (jget_int(req, "btn_toggled", iv))    engine_entity_set_button_toggled(s, iv);
    if (jget_str(req, "btn_script", sv))     engine_entity_set_button_script(s, sv.c_str());
    if (jget_str(req, "btn_fn", sv))         engine_entity_set_button_fn(s, sv.c_str());
}

static bool save_backbuffer_png(const std::string& path, bool composite3d = false) {
#ifdef _WIN32
    if (!g.backDC || g.width < 1 || g.height < 1) return false;
    Gdiplus::Bitmap bmp(g.width, g.height, PixelFormat32bppARGB);
    if (bmp.GetLastStatus() != Gdiplus::Ok) return false;
    {
        Gdiplus::Graphics gfx(&bmp);
        HDC dstDC = gfx.GetHDC();
        BitBlt(dstDC, 0, 0, g.width, g.height, g.backDC, 0, 0, SRCCOPY);
        gfx.ReleaseHDC(dstDC);
    }
    int sx = 0, sy = 0, vw = 0, vh = 0;
    if (composite3d && r3d_view_visible(sx, sy, vw, vh) &&
        !r3d::glb::g_capRGBA.empty() && r3d::glb::g_capW > 0 && r3d::glb::g_capH > 0) {
        Gdiplus::Rect lockRc(0, 0, g.width, g.height);
        Gdiplus::BitmapData bd{};
        if (bmp.LockBits(&lockRc, Gdiplus::ImageLockModeRead | Gdiplus::ImageLockModeWrite,
                         PixelFormat32bppARGB, &bd) == Gdiplus::Ok) {
            int cw = r3d::glb::g_capW, ch = r3d::glb::g_capH;
            const unsigned char* src = r3d::glb::g_capRGBA.data();
            bool hasOv = (g_ovAny && g_ovBits && g_ovW == vw && g_ovH == vh);
            const uint32_t* ov = hasOv ? (const uint32_t*)g_ovBits : nullptr;
            int copyW = std::min(vw, cw);
            int copyH = std::min(vh, ch);
            for (int row = 0; row < copyH; ++row) {
                int dy = sy + row;
                if (dy < 0 || dy >= g.height) continue;
                uint32_t* dstRow = (uint32_t*)((unsigned char*)bd.Scan0 + (ptrdiff_t)dy * bd.Stride);
                const unsigned char* sRow = src + (size_t)row * (size_t)cw * 4;
                const uint32_t* oRow = ov ? (ov + (size_t)row * (size_t)vw) : nullptr;
                for (int col = 0; col < copyW; ++col) {
                    int dx = sx + col;
                    if (dx < 0 || dx >= g.width) continue;
                    uint32_t r = sRow[col * 4 + 0];
                    uint32_t gr = sRow[col * 4 + 1];
                    uint32_t b = sRow[col * 4 + 2];
                    uint32_t px = 0xFF000000u | (r << 16) | (gr << 8) | b;
                    if (oRow && (oRow[col] >> 24) != 0) {
                        uint32_t o = oRow[col], oa = o >> 24;
                        if (oa >= 255) px = o | 0xFF000000u;
                        else {  /* premultiplied: overlay + scene * (1 - a) */
                            uint32_t k = 255 - oa;
                            uint32_t rr = ((o >> 16) & 255) + r * k / 255;
                            uint32_t gg2 = ((o >> 8) & 255) + gr * k / 255;
                            uint32_t bb = (o & 255) + b * k / 255;
                            px = 0xFF000000u | (std::min(rr, 255u) << 16) | (std::min(gg2, 255u) << 8) | std::min(bb, 255u);
                        }
                    }
                    dstRow[dx] = px;
                }
            }
            bmp.UnlockBits(&bd);
        }
    }
    /* Find PNG encoder CLSID */
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (size == 0) return false;
    std::vector<unsigned char> buf(size);
    auto* enc = (Gdiplus::ImageCodecInfo*)buf.data();
    Gdiplus::GetImageEncoders(num, size, enc);
    CLSID clsid{};
    bool found = false;
    for (UINT i = 0; i < num; ++i) {
        if (enc[i].MimeType && std::wcscmp(enc[i].MimeType, L"image/png") == 0) {
            clsid = enc[i].Clsid; found = true; break;
        }
    }
    if (!found) return false;
    int wn = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    std::wstring wp((size_t)wn, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wp.data(), wn);
    if (!wp.empty() && wp.back() == 0) wp.pop_back();
    return bmp.Save(wp.c_str(), &clsid, nullptr) == Gdiplus::Ok;
#else
    if (!g.backBits) return false;
    std::vector<uint32_t> px(g.backBits, g.backBits + (size_t)g.backW * g.backH);
    int sx = 0, sy = 0, vw = 0, vh = 0;
    if (composite3d && r3d_view_visible(sx, sy, vw, vh) && !r3d::glb::g_capRGBA.empty()) {
        const int cw = r3d::glb::g_capW, ch = r3d::glb::g_capH;
        for (int y = 0; y < std::min(vh, ch); ++y)   /* the HUD is in it already */
            for (int x = 0; x < std::min(vw, cw); ++x) {
                const int dx = sx + x, dy = sy + y;
                if (dx < 0 || dy < 0 || dx >= g.backW || dy >= g.backH) continue;
                const unsigned char* c = &r3d::glb::g_capRGBA[((size_t)y * cw + x) * 4];
                px[(size_t)dy * g.backW + dx] = (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
            }
    }
    cairo_surface_t* s = cairo_image_surface_create_for_data((unsigned char*)px.data(), CAIRO_FORMAT_RGB24, g.backW, g.backH, g.backW * 4);
    const bool ok = cairo_surface_write_to_png(s, path.c_str()) == CAIRO_STATUS_SUCCESS;
    cairo_surface_destroy(s);
    return ok;
#endif
}

/* JSON has no inf/nan; a non-finite engine value would make the whole reply
   unparsable, so report 0 instead. */
static double finite_or_zero(double v) {
    return std::isfinite(v) ? v : 0.0;
}

/* Send the reply for the parked editor operation (if its client is still
   connected) and free the slot. */
static void edit_complete(const std::string& json) {
    if (g_edit.waitSock != kBadSock) {
        for (auto& c : g_clients) {
            if (c.sock != g_edit.waitSock) continue;
            c.waiting = false;
            std::string out = json + "\n";
            size_t sent = 0;
            while (sent < out.size()) {
                int w = (int)::send(c.sock, out.data() + sent, (int)(out.size() - sent), 0);
                if (w <= 0) break;
                sent += (size_t)w;
            }
            break;
        }
    }
    g_edit = EditOp{};
}

static std::string handle_request(const std::string& req) {
    g_recTouched = true;   /* it may change the scene */
    std::string cmd;
    if (!jget_str(req, "cmd", cmd)) {
        return "{\"ok\":false,\"error\":\"missing cmd\"}";
    }

    if (cmd == "ping") {
        return "{\"ok\":true,\"engine\":\"Eyescire\",\"port\":" + std::to_string(g_port) + "}";
    }

    if (cmd == "get_state") {
        int active_count = 0;
        for (const auto& e : g.entities) if (e.active) ++active_count;
        std::string active_scene;
        if (g.projActiveScene >= 0 && g.projActiveScene < (int)g.projScenes.size())
            active_scene = g.projScenes[g.projActiveScene];
        char buf[512];
        std::snprintf(buf, sizeof(buf),
            "{\"ok\":true,\"frame\":%llu,\"width\":%d,\"height\":%d,\"entity_count\":%d,"
            "\"project_loaded\":%s,\"playing\":%s,\"paused\":%s,\"physics_active\":%s,"
            "\"view_x\":%d,\"view_y\":%d,\"view_w\":%d,\"view_h\":%d,"
            "\"cam_x\":%.3f,\"cam_y\":%.3f,\"cam_zoom\":%.3f",
            (unsigned long long)g_frameCount,
            g.width, g.height, active_count,
            g.projLoaded ? "true" : "false",
            g_isPlaying ? "true" : "false",
            g_isPaused ? "true" : "false",
            engine_physics_active() ? "true" : "false",
            g.viewX, g.viewY, g.viewW, g.viewH,
            finite_or_zero((double)g.viewCamX), finite_or_zero((double)g.viewCamY),
            finite_or_zero((double)g.viewZoom));
        std::string o = buf;
        o += ",\"compile_active\":";
        o += g_compileActive ? "true" : "false";
        o += ",\"last_build_error\":" + jesc(g_lastBuildError);
        o += ",\"project_name\":" + jesc(g.projName);
        o += ",\"project_root\":" + jesc(g.projRoot);
        o += ",\"active_scene\":" + jesc(active_scene);
        o += ",\"r3d_backend\":"  + jesc(engine_r3d_backend_name());
        o += "}";
        return o;
    }

    if (cmd == "list_entities") {
        std::string o = "{\"ok\":true,\"entities\":[";
        bool first = true;
        for (int s = 0; s < (int)g.entities.size(); ++s) {
            if (!g.entities[s].active) continue;
            if (!first) o.push_back(',');
            first = false;
            o += entity_to_json(s, false);
        }
        o += "]}";
        return o;
    }

    if (cmd == "get_entity") {
        int s = resolve_slot(req);
        if (s < 0) return "{\"ok\":false,\"error\":\"entity not found\"}";
        std::string j = entity_to_json(s, true);
        int px = 0, pz = 0;
        if (jget_int(req, "probe_x", px) && jget_int(req, "probe_z", pz) && !j.empty()) {
            /* ground height of a terrain under scene x, z; on water, the
               moving surface there */
            bool wat = g.entities[s].kind == "water";
            double gy = wat ? engine_water_height_at(s, px, pz) : engine_terrain_height_at(s, px, pz);
            char gb[64];
            std::snprintf(gb, sizeof(gb), wat ? ",\"water_y\":%.2f" : ",\"ground_y\":%.2f", gy);
            j.insert(j.size() - 1, gb);
        }
        return "{\"ok\":true,\"entity\":" + j + "}";
    }

    if (cmd == "create_entity") {
        std::string kind = "rect", name = "Entity";
        jget_str(req, "kind", kind);
        jget_str(req, "name", name);
        int x = 0, y = 0, z = 0, w = 64, h = 64, depth = 0;
        int r = 120, g_ = 180, b = 240, a = 255;
        {
            /* game UI starts with the built-in look's colors, as from the editor's menu */
            Entity probe;
            probe.kind = kind;
            const int role = ui_style_role(probe);
            if (role == 3) { r = 0; g_ = 112; b = 224; }
            else if (role == 1) r = g_ = b = 36;
            else if (role == 2) r = g_ = b = 56;
            else if (role == 4) r = g_ = b = 225;
        }
        jget_int(req, "x", x); jget_int(req, "y", y); jget_int(req, "z", z);
        jget_int(req, "w", w); jget_int(req, "h", h); jget_int(req, "depth", depth);
        jget_int(req, "r", r); jget_int(req, "g", g_); jget_int(req, "b", b);
        jget_int(req, "a", a);
        int s = engine_entity_create(kind.c_str(), name.c_str(), x, y, w, h, r, g_, b);
        if (s < 0) return "{\"ok\":false,\"error\":\"entity table full\"}";
        if (z != 0) engine_entity_set_z(s, z);
        if (depth > 0) engine_entity_set_depth(s, depth);
        if (a != 255) g.entities[s].a = std::clamp(a, 0, 255);
        apply_entity_props(s, req);
        engine_undo_save_create(s);
        return "{\"ok\":true,\"entity\":" + entity_to_json(s, true) + "}";
    }

    if (cmd == "update_entity") {
        int s = resolve_slot(req);
        if (s < 0) return "{\"ok\":false,\"error\":\"entity not found\"}";
        engine_undo_save_modify(s);
        int iv = 0; std::string sv;
        if (jget_str(req, "new_name", sv)) engine_entity_set_name(s, sv.c_str());
        if (jget_str(req, "kind", sv))     engine_entity_set_kind(s, sv.c_str());
        if (jget_int(req, "x", iv))        engine_entity_set_x(s, iv);
        if (jget_int(req, "y", iv))        engine_entity_set_y(s, iv);
        if (jget_int(req, "z", iv))        engine_entity_set_z(s, iv);
        if (jget_int(req, "w", iv))        engine_entity_set_w(s, std::max(1, iv));
        if (jget_int(req, "h", iv))        engine_entity_set_h(s, std::max(1, iv));
        if (jget_int(req, "depth", iv))    engine_entity_set_depth(s, iv);
        if (jget_int(req, "r", iv))        g.entities[s].r = std::clamp(iv, 0, 255);
        if (jget_int(req, "g", iv))        g.entities[s].g = std::clamp(iv, 0, 255);
        if (jget_int(req, "b", iv))        g.entities[s].b = std::clamp(iv, 0, 255);
        if (jget_int(req, "a", iv))        engine_entity_set_alpha(s, iv);
        apply_entity_props(s, req);
        return "{\"ok\":true,\"entity\":" + entity_to_json(s, true) + "}";
    }

    if (cmd == "delete_entity") {
        int s = resolve_slot(req);
        if (s < 0) return "{\"ok\":false,\"error\":\"entity not found\"}";
        engine_undo_save_delete(s);
        engine_entity_destroy(s);
        return "{\"ok\":true,\"deleted_slot\":" + std::to_string(s) + "}";
    }

    if (cmd == "select_entity") {
        int s = resolve_slot(req);
        int clear = 1;
        jget_int(req, "clear_others", clear);
        if (clear) {
            for (int i = 0; i < (int)g.entities.size(); ++i)
                if (g.entities[i].active) g.entities[i].selected = false;
        }
        if (s >= 0) engine_entity_set_selected(s, 1);
        return "{\"ok\":true,\"selected_slot\":" + std::to_string(s) + "}";
    }

    if (cmd == "clear_scene") {
        engine_entity_clear_all();
        return "{\"ok\":true}";
    }

    if (cmd == "save_scene") {
        std::string path;
        if (!jget_str(req, "path", path) || path.empty()) {
            if (g.projLoaded && g.projActiveScene >= 0 && g.projActiveScene < (int)g.projScenes.size())
                path = (fs::path(g.projRoot) / g.projScenes[g.projActiveScene]).string();
        }
        if (path.empty()) return "{\"ok\":false,\"error\":\"no scene path\"}";
        int ok = engine_scene_save(path.c_str());
        return ok ? ("{\"ok\":true,\"path\":" + jesc(path) + "}")
                  : "{\"ok\":false,\"error\":\"engine_scene_save failed\"}";
    }

    if (cmd == "load_scene") {
        std::string path;
        if (!jget_str(req, "path", path) || path.empty())
            return "{\"ok\":false,\"error\":\"missing path\"}";
        if (g.projLoaded && !fs::path(path).is_absolute())
            path = (fs::path(g.projRoot) / path).string();
        int ok = engine_scene_load(path.c_str());
        return ok ? ("{\"ok\":true,\"path\":" + jesc(path) + "}")
                  : "{\"ok\":false,\"error\":\"engine_scene_load failed\"}";
    }

    if (cmd == "input_actions") {
        if (!g.projLoaded) return "{\"ok\":false,\"error\":\"no project open\"}";
        std::string name, controls, to;
        bool drop = false;
        int iv = 0;
        jget_str(req, "name", name);
        if (jget_int(req, "remove", iv)) drop = iv != 0;
        int at = -1;
        for (int i = 0; i < engine_action_count(); ++i) if (eq_i(engine_action_name(i), name)) at = i;
        if (!name.empty()) {
            if (drop) {
                if (at < 0) return "{\"ok\":false,\"error\":\"no such action\"}";
                engine_action_remove(at);
            } else {
                if (at < 0) at = engine_action_add(name.c_str());
                if (at < 0) return "{\"ok\":false,\"error\":\"could not add it\"}";
                if (jget_str(req, "rename", to) && !engine_action_rename(at, to.c_str())) return "{\"ok\":false,\"error\":\"that name is taken\"}";
                if (jget_str(req, "controls", controls) && !engine_action_set_binds(at, controls.c_str()))
                    return "{\"ok\":false,\"error\":\"a control was not understood; write e.g. Space, Left Mouse, Pad A, Left Stick Left, Right Trigger\"}";
            }
        }
        std::string o = "{\"ok\":true,\"actions\":[";
        for (int i = 0; i < engine_action_count(); ++i) {
            o += std::string(i ? "," : "") + "{\"name\":" + jesc(engine_action_name(i)) + ",\"controls\":[";
            for (int k = 0; k < engine_action_bind_count(i); ++k) o += std::string(k ? "," : "") + jesc(engine_action_bind_name(i, k));
            o += "]}";
        }
        return o + "]}";
    }

    if (cmd == "list_scenes") {
        std::string o = "{\"ok\":true,\"active\":" + std::to_string(g.projActiveScene) + ",\"scenes\":[";
        for (size_t i = 0; i < g.projScenes.size(); ++i) {
            if (i) o.push_back(',');
            o += jesc(g.projScenes[i]);
        }
        o += "]}";
        return o;
    }

    if (cmd == "switch_scene") {
        int idx = -1;
        if (!jget_int(req, "index", idx)) {
            std::string rel;
            if (jget_str(req, "scene", rel)) {
                for (int i = 0; i < (int)g.projScenes.size(); ++i) {
                    if (g.projScenes[i] == rel || fs::path(g.projScenes[i]).filename().string() == rel) {
                        idx = i; break;
                    }
                }
            }
        }
        if (idx < 0 || idx >= (int)g.projScenes.size())
            return "{\"ok\":false,\"error\":\"scene not found\"}";
        g.projActiveScene = idx;
        std::string full = (fs::path(g.projRoot) / g.projScenes[idx]).string();
        int ok = engine_scene_load(full.c_str());
        return ok ? ("{\"ok\":true,\"index\":" + std::to_string(idx) + ",\"scene\":" + jesc(g.projScenes[idx]) + "}")
                  : "{\"ok\":false,\"error\":\"failed to load scene\"}";
    }

    if (cmd == "physics_control") {
        std::string action;
        jget_str(req, "action", action);
        double gx = 0, gy = 0;
        if (jget_num(req, "gx", gx) && jget_num(req, "gy", gy))
            engine_physics_set_gravity((float)gx, (float)gy);
        if (action == "start") engine_physics_begin();
        else if (action == "stop") engine_physics_end();
        else if (action == "step") {
            double dt = 1.0 / 60.0;
            jget_num(req, "dt", dt);
            engine_physics_step(dt);
        }
        return std::string("{\"ok\":true,\"physics_active\":") +
               (engine_physics_active() ? "true" : "false") + "}";
    }

    if (cmd == "get_logs") {
        int limit = 50;
        jget_int(req, "limit", limit);
        int total = engine_log_count();
        int start = std::max(0, total - std::max(1, limit));
        std::string o = "{\"ok\":true,\"total\":" + std::to_string(total) + ",\"lines\":[";
        for (int i = start; i < total; ++i) {
            if (i > start) o.push_back(',');
            const char* ln = engine_log_get(i);
            o += jesc(ln ? ln : "");
        }
        o += "]}";
        return o;
    }

    if (cmd == "ui_theme") {
        /* list | add (name, preset 0..3 or copy) | set (name, fields...) | rename (name, to) | remove (name) */
        static const char* tk[] = { "panel", "button", "accent", "track", "text", "radius", "border",
                                    "border_color", "gradient", "gradient_shade", "text_outline",
                                    "text_outline_color", "text_effect", "text_effect_color",
                                    "text_effect_size", "glow", "glow_color" };
        std::string action = "list", name, sv;
        jget_str(req, "action", action);
        jget_str(req, "name", name);
        int idx = name.empty() ? -1 : engine_ui_theme_find(name.c_str());
        if (action == "add") {
            int preset = 0;
            jget_int(req, "preset", preset);
            std::string copy;
            int from = jget_str(req, "copy", copy) ? engine_ui_theme_find(copy.c_str()) : -1;
            idx = engine_ui_theme_add(name.empty() ? "Theme" : name.c_str(), preset, from);
            if (idx < 0) return "{\"ok\":false,\"error\":\"could not add a theme (no project, or 64 already)\"}";
            action = "set";
        }
        if (action == "set" || action == "rename" || action == "remove") {
            if (idx < 0) return "{\"ok\":false,\"error\":\"no theme with that name\"}";
            if (action == "remove") { engine_ui_theme_remove(idx); idx = -1; }
            else if (action == "rename") {
                std::string to;
                if (!jget_str(req, "to", to) || !engine_ui_theme_rename(idx, to.c_str()))
                    return "{\"ok\":false,\"error\":\"missing or taken new name (to)\"}";
            } else {
                for (int k = 0; k < 17; ++k) {
                    int v = 0;
                    if (mcp_color_or_int(req, tk[k], v)) engine_ui_theme_set(idx, k, v);
                }
                if (jget_str(req, "font", sv)) engine_ui_theme_set_font(idx, sv.c_str());
            }
        }
        std::string o = "{\"ok\":true,\"themes\":[";
        for (int i = 0; i < engine_ui_theme_count(); ++i) {
            if (i) o += ",";
            o += "{\"name\":" + jesc(engine_ui_theme_name(i));
            for (int k = 0; k < 17; ++k) o += ",\"" + std::string(tk[k]) + "\":" + std::to_string(engine_ui_theme_get(i, k));
            o += ",\"font\":" + jesc(engine_ui_theme_font(i)) + "}";
        }
        return o + "]}";
    }

    if (cmd == "navigation") {
        std::string action = "info";
        jget_str(req, "action", action);
        char buf[512];
        if (action == "info" || action == "rebuild") {
            if (action == "rebuild") engine_nav_rebuild();
            std::string o = "{\"ok\":true,\"areas\":[";
            bool first = true;
            for (int s = 0; s < (int)g.entities.size(); ++s) {
                const Entity& a = g.entities[s];
                if (!a.active || a.kind != "nav_area") continue;
                std::snprintf(buf, sizeof(buf),
                    "%s{\"id\":%d,\"name\":%s,\"x\":%d,\"y\":%d,\"z\":%d,\"w\":%d,\"h\":%d,\"depth\":%d,"
                    "\"walkable_cells\":%d,\"islands\":%d,\"cells_across\":%d,\"cells_deep\":%d,\"cell_px\":%d}",
                    first ? "" : ",", a.id, jesc(a.name).c_str(), a.x, a.y, a.z, a.w, a.h, a.depth,
                    engine_nav_area_info(s, 0), engine_nav_area_info(s, 1), engine_nav_area_info(s, 2),
                    engine_nav_area_info(s, 3), engine_nav_area_info(s, 4));
                o += buf;
                first = false;
            }
            o += "],\"agents\":[";
            first = true;
            for (int s = 0; s < (int)g.entities.size(); ++s) {
                const Entity& e = g.entities[s];
                if (!e.active || !e.navAgent) continue;
                std::snprintf(buf, sizeof(buf), "%s{\"id\":%d,\"name\":%s,\"status\":%d,\"distance_left\":%.1f,\"route_index\":%d}",
                              first ? "" : ",", e.id, jesc(e.name).c_str(), engine_nav_status(s), engine_nav_remaining(s),
                              engine_nav_route_index(s));
                o += buf;
                first = false;
            }
            return o + "]}";
        }
        if (action == "path" || action == "nearest" || action == "random") {
            double x0 = 0, y0 = 0, z0 = 0, x1 = 0, y1 = 0, z1 = 0, rad = 300;
            jget_num(req, "x", x0); jget_num(req, "y", y0); jget_num(req, "z", z0);
            jget_num(req, "to_x", x1); jget_num(req, "to_y", y1); jget_num(req, "to_z", z1);
            jget_num(req, "radius", rad);
            if (action == "nearest" || action == "random") {
                int ok = action == "nearest" ? engine_nav_nearest_point((float)x0, (float)y0, (float)z0)
                                             : engine_nav_random_point((float)x0, (float)y0, (float)z0, (float)rad);
                if (!ok) return "{\"ok\":false,\"error\":\"no walkable point there (is it inside a Nav Area?)\"}";
                std::snprintf(buf, sizeof(buf), "{\"ok\":true,\"x\":%.1f,\"y\":%.1f,\"z\":%.1f}",
                              engine_nav_point(0), engine_nav_point(1), engine_nav_point(2));
                return buf;
            }
            int n = engine_nav_find_path((float)x0, (float)y0, (float)z0, (float)x1, (float)y1, (float)z1);
            if (n <= 0) return "{\"ok\":false,\"error\":\"no path (the start must be inside a Nav Area, on walkable ground)\"}";
            std::string o = "{\"ok\":true,\"points\":[";
            double len = 0, lx = 0, ly = 0, lz = 0;
            for (int i = 0; i < n; ++i) {
                double px = engine_nav_path_point(i, 0), py = engine_nav_path_point(i, 1), pz = engine_nav_path_point(i, 2);
                if (i) len += std::sqrt((px - lx) * (px - lx) + (pz - lz) * (pz - lz) + (g.render3d ? 0.0 : (py - ly) * (py - ly)));
                lx = px; ly = py; lz = pz;
                std::snprintf(buf, sizeof(buf), "%s[%.1f,%.1f,%.1f]", i ? "," : "", px, py, pz);
                o += buf;
            }
            std::snprintf(buf, sizeof(buf), "],\"length_px\":%.1f}", len);
            return o + buf;
        }
        if (action == "noise") {
            double x = 0, y = 0, z = 0, rad = 10;
            jget_num(req, "x", x); jget_num(req, "y", y); jget_num(req, "z", z);
            jget_num(req, "radius", rad);
            if (!engine_physics_active()) return "{\"ok\":false,\"error\":\"noises are heard only while playing\"}";
            engine_make_noise((float)x, (float)y, (float)z, (float)rad);
            return std::string("{\"ok\":true,\"playing\":") + (engine_physics_active() ? "true" : "false") + "}";
        }
        int s = resolve_slot(req);
        if (s < 0) return "{\"ok\":false,\"error\":\"entity not found\"}";
        if (action == "senses") {
            static const char* states[] = { "calm", "suspicious", "alert", "searching" };
            int st = std::clamp(engine_sense_state(s), 0, 3);
            int ts = engine_sense_target(s);
            std::snprintf(buf, sizeof(buf),
                "{\"ok\":true,\"playing\":%s,\"sense_on\":%d,\"state\":\"%s\",\"can_see\":%s,\"awareness\":%d,"
                "\"target\":%s,\"last_x\":%.1f,\"last_y\":%.1f,\"last_z\":%.1f}",
                engine_physics_active() ? "true" : "false", g.entities[s].senseOn, states[st],
                engine_sense_sees(s) ? "true" : "false", engine_sense_awareness(s),
                ts >= 0 ? jesc(g.entities[ts].name).c_str() : "null",
                engine_sense_last(s, 0), engine_sense_last(s, 1), engine_sense_last(s, 2));
            return buf;
        }
        if (action == "fit") {
            engine_undo_save_modify(s);
            if (!engine_nav_fit(s)) return "{\"ok\":false,\"error\":\"not a nav_area, or nothing solid in the scene\"}";
            return "{\"ok\":true,\"entity\":" + entity_to_json(s, true) + "}";
        }
        int ok = 1;
        if (action == "move_to") {
            double x = 0, y = 0, z = 0;
            jget_num(req, "to_x", x); jget_num(req, "to_y", y); jget_num(req, "to_z", z);
            ok = engine_nav_move_to(s, (float)x, (float)y, (float)z);
        } else if (action == "follow") {
            std::string t;
            jget_str(req, "target", t);
            int ts = engine_entity_find_by_name(t.c_str());
            if (ts < 0) return "{\"ok\":false,\"error\":\"target not found\"}";
            ok = engine_nav_follow(s, ts);
        } else if (action == "patrol") {
            ok = engine_nav_patrol(s);
            if (!ok) return "{\"ok\":false,\"error\":\"no route: set nav_route to waypoint names\"}";
        } else if (action == "wander") {
            double rad = 8;
            jget_num(req, "radius", rad);
            ok = engine_nav_wander(s, (float)rad);
        } else if (action == "stop") {
            engine_nav_stop(s);
        } else if (action != "status") {
            return "{\"ok\":false,\"error\":\"unknown action\"}";
        }
        const Entity& e = g.entities[s];
        std::snprintf(buf, sizeof(buf),
            "{\"ok\":%s,\"playing\":%s,\"status\":%d,\"distance_left\":%.1f,\"route_index\":%d,\"x\":%d,\"y\":%d,\"z\":%d}",
            ok ? "true" : "false", engine_physics_active() ? "true" : "false", engine_nav_status(s), engine_nav_remaining(s),
            engine_nav_route_index(s), e.x, e.y, e.z);
        return buf;
    }

    if (cmd == "bake_light_probes") {
        engine_gi_bake();
        return "{\"ok\":true}";
    }

    if (cmd == "bake_reflection_probe") {
        engine_refl_probe_bake();
        return "{\"ok\":true}";
    }

    if (cmd == "clear_logs") {
        engine_log_clear();
        return "{\"ok\":true}";
    }

    if (cmd == "log_message") {
        std::string msg;
        jget_str(req, "message", msg);
        engine_log(msg.c_str());
        return "{\"ok\":true}";
    }

    if (cmd == "play_control") {
        std::string action = "status";
        jget_str(req, "action", action);
        bool queued = false;
        if (action == "start") {
            g_playCmd = 1;
            queued = true;
            g_playStopping = 0;
            if (!g_isPlaying && g.projLoaded) g_playStarting = 1;
        } else if (action == "stop") {
            g_playCmd = 2;
            queued = true;
            g_playStarting = 0;
            if (g_isPlaying) g_playStopping = 1;
        } else if (action == "pause")  { g_playCmd = 3; queued = true; }
        else if (action == "resume") { g_playCmd = 4; queued = true; }
        else if (action == "step")   { g_playCmd = 5; queued = true; }
        if (!g.projLoaded) { g_playStarting = 0; g_playStopping = 0; }
        bool pending = queued || (g_playCmd != 0) || (g_compileActive != 0) ||
                       (g_playStarting != 0 && !g_isPlaying) ||
                       (g_playStopping != 0 && g_isPlaying != 0);
        return std::string("{\"ok\":true,\"action\":") + jesc(action) +
               ",\"playing\":"        + (g_isPlaying ? "true" : "false") +
               ",\"paused\":"         + (g_isPaused  ? "true" : "false") +
               ",\"pending\":"        + (pending     ? "true" : "false") +
               ",\"compile_active\":" + (g_compileActive ? "true" : "false") +
               ",\"last_build_error\":" + jesc(g_lastBuildError) +
               ",\"editor_loop\":"    + (g_playLoopSeen ? "true" : "false") +
               ",\"frame\":"          + std::to_string((unsigned long long)g_frameCount) + "}";
    }

    if (cmd == "input_key") {
        int vk = -1;
        std::string kname;
        if (!jget_int(req, "vk", vk) && jget_str(req, "key", kname))
            vk = parse_vk_name(kname);
        if (vk < 0 || vk >= 256)
            return "{\"ok\":false,\"error\":\"invalid key or vk\"}";
        std::string action = "tap";
        jget_str(req, "action", action);
        int hold_frames = 6;
        jget_int(req, "hold_frames", hold_frames);
        if (action == "down") {
            if (!g.keyDown[vk]) g.keyPressed[vk] = true;
            g.keyDown[vk] = true;
            g_vkeyHeld[vk] = true;
            g_vkeyTTL[vk] = hold_frames > 0 ? hold_frames : 0;
        } else if (action == "up") {
            if (g.keyDown[vk]) g.keyReleased[vk] = true;
            g.keyDown[vk] = false;
            g_vkeyHeld[vk] = false;
            g_vkeyTTL[vk] = 0;
        } else { /* tap */
            g.keyPressed[vk] = true;
            g.keyDown[vk] = true;
            g_vkeyHeld[vk] = true;
            g_vkeyTTL[vk] = std::max(1, hold_frames);
        }
        return "{\"ok\":true,\"vk\":" + std::to_string(vk) + ",\"action\":" + jesc(action) + "}";
    }

    if (cmd == "input_mouse") {
        std::string action = "move";
        jget_str(req, "action", action);
        int x = g.mouseX, y = g.mouseY, btn = 0, delta = 0;
        if (jget_int(req, "x", x)) g.mouseX = x;
        if (jget_int(req, "y", y)) g.mouseY = y;
        jget_int(req, "button", btn);
        btn = std::clamp(btn, 0, 2);
        if (action == "down") {
            g.mouseDown[btn] = true;
            g.mousePressed[btn] = true;
        } else if (action == "up") {
            g.mouseDown[btn] = false;
            g.mouseReleased[btn] = true;
        } else if (action == "click") {
            g.mousePressed[btn] = true;
            g.mouseReleased[btn] = true;
            g.mouseDown[btn] = false;
        } else if (action == "wheel") {
            jget_int(req, "delta", delta);
            g.mouseWheelAccum += delta;
        }
        return "{\"ok\":true,\"action\":" + jesc(action) +
               ",\"x\":" + std::to_string(g.mouseX) +
               ",\"y\":" + std::to_string(g.mouseY) + "}";
    }

    if (cmd == "capture_screenshot") {
        std::string path;
        if (!jget_str(req, "path", path) || path.empty()) {
            fs::path p = fs::temp_directory_path() / "eyescire_mcp_screenshot.png";
            path = p.string();
        }
        int sx = 0, sy = 0, vw = 0, vh = 0;
        if (!g_shot.pending && (r3d_view_visible(sx, sy, vw, vh) || r3d::g_prepUp)) {   /* not a picture of "Preparing shaders" */
            engine_r3d_capture_arm();
            g_shot.pending = true;
            g_shot.path = path;
            g_shot.framesLeft = 3;
            return kDeferredShot;
        }
        bool ok = save_backbuffer_png(path, false);
        return ok ? ("{\"ok\":true,\"path\":" + jesc(path) +
                     ",\"width\":" + std::to_string(g.width) +
                     ",\"height\":" + std::to_string(g.height) + "}")
                  : "{\"ok\":false,\"error\":\"screenshot capture failed\"}";
    }

    if (cmd == "get_watches") {
        std::string name;
        bool filter = jget_str(req, "name", name) && !name.empty();
        std::string o = "{\"ok\":true,\"frame\":" + std::to_string((unsigned long long)g_frameCount) +
                        ",\"watches\":[";
        bool first = true;
        for (const auto& kv : g_watches) {
            if (filter && kv.first != name) continue;
            if (!first) o.push_back(',');
            first = false;
            o += "{\"name\":" + jesc(kv.first) +
                 ",\"value\":" + jesc(kv.second.value) +
                 ",\"frame\":" + std::to_string((unsigned long long)kv.second.frame) + "}";
        }
        o += "]}";
        return o;
    }

    if (cmd == "clear_watches") {
        std::string name;
        if (jget_str(req, "name", name) && !name.empty()) g_watches.erase(name);
        else g_watches.clear();
        return "{\"ok\":true,\"remaining\":" + std::to_string((unsigned long long)g_watches.size()) + "}";
    }

    if (cmd == "list_assets") {
        if (!g.projLoaded) return "{\"ok\":false,\"error\":\"no project is open\"}";
        engine_project_rescan_assets();
        std::string o = "{\"ok\":true,\"assets\":[";
        for (size_t i = 0; i < g.projAssets.size(); ++i) {
            if (i) o.push_back(',');
            o += jesc("assets/" + g.projAssets[i]);
        }
        o += "]}";
        return o;
    }

    if (cmd == "list_scripts") {
        if (!g.projLoaded) return "{\"ok\":false,\"error\":\"no project is open\"}";
        engine_project_rescan_scripts();
        std::string o = "{\"ok\":true,\"scripts\":[";
        for (size_t i = 0; i < g.projScripts.size(); ++i) {
            if (i) o.push_back(',');
            o += jesc(g.projScripts[i]);
        }
        o += "]}";
        return o;
    }

    if (cmd == "list_prefabs") {
        if (!g.projLoaded) return "{\"ok\":false,\"error\":\"no project is open\"}";
        engine_project_rescan_prefabs();
        std::string o = "{\"ok\":true,\"prefabs\":[";
        for (size_t i = 0; i < g.projPrefabs.size(); ++i) {
            if (i) o.push_back(',');
            o += jesc(g.projPrefabs[i]);
        }
        o += "]}";
        return o;
    }

    if (cmd == "create_prefab") {
        if (!g.projLoaded) return "{\"ok\":false,\"error\":\"no project is open\"}";
        int s = resolve_slot(req);
        if (s < 0) return "{\"ok\":false,\"error\":\"entity not found\"}";
        std::string prefab;
        if (!jget_str(req, "prefab", prefab) || prefab.empty())
            return "{\"ok\":false,\"error\":\"missing prefab name\"}";
        for (char& c : prefab) if (c == '\\') c = '/';
        if (prefab.rfind("prefabs/", 0) == 0) prefab = prefab.substr(8);
        if (prefab.empty() || prefab[0] == '/' || prefab.find("..") != std::string::npos)
            return "{\"ok\":false,\"error\":\"invalid prefab name\"}";
        if (!ends_with(prefab, ".prefab")) prefab += ".prefab";
        if (!engine_project_save_prefab(prefab.c_str(), s))
            return "{\"ok\":false,\"error\":\"failed to save prefab\"}";
        return "{\"ok\":true,\"prefab\":" + jesc(prefab) + ",\"path\":" + jesc("prefabs/" + prefab) + "}";
    }

    if (cmd == "spawn_prefab") {
        if (!g.projLoaded) return "{\"ok\":false,\"error\":\"no project is open\"}";
        engine_project_rescan_prefabs();
        int idx = -1;
        if (!jget_int(req, "index", idx)) {
            std::string prefab;
            if (jget_str(req, "prefab", prefab) && !prefab.empty()) {
                for (char& c : prefab) if (c == '\\') c = '/';
                if (prefab.rfind("prefabs/", 0) == 0) prefab = prefab.substr(8);
                std::string with_ext = ends_with(prefab, ".prefab") ? prefab : (prefab + ".prefab");
                for (int i = 0; i < (int)g.projPrefabs.size(); ++i) {
                    if (g.projPrefabs[i] == prefab || g.projPrefabs[i] == with_ext) {
                        idx = i; break;
                    }
                }
            }
        }
        if (idx < 0 || idx >= (int)g.projPrefabs.size())
            return "{\"ok\":false,\"error\":\"prefab not found\"}";
        int x = 0, y = 0, z = 0;
        jget_int(req, "x", x);
        jget_int(req, "y", y);
        int slot = engine_project_spawn_prefab(idx, x, y);
        if (slot < 0) return "{\"ok\":false,\"error\":\"failed to spawn prefab\"}";
        if (jget_int(req, "z", z)) engine_entity_set_z(slot, z);
        std::string new_name;
        if (jget_str(req, "name", new_name) && !new_name.empty())
            engine_entity_set_name(slot, new_name.c_str());
        engine_undo_save_create(slot);
        return "{\"ok\":true,\"prefab\":" + jesc(g.projPrefabs[idx]) + ",\"entity\":" + entity_to_json(slot, true) + "}";
    }

    if (cmd == "import_asset") {
        if (!g.projLoaded) return "{\"ok\":false,\"error\":\"no project is open\"}";
        std::string path, subdir;
        if (!jget_str(req, "path", path) || path.empty())
            return "{\"ok\":false,\"error\":\"missing path\"}";
        jget_str(req, "subdir", subdir);
        if (!engine_project_import_asset_into(path.c_str(), subdir.empty() ? nullptr : subdir.c_str()))
            return "{\"ok\":false,\"error\":\"failed to import asset (check that path exists and subdir is valid)\"}";
        return "{\"ok\":true,\"asset\":" + jesc(g_lastImport) + "}";
    }

    if (cmd == "undo") {
        int did = engine_undo();
        return std::string("{\"ok\":true,\"undone\":") + (did ? "true" : "false") +
               ",\"undo_depth\":" + std::to_string(engine_undo_depth()) +
               ",\"redo_depth\":" + std::to_string(engine_redo_depth()) + "}";
    }

    if (cmd == "redo") {
        int did = engine_redo();
        return std::string("{\"ok\":true,\"redone\":") + (did ? "true" : "false") +
               ",\"undo_depth\":" + std::to_string(engine_undo_depth()) +
               ",\"redo_depth\":" + std::to_string(engine_redo_depth()) + "}";
    }

    if (cmd == "get_project_settings") {
        if (!g.projLoaded) return "{\"ok\":false,\"error\":\"no project is open\"}";
        const char* ss = engine_project_start_scene();
        std::string o = "{\"ok\":true,\"name\":" + jesc(g.projName) +
                        ",\"root\":" + jesc(g.projRoot) +
                        ",\"start_scene\":" + jesc(ss ? ss : "") +
                        ",\"prefs\":{";
        for (int i = 0; i < kPrefCount; ++i) {
            if (i) o.push_back(',');
            o += jesc(kPrefKey[i]) + ":" + std::to_string(engine_pref_int(kPrefKey[i], kPrefDef[i]));
        }
        o += "}}";
        return o;
    }

    if (cmd == "update_project_settings") {
        if (!g.projLoaded) return "{\"ok\":false,\"error\":\"no project is open\"}";
        std::string sv;
        if (jget_str(req, "name", sv) && !sv.empty())
            engine_project_set_name(sv.c_str());
        if (jget_str(req, "start_scene", sv) && !sv.empty())
            engine_project_set_start_scene(sv.c_str());
        int iv = 0;
        for (int i = 0; i < kPrefCount; ++i) {
            if (jget_int(req, kPrefKey[i], iv))
                engine_pref_set_int(kPrefKey[i], iv);
        }
        return handle_request("{\"cmd\":\"get_project_settings\"}");
    }

    if (cmd == "get_scene_settings") {
        char buf[384];
        std::snprintf(buf, sizeof(buf),
            "{\"ok\":true,\"render3d\":%s,\"clear_r\":%d,\"clear_g\":%d,\"clear_b\":%d,"
            "\"fov\":%.2f,\"sky\":%d,\"gravity_x\":%.3f,\"gravity_y\":%.3f,\"physics_ppm\":%.3f,"
            "\"wind_strength\":%d,\"wind_dir\":%d,\"season\":%d",
            engine_scene_render3d() ? "true" : "false",
            engine_scene_clear_r(), engine_scene_clear_g(), engine_scene_clear_b(),
            (double)engine_scene_fov(), engine_scene_sky(),
            (double)engine_physics_gravity_x(), (double)engine_physics_gravity_y(),
            (double)engine_physics_ppm(), engine_wind_strength(), engine_wind_dir(), engine_season());
        std::string o = buf;
        static const char* kVf[] = { "vfog_on", "vfog_haze", "vfog_ground", "vfog_height", "vfog_floor",
                                     "vfog_r", "vfog_g", "vfog_b", "vfog_light", "vfog_beams",
                                     "vfog_patchy", "vfog_reach" };
        for (int i = 0; i < 12; ++i) o += ",\"" + std::string(kVf[i]) + "\":" + std::to_string(engine_vfog(i));
        static const char* kSh[] = { "shadow_soft", "shadow_dist", "shadow_contact", "shadow_contact_reach" };
        for (int i = 0; i < 4; ++i) o += ",\"" + std::string(kSh[i]) + "\":" + std::to_string(engine_shadow_get(i));
        o += look_json(-1);
        o += ",\"players_join\":" + std::to_string(engine_player_setting(0)) + ",\"players_stacked\":" + std::to_string(engine_player_setting(1))
           + ",\"players_share_keyboard\":" + std::to_string(engine_player_setting(2));
        o += ",\"vertex_lighting\":" + std::to_string(engine_vertex_light_get(0)) + ",\"vertex_lighting_grid\":" + std::to_string(engine_vertex_light_get(1));
        o += ",\"bounce_light\":" + std::to_string(engine_bounce_get(0)) + ",\"bounce_strength\":" + std::to_string(engine_bounce_get(1));
        static const char* kCl[] = { "cloud_cover", "cloud_density", "cloud_height", "cloud_speed",
                                     "cloud_r", "cloud_g", "cloud_b", "cloud_quality", "cloud_change",
                                     "cloud_shadows", "moon_phase" };
        for (int i = 0; i < 11; ++i) o += ",\"" + std::string(kCl[i]) + "\":" + std::to_string(engine_cloud_get(i));
        {
            char db[200];
            std::snprintf(db, sizeof db, ",\"day_cycle\":%d,\"day_time\":%.4f,\"day_length\":%.2f,\"day_paused\":%d,"
                          "\"weather\":%d,\"weather_intensity\":%d",
                          engine_day_cycle(), (double)engine_day_time(), (double)engine_day_length(),
                          engine_day_paused(), engine_weather(), engine_weather_intensity());
            o += db;
        }
        {
            static const char* kWx[] = { "weather_puddles", "weather_snow", "weather_speed", "weather_storms",
                                         "weather_gusts", "weather_cycle", "weather_cycle_seconds",
                                         "weather_shelter", "weather_haze", "weather_sounds" };
            for (int i = 0; i < 10; ++i) o += ",\"" + std::string(kWx[i]) + "\":" + std::to_string(engine_wx_get(i));
            o += ",\"weather_now\":" + std::to_string(engine_weather_now());
            o += ",\"weather_now_intensity\":" + std::to_string(engine_weather_now_intensity());
            o += ",\"puddles_now\":" + std::to_string(engine_puddles_now());
            o += ",\"wetness_now\":" + std::to_string((int)std::lround(engine_wetness() * 100.f));
            o += ",\"snow_now\":" + std::to_string((int)std::lround(engine_snow_cover() * 100.f));
        }
        o += ",\"r3d_backend\":" + jesc(engine_r3d_backend_name());
        o += ",\"sky_faces\":[";
        for (int f = 0; f < 6; ++f) {
            if (f) o.push_back(',');
            const char* fp = engine_scene_sky_face(f);
            o += jesc(fp ? fp : "");
        }
        o += "]}";
        return o;
    }

    if (cmd == "update_scene_settings") {
        int iv = 0; double dv = 0; std::string sv;
        if (jget_int(req, "render3d", iv)) engine_scene_set_render3d(iv);
        int cr = engine_scene_clear_r(), cg = engine_scene_clear_g(), cb = engine_scene_clear_b();
        bool chg_c = false;
        if (jget_int(req, "clear_r", iv)) { cr = iv; chg_c = true; }
        if (jget_int(req, "clear_g", iv)) { cg = iv; chg_c = true; }
        if (jget_int(req, "clear_b", iv)) { cb = iv; chg_c = true; }
        if (chg_c) engine_scene_set_clear(cr, cg, cb);
        if (jget_num(req, "fov", dv)) engine_scene_set_fov((float)dv);
        if (jget_int(req, "sky", iv)) engine_scene_set_sky(iv);
        static const char* kSkyKeys[6] = {
            "sky_right", "sky_left", "sky_up", "sky_down", "sky_front", "sky_back"
        };
        for (int f = 0; f < 6; ++f) {
            if (jget_str(req, kSkyKeys[f], sv)) engine_scene_set_sky_face(f, sv.c_str());
        }
        double gx = engine_physics_gravity_x(), gy = engine_physics_gravity_y();
        bool chg_g = false;
        if (jget_num(req, "gravity_x", dv)) { gx = dv; chg_g = true; }
        if (jget_num(req, "gravity_y", dv)) { gy = dv; chg_g = true; }
        if (chg_g) engine_physics_set_gravity((float)gx, (float)gy);
        if (jget_num(req, "physics_ppm", dv) && dv > 0.0) engine_physics_set_ppm((float)dv);
        if (jget_int(req, "wind_strength", iv)) engine_set_wind_strength(iv);
        if (jget_int(req, "wind_dir", iv)) engine_set_wind_dir(iv);
        if (jget_int(req, "season", iv)) engine_set_season(iv);
        {
            static const char* kVf[] = { "vfog_on", "vfog_haze", "vfog_ground", "vfog_height", "vfog_floor",
                                         "vfog_r", "vfog_g", "vfog_b", "vfog_light", "vfog_beams",
                                         "vfog_patchy", "vfog_reach" };
            for (int i = 0; i < 12; ++i) if (jget_int(req, kVf[i], iv)) engine_set_vfog(i, iv);
            static const char* kSh[] = { "shadow_soft", "shadow_dist", "shadow_contact", "shadow_contact_reach" };
            for (int i = 0; i < 4; ++i) if (jget_int(req, kSh[i], iv)) engine_shadow_set(i, iv);
            look_from_json(-1, req);
            static const char* kPl[] = { "players_join", "players_stacked", "players_share_keyboard" };
            for (int i = 0; i < 3; ++i) if (jget_int(req, kPl[i], iv)) engine_player_set_setting(i, iv);
            if (jget_int(req, "vertex_lighting", iv)) engine_vertex_light_set(0, iv);
            if (jget_int(req, "vertex_lighting_grid", iv)) engine_vertex_light_set(1, iv);
            if (jget_int(req, "bounce_light", iv)) engine_bounce_set(0, iv);
            if (jget_int(req, "bounce_strength", iv)) engine_bounce_set(1, iv);
            static const char* kCl[] = { "cloud_cover", "cloud_density", "cloud_height", "cloud_speed",
                                         "cloud_r", "cloud_g", "cloud_b", "cloud_quality", "cloud_change",
                                         "cloud_shadows", "moon_phase" };
            for (int i = 0; i < 11; ++i) if (jget_int(req, kCl[i], iv)) engine_cloud_set(i, iv);
            if (jget_int(req, "day_cycle", iv)) engine_set_day_cycle(iv);
            if (jget_num(req, "day_time", dv)) engine_set_day_time((float)dv);
            if (jget_num(req, "day_length", dv)) engine_set_day_length((float)dv);
            if (jget_int(req, "day_paused", iv)) engine_set_day_paused(iv);
            if (jget_int(req, "weather", iv)) engine_set_weather(iv);
            if (jget_int(req, "weather_intensity", iv)) engine_set_weather_intensity(iv);
            static const char* kWx[] = { "weather_puddles", "weather_snow", "weather_speed", "weather_storms",
                                         "weather_gusts", "weather_cycle", "weather_cycle_seconds",
                                         "weather_shelter", "weather_haze", "weather_sounds" };
            for (int i = 0; i < 10; ++i) if (jget_int(req, kWx[i], iv)) engine_wx_set(i, iv);
            if (jget_int(req, "lightning", iv) && iv) engine_weather_lightning();
        }
        return handle_request("{\"cmd\":\"get_scene_settings\"}");
    }

    if (cmd == "open_project" || cmd == "create_project" ||
        cmd == "create_scene" || cmd == "delete_scene" ||
        cmd == "export_project") {
        if (g_edit.pending)
            return "{\"ok\":false,\"error\":\"another project or scene operation is still running\"}";
        EditOp next;
        next.op = cmd;
        if (cmd == "open_project") {
            if (!jget_str(req, "path", next.args[0]) || next.args[0].empty())
                return "{\"ok\":false,\"error\":\"missing path\"}";
        } else if (cmd == "create_project") {
            if (!jget_str(req, "path", next.args[0]) || next.args[0].empty())
                return "{\"ok\":false,\"error\":\"missing path\"}";
            if (!jget_str(req, "name", next.args[1]) || next.args[1].empty())
                next.args[1] = fs::path(next.args[0]).filename().string();
            if (!jget_str(req, "template", next.args[2]) || next.args[2].empty())
                next.args[2] = "empty";
        } else if (cmd == "create_scene") {
            if (!jget_str(req, "name", next.args[0]) || next.args[0].empty())
                return "{\"ok\":false,\"error\":\"missing name\"}";
            if (!ends_with(next.args[0], ".scene")) next.args[0] += ".scene";
            int sw = 1;
            jget_int(req, "switch", sw);
            next.args[1] = sw ? "1" : "0";
        } else if (cmd == "delete_scene") { /* by project-relative path or by index */
            jget_str(req, "scene", next.args[0]);
            int idx = -1;
            if (jget_int(req, "index", idx)) next.args[1] = std::to_string(idx);
            if (next.args[0].empty() && next.args[1].empty())
                return "{\"ok\":false,\"error\":\"missing scene or index\"}";
        } else { /* export_project: preset ("desktop"|"web"|"linux"), optional dest path */
            if (!jget_str(req, "preset", next.args[0]) || next.args[0].empty())
                next.args[0] = "desktop";
            jget_str(req, "dest", next.args[1]);
        }
        next.pending = true;
        next.since = std::chrono::steady_clock::now();
        g_edit = next;
        return kDeferred;
    }

    if (cmd == "bp_attach") {
        std::string bpath, script, err;
        if (!jget_str(req, "path", bpath)) jget_str(req, "blueprint", bpath);
        if (!bp_script_rel(bpath, script, err)) return "{\"ok\":false,\"error\":" + jesc(err) + "}";
        int s = resolve_slot(req);
        if (s < 0) return "{\"ok\":false,\"error\":\"entity not found (give id or name)\"}";
        engine_undo_save_modify(s);
        engine_entity_set_script(s, script.c_str());
        return "{\"ok\":true,\"entity\":" + entity_to_json(s, false) + ",\"script\":" + jesc(script) + "}";
    }
    if (cmd.compare(0, 3, "bp_") == 0) return bp_mcp(cmd, req);

    return "{\"ok\":false,\"error\":\"unknown cmd: " + cmd + "\"}";
}

static void start() {
    if (g_started) return;
    g_started = true;
#ifdef __EMSCRIPTEN__
    return;   /* a page can't be connected to */
#endif
    const char* envp = std::getenv("EYESCIRE_MCP_PORT");
    if (envp && *envp) {
        int p = std::atoi(envp);
        if (p > 1024 && p < 65535) g_port = p;
    }
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;
#endif
    Sock s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (s == kBadSock) return;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)g_port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(s, (sockaddr*)&addr, sizeof(addr)) != 0 || ::listen(s, 8) != 0) {
        sock_close(s);
        return;
    }
    sock_nonblock(s);
    g_listen = s;
#ifdef _WIN32
    g_sockEvent = WSACreateEvent();
    if (g_sockEvent != WSA_INVALID_EVENT) WSAEventSelect(s, g_sockEvent, FD_ACCEPT | FD_READ | FD_CLOSE);
#endif
    log_push("[mcp] bridge listening on 127.0.0.1:" + std::to_string(g_port));
}

static void shutdown() {
    for (auto& c : g_clients) sock_close(c.sock);
    g_clients.clear();
    if (g_listen != kBadSock) { sock_close(g_listen); g_listen = kBadSock; }
#ifdef _WIN32
    if (g_sockEvent != WSA_INVALID_EVENT) { WSACloseEvent(g_sockEvent); g_sockEvent = WSA_INVALID_EVENT; }
#endif
    g_started = false;
}

static void tick() {
    ++g_frameCount;
    /* Re-apply virtual key holds and expire timed taps. */
    for (int vk = 0; vk < 256; ++vk) {
        if (!g_vkeyHeld[vk]) continue;
        if (g_vkeyTTL[vk] > 0) {
            --g_vkeyTTL[vk];
            if (g_vkeyTTL[vk] == 0) {
                g_vkeyHeld[vk] = false;
                g.keyDown[vk] = false;
                g.keyReleased[vk] = true;
                continue;
            }
        }
        g.keyDown[vk] = true;
    }

    g_startup_over = true;
    if (g_tampered) { engine_quit(); return; }
    if (!g_enabled) return;
    if (!g_started) start();
    if (g_listen == kBadSock) return;

    /* Complete a deferred 3D screenshot once r3d readback has filled g_capRGBA
       (or after framesLeft expires, falling back to 2D backbuffer). */
    if (g_shot.pending) {
        if (!r3d::g_prepWaiting) --g_shot.framesLeft;
        if (r3d::glb::g_armCapture == 0 || g_shot.framesLeft <= 0) {
            bool ok = save_backbuffer_png(g_shot.path, true);
            std::string json = ok
                ? ("{\"ok\":true,\"path\":" + jesc(g_shot.path) +
                   ",\"width\":" + std::to_string(g.width) +
                   ",\"height\":" + std::to_string(g.height) + "}")
                : "{\"ok\":false,\"error\":\"screenshot capture failed\"}";
            if (g_shot.waitSock != kBadSock) {
                for (auto& c : g_clients) {
                    if (c.sock != g_shot.waitSock) continue;
                    c.waiting = false;
                    std::string out = json + "\n";
                    size_t sent = 0;
                    while (sent < out.size()) {
                        int w = (int)::send(c.sock, out.data() + sent, (int)(out.size() - sent), 0);
                        if (w <= 0) break;
                        sent += (size_t)w;
                    }
                    break;
                }
            }
            g_shot = ShotOp{};
        }
    }

    /* A parked editor operation that nobody picked up (e.g. headless host, no
       editor loop) must not hang the client forever. */
    if (g_edit.pending && !g_edit.taken) {
        double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_edit.since).count();
        if (waited > kEditTimeoutSec)
            edit_complete("{\"ok\":false,\"error\":\"the editor did not process this request (is Eyescire Editor running?)\"}");
    }

    /* Nothing happened on any socket since the last look: skip every
       accept and recv (buffered lines below are still handled). */
#ifdef _WIN32
    bool polled = false;
    if (g_sockEvent != WSA_INVALID_EVENT) {
        polled = true;
        if (WaitForSingleObject(g_sockEvent, 0) == WAIT_OBJECT_0) {
            WSAResetEvent(g_sockEvent);
            polled = false;   /* look at every socket this frame */
        }
    }
    auto readable = [&](Sock) { return !polled; };
#else
    fd_set ready;
    FD_ZERO(&ready);
    bool fits = g_clients.size() + 1 < (size_t)FD_SETSIZE && (int)g_listen < FD_SETSIZE;
    for (const Client& cl : g_clients) if ((int)cl.sock >= FD_SETSIZE) fits = false;
    bool polled = false;
    if (fits) {
        FD_SET(g_listen, &ready);
        int maxFd = (int)g_listen;
        for (const Client& cl : g_clients) {
            FD_SET(cl.sock, &ready);
            if ((int)cl.sock > maxFd) maxFd = (int)cl.sock;
        }
        timeval zero{ 0, 0 };
        polled = ::select(maxFd + 1, &ready, nullptr, nullptr, &zero) >= 0;
    }
    auto readable = [&](Sock sk) { return !polled || FD_ISSET(sk, &ready); };
#endif

    /* Accept any waiting MCP clients (non-blocking). */
    for (;;) {
        if (!readable(g_listen)) break;
        Sock c = ::accept(g_listen, nullptr, nullptr);
        if (c == kBadSock) break;
        sock_nonblock(c);
#ifdef _WIN32
        if (g_sockEvent != WSA_INVALID_EVENT) WSAEventSelect(c, g_sockEvent, FD_READ | FD_CLOSE);
#endif
        g_clients.push_back(Client{ c, {} });
    }

    /* Read complete JSON lines and respond immediately on the main thread. */
    char buf[4096];
    for (size_t i = 0; i < g_clients.size(); ) {
        Client& cl = g_clients[i];
        bool dead = false;
        for (;;) {
            if (!readable(cl.sock)) break;
            int n = (int)::recv(cl.sock, buf, sizeof(buf), 0);
            if (n > 0) {
                cl.inbuf.append(buf, (size_t)n);
                if (cl.inbuf.size() > 1024 * 1024) { dead = true; break; }
            } else if (n == 0) {
                dead = true;
                break;
            } else {
                if (!sock_wouldblock()) dead = true;
                break;
            }
        }
        size_t nl = 0;
        while (!dead && !cl.waiting && (nl = cl.inbuf.find('\n')) != std::string::npos) {
            std::string line = cl.inbuf.substr(0, nl);
            cl.inbuf.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            /* Requests are JSON objects only. Anything else (e.g. an HTTP
               request line from a web page's fetch) closes the connection
               before a later body line can be run as a command. */
            size_t first = line.find_first_not_of(" \t");
            if (first == std::string::npos || line[first] != '{') {
                dead = true;
                break;
            }
            std::string resp = handle_request(line);
            if (resp == kDeferred) {
                /* Reply comes later from edit_complete(); keep later lines queued. */
                cl.waiting = true;
                g_edit.waitSock = cl.sock;
                break;
            }
            if (resp == kDeferredShot) {
                /* Reply comes next frame after r3d readback completes. */
                cl.waiting = true;
                g_shot.waitSock = cl.sock;
                break;
            }
            resp += "\n";
            size_t sent = 0;
            while (sent < resp.size()) {
                int w = (int)::send(cl.sock, resp.data() + sent, (int)(resp.size() - sent), 0);
                if (w <= 0) { if (!sock_wouldblock()) { dead = true; break; } break; }
                sent += (size_t)w;
            }
        }
        if (dead) {
            sock_close(cl.sock);
            g_clients.erase(g_clients.begin() + (ptrdiff_t)i);
        } else {
            ++i;
        }
    }
}

} /* namespace mcp */

static void mcp_tick()     { mcp::tick(); }
static void mcp_shutdown() { mcp::shutdown(); }

/* Turning the bridge on is allowed only from the main executable (the editor
   calls it from main()), only before the first engine_pump(), and never
   after engine_mcp_lockout(). Turning it off is always allowed. */
extern "C" void engine_mcp_enable(int on) {
    if (!on) {
        mcp::g_enabled = false;
        mcp::shutdown();
        return;
    }
    void* caller = __builtin_return_address(0);
    if (mcp::g_locked) {
        /* Exported game: nothing legitimate ever asks for this. Close the game. */
        engine_log("[mcp] enable blocked in an exported game - closing");
        mcp::g_enabled = false;
        mcp::shutdown();
        mcp::g_tampered = true;
        engine_quit();
        return;
    }
    /* Editor (or other unlocked host): refuse, but don't close it and lose
       unsaved work. The return-address check stops plain calls from DLLs; the
       startup window also stops a DLL that tail-calls to fake its caller. */
    if (mcp::g_startup_over) {
        engine_log("[mcp] enable refused: only allowed at startup");
        return;
    }
    if (!mcp::addr_in_main_exe(caller)) {
        engine_log("[mcp] enable refused: caller is not the main executable");
        return;
    }
    mcp::g_enabled = true;
}

/* One bp_* request from this process, so the blueprint check needs no window
   and no port. Not in exported games. */
extern "C" const char* engine_bp_request(const char* json) {
    static std::string answer;
    std::string cmd;
    if (mcp::g_locked || !json || !mcp::jget_str(json, "cmd", cmd) || cmd.compare(0, 3, "bp_") != 0) return "{}";
    answer = bp_mcp(cmd, json);
    return answer.c_str();
}

/* One-way: after this, engine_mcp_enable(1) closes the game. Players call it
   first thing, before loading any script or extension DLL. */
extern "C" void engine_mcp_lockout() {
    mcp::g_locked = true;
    mcp::g_enabled = false;
    mcp::shutdown();
}

extern "C" int engine_mcp_take_play_cmd() {
    int c = mcp::g_playCmd;
    mcp::g_playCmd = 0;
    return c;
}
extern "C" void engine_mcp_set_play_state(int playing, int paused) {
    mcp::g_playLoopSeen = true;
    mcp::g_isPlaying = playing ? 1 : 0;
    mcp::g_isPaused  = paused ? 1 : 0;
    if (mcp::g_isPlaying)  mcp::g_playStarting = 0;
    if (!mcp::g_isPlaying) mcp::g_playStopping = 0;
}
extern "C" void engine_mcp_set_build_state(int active, const char* last_error) {
    mcp::g_compileActive = active ? 1 : 0;
    mcp::g_lastBuildError = last_error ? last_error : "";
    if (!mcp::g_compileActive && !mcp::g_lastBuildError.empty()) {
        mcp::g_playStarting = 0;
    }
}

/* Editor side of the deferred project/scene operations. Call engine_mcp_edit_take()
   once per frame after engine_pump(); "" means nothing is waiting. */
extern "C" const char* engine_mcp_edit_take() {
    if (!mcp::g_edit.pending || mcp::g_edit.taken) return "";
    mcp::g_edit.taken = true;
    return mcp::g_edit.op.c_str();
}
extern "C" const char* engine_mcp_edit_arg(int i) {
    if (i < 0 || i > 2) return "";
    return mcp::g_edit.args[i].c_str();
}
extern "C" void engine_mcp_edit_done(int ok, const char* message) {
    std::string j = std::string("{\"ok\":") + (ok ? "true" : "false") +
                    ",\"message\":" + mcp::jesc(message ? message : "") + "}";
    mcp::edit_complete(j);
}

/* Publish a named runtime value from a script (see eng_watch in api.nxa).
   Names are capped at 128 bytes and values at 2048; empty names are ignored. */
extern "C" void engine_watch_set(const char* name, const char* value) {
    if (!name || !*name) return;
    std::string n(name, std::min<size_t>(std::strlen(name), 128));
    mcp::WatchEntry& e = mcp::g_watches[n];
    e.value = value ? std::string(value, std::min<size_t>(std::strlen(value), 2048)) : std::string();
    e.frame = mcp::g_frameCount;
}
