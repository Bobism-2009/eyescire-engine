// =============================================================================
// Game UI layout: anchors, panel layouts (row / column / grid) and scrolling.
//
// UI is authored on a 1280x720 design canvas. The screen shows a canvas that
// scales evenly with the screen's height (always 720 units tall), so a
// screen that is not 16:9 is wider or narrower than 1280 units. Anchors say where that
// room goes for each element, relative to its parent (or the screen):
//   uiAnchorX: 0 left, 1 center, 2 right, 3 stretch (grows with the parent)
//   uiAnchorY: 0 top, 1 middle, 2 bottom, 3 stretch
//   -1 = not set yet: worked out once from where the element sits (older
//   scenes, new elements).
// A panel with uiLayout 1 row / 2 column / 3 grid places its children
// itself (uiGap between them, uiPad inside its edges, uiLayAlign 0 start /
// 1 center / 2 end, uiCols for a grid, uiFill stretches them across). A
// panel with uiScroll clips its children and scrolls them with the wheel.
//
// Rects here are in canvas units of the screen's canvas: x from the left
// edge of the view (0..view width), not of the 1280x720 design. At 16:9 the
// two are the same. Scene fields 218..226.
// =============================================================================

namespace {

struct UiR {
    float x = 0, y = 0, w = 0, h = 0;
    float cx = -1e6f, cy = -1e6f, cw = 2e6f, ch = 2e6f;   /* clip */
    bool clipped = false;
    bool laid = false;      /* placed by its parent's layout */
    int state = 0;          /* 0 not yet, 1 working, 2 done */
    float op = 1.f;         /* opacity from show / hide animations and tweens (ui_behave.inl) */
    float sc = 1.f;         /* scale from them */
};
static void ui_motion_apply();
static std::vector<UiR> g_uiR;
static float g_uiVW = 1280.f, g_uiVH = 720.f;   /* the screen's canvas, in canvas units */
static const float kUiDW = 1280.f, kUiDH = 720.f;

static bool ui_kind(const Entity& e) {
    const std::string& k = e.kind;
    if (k == "sprite2d" || k == "label" || k == "ui_label") return true;
    static const char* w[] = { "panel", "button", "checkbox", "toggle", "slider", "bar", "field", "dropdown", "tabs",
                                "slot", "radial" };
    for (const char* n : w)
        if (k == n || k == std::string("ui_") + n) return true;
    return false;
}

static bool ui_slot(int s) { return active_slot(s) && ui_kind(g.entities[s]); }

static bool ui_shown(int s) {
    int guard = 0;
    while (active_slot(s) && guard++ < 64) {
        if (!g.entities[s].visible) return false;
        s = g.entities[s].parentSlot;
    }
    return true;
}

/* Where an element sits in its parent, when no anchor was chosen yet. */
static void ui_infer_anchor(Entity& e, float px, float py, float pw, float ph) {
    auto pick = [](float a, float len, float plen) {
        if (plen <= 1.f) return 1;
        if (len >= plen * 0.9f) return 3;
        float t = (a + len * 0.5f) / plen;
        return t < 1.f / 3.f ? 0 : t > 2.f / 3.f ? 2 : 1;
    };
    if (e.uiAnchorX < 0) e.uiAnchorX = pick((float)e.x - px, (float)e.w, pw);
    if (e.uiAnchorY < 0) e.uiAnchorY = pick((float)e.y - py, (float)e.h, ph);
}

/* One axis: design start a / size n inside design parent [P, P+PL], into
   the resolved parent [Q, Q+QL]. */
static void ui_anchor_axis(int anchor, float a, float n, float P, float PL, float Q, float QL, float& oa, float& on) {
    float d = QL - PL;
    oa = Q + (a - P);
    on = n;
    if (anchor == 1) oa += d * 0.5f;
    else if (anchor == 2) oa += d;
    else if (anchor == 3) on = std::max(0.f, n + d);
}

static void ui_resolve(int s);

static void ui_clip_from_parent(int s, int p) {
    UiR& r = g_uiR[s];
    const UiR& pr = g_uiR[p];
    r.clipped = pr.clipped;
    r.cx = pr.cx; r.cy = pr.cy; r.cw = pr.cw; r.ch = pr.ch;
    if (g.entities[p].uiScroll) {
        float x0 = std::max(r.cx, pr.x), y0 = std::max(r.cy, pr.y);
        float x1 = std::min(r.cx + r.cw, pr.x + pr.w), y1 = std::min(r.cy + r.ch, pr.y + pr.h);
        r.cx = x0; r.cy = y0; r.cw = std::max(0.f, x1 - x0); r.ch = std::max(0.f, y1 - y0);
        r.clipped = true;
    }
}

/* Children of panel p, in paint order (depth, then creation). */
static void ui_children(int p, std::vector<int>& out) {
    out.clear();
    for (int c = 0; c < (int)g.entities.size(); ++c)
        if (ui_slot(c) && g.entities[c].parentSlot == p) out.push_back(c);
    std::stable_sort(out.begin(), out.end(), [](int a, int b) { return g.entities[a].z < g.entities[b].z; });
}

/* Place the children of a panel that has a layout. */
static void ui_layout_children(int p) {
    Entity& P = g.entities[p];
    const UiR& pr = g_uiR[p];
    std::vector<int> kids;
    ui_children(p, kids);
    float pad = (float)P.uiPad, gap = (float)P.uiGap;
    float ix = pr.x + pad, iy = pr.y + pad;
    float iw = std::max(0.f, pr.w - pad * 2), ih = std::max(0.f, pr.h - pad * 2);
    std::vector<int> vis;
    for (int c : kids) if (g.entities[c].visible) vis.push_back(c);
    int align = std::clamp(P.uiLayAlign, 0, 2);
    auto place_cross = [&](float start, float avail, float n) {
        return align == 0 ? start : align == 1 ? start + (avail - n) * 0.5f : start + avail - n;
    };
    struct Box { float x, y, w, h; };
    std::vector<Box> boxes(vis.size());
    if (P.uiLayout == 1 || P.uiLayout == 2) {
        bool row = P.uiLayout == 1;
        float total = 0;
        for (size_t i = 0; i < vis.size(); ++i) {
            const Entity& c = g.entities[vis[i]];
            total += (float)(row ? c.w : c.h) + (i ? gap : 0.f);
        }
        float mainAvail = row ? iw : ih;
        float cur = (row ? ix : iy);
        if (!P.uiScroll && total < mainAvail) cur += align == 0 ? 0.f : align == 1 ? (mainAvail - total) * 0.5f : mainAvail - total;
        for (size_t i = 0; i < vis.size(); ++i) {
            const Entity& c = g.entities[vis[i]];
            Box b;
            if (row) {
                b.w = (float)c.w;
                b.h = P.uiFill ? ih : (float)c.h;
                b.x = cur;
                b.y = place_cross(iy, ih, b.h);
                cur += b.w + gap;
            } else {
                b.h = (float)c.h;
                b.w = P.uiFill ? iw : (float)c.w;
                b.y = cur;
                b.x = place_cross(ix, iw, b.w);
                cur += b.h + gap;
            }
            boxes[i] = b;
        }
    } else {
        int cols = std::max(1, P.uiCols);
        float cellW = (iw - gap * (cols - 1)) / cols;
        float y = iy;
        for (size_t i0 = 0; i0 < vis.size(); i0 += cols) {
            float rowH = 0;
            for (size_t i = i0; i < std::min(vis.size(), i0 + cols); ++i) rowH = std::max(rowH, (float)g.entities[vis[i]].h);
            for (size_t i = i0; i < std::min(vis.size(), i0 + cols); ++i) {
                const Entity& c = g.entities[vis[i]];
                int col = (int)(i - i0);
                Box b;
                b.w = P.uiFill ? cellW : std::min((float)c.w, std::max(cellW, 1.f));
                b.h = (float)c.h;
                float cx0 = ix + col * (cellW + gap);
                b.x = place_cross(cx0, cellW, b.w);
                b.y = y;
                boxes[i] = b;
            }
            y += rowH + gap;
        }
    }
    for (size_t i = 0; i < vis.size(); ++i) {
        UiR& r = g_uiR[vis[i]];
        r.x = boxes[i].x - P.uiScrollX;
        r.y = boxes[i].y - P.uiScrollY;
        r.w = boxes[i].w;
        r.h = boxes[i].h;
        r.laid = true;
        ui_clip_from_parent(vis[i], p);
        r.state = 2;
    }
    /* hidden children keep their own place (nothing to draw) */
    for (int c : kids) {
        if (g.entities[c].visible) continue;
        UiR& r = g_uiR[c];
        r.x = (float)g.entities[c].x; r.y = (float)g.entities[c].y;
        r.w = (float)g.entities[c].w; r.h = (float)g.entities[c].h;
        r.laid = true;
        ui_clip_from_parent(c, p);
        r.state = 2;
    }
}

static void ui_resolve(int s) {
    UiR& r = g_uiR[s];
    if (r.state == 2) return;
    if (r.state == 1) {   /* a loop in the parents: keep the design rect */
        Entity& e = g.entities[s];
        r.x = (float)e.x; r.y = (float)e.y; r.w = (float)e.w; r.h = (float)e.h;
        r.state = 2;
        return;
    }
    r.state = 1;
    Entity& e = g.entities[s];
    int p = e.parentSlot;
    float PX = 0, PY = 0, PW = kUiDW, PH = kUiDH;      /* parent, as designed */
    float QX = 0, QY = 0, QW = g_uiVW, QH = g_uiVH;    /* parent, on screen */
    if (ui_slot(p) && p != s) {
        ui_resolve(p);
        const Entity& pe = g.entities[p];
        if (pe.uiLayout != 0) {
            ui_layout_children(p);
            if (g_uiR[s].state == 2) return;
        }
        const UiR& pr = g_uiR[p];
        PX = (float)pe.x; PY = (float)pe.y; PW = (float)pe.w; PH = (float)pe.h;
        QX = pr.x - pe.uiScrollX; QY = pr.y - pe.uiScrollY; QW = pr.w; QH = pr.h;
        ui_clip_from_parent(s, p);
    } else {
        r.clipped = false;
        r.cx = -1e6f; r.cy = -1e6f; r.cw = 2e6f; r.ch = 2e6f;
    }
    if (e.uiAnchorX < 0 || e.uiAnchorY < 0) ui_infer_anchor(e, PX, PY, PW, PH);
    UiR& rr = g_uiR[s];
    ui_anchor_axis(e.uiAnchorX, (float)e.x, (float)e.w, PX, PW, QX, QW, rr.x, rr.w);
    ui_anchor_axis(e.uiAnchorY, (float)e.y, (float)e.h, PY, PH, QY, QH, rr.y, rr.h);
    rr.laid = false;
    rr.state = 2;
}

/* How far a scroll panel's children reach past its inside (canvas units). */
static void ui_scroll_limits(int p, float& maxX, float& maxY) {
    const Entity& P = g.entities[p];
    const UiR& pr = g_uiR[p];
    float pad = P.uiLayout ? (float)P.uiPad : 0.f;
    float right = pr.x, bottom = pr.y;
    for (int c = 0; c < (int)g.entities.size(); ++c) {
        if (!ui_slot(c) || g.entities[c].parentSlot != p || !g.entities[c].visible) continue;
        const UiR& r = g_uiR[c];
        right = std::max(right, r.x + r.w + P.uiScrollX);
        bottom = std::max(bottom, r.y + r.h + P.uiScrollY);
    }
    maxX = std::max(0.f, right + pad - (pr.x + pr.w));
    maxY = std::max(0.f, bottom + pad - (pr.y + pr.h));
}

static void ui_layout_all() {
    g_uiR.assign(g.entities.size(), UiR{});
    for (int s = 0; s < (int)g.entities.size(); ++s)
        if (ui_slot(s)) ui_resolve(s);
    /* keep scrolling inside what there is to see */
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (!ui_slot(s) || !g.entities[s].uiScroll) continue;
        Entity& e = g.entities[s];
        float mx, my;
        ui_scroll_limits(s, mx, my);
        float nx = std::clamp(e.uiScrollX, 0.f, mx), ny = std::clamp(e.uiScrollY, 0.f, my);
        if (nx != e.uiScrollX || ny != e.uiScrollY) {
            e.uiScrollX = nx;
            e.uiScrollY = ny;
            g_uiR.assign(g.entities.size(), UiR{});
            for (int t = 0; t < (int)g.entities.size(); ++t)
                if (ui_slot(t)) ui_resolve(t);
        }
    }
    ui_motion_apply();
}

static int* ui_layout_field(int s, int which, int* lo, int* hi) {
    if (!active_slot(s)) return nullptr;
    Entity& e = g.entities[s];
    struct F { int Entity::*m; int lo, hi; };
    static const F f[] = {
        { &Entity::uiAnchorX, -1, 3 }, { &Entity::uiAnchorY, -1, 3 }, { &Entity::uiLayout, 0, 3 },
        { &Entity::uiGap, 0, 400 },    { &Entity::uiPad, 0, 400 },    { &Entity::uiLayAlign, 0, 2 },
        { &Entity::uiCols, 1, 32 },    { &Entity::uiFill, 0, 1 },     { &Entity::uiScroll, 0, 1 },
    };
    if (which < 0 || which >= (int)(sizeof(f) / sizeof(f[0]))) return nullptr;
    if (lo) *lo = f[which].lo;
    if (hi) *hi = f[which].hi;
    return &(e.*(f[which].m));
}

}  // namespace

/* The view the UI is shown in (screen px): the canvas scales evenly with
   the view's height (720 canvas units tall), and everything is laid out
   again. Returns the scale in thousandths. */
extern "C" int engine_ui_set_view(int pw, int ph) {
    if (pw < 1) pw = 1;
    if (ph < 1) ph = 1;
    /* scale with the screen's height: text keeps its size, wider screens get
       more room across and narrower ones less */
    float s = ph / kUiDH;
    if (s < 1e-4f) s = 1e-4f;
    g_uiVW = pw / s;
    g_uiVH = ph / s;
    ui_layout_all();
    return (int)std::lround(s * 1000.f);
}
extern "C" void engine_ui_relayout() { ui_layout_all(); }
/* Screen canvas size: 0 width, 1 height (canvas units). */
extern "C" float engine_ui_view(int which) { return which == 0 ? g_uiVW : g_uiVH; }
/* An element's rect on the screen canvas: 0 x, 1 y, 2 w, 3 h; its clip
   4 x, 5 y, 6 w, 7 h; 8 = 1 when its parent's layout places it, 9 = 1 when
   it is clipped by a scroll panel; 10 its opacity and 11 its scale from
   animations (ui_behave.inl). */
extern "C" float engine_ui_rect(int s, int which) {
    if (!active_slot(s)) return 0.f;
    if (g_uiR.size() != g.entities.size()) ui_layout_all();
    const Entity& e = g.entities[s];
    const UiR& r = g_uiR[s];
    if (r.state != 2) {
        switch (which) {
        case 0: return (float)e.x; case 1: return (float)e.y;
        case 2: return (float)e.w; case 3: return (float)e.h;
        case 4: case 5: return -1e6f; case 6: case 7: return 2e6f;
        case 10: case 11: return 1.f;
        default: return 0.f;
        }
    }
    switch (which) {
    case 0: return r.x; case 1: return r.y; case 2: return r.w; case 3: return r.h;
    case 4: return r.cx; case 5: return r.cy; case 6: return r.cw; case 7: return r.ch;
    case 8: return r.laid ? 1.f : 0.f;
    case 9: return r.clipped ? 1.f : 0.f;
    case 10: return r.op;
    case 11: return r.sc;
    default: return 0.f;
    }
}

/* which: 0 anchor x, 1 anchor y, 2 layout, 3 gap, 4 padding, 5 align,
   6 columns, 7 fill, 8 scroll. */
extern "C" int engine_entity_ui_layout(int s, int which) {
    int* f = ui_layout_field(s, which, nullptr, nullptr);
    return f ? *f : 0;
}
extern "C" void engine_entity_set_ui_layout(int s, int which, int v) {
    int lo = 0, hi = 0;
    int* f = ui_layout_field(s, which, &lo, &hi);
    if (!f) return;
    *f = std::clamp(v, lo, hi);
    ui_layout_all();
}
/* Scrolling: axis 0 x, 1 y (canvas units). */
extern "C" float engine_ui_scroll(int s, int axis) {
    if (!active_slot(s)) return 0.f;
    return axis == 0 ? g.entities[s].uiScrollX : g.entities[s].uiScrollY;
}
extern "C" void engine_ui_set_scroll(int s, int axis, float v) {
    if (!active_slot(s)) return;
    if (axis == 0) g.entities[s].uiScrollX = std::max(0.f, v);
    else g.entities[s].uiScrollY = std::max(0.f, v);
    ui_layout_all();
}
/* How far a scroll panel can scroll: axis 0 x, 1 y. */
extern "C" float engine_ui_scroll_max(int s, int axis) {
    if (!ui_slot(s)) return 0.f;
    if (g_uiR.size() != g.entities.size()) ui_layout_all();
    float mx, my;
    ui_scroll_limits(s, mx, my);
    return axis == 0 ? mx : my;
}
/* The wheel turned over canvas point (x, y): scroll the top scroll panel
   there (rows scroll sideways). Returns its slot, or -1. */
extern "C" int engine_ui_scroll_at(float x, float y, int notches) {
    if (g_uiR.size() != g.entities.size()) ui_layout_all();
    int best = -1;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (!ui_slot(s) || !g.entities[s].uiScroll || !ui_shown(s)) continue;
        const UiR& r = g_uiR[s];
        if (x < r.x || y < r.y || x >= r.x + r.w || y >= r.y + r.h) continue;
        if (r.clipped && (x < r.cx || y < r.cy || x >= r.cx + r.cw || y >= r.cy + r.ch)) continue;
        if (best < 0 || g.entities[s].z >= g.entities[best].z) best = s;
    }
    if (best < 0) return -1;
    Entity& e = g.entities[best];
    float mx, my;
    ui_scroll_limits(best, mx, my);
    float step = 48.f * (float)-notches;
    if (e.uiLayout == 1 || (my <= 0.f && mx > 0.f)) e.uiScrollX = std::clamp(e.uiScrollX + step, 0.f, mx);
    else e.uiScrollY = std::clamp(e.uiScrollY + step, 0.f, my);
    ui_layout_all();
    return best;
}
