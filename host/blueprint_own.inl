// =============================================================================
// Making and looking after the project's own nodes: collapsing picked nodes
// into one, their pins, renaming and deleting them everywhere. Also the lists
// the side panel offers for events and for calls into other blueprints.
// Included by blueprint_tools.inl.
// =============================================================================

static std::string cap_word(std::string s) {
    if (!s.empty()) s[0] = (char)toupper((unsigned char)s[0]);
    return s;
}

static std::string free_own_name(const std::string& wanted) {
    std::string base = clean_fn_name(wanted);
    if (base.empty()) base = "My Node";
    std::error_code ec;
    std::string name = base;
    for (int n = 2; fs::exists(own_node_path(name), ec) && n < 1000; ++n) name = base + " " + std::to_string(n);
    return name;
}

static bool save_own_node(const std::string& name, BpDoc& d) {
    std::error_code ec;
    fs::create_directories(own_node_dir(), ec);
    d.path = own_node_path(name);
    d.open = true;
    d.edit_fn = -1;
    d.event.nodes = d.nodes;
    d.event.links = d.links;
    d.event.pan_x = d.pan_x;
    d.event.pan_y = d.pan_y;
    return save_doc(d);
}

static BpNode own_door(int kind, int x, int y, const std::vector<OwnPin>& pins) {
    BpNode n;
    n.kind = kind;
    n.x = x;
    n.y = y;
    n.text = own_text(pins);
    return n;
}

/* A new node that does nothing yet: something runs in, something runs out. */
static std::string new_own_node(const std::string& wanted) {
    if (!g.projLoaded) return "";
    BpDoc d;
    d.pan_x = d.pan_y = 40;
    d.nodes.push_back(own_door(BP_NODEIN, 40, 40, { { 1, 0, BP_EXEC, "Run", "" } }));
    d.nodes.push_back(own_door(BP_NODEOUT, 640, 40, { { 1, 1, BP_EXEC, "Then", "" } }));
    d.links.push_back({ 0, 0, 1, 0 });
    std::string name = free_own_name(wanted);
    return save_own_node(name, d) ? name : "";
}

/* Moves the picked nodes into a node of the project's own and leaves that one
   in their place. Returns it, or -1 with the reason in err. */
static int collapse_picked(const std::string& wanted, std::string& err) {
    if (!g_bp.open || !g.projLoaded) {
        err = "Open a project first";
        return -1;
    }
    auto& N = g_bp.nodes;
    std::vector<int> pick;
    std::vector<int> spot(N.size(), -1);
    for (int i = 0; i < (int)N.size(); ++i) {
        const BpNode& n = N[i];
        if (!n.sel || n.kind == BP_COMMENT || n.kind == BP_GETVAR || n.kind == BP_RETURN || kind_stays(n.kind)) continue;
        if (n.kind == BP_SETVAR || n.kind == BP_CALL) {
            err = n.kind == BP_SETVAR ? "Leave out '" + node_title_s(n) + "': values belong to this blueprint, and a node of your own is shared. Send the number out of the node and set the value after it."
                                      : "Leave out '" + node_title_s(n) + "': functions belong to this blueprint, and a node of your own is shared.";
            return -1;
        }
        spot[i] = (int)pick.size();
        pick.push_back(i);
    }
    if (pick.empty()) {
        err = "Pick the nodes to collapse first";
        return -1;
    }
    struct Door { OwnPin pin; int node = -1, npin = 0; std::vector<std::pair<int, int>> ends; };
    std::vector<Door> ins, outs;
    auto label = [&](int node, int pin, const char* fallback) {
        std::string s = pin_label(g_bp, node, pin);
        if (s == "exec") s = fallback;
        else if (!bp_own_pins(N[node].kind) && N[node].kind != BP_CALLON) s = pin_word(N[node].kind, s.c_str());
        return cap_word(s.empty() ? fallback : s);
    };
    auto unique = [](std::vector<Door>& list, std::string name) {
        std::string s = name;
        for (int n = 2;; ++n) {
            bool taken = false;
            for (const Door& d : list) if (eq_i(d.pin.name, s)) taken = true;
            if (!taken) return s;
            s = name + " " + std::to_string(n);
        }
    };
    std::vector<BpLink> order = g_bp.links;
    std::stable_sort(order.begin(), order.end(), [&](const BpLink& a, const BpLink& b) {
        if (N[a.to_node].y != N[b.to_node].y) return N[a.to_node].y < N[b.to_node].y;
        if (a.to_node != b.to_node) return N[a.to_node].x < N[b.to_node].x;
        return a.to_pin < b.to_pin;
    });
    for (const BpLink& L : order) {
        bool from_in = spot[L.from_node] >= 0, to_in = spot[L.to_node] >= 0;
        if (from_in == to_in) continue;
        int type = pin_info(N[L.from_node], L.from_pin).type;
        std::vector<Door>& list = to_in ? ins : outs;
        Door* d = nullptr;
        for (Door& have : list)
            if (have.node == L.from_node && have.npin == L.from_pin) d = &have;
        if (!d) {
            Door fresh;
            fresh.node = L.from_node;
            fresh.npin = L.from_pin;
            fresh.pin.type = type;
            fresh.pin.dir = to_in ? 0 : 1;
            fresh.pin.name = unique(list, to_in ? label(L.to_node, L.to_pin, "run") : label(L.from_node, L.from_pin, "then"));
            list.push_back(fresh);
            d = &list.back();
        }
        d->ends.push_back({ L.to_node, L.to_pin });
    }
    auto linked = [&](int node, int pin, int dir) {
        for (const BpLink& L : g_bp.links)
            if (dir ? (L.from_node == node && L.from_pin == pin) : (L.to_node == node && L.to_pin == pin)) return true;
        return false;
    };
    /* A row of steps not wired up yet still needs a way in and out. */
    int start = -1;
    for (const Door& d : ins) if (d.pin.type == BP_EXEC && start < 0) start = d.ends[0].first;
    if (start < 0) {
        for (int i : pick)
            if (has_exec_in(N[i]) && !linked(i, 0, 0) && (start < 0 || N[i].x < N[start].x)) start = i;
        if (start >= 0) {
            Door d;
            d.pin.type = BP_EXEC;
            d.pin.name = unique(ins, "Run");
            d.ends.push_back({ start, 0 });
            ins.push_back(d);
        }
    }
    bool leaves = false;
    for (const Door& d : outs) leaves = leaves || d.pin.type == BP_EXEC;
    if (start >= 0 && !leaves) {
        int at = start;
        for (int hop = 0; hop < 600; ++hop) {
            int next = -1, open_pin = -1;
            for (int p = 0, c = pin_count_of(N[at]); p < c; ++p) {
                PinInfo pi = pin_info(N[at], p);
                if (!pi.ok || pi.dir != 1 || pi.type != BP_EXEC) continue;
                if (open_pin < 0 && !linked(at, p, 1)) open_pin = p;
                for (const BpLink& L : g_bp.links)
                    if (next < 0 && L.from_node == at && L.from_pin == p) next = L.to_node;
            }
            if (next >= 0) { at = next; continue; }
            if (open_pin >= 0) {
                Door d;
                d.node = at;
                d.npin = open_pin;
                d.pin.type = BP_EXEC;
                d.pin.dir = 1;
                d.pin.name = unique(outs, "Then");
                outs.push_back(d);
            }
            break;
        }
    }
    /* Only sums: what nothing reads yet is what the node is for. */
    if (outs.empty() && start < 0)
        for (int i : pick) {
            bool read = false;
            for (const BpLink& L : g_bp.links) if (L.from_node == i) read = true;
            for (int p = 0, c = pin_count_of(N[i]); p < c && !read; ++p) {
                PinInfo pi = pin_info(N[i], p);
                if (!pi.ok || pi.dir != 1 || pi.type == BP_EXEC) continue;
                Door d;
                d.node = i;
                d.npin = p;
                d.pin.type = pi.type;
                d.pin.dir = 1;
                d.pin.name = unique(outs, label(i, p, "result"));
                outs.push_back(d);
            }
        }
    if (ins.size() > 24 || outs.size() > 24 || ins.size() + outs.size() > 24) {
        err = "That would give the node more than 24 pins. Pick fewer nodes, or ones that belong together";
        return -1;
    }
    int id = 0;
    for (std::vector<Door>* list : { &ins, &outs }) {
        std::stable_sort(list->begin(), list->end(), [](const Door& a, const Door& b) { return (a.pin.type == BP_EXEC) > (b.pin.type == BP_EXEC); });
        for (Door& d : *list) d.pin.id = ++id;
    }

    int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30);
    for (int i : pick) {
        x0 = std::min(x0, N[i].x);
        y0 = std::min(y0, N[i].y);
        x1 = std::max(x1, N[i].x);
    }
    BpDoc d;
    d.pan_x = d.pan_y = 40;
    for (int i : pick) {
        BpNode n = N[i];
        n.sel = false;
        n.x += 340 - x0;
        n.y += 40 - y0;
        d.nodes.push_back(n);
    }
    for (const BpLink& L : g_bp.links)
        if (spot[L.from_node] >= 0 && spot[L.to_node] >= 0) d.links.push_back({ spot[L.from_node], L.from_pin, spot[L.to_node], L.to_pin });
    std::vector<OwnPin> pi, po;
    for (const Door& k : ins) pi.push_back(k.pin);
    for (const Door& k : outs) po.push_back(k.pin);
    int in_at = (int)d.nodes.size(), out_at = in_at + 1;
    d.nodes.push_back(own_door(BP_NODEIN, 40, 40, pi));
    d.nodes.push_back(own_door(BP_NODEOUT, 340 + x1 - x0 + 300, 40, po));
    for (size_t k = 0; k < ins.size(); ++k)
        for (auto& to : ins[k].ends) d.links.push_back({ in_at, (int)k, spot[to.first], to.second });
    for (size_t k = 0; k < outs.size(); ++k) d.links.push_back({ spot[outs[k].node], outs[k].npin, out_at, (int)k });
    std::string name = free_own_name(wanted);
    if (!save_own_node(name, d)) {
        err = "Could not write the node into the project's nodes folder";
        return -1;
    }

    BpNode use;
    use.kind = BP_USE;
    use.name = name;
    use.x = x0;
    use.y = y0;
    std::vector<OwnPin> all = pi;
    all.insert(all.end(), po.begin(), po.end());
    use.text = own_text(all);
    g_bp.nodes.push_back(use);
    int u = (int)g_bp.nodes.size() - 1;
    std::vector<BpLink> join;
    for (size_t k = 0; k < ins.size(); ++k) if (ins[k].node >= 0) join.push_back({ ins[k].node, ins[k].npin, u, (int)k });
    for (size_t k = 0; k < outs.size(); ++k)
        for (auto& to : outs[k].ends) join.push_back({ u, (int)(ins.size() + k), to.first, to.second });
    g_bp.links.erase(std::remove_if(g_bp.links.begin(), g_bp.links.end(), [&](const BpLink& L) {
        return spot[L.from_node] >= 0 || spot[L.to_node] >= 0;
    }), g_bp.links.end());
    g_bp.links.insert(g_bp.links.end(), join.begin(), join.end());
    for (size_t k = pick.size(); k-- > 0;) erase_node_at(g_bp.nodes, g_bp.links, pick[k]);
    u -= (int)pick.size();
    for (BpNode& n : g_bp.nodes) n.sel = false;
    g_bp.nodes[u].sel = true;
    touch();
    return u;
}

static std::vector<std::string> all_ebp_files() {
    std::vector<std::string> out, rel;
    if (!g.projLoaded) return out;
    proj_scan_dir(proj_join(g.projRoot, "scripts"), ".ebp", rel);
    for (const std::string& r : rel) out.push_back(scripts_path(r));
    for (const std::string& n : own_node_names()) out.push_back(own_node_path(n));
    return out;
}

static int uses_in(const std::vector<BpNode>& nodes, const std::string& name) {
    int c = 0;
    for (const BpNode& n : nodes) c += n.kind == BP_USE && eq_i(n.name, name) ? 1 : 0;
    return c;
}

static int own_node_uses(const std::string& name) {
    int c = 0;
    for (const std::string& f : all_ebp_files())
        if (const BpDoc* d = peek_doc(f)) {
            c += uses_in(d->event.nodes, name);
            for (const BpFn& fn : d->fns) c += uses_in(fn.g.nodes, name);
        }
    return c;
}

/* Changes a blueprint wherever it is: on screen, or in its file. */
template <class Fn> static void each_blueprint_node(Fn change) {
    auto over = [&](std::vector<BpNode>& nodes) {
        bool any = false;
        for (BpNode& n : nodes) any = change(n) || any;
        return any;
    };
    for (const std::string& f : all_ebp_files()) {
        if (open_is(f)) {
            flush_active(g_bp);
            bool any = over(g_bp.event.nodes);
            for (BpFn& fn : g_bp.fns) any = over(fn.g.nodes) || any;
            if (any) {
                reload_active(g_bp);
                touch();
            }
            continue;
        }
        BpDoc d;
        if (!load_into(d, f)) continue;
        bool any = over(d.nodes);
        for (BpFn& fn : d.fns) any = over(fn.g.nodes) || any;
        if (any) save_doc(d);
    }
}

static bool rename_own_node(const std::string& from, const std::string& wanted, std::string& to) {
    to = clean_fn_name(wanted);
    if (to.empty() || to == from) return false;
    std::error_code ec;
    if (!fs::exists(own_node_path(from), ec)) return false;
    if (!eq_i(from, to)) to = free_own_name(to);
    bool open = open_is(own_node_path(from));
    fs::rename(own_node_path(from), own_node_path(to), ec);
    if (ec) return false;
    bp_cache_drop("");
    if (open) g_bp.path = own_node_path(to);
    each_blueprint_node([&](BpNode& n) {
        if (n.kind != BP_USE || !eq_i(n.name, from)) return false;
        n.name = to;
        return true;
    });
    bp_cache_drop("");
    return true;
}

extern "C" int engine_bp_collapse(const char* name) {
    std::string err;
    int n = collapse_picked(name ? name : "", err);
    if (n < 0) engine_log(("[blueprint] " + err).c_str());
    return n;
}

/* The open blueprint is one of the project's own nodes. */
extern "C" int engine_bp_is_own_node() { return g_bp.open && path_is_own_node(g_bp.path) ? 1 : 0; }

extern "C" const char* engine_bp_own_file(const char* name) {
    g_bpRet = name && g.projLoaded ? own_node_path(name) : "";
    std::error_code ec;
    if (!g_bpRet.empty() && !fs::exists(g_bpRet, ec)) g_bpRet.clear();
    return g_bpRet.c_str();
}

extern "C" int engine_bp_own_uses(const char* name) { return name ? own_node_uses(name) : 0; }

/* The new name, or "" when it could not be changed. */
extern "C" const char* engine_bp_own_rename(const char* from, const char* to) {
    std::string made;
    g_bpRet = from && to && rename_own_node(from, to, made) ? made : "";
    return g_bpRet.c_str();
}

extern "C" int engine_bp_own_delete(const char* name) {
    if (!name || !*name || !g.projLoaded) return 0;
    std::error_code ec;
    std::string path = own_node_path(name);
    if (open_is(path)) engine_bp_close();
    bool ok = fs::remove(path, ec);
    bp_cache_drop("");
    g_bpMenuKey.clear();
    return ok ? 1 : 0;
}

/* ---- the pins of an Inputs or Outputs node ---- */

static void own_pins_store(int node, const std::vector<OwnPin>& pins) {
    set_own_pins(g_bp.nodes, g_bp.links, node, pins);
    touch();
}

extern "C" int engine_bp_own_pin_add(int node, int type) {
    BpNode* n = node_at(node);
    if (!n || (n->kind != BP_NODEIN && n->kind != BP_NODEOUT)) return -1;
    std::vector<OwnPin> pins = own_pins(n->text);
    if (pins.size() >= 24) return -1;
    OwnPin p;
    for (const OwnPin& k : pins) p.id = std::max(p.id, k.id);
    ++p.id;
    p.dir = n->kind == BP_NODEIN ? 0 : 1;
    p.type = std::clamp(type, 0, 4);
    static const char* names[] = { "Run", "On", "Number", "Text", "Object" };
    std::string base = p.type == BP_EXEC && p.dir ? "Then" : names[p.type];
    p.name = base;
    for (int k = 2; k < 40; ++k) {
        bool taken = false;
        for (const OwnPin& q : pins) taken = taken || eq_i(q.name, p.name);
        if (!taken) break;
        p.name = base + " " + std::to_string(k);
    }
    pins.push_back(p);
    own_pins_store(node, pins);
    return (int)pins.size() - 1;
}

extern "C" void engine_bp_own_pin_remove(int node, int pin) {
    BpNode* n = node_at(node);
    if (!n || (n->kind != BP_NODEIN && n->kind != BP_NODEOUT)) return;
    std::vector<OwnPin> pins = own_pins(n->text);
    if (pin < 0 || pin >= (int)pins.size()) return;
    pins.erase(pins.begin() + pin);
    own_pins_store(node, pins);
}

/* what: 0 name, 1 default */
extern "C" void engine_bp_own_pin_set(int node, int pin, int what, const char* text) {
    BpNode* n = node_at(node);
    if (!n || !bp_own_pins(n->kind) || !text) return;
    std::vector<OwnPin> pins = own_pins(n->text);
    if (pin < 0 || pin >= (int)pins.size()) return;
    std::string& at = what ? pins[pin].def : pins[pin].name;
    if (at == text) return;
    at = std::string(text).substr(0, what ? 200 : 24);
    own_pins_store(node, pins);
}

extern "C" const char* engine_bp_own_pin_def(int node, int pin) {
    BpNode* n = node_at(node);
    std::vector<OwnPin> pins = n && bp_own_pins(n->kind) ? own_pins(n->text) : std::vector<OwnPin>();
    g_bpRet = pin >= 0 && pin < (int)pins.size() ? pins[pin].def : "";
    return g_bpRet.c_str();
}

/* ---- lists for the side panel ---- */

static std::vector<std::string> g_bpEventNames;

/* Every event name used in the project's blueprints. */
extern "C" int engine_bp_events_find() {
    static double last = 0.0;
    double now = engine_now_ms();
    if (last > 0.0 && now - last < 1000.0) return (int)g_bpEventNames.size();
    last = now;
    g_bpEventNames.clear();
    auto take = [&](const std::vector<BpNode>& nodes) {
        for (const BpNode& n : nodes) {
            if ((n.kind != BP_ONEVENT && n.kind != BP_SEND && n.kind != BP_SENDALL) || n.name.empty()) continue;
            bool have = false;
            for (const std::string& s : g_bpEventNames) have = have || eq_i(s, n.name);
            if (!have) g_bpEventNames.push_back(n.name);
        }
    };
    for (const std::string& f : all_ebp_files()) {
        if (open_is(f)) continue;   /* the names being typed now are not offers */
        if (const BpDoc* d = peek_doc(f)) {
            take(d->event.nodes);
            for (const BpFn& fn : d->fns) take(fn.g.nodes);
        }
    }
    take(g_bp.edit_fn < 0 ? g_bp.nodes : g_bp.event.nodes);
    std::sort(g_bpEventNames.begin(), g_bpEventNames.end());
    return (int)g_bpEventNames.size();
}
extern "C" const char* engine_bp_event_at(int i) {
    return i >= 0 && i < (int)g_bpEventNames.size() ? g_bpEventNames[i].c_str() : "";
}

/* Functions of blueprint i of the project. */
extern "C" int engine_bp_remote_count(int i) {
    if (i < 0 || i >= (int)g.projBlueprints.size()) return 0;
    std::string path = scripts_path(g.projBlueprints[i]);
    if (open_is(path)) return (int)g_bp.fns.size();
    const BpDoc* d = peek_doc(path);
    return d ? (int)d->fns.size() : 0;
}
extern "C" const char* engine_bp_remote_name(int i, int f) {
    if (f < 0 || f >= engine_bp_remote_count(i)) return "";
    std::string path = scripts_path(g.projBlueprints[i]);
    g_bpRet = open_is(path) ? g_bp.fns[f].name : peek_doc(path)->fns[f].name;
    return g_bpRet.c_str();
}
extern "C" void engine_bp_callon_set(int node, const char* blueprint, const char* fn) {
    BpNode* n = node_at(node);
    if (!n || n->kind != BP_CALLON || !blueprint || !fn) return;
    std::string name = std::string(blueprint) + "|" + fn;
    if (n->name == name) return;
    n->name = name;
    sync_outside_nodes(g_bp.nodes, g_bp.links);
    touch();
}

/* A blueprint file got a new name: calls into it follow. */
extern "C" void engine_bp_calls_renamed(const char* from, const char* to) {
    if (!from || !to || !g.projLoaded) return;
    std::string was = rel_key(from), now = to;
    for (char& c : now) if (c == '\\') c = '/';
    bp_cache_drop("");
    each_blueprint_node([&](BpNode& n) {
        size_t bar = n.name.find('|');
        if (n.kind != BP_CALLON || bar == std::string::npos || rel_key(n.name.substr(0, bar)) != was) return false;
        n.name = now + n.name.substr(bar);
        return true;
    });
    bp_cache_drop("");
}

/* Lays out the picked nodes, or the whole graph. 2: it was the whole graph. */
extern "C" int engine_bp_tidy() {
    if (!g_bp.open) return 0;
    int c = engine_bp_sel_count();
    tidy_graph(c > 1, notes_now());
    return c > 1 ? 1 : 2;
}
