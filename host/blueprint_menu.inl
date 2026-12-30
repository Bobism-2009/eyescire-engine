// =============================================================================
// The Add Node menu: what is in it, how the search ranks it, and what adding a
// row does. Dragging a wire into empty space opens the same menu with only the
// nodes that wire can go into. Included by blueprint_tools.inl.
// =============================================================================

struct BpMenuItem {
    int kind = 0;
    int cat = 0;
    std::string label, help, words;
    int index = -1;        /* value or function */
    std::string name;      /* own node */
    int special = 0;       /* 1: make a new value first */
};
struct BpMenuRow {
    int type = 0;          /* 0 category, 1 node, 2 back */
    int cat = 0;
    int count = 0;
    BpMenuItem item;
};
static std::vector<BpMenuRow> g_bpMenu;
static std::string g_bpMenuKey;
static int g_bpMenuWireNode = -1, g_bpMenuWirePin = -1;

static std::string lower_copy(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

static std::vector<std::string> own_node_names() {
    std::vector<std::string> out;
    if (!g.projLoaded) return out;
    proj_scan_dir(own_node_dir(), ".ebp", out);
    std::vector<std::string> names;
    for (const std::string& f : out)
        if (f.find('/') == std::string::npos && f.find('\\') == std::string::npos) names.push_back(stem_of(f));
    std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) { return lower_copy(a) < lower_copy(b); });
    return names;
}

/* The node a menu row would make, to ask about its pins. */
static BpNode menu_probe(const BpMenuItem& it) {
    BpNode n;
    n.kind = it.kind;
    if (it.special == 2) n.text = own_text({ { 1, 0, BP_EXEC, "Run", "" }, { 1, 1, BP_EXEC, "Then", "" } });
    else if (it.special == 1) n.op = BP_FLOAT;
    else if (it.kind == BP_GETVAR || it.kind == BP_SETVAR) n.op = g_bp.vars[it.index].type;
    else if (it.kind == BP_CALL) n.op = g_bp.fns[it.index].argc;
    else if (it.kind == BP_USE) {
        std::vector<OwnPin> pins;
        own_node_pins(it.name, pins);
        n.text = own_text(pins);
    } else if (it.kind == BP_REROUTE && g_bpMenuWireNode >= 0 && g_bpMenuWireNode < (int)g_bp.nodes.size())
        n.op = pin_info(g_bp.nodes[g_bpMenuWireNode], g_bpMenuWirePin).type;
    return n;
}

/* The pin of n that the dragged wire goes into, or -1. */
static int menu_fit(const BpNode& n) {
    if (g_bpMenuWireNode < 0 || g_bpMenuWireNode >= (int)g_bp.nodes.size()) return -1;
    PinInfo w = pin_info(g_bp.nodes[g_bpMenuWireNode], g_bpMenuWirePin);
    if (!w.ok) return -1;
    for (int p = 0, c = pin_count_of(n); p < c; ++p) {
        PinInfo q = pin_info(n, p);
        if (q.ok && q.dir != w.dir && q.type == w.type) return p;
    }
    return -1;
}

static std::vector<BpMenuItem> menu_items() {
    std::vector<BpMenuItem> out;
    bool own = path_is_own_node(g_bp.path), fn = g_bp.edit_fn >= 0, wire = g_bpMenuWireNode >= 0;
    for (const BpKindInfo& k : kBpKinds) {
        int kind = k.kind;
        if (kind == BP_ENTRY || kind == BP_GETVAR || kind == BP_SETVAR || kind == BP_CALL || kind == BP_USE || kind == BP_NODEIN || kind == BP_NODEOUT) continue;
        if (kind == BP_RETURN && !fn) continue;
        if (own && !kind_fits_own_node(kind)) continue;
        if (fn && (kind == BP_INIT || kind == BP_UPDATE || kind == BP_DELAY || is_event_kind(kind))) continue;
        if (wire && (kind == BP_INIT || kind == BP_UPDATE)) continue;
        BpMenuItem it;
        it.kind = kind;
        it.cat = k.cat;
        it.label = k.name;
        it.help = k.help;
        it.words = k.words;
        out.push_back(it);
    }
    if (!own) {
        for (int i = 0; i < (int)g_bp.vars.size(); ++i)
            for (int kind : { BP_GETVAR, BP_SETVAR }) {
                BpMenuItem it;
                it.kind = kind;
                it.cat = BC_VALUES;
                it.index = i;
                it.label = (kind == BP_GETVAR ? "Get " : "Set ") + g_bp.vars[i].name;
                it.help = kind_info(kind)->help;
                it.words = "value variable";
                out.push_back(it);
            }
        BpMenuItem fresh;
        fresh.kind = BP_GETVAR;
        fresh.cat = BC_VALUES;
        fresh.special = 1;
        fresh.label = "New Value";
        fresh.help = "Makes a new value for this blueprint and adds a node that reads it. A value is a number, some text or a switch it remembers, such as lives left.";
        fresh.words = "variable add create store";
        out.push_back(fresh);
        for (int i = 0; i < (int)g_bp.fns.size(); ++i) {
            BpMenuItem it;
            it.kind = BP_CALL;
            it.cat = BC_FUNCTIONS;
            it.index = i;
            it.label = "Call " + g_bp.fns[i].name;
            it.help = kind_info(BP_CALL)->help;
            it.words = "function run";
            out.push_back(it);
        }
    }
    if (g.projLoaded && !own) {
        BpMenuItem fresh;
        fresh.kind = BP_USE;
        fresh.cat = BC_MYNODES;
        fresh.special = 2;
        fresh.label = "New Node";
        fresh.help = "Makes an empty node of your own. Open it and put other nodes inside. You can also pick nodes you already have and press Collapse Into One Node.";
        fresh.words = "custom create macro reuse mine";
        out.push_back(fresh);
    }
    if (g.projLoaded)
        for (const std::string& name : own_node_names()) {
            if (own && eq_i(name, stem_of(g_bp.path))) continue;
            BpMenuItem it;
            it.kind = BP_USE;
            it.cat = BC_MYNODES;
            it.name = name;
            it.label = name;
            it.help = kind_info(BP_USE)->help;
            it.words = "custom mine";
            out.push_back(it);
        }
    return out;
}

/* Lower is better; -1 does not match. Every word typed has to be somewhere. */
static int menu_rank(const BpMenuItem& it, const std::string& q) {
    std::string label = lower_copy(it.label), words = lower_copy(it.words), cat = lower_copy(kBpCats[it.cat].name);
    if (label.compare(0, q.size(), q) == 0) return 0;
    if (label.find(" " + q) != std::string::npos || label.find("(" + q) != std::string::npos) return 1;
    if ((" " + words).find(" " + q) != std::string::npos) return 2;
    if (label.find(q) != std::string::npos) return 3;
    std::istringstream in(q);
    std::string w;
    bool any = false;
    while (in >> w) {
        any = true;
        if ((label + " " + words + " " + cat).find(w) == std::string::npos) return -1;
    }
    return any ? 4 : -1;
}

/* Fills the menu; returns how many rows. cat -1: the list of groups. */
extern "C" int engine_bp_menu_build(const char* query, int cat, int wire_node, int wire_pin) {
    if (!g_bp.open) { g_bpMenu.clear(); return 0; }
    std::string q = trim_copy(lower_copy(query ? query : ""));
    static double built = 0.0;
    double now = engine_now_ms();
    std::string key = q + "|" + std::to_string(cat) + "|" + std::to_string(wire_node) + "," + std::to_string(wire_pin) + "|"
                    + std::to_string(g_bp.edit_fn) + "|" + std::to_string(g_bp.vars.size()) + "," + std::to_string(g_bp.fns.size()) + "|" + g_bp.path;
    if (key == g_bpMenuKey && now - built < 1000.0) return (int)g_bpMenu.size();
    g_bpMenuKey = key;
    built = now;
    g_bpMenuWireNode = wire_node;
    g_bpMenuWirePin = wire_pin;
    g_bpMenu.clear();
    std::vector<BpMenuItem> items = menu_items();
    if (wire_node >= 0)
        items.erase(std::remove_if(items.begin(), items.end(), [](const BpMenuItem& it) { return menu_fit(menu_probe(it)) < 0; }), items.end());
    auto add = [&](const BpMenuItem& it) {
        BpMenuRow r;
        r.type = 1;
        r.cat = it.cat;
        r.item = it;
        g_bpMenu.push_back(r);
    };
    if (!q.empty()) {
        std::vector<std::pair<int, const BpMenuItem*>> hit;
        for (const BpMenuItem& it : items) {
            int r = menu_rank(it, q);
            if (r >= 0) hit.push_back({ r, &it });
        }
        std::stable_sort(hit.begin(), hit.end(), [](const std::pair<int, const BpMenuItem*>& a, const std::pair<int, const BpMenuItem*>& b) { return a.first < b.first; });
        for (auto& h : hit) add(*h.second);
        return (int)g_bpMenu.size();
    }
    if (cat < 0 && items.size() > 14) {
        for (int c = 0; c < kBpCatCount; ++c) {
            BpMenuRow r;
            r.cat = c;
            /* A group shows what is in it. */
            for (const BpMenuItem& it : items)
                if (it.cat == c) {
                    r.item.help += (r.count ? ", " : "") + it.label;
                    ++r.count;
                }
            if (r.count) g_bpMenu.push_back(r);
        }
        return (int)g_bpMenu.size();
    }
    if (cat >= 0) {
        BpMenuRow r;
        r.type = 2;
        r.cat = cat;
        g_bpMenu.push_back(r);
    }
    for (const BpMenuItem& it : items) if (cat < 0 || it.cat == cat) add(it);
    return (int)g_bpMenu.size();
}

static const BpMenuRow* menu_row(int i) { return i >= 0 && i < (int)g_bpMenu.size() ? &g_bpMenu[i] : nullptr; }

extern "C" int engine_bp_menu_type(int i) { const BpMenuRow* r = menu_row(i); return r ? r->type : -1; }
extern "C" int engine_bp_menu_cat(int i) { const BpMenuRow* r = menu_row(i); return r ? r->cat : -1; }
extern "C" int engine_bp_menu_count(int i) { const BpMenuRow* r = menu_row(i); return r ? r->count : 0; }
extern "C" const char* engine_bp_menu_label(int i) {
    const BpMenuRow* r = menu_row(i);
    g_bpRet = !r ? "" : r->type == 1 ? r->item.label : r->type == 2 ? "<  All groups" : kBpCats[r->cat].name;
    return g_bpRet.c_str();
}
extern "C" const char* engine_bp_menu_help(int i) {
    const BpMenuRow* r = menu_row(i);
    g_bpRet = !r ? "" : r->type == 2 ? "Back to all the groups. Esc does the same." : r->item.help;
    return g_bpRet.c_str();
}
extern "C" const char* engine_bp_cat_name(int c) { return c >= 0 && c < kBpCatCount ? kBpCats[c].name : ""; }
extern "C" int engine_bp_cat_color(int c) {
    if (c < 0 || c >= kBpCatCount) return 0x828EB0;
    return (kBpCats[c].r << 16) | (kBpCats[c].g << 8) | kBpCats[c].b;
}

static std::string new_own_node(const std::string& wanted);

static int add_own_node(const std::string& name, int x, int y) {
    std::vector<OwnPin> pins;
    if (!own_node_pins(name, pins)) return -1;
    int i = engine_bp_add_node(BP_USE, x, y);
    if (i < 0) return -1;
    g_bp.nodes[i].name = name;
    g_bp.nodes[i].text = own_text(pins);
    return i;
}

/* Adds the node of row i at (x, y) and joins the dragged wire to it. On Start
   and Every Frame exist once: those come back as they are. */
extern "C" int engine_bp_menu_pick(int i, int x, int y) {
    const BpMenuRow* r = menu_row(i);
    if (!g_bp.open || !r || r->type != 1) return -1;
    BpMenuItem it = r->item;
    g_bpMenuKey.clear();
    int n = -1;
    if (it.special == 1) {
        int v = engine_bp_add_var(BP_FLOAT);
        if (v >= 0) n = engine_bp_add_get(v, x, y);
    } else if (it.special == 2) {
        std::string made = new_own_node("My Node");
        if (!made.empty()) n = add_own_node(made, x, y);
    } else if (it.kind == BP_GETVAR) n = engine_bp_add_get(it.index, x, y);
    else if (it.kind == BP_SETVAR) n = engine_bp_add_set(it.index, x, y);
    else if (it.kind == BP_CALL) n = it.index < (int)g_bp.fns.size() ? engine_bp_add_call(g_bp.fns[it.index].name.c_str(), x, y) : -1;
    else if (it.kind == BP_USE) n = add_own_node(it.name, x, y);
    else if ((it.kind == BP_INIT || it.kind == BP_UPDATE) && find_kind(g_bp, it.kind) >= 0) return find_kind(g_bp, it.kind);
    else n = engine_bp_add_node(it.kind, x, y);
    if (n < 0 || g_bpMenuWireNode < 0) return n;
    if (it.kind == BP_REROUTE) g_bp.nodes[n].op = menu_probe(it).op;
    int pin = menu_fit(g_bp.nodes[n]);
    if (pin < 0) return n;
    /* The pin lands where the wire was let go. */
    BpNode& node = g_bp.nodes[n];
    node.y = y - pin_y_of(node, pin);
    if (pin_info(node, pin).dir == 1) node.x = x - (node.kind == BP_REROUTE ? 20 : kTidyW);
    engine_bp_add_link(g_bpMenuWireNode, g_bpMenuWirePin, n, pin);
    return n;
}
