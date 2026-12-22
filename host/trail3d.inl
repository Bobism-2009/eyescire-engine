/* Trail 3D (Filament): what each trail object has laid down, and the
   ribbon, tube or beam built from it each frame.

   A trail keeps the points its object passed through (world meters) with
   the time each was laid, oldest first. A point is laid whenever the
   object has moved a little since the last one, as long as it moves at
   least the trail's minimum speed; slower, the trail stops growing and
   what is there runs out. The tail is cut exactly at the trail's life, so
   it shrinks smoothly instead of a point at a time. A jump (play starting,
   a teleport) starts a new piece rather than drawing a line across the
   scene. */

struct TrailPt {
    V3 p;
    double t;
    bool brk;   /* no segment from the point before */
};

struct TrailHist {
    std::vector<TrailPt> pts;
    V3 last = v3(0, 0, 0);
    double lastT = -1.0;
    float speed = 0.f;          /* meters per second, smoothed */
    bool emitting = false;
    int reset = 0;
    unsigned seen = 0;
};

static std::unordered_map<int, TrailHist> g_trails;
static unsigned g_trailFrame = 0;

static double trail_now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

static V3 trail_center(const Entity& e) {
    float d = (float)depth_of(e);
    return v3((e.x + e.w * 0.5f) * kUnit, -(e.y + e.h * 0.5f) * kUnit, -(e.z + d * 0.5f) * kUnit);
}

static V3 trail_axis(const Entity& e, float x, float y, float z) {
    float m[16];
    ::orient_matrix(m, e.rotX, e.rotY, e.rotDeg);
    return norm(v3(m[0] * x + m[4] * y + m[8] * z, m[1] * x + m[5] * y + m[9] * z,
                   m[2] * x + m[6] * y + m[10] * z));
}

static void trail_record(const Entity& e, TrailHist& h, double now) {
    V3 p = trail_center(e);
    if (h.reset != e.trailReset) {
        h.pts.clear();
        h.reset = e.trailReset;
        h.lastT = -1.0;
    }
    if (h.lastT < 0.0) {
        h.last = p;
        h.lastT = now;
        h.speed = 0.f;
        h.emitting = false;
    }
    double dt = now - h.lastT;
    V3 d = p - h.last;
    float dist = std::sqrt(dot(d, d));
    /* faster than 300 m/s, or 20 m in one go: a jump, not motion */
    bool jump = dist > 20.f || (dt > 0.0 && dist / (float)std::max(dt, 1e-3) > 300.f);
    if (dt > 0.0) {
        float v = jump ? 0.f : dist / (float)std::max(dt, 1e-3);
        float k = (float)std::min(1.0, dt * 12.0);
        h.speed += (v - h.speed) * k;
        if (jump) h.speed = 0.f;
    }
    float minV = e.trailMinSpeed * kUnit;
    bool emit = !jump && (minV <= 0.f || h.speed >= minV);
    if (jump) h.emitting = false;
    if (emit) {
        float step = std::clamp(e.trailWidth * kUnit * 0.25f, 0.01f, 0.06f);
        if (!h.emitting || h.pts.empty()) h.pts.push_back({ p, now, true });
        else {
            V3 g = p - h.pts.back().p;
            if (dot(g, g) > step * step) h.pts.push_back({ p, now, false });
        }
    }
    h.emitting = emit;
    if (dt > 0.0 || dist > 0.f) { h.last = p; h.lastT = now; }
    /* drop what has run out; keep the one point the tail is cut towards */
    double life = e.trailLife / 1000.0;
    size_t drop = 0;
    while (drop + 1 < h.pts.size() && now - h.pts[drop + 1].t > life) ++drop;
    if (drop) h.pts.erase(h.pts.begin(), h.pts.begin() + (long)drop);
    if (h.pts.size() == 1 && now - h.pts[0].t > life && !emit) h.pts.clear();
    if (h.pts.size() > 600) h.pts.erase(h.pts.begin(), h.pts.begin() + (long)(h.pts.size() - 600));
}

/* One row of the shape: where it is, how far along (0 head .. 1 tail). */
struct TrailRow { V3 p; float u; };

struct TrailMesh {
    std::vector<float> pos, nrm, col;
    void vert(V3 p, V3 n, const float* c, float aMul) {
        pos.insert(pos.end(), { p.x, p.y, p.z });
        nrm.insert(nrm.end(), { n.x, n.y, n.z });
        col.insert(col.end(), { c[0], c[1], c[2], c[3] * aMul });
    }
};

static void trail_shape(const Entity& e, const std::vector<TrailRow>& rows, TrailMesh& m) {
    int n = (int)rows.size();
    if (n < 2) return;
    float head[4] = { e.r / 255.f, e.g / 255.f, e.b / 255.f, std::clamp(e.a, 0, 255) / 255.f };
    float tail[4] = { e.trailEndR / 255.f, e.trailEndG / 255.f, e.trailEndB / 255.f, e.trailEndA / 255.f };
    float w0 = e.trailWidth * kUnit;
    float taper = e.trailTaper / 100.f;
    V3 up = trail_axis(e, 0, 1, 0);
    std::vector<V3> T(n), S(n), Nn(n);
    std::vector<float> W(n);
    struct C4 { float v[4]; };
    std::vector<C4> Cc(n);
    V3 prevT = v3(1, 0, 0);
    for (int i = 0; i < n; ++i) {
        V3 a = rows[i > 0 ? i - 1 : 0].p, b = rows[i + 1 < n ? i + 1 : n - 1].p;
        V3 t = b - a;
        T[i] = dot(t, t) > 1e-12f ? norm(t) : prevT;
        prevT = T[i];
        float u = std::clamp(rows[i].u, 0.f, 1.f);
        W[i] = w0 * (1.f + (taper - 1.f) * u);
        for (int k = 0; k < 4; ++k) Cc[i].v[k] = head[k] + (tail[k] - head[k]) * u;
    }
    if (e.trailShape == 2) {
        /* tube: rings round the path, the frame carried along so it does
           not twist */
        const int kSides = 8;
        V3 ref = std::fabs(T[0].y) < 0.9f ? v3(0, 1, 0) : v3(1, 0, 0);
        V3 N = norm(cross(cross(T[0], ref), T[0]));
        struct Ring { V3 v[kSides]; };
        std::vector<Ring> ring(n), rn(n);
        for (int i = 0; i < n; ++i) {
            V3 q = N - T[i] * dot(N, T[i]);
            if (dot(q, q) > 1e-8f) N = norm(q);
            V3 B = cross(T[i], N);
            for (int k = 0; k < kSides; ++k) {
                float a = 6.2831853f * k / kSides;
                V3 r = N * std::cos(a) + B * std::sin(a);
                rn[i].v[k] = r;
                ring[i].v[k] = rows[i].p + r * (W[i] * 0.5f);
            }
        }
        for (int i = 0; i + 1 < n; ++i)
            for (int k = 0; k < kSides; ++k) {
                int k2 = (k + 1) % kSides;
                const float* c0 = Cc[i].v;
                const float* c1 = Cc[i + 1].v;
                m.vert(ring[i].v[k], rn[i].v[k], c0, 1.f);
                m.vert(ring[i + 1].v[k], rn[i + 1].v[k], c1, 1.f);
                m.vert(ring[i + 1].v[k2], rn[i + 1].v[k2], c1, 1.f);
                m.vert(ring[i].v[k], rn[i].v[k], c0, 1.f);
                m.vert(ring[i + 1].v[k2], rn[i + 1].v[k2], c1, 1.f);
                m.vert(ring[i].v[k2], rn[i].v[k2], c0, 1.f);
            }
        return;
    }
    /* ribbon: three columns (edge, middle, edge), the edges fading by the
       softness */
    V3 prevS = v3(0, 1, 0);
    for (int i = 0; i < n; ++i) {
        V3 s, nn;
        if (e.trailShape == 1) {
            s = cross(T[i], up);
            nn = up;
        } else {
            V3 view = C.eye - rows[i].p;
            nn = dot(view, view) > 1e-12f ? norm(view) : v3(0, 0, 1);
            s = cross(T[i], nn);
        }
        if (dot(s, s) < 1e-10f) s = prevS;
        else s = norm(s);
        if (i > 0 && dot(s, prevS) < 0.f) s = s * -1.f;   /* no half turn between rows */
        prevS = s;
        S[i] = s;
        Nn[i] = e.trailShape == 1 ? norm(cross(s, T[i])) : nn;
        if (e.trailShape == 1 && dot(Nn[i], up) < 0.f) Nn[i] = Nn[i] * -1.f;
    }
    float edgeA = 1.f - e.trailSoft / 100.f;
    for (int i = 0; i + 1 < n; ++i) {
        int j = i + 1;
        V3 L0 = rows[i].p - S[i] * (W[i] * 0.5f), R0 = rows[i].p + S[i] * (W[i] * 0.5f);
        V3 L1 = rows[j].p - S[j] * (W[j] * 0.5f), R1 = rows[j].p + S[j] * (W[j] * 0.5f);
        V3 M0 = rows[i].p, M1 = rows[j].p;
        const float* c0 = Cc[i].v;
        const float* c1 = Cc[j].v;
        V3 n0 = Nn[i], n1 = Nn[j];
        m.vert(L0, n0, c0, edgeA); m.vert(M0, n0, c0, 1.f); m.vert(M1, n1, c1, 1.f);
        m.vert(L0, n0, c0, edgeA); m.vert(M1, n1, c1, 1.f); m.vert(L1, n1, c1, edgeA);
        m.vert(M0, n0, c0, 1.f); m.vert(R0, n0, c0, edgeA); m.vert(R1, n1, c1, edgeA);
        m.vert(M0, n0, c0, 1.f); m.vert(R1, n1, c1, edgeA); m.vert(M1, n1, c1, 1.f);
    }
}

/* The rows of one trail object this frame: its pieces, each cut at the
   life, the last ending at the object while it still lays trail. */
static void trail_pieces(const Entity& e, const TrailHist& h, double now, TrailMesh& m) {
    double life = e.trailLife / 1000.0;
    std::vector<TrailRow> rows;
    auto flush = [&]() { trail_shape(e, rows, m); rows.clear(); };
    const auto& P = h.pts;
    for (size_t i = 0; i < P.size(); ++i) {
        if (P[i].brk) flush();
        double age = now - P[i].t;
        if (age > life) {
            /* run out: only the cut towards the next point of this piece */
            if (i + 1 < P.size() && !P[i + 1].brk && now - P[i + 1].t <= life) {
                double a1 = now - P[i + 1].t;
                float f = (float)((age - life) / std::max(age - a1, 1e-6));
                rows.push_back({ P[i].p + (P[i + 1].p - P[i].p) * f, 1.f });
            }
            continue;
        }
        rows.push_back({ P[i].p, (float)(age / life) });
    }
    if (h.emitting && !P.empty()) {
        V3 head = trail_center(e);
        V3 g = head - P.back().p;
        if (dot(g, g) > 1e-8f) rows.push_back({ head, 0.f });
    }
    flush();
}

static void trail_beam(const Entity& e, int slot, TrailMesh& m) {
    V3 a = trail_center(e), b;
    int t = e.trailTarget.empty() ? -1 : engine_entity_find_by_name(e.trailTarget.c_str());
    if (t >= 0 && t != slot && active_slot(t)) b = trail_center(g.entities[t]);
    else b = a + trail_axis(e, 1, 0, 0) * (e.trailLength * kUnit);
    V3 d = b - a;
    if (dot(d, d) < 1e-8f) return;
    /* enough rows for the color and width to change smoothly along it */
    const int kRows = 24;
    std::vector<TrailRow> rows;
    for (int i = 0; i <= kRows; ++i) {
        float u = (float)i / kRows;
        rows.push_back({ a + d * u, u });
    }
    trail_shape(e, rows, m);
}

/* Lay and draw every Trail 3D for this frame. */
static void fil_trails() {
    if (!p_fb_trail) return;
    ++g_trailFrame;
    double now = trail_now();
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || e.kind != "trail3d") continue;
        TrailMesh m;
        if (e.trailBeam) {
            if (entity_shown(s)) trail_beam(e, s, m);
        } else {
            TrailHist& h = g_trails[e.id];
            h.seen = g_trailFrame;
            trail_record(e, h, now);
            if (entity_shown(s)) trail_pieces(e, h, now, m);
        }
        int count = (int)m.pos.size() / 3;
        if (count < 3) continue;
        /* glow adds onto what is behind, but keeps covering most of it so
           the color still reads against a bright sky */
        float glow = e.trailGlow / 100.f;
        p_fb_trail(m.pos.data(), m.nrm.data(), m.col.data(), count, e.trailLit ? 1 : 0,
                   glow, 0.3f * std::min(glow, 1.f));
    }
    /* forget trails whose object is gone */
    for (auto it = g_trails.begin(); it != g_trails.end();) {
        if (g_trailFrame - it->second.seen > 120) it = g_trails.erase(it);
        else ++it;
    }
}

/* Editor marker: a small diamond in the trail's color where it starts. */
static void fil_trail_marker(const Entity& e) {
    if (!p_fb_line) return;
    V3 c = trail_center(e);
    float r = 0.12f;
    int cr = e.selected ? 255 : e.r, cg = e.selected ? 214 : e.g, cb = e.selected ? 120 : e.b;
    V3 ax[3] = { v3(r, 0, 0), v3(0, r, 0), v3(0, 0, r) };
    for (int i = 0; i < 3; ++i)
        for (int j = i + 1; j < 3; ++j)
            for (int si = -1; si <= 1; si += 2)
                for (int sj = -1; sj <= 1; sj += 2) {
                    V3 p = c + ax[i] * (float)si, q = c + ax[j] * (float)sj;
                    p_fb_line(p.x, p.y, p.z, q.x, q.y, q.z, cr, cg, cb, 230, 0);
                }
}
