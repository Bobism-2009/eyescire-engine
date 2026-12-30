// =============================================================================
// Scripts and blueprints talking to each other while the game runs: events by
// name, and calls into another object's blueprint. Also the small movements
// blueprints use that need a part of a pixel to be remembered.
// =============================================================================

struct TalkEvent {
    std::string name;
    double value = 0.0;
    int from = -1;
};
struct TalkCall {
    std::string name;
    double v[4] = {};
    double answer = 0.0;
    bool taken = false;
};
static std::vector<TalkEvent> g_talkEvents;
static std::vector<TalkCall> g_talkCalls;
static const size_t kTalkDepth = 24;
static std::string g_talkRet;

/* The loaded library of the script an object runs, or 0. */
static int talk_script_of(int slot) {
    if (!active_slot(slot) || g.entities[slot].script.empty()) return 0;
    static std::unordered_map<std::string, int> known;
    const std::string script = g.entities[slot].script;
    auto it = known.find(script);
    if (it != known.end() && g.dlls.count(it->second)) return it->second;
    std::string rel = rel_with_ext(script, "");
    std::string dll = proj_join(proj_join(g.projRoot, "bin"), rel + kScriptBinExt);
    std::error_code ec;
    if (!fs::exists(dll, ec)) return 0;
    int h = engine_dll_load(dll.c_str());
    if (h) known[script] = h;
    return h;
}

static bool talk_run(int slot, const char* sym) {
    int h = talk_script_of(slot);
    if (!h) return false;
    /* Values belong to the object that is spoken to, whoever is speaking. */
    int self = g.selfSlot, trust = g_ext_tls_trust;
    g_bpShareStack.push_back(g_bpShareKey);
    g_bpShareKey = 0;
    g.selfSlot = slot;
    bool ran = engine_dll_call(h, sym) != 0;
    g.selfSlot = self;
    g_ext_tls_trust = trust;
    engine_bp_share_pop();
    return ran;
}

static bool talk_too_deep(size_t depth, const char* what) {
    if (depth < kTalkDepth) return false;
    static double last = 0.0;
    double now = engine_now_ms();
    if (now - last > 2000.0) {
        last = now;
        std::string msg = std::string("[event] ") + what + " keeps setting itself off, so it was stopped";
        engine_log(msg.c_str());
    }
    return true;
}

extern "C" int engine_talk_send(int slot, const char* name, double value) {
    if (!name || !*name || !active_slot(slot)) return 0;
    if (talk_too_deep(g_talkEvents.size(), name)) return 0;
    g_talkEvents.push_back({ name, value, g.selfSlot });
    bool ran = talk_run(slot, "script_event");
    g_talkEvents.pop_back();
    return ran ? 1 : 0;
}

extern "C" int engine_talk_send_all(const char* name, double value) {
    std::vector<std::pair<int, int>> who;   /* slot and id: an event can remove objects */
    for (int s = 0; s < (int)g.entities.size(); ++s)
        if (active_slot(s) && !g.entities[s].script.empty()) who.push_back({ s, g.entities[s].id });
    int n = 0;
    for (auto& w : who)
        if (active_slot(w.first) && g.entities[w.first].id == w.second) n += engine_talk_send(w.first, name, value);
    return n;
}

extern "C" int engine_talk_event_is(const char* name) {
    return !g_talkEvents.empty() && name && eq_i(g_talkEvents.back().name, name) ? 1 : 0;
}
extern "C" const char* engine_talk_event_name() {
    g_talkRet = g_talkEvents.empty() ? "" : g_talkEvents.back().name;
    return g_talkRet.c_str();
}
extern "C" double engine_talk_event_value() { return g_talkEvents.empty() ? 0.0 : g_talkEvents.back().value; }
extern "C" int engine_talk_event_from() { return g_talkEvents.empty() ? -1 : g_talkEvents.back().from; }

extern "C" double engine_talk_call(int slot, const char* name, double a, double b, double c, double d) {
    if (!name || !*name || !active_slot(slot)) return 0.0;
    if (talk_too_deep(g_talkCalls.size(), name)) return 0.0;
    TalkCall call;
    call.name = name;
    call.v[0] = a; call.v[1] = b; call.v[2] = c; call.v[3] = d;
    g_talkCalls.push_back(call);
    talk_run(slot, "script_call");
    call = g_talkCalls.back();
    g_talkCalls.pop_back();
    if (!call.taken) {
        static std::unordered_map<std::string, double> said;
        double now = engine_now_ms();
        std::string who = g.entities[slot].name;
        double& last = said[who + "|" + name];
        if (last == 0.0 || now - last > 5000.0) {
            last = now;
            std::string msg = "[blueprint] " + (who.empty() ? std::string("that object") : who) + " has no function called " + name;
            engine_log(msg.c_str());
        }
    }
    return call.answer;
}
extern "C" int engine_talk_call_is(const char* name) {
    return !g_talkCalls.empty() && !g_talkCalls.back().taken && name && eq_i(g_talkCalls.back().name, name) ? 1 : 0;
}
extern "C" double engine_talk_call_value(int i) {
    return !g_talkCalls.empty() && i >= 0 && i < 4 ? g_talkCalls.back().v[i] : 0.0;
}
extern "C" void engine_talk_call_answer(double v) {
    if (g_talkCalls.empty()) return;
    g_talkCalls.back().answer = v;
    g_talkCalls.back().taken = true;
}

/* Where an object is with the part of a pixel its x, y and z leave out, so
   something slower than a pixel a frame still gets there. 3D physics scenes
   keep that part themselves. */
struct MoveRest { int x, y, z; double fx, fy, fz; };
static std::unordered_map<int, MoveRest> g_moveRest;

static void move_read(int s, double at[3]) {
    const Entity& e = g.entities[s];
    at[0] = e.x; at[1] = e.y; at[2] = e.z;
    if (jolt_active()) {
        if (!e.poseOn) for (int i = 0; i < 3; ++i) at[i] = engine_entity_exact(s, i);
        return;
    }
    auto it = g_moveRest.find(e.id);
    if (it == g_moveRest.end()) return;
    const MoveRest& r = it->second;
    if (r.x == e.x && r.y == e.y && r.z == e.z) { at[0] += r.fx; at[1] += r.fy; at[2] += r.fz; }
}

static void move_write(int s, const double at[3]) {
    engine_entity_set_exact(s, (float)at[0], (float)at[1], (float)at[2]);
    if (jolt_active() || !active_slot(s)) return;
    const Entity& e = g.entities[s];
    if (g_moveRest.size() > 20000) g_moveRest.clear();
    g_moveRest[e.id] = { e.x, e.y, e.z, at[0] - e.x, at[1] - e.y, at[2] - e.z };
}

extern "C" void engine_move_by(int s, double x, double y, double z) {
    if (!active_slot(s) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
    if (x == 0.0 && y == 0.0 && z == 0.0) return;
    double at[3];
    move_read(s, at);
    at[0] += x; at[1] += y; at[2] += z;
    move_write(s, at);
}

/* One step of a straight walk to a spot. 1 once it is there. A flat scene has
   no depth to cross. */
extern "C" int engine_move_toward(int s, double x, double y, double z, double step) {
    if (!active_slot(s) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return 0;
    double at[3];
    move_read(s, at);
    if (!g.render3d) z = at[2];
    const double dx = x - at[0], dy = y - at[1], dz = z - at[2];
    const double far_ = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (far_ < 0.001) return 1;
    if (step <= 0.0) return 0;
    if (far_ <= step) {
        const double there[3] = { x, y, z };
        move_write(s, there);
        return 1;
    }
    at[0] += dx / far_ * step;
    at[1] += dy / far_ * step;
    at[2] += dz / far_ * step;
    move_write(s, at);
    return 0;
}

/* Fills the Inspector's list with the values a blueprint ticks for it. False
   when the script is not made from a blueprint. */
static bool blueprint_shown_values(const std::string& script_file) {
    static std::unordered_map<std::string, std::pair<double, bool>> seen;
    std::string ebp = rel_with_ext(script_file, ".ebp");
    auto& have = seen[ebp];
    double now = engine_now_ms();
    if (have.first == 0.0 || now - have.first > 1000.0) {
        std::error_code ec;
        have = { now, fs::exists(ebp, ec) };
    }
    if (!have.second) return false;
    const std::vector<BpVar>* vars = nullptr;
    if (open_is(ebp)) vars = &g_bp.vars;
    else if (const BpDoc* d = peek_doc(ebp)) vars = &d->vars;
    if (!vars) return false;
    g_pubDecls.clear();
    for (const BpVar& v : *vars) {
        if (!v.shown || g_pubDecls.size() >= 16) continue;
        PubDecl p;
        p.name = v.name;
        p.type = v.type == BP_BOOL ? 1 : v.type == BP_STRING ? 2 : 0;
        p.f = v.num;
        p.b = v.num != 0.f ? 1 : 0;
        p.s = v.text;
        g_pubDecls.push_back(p);
    }
    return true;
}
