// =============================================================================
// The project's own nodes (<project>/nodes/<Name>.ebp) and other links from
// one blueprint to another. Included by blueprint.inl inside its namespace.
// =============================================================================

/* Is this file the blueprint that is open? Asked many times a frame. */
bool open_is(const std::string& path) {
    static std::string a, b;
    static bool r = false;
    if (!g_bp.open) return false;
    if (path == a && g_bp.path == b) return r;
    a = path;
    b = g_bp.path;
    r = same_path(a, b);
    return r;
}

/* Other blueprints, read once and again when their file changes. */
struct BpPeek {
    BpDoc d;
    fs::file_time_type t{};
    double checked = 0.0;
    bool ok = false;
    bool loading = false;
};
std::unordered_map<std::string, BpPeek> g_bpPeek;

void bp_cache_drop(const std::string&) {
    for (auto& kv : g_bpPeek) if (kv.second.loading) return;
    g_bpPeek.clear();
}

/* The blueprint at path, or null. The one that is open comes as it is on
   screen. Good until the next call. */
const BpDoc* peek_doc(const std::string& path) {
    if (open_is(path)) {
        static BpDoc live;
        live = g_bp;
        flush_active(live);
        return &live;
    }
    BpPeek& p = g_bpPeek[path];
    if (p.loading) return nullptr;
    double now = engine_now_ms();
    if (p.checked > 0.0 && now - p.checked < 500.0) return p.ok ? &p.d : nullptr;
    std::error_code ec;
    fs::file_time_type t = fs::last_write_time(path, ec);
    if (ec) {
        p.ok = false;
        p.checked = now;
        return nullptr;
    }
    if (!p.ok || p.t != t || p.checked == 0.0) {
        p.loading = true;
        BpDoc d;
        bool ok = load_into(d, path);
        p.d = std::move(d);
        p.ok = ok;
        p.loading = false;
        p.t = t;
    }
    p.checked = now;
    return p.ok ? &p.d : nullptr;
}

std::string own_node_dir() { return g.projLoaded ? proj_join(g.projRoot, "nodes") : std::string(); }
std::string own_node_path(const std::string& name) { return proj_join(own_node_dir(), name + ".ebp"); }

bool path_is_own_node(const std::string& path) {
    static std::string a, root;
    static bool r = false;
    if (path == a && root == g.projRoot) return r;
    a = path;
    root = g.projRoot;
    r = g.projLoaded && !path.empty() && same_path(fs::path(path).parent_path().string(), own_node_dir());
    return r;
}

/* Things that belong to one blueprint, so they cannot go in a shared node. */
bool kind_fits_own_node(int k) {
    return k != BP_INIT && k != BP_UPDATE && k != BP_ENTRY && k != BP_RETURN && k != BP_CALL && k != BP_GETVAR && k != BP_SETVAR;
}

/* Nodes a graph cannot be without. */
bool kind_stays(int k) { return k == BP_INIT || k == BP_UPDATE || k == BP_ENTRY || k == BP_NODEIN || k == BP_NODEOUT; }

std::string scripts_path(const std::string& rel) { return proj_join(proj_join(g.projRoot, "scripts"), rel); }

/* The function a Call On Object node ("door.ebp|Open") names, or null. */
const BpFn* remote_fn(const BpNode& n) {
    size_t bar = n.name.find('|');
    if (bar == std::string::npos || !g.projLoaded) return nullptr;
    std::string path = scripts_path(n.name.substr(0, bar));
    const std::vector<BpFn>* fns = nullptr;
    if (open_is(path)) fns = &g_bp.fns;
    else if (const BpDoc* d = peek_doc(path)) fns = &d->fns;
    if (!fns) return nullptr;
    std::string want = n.name.substr(bar + 1);
    for (const BpFn& f : *fns) if (eq_i(f.name, want)) return &f;
    return nullptr;
}

/* Gives a node new own pins and moves its wires by pin id. */
void set_own_pins(std::vector<BpNode>& nodes, std::vector<BpLink>& links, int node, const std::vector<OwnPin>& pins) {
    std::vector<OwnPin> old = own_pins(nodes[node].text);
    std::string text = own_text(pins);
    if (text == nodes[node].text) return;
    auto moved = [&](int pin) {
        if (pin < 0 || pin >= (int)old.size()) return -1;
        for (int i = 0; i < (int)pins.size(); ++i)
            if (pins[i].id == old[pin].id && pins[i].dir == old[pin].dir) return i;
        return -1;
    };
    for (auto it = links.begin(); it != links.end();) {
        bool drop = false;
        if (it->from_node == node) {
            it->from_pin = moved(it->from_pin);
            drop = it->from_pin < 0;
        }
        if (it->to_node == node) {
            it->to_pin = moved(it->to_pin);
            drop = drop || it->to_pin < 0;
        }
        if (drop) it = links.erase(it);
        else ++it;
    }
    nodes[node].text = text;
    prune_bad_links(nodes, links);
}

/* The pins one of the project's nodes has now. False if its file is gone. */
bool own_node_pins(const std::string& name, std::vector<OwnPin>& out) {
    out.clear();
    if (name.empty() || !g.projLoaded) return false;
    const BpDoc* d = peek_doc(own_node_path(name));
    if (!d) return false;
    for (int want : { BP_NODEIN, BP_NODEOUT })
        for (const BpNode& n : d->event.nodes) {
            if (n.kind != want) continue;
            for (OwnPin p : own_pins(n.text)) {
                p.dir = want == BP_NODEIN ? 0 : 1;
                out.push_back(p);
            }
        }
    return true;
}

/* Own nodes and calls into other blueprints follow what they point at. */
void sync_outside_nodes(std::vector<BpNode>& nodes, std::vector<BpLink>& links) {
    for (int i = 0; i < (int)nodes.size(); ++i) {
        BpNode& n = nodes[i];
        if (n.kind == BP_USE) {
            std::vector<OwnPin> now;
            if (!own_node_pins(n.name, now)) continue;
            for (OwnPin& p : now)
                for (const OwnPin& was : own_pins(n.text))
                    if (p.dir == 0 && was.dir == 0 && was.id == p.id && was.type == p.type) p.def = was.def;
            set_own_pins(nodes, links, i, now);
        } else if (n.kind == BP_CALLON) {
            const BpFn* f = remote_fn(n);
            if (!f || f->argc == clamp_argc(n.op)) continue;
            int was = clamp_argc(n.op), now = f->argc;
            for (auto it = links.begin(); it != links.end();) {
                bool drop = false;
                for (int side = 0; side < 2; ++side) {
                    int& pin = side ? it->to_pin : it->from_pin;
                    if ((side ? it->to_node : it->from_node) != i) continue;
                    if (pin >= was + 2) pin += now - was;
                    else if (pin >= now + 2) drop = true;
                }
                if (drop) it = links.erase(it);
                else ++it;
            }
            n.op = now;
            prune_bad_links(nodes, links);
        }
    }
}

/* Puts what is inside the project's own nodes in place of them, so the rest of
   the translator never sees one. Node numbers of the graph itself stay. */
void expand_own_nodes(BpDoc& d) {
    g_genOwner.assign(d.nodes.size(), -1);
    std::vector<std::string> trail(d.nodes.size());   /* names it came out of, "|a|b|" */
    for (int i = 0; i < (int)d.nodes.size() && d.nodes.size() < 16000; ++i) {
        if (d.nodes[i].kind != BP_USE) continue;
        const BpNode use = d.nodes[i];
        std::string key = "|" + rel_key(use.name) + "|";
        const BpDoc* def = trail[i].find(key) == std::string::npos ? peek_doc(own_node_path(use.name)) : nullptr;
        std::vector<BpNode> nodes;
        std::vector<BpLink> links;
        if (def) {
            nodes = def->event.nodes;
            links = def->event.links;
        } else {
            std::string msg = "[blueprint] the node '" + use.name + "' " + (trail[i].find(key) != std::string::npos ? "contains itself" : "is missing from the nodes folder");
            engine_log(msg.c_str());
        }
        int owner = g_genOwner[i] >= 0 ? g_genOwner[i] : i;
        auto put = [&](const BpNode& n) {
            d.nodes.push_back(n);
            g_genOwner.push_back(owner);
            trail.push_back(trail[i] + key);
            return (int)d.nodes.size() - 1;
        };
        std::vector<int> at(nodes.size(), -1);
        for (size_t k = 0; k < nodes.size(); ++k)
            if (nodes[k].kind != BP_NODEIN && nodes[k].kind != BP_NODEOUT && nodes[k].kind != BP_COMMENT) at[k] = put(nodes[k]);
        /* Every pin becomes a bend in the wire that keeps the typed value. */
        std::vector<OwnPin> pins = own_pins(use.text);
        std::vector<int> bend(pins.size());
        for (size_t k = 0; k < pins.size(); ++k) {
            BpNode b;
            b.kind = BP_REROUTE;
            b.op = pins[k].type;
            b.name = "=";
            b.text = pins[k].def;
            bend[k] = put(b);
        }
        auto door = [&](int node, int pin) {
            std::vector<OwnPin> own = own_pins(nodes[node].text);
            if (pin < 0 || pin >= (int)own.size()) return -1;
            int dir = nodes[node].kind == BP_NODEIN ? 0 : 1;
            for (size_t k = 0; k < pins.size(); ++k)
                if (pins[k].id == own[pin].id && pins[k].dir == dir) return bend[k];
            return -1;
        };
        for (BpLink L : links) {
            bool in = nodes[L.from_node].kind == BP_NODEIN, out = nodes[L.to_node].kind == BP_NODEOUT;
            int a = in ? door(L.from_node, L.from_pin) : at[L.from_node];
            int b = out ? door(L.to_node, L.to_pin) : at[L.to_node];
            if (a < 0 || b < 0) continue;
            L.from_node = a;
            L.to_node = b;
            if (in) L.from_pin = 1;
            if (out) L.to_pin = 0;
            d.links.push_back(L);
        }
        for (BpLink& L : d.links) {
            if (L.from_node == i && L.from_pin >= 0 && L.from_pin < (int)bend.size()) {
                L.from_node = bend[L.from_pin];
                L.from_pin = 1;
            }
            if (L.to_node == i && L.to_pin >= 0 && L.to_pin < (int)bend.size()) {
                L.to_node = bend[L.to_pin];
                L.to_pin = 0;
            }
        }
        d.nodes[i] = BpNode{};
        d.nodes[i].kind = BP_COMMENT;
    }
}

/* A value the Inspector shows got a new name: objects in the open scene keep theirs. */
void shown_value_renamed(const std::string& from, const std::string& to) {
    std::string mine = norm_path(nxa_for(g_bp.path));
    for (Entity& e : g.entities) {
        if (!e.active || e.pubs.empty() || norm_path(pub_script_file(e)) != mine) continue;
        int i = pub_index_of(e, from);
        if (i >= 0 && pub_index_of(e, to) < 0) e.pubs[i].name = to;
    }
}
