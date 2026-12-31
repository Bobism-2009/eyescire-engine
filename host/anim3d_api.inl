/* What the editor and scripts call for animations on models (anim3d.inl). */

/* ---- the .anim file of an object's model, for the Animation tab ----
   what: 0 clips, 1 files, 2 events, 3 values, 4 states, 5 links, 6 bones,
   7 files that did not work, 8 conditions (i = link * 100 + n),
   9 blend points (i = state * 100 + n) */

namespace {

/* an object, or the model viewer's model */
Entity* am_ent(int s) {
    if (s == r3d::kModelViewSlot) return r3d::g_modelView.active ? &r3d::g_modelView : nullptr;
    return active_slot(s) ? &g.entities[s] : nullptr;
}
r3d::AnimSet* am_of(int s) { Entity* e = am_ent(s); return e ? r3d::anim_of(*e) : nullptr; }

std::string g_amText;

bool am_in(size_t n, int i) { return i >= 0 && i < (int)n; }

void am_when(r3d::ALink& l) {
    l.when.clear();
    for (const r3d::ACond& c : l.conds) {
        if (!l.when.empty()) l.when += ";";
        l.when += c.param;
        if (c.op) l.when += std::string(1, c.op) + r3d::anim_num_text(c.val);
    }
}

template <class T> std::string am_free(const std::vector<T>& v, const std::string& want, int except) {
    std::string n = want;
    for (int k = 2;; ++k) {
        bool taken = false;
        for (size_t i = 0; i < v.size(); ++i) if ((int)i != except && v[i].name == n) taken = true;
        if (!taken) return n;
        n = want + " " + std::to_string(k);
    }
}

}  // namespace

extern "C" int engine_am_ready(int s) { return am_of(s) ? 1 : 0; }

/* Which way a model looks, as the turn of a camera in front of it, degrees:
   feet point forward. 0 when it has none. */
extern "C" double engine_am_front(int s) {
    r3d::AnimSet* a = am_of(s);
    if (!a) return 0;
    r3d::RigPose p;
    std::vector<r3d::Mat> w;
    rig_rest(*a->rig, p);
    rig_world(*a->rig, p, w);
    r3d::V3 d = r3d::v3(0, 0, 0);
    for (size_t i = 0; i < a->rig->nodes.size(); ++i) {
        const auto& n = a->rig->nodes[i];
        if (n.bone && n.parent >= 0 && r3d::rig_bone_key(n.name).find("toe") != std::string::npos
            && r3d::rig_bone_key(a->rig->nodes[(size_t)n.parent].name).find("foot") != std::string::npos)
            d = d + r3d::m_at(w[i]) - r3d::m_at(w[(size_t)n.parent]);
    }
    d.y = 0;
    if (r3d::dot(d, d) < 1e-10f) return 0;
    d = r3d::m_dir(r3d::anim_frame(*am_ent(s)), d);
    return std::atan2(d.x, d.z) * 57.29577951308232;
}

extern "C" int engine_am_count(int s, int what) {
    r3d::AnimSet* a = am_of(s);
    if (!a) return 0;
    switch (what) {
    case 0: return (int)a->clips.size();
    case 1: return (int)a->files.size();
    case 2: return (int)a->events.size();
    case 3: return (int)a->params.size();
    case 4: return (int)a->states.size();
    case 5: return (int)a->links.size();
    case 6: return (int)a->rig->nodes.size();
    case 7: return (int)a->broken.size();
    }
    if (what >= 100 && what < 100000) {
        /* 1000 + link: its conditions; 2000 + state: its blend points */
        int i = what % 1000;
        if (what / 1000 == 1 && am_in(a->links.size(), i)) return (int)a->links[(size_t)i].conds.size();
        if (what / 1000 == 2 && am_in(a->states.size(), i)) return (int)a->states[(size_t)i].pts.size();
    }
    return 0;
}

extern "C" const char* engine_am_text(int s, int what, int i, int which) {
    r3d::AnimSet* a = am_of(s);
    std::string& t = g_amText;
    t.clear();
    if (!a || i < 0) return t.c_str();
    const size_t k = (size_t)i, sub = k % 100, top = k / 100;
    if (what == 0 && k < a->clips.size()) { const auto& c = a->clips[k]; t = which == 0 ? c.name : which == 1 ? c.src : c.file; }
    else if (what == 1 && k < a->files.size()) t = a->files[k];
    else if (what == 2 && k < a->events.size()) t = which == 0 ? a->events[k].name : a->events[k].clip;
    else if (what == 3 && k < a->params.size()) t = which == 0 ? a->params[k].name : r3d::anim_num_text(a->params[k].def);
    else if (what == 4 && which == 3) t = a->first;
    else if (what == 4 && k < a->states.size()) { const auto& c = a->states[k]; t = which == 0 ? c.name : which == 1 ? c.clip : c.param; }
    else if (what == 5 && k < a->links.size()) { const auto& c = a->links[k]; t = which == 0 ? c.from : which == 1 ? c.to : c.when; }
    else if (what == 6 && k < a->rig->nodes.size()) t = a->rig->nodes[k].name;
    else if (what == 7 && k < a->broken.size()) t = a->broken[k];
    else if (what == 8 && top < a->links.size() && sub < a->links[top].conds.size()) {
        const auto& c = a->links[top].conds[sub];
        t = which == 0 ? c.param : which == 1 ? std::string(c.op ? 1 : 0, c.op) : r3d::anim_num_text(c.val);
    } else if (what == 9 && top < a->states.size() && sub < a->states[top].pts.size()) {
        const auto& c = a->states[top].pts[sub];
        t = which == 0 ? c.clip : r3d::anim_num_text(c.at);
    }
    return t.c_str();
}

extern "C" void engine_am_set_text(int s, int what, int i, int which, const char* v) {
    r3d::AnimSet* a = am_of(s);
    if (!a || !v || i < 0) return;
    const size_t k = (size_t)i, sub = k % 100, top = k / 100;
    using r3d::anim_name;
    if (what == 0 && k < a->clips.size() && which == 0) {
        const std::string was = a->clips[k].name, now = am_free(a->clips, anim_name(v, was.c_str()), i);
        if (was == now) return;
        a->clips[k].name = now;
        for (auto& e : a->events) if (e.clip == was) e.clip = now;
        for (auto& st : a->states) {
            if (st.clip == was) st.clip = now;
            for (auto& p : st.pts) if (p.clip == was) p.clip = now;
        }
        for (Entity& e : g.entities) if (e.active && e.animClip == was && r3d::anim_of(e) == a) e.animClip = now;
    } else if (what == 2 && k < a->events.size() && which == 0) a->events[k].name = anim_name(v, "event");
    else if (what == 3 && k < a->params.size()) {
        if (which == 0) {
            const std::string was = a->params[k].name, now = am_free(a->params, anim_name(v, was.c_str()), i);
            if (was == now) return;
            a->params[k].name = now;
            for (auto& l : a->links) { for (auto& c : l.conds) if (c.param == was) c.param = now; am_when(l); }
            for (auto& st : a->states) if (st.param == was) st.param = now;
        } else a->params[k].def = r3d::anim_num(v);
    } else if (what == 4 && which == 3) a->first = v;
    else if (what == 4 && k < a->states.size()) {
        auto& st = a->states[k];
        if (which == 0) {
            const std::string was = st.name, now = am_free(a->states, anim_name(v, was.c_str()), i);
            if (was == now) return;
            st.name = now;
            for (auto& l : a->links) { if (l.from == was) l.from = now; if (l.to == was) l.to = now; }
            if (a->first == was) a->first = now;
        } else if (which == 1) st.clip = v;
        else st.param = v;
    } else if (what == 5 && k < a->links.size()) {
        auto& l = a->links[k];
        if (which == 0) l.from = v;
        else if (which == 1) l.to = v;
        else { l.when = v; r3d::anim_conds(l); }
    } else if (what == 8 && top < a->links.size() && sub < a->links[top].conds.size()) {
        auto& l = a->links[top];
        auto& c = l.conds[sub];
        if (which == 0) c.param = anim_name(v, c.param.c_str());
        else if (which == 1) c.op = v[0] && std::strchr("<>=!", v[0]) ? v[0] : 0;
        else c.val = r3d::anim_num(v);
        am_when(l);
    } else if (what == 9 && top < a->states.size() && sub < a->states[top].pts.size()) {
        if (which == 0) a->states[top].pts[sub].clip = v;
        else a->states[top].pts[sub].at = r3d::anim_num(v);
    } else return;
    r3d::anim_touch(*a);
}

/* clips: 0 full length ms, 1 loop, 2 speed %, 3 in place, 4 from ms, 5 to ms (0 end), 6 length as trimmed
   events: 0 ms   values: 0 type   states: 0 kind, 1 speed %, 2 x, 3 y   links: 0 fade ms, 1 at the end
   bones: 0 parent, 1 is a bone */
extern "C" int engine_am_num(int s, int what, int i, int which) {
    r3d::AnimSet* a = am_of(s);
    if (!a || i < 0) return 0;
    const size_t k = (size_t)i;
    if (what == 0 && k < a->clips.size()) {
        const auto& c = a->clips[k];
        const int v[7] = { c.full, c.loop, c.speed, c.inPlace, c.from, c.to, (int)std::lround(c.len() * 1000.f) };
        return which >= 0 && which < 7 ? v[which] : 0;
    }
    if (what == 2 && k < a->events.size()) return a->events[k].ms;
    if (what == 3 && k < a->params.size()) return a->params[k].type;
    if (what == 4 && k < a->states.size()) {
        const auto& c = a->states[k];
        return which == 0 ? c.kind : which == 1 ? c.speed : which == 2 ? c.x : c.y;
    }
    if (what == 5 && k < a->links.size()) return which == 0 ? a->links[k].ms : a->links[k].atEnd;
    if (what == 6 && k < a->rig->nodes.size()) return which == 0 ? a->rig->nodes[k].parent : a->rig->nodes[k].bone ? 1 : 0;
    return 0;
}

extern "C" void engine_am_set_num(int s, int what, int i, int which, int v) {
    r3d::AnimSet* a = am_of(s);
    if (!a || i < 0) return;
    const size_t k = (size_t)i;
    if (what == 0 && k < a->clips.size()) {
        auto& c = a->clips[k];
        if (which == 1) c.loop = v ? 1 : 0;
        else if (which == 2) c.speed = std::clamp(v, -500, 500);
        else if (which == 3) c.inPlace = v ? 1 : 0;
        else if (which == 4) c.from = std::clamp(v, 0, std::max(0, (c.to > 0 ? c.to : c.full) - 30));
        else if (which == 5) c.to = v <= 0 || v >= c.full ? 0 : std::clamp(v, c.from + 30, c.full);
        else return;
    } else if (what == 2 && k < a->events.size()) a->events[k].ms = std::clamp(v, 0, 3600000);
    else if (what == 3 && k < a->params.size()) a->params[k].type = std::clamp(v, 0, 2);
    else if (what == 4 && k < a->states.size()) {
        auto& c = a->states[k];
        if (which == 0) c.kind = v ? 1 : 0;
        else if (which == 1) c.speed = std::clamp(v, -500, 500);
        else if (which == 2) c.x = std::clamp(v, -20000, 20000);
        else c.y = std::clamp(v, -20000, 20000);
    } else if (what == 5 && k < a->links.size()) {
        if (which == 0) a->links[k].ms = std::clamp(v, 0, 10000);
        else a->links[k].atEnd = v ? 1 : 0;
    } else return;
    r3d::anim_touch(*a);
}

/* Returns the new one's index, or -1. text: a file; an event's clip; a
   value's, state's or point's name; "from|to" for a link; a condition. */
extern "C" int engine_am_add(int s, int what, int i, const char* text) {
    r3d::AnimSet* a = am_of(s);
    if (!a) return -1;
    const std::string t = text ? text : "";
    int at = -1;
    if (what == 1) {
        const std::string f = proj_relativise(t);
        if (f.empty() || std::find(a->files.begin(), a->files.end(), f) != a->files.end()) return -1;
        const size_t had = a->clips.size();
        a->files.push_back(f);
        r3d::anim_collect_clips(*a);
        if (a->clips.size() == had) {
            /* nothing usable in it: say why, and do not keep it */
            for (const std::string& b : a->broken) if (b.compare(0, f.size() + 1, f + ":") == 0) log_push("[anim] " + b);
            a->files.pop_back();
            r3d::anim_collect_clips(*a);
            return -1;
        }
        at = (int)had;
    } else if (what == 2) {
        if (a->clip(t) < 0) return -1;
        a->events.push_back({ t, std::max(0, i), "event" });
        at = (int)a->events.size() - 1;
    } else if (what == 3) {
        a->params.push_back({ am_free(a->params, r3d::anim_name(t, "value"), -1), std::clamp(i, 0, 2), 0 });
        at = (int)a->params.size() - 1;
    } else if (what == 4) {
        r3d::AState st;
        st.name = am_free(a->states, r3d::anim_name(t, "State"), -1);
        st.kind = i ? 1 : 0;
        if (!st.kind && a->clip(t) >= 0) st.clip = t;
        if (st.kind) st.param = "speed";
        a->states.push_back(st);
        if (a->first.empty()) a->first = st.name;
        at = (int)a->states.size() - 1;
    } else if (what == 5) {
        size_t bar = t.find('|');
        if (bar == std::string::npos) return -1;
        r3d::ALink l;
        l.from = t.substr(0, bar);
        l.to = t.substr(bar + 1);
        if (a->state(l.to) < 0 || (l.from != "*" && a->state(l.from) < 0) || l.from == l.to) return -1;
        a->links.push_back(l);
        at = (int)a->links.size() - 1;
    } else if (what == 8) {
        if (!am_in(a->links.size(), i) || a->links[(size_t)i].conds.size() >= 20) return -1;
        r3d::ALink one;
        one.when = t;
        r3d::anim_conds(one);
        if (one.conds.empty()) return -1;
        auto& l = a->links[(size_t)i];
        l.conds.push_back(one.conds[0]);
        am_when(l);
        at = (int)l.conds.size() - 1;
    } else if (what == 9) {
        if (!am_in(a->states.size(), i) || a->states[(size_t)i].pts.size() >= 20) return -1;
        auto& p = a->states[(size_t)i].pts;
        float v = 0;
        for (const auto& q : p) v = std::max(v, q.at + 100.f);
        p.push_back({ v, t });
        at = (int)p.size() - 1;
    }
    if (at >= 0) r3d::anim_touch(*a);
    return at;
}

extern "C" void engine_am_remove(int s, int what, int i) {
    r3d::AnimSet* a = am_of(s);
    if (!a || i < 0) return;
    const size_t k = (size_t)i, sub = k % 100, top = k / 100;
    if (what == 1 && k < a->files.size()) {
        a->files.erase(a->files.begin() + i);
        r3d::anim_collect_clips(*a);
    } else if (what == 2 && k < a->events.size()) a->events.erase(a->events.begin() + i);
    else if (what == 3 && k < a->params.size()) {
        const std::string n = a->params[k].name;
        a->params.erase(a->params.begin() + i);
        for (auto& l : a->links) {
            l.conds.erase(std::remove_if(l.conds.begin(), l.conds.end(), [&](const r3d::ACond& c) { return c.param == n; }), l.conds.end());
            am_when(l);
        }
    } else if (what == 4 && k < a->states.size()) {
        const std::string n = a->states[k].name;
        a->states.erase(a->states.begin() + i);
        a->links.erase(std::remove_if(a->links.begin(), a->links.end(), [&](const r3d::ALink& l) { return l.from == n || l.to == n; }), a->links.end());
        if (a->first == n) a->first = a->states.empty() ? "" : a->states[0].name;
    } else if (what == 5 && k < a->links.size()) a->links.erase(a->links.begin() + i);
    else if (what == 8 && top < a->links.size() && sub < a->links[top].conds.size()) {
        a->links[top].conds.erase(a->links[top].conds.begin() + (long)sub);
        am_when(a->links[top]);
    } else if (what == 9 && top < a->states.size() && sub < a->states[top].pts.size())
        a->states[top].pts.erase(a->states[top].pts.begin() + (long)sub);
    else return;
    r3d::anim_touch(*a);
}

/* Writes what changed. One call after a drag is one step to undo. */
extern "C" void engine_am_flush() {
    for (auto& kv : r3d::g_animSets) {
        r3d::AnimSet* a = kv.second.get();
        if (!a || !a->dirty) continue;
        a->dirty = false;
        const std::string t = r3d::anim_text(*a);
        if (t == a->saved) continue;
        a->undo.push_back(a->saved);
        if (a->undo.size() > 100) a->undo.erase(a->undo.begin());
        a->redo.clear();
        a->saved = t;
        if (!write_file_safe(a->path, t)) log_push("[anim] could not save " + a->path);
    }
}

extern "C" int engine_am_undo(int s, int redo) {
    r3d::AnimSet* a = am_of(s);
    if (!a) return 0;
    engine_am_flush();
    auto& from = redo ? a->redo : a->undo;
    auto& to = redo ? a->undo : a->redo;
    if (from.empty()) return 0;
    to.push_back(a->saved);
    a->saved = from.back();
    from.pop_back();
    r3d::anim_read(*a, a->saved);
    write_file_safe(a->path, a->saved);
    return 1;
}

/* ---- an object's own settings: 0 what plays by itself (0 nothing, 1 a clip,
   2 the state graph), 1 speed in % ---- */
extern "C" int engine_entity_anim3d(int s, int which) {
    if (!active_slot(s)) return 0;
    return which == 0 ? g.entities[s].animPlay : g.entities[s].animRate;
}
extern "C" void engine_entity_set_anim3d(int s, int which, int v) {
    if (!active_slot(s)) return;
    if (which == 0) g.entities[s].animPlay = std::clamp(v, 0, 2);
    else g.entities[s].animRate = std::clamp(v, -500, 500);
}
extern "C" const char* engine_entity_anim_clip(int s) { return am_ent(s) ? am_ent(s)->animClip.c_str() : ""; }
extern "C" void engine_entity_set_anim_clip(int s, const char* v) { if (active_slot(s)) g.entities[s].animClip = v ? v : ""; }
extern "C" const char* engine_entity_anim_bone(int s) { return active_slot(s) ? g.entities[s].animBone.c_str() : ""; }
extern "C" void engine_entity_set_anim_bone(int s, const char* v) { if (active_slot(s)) g.entities[s].animBone = v ? v : ""; }

/* The model above an object that has bones to hold it, or -1. */
extern "C" int engine_entity_anim_holder(int s) {
    if (!active_slot(s)) return -1;
    int h = r3d::anim_holder(g.entities[s]);
    return h >= 0 && am_of(h) ? h : -1;
}
/* Puts the middle of an object on its bone, turned like the bone. */
extern "C" int engine_entity_anim_snap(int s) {
    if (!active_slot(s) || g.entities[s].animBone.empty()) return 0;
    Entity& e = g.entities[s];
    int h = r3d::anim_holder(e);
    r3d::Mat b;
    if (h < 0 || !r3d::anim_bone_frame(h, e.animBone, false, b)) return 0;
    engine_entity_set_x(s, (int)std::lround(b.m[12] / r3d::kUnit - e.w * 0.5f));
    engine_entity_set_y(s, (int)std::lround(-b.m[13] / r3d::kUnit - e.h * 0.5f));
    e.z = (int)std::lround(-b.m[14] / r3d::kUnit - r3d::depth_of(e) * 0.5f);
    orient_extract(b.m, &e.rotX, &e.rotY, &e.rotDeg);
    return 1;
}
/* A model that has just been given an object: start on its idle clip. */
extern "C" void engine_entity_anim_default(int s) {
    r3d::AnimSet* a = am_of(s);
    if (!a || a->clips.empty()) return;
    /* the plainest idle: "Idle" rather than "Crouch_Idle" */
    int at = -1;
    for (size_t i = 0; i < a->clips.size(); ++i) {
        if (r3d::model_lower(a->clips[i].name).find("idle") == std::string::npos) continue;
        if (at < 0 || a->clips[i].name.size() < a->clips[(size_t)at].name.size()) at = (int)i;
    }
    if (at < 0) at = 0;
    am_ent(s)->animPlay = a->states.empty() ? 1 : 2;
    am_ent(s)->animClip = a->clips[(size_t)at].name;
}

/* ---- the Animation tab's own stage ---- */
extern "C" void engine_am_view(int s) {
    r3d::g_animView = {};
    r3d::g_animView.slot = am_of(s) ? s : -1;
    if (r3d::AnimSet* a = am_of(s)) r3d::g_animView.run.model = a->model;
}
extern "C" void engine_am_view_on(int on) { r3d::g_animView.on = on != 0; }
extern "C" int engine_am_view_on_now() { return r3d::g_animView.on ? 1 : 0; }

/* clip >= 0 shows that clip, -1 runs the graph, -2 the pose the file rests in */
extern "C" void engine_am_view_show(int clip, int fade_ms) {
    r3d::ARun& r = r3d::g_animView.run;
    if (clip == -1) { if (!r.graph) { r.graph = true; r.cur = {}; } return; }
    r.graph = false;
    r3d::anim_go(r, clip >= 0 ? r3d::ASrc{ 1, clip, 0 } : r3d::ASrc{}, fade_ms);
}
extern "C" void engine_am_view_step(double dt) {
    r3d::AnimSet* a = am_of(r3d::g_animView.slot);
    if (!a) return;
    r3d::ARun& r = r3d::g_animView.run;
    if (dt != 0) r3d::anim_run_step(*a, r, (float)dt);
    else r.fired.clear();
    r3d::anim_run_pose(*a, r);
}
/* Time in the whole clip, ms (from its untrimmed start). */
extern "C" int engine_am_view_time() {
    r3d::AnimSet* a = am_of(r3d::g_animView.slot);
    if (!a) return 0;
    const r3d::AClip* c = r3d::anim_src_clip(*a, r3d::g_animView.run.cur);
    return c ? c->from + (int)std::lround(r3d::g_animView.run.cur.t * 1000.0) : 0;
}
extern "C" void engine_am_view_seek(int ms) {
    r3d::AnimSet* a = am_of(r3d::g_animView.slot);
    if (!a) return;
    r3d::ARun& r = r3d::g_animView.run;
    if (const r3d::AClip* c = r3d::anim_src_clip(*a, r.cur)) r.cur.t = (ms - c->from) / 1000.0;
    r.fade = 1;
    r.ended = false;
}
extern "C" int engine_am_view_ended() { return r3d::g_animView.run.ended ? 1 : 0; }
/* the state the graph is in, and the one it is fading from (-1 none) */
extern "C" int engine_am_view_state(int which) {
    const r3d::ARun& r = r3d::g_animView.run;
    if (which == 0) return r.cur.kind == 2 ? r.cur.idx : -1;
    return r.fade < 1.f && r.prev.kind == 2 && !r.useFrozen ? r.prev.idx : -1;
}
extern "C" int engine_am_view_fade() { return (int)(r3d::g_animView.run.fade * 100.f); }
extern "C" void engine_am_view_value(const char* name, float v) { if (name) r3d::g_animView.run.vals[name] = v; }
extern "C" float engine_am_view_value_now(const char* name) {
    r3d::AnimSet* a = am_of(r3d::g_animView.slot);
    return a && name ? r3d::anim_val(*a, r3d::g_animView.run, name) : 0.f;
}
extern "C" void engine_am_view_trigger(const char* name) { if (name) r3d::g_animView.run.trig[name] = 0.3f; }
extern "C" const char* engine_am_view_fired() {
    g_amText.clear();
    for (const std::string& e : r3d::g_animView.run.fired) g_amText += (g_amText.empty() ? "" : ", ") + e;
    return g_amText.c_str();
}
/* Where a node of the shown pose is, in the 3D view's units. */
extern "C" double engine_am_view_bone(int i, int axis) {
    const int s = r3d::g_animView.slot;
    r3d::AnimSet* a = am_of(s);
    const r3d::ARun& r = r3d::g_animView.run;
    if (!a || !r.posed || i < 0 || i >= (int)r.world.size()) return 0;
    const Entity& e = *am_ent(s);
    const r3d::V3 p = r3d::m_point(r3d::anim_frame(e), (r3d::m_at(r.world[(size_t)i]) - a->rig->mid)
                                   * ((float)std::max(e.w, e.h) * r3d::kUnit / a->rig->ext));
    return axis == 0 ? p.x : axis == 1 ? p.y : p.z;
}

/* ---- keyframes of an object in a 3D scene ---- */

/* Shows the object as it is at ms, until engine_motion_edit_end. */
namespace { Entity g_motionSeen; }
extern "C" void engine_motion_edit_begin(int s, int ms) {
    engine_anim_pose_end();
    if (!active_slot(s)) return;
    r3d::pose3d_begin(s, ms);
    g_motionSeen = g.entities[s];
}
/* What was changed since begin becomes the key at ms (within 40 ms of one
   that is there). Returns which key + 1, or 0. record 0 just puts everything back. */
extern "C" int engine_motion_edit_end(int s, int ms, int record) {
    int made = 0;
    if (active_slot(s) && g.entities[s].poseOn && g.entities[s].id == g_motionSeen.id) {
        Entity& e = g.entities[s];
        const Entity& was = g_motionSeen;
        auto turn = [](int now, int then) { int d = (now - then) % 360; return d > 180 ? d - 360 : d <= -180 ? d + 360 : d; };
        const int dx = e.x - was.x, dy = e.y - was.y, dz = e.z - was.z, dw = e.w - was.w, dh = e.h - was.h,
                  dd = r3d::depth_of(e) - r3d::depth_of(was), da = e.a - was.a,
                  rx = turn(e.rotX, was.rotX), ry = turn(e.rotY, was.rotY), rz = turn(e.rotDeg, was.rotDeg);
        if (dx || dy || dz || dw || dh || dd || da || rx || ry || rz) {
            std::vector<MotionKey> keys;
            motion_parse(e.animMotion, keys);
            if (record) {
                const MotionPose p = motion_pose(e, ms / 1000.0);
                MotionKey k;
                k.ms = ms;
                k.ease = 1;
                k.dx = (int)std::lround(p.dx) + dx; k.dy = (int)std::lround(p.dy) + dy; k.dz = (int)std::lround(p.dz) + dz;
                k.dw = (int)std::lround(p.dw) + dw; k.dh = (int)std::lround(p.dh) + dh; k.dd = (int)std::lround(p.dd) + dd;
                k.rx = (int)std::lround(p.rx) + rx; k.ry = (int)std::lround(p.ry) + ry; k.drot = (int)std::lround(p.rz) + rz;
                k.da = (int)std::lround(p.da) + da;
                if (keys.empty()) keys.push_back(MotionKey{});
                size_t i = 0;
                while (i < keys.size() && std::abs(keys[i].ms - ms) > 40 && keys[i].ms < ms) ++i;
                if (i < keys.size() && std::abs(keys[i].ms - ms) <= 40) { k.ms = keys[i].ms; k.ease = keys[i].ease; keys[i] = k; }
                else keys.insert(keys.begin() + (long)i, k);
                e.animMotion = motion_text(keys);
                made = (int)i + 1;
            }
        }
    }
    /* the edit is in the key now, not in the object */
    for (Entity& e : g.entities) if (e.poseOn) { e.poseSX = e.x; e.poseSY = e.y; e.poseSZ = e.z; }
    engine_anim_pose_end();
    return made;
}
extern "C" int engine_motion_count(int s) {
    if (!active_slot(s)) return 0;
    std::vector<MotionKey> keys;
    motion_parse(g.entities[s].animMotion, keys);
    return (int)keys.size();
}
/* which: 0 time ms, 1 how it is reached (motion_ease) */
extern "C" int engine_motion_key(int s, int i, int which) {
    if (!active_slot(s)) return 0;
    std::vector<MotionKey> keys;
    motion_parse(g.entities[s].animMotion, keys);
    if (i < 0 || i >= (int)keys.size()) return 0;
    return which == 0 ? keys[(size_t)i].ms : keys[(size_t)i].ease;
}
/* what: 0 move key i to v ms, 1 set how it is reached, 2 delete, 3 add one at v ms
   as things are then, 4 copy key i to v ms. Returns where the key is now, or -1. */
extern "C" int engine_motion_change(int s, int what, int i, int v) {
    if (!active_slot(s)) return -1;
    Entity& e = g.entities[s];
    std::vector<MotionKey> keys;
    motion_parse(e.animMotion, keys);
    const bool has = i >= 0 && i < (int)keys.size();
    int at = -1;
    v = what == 1 ? std::clamp(v, 0, 5) : std::clamp(v, 0, 3600000);
    if (what == 1 && has) { keys[(size_t)i].ease = v; at = i; }
    else if (what == 2 && has) {
        keys.erase(keys.begin() + i);
        if (keys.size() == 1 && keys[0].ms == 0) keys.clear();   /* one key at the start says nothing */
    } else if ((what == 0 || what == 4) && has) {
        MotionKey k = keys[(size_t)i];
        if (what == 0) keys.erase(keys.begin() + i);
        for (const MotionKey& o : keys) if (std::abs(o.ms - v) < 20) return -1;
        k.ms = v;
        size_t p = 0;
        while (p < keys.size() && keys[p].ms < v) ++p;
        keys.insert(keys.begin() + (long)p, k);
        at = (int)p;
    } else if (what == 3) {
        for (size_t k = 0; k < keys.size(); ++k) if (std::abs(keys[k].ms - v) < 20) return (int)k;
        const MotionPose p = motion_pose(e, v / 1000.0);
        MotionKey k;
        k.ms = v; k.ease = 1;
        k.dx = (int)std::lround(p.dx); k.dy = (int)std::lround(p.dy); k.dz = (int)std::lround(p.dz);
        k.dw = (int)std::lround(p.dw); k.dh = (int)std::lround(p.dh); k.dd = (int)std::lround(p.dd);
        k.rx = (int)std::lround(p.rx); k.ry = (int)std::lround(p.ry); k.drot = (int)std::lround(p.rz); k.da = (int)std::lround(p.da);
        if (keys.empty() && v > 20) keys.push_back(MotionKey{});
        size_t q = 0;
        while (q < keys.size() && keys[q].ms < v) ++q;
        keys.insert(keys.begin() + (long)q, k);
        at = (int)q;
    } else return -1;
    e.animMotion = motion_text(keys);
    return at;
}
/* The middle of the object at ms, in the 3D view's units (its own keys only). */
extern "C" double engine_motion_path(int s, int ms, int axis) {
    if (!active_slot(s)) return 0;
    Entity e = g.entities[s];
    pose_off(e);
    e.animLoop = 0;
    const MotionPose p = motion_pose(e, ms / 1000.0);
    if (axis == 0) return (e.x + p.dx + (e.w + p.dw) * 0.5) * r3d::kUnit;
    if (axis == 1) return -(e.y + p.dy + (e.h + p.dh) * 0.5) * r3d::kUnit;
    return -(e.z + p.dz + (r3d::depth_of(e) + p.dd) * 0.5) * r3d::kUnit;
}
extern "C" int engine_entity_motion_wait(int s) { return active_slot(s) ? g.entities[s].motionWait : 0; }
extern "C" void engine_entity_set_motion_wait(int s, int v) { if (active_slot(s)) g.entities[s].motionWait = v ? 1 : 0; }

/* Where keyframes have an object this frame, with fractions: 0 x, 1 y, 2 z,
   3 rot, 4 rot y, 5 rot x. For cameras, which would shake in whole pixels. */
extern "C" double engine_entity_exact(int s, int which) {
    if (!active_slot(s)) return 0;
    const Entity& e = g.entities[s];
    auto it = e.poseOn ? r3d::g_poseNow.find(e.id) : r3d::g_poseNow.end();
    if (it == r3d::g_poseNow.end()) {
        const r3d::Mat* at = which >= 0 && which < 3 ? r3d::pose_exact(e) : nullptr;
        if (at) return which == 0 ? at->m[12] / r3d::kUnit - e.w * 0.5
                     : which == 1 ? -at->m[13] / r3d::kUnit - e.h * 0.5
                                  : -at->m[14] / r3d::kUnit - r3d::depth_of(e) * 0.5;
        if (which == 4 && e.lookFine) return e.lookYaw;
        const int v[6] = { e.x, e.y, e.z, e.rotDeg, e.rotY, e.rotX };
        return which >= 0 && which < 6 ? v[which] : 0;
    }
    const r3d::Pose3d& p = it->second;
    switch (which) {
    case 0: return p.at.m[12] / r3d::kUnit - e.w * 0.5;
    case 1: return -p.at.m[13] / r3d::kUnit - e.h * 0.5;
    case 2: return -p.at.m[14] / r3d::kUnit - r3d::depth_of(e) * 0.5;
    case 3: { const double r = std::fmod(p.rz, 360.0); return r < 0 ? r + 360.0 : r; }
    case 4: return p.ry;
    default: return p.rx;
    }
}

/* ---- scripts ---- */

/* way 1 forward, -1 backward: a door that opens and closes again. */
extern "C" void engine_motion_play(int s, int way) {
    if (!active_slot(s) || g.entities[s].animMotion.empty()) return;
    Entity& e = g.entities[s];
    const double span = engine_entity_anim_span(s) / 1000.0;
    if (way >= 0) { if (e.animTime >= span) e.animTime = 0; }
    else e.animTime = std::min(e.animTime, span);
    e.motionRate = way >= 0 ? 1.f : -1.f;
    e.motionOn = 1;
    e.animHold = 0;
}
extern "C" void engine_motion_stop(int s) {
    if (!active_slot(s)) return;
    g.entities[s].motionOn = 0;
    g.entities[s].animHold = 1;
}
extern "C" int engine_motion_playing(int s) {
    if (!active_slot(s)) return 0;
    const Entity& e = g.entities[s];
    if (e.animMotion.empty() || e.animHold) return 0;
    if (e.motionOn) return 1;
    return !e.motionWait && (e.animLoop || e.animTime < engine_entity_anim_span(s) / 1000.0) ? 1 : 0;
}

namespace {

r3d::ARun* anim_play_run(int s, r3d::AnimSet*& a) {
    a = am_of(s);
    if (!a || !r3d::g_animPlaying) return nullptr;
    return r3d::anim_run(g.entities[s], *a);
}

/* A name in any letter case. */
int anim_clip_named(const r3d::AnimSet& a, const char* name) {
    int c = a.clip(name ? name : "");
    if (c >= 0 || !name) return c;
    const std::string low = r3d::model_lower(name);
    for (size_t i = 0; i < a.clips.size(); ++i) if (r3d::model_lower(a.clips[i].name) == low) return (int)i;
    static std::set<std::string> said;
    if (said.insert(a.model + "|" + low).second) {
        std::string all;
        for (const auto& k : a.clips) all += (all.empty() ? "" : ", ") + k.name;
        log_push("[anim] no animation called \"" + std::string(name) + "\" on " + fs::path(a.model).filename().string()
                 + (all.empty() ? "" : ". It has: " + all));
    }
    return -1;
}

}  // namespace

/* Calling it again with the clip that is already playing changes nothing, so
   a script can call it every frame. again 1 starts it over. */
extern "C" int engine_anim_play(int s, const char* name, int fade_ms, int again) {
    r3d::AnimSet* a = nullptr;
    r3d::ARun* r = anim_play_run(s, a);
    if (!r) return 0;
    const int c = anim_clip_named(*a, name);
    if (c < 0) return 0;
    r->byScript = true;
    if (!again && r->cur.kind == 1 && r->cur.idx == c && !(r->ended && a->clips[(size_t)c].loop)) return 1;
    r3d::anim_go(*r, { 1, c, 0 }, r->cur.kind ? std::max(0, fade_ms) : 0);
    return 1;
}
/* over part of the body: the bone and everything that hangs from it */
extern "C" int engine_anim_play_part(int s, const char* name, const char* bone) {
    r3d::AnimSet* a = nullptr;
    r3d::ARun* r = anim_play_run(s, a);
    if (!r) return 0;
    const int c = anim_clip_named(*a, name), b = r3d::rig_find(*a->rig, bone ? bone : "");
    if (b < 0) {
        static std::set<std::string> said;
        if (said.insert(a->model + "|" + (bone ? bone : "")).second)
            log_push("[anim] no bone called \"" + std::string(bone ? bone : "") + "\" on " + fs::path(a->model).filename().string());
    }
    if (c < 0 || b < 0) return 0;
    r->overOn.assign(a->rig->nodes.size(), 0);
    r->overOn[(size_t)b] = 1;
    for (size_t i = 0; i < r->overOn.size(); ++i) {
        const int up = a->rig->nodes[i].parent;
        if (up >= 0 && r->overOn[(size_t)up]) r->overOn[i] = 1;
    }
    r->over = { 1, c, 0 };
    r->overOut = false;
    return 1;
}
/* Back to what the object plays by itself (or its resting pose). */
extern "C" void engine_anim_stop(int s) {
    r3d::AnimSet* a = nullptr;
    r3d::ARun* r = anim_play_run(s, a);
    if (!r) return;
    r->overOut = true;
    if (!r->byScript) return;
    r->byScript = false;
    if (r->graph) return;                     /* the graph goes on by itself */
    r3d::ARun fresh;
    r3d::anim_run_start(*a, g.entities[s], fresh);
    r3d::anim_go(*r, fresh.cur, 200);
}
extern "C" void engine_anim_pause(int s, int on) {
    r3d::AnimSet* a = nullptr;
    if (r3d::ARun* r = anim_play_run(s, a)) r->paused = on != 0;
}
extern "C" void engine_anim_speed(int s, float v) {
    r3d::AnimSet* a = nullptr;
    if (r3d::ARun* r = anim_play_run(s, a)) if (std::isfinite(v)) r->speed = std::clamp(v, -20.f, 20.f);
}
extern "C" const char* engine_anim_now(int s) {
    r3d::AnimSet* a = nullptr;
    r3d::ARun* r = anim_play_run(s, a);
    g_amText.clear();
    if (!r) return g_amText.c_str();
    if (const r3d::AClip* c = r3d::anim_src_clip(*a, r->cur)) g_amText = c->name;
    else if (const r3d::AState* st = r3d::anim_src_state(*a, r->cur)) g_amText = st->name;
    return g_amText.c_str();
}
extern "C" const char* engine_anim_state_now(int s) {
    r3d::AnimSet* a = nullptr;
    r3d::ARun* r = anim_play_run(s, a);
    g_amText.clear();
    if (r) if (const r3d::AState* st = r3d::anim_src_state(*a, r->cur)) g_amText = st->name;
    return g_amText.c_str();
}
extern "C" int engine_anim_finished(int s) {
    r3d::AnimSet* a = nullptr;
    r3d::ARun* r = anim_play_run(s, a);
    return r && r->ended ? 1 : 0;
}
/* seconds: 0 into the clip, 1 how long it is */
extern "C" float engine_anim_time(int s, int which) {
    r3d::AnimSet* a = nullptr;
    r3d::ARun* r = anim_play_run(s, a);
    if (!r) return 0;
    return which ? (float)r3d::anim_src_len(*a, r->cur) : (float)r->cur.t;
}
extern "C" void engine_anim_seek(int s, float t) {
    r3d::AnimSet* a = nullptr;
    r3d::ARun* r = anim_play_run(s, a);
    if (!r || !std::isfinite(t)) return;
    r->cur.t = std::clamp((double)t, 0.0, std::max(0.0, r3d::anim_src_len(*a, r->cur)));
    r->ended = false;
}
extern "C" void engine_anim_set_value(int s, const char* name, float v) {
    r3d::AnimSet* a = nullptr;
    r3d::ARun* r = anim_play_run(s, a);
    if (r && name && std::isfinite(v)) r->vals[name] = v;
}
extern "C" float engine_anim_value(int s, const char* name) {
    r3d::AnimSet* a = nullptr;
    r3d::ARun* r = anim_play_run(s, a);
    return r && name ? r3d::anim_val(*a, *r, name) : 0.f;
}
extern "C" void engine_anim_trigger(int s, const char* name) {
    r3d::AnimSet* a = nullptr;
    r3d::ARun* r = anim_play_run(s, a);
    if (r && name) r->trig[name] = 0.3f;
}
extern "C" int engine_anim_event(int s, const char* name) {
    r3d::AnimSet* a = nullptr;
    r3d::ARun* r = anim_play_run(s, a);
    if (!r || !name) return 0;
    return std::find(r->fired.begin(), r->fired.end(), name) != r->fired.end() ? 1 : 0;
}
/* Where a bone is, in scene pixels. Scripts of a paused editor get the still pose. */
extern "C" float engine_anim_bone(int s, const char* bone, int axis) {
    r3d::Mat m;
    if (!active_slot(s) || !bone || !r3d::anim_bone_frame(s, bone, r3d::g_animPlaying, m)) return 0;
    return axis == 0 ? m.m[12] / r3d::kUnit : axis == 1 ? -m.m[13] / r3d::kUnit : -m.m[14] / r3d::kUnit;
}

namespace {

static bool pose3d_exact_hook(const Entity& e, float* m16) {
    const r3d::Mat* at = r3d::pose_exact(e);
    if (at) std::memcpy(m16, at->m, 16 * sizeof(float));
    return at != nullptr;
}
static void pose3d_fine_hook(const Entity& e, float fx, float fy, float fz, const float* axes) {
    r3d::Fine3d& f = r3d::g_fineNow[e.id];
    f.x = e.x; f.y = e.y; f.z = e.z;
    f.fx = fx; f.fy = fy; f.fz = fz;
    f.turned = axes != nullptr;
    if (!axes) return;
    f.rx = e.rotX; f.ry = e.rotY; f.rz = e.rotDeg;
    std::memcpy(f.axes, axes, sizeof(f.axes));
}
static void pose3d_begin_hook(int only, int ms) { r3d::pose3d_begin(only, ms); }
static void anim_begin_hook() { r3d::g_fineNow.clear(); r3d::anim_begin(); }
static void anim_end_hook() { r3d::g_fineNow.clear(); r3d::anim_end(); }
static void anim_step_hook(float dt) { r3d::anim_step(dt); }

}  // namespace
