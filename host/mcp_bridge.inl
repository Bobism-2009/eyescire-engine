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
static bool g_started = false;
static int  g_port = 47621;

static uint64_t g_frameCount = 0;
static int  g_playCmd = 0;     /* 1=start, 2=stop, 3=pause, 4=resume, 5=step */
static int  g_isPlaying = 0;
static int  g_isPaused  = 0;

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

static std::string entity_to_json(int s) {
    const Entity& e = g.entities[s];
    char buf[512];
    std::string o = "{";
    std::snprintf(buf, sizeof(buf),
        "\"slot\":%d,\"id\":%d,\"parent\":%d,\"x\":%d,\"y\":%d,\"z\":%d,"
        "\"w\":%d,\"h\":%d,\"depth\":%d,\"r\":%d,\"g\":%d,\"b\":%d,\"a\":%d,"
        "\"rot\":%d,\"rot_x\":%d,\"rot_y\":%d,\"selected\":%s,\"shown\":%s,"
        "\"is_camera\":%s,\"has_body\":%s,\"body_type\":%d",
        s, e.id, e.parentSlot, e.x, e.y, e.z, e.w, e.h, e.depth,
        e.r, e.g, e.b, e.a, e.rotDeg, e.rotX, e.rotY,
        e.selected ? "true" : "false",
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
    o += "}";
    return o;
}

static bool save_backbuffer_png(const std::string& path) {
#ifdef _WIN32
    if (!g.backDC || g.width < 1 || g.height < 1) return false;
    Gdiplus::Bitmap bmp(g.width, g.height, PixelFormat32bppARGB);
    if (bmp.GetLastStatus() != Gdiplus::Ok) return false;
    Gdiplus::Graphics gfx(&bmp);
    HDC dstDC = gfx.GetHDC();
    BitBlt(dstDC, 0, 0, g.width, g.height, g.backDC, 0, 0, SRCCOPY);
    gfx.ReleaseHDC(dstDC);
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
    if (!eyescire_linux::g_lx.backSurf) return false;
    cairo_surface_flush(eyescire_linux::g_lx.backSurf);
    return cairo_surface_write_to_png(eyescire_linux::g_lx.backSurf, path.c_str()) == CAIRO_STATUS_SUCCESS;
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
            o += entity_to_json(s);
        }
        o += "]}";
        return o;
    }

    if (cmd == "get_entity") {
        int s = resolve_slot(req);
        if (s < 0) return "{\"ok\":false,\"error\":\"entity not found\"}";
        return "{\"ok\":true,\"entity\":" + entity_to_json(s) + "}";
    }

    if (cmd == "create_entity") {
        std::string kind = "rect", name = "Entity";
        jget_str(req, "kind", kind);
        jget_str(req, "name", name);
        int x = 0, y = 0, z = 0, w = 64, h = 64, depth = 0;
        int r = 120, g_ = 180, b = 240, a = 255;
        jget_int(req, "x", x); jget_int(req, "y", y); jget_int(req, "z", z);
        jget_int(req, "w", w); jget_int(req, "h", h); jget_int(req, "depth", depth);
        jget_int(req, "r", r); jget_int(req, "g", g_); jget_int(req, "b", b);
        jget_int(req, "a", a);
        int s = engine_entity_create(kind.c_str(), name.c_str(), x, y, w, h, r, g_, b);
        if (s < 0) return "{\"ok\":false,\"error\":\"entity table full\"}";
        if (z != 0) engine_entity_set_z(s, z);
        if (depth > 0) engine_entity_set_depth(s, depth);
        if (a != 255) g.entities[s].a = std::clamp(a, 0, 255);
        std::string txt, scr, spr, mdl;
        if (jget_str(req, "text", txt))   engine_entity_set_text(s, txt.c_str());
        if (jget_str(req, "script", scr)) engine_entity_set_script(s, scr.c_str());
        if (jget_str(req, "sprite", spr)) engine_entity_set_sprite(s, spr.c_str());
        if (jget_str(req, "model", mdl))  g.entities[s].model = mdl;
        int hb = 0, bt = 0;
        if (jget_int(req, "has_body", hb))  engine_entity_set_body(s, hb);
        if (jget_int(req, "body_type", bt)) engine_entity_set_body_type(s, bt);
        return "{\"ok\":true,\"entity\":" + entity_to_json(s) + "}";
    }

    if (cmd == "update_entity") {
        int s = resolve_slot(req);
        if (s < 0) return "{\"ok\":false,\"error\":\"entity not found\"}";
        int iv = 0; double dv = 0; std::string sv;
        if (jget_str(req, "new_name", sv)) g.entities[s].name = sv;
        if (jget_str(req, "kind", sv))     g.entities[s].kind = sv;
        if (jget_int(req, "x", iv))        engine_entity_set_x(s, iv);
        if (jget_int(req, "y", iv))        engine_entity_set_y(s, iv);
        if (jget_int(req, "z", iv))        engine_entity_set_z(s, iv);
        if (jget_int(req, "w", iv))        g.entities[s].w = std::max(1, iv);
        if (jget_int(req, "h", iv))        g.entities[s].h = std::max(1, iv);
        if (jget_int(req, "depth", iv))    engine_entity_set_depth(s, iv);
        if (jget_int(req, "r", iv))        g.entities[s].r = std::clamp(iv, 0, 255);
        if (jget_int(req, "g", iv))        g.entities[s].g = std::clamp(iv, 0, 255);
        if (jget_int(req, "b", iv))        g.entities[s].b = std::clamp(iv, 0, 255);
        if (jget_int(req, "a", iv))        g.entities[s].a = std::clamp(iv, 0, 255);
        if (jget_int(req, "rot", iv))      engine_entity_set_rot(s, iv);
        if (jget_int(req, "rot_x", iv))    engine_entity_set_rot_x(s, iv);
        if (jget_int(req, "rot_y", iv))    engine_entity_set_rot_y(s, iv);
        if (jget_str(req, "text", sv))     engine_entity_set_text(s, sv.c_str());
        if (jget_str(req, "script", sv))   engine_entity_set_script(s, sv.c_str());
        if (jget_str(req, "sprite", sv))   engine_entity_set_sprite(s, sv.c_str());
        if (jget_str(req, "model", sv))    g.entities[s].model = sv;
        if (jget_int(req, "has_body", iv)) engine_entity_set_body(s, iv);
        if (jget_int(req, "body_type", iv))engine_entity_set_body_type(s, iv);
        if (jget_num(req, "density", dv))  engine_entity_set_density(s, (float)dv);
        if (jget_num(req, "friction", dv)) engine_entity_set_friction(s, (float)dv);
        if (jget_num(req, "restitution", dv)) engine_entity_set_restitution(s, (float)dv);
        if (jget_int(req, "is_camera", iv))engine_entity_set_camera(s, iv);
        if (jget_int(req, "parent", iv))   engine_entity_set_parent(s, iv);
        if (jget_int(req, "selected", iv)) engine_entity_set_selected(s, iv);
        return "{\"ok\":true,\"entity\":" + entity_to_json(s) + "}";
    }

    if (cmd == "delete_entity") {
        int s = resolve_slot(req);
        if (s < 0) return "{\"ok\":false,\"error\":\"entity not found\"}";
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
        if      (action == "start")  g_playCmd = 1;
        else if (action == "stop")   g_playCmd = 2;
        else if (action == "pause")  g_playCmd = 3;
        else if (action == "resume") g_playCmd = 4;
        else if (action == "step")   g_playCmd = 5;
        return std::string("{\"ok\":true,\"action\":") + jesc(action) +
               ",\"playing\":" + (g_isPlaying ? "true" : "false") +
               ",\"paused\":"  + (g_isPaused  ? "true" : "false") +
               ",\"frame\":"   + std::to_string((unsigned long long)g_frameCount) + "}";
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
        bool ok = save_backbuffer_png(path);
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

    if (cmd == "open_project" || cmd == "create_project" ||
        cmd == "create_scene" || cmd == "delete_scene") {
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
            int sw = 1;
            jget_int(req, "switch", sw);
            next.args[1] = sw ? "1" : "0";
        } else { /* delete_scene: by project-relative path or by index */
            jget_str(req, "scene", next.args[0]);
            int idx = -1;
            if (jget_int(req, "index", idx)) next.args[1] = std::to_string(idx);
            if (next.args[0].empty() && next.args[1].empty())
                return "{\"ok\":false,\"error\":\"missing scene or index\"}";
        }
        next.pending = true;
        next.since = std::chrono::steady_clock::now();
        g_edit = next;
        return kDeferred;
    }

    return "{\"ok\":false,\"error\":\"unknown cmd: " + cmd + "\"}";
}

static void start() {
    if (g_started) return;
    g_started = true;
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
    log_push("[mcp] bridge listening on 127.0.0.1:" + std::to_string(g_port));
}

static void shutdown() {
    for (auto& c : g_clients) sock_close(c.sock);
    g_clients.clear();
    if (g_listen != kBadSock) { sock_close(g_listen); g_listen = kBadSock; }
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

    if (!g_started) start();
    if (g_listen == kBadSock) return;

    /* A parked editor operation that nobody picked up (e.g. headless host, no
       editor loop) must not hang the client forever. */
    if (g_edit.pending && !g_edit.taken) {
        double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_edit.since).count();
        if (waited > kEditTimeoutSec)
            edit_complete("{\"ok\":false,\"error\":\"the editor did not process this request (is Eyescire Editor running?)\"}");
    }

    /* Accept any waiting MCP clients (non-blocking). */
    for (;;) {
        Sock c = ::accept(g_listen, nullptr, nullptr);
        if (c == kBadSock) break;
        sock_nonblock(c);
        g_clients.push_back(Client{ c, {} });
    }

    /* Read complete JSON lines and respond immediately on the main thread. */
    char buf[4096];
    for (size_t i = 0; i < g_clients.size(); ) {
        Client& cl = g_clients[i];
        bool dead = false;
        for (;;) {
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
            std::string resp = handle_request(line);
            if (resp == kDeferred) {
                /* Reply comes later from edit_complete(); keep later lines queued. */
                cl.waiting = true;
                g_edit.waitSock = cl.sock;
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

extern "C" int engine_mcp_take_play_cmd() {
    int c = mcp::g_playCmd;
    mcp::g_playCmd = 0;
    return c;
}
extern "C" void engine_mcp_set_play_state(int playing, int paused) {
    mcp::g_isPlaying = playing ? 1 : 0;
    mcp::g_isPaused  = paused ? 1 : 0;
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
