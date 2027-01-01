// =============================================================================
// Trigger zones: invisible boxes that notice what comes in and goes out while
// playing, in 2D and 3D.
//
// A Trigger Zone (kind "trigger_zone") watches for objects whose name starts
// with one of zoneWho (commas between them). Empty: anything that moves, which
// is what has a moving physics body, walks (Navigation, or Walk And Jump), or
// is named Player.
//
// When the first one comes in it sends the event zoneIn to the object named
// zoneTo, and zoneOut when the last one is gone. Scripts and blueprints can
// also ask: zone_entered / zone_left give one object a frame, so nothing is
// missed when several come at once. zoneOnce makes it work a single time. A
// hidden zone is switched off.
//
// Scene fields 288..292. Runtime state lives in g_zoneRun by entity id.
// =============================================================================

namespace {

struct ZoneRun {
    std::vector<int> inside;                       /* entity ids */
    std::vector<std::pair<int, int>> waiting;      /* 1 came in, 2 went out; id */
    int nowKind = 0, nowId = 0;                    /* what this frame's scripts see */
    bool used = false;
};
std::unordered_map<int, ZoneRun> g_zoneRun;

struct ZoneBox { r3d::V3 c, ax[3]; float half[3]; float reach; };

ZoneBox zone_box(const Entity& e) {
    ZoneBox b;
    const bool flat = !g.render3d;
    const float w = (float)std::max(1, e.w), h = (float)std::max(1, e.h), d = flat ? 1.f : (float)std::max(1, r3d::depth_of(e));
    b.c = r3d::v3(e.x + w * 0.5f, -(e.y + h * 0.5f), flat ? 0.f : -(e.z + d * 0.5f));
    float m[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
    if (e.kind != "sphere") orient_matrix(m, flat ? 0 : e.rotX, flat ? 0 : e.rotY, e.rotDeg);
    for (int i = 0; i < 3; ++i) b.ax[i] = r3d::v3(m[i * 4], m[i * 4 + 1], m[i * 4 + 2]);
    b.half[0] = w * 0.5f; b.half[1] = h * 0.5f; b.half[2] = d * 0.5f;
    if (e.kind == "sphere") b.half[0] = b.half[1] = b.half[2] = std::min(w, h) * 0.5f;
    b.reach = std::sqrt(b.half[0] * b.half[0] + b.half[1] * b.half[1] + b.half[2] * b.half[2]);
    return b;
}

float zone_dot(r3d::V3 a, r3d::V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

/* Two turned boxes touch unless some direction has a gap between them. */
bool zone_touch(const ZoneBox& a, const ZoneBox& b) {
    const r3d::V3 t = r3d::v3(b.c.x - a.c.x, b.c.y - a.c.y, b.c.z - a.c.z);
    const float far_ = a.reach + b.reach;
    if (zone_dot(t, t) > far_ * far_) return false;
    auto gap = [&](r3d::V3 n) {
        const float len = zone_dot(n, n);
        if (len < 1e-6f) return false;
        float r = 0.f;
        for (int i = 0; i < 3; ++i) r += a.half[i] * std::fabs(zone_dot(a.ax[i], n)) + b.half[i] * std::fabs(zone_dot(b.ax[i], n));
        return std::fabs(zone_dot(t, n)) >= r;
    };
    for (int i = 0; i < 3; ++i) if (gap(a.ax[i]) || gap(b.ax[i])) return false;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            const r3d::V3 p = a.ax[i], q = b.ax[j];
            if (gap(r3d::v3(p.y * q.z - p.z * q.y, p.z * q.x - p.x * q.z, p.x * q.y - p.y * q.x))) return false;
        }
    return true;
}

/* Does name start with one of these (commas between them)? */
bool zone_named(const std::string& names, const std::string& name) {
    size_t at = 0;
    while (at <= names.size()) {
        size_t c = names.find(',', at);
        if (c == std::string::npos) c = names.size();
        const std::string want = trim_copy(names.substr(at, c - at));
        if (!want.empty() && name.size() >= want.size() && eq_i(name.substr(0, want.size()), want)) return true;
        at = c + 1;
    }
    return false;
}

bool zone_moves(const Entity& e) {
    return (e.hasBody && e.bodyType != 0) || e.navAgent || g_fps.count(e.id) || zone_named("Player", e.name);
}

void zone_send(const Entity& zone, const std::string& event, int who) {
    if (zone.zoneTo.empty() || event.empty()) return;
    std::vector<int> to;
    for (int s = 0; s < (int)g.entities.size(); ++s)
        if (g.entities[s].active && eq_i(g.entities[s].name, zone.zoneTo)) to.push_back(g.entities[s].id);
    if (to.empty()) {
        static std::unordered_map<int, double> said;
        double& last = said[zone.id];
        if (last == 0.0 || engine_now_ms() - last > 5000.0) {
            last = engine_now_ms();
            engine_log(("[zone] " + zone.name + " found no object named " + zone.zoneTo).c_str());
        }
        return;
    }
    const std::string name = event;   /* the zone may go away meanwhile */
    const int self = g.selfSlot;
    for (int id : to) {
        g.selfSlot = engine_entity_find_by_id(who);
        engine_talk_send(engine_entity_find_by_id(id), name.c_str(), 1.0);
    }
    g.selfSlot = self;
}

bool zone_used(int id) { auto it = g_zoneRun.find(id); return it != g_zoneRun.end() && it->second.used; }
void zone_restore_used(int id) { g_zoneRun[id].used = true; }

}  // namespace

static void zone_begin_hook() { g_zoneRun.clear(); }

static void zone_step_hook() {
    std::vector<int> zones;
    for (int s = 0; s < (int)g.entities.size(); ++s)
        if (g.entities[s].active && g.entities[s].kind == "trigger_zone") zones.push_back(g.entities[s].id);
    if (zones.empty()) return;
    struct Mover { int id; ZoneBox box; bool moves; std::string name; };
    std::vector<Mover> movers;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || e.kind == "trigger_zone" || e.kind == "look_zone" || e.kind == "nav_area" || e.kind == "waypoint" || e.kind == "fog_volume"
            || e.kind == "light_probe_volume" || e.kind == "terrain" || engine_entity_is_ui(s)) continue;
        movers.push_back({ e.id, zone_box(e), zone_moves(e), e.name });
    }
    for (int id : zones) {
        const int s = engine_entity_find_by_id(id);
        if (s < 0) continue;
        const Entity zone = g.entities[s];   /* a copy: events can change the scene */
        ZoneRun run = g_zoneRun[id];
        std::vector<int> now;
        if (entity_shown(s) && !(zone.zoneOnce && run.used && run.inside.empty())) {
            const ZoneBox box = zone_box(zone);
            const bool any = trim_copy(zone.zoneWho).empty();
            for (const Mover& m : movers)
                if ((any ? m.moves : zone_named(zone.zoneWho, m.name)) && zone_touch(box, m.box)) now.push_back(m.id);
        }
        const bool was = !run.inside.empty();
        int first = 0, last = 0;
        for (int o : now)
            if (std::find(run.inside.begin(), run.inside.end(), o) == run.inside.end()) {
                if (zone.zoneOnce && run.used) continue;
                run.waiting.push_back({ 1, o });
                run.used = true;
                if (!first) first = o;
            }
        for (int o : run.inside)
            if (std::find(now.begin(), now.end(), o) == now.end()) {
                last = o;
                if (!zone.zoneOnce) run.waiting.push_back({ 2, o });
            }
        run.inside = now;
        if (run.waiting.size() > 512) run.waiting.erase(run.waiting.begin(), run.waiting.end() - 512);
        run.nowKind = run.nowId = 0;
        while (!run.waiting.empty() && !run.nowKind) {
            const std::pair<int, int> ev = run.waiting.front();
            run.waiting.erase(run.waiting.begin());
            if (engine_entity_find_by_id(ev.second) < 0) continue;   /* it is gone from the game */
            run.nowKind = ev.first;
            run.nowId = ev.second;
        }
        g_zoneRun[id] = run;
        if (!was && first) zone_send(zone, zone.zoneIn, first);
        else if (was && now.empty() && !zone.zoneOnce) zone_send(zone, zone.zoneOut, last);
    }
}

static const ZoneRun* zone_run(int s) {
    if (!active_slot(s)) return nullptr;
    auto it = g_zoneRun.find(g.entities[s].id);
    return it == g_zoneRun.end() ? nullptr : &it->second;
}
/* The object that came in (which 1) or went out (2) since the last frame, or -1. */
extern "C" int engine_zone_event(int s, int which) {
    const ZoneRun* r = zone_run(s);
    return r && r->nowKind == which ? engine_entity_find_by_id(r->nowId) : -1;
}
extern "C" int engine_zone_count(int s) { const ZoneRun* r = zone_run(s); return r ? (int)r->inside.size() : 0; }
extern "C" int engine_zone_object(int s, int i) {
    const ZoneRun* r = zone_run(s);
    return r && i >= 0 && i < (int)r->inside.size() ? engine_entity_find_by_id(r->inside[i]) : -1;
}
extern "C" int engine_zone_has(int s, int who) {
    const ZoneRun* r = zone_run(s);
    return r && active_slot(who) && std::find(r->inside.begin(), r->inside.end(), g.entities[who].id) != r->inside.end() ? 1 : 0;
}

/* which: 0 who, 1 who hears the events, 2 event on coming in, 3 event on going out */
static std::string* zone_field(int s, int which) {
    if (!active_slot(s)) return nullptr;
    Entity& e = g.entities[s];
    std::string* f[] = { &e.zoneWho, &e.zoneTo, &e.zoneIn, &e.zoneOut };
    return which >= 0 && which < 4 ? f[which] : nullptr;
}
extern "C" const char* engine_entity_zone(int s, int which) {
    const std::string* f = zone_field(s, which);
    return f ? f->c_str() : "";
}
extern "C" void engine_entity_set_zone(int s, int which, const char* v) {
    if (std::string* f = zone_field(s, which)) *f = v ? v : "";
}
extern "C" int engine_entity_zone_once(int s) { return active_slot(s) ? g.entities[s].zoneOnce : 0; }
extern "C" void engine_entity_set_zone_once(int s, int on) { if (active_slot(s)) g.entities[s].zoneOnce = on != 0; }
