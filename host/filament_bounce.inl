/* =============================================================================
 * Bounce light everywhere: how the follow volumes of filament_gi.inl get their
 * light (the scene's Bounce Light setting).
 *
 * Placed volumes render the scene from every probe, which is exact but slow
 * (six small renders a probe). Grids that move with the camera need hundreds
 * of probes a second, so theirs are traced on worker threads instead: rays go
 * out from the probe into a simple copy of the scene (boxes, balls, cylinders,
 * triangles with a color each), and what they hit is lit by the sun, the
 * lamps, the sky and the light the grids already hold. Shadows come from more
 * rays. The game waits for none of it: a batch of probes goes off, and its
 * light comes in a frame or two later.
 *
 * Units match what the renderer draws: a ray brings back the same number a
 * pixel of that surface would have before tone mapping.
 *
 * Included inside the anonymous namespace of filament_bridge.cpp.
 * ============================================================================= */

constexpr int kBkRays = 96;
constexpr float kBkUnit = 1.0610f;           /* 32000 lux / pi through the camera's exposure */

/* ---- the scene copy --------------------------------------------------------- */

struct BkNode { float3 lo; int at; float3 hi; int count; };   /* count 0: children at, at + 1 */

/* Splits box list "order" into a tree; leaves hold up to four. */
void bk_build(std::vector<BkNode>& nodes, std::vector<int>& order, const std::vector<GiBox>& box) {
    nodes.clear();
    order.resize(box.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = (int)i;
    if (box.empty()) return;
    nodes.reserve(box.size());
    nodes.push_back({ float3{ 0.f }, 0, float3{ 0.f }, (int)box.size() });
    for (size_t k = 0; k < nodes.size(); ++k) {
        int at = nodes[k].at, count = nodes[k].count;
        float3 lo{ 1e30f }, hi{ -1e30f }, clo{ 1e30f }, chi{ -1e30f };
        for (int i = at; i < at + count; ++i) {
            const GiBox& b = box[(size_t)order[(size_t)i]];
            lo = min(lo, b.lo); hi = max(hi, b.hi);
            float3 c = b.lo + b.hi;
            clo = min(clo, c); chi = max(chi, c);
        }
        nodes[k].lo = lo;
        nodes[k].hi = hi;
        if (count <= 4) continue;
        float3 e = chi - clo;
        int ax = e.x > e.y ? (e.x > e.z ? 0 : 2) : (e.y > e.z ? 1 : 2);
        int half = count / 2;
        std::nth_element(order.begin() + at, order.begin() + at + half, order.begin() + at + count, [&](int a, int b) {
            return box[(size_t)a].lo[ax] + box[(size_t)a].hi[ax] < box[(size_t)b].lo[ax] + box[(size_t)b].hi[ax];
        });
        nodes[k].at = (int)nodes.size();
        nodes[k].count = 0;
        nodes.push_back({ float3{ 0.f }, at, float3{ 0.f }, half });
        nodes.push_back({ float3{ 0.f }, at + half, float3{ 0.f }, count - half });
    }
}

bool bk_slab(const BkNode& n, const float3& o, const float3& inv, float best) {
    float3 a = (n.lo - o) * inv, b = (n.hi - o) * inv;
    float3 lo = min(a, b), hi = max(a, b);
    float t0 = std::max({ lo.x, lo.y, lo.z, 0.f }), t1 = std::min({ hi.x, hi.y, hi.z, best });
    return t0 <= t1;
}

float3 bk_inv(const float3& d) {
    auto f = [](float v) { return 1.f / (std::abs(v) < 1e-12f ? (v < 0.f ? -1e-12f : 1e-12f) : v); };
    return { f(d.x), f(d.y), f(d.z) };
}

struct BkTri { float3 a, e1, e2; float3 col; };

/* Triangles in the object's own space. Handed over raw; the first worker that
   needs them builds the tree. */
struct BkMesh {
    std::vector<float> pos, nrm;
    std::vector<float3> col;                 /* one a triangle, linear; empty = white */
    std::vector<BkTri> tris;
    std::vector<BkNode> nodes;
    std::once_flag once;
    int lastFrame = 0;

    void ready() {
        std::call_once(once, [this] {
            const size_t n = pos.size() / 9;
            std::vector<GiBox> box(n);
            std::vector<BkTri> raw(n);
            for (size_t i = 0; i < n; ++i) {
                const float* p = pos.data() + i * 9;
                float3 a{ p[0], p[1], p[2] }, b{ p[3], p[4], p[5] }, c{ p[6], p[7], p[8] };
                box[i] = { min(a, min(b, c)), max(a, max(b, c)) };
                if (!nrm.empty()) {          /* front is where its normals point */
                    const float* q = nrm.data() + i * 9;
                    float3 want{ q[0] + q[3] + q[6], q[1] + q[4] + q[7], q[2] + q[5] + q[8] };
                    if (dot(cross(b - a, c - a), want) < 0.f) std::swap(b, c);
                }
                raw[i] = { a, b - a, c - a, col.empty() ? float3{ 1.f } : col[i] };
            }
            std::vector<int> order;
            bk_build(nodes, order, box);
            tris.resize(n);
            for (size_t i = 0; i < n; ++i) tris[i] = raw[(size_t)order[i]];
            pos = {}; nrm = {}; col = {};
        });
    }
};

struct BkInst {
    mat4f inv;                               /* world -> object */
    float3 color{ 1.f }, glow{ 0.f };        /* linear */
    GiBox box;
    std::shared_ptr<BkMesh> mesh;
    int kind = 1;                            /* 1 box, 2 ball, 3 cylinder, 5 mesh */
    float mid = 0.f;                         /* middle of the box's sides: is it a wall? */
    bool cast = true;                        /* throws shadows */
};

struct BkSun { float3 to, color; bool shadow; };
struct BkLamp { float3 p, dir, color; float range, cin, cout; };

struct BkHit { float t; float3 n, color, glow; bool back; };

struct BkWorld {
    std::vector<BkInst> inst;
    std::vector<BkNode> nodes;
    std::vector<int> order;
    std::once_flag once;

    void ready() {
        std::call_once(once, [this] {
            std::vector<GiBox> box(inst.size());
            for (size_t i = 0; i < inst.size(); ++i) {
                box[i] = inst[i].box;
                if (inst[i].mesh) inst[i].mesh->ready();
            }
            bk_build(nodes, order, box);
        });
    }

    /* One object. any: stop at the first thing that blocks. */
    static bool hit_inst(const BkInst& s, const float3& O, const float3& D, float best, bool any, BkHit& h) {
        float3 o = (s.inv * float4{ O, 1.f }).xyz, d = (s.inv * float4{ D, 0.f }).xyz;
        auto world_n = [&](const float3& n) {   /* transpose of world -> object */
            return normalize(float3{ dot(s.inv[0].xyz, n), dot(s.inv[1].xyz, n), dot(s.inv[2].xyz, n) });
        };
        if (s.kind == 5) {
            const BkMesh& m = *s.mesh;
            if (m.nodes.empty()) return false;
            float3 inv = bk_inv(d);
            int stack[64], top = 0;
            stack[top++] = 0;
            const BkTri* found = nullptr;
            while (top) {
                const BkNode& n = m.nodes[(size_t)stack[--top]];
                if (!bk_slab(n, o, inv, best)) continue;
                if (!n.count) {
                    if (top < 62) { stack[top++] = n.at; stack[top++] = n.at + 1; }
                    continue;
                }
                for (int i = n.at; i < n.at + n.count; ++i) {
                    const BkTri& t = m.tris[(size_t)i];
                    float3 p = cross(d, t.e2);
                    float det = dot(t.e1, p);
                    if (std::abs(det) < 1e-14f) continue;
                    float k = 1.f / det;
                    float3 q = o - t.a;
                    float u = dot(q, p) * k;
                    if (u < 0.f || u > 1.f) continue;
                    float3 r = cross(q, t.e1);
                    float v = dot(d, r) * k;
                    if (v < 0.f || u + v > 1.f) continue;
                    float at = dot(t.e2, r) * k;
                    if (at <= 1e-4f || at >= best) continue;
                    if (any) return true;
                    best = at;
                    found = &t;
                }
            }
            if (!found) return false;
            float3 n = cross(found->e1, found->e2);
            h.t = best;
            h.back = dot(n, d) > 0.f;
            h.n = world_n(n);
            h.color = s.color * found->col;
            h.glow = s.glow;
            return true;
        }
        float t0 = -1e30f, t1 = 1e30f;
        float3 n0{ 0, 1, 0 }, n1{ 0, 1, 0 };
        auto slab = [&](int a) {
            if (std::abs(d[a]) < 1e-12f) return std::abs(o[a]) <= 0.5f;
            float k = 1.f / d[a], ta = (-0.5f - o[a]) * k, tb = (0.5f - o[a]) * k;
            float3 na{ 0.f }, nb{ 0.f };
            na[a] = -1.f; nb[a] = 1.f;
            if (ta > tb) { std::swap(ta, tb); std::swap(na, nb); }
            if (ta > t0) { t0 = ta; n0 = na; }
            if (tb < t1) { t1 = tb; n1 = nb; }
            return t0 <= t1;
        };
        auto round = [&](float a, float b, float c, bool ball) {   /* a t2 + 2 b t + c */
            if (a < 1e-14f) return c <= 0.f;
            float q = b * b - a * c;
            if (q < 0.f) return false;
            q = std::sqrt(q);
            float ta = (-b - q) / a, tb = (-b + q) / a;
            auto at = [&](float t) { float3 p = o + d * t; return ball ? p : float3{ p.x, 0.f, p.z }; };
            if (ta > t0) { t0 = ta; n0 = at(ta); }
            if (tb < t1) { t1 = tb; n1 = at(tb); }
            return t0 <= t1;
        };
        bool ok = s.kind == 1 ? slab(0) && slab(1) && slab(2)
                : s.kind == 2 ? round(dot(d, d), dot(o, d), dot(o, o) - 0.25f, true)
                : slab(1) && round(d.x * d.x + d.z * d.z, o.x * d.x + o.z * d.z, o.x * o.x + o.z * o.z - 0.25f, false);
        if (!ok || t1 <= 1e-4f) return false;
        bool in = t0 <= 1e-4f;
        float t = in ? t1 : t0;
        if (t >= best) return false;
        if (any) return true;
        h.t = t;
        h.back = in;
        h.n = world_n(in ? n1 : n0);
        h.color = s.color;
        h.glow = s.glow;
        return true;
    }

    /* want: 0 everything, 1 only what throws shadows (any hit), 2 only walls
       (their middle side at least minMid) */
    bool trace(const float3& o, const float3& d, float far_, int want, float minMid, BkHit& h) const {
        if (nodes.empty()) return false;
        float3 inv = bk_inv(d);
        int stack[64], top = 0;
        bool hit = false;
        h.t = far_;
        stack[top++] = 0;
        while (top) {
            const BkNode& n = nodes[(size_t)stack[--top]];
            if (!bk_slab(n, o, inv, h.t)) continue;
            if (!n.count) {
                if (top < 62) { stack[top++] = n.at; stack[top++] = n.at + 1; }
                continue;
            }
            for (int i = n.at; i < n.at + n.count; ++i) {
                const BkInst& s = inst[(size_t)order[(size_t)i]];
                if ((want == 1 && !s.cast) || (want == 2 && s.mid < minMid)) continue;
                if (hit_inst(s, o, d, h.t, want == 1, h)) { if (want == 1) return true; hit = true; }
            }
        }
        return hit;
    }
};

/* ---- a batch of probes ------------------------------------------------------ */

struct BkGrid {                              /* the light a grid held when the batch left */
    int n[3], base[3];
    float cell;
    std::shared_ptr<const std::vector<float>> sh;
    std::shared_ptr<const std::vector<uint8_t>> valid;
};

struct BkTask {
    int vol, gen, probe, base[3];
    float3 pos;
    float cell;
    float sh[16];
    float reach[6];
    bool valid;
};

struct BkBatch {
    std::shared_ptr<BkWorld> world;
    std::vector<BkGrid> grids;               /* fine to coarse */
    std::vector<BkSun> suns;
    std::vector<BkLamp> lamps;
    float3 ambient{ 0.f };
    float strength = 1.f;
    std::vector<BkTask> tasks;
    std::atomic<int> next{ 0 }, done{ 0 };

    /* Light arriving at p facing n from what the grids hold: bounce, and how
       open the sky is. */
    void gather(const float3& p, const float3& n, float3& E, float& open) const {
        E = float3{ 0.f };
        open = 1.f;
        for (const BkGrid& g : grids) {
            float3 q = (p + n * std::min(0.3f * g.cell, 1.f)) / g.cell - 0.5f;
            int c[3];
            float f[3];
            bool in = true;
            for (int a = 0; a < 3; ++a) {
                float fl = std::floor(q[a]);
                c[a] = (int)fl - g.base[a];
                f[a] = q[a] - fl;
                in = in && c[a] >= 0 && c[a] + 1 < g.n[a];
            }
            if (!in) continue;
            float sum[16] = {}, ws = 0.f;
            for (int k = 0; k < 8; ++k) {
                int ox = k & 1, oy = (k >> 1) & 1, oz = k >> 2;
                size_t i = (size_t)(c[0] + ox + g.n[0] * (c[1] + oy + g.n[1] * (c[2] + oz)));
                if (!(*g.valid)[i]) continue;
                float w = (ox ? f[0] : 1.f - f[0]) * (oy ? f[1] : 1.f - f[1]) * (oz ? f[2] : 1.f - f[2]);
                float3 to{ ox - f[0], oy - f[1], oz - f[2] };
                float len = length(to), side = len > 1e-3f ? (dot(to, n) / len + 1.f) * 0.5f : 1.f;
                w *= side * side + 0.02f;
                const float* s = g.sh->data() + i * 16;
                for (int j = 0; j < 16; ++j) sum[j] += s[j] * w;
                ws += w;
            }
            if (ws < 1e-4f) continue;
            auto at = [&](int ch) {
                const float* s = sum + ch * 4;
                return std::max(0.f, (s[0] + s[1] * n.y + s[2] * n.z + s[3] * n.x) / ws);
            };
            E = float3{ at(0), at(1), at(2) } * (strength * kGiBounce);
            open = std::min(1.f, at(3));
            return;
        }
    }

    float3 shade(const float3& p, const BkHit& h) const {
        float3 light{ 0.f };
        BkHit none;
        float3 from = p + h.n * 0.02f;
        for (const BkSun& s : suns) {
            float k = dot(h.n, s.to);
            if (k <= 0.f || (s.shadow && world->trace(from, s.to, 2000.f, 1, 0.f, none))) continue;
            light += s.color * k;
        }
        for (const BkLamp& l : lamps) {
            float3 to = l.p - p;
            float d2 = dot(to, to);
            if (d2 >= l.range * l.range) continue;
            float d = std::sqrt(std::max(d2, 1e-4f));
            to /= d;
            float k = dot(h.n, to);
            if (k <= 0.f) continue;
            float w = d2 / (l.range * l.range);
            w = 1.f - w * w;
            k *= w * w / std::max(d2, 1e-2f);
            if (l.cout > -1.5f) {
                float c = std::clamp((-dot(to, l.dir) - l.cout) / std::max(l.cin - l.cout, 1e-3f), 0.f, 1.f);
                k *= c * c;
            }
            if (k <= 0.f || world->trace(from, to, d - 0.04f, 1, 0.f, none)) continue;
            light += l.color * k;
        }
        float3 E;
        float open;
        gather(p, h.n, E, open);
        light += E + ambient * (open * (1.f + 0.35f * h.n.y));
        return h.glow + h.color * light;
    }

    void run(BkTask& t) const {
        static const std::vector<float3> dirs = [] {
            std::vector<float3> v;           /* spread evenly over the ball */
            for (int i = 0; i < kBkRays; ++i) {
                float y = 1.f - 2.f * (i + 0.5f) / kBkRays, r = std::sqrt(1.f - y * y), a = 2.39996323f * i;
                v.push_back({ r * std::cos(a), y, r * std::sin(a) });
            }
            return v;
        }();
        /* A probe right at a wall sees little else and lights a spot around
           it. Look from a step away, up to half a cell. */
        for (int pass = 0; pass < 2; ++pass) {
            BkHit h, close;
            close.t = t.cell * 0.35f;
            bool any = false;
            for (int k = 0; k < 6; ++k) {
                float3 d{ 0.f };
                d[k / 2] = (k & 1) ? -1.f : 1.f;
                if (world->trace(t.pos, d, close.t, 0, 0.f, h) && !h.back) { close = h; any = true; }
            }
            if (!any) break;
            BkHit block;
            float step = t.cell * 0.35f - close.t;
            if (world->trace(t.pos, close.n, step + t.cell * 0.1f, 0, 0.f, block)) step = std::max(0.f, block.t * 0.5f);
            t.pos += close.n * step;
        }
        float acc[4][4] = {};
        int back = 0;
        for (const float3& d : dirs) {
            BkHit h;
            float c[4] = { 0, 0, 0, 0 };
            if (!world->trace(t.pos, d, 4000.f, 0, 0.f, h)) c[3] = 1.f;
            else if (h.back) ++back;
            else {
                float3 L = shade(t.pos + d * h.t, h);
                c[0] = std::min(L.x, 40.f); c[1] = std::min(L.y, 40.f); c[2] = std::min(L.z, 40.f);
            }
            const float basis[4] = { 0.282095f, 0.488603f * d.y, 0.488603f * d.z, 0.488603f * d.x };
            for (int ch = 0; ch < 4; ++ch)
                for (int k = 0; k < 4; ++k) acc[ch][k] += c[ch] * basis[k];
        }
        /* looking at the inside of things: the probe is in a wall or underground */
        t.valid = back * 4 < kBkRays;
        const float dw = 4.f * 3.14159265f / kBkRays;
        for (int ch = 0; ch < 4; ++ch) {
            t.sh[ch * 4] = acc[ch][0] * dw * 0.282095f;
            for (int k = 1; k < 4; ++k) t.sh[ch * 4 + k] = acc[ch][k] * dw * 0.488603f * (2.f / 3.f);
            float m = t.sh[ch * 4];
            if (ch < 3 && m > 4.f) for (int k = 0; k < 4; ++k) t.sh[ch * 4 + k] *= 4.f / m;
        }
        /* cells it sees along +x -x +y -y +z -z before a wall */
        for (int k = 0; k < 6; ++k) {
            float3 d{ 0.f };
            d[k / 2] = (k & 1) ? -1.f : 1.f;
            BkHit h;
            t.reach[k] = world->trace(t.pos, d, t.cell * 3.f, 2, t.cell * 1.f, h) ? h.t / t.cell : 64.f;
        }
    }

    void work() {
        for (;;) {
            int i = next.fetch_add(1);
            if (i >= (int)tasks.size()) return;
            world->ready();
            run(tasks[(size_t)i]);
            done.fetch_add(1);
        }
    }
    /* Without other threads: a few ms of it each frame. */
    void work_some() {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(3);
        for (int i; std::chrono::steady_clock::now() < until && (i = next.load()) < (int)tasks.size();) {
            next = i + 1;
            world->ready();
            run(tasks[(size_t)i]);
            done.fetch_add(1);
        }
    }
    bool finished() const { return done.load() >= (int)tasks.size(); }
};

/* ---- worker threads --------------------------------------------------------- */

struct BkPool {
    std::mutex m;
    std::condition_variable cv;
    std::shared_ptr<BkBatch> batch;
    std::vector<job::Thread> threads;
    bool stop = false;

    void start() {
#ifndef __EMSCRIPTEN__
        int n = std::clamp((int)job::cores() / 2 - 1, 1, 4);
        for (int i = 0; i < n; ++i) threads.emplace_back([this] {
#ifdef _WIN32
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#else
            setpriority(PRIO_PROCESS, (id_t)gettid(), 5);
#endif
            std::shared_ptr<BkBatch> last;
            for (;;) {
                {
                    std::unique_lock<std::mutex> lock(m);
                    cv.wait(lock, [&] { return stop || (batch && batch != last); });
                    if (stop) return;
                    last = batch;
                }
                last->work();
            }
        });
#endif
    }
    void send(const std::shared_ptr<BkBatch>& b) {
        { std::lock_guard<std::mutex> lock(m); batch = b; }
        cv.notify_all();
    }
    void end() {
        { std::lock_guard<std::mutex> lock(m); stop = true; }
        cv.notify_all();
        for (job::Thread& t : threads) t.join();
    }
};

/* Grass on an object's top: how thick it stands, on 32 squares a side. */
struct BkGrass {
    uint64_t key = 0;
    float3 color{ 0.f };
    std::vector<float> cover;
    std::shared_ptr<BkMesh> mesh;
    bool any = false;
    int lastFrame = 0;
};

struct BkState {
    BkPool* pool = nullptr;                  /* never freed by the C++ runtime at exit */
    std::shared_ptr<BkBatch> batch;
    std::shared_ptr<BkWorld> world;
    uint64_t worldKey = 0;
    std::vector<BkInst> inst;                /* this frame's */
    uint64_t key = 14695981039346656037ull;  /* of inst */
    std::vector<BkSun> suns;
    float3 ambient{ 0.f };
    std::unordered_map<uint64_t, std::shared_ptr<BkMesh>> meshes;
    std::unordered_map<uint64_t, float3> texAvg;   /* by what is in the picture */
    std::unordered_map<int, BkGrass> grass;  /* by object id */
};
BkState g_bk;

void bk_frame() {
    g_bk.inst.clear();
    g_bk.suns.clear();
    g_bk.key = 14695981039346656037ull;
}

void bk_shutdown() {
    if (g_bk.pool) { g_bk.pool->end(); delete g_bk.pool; }
    g_bk = BkState{};
}

/* ---- notes from the draw calls ---------------------------------------------- */

float bk_lin(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
float3 bk_lin3(const unsigned char* p) {
    static const std::vector<float> t = [] {
        std::vector<float> v(256);
        for (int i = 0; i < 256; ++i) v[(size_t)i] = bk_lin(i / 255.f);
        return v;
    }();
    return { t[p[0]], t[p[1]], t[p[2]] };
}

/* A picture's average color, from a few thousand of its pixels. */
float3 bk_average(const unsigned char* rgb, int w, int h) {
    if (!rgb || w < 1 || h < 1) return float3{ 1.f };
    const uint64_t key = pic_print(rgb, (size_t)w * h * 3) ^ ((uint64_t)w << 32) ^ (uint64_t)h;
    auto it = g_bk.texAvg.find(key);
    if (it != g_bk.texAvg.end()) return it->second;
    float3 sum{ 0.f };
    int n = 0, sx = std::max(1, w / 64), sy = std::max(1, h / 64);
    for (int y = sy / 2; y < h; y += sy)
        for (int x = sx / 2; x < w; x += sx, ++n) sum += bk_lin3(rgb + ((size_t)y * w + x) * 3);
    if (g_bk.texAvg.size() > 4096) g_bk.texAvg.clear();
    return g_bk.texAvg[key] = sum / (float)std::max(n, 1);
}

struct TerrRec;
const TerrRec* terr_find(int id);            /* filament_terrain.inl */

/* An opaque thing in the scene layer. r, g, b as the color picker has them;
   mesh only for kind 5. Metal keeps a share of its color: what it mirrors
   lights its surroundings too. */
void bk_note(int kind, const float xform[16], const float3& lo, const float3& hi, int r, int g, int b, int a, bool cast,
             const float3& tint, const std::shared_ptr<BkMesh>& mesh = nullptr) {
    if (!g_gi.following || a < 250 || !(A->drawLayer & 1)) return;
    mat4f m = mat_from(xform);
    if (std::abs(det(m)) < 1e-12f) return;
    BkInst s;
    s.kind = kind;
    s.mesh = mesh;
    s.inv = inverse(m);
    float3 c = (m * float4{ (lo + hi) * 0.5f, 1.f }).xyz, h = (hi - lo) * 0.5f;
    float3 e = abs(m[0].xyz) * h.x + abs(m[1].xyz) * h.y + abs(m[2].xyz) * h.z;
    s.box = { c - e, c + e };
    float l[3] = { length(m[0].xyz) * h.x * 2.f, length(m[1].xyz) * h.y * 2.f, length(m[2].xyz) * h.z * 2.f };
    std::sort(l, l + 3);
    s.mid = l[1];
    s.cast = cast;
    s.color = float3{ bk_lin(r / 255.f), bk_lin(g / 255.f), bk_lin(b / 255.f) } * tint * (1.f - 0.6f * std::clamp(g_matMetal, 0.f, 1.f));
    s.glow = float3{ g_emis.r, g_emis.g, g_emis.b };
    if (emis_map_pending()) s.glow *= bk_average(g_emis.map, g_emis.w, g_emis.h);
    auto mix = [&](const void* d, size_t n) {
        const unsigned char* p = (const unsigned char*)d;
        for (size_t i = 0; i + 4 <= n; i += 4) {
            uint32_t v;
            std::memcpy(&v, p + i, 4);
            g_bk.key = (g_bk.key ^ v) * 1099511628211ull;
        }
    };
    const void* mp = mesh.get();
    int bits = kind * 2 + (cast ? 1 : 0);
    mix(xform, 64); mix(&s.color, 12); mix(&s.glow, 12); mix(&mp, sizeof mp); mix(&bits, 4);
    g_bk.inst.push_back(std::move(s));
}

/* A mesh by key, made the first time. uv and picture give each triangle its
   color (the average of four spots on it). */
std::shared_ptr<BkMesh> bk_mesh(uint64_t key, const float* pos, const float* nrm, const float* uv, int count,
                                const unsigned char* pic, int pw, int ph, float tile) {
    if (!g_gi.following) return nullptr;
    if (pic) key = (key ^ (uint64_t)(uintptr_t)pic) * 1099511628211ull;
    std::shared_ptr<BkMesh>& m = g_bk.meshes[key];
    if (!m) {
        m = std::make_shared<BkMesh>();
        count -= count % 3;
        m->pos.assign(pos, pos + (size_t)count * 3);
        if (nrm) m->nrm.assign(nrm, nrm + (size_t)count * 3);
        if (pic && uv && pw > 0 && ph > 0) {
            m->col.resize((size_t)count / 3);
            for (size_t i = 0; i < m->col.size(); ++i) {
                const float* q = uv + i * 6;
                float3 sum{ 0.f };
                for (int k = 0; k < 4; ++k) {
                    float w[3] = { k == 1 ? 0.8f : 0.1f, k == 2 ? 0.8f : 0.1f, k == 3 ? 0.8f : 0.1f };
                    if (k == 0) w[0] = w[1] = w[2] = 1.f / 3.f;
                    float u = (q[0] * w[0] + q[2] * w[1] + q[4] * w[2]) * tile;
                    float v = (q[1] * w[0] + q[3] * w[1] + q[5] * w[2]) * tile;
                    int x = std::min(pw - 1, (int)((u - std::floor(u)) * pw));
                    int y = std::min(ph - 1, (int)((v - std::floor(v)) * ph));
                    sum += bk_lin3(pic + ((size_t)y * pw + x) * 3);
                }
                m->col[i] = sum * 0.25f;
            }
        }
    }
    m->lastFrame = g_gi.frame;
    return m;
}

/* Blades are too fine to trace, but a lawn is greener than the soil under it.
   A terrain mixes the grass into its own colors (terr_bounce_mesh); other
   objects get a carpet of it. The arguments are fb_scatter's. */
void bk_grass(int id, const float* xform, const unsigned char* mask, int mw, int mh, int rev, const float* p) {
    if (!g_gi.following) return;
    const int N = 32;
    uint64_t key = 14695981039346656037ull;
    const float v[6] = { p[0], p[1] > 0.f ? 1.f : 0.f, p[3], p[6], (float)rev, (float)mw };
    for (float f : v) { uint32_t u; std::memcpy(&u, &f, 4); key = (key ^ u) * 1099511628211ull; }
    BkGrass& g = g_bk.grass[id];
    g.lastFrame = g_gi.frame;
    if (g.key != key) {
        g.key = key;
        g.mesh.reset();
        g.color = mix(float3{ 0.14f, 0.26f, 0.055f }, float3{ 0.38f, 0.32f, 0.17f }, std::clamp(p[3], 0.f, 1.f));
        g.cover.assign((size_t)N * N, 0.f);
        float thick = p[1] > 0.f ? std::clamp(p[0] * 1.8f, 0.f, 0.95f) : 0.f;
        for (int j = 0; j < N; ++j)
            for (int i = 0; i < N; ++i) {
                float x = (i + 0.5f) / N * 2.f - 1.f, y = (j + 0.5f) / N * 2.f - 1.f, m = 1.f;
                if (p[6] > 0.5f && x * x + y * y > 1.f) m = 0.f;
                else if (mask && mw > 0 && mh > 0) {
                    int a0 = i * mw / N, a1 = std::max(a0 + 1, (i + 1) * mw / N), b0 = j * mh / N, b1 = std::max(b0 + 1, (j + 1) * mh / N);
                    m = 0.f;
                    for (int b = b0; b < b1; ++b) for (int a = a0; a < a1; ++a) m += mask[((size_t)b * mw + a) * 2];
                    m /= 255.f * (a1 - a0) * (b1 - b0);
                }
                g.cover[(size_t)j * N + i] = thick * m;
            }
    }
    if (terr_find(id)) return;
    if (!g.mesh) {
        g.mesh = std::make_shared<BkMesh>();
        for (int j = 0; j < N; ++j)
            for (int i = 0; i < N; ++i) {
                if (g.cover[(size_t)j * N + i] < 0.3f) continue;
                float x0 = i * 2.f / N - 1.f, x1 = x0 + 2.f / N, y0 = j * 2.f / N - 1.f, y1 = y0 + 2.f / N;
                const float q[18] = { x0, y0, 0.05f, x1, y0, 0.05f, x1, y1, 0.05f, x0, y0, 0.05f, x1, y1, 0.05f, x0, y1, 0.05f };
                g.mesh->pos.insert(g.mesh->pos.end(), q, q + 18);
                g.mesh->col.push_back(g.color);
                g.mesh->col.push_back(g.color);
            }
        g.any = !g.mesh->pos.empty();
    }
    if (g.any) bk_note(5, xform, float3{ -1.f, -1.f, 0.f }, float3{ 1.f, 1.f, 0.05f }, 255, 255, 255, 255, false, float3{ 1.f }, g.mesh);
}

void bk_sun(const float3& dir, float r, float g, float b, float lux, bool shadow) {
    if (g_gi.following) g_bk.suns.push_back({ -dir, float3{ r, g, b } * (std::max(lux, 1.f) / 32000.f * kBkUnit), shadow });
}

/* ---- once a frame ----------------------------------------------------------- */

/* Take in a batch that is back and send the next one. */
void bk_step() {
#ifdef __EMSCRIPTEN__
    if (g_bk.batch) g_bk.batch->work_some();
#endif
    if (g_bk.batch && g_bk.batch->finished()) {
        for (const BkTask& t : g_bk.batch->tasks) {
            for (GiVol& v : g_gi.vols) {
                if (!v.follow || v.id != t.vol || v.gen != t.gen) continue;
                int c[3] = { t.probe % v.n[0], (t.probe / v.n[0]) % v.n[1], t.probe / (v.n[0] * v.n[1]) };
                bool in = true;
                for (int a = 0; a < 3; ++a) {   /* the grid may have slid since */
                    c[a] += t.base[a] - v.base[a];
                    in = in && c[a] >= 0 && c[a] < v.n[a];
                }
                if (!in) break;
                size_t i = (size_t)(c[0] + v.n[0] * (c[1] + v.n[1] * c[2]));
                if (v.age[i] < 255) ++v.age[i];
                if (v.valid[i] != (t.valid ? 1 : 0)) { v.valid[i] = t.valid ? 1 : 0; v.dirty = true; }
                if (!t.valid) break;
                for (int k = 0; k < 16; ++k) {
                    float& to = v.sh[i * 16 + (size_t)k];
                    if (std::abs(to - t.sh[k]) > 1e-3f) v.dirty = true;
                    to = t.sh[k];
                }
                for (int k = 0; k < 6; ++k) {
                    float& to = v.reach[i * 6 + (size_t)k];
                    if (std::abs(to - t.reach[k]) > 0.02f) v.dirty = true;
                    to = t.reach[k];
                }
                break;
            }
        }
        g_bk.batch.reset();
    }
    if (!g_gi.following || g_bk.batch) return;

    std::vector<GiVol*> vols;
    bool busy = false, first = false, playing = false;
    for (GiVol& v : g_gi.vols) {
        if (!v.follow || v.lastFrame != g_gi.frame || v.zOff < 0) continue;
        gi_plan_follow(v);
        vols.push_back(&v);
        playing = v.playing;
        if (!v.fill.empty() || !v.urgent.empty()) busy = true;
        if (!v.fill.empty() && v.round < kGiPasses) first = true;
    }
    std::sort(vols.begin(), vols.end(), [](GiVol* a, GiVol* b) { return a->cell < b->cell; });
    /* Nothing to do: a few probes now and then, for changes nobody reports. */
    if (vols.empty() || (!busy && (g_gi.frame & 7) != 0)) return;
    /* In a running game something always moves. Paced by the clock, not by
       frames: a faster game would only make itself more of this work, and the
       threads that trace would hold up the ones that draw. */
    static std::chrono::steady_clock::time_point sent;
    const auto now = std::chrono::steady_clock::now();
    if (playing && !first && now - sent < std::chrono::milliseconds(33)) return;
    sent = now;

    auto b = std::make_shared<BkBatch>();
    size_t most = !busy ? 24 : (first || !playing ? 512 : 160);
    for (size_t quiet = 0, k = 0; quiet < vols.size() && b->tasks.size() < most; ++k) {
        GiVol& v = *vols[k % vols.size()];
        if (busy && v.fill.empty() && v.urgent.empty()) { ++quiet; continue; }
        quiet = 0;
        for (int j = 0; j < 8; ++j) {
            if (busy && v.fill.empty() && v.urgent.empty()) break;
            BkTask t{};
            t.probe = gi_next_follow(v);
            t.vol = v.id;
            t.gen = v.gen;
            for (int a = 0; a < 3; ++a) t.base[a] = v.base[a];
            t.pos = gi_probe_pos(v, t.probe);
            t.cell = v.cell;
            b->tasks.push_back(t);
        }
    }
    if (b->tasks.empty()) return;
    if (!g_bk.world || g_bk.worldKey != g_bk.key) {
        g_bk.world = std::make_shared<BkWorld>();
        g_bk.world->inst = g_bk.inst;
        g_bk.worldKey = g_bk.key;
    }
    b->world = g_bk.world;
    b->suns = g_bk.suns;
    b->ambient = g_bk.ambient * kBkUnit;
    for (const FogLamp& l : g_fog.lamps)
        b->lamps.push_back({ l.pos, l.dir, l.col * (kBkUnit / 32000.f), l.radius, l.cosIn, l.cosOut });
    for (const GiVol* v : vols) {
        BkGrid g;
        for (int a = 0; a < 3; ++a) { g.n[a] = v->n[a]; g.base[a] = v->base[a]; }
        g.cell = v->cell;
        g.sh = std::make_shared<std::vector<float>>(v->sh);
        g.valid = std::make_shared<std::vector<uint8_t>>(v->valid);
        b->grids.push_back(std::move(g));
        b->strength = v->strength;
    }
    if (!g_bk.pool) { g_bk.pool = new BkPool(); g_bk.pool->start(); }
    g_bk.batch = b;
    g_bk.pool->send(b);
    if (g_gi.frame % 128 == 0)
        for (auto it = g_bk.meshes.begin(); it != g_bk.meshes.end();)
            it = g_gi.frame - it->second->lastFrame > 300 ? g_bk.meshes.erase(it) : std::next(it);
}
