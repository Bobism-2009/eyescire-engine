// =============================================================================
// Tidy: lays a graph out so it reads left to right. Each run of steps is one
// straight row. What a step reads sits below and left of it. The second way
// out of a node gets a row of its own underneath. Wires that would run behind
// a node are led round it. Included by blueprint_tools.inl in its namespace.
// =============================================================================

const int kTidyW = 220, kTidyHead = 32, kTidyRow = 28;
const int kTidyCol = 300, kTidyGap = 36, kTidyBand = 90;

int node_h_of(const BpNode& n) {
    if (n.kind == BP_REROUTE) return 20;
    int in = 0, out = 0;
    for (int p = 0, c = pin_count_of(n); p < c; ++p) (pin_info(n, p).dir ? out : in)++;
    return kTidyHead + std::max(1, std::max(in, out)) * kTidyRow;
}

/* Middle of a pin, down from the top of its node. */
int pin_y_of(const BpNode& n, int pin) {
    if (n.kind == BP_REROUTE) return 10;
    int dir = pin_info(n, pin).dir, row = 0;
    for (int p = 0; p < pin; ++p) if (pin_info(n, p).dir == dir) ++row;
    return kTidyHead + row * kTidyRow + kTidyRow / 2;
}

/* What sits in each comment, by the corner of the node. */
using TidyNotes = std::vector<std::pair<int, std::vector<int>>>;

TidyNotes notes_now() {
    TidyNotes out;
    for (int c = 0; c < (int)g_bp.nodes.size(); ++c) {
        const BpNode& n = g_bp.nodes[c];
        if (n.kind != BP_COMMENT) continue;
        std::vector<int> in;
        for (int i = 0; i < (int)g_bp.nodes.size(); ++i) {
            const BpNode& m = g_bp.nodes[i];
            if (m.kind != BP_COMMENT && m.x >= n.x && m.y >= n.y && m.x < n.x + std::max(120.f, n.a) && m.y < n.y + std::max(80.f, n.b))
                in.push_back(i);
        }
        out.push_back({ c, in });
    }
    return out;
}

/* Draws a comment round what it holds. */
void fit_note(const std::pair<int, std::vector<int>>& note) {
    if (note.second.empty()) return;
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30);
    for (int i : note.second) {
        const BpNode& n = g_bp.nodes[i];
        x0 = std::min(x0, n.x);
        y0 = std::min(y0, n.y);
        x1 = std::max(x1, n.x + kTidyW);
        y1 = std::max(y1, n.y + node_h_of(n));
    }
    BpNode& c = g_bp.nodes[note.first];
    c.x = x0 - 24;
    c.y = y0 - 24 - kTidyHead;
    c.a = (float)(x1 - x0 + 48);
    c.b = (float)(y1 - y0 + 48 + kTidyHead);
}

struct Tidy {
    std::vector<BpNode>& N;
    std::vector<BpLink>& L;
    std::vector<char> in, done;
    std::map<int, int> low;   /* lowest used y of each column */
    std::vector<int> col;
    int base = 0;

    Tidy(BpDoc& d) : N(d.nodes), L(d.links) {}

    int bottom(int c) const {
        auto it = low.find(c);
        return it == low.end() ? base : std::max(base, it->second);
    }
    int all_bottom() const {
        int b = base;
        for (auto& kv : low) b = std::max(b, kv.second);
        return b;
    }
    void put(int i, int c, int y) {
        N[i].x = c * kTidyCol;
        N[i].y = y;
        col[i] = c;
        done[i] = 1;
        int& l = low[c];
        l = std::max(l, y + node_h_of(N[i]) + kTidyGap);
    }
    int source(int node, int pin, int* from_pin = nullptr) const {
        for (const BpLink& k : L)
            if (k.to_node == node && k.to_pin == pin) {
                if (from_pin) *from_pin = k.from_pin;
                return k.from_node;
            }
        return -1;
    }
    std::vector<int> ways_out(int node) const {
        std::vector<int> out;
        for (int p = 0, c = pin_count_of(N[node]); p < c; ++p) {
            PinInfo pi = pin_info(N[node], p);
            if (!pi.ok || pi.dir != 1 || pi.type != BP_EXEC) continue;
            for (const BpLink& k : L)
                if (k.from_node == node && k.from_pin == p && in[k.to_node]) out.push_back(k.to_node);
        }
        return out;
    }
    /* A node without a place that ends up in `end` through others like it. */
    bool read_by(int from, int end, int depth) const {
        if (from == end) return true;
        if (depth > 12) return false;
        for (const BpLink& k : L)
            if (k.from_node == from && in[k.to_node] && (k.to_node == end || done[k.to_node] || !has_exec_any(N[k.to_node])) && read_by(k.to_node, end, depth + 1)) return true;
        return false;
    }
    void feeders(int node, int c, int y, int depth) {
        if (depth > 40) return;
        for (int p = 0, n = pin_count_of(N[node]); p < n; ++p) {
            PinInfo pi = pin_info(N[node], p);
            if (!pi.ok || pi.dir != 0 || pi.type == BP_EXEC) continue;
            int s = source(node, p);
            if (s < 0 || !in[s] || done[s] || has_exec_any(N[s])) continue;
            /* Left of everything that reads it. A reader without a place yet
               brings this one along when it gets its own. */
            int left = c - 1;
            bool later = false;
            for (const BpLink& k : L) {
                if (k.from_node != s || k.to_node == s || k.to_node == node || !in[k.to_node]) continue;
                if (done[k.to_node]) left = std::min(left, col[k.to_node] - 1);
                else if (!has_exec_any(N[k.to_node]) && read_by(k.to_node, node, 0)) later = true;
            }
            if (later) continue;
            int at = std::max(y, bottom(left));
            put(s, left, at);
            feeders(s, left, at, depth + 1);
        }
    }
    void lane(int first, int c, int y, int depth) {
        std::vector<int> row;
        for (int at = first; at >= 0 && !done[at];) {
            row.push_back(at);
            done[at] = 1;
            std::vector<int> w = ways_out(at);
            at = w.empty() ? -1 : w[0];
        }
        if (row.empty()) return;
        for (size_t k = 0; k < row.size(); ++k) y = std::max(y, bottom(c + (int)k));
        for (size_t k = 0; k < row.size(); ++k) put(row[k], c + (int)k, y);
        for (size_t k = 0; k < row.size(); ++k) {
            int under = y + node_h_of(N[row[k]]) / 2;
            feeders(row[k], c + (int)k, under, 0);
        }
        if (depth > 200) return;
        for (size_t k = row.size(); k-- > 0;) {
            std::vector<int> w = ways_out(row[k]);
            for (size_t b = 1; b < w.size(); ++b) lane(w[b], c + (int)k + 1, y + 60, depth + 1);
        }
    }

    struct Box { int x0, y0, x1, y1; };
    bool blocked(const std::vector<Box>& boxes, double x0, double y0, double x1, double y1) const {
        double dx = std::max(32.0, std::fabs(x1 - x0) / 2);
        for (int k = 1; k < 48; ++k) {
            double t = k / 48.0, u = 1 - t;
            double x = u * u * u * x0 + 3 * u * u * t * (x0 + dx) + 3 * u * t * t * (x1 - dx) + t * t * t * x1;
            double y = u * u * u * y0 + 3 * u * u * t * y0 + 3 * u * t * t * y1 + t * t * t * y1;
            for (const Box& b : boxes)
                if (x > b.x0 + 2 && x < b.x1 - 2 && y > b.y0 - 4 && y < b.y1 + 4) return true;
        }
        return false;
    }

    /* Leads a wire that would run behind nodes along a free height instead. */
    void lead_round() {
        std::vector<Box> boxes;
        for (size_t i = 0; i < N.size(); ++i)
            if (in[i] && N[i].kind != BP_COMMENT)
                boxes.push_back({ N[i].x, N[i].y, N[i].x + kTidyW, N[i].y + node_h_of(N[i]) });
        std::vector<BpLink> todo = L;
        std::sort(todo.begin(), todo.end(), [&](const BpLink& a, const BpLink& b) {
            return N[a.to_node].x - N[a.from_node].x < N[b.to_node].x - N[b.from_node].x;
        });
        struct Used { int y, x0, x1, node, pin; };
        std::vector<Used> used;
        for (const BpLink& k : todo) {
            if (!in[k.from_node] || !in[k.to_node] || N.size() > 500) continue;
            int cs = col[k.from_node], ct = col[k.to_node];
            if (ct - cs < 2) continue;
            int ys = N[k.from_node].y + pin_y_of(N[k.from_node], k.from_pin);
            int yt = N[k.to_node].y + pin_y_of(N[k.to_node], k.to_pin);
            if (!blocked(boxes, N[k.from_node].x + kTidyW, ys, N[k.to_node].x, yt)) continue;
            int xa = (cs + 1) * kTidyCol - 34, xb = (ct - 1) * kTidyCol + kTidyW + 14;
            std::vector<int> tries = { ys, yt };
            for (const Box& b : boxes)
                if (b.x1 > xa && b.x0 < xb)
                    for (int s = 0; s < 6; ++s) {
                        tries.push_back(b.y0 - 14 - s * 14);
                        tries.push_back(b.y1 + 14 + s * 14);
                    }
            int best = 1 << 30, by = 0;
            for (int y : tries) {
                bool ok = true;
                for (const Box& b : boxes) if (b.x1 > xa && b.x0 < xb && y > b.y0 - 10 && y < b.y1 + 10) ok = false;
                for (const Used& u : used)
                    if (u.x1 > xa && u.x0 < xb && std::abs(u.y - y) < 13 && !(u.node == k.from_node && u.pin == k.from_pin)) ok = false;
                int cost = std::abs(y - ys) + std::abs(y - yt);
                if (ok && cost < best) { best = cost; by = y; }
            }
            if (best == 1 << 30) continue;
            used.push_back({ by, xa, xb, k.from_node, k.from_pin });
            int type = pin_info(N[k.from_node], k.from_pin).type;
            auto bend = [&](int x) {
                BpNode r;
                r.kind = BP_REROUTE;
                r.op = type;
                r.x = x;
                r.y = by - 10;
                N.push_back(r);
                in.push_back(1);
                done.push_back(1);
                col.push_back(0);
                return (int)N.size() - 1;
            };
            int a = bend(xa), b = bend(xb);
            for (BpLink& real : L)
                if (real.to_node == k.to_node && real.to_pin == k.to_pin) {
                    real.from_node = b;
                    real.from_pin = 1;
                }
            L.push_back({ k.from_node, k.from_pin, a, 0 });
            L.push_back({ a, 1, b, 0 });
        }
    }
};

/* Lays out the graph on show, or only its picked nodes. notes: what each
   comment holds; it is drawn round them again afterwards. */
void tidy_graph(bool picked, TidyNotes notes) {
    auto& N = g_bp.nodes;
    auto& L = g_bp.links;
    std::vector<char> in(N.size(), 0);
    int ox = 40, oy = 40;
    if (picked) {
        ox = oy = 1 << 30;
        for (size_t i = 0; i < N.size(); ++i)
            if (N[i].sel && N[i].kind != BP_COMMENT) {
                in[i] = 1;
                ox = std::min(ox, N[i].x);
                oy = std::min(oy, N[i].y);
            }
        if (ox == 1 << 30) return;
    } else for (size_t i = 0; i < N.size(); ++i) in[i] = N[i].kind != BP_COMMENT;

    /* Bends go: the new layout makes its own. One that leads nowhere stays. */
    for (int i = (int)N.size() - 1; i >= 0; --i) {
        if (N[i].kind != BP_REROUTE || !in[i]) continue;
        int src = -1, sp = 0;
        bool leads = false;
        for (const BpLink& k : L) {
            if (k.to_node == i) { src = k.from_node; sp = k.from_pin; }
            if (k.from_node == i) leads = true;
        }
        if (src < 0 || !leads) continue;
        for (BpLink& k : L) if (k.from_node == i) { k.from_node = src; k.from_pin = sp; }
        erase_node_at(N, L, i);
        in.erase(in.begin() + i);
        for (auto& note : notes) {
            if (note.first > i) note.first--;
            auto& v = note.second;
            v.erase(std::remove(v.begin(), v.end(), i), v.end());
            for (int& k : v) if (k > i) --k;
        }
    }

    Tidy t(g_bp);
    t.in = in;
    t.done.assign(N.size(), 0);
    t.col.assign(N.size(), 0);
    std::vector<int> roots;
    auto rank = [&](int i) {
        int k = N[i].kind;
        return k == BP_ENTRY || k == BP_NODEIN || k == BP_INIT ? 0 : k == BP_UPDATE ? 1 : is_event_kind(k) ? 2 : has_exec_any(N[i]) ? 3 : 4;
    };
    for (int i = 0; i < (int)N.size(); ++i) {
        if (!in[i]) continue;
        bool fed = false, read = false;
        for (const BpLink& k : L) {
            if (k.to_node == i && in[k.from_node] && pin_info(N[i], k.to_pin).type == BP_EXEC) fed = true;
            if (k.from_node == i && in[k.to_node]) read = true;
        }
        if (has_exec_any(N[i]) ? !fed : !read) roots.push_back(i);
    }
    std::stable_sort(roots.begin(), roots.end(), [&](int a, int b) {
        if (rank(a) != rank(b)) return rank(a) < rank(b);
        return N[a].y != N[b].y ? N[a].y < N[b].y : N[a].x < N[b].x;
    });
    for (int i = 0; i < (int)N.size(); ++i) if (in[i]) roots.push_back(i);   /* loops have no start */
    bool first = true;
    int loose = 0;
    for (int r : roots) {
        if (t.done[r]) continue;
        bool alone = true;
        for (const BpLink& k : L) if (k.from_node == r || k.to_node == r) alone = false;
        if (alone && !first) {
            /* Things with no wires share a row, so they do not push the graph apart. */
            if (loose % 4 == 0) t.base = t.all_bottom() + kTidyBand - kTidyGap;
            t.put(r, loose % 4, t.base);
            ++loose;
            continue;
        }
        loose = 0;
        t.base = first ? 0 : t.all_bottom() + kTidyBand - kTidyGap;
        first = false;
        if (has_exec_any(N[r])) t.lane(r, 0, t.base, 0);
        else {
            t.put(r, 0, t.base);
            t.feeders(r, 0, t.base, 0);
        }
    }
    t.lead_round();

    int x0 = 1 << 30, y0 = 1 << 30;
    for (size_t i = 0; i < N.size(); ++i)
        if (t.in[i]) { x0 = std::min(x0, N[i].x); y0 = std::min(y0, N[i].y); }
    if (x0 == 1 << 30) return;
    if (!picked && !notes.empty()) oy += 48;
    for (size_t i = 0; i < N.size(); ++i)
        if (t.in[i]) { N[i].x += ox - x0; N[i].y += oy - y0; }

    int free_y = oy - 24;
    for (auto& note : notes) {
        BpNode& c = N[note.first];
        bool any = false;
        for (int i : note.second) any = any || t.in[i];
        if (any) {
            fit_note(note);
        } else if (!picked && note.second.empty()) {
            free_y -= (int)c.b + 24;
            c.x = ox - 24;
            c.y = free_y;
        }
    }
    touch();
}
