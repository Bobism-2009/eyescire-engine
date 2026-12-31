/* Playing animations on models. Included by render3d.inl inside namespace
   r3d, after model_load; anim3d_api.inl has the functions the editor and
   scripts call.

   AnimSet: what the project says about a model's clips. Kept as text in
   "<model file>.anim", so every object with that model shares it: names,
   looping, speed and trimming, clips borrowed from other files, events, and
   the state graph (states, the links between them, and the values links ask
   about).

   ARun: one object playing. The current source (a clip, or a state that
   blends clips by a value) fades in over the one before it, and a clip on
   part of the body can lie over both. */

struct AEvent { std::string clip; int ms = 0; std::string name; };
struct AClip {
    std::string file, src;           /* file "" = the model itself */
    std::string name;
    int loop = 1, speed = 100, inPlace = 0;
    int from = 0, to = 0;            /* ms; to 0 = the end */
    int full = 0;                    /* ms, the whole clip */
    const RigClip* rc = nullptr;
    std::shared_ptr<RigClip> own;    /* carried over from another skeleton */
    float start() const { return from / 1000.f; }
    float len() const { return std::max(0.01f, ((to > 0 ? std::min(to, full) : full) - from) / 1000.f); }
};
struct AParam { std::string name; int type = 0; float def = 0; };   /* 0 number, 1 switch, 2 trigger */
struct APoint { float at = 0; std::string clip; };
struct AState {
    std::string name;
    int kind = 0;                    /* 0 one clip, 1 clips blended by a value */
    std::string clip, param;
    int speed = 100;
    int x = 0, y = 0;                /* where its box is */
    std::vector<APoint> pts;
};
struct ACond { std::string param; char op = 0; float val = 0; };     /* op 0: a trigger or switch that is on */
struct ALink {
    std::string from, to;            /* from "*" = any state */
    int ms = 200;
    int atEnd = 0;
    std::string when;                /* "speed>50;jump" */
    std::vector<ACond> conds;
};
struct AnimSet {
    std::string path;                /* the .anim file */
    std::string model;
    const Rig* rig = nullptr;
    std::vector<std::string> files, broken;
    std::vector<AClip> clips;
    std::vector<AEvent> events;
    std::vector<AParam> params;
    std::vector<AState> states;
    std::vector<ALink> links;
    std::string first;               /* the state it starts in */
    unsigned rev = 1;
    std::string saved;               /* text in the file */
    std::vector<std::string> undo, redo;
    bool dirty = false;

    int clip(const std::string& n) const {
        for (size_t i = 0; i < clips.size(); ++i) if (clips[i].name == n) return (int)i;
        return -1;
    }
    int state(const std::string& n) const {
        for (size_t i = 0; i < states.size(); ++i) if (states[i].name == n) return (int)i;
        return -1;
    }
    int param(const std::string& n) const {
        for (size_t i = 0; i < params.size(); ++i) if (params[i].name == n) return (int)i;
        return -1;
    }
};

static std::unordered_map<std::string, std::unique_ptr<AnimSet>> g_animSets;

/* Names go into conditions and lists, so no separators in them. */
static std::string anim_name(const std::string& v, const char* fallback) {
    std::string o;
    for (char c : v) if (!std::strchr("|;:<>=!*\r\n\t", c)) o += c;
    while (!o.empty() && o.front() == ' ') o.erase(o.begin());
    while (!o.empty() && o.back() == ' ') o.pop_back();
    return o.empty() ? fallback : o;
}

static float anim_num(const std::string& s, float def = 0) {
    char* end = nullptr;
    float v = std::strtof(s.c_str(), &end);
    return end != s.c_str() && std::isfinite(v) ? v : def;
}

static std::string anim_num_text(float v) {
    char b[40];
    std::snprintf(b, sizeof(b), "%.3f", v);
    std::string s = b;
    while (s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
    return s == "-0" ? "0" : s;
}

static void anim_conds(ALink& l) {
    l.conds.clear();
    std::stringstream ss(l.when);
    std::string part;
    while (std::getline(ss, part, ';')) {
        ACond c;
        size_t at = part.find_first_of("<>=!");
        c.param = anim_name(part.substr(0, at), "");
        if (at != std::string::npos) { c.op = part[at]; c.val = anim_num(part.substr(at + 1)); }
        if (!c.param.empty()) l.conds.push_back(c);
    }
}

/* A clip that ends the way it starts is meant to go round. */
static bool anim_goes_round(const Rig& r, const RigClip& c) {
    RigPose a, b;
    rig_sample(r, c, 0, false, a);
    rig_sample(r, c, c.len, false, b);
    float worst = 0;
    for (const RigTrack& k : c.tracks) {
        if (k.r.empty()) continue;
        float d = std::fabs(q_dot(a[(size_t)k.node].r, b[(size_t)k.node].r));
        worst = std::max(worst, 2.f * std::acos(std::min(1.f, d)));
    }
    return worst < 0.35f;
}

static bool anim_plain_name(const std::string& n) {
    std::string s = model_lower(n);
    return s == "mixamo.com" || s == "animation" || s == "take 001" || s == "armature" || s == "default take" || s == "scene";
}

static const Model& model_load(const std::string& path);

/* Lists the clips: the model's own, then those of the other files. */
static void anim_collect_clips(AnimSet& a) {
    std::vector<AClip> old;
    old.swap(a.clips);
    a.broken.clear();
    auto add = [&](const std::string& file, const Rig& from, bool own) {
        for (const RigClip& c : from.clips) {
            AClip k;
            k.file = file;
            k.src = c.name;
            for (AClip& o : old) if (o.file == file && o.src == c.name) { k = o; break; }
            if (!k.rc) {
                if (own) k.rc = &c;
                else {
                    k.own = std::make_shared<RigClip>();
                    if (!rig_retarget(from, c, *a.rig, *k.own)) return false;
                    k.rc = k.own.get();
                }
                k.full = (int)std::lround(c.len * 1000.f);
            }
            if (k.name.empty()) {
                /* first time seen */
                std::string n = c.name;
                if (anim_plain_name(n) && (from.clips.size() == 1 || !own)) n = fs::path(own ? a.model : file).stem().string();
                k.name = anim_name(n, "Animation");
                k.loop = anim_goes_round(from, c) ? 1 : 0;
            }
            std::string base = k.name;
            for (int n = 2; a.clip(k.name) >= 0; ++n) k.name = base + " " + std::to_string(n);
            a.clips.push_back(k);
        }
        return true;
    };
    add("", *a.rig, true);
    for (const std::string& f : a.files) {
        const Model& m = model_load(model_path(f));
        if (!m.rig || m.rig->clips.empty()) { a.broken.push_back(f + ": has no animations in it"); continue; }
        if (!add(f, *m.rig, false)) a.broken.push_back(f + ": its bones have other names than this model's");
    }
}

static std::string anim_text(const AnimSet& a) {
    std::ostringstream f;
    f << "EYESCIRE_ANIM 1\n";
    for (const std::string& s : a.files) f << "FILE " << pipe_esc(s) << "\n";
    for (const AClip& c : a.clips)
        f << "CLIP " << pipe_esc(c.file) << "|" << pipe_esc(c.src) << "|" << pipe_esc(c.name) << "|" << c.loop << "|" << c.speed
          << "|" << c.inPlace << "|" << c.from << "|" << c.to << "\n";
    for (const AEvent& e : a.events) f << "EVENT " << pipe_esc(e.clip) << "|" << e.ms << "|" << pipe_esc(e.name) << "\n";
    for (const AParam& p : a.params) f << "VALUE " << pipe_esc(p.name) << "|" << p.type << "|" << anim_num_text(p.def) << "\n";
    for (const AState& s : a.states) {
        f << "STATE " << pipe_esc(s.name) << "|" << s.kind << "|" << pipe_esc(s.clip) << "|" << pipe_esc(s.param) << "|" << s.speed
          << "|" << s.x << "|" << s.y;
        for (const APoint& p : s.pts) f << "|" << anim_num_text(p.at) << "|" << pipe_esc(p.clip);
        f << "\n";
    }
    for (const ALink& l : a.links)
        f << "LINK " << pipe_esc(l.from) << "|" << pipe_esc(l.to) << "|" << l.ms << "|" << l.atEnd << "|" << pipe_esc(l.when) << "\n";
    if (!a.first.empty()) f << "START " << pipe_esc(a.first) << "\n";
    return f.str();
}

static void anim_read(AnimSet& a, const std::string& text) {
    a.files.clear(); a.events.clear(); a.params.clear(); a.states.clear(); a.links.clear(); a.first.clear();
    std::vector<AClip> had;
    had.swap(a.clips);
    std::istringstream f(text);
    std::string line;
    auto num = [](const std::vector<std::string>& p, size_t i, int lo, int hi, int def) {
        return i < p.size() ? std::clamp((int)anim_num(p[i], (float)def), lo, hi) : def;
    };
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t sp = line.find(' ');
        if (sp == std::string::npos) continue;
        std::string tag = line.substr(0, sp);
        auto p = split_pipe_escaped(line.substr(sp + 1));
        if (p.empty()) continue;
        if (tag == "FILE") a.files.push_back(p[0]);
        else if (tag == "CLIP" && p.size() >= 3) {
            AClip c;
            for (AClip& o : had) if (o.file == p[0] && o.src == p[1]) { c = o; break; }
            c.file = p[0]; c.src = p[1]; c.name = anim_name(p[2], "Animation");
            c.loop = num(p, 3, 0, 1, 1);
            c.speed = num(p, 4, -500, 500, 100);
            c.inPlace = num(p, 5, 0, 1, 0);
            c.from = num(p, 6, 0, 3600000, 0);
            c.to = num(p, 7, 0, 3600000, 0);
            a.clips.push_back(c);
        } else if (tag == "EVENT" && p.size() >= 3) a.events.push_back({ p[0], num(p, 1, 0, 3600000, 0), anim_name(p[2], "event") });
        else if (tag == "VALUE" && p.size() >= 3) a.params.push_back({ anim_name(p[0], "value"), num(p, 1, 0, 2, 0), anim_num(p[2]) });
        else if (tag == "STATE" && p.size() >= 7) {
            AState s;
            s.name = anim_name(p[0], "State");
            s.kind = num(p, 1, 0, 1, 0);
            s.clip = p[2]; s.param = p[3];
            s.speed = num(p, 4, -500, 500, 100);
            s.x = num(p, 5, -20000, 20000, 0);
            s.y = num(p, 6, -20000, 20000, 0);
            for (size_t i = 7; i + 1 < p.size(); i += 2) s.pts.push_back({ anim_num(p[i]), p[i + 1] });
            a.states.push_back(s);
        } else if (tag == "LINK" && p.size() >= 5) {
            ALink l;
            l.from = p[0]; l.to = p[1];
            l.ms = num(p, 2, 0, 10000, 200);
            l.atEnd = num(p, 3, 0, 1, 0);
            l.when = p[4];
            anim_conds(l);
            a.links.push_back(l);
        } else if (tag == "START") a.first = p[0];
    }
    /* clips the file no longer mentions, or that are gone, sort themselves out here */
    anim_collect_clips(a);
    ++a.rev;
}

/* What the project says about the model in this file; null when it has no bones. */
static AnimSet* anim_set(const std::string& file) {
    auto it = g_animSets.find(file);
    if (it != g_animSets.end()) return it->second.get();
    const Model& m = model_load(file);
    auto& slot = g_animSets[file];
    if (!m.ok || !m.rig) return nullptr;
    slot = std::make_unique<AnimSet>();
    AnimSet* a = slot.get();
    a->model = file;
    a->path = file + ".anim";
    a->rig = m.rig.get();
    auto b = content_read_bytes(a->path);
    anim_read(*a, std::string(b.begin(), b.end()));
    a->saved = anim_text(*a);
    for (const std::string& s : a->broken) log_push("[anim] " + s);
    return a;
}

static AnimSet* anim_of(const Entity& e) {
    return e.kind == "model" && !e.model.empty() ? anim_set(model_path(e.model)) : nullptr;
}

static void anim_touch(AnimSet& a) { a.dirty = true; ++a.rev; }

/* ---- playing ---- */

struct ASrc { int kind = 0; int idx = 0; double t = 0; };   /* kind 0 nothing (rest), 1 clip, 2 state; t: seconds, or 0..1 of a blend */
struct ARun {
    std::string model;
    ASrc cur, prev;
    float fade = 1, fadeLen = 0;
    RigPose frozen;
    bool useFrozen = false;
    bool graph = false;                 /* links decide */
    bool byScript = false;              /* a script took over */
    bool ended = false;                 /* a clip that does not loop is at its end */
    std::map<std::string, float> vals;
    std::map<std::string, float> trig;  /* seconds left before it is forgotten */
    std::map<std::string, float> smooth;
    std::vector<std::string> fired;     /* events of the last step */
    ASrc over;                          /* a clip on part of the body */
    std::vector<char> overOn;
    float overW = 0;
    bool overOut = false;
    bool paused = false;
    float speed = 1;
    V3 last{ 0, 0, 0 };
    bool moved = false;
    float spd = 0, up = 0;
    int ground = -1;
    RigPose pose;
    std::vector<Mat> world, skin;
    bool posed = false;
};
static std::unordered_map<int, ARun> g_animRuns;    /* by entity id */
static bool g_animPlaying = false;

static float anim_val(const AnimSet& a, const ARun& r, const std::string& n) {
    auto it = r.vals.find(n);
    if (it != r.vals.end()) return it->second;
    if (r.trig.count(n)) return 1.f;
    int p = a.param(n);
    if (p >= 0) return a.params[(size_t)p].type == 2 ? 0.f : a.params[(size_t)p].def;
    if (n == "speed") return r.spd;
    if (n == "up_speed") return r.up;
    if (n == "on_ground") return r.ground != 0 ? 1.f : 0.f;
    return 0.f;
}

/* The two clips around the value of a blending state. */
static bool anim_blend_pair(const AnimSet& a, const AState& s, float v, int& c0, int& c1, float& w) {
    std::vector<std::pair<float, int>> p;
    for (const APoint& q : s.pts) { int c = a.clip(q.clip); if (c >= 0) p.push_back({ q.at, c }); }
    if (p.empty()) return false;
    std::sort(p.begin(), p.end());
    c0 = c1 = p.front().second;
    w = 0;
    if (v >= p.back().first) { c0 = c1 = p.back().second; return true; }
    for (size_t i = 0; i + 1 < p.size(); ++i)
        if (v >= p[i].first && v < p[i + 1].first) {
            c0 = p[i].second; c1 = p[i + 1].second;
            w = (v - p[i].first) / std::max(1e-6f, p[i + 1].first - p[i].first);
        }
    return true;
}

static const AState* anim_src_state(const AnimSet& a, const ASrc& s) {
    return s.kind == 2 && s.idx >= 0 && s.idx < (int)a.states.size() ? &a.states[(size_t)s.idx] : nullptr;
}
static const AClip* anim_src_clip(const AnimSet& a, const ASrc& s) {
    int i = s.kind == 1 ? s.idx : -1;
    if (const AState* st = anim_src_state(a, s)) i = st->kind == 0 ? a.clip(st->clip) : -1;
    return i >= 0 && i < (int)a.clips.size() ? &a.clips[(size_t)i] : nullptr;
}

static void anim_src_pose(const AnimSet& a, const ARun& r, const ASrc& s, RigPose& p) {
    if (const AClip* c = anim_src_clip(a, s)) { rig_sample(*a.rig, *c->rc, c->start() + (float)s.t, c->inPlace != 0, p); return; }
    const AState* st = anim_src_state(a, s);
    int c0 = 0, c1 = 0;
    float w = 0;
    if (st && st->kind == 1) {
        auto it = r.smooth.find(st->param);
        if (anim_blend_pair(a, *st, it != r.smooth.end() ? it->second : anim_val(a, r, st->param), c0, c1, w)) {
            const AClip &A = a.clips[(size_t)c0], &B = a.clips[(size_t)c1];
            rig_sample(*a.rig, *A.rc, A.start() + (float)s.t * A.len(), A.inPlace != 0, p);
            if (w > 0.001f && c0 != c1) {
                RigPose q;
                rig_sample(*a.rig, *B.rc, B.start() + (float)s.t * B.len(), B.inPlace != 0, q);
                rig_blend(p, q, w);
            }
            return;
        }
    }
    rig_rest(*a.rig, p);
}

/* Moves a source along and reports the events it passes. Returns true at the
   end of a clip that does not loop. */
static bool anim_src_step(const AnimSet& a, ARun& r, ASrc& s, float dt, bool tell) {
    auto events = [&](const AClip& c, double t0, double t1, bool wrapped) {
        if (!tell) return;
        for (const AEvent& e : a.events) {
            if (e.clip != c.name) continue;
            double t = (e.ms - c.from) / 1000.0;
            if (t < 0 || t > c.len()) continue;
            if (wrapped ? (t > t0 || t <= t1) : (t > t0 && t <= t1)) r.fired.push_back(e.name);
        }
    };
    const AState* st = anim_src_state(a, s);
    if (const AClip* c = anim_src_clip(a, s)) {
        const float len = c->len();
        const double step = dt * (c->speed / 100.0) * (st ? st->speed / 100.0 : 1.0);
        const double was = s.t;
        s.t += step;
        if (c->loop) {
            bool round = s.t >= len || s.t < 0;
            if (round) s.t -= std::floor(s.t / len) * len;
            if (step > 0) events(*c, was <= 0 ? -1e-6 : was, s.t, round);
            return false;
        }
        const bool end = step >= 0 ? s.t >= len : s.t <= 0;
        s.t = std::clamp(s.t, 0.0, (double)len);
        if (step > 0 && was < len) events(*c, was <= 0 ? -1e-6 : was, s.t, false);
        return end;
    }
    if (!st || st->kind != 1) return false;
    float v = anim_val(a, r, st->param);
    auto it = r.smooth.find(st->param);
    if (it == r.smooth.end()) r.smooth[st->param] = v;
    else { it->second += (v - it->second) * (1.f - std::exp(-dt * 12.f)); v = it->second; }
    int c0 = 0, c1 = 0;
    float w = 0;
    if (!anim_blend_pair(a, *st, v, c0, c1, w)) return false;
    const AClip &A = a.clips[(size_t)c0], &B = a.clips[(size_t)c1];
    const double len = A.len() + (B.len() - A.len()) * w;
    const double speed = (A.speed + (B.speed - A.speed) * w) / 100.0 * st->speed / 100.0;
    const double was = s.t;
    s.t += dt * speed / len;
    const bool round = s.t >= 1 || s.t < 0;
    s.t -= std::floor(s.t);
    const AClip& m = w < 0.5f ? A : B;
    events(m, was <= 0 ? -1e-6 : was * m.len(), s.t * m.len(), round);
    return false;
}

static double anim_src_len(const AnimSet& a, const ASrc& s) {
    const AClip* c = anim_src_clip(a, s);
    return c ? c->len() : 0;
}

/* A new source fades in over what is showing now. */
static void anim_go(ARun& r, ASrc to, int ms) {
    if (ms <= 0) { r.fade = 1; r.useFrozen = false; }
    else {
        /* in the middle of a fade: from exactly what is on screen */
        r.useFrozen = r.fade < 1.f && r.posed;
        if (r.useFrozen) r.frozen = r.pose;
        else r.prev = r.cur;
        r.fade = 0;
        r.fadeLen = ms / 1000.f;
    }
    r.cur = to;
    r.ended = false;
}

static bool anim_cond(const AnimSet& a, const ARun& r, const ACond& c) {
    float v = anim_val(a, r, c.param);
    switch (c.op) {
    case '>': return v > c.val;
    case '<': return v < c.val;
    case '=': return std::fabs(v - c.val) < 0.0005f;
    case '!': return std::fabs(v - c.val) >= 0.0005f;
    default: return v > 0.5f;
    }
}

static void anim_graph_step(const AnimSet& a, ARun& r) {
    const AState* st = anim_src_state(a, r.cur);
    if (!st) {
        int s = a.state(a.first);
        if (s < 0) s = 0;
        if (a.states.empty()) return;
        anim_go(r, { 2, s, 0 }, r.cur.kind ? 200 : 0);
        return;
    }
    for (const ALink& l : a.links) {
        const bool any = l.from == "*";
        if (!any && l.from != st->name) continue;
        const int to = a.state(l.to);
        if (to < 0 || (any && to == r.cur.idx)) continue;
        if (l.atEnd) {
            const double len = anim_src_len(a, r.cur);
            if (len > 0 && !r.ended && r.cur.t < len - std::min(l.ms / 1000.0, len * 0.5)) continue;
        } else if (l.conds.empty()) continue;
        bool all = true;
        for (const ACond& c : l.conds) if (!anim_cond(a, r, c)) { all = false; break; }
        if (!all) continue;
        for (const ACond& c : l.conds) r.trig.erase(c.param);
        anim_go(r, { 2, to, 0 }, l.ms);
        return;
    }
}

static void anim_run_pose(const AnimSet& a, ARun& r) {
    RigPose p;
    anim_src_pose(a, r, r.cur, p);
    if (r.fade < 1.f) {
        const float w = r.fade * r.fade * (3.f - 2.f * r.fade);
        RigPose q;
        if (r.useFrozen && r.frozen.size() == p.size()) q = r.frozen;
        else anim_src_pose(a, r, r.prev, q);
        rig_blend(q, p, w);
        p.swap(q);
    }
    if (r.overW > 0 && r.over.kind && r.overOn.size() == p.size()) {
        RigPose q;
        anim_src_pose(a, r, r.over, q);
        rig_blend(p, q, r.overW * r.overW * (3.f - 2.f * r.overW), &r.overOn);
    }
    r.pose.swap(p);
    rig_world(*a.rig, r.pose, r.world);
    rig_palette(*a.rig, r.world, r.skin);
    r.posed = true;
}

static void anim_run_step(const AnimSet& a, ARun& r, float dt) {
    r.fired.clear();
    if (r.paused) return;
    dt *= r.speed;
    if (r.graph && !r.byScript) anim_graph_step(a, r);
    r.ended = anim_src_step(a, r, r.cur, dt, true);
    if (r.fade < 1.f) {
        if (!r.useFrozen) anim_src_step(a, r, r.prev, dt, false);
        r.fade = r.fadeLen > 0 ? std::min(1.f, r.fade + std::fabs(dt) / r.fadeLen) : 1.f;
    }
    if (r.over.kind) {
        const AClip* c = anim_src_clip(a, r.over);
        bool end = anim_src_step(a, r, r.over, dt, true);
        if (end || (c && !c->loop && r.over.t > c->len() - 0.2f)) r.overOut = true;
        r.overW = std::clamp(r.overW + (r.overOut ? -dt : dt) / 0.2f, 0.f, 1.f);
        if (r.overOut && r.overW <= 0) { r.over = {}; r.overOut = false; }
    }
    /* a script's one-off is over: the graph goes on */
    if (r.byScript && r.graph && r.ended) r.byScript = false;
    for (auto it = r.trig.begin(); it != r.trig.end();)
        if ((it->second -= dt) <= 0) it = r.trig.erase(it); else ++it;
}

/* What an object plays by itself: animPlay 1 its clip, 2 its graph. */
static void anim_run_start(const AnimSet& a, const Entity& e, ARun& r) {
    r = ARun{};
    r.model = a.model;
    r.speed = e.animRate / 100.f;
    if (e.animPlay == 2 && !a.states.empty()) { r.graph = true; anim_graph_step(a, r); }
    else if (e.animPlay == 1) {
        int c = a.clip(e.animClip);
        if (c < 0 && !a.clips.empty()) c = 0;
        if (c >= 0) r.cur = { 1, c, 0 };
    }
}

static ARun* anim_run(const Entity& e, const AnimSet& a) {
    ARun& r = g_animRuns[e.id];
    if (r.model != a.model) anim_run_start(a, e, r);
    return &r;
}

/* the animation tab looks at one object, with its own clock */
struct AnimPreview {
    int slot = -1;
    bool on = false;                    /* being drawn right now */
    ARun run;
};
static AnimPreview g_animView;

/* the model viewer's model: not in the scene, so with a slot number of its own */
constexpr int kModelViewSlot = 1000000;
static Entity g_modelView;
static bool g_plainModel = false;       /* draw models without their pictures */

/* The skin matrices to draw an object with, or null for the model as it is. */
static const std::vector<Mat>* anim_skin(const Entity& e, const Model& m) {
    if (!m.rig || m.rig->joints.empty()) return nullptr;
    const ptrdiff_t slot = &e == &g_modelView ? (ptrdiff_t)kModelViewSlot : &e - g.entities.data();
    if (g_animView.on && slot == g_animView.slot) return g_animView.run.posed ? &g_animView.run.skin : nullptr;
    AnimSet* a = anim_of(e);
    if (!a || a->rig != m.rig.get()) return nullptr;
    if (g_animPlaying) {
        auto it = g_animRuns.find(e.id);
        return it != g_animRuns.end() && it->second.posed && it->second.cur.kind ? &it->second.skin : nullptr;
    }
    /* while editing: the first moment of what it will play */
    if (e.animPlay == 0) return nullptr;
    struct Still { std::string clip; int play = 0; unsigned rev = 0; const AnimSet* a = nullptr; ARun run; };
    static std::unordered_map<int, Still> stills;
    Still& s = stills[e.id];
    if (s.a != a || s.rev != a->rev || s.clip != e.animClip || s.play != e.animPlay) {
        s.a = a; s.rev = a->rev; s.clip = e.animClip; s.play = e.animPlay;
        anim_run_start(*a, e, s.run);
        anim_run_pose(*a, s.run);
    }
    return s.run.cur.kind ? &s.run.skin : nullptr;
}

/* ---- things held by a bone ---- */

/* turn and place, no size */
static const Mat* pose_exact(const Entity& e);
static Mat anim_frame(const Entity& e) {
    if (const Mat* at = pose_exact(e)) return *at;
    Mat o;
    ::orient_matrix(o.m, e.rotX, e.rotY, e.rotDeg);
    o.m[12] = (e.x + e.w * 0.5f) * kUnit;
    o.m[13] = -(e.y + e.h * 0.5f) * kUnit;
    o.m[14] = -(e.z + depth_of(e) * 0.5f) * kUnit;
    return o;
}

static int anim_holder(const Entity& e) {
    for (int p = e.parentSlot, n = 0; p >= 0 && active_slot(p) && n < 64; p = g.entities[p].parentSlot, ++n)
        if (g.entities[p].kind == "model") return p;
    return -1;
}

static int rig_find(const Rig& r, const std::string& name) {
    for (size_t i = 0; i < r.nodes.size(); ++i) if (r.nodes[i].name == name) return (int)i;
    const std::string k = rig_bone_key(name);
    for (size_t i = 0; i < r.nodes.size(); ++i) if (r.nodes[i].bone && rig_bone_key(r.nodes[i].name) == k) return (int)i;
    return -1;
}

/* A bone's turn and place in the world. rest: how it sits while editing. */
static bool anim_bone_frame(int holder, const std::string& bone, bool playing, Mat& out, const std::vector<Mat>* pose = nullptr) {
    const Entity& h = g.entities[holder];
    AnimSet* a = anim_of(h);
    if (!a) return false;
    const int b = rig_find(*a->rig, bone);
    if (b < 0) return false;
    std::vector<Mat> w;
    const std::vector<Mat>* world = nullptr;
    ARun still;
    if (pose) world = pose;
    else if (playing) {
        auto it = g_animRuns.find(h.id);
        if (it != g_animRuns.end() && it->second.posed && it->second.cur.kind) world = &it->second.world;
    } else if (h.animPlay) {
        anim_run_start(*a, h, still);
        anim_run_pose(*a, still);
        if (still.cur.kind) world = &still.world;
    }
    if (!world) {
        RigPose p;
        rig_rest(*a->rig, p);
        rig_world(*a->rig, p, w);
        world = &w;
    }
    const Mat f = anim_frame(h);
    const float size = (float)std::max(h.w, h.h) * kUnit;
    const V3 at = m_point(f, (m_at((*world)[(size_t)b]) - a->rig->mid) * (size / a->rig->ext));
    out = m_trs({ at, q_norm(q_mul(m_quat(f), m_quat((*world)[(size_t)b]))), v3(1, 1, 1) });
    return true;
}

static std::unordered_map<int, Mat> g_animHeld;     /* entity id -> where it sits, seen from its bone */
static std::unordered_map<int, Mat> g_animHeldNow;  /* entity id -> where that is now */

static void anim_hold_step(bool first) {
    for (size_t s = 0; s < g.entities.size(); ++s) {
        Entity& e = g.entities[s];
        if (!e.active || e.animBone.empty()) continue;
        const int h = anim_holder(e);
        if (h < 0) continue;
        Mat b;
        if (!g_animHeld.count(e.id)) {
            if (!anim_bone_frame(h, e.animBone, false, b)) continue;
            g_animHeld[e.id] = m_mul(m_inv(b), anim_frame(e));
        }
        if (first || !anim_bone_frame(h, e.animBone, true, b)) continue;
        const Mat now = m_mul(b, g_animHeld[e.id]);
        g_animHeldNow[e.id] = now;
        /* scripts, lights and children go by the object's own numbers */
        const int x = (int)std::lround(now.m[12] / kUnit - e.w * 0.5f), y = (int)std::lround(-now.m[13] / kUnit - e.h * 0.5f);
        entity_propagate_delta((int)s, x - e.x, y - e.y);
        e.x = x;
        e.y = y;
        e.z = (int)std::lround(-now.m[14] / kUnit - depth_of(e) * 0.5f);
        ::orient_extract(now.m, &e.rotX, &e.rotY, &e.rotDeg);
    }
}

/* The smooth place of a held object, for drawing. */
static const Mat* anim_held(const Entity& e) {
    if (e.animBone.empty()) return nullptr;
    if (g_animView.on) {
        static Mat at;
        const int h = anim_holder(e);
        Mat still, now;
        if (h < 0 || h != g_animView.slot || !g_animView.run.posed || !anim_bone_frame(h, e.animBone, false, still)
            || !anim_bone_frame(h, e.animBone, false, now, &g_animView.run.world)) return nullptr;
        at = m_mul(now, m_mul(m_inv(still), anim_frame(e)));
        return &at;
    }
    if (!g_animPlaying) return nullptr;
    auto it = g_animHeldNow.find(e.id);
    return it != g_animHeldNow.end() ? &it->second : nullptr;
}

/* ---- the clock of a playing game ---- */

static void anim_step(float dt) {
    if (!g_animPlaying) return;
    for (size_t s = 0; s < g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || e.kind != "model" || e.model.empty()) continue;
        AnimSet* a = anim_of(e);
        if (!a) continue;
        ARun& r = *anim_run(e, *a);
        const Mat here = anim_frame(e);     /* with fractions, or the speed would flicker */
        const V3 at = v3(here.m[12] / kUnit, -here.m[13] / kUnit, -here.m[14] / kUnit);
        if (r.moved && dt > 0) {
            const V3 d = (at - r.last) * (1.f / dt);
            const float k = 1.f - std::exp(-dt * 14.f);
            r.spd += (std::sqrt(d.x * d.x + d.z * d.z) - r.spd) * k;
            r.up += (-d.y - r.up) * k;
            if (r.spd < 0.5f) r.spd = 0;
        }
        r.last = at;
        r.moved = true;
        if (r.graph) {
            r.ground = -1;
            for (const ALink& l : a->links) for (const ACond& c : l.conds)
                if (r.ground < 0 && c.param == "on_ground" && !r.vals.count("on_ground")) {
                    const RayHit keep = g_rayHit;
                    const float from[3] = { e.x + e.w * 0.5f, e.y + e.h * 0.5f, e.z + depth_of(e) * 0.5f }, down[3] = { 0, 1, 0 };
                    r.ground = ray_cast(from, down, e.h * 0.5f + 8.f, (int)s) ? 1 : 0;
                    g_rayHit = keep;
                }
        }
        if (!r.cur.kind && !r.over.kind && !r.graph) { r.posed = false; r.fired.clear(); continue; }
        anim_run_step(*a, r, dt);
        anim_run_pose(*a, r);
    }
    anim_hold_step(false);
}

static void anim_begin() {
    g_animRuns.clear();
    g_animHeld.clear();
    g_animHeldNow.clear();
    g_animPlaying = true;
    anim_hold_step(true);
}
static void anim_end() {
    g_animPlaying = false;
    g_animRuns.clear();
    g_animHeld.clear();
    g_animHeldNow.clear();
}
