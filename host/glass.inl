/* Breakable glass (3D physics, Jolt). Included from engine.cpp after
   physics_jolt.inl, sfx.inl and environ.inl.

   A cube of glass with Breakable on is a pane: its thinnest side is its
   thickness. While playing it is a solid body (static unless it has its
   own rigidbody). Every new contact against it is weighed as speed into
   the glass times the square root of the mass behind the hit, against a
   threshold set by Strength. A hit past a fifth of that cracks it: lines
   run out from the point and rings join them, and the glass takes damage.
   A hit past the threshold, or one that the cracks have weakened it
   enough for, shatters it: the pane goes and its pieces fall as small
   physics bodies, cut along lines out from the point and rings round it,
   so they are small near the hit and larger further out. The thing that
   broke it goes straight through. Pieces near the hit fly with it; some
   along the frame hang on for a moment before they drop. They tinkle when
   they land, stay a while and shrink away. Scripts and MCP can hit,
   break and repair glass too. */

#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <mutex>

namespace {

constexpr int kGlassMap = 512;          /* crack map size */
constexpr int kGlassMaxShards = 700;
constexpr uint64 kShardTag = 1ull << 40;

/* A pane's frame in scene px, in the Y-up frame Jolt and the renderer share
   (x right, y up, z out of the screen): center, unit axes across (i, j) and
   through (k), half sizes along them. */
struct GlassFrame {
    float c[3];
    float ax[3][3];
    float h[3];
    float vel[3];
};

static bool glass_breakable(const Entity& e) {
    return e.active && e.glass && e.glassBreak && e.kind == "cube";
}

static bool glass_wants_body(const Entity& e) {
    return glass_breakable(e) && !e.glassBroken;
}

static bool glass_frame(const Entity& e, GlassFrame& f) {
    if (e.w <= 0 || e.h <= 0) return false;
    float d = (float)solid_depth(e);
    float size[3] = { (float)e.w, (float)e.h, d > 0.f ? d : (float)e.w };
    float m[16];
    orient_matrix(m, e.rotX, e.rotY, e.rotDeg);
    float cx = e.x + e.w * 0.5f, cy = e.y + e.h * 0.5f, cz = e.z + size[2] * 0.5f;
    float axes[3][3] = { { m[0], m[1], m[2] }, { m[4], m[5], m[6] }, { m[8], m[9], m[10] } };
    f.vel[0] = f.vel[1] = f.vel[2] = 0.f;
    f.c[0] = cx; f.c[1] = -cy; f.c[2] = -cz;
    /* a moving pane: where its body is now */
    if (jolt_active() && jolt_has(e) && e.hasBody && e.bodyType == 1) {
        float ppm = g.pixelsPerMeter < 1.f ? 50.f : g.pixelsPerMeter;
        BodyInterface& bi = g_jolt.system->GetBodyInterfaceNoLock();
        RVec3 p;
        Quat q;
        bi.GetPositionAndRotation(jolt_id(e), p, q);
        f.c[0] = (float)p.GetX() * ppm; f.c[1] = (float)p.GetY() * ppm; f.c[2] = (float)p.GetZ() * ppm;
        Mat44 r = Mat44::sRotation(q);
        for (int k = 0; k < 3; ++k) {
            Vec3 a = k == 0 ? r.GetAxisX() : k == 1 ? r.GetAxisY() : r.GetAxisZ();
            axes[k][0] = a.GetX(); axes[k][1] = a.GetY(); axes[k][2] = a.GetZ();
        }
        Vec3 v = bi.GetLinearVelocity(jolt_id(e));
        f.vel[0] = v.GetX(); f.vel[1] = v.GetY(); f.vel[2] = v.GetZ();
    }
    int k = 0;
    for (int a = 1; a < 3; ++a) if (size[a] < size[k]) k = a;
    int i = k == 0 ? 1 : 0, j = k == 2 ? 1 : 2;
    for (int c = 0; c < 3; ++c) { f.ax[0][c] = axes[i][c]; f.ax[1][c] = axes[j][c]; }
    f.h[0] = size[i] * 0.5f; f.h[1] = size[j] * 0.5f; f.h[2] = size[k] * 0.5f;
    /* keep it right-handed: k = i x j */
    f.ax[2][0] = f.ax[0][1] * f.ax[1][2] - f.ax[0][2] * f.ax[1][1];
    f.ax[2][1] = f.ax[0][2] * f.ax[1][0] - f.ax[0][0] * f.ax[1][2];
    f.ax[2][2] = f.ax[0][0] * f.ax[1][1] - f.ax[0][1] * f.ax[1][0];
    return true;
}

/* scene point (px) -> pane-local px (a across, b across, n through) */
static void glass_local(const GlassFrame& f, float x, float y, float z, float& a, float& b, float& n) {
    float r[3] = { x - f.c[0], -y - f.c[1], -z - f.c[2] };
    a = r[0] * f.ax[0][0] + r[1] * f.ax[0][1] + r[2] * f.ax[0][2];
    b = r[0] * f.ax[1][0] + r[1] * f.ax[1][1] + r[2] * f.ax[1][2];
    n = r[0] * f.ax[2][0] + r[1] * f.ax[2][1] + r[2] * f.ax[2][2];
}

/* how hard a hit the glass takes (speed m/s times sqrt of kg): 1 at
   strength 0, 11 at 50 (a 1 kg ball at 11 m/s), 120 at 100 */
static float glass_threshold(const Entity& e) {
    return std::pow(120.f, std::clamp(e.glassStrength, 0, 100) / 100.f);
}

static unsigned glass_rng(unsigned& s) { s = s * 1664525u + 1013904223u; return s >> 8; }
static float glass_rf(unsigned& s) { return (float)(glass_rng(s) & 0xffff) / 65535.f; }

/* ---------------- sounds ---------------- */

/* A struck piece of glass: a few high, inharmonic partials dying fast. */
static void glass_ping(std::vector<float>& L, std::vector<float>& R, int rate, float t0, float amp,
                       float pan, unsigned& s) {
    float f0 = 2200.f + 5200.f * glass_rf(s);
    float dec = 0.018f + 0.05f * glass_rf(s);
    int n0 = (int)(t0 * rate), len = (int)(dec * 6.f * rate);
    static const float kRatio[4] = { 1.f, 1.58f, 2.31f, 3.07f };
    float ph[4] = { 0, 0, 0, 0 };
    for (int i = 0; i < len && n0 + i < (int)L.size(); ++i) {
        float t = (float)i / rate;
        float env = std::exp(-t / dec) * std::min(1.f, t * 4000.f);
        float v = 0.f;
        for (int k = 0; k < 4; ++k) {
            ph[k] += 6.2831853f * f0 * kRatio[k] / rate;
            v += std::sin(ph[k]) * (1.f / (1.f + k * 0.8f)) * std::exp(-t * k * 25.f);
        }
        v *= env * amp;
        L[n0 + i] += v * (1.f - pan);
        R[n0 + i] += v * (1.f + pan);
    }
}

static std::vector<int16_t> glass_pack(const std::vector<float>& L, const std::vector<float>& R) {
    float peak = 1e-4f;
    for (size_t i = 0; i < L.size(); ++i) peak = std::max(peak, std::max(std::fabs(L[i]), std::fabs(R[i])));
    float k = peak > 0.95f ? 0.95f / peak : 1.f;
    std::vector<int16_t> out(L.size() * 2);
    for (size_t i = 0; i < L.size(); ++i) {
        out[i * 2] = (int16_t)std::clamp((int)(L[i] * k * 32767.f), -32767, 32767);
        out[i * 2 + 1] = (int16_t)std::clamp((int)(R[i] * k * 32767.f), -32767, 32767);
    }
    return out;
}

/* kind 0 shatter (crash, then a shower of pieces), 1 crack (a sharp tick
   with a short ring), 2 tinkle (a piece landing) */
static std::vector<int16_t> glass_synth(int kind, unsigned seed) {
    const int rate = 32000;
    float secs = kind == 0 ? 1.8f : kind == 1 ? 0.35f : 0.25f;
    int n = (int)(rate * secs);
    std::vector<float> L((size_t)n, 0.f), R((size_t)n, 0.f);
    unsigned s = seed * 2654435761u + 7u;
    if (kind == 0) {
        /* the crash: bright noise, high-passed, gone in a tenth of a second */
        float hp = 0.f, prev = 0.f, lp = 0.f;
        for (int i = 0; i < n; ++i) {
            float t = (float)i / rate;
            float w = glass_rf(s) * 2.f - 1.f;
            hp = 0.85f * (hp + w - prev);
            prev = w;
            float env = std::exp(-t * 22.f) * std::min(1.f, t * 2000.f) + 0.25f * std::exp(-t * 5.f);
            float v = hp * env * 0.8f;
            /* a dull thud under it */
            lp += ((glass_rf(s) * 2.f - 1.f) - lp) * 0.02f;
            v += lp * std::exp(-t * 30.f) * 2.5f;
            L[i] += v; R[i] += v;
        }
        /* pieces: many early, fewer later as they fall and land */
        for (int p = 0; p < 90; ++p) {
            float u = glass_rf(s);
            float t0 = 0.01f + u * u * 1.4f;
            glass_ping(L, R, rate, t0, (0.25f + 0.5f * glass_rf(s)) * (1.f - t0 * 0.45f), glass_rf(s) * 1.6f - 0.8f, s);
        }
    } else if (kind == 1) {
        for (int i = 0; i < n; ++i) {
            float t = (float)i / rate;
            float v = (glass_rf(s) * 2.f - 1.f) * std::exp(-t * 400.f);
            L[i] += v; R[i] += v;
        }
        for (int p = 0; p < 4; ++p) glass_ping(L, R, rate, 0.002f + 0.03f * glass_rf(s), 0.5f, glass_rf(s) * 0.6f - 0.3f, s);
    } else {
        int pings = 1 + (int)(glass_rf(s) * 2.5f);
        for (int p = 0; p < pings; ++p) glass_ping(L, R, rate, 0.002f + 0.06f * p * glass_rf(s), 0.7f, glass_rf(s) - 0.5f, s);
    }
    return glass_pack(L, R);
}

static void glass_sound(int kind, float x, float y, float z, float gain) {
    static std::vector<int16_t> pcm[3][4];
    static unsigned pick = 0;
    int v = (int)(++pick % (kind == 0 ? 3u : 4u));
    if (pcm[kind][v].empty()) pcm[kind][v] = glass_synth(kind, (unsigned)(kind * 16 + v + 1));
    char key[32];
    std::snprintf(key, sizeof(key), "<glass:%d:%d>", kind, v);
    sfx_play_pcm_at(key, pcm[kind][v], 32000, x, y, z, kind == 0 ? 2400 : 1200, gain);
}

/* ---------------- cracks ---------------- */

struct GlassImg { int rev = -1; std::vector<uint8_t> rgb; };
static std::unordered_map<int, GlassImg> g_glassImg;   /* by slot */

/* lines with soft edges into a float map (max) */
static void glass_line(std::vector<float>& m, int N, float x0, float y0, float x1, float y1, float w, float v) {
    int lx = std::max(0, (int)std::floor(std::min(x0, x1) - w - 1.f));
    int hx = std::min(N - 1, (int)std::ceil(std::max(x0, x1) + w + 1.f));
    int ly = std::max(0, (int)std::floor(std::min(y0, y1) - w - 1.f));
    int hy = std::min(N - 1, (int)std::ceil(std::max(y0, y1) + w + 1.f));
    float dx = x1 - x0, dy = y1 - y0, l2 = std::max(dx * dx + dy * dy, 1e-6f);
    for (int y = ly; y <= hy; ++y)
        for (int x = lx; x <= hx; ++x) {
            float px = x + 0.5f - x0, py = y + 0.5f - y0;
            float t = std::clamp((px * dx + py * dy) / l2, 0.f, 1.f);
            float ex = px - dx * t, ey = py - dy * t;
            float d = std::sqrt(ex * ex + ey * ey);
            float a = std::clamp(1.f - (d - w * 0.5f), 0.f, 1.f) * v;
            float& o = m[(size_t)y * N + x];
            if (a > o) o = a;
        }
}

static const uint8_t* glass_crack_rgb(int slot, int* n) {
    *n = 0;
    if (!active_slot(slot)) return nullptr;
    const Entity& e = g.entities[slot];
    if (e.glassCracks.size() < 4) return nullptr;
    GlassImg& im = g_glassImg[slot];
    *n = kGlassMap;
    if (im.rev == e.glassRev && !im.rgb.empty()) return im.rgb.data();
    GlassFrame f;
    if (!glass_frame(e, f)) return nullptr;
    const int N = kGlassMap;
    std::vector<float> lines((size_t)N * N, 0.f), crush((size_t)N * N, 0.f);
    float sx = N / (2.f * f.h[0]), sy = N / (2.f * f.h[1]);
    auto mx = [&](float a) { return (a + f.h[0]) * sx; };
    auto my = [&](float b) { return (b + f.h[1]) * sy; };
    for (size_t c = 0; c + 3 < e.glassCracks.size(); c += 4) {
        float ca = e.glassCracks[c], cb = e.glassCracks[c + 1], size = e.glassCracks[c + 2];
        unsigned s = (unsigned)e.glassCracks[c + 3] * 2654435761u + 3u;
        int nr = 6 + (int)(glass_rf(s) * 5.f);
        const int steps = 8;
        std::vector<float> ray((size_t)nr * (steps + 1) * 2);
        for (int r = 0; r < nr; ++r) {
            float ang = 6.2831853f * (r + (glass_rf(s) - 0.5f) * 0.6f) / nr;
            float len = size * (0.55f + 0.5f * glass_rf(s));
            float pa = ca, pb = cb;
            ray[((size_t)r * (steps + 1)) * 2] = pa;
            ray[((size_t)r * (steps + 1)) * 2 + 1] = pb;
            for (int k = 0; k < steps; ++k) {
                ang += (glass_rf(s) - 0.5f) * 0.45f;
                float seg = len / steps;
                float na = pa + std::cos(ang) * seg, nb = pb + std::sin(ang) * seg;
                glass_line(lines, N, mx(pa), my(pb), mx(na), my(nb), 1.7f - k * 0.13f, 1.f - k * 0.06f);
                if (k > 1 && glass_rf(s) < 0.18f) {
                    /* a branch off to one side */
                    float ba = ang + (glass_rf(s) < 0.5f ? -0.6f : 0.6f), qa = na, qb = nb;
                    for (int j = 0; j < 3; ++j) {
                        ba += (glass_rf(s) - 0.5f) * 0.4f;
                        float ea = qa + std::cos(ba) * seg * 0.7f, eb = qb + std::sin(ba) * seg * 0.7f;
                        glass_line(lines, N, mx(qa), my(qb), mx(ea), my(eb), 1.0f, 0.7f);
                        qa = ea; qb = eb;
                    }
                }
                pa = na; pb = nb;
                ray[((size_t)r * (steps + 1) + k + 1) * 2] = pa;
                ray[((size_t)r * (steps + 1) + k + 1) * 2 + 1] = pb;
            }
        }
        /* rings joining neighbouring lines, slightly bowed out */
        static const int kRing[3] = { 2, 4, 6 };
        for (int ri = 0; ri < 3; ++ri) {
            if (glass_rf(s) > 0.85f) continue;
            int k = kRing[ri];
            for (int r = 0; r < nr; ++r) {
                if (glass_rf(s) > 0.75f) continue;
                int r2 = (r + 1) % nr;
                float a0 = ray[((size_t)r * (steps + 1) + k) * 2], b0 = ray[((size_t)r * (steps + 1) + k) * 2 + 1];
                float a1 = ray[((size_t)r2 * (steps + 1) + k) * 2], b1 = ray[((size_t)r2 * (steps + 1) + k) * 2 + 1];
                float ma = (a0 + a1) * 0.5f, mb = (b0 + b1) * 0.5f;
                float oa = ma - ca, ob = mb - cb, ol = std::max(std::sqrt(oa * oa + ob * ob), 1e-3f);
                float bow = size * 0.04f * (k / 6.f);
                ma += oa / ol * bow; mb += ob / ol * bow;
                glass_line(lines, N, mx(a0), my(b0), mx(ma), my(mb), 1.1f, 0.8f);
                glass_line(lines, N, mx(ma), my(mb), mx(a1), my(b1), 1.1f, 0.8f);
            }
        }
        /* the crushed patch at the point */
        float rc = size * 0.09f;
        int lx = std::max(0, (int)(mx(ca - rc * 1.4f))), hx = std::min(N - 1, (int)(mx(ca + rc * 1.4f)) + 1);
        int ly = std::max(0, (int)(my(cb - rc * 1.4f))), hy = std::min(N - 1, (int)(my(cb + rc * 1.4f)) + 1);
        for (int y = ly; y <= hy; ++y)
            for (int x = lx; x <= hx; ++x) {
                float da = (x + 0.5f) / sx - f.h[0] - ca, db = (y + 0.5f) / sy - f.h[1] - cb;
                float d = std::sqrt(da * da + db * db) / std::max(rc, 1e-3f);
                float v = std::clamp(1.3f - d, 0.f, 1.f);
                float& o = crush[(size_t)y * N + x];
                if (v > o) o = v;
            }
    }
    im.rgb.assign((size_t)N * N * 3, 0);
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            size_t i = (size_t)y * N + x;
            im.rgb[i * 3] = (uint8_t)std::lround(std::clamp(lines[i], 0.f, 1.f) * 255.f);
            im.rgb[i * 3 + 1] = (uint8_t)std::lround(std::clamp(crush[i], 0.f, 1.f) * 255.f);
            unsigned h = (unsigned)((x / 3) * 73856093u) ^ (unsigned)((y / 3) * 19349663u);
            h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
            im.rgb[i * 3 + 2] = (uint8_t)(h & 255u);
        }
    im.rev = e.glassRev;
    return im.rgb.data();
}

/* ---------------- shards ---------------- */

struct GlassShard {
    uint32_t body = kJoltInvalid;
    int src = -1;                 /* slot of the pane it came from */
    int srcId = 0;                /* that pane's id, in case the slot is reused */
    std::vector<float> pos, nrm;  /* triangles, body-local, Jolt meters */
    float age = 0.f, release = -1.f, stay = 12.f;
    RVec3 wasP = RVec3::sZero();  /* one physics step ago, to draw in between */
    Quat wasQ = Quat::sIdentity();
};
static std::vector<GlassShard> g_shards;
static unsigned g_shardSerial = 1;

struct GlassHit { int slot; float p[3]; float dir[3]; float ratio; };
struct GlassTink { float p[3]; float speed; };
static std::mutex g_glassMx;
static std::vector<GlassHit> g_glassHits;
static std::vector<GlassTink> g_glassTinks;
static float g_glassEye[3] = { 0.f, 0.f, 0.f };   /* the camera, scene px */
static bool g_glassEyeSet = false;
static float g_glassTinkWait = 0.f;

class GlassContacts : public ContactListener {
public:
    void OnContactAdded(const Body& b1, const Body& b2, const ContactManifold& m, ContactSettings& cs) override {
        RVec3 p = m.GetWorldSpaceContactPointOn1(0);
        Vec3 n = m.mWorldSpaceNormal;
        uint64 u1 = b1.GetUserData(), u2 = b2.GetUserData();
        if ((u1 & kShardTag) || (u2 & kShardTag)) {
            Vec3 rv = b2.GetPointVelocity(p) - b1.GetPointVelocity(p);
            float vn = std::fabs(rv.Dot(n));
            if (vn > 0.9f) {
                std::lock_guard<std::mutex> lk(g_glassMx);
                if (g_glassTinks.size() < 64)
                    g_glassTinks.push_back({ { (float)p.GetX(), (float)p.GetY(), (float)p.GetZ() }, vn });
            }
        }
        weigh(b1, u1, b2, p, n, cs);
        weigh(b2, u2, b1, p, n, cs);
    }

private:
    static void weigh(const Body& gb, uint64 gu, const Body& ob, RVec3Arg p, Vec3Arg n, ContactSettings& cs) {
        if (gu == 0 || (gu & kShardTag)) return;
        int slot = (int)gu - 1;
        if (slot < 0 || slot >= (int)g.entities.size()) return;
        const Entity& e = g.entities[slot];
        if (!glass_wants_body(e)) return;
        Vec3 rv = ob.GetPointVelocity(p) - gb.GetPointVelocity(p);
        float vn = std::fabs(rv.Dot(n));
        float mo = ob.IsDynamic() ? 1.f / std::max(ob.GetMotionProperties()->GetInverseMass(), 1e-6f) : 0.f;
        float mg = gb.IsDynamic() ? 1.f / std::max(gb.GetMotionProperties()->GetInverseMass(), 1e-6f) : 0.f;
        float meff = mo > 0.f && mg > 0.f ? mo * mg / (mo + mg) : std::max(mo, mg);
        if (meff <= 0.f) return;
        float ratio = vn * std::sqrt(meff) / glass_threshold(e);
        if (ratio < 0.2f) return;
        /* breaking: what hit it carries on through */
        if ((ratio >= 1.f || e.glassDamage + ratio * 0.45f >= 1.f) && ob.IsDynamic()) cs.mIsSensor = true;
        Vec3 d = rv.Length() > 1e-4f ? rv.Normalized() : -n;
        std::lock_guard<std::mutex> lk(g_glassMx);
        if (g_glassHits.size() < 64)
            g_glassHits.push_back({ slot, { (float)p.GetX(), (float)p.GetY(), (float)p.GetZ() },
                                    { d.GetX(), d.GetY(), d.GetZ() }, ratio });
    }
};
static GlassContacts g_glassContacts;

static float glass_ppm() { return g.pixelsPerMeter < 1.f ? 50.f : g.pixelsPerMeter; }

static void glass_remove_shard(GlassShard& s) {
    if (s.body != kJoltInvalid && g_jolt.system) {
        BodyInterface& bi = g_jolt.system->GetBodyInterface();
        bi.RemoveBody(BodyID(s.body));
        bi.DestroyBody(BodyID(s.body));
    }
    s.body = kJoltInvalid;
}

typedef std::vector<std::pair<float, float>> GPoly;

static GPoly glass_clip(const GPoly& in, int axis, float lim, bool keepBelow) {
    GPoly out;
    size_t n = in.size();
    for (size_t i = 0; i < n; ++i) {
        const auto& A = in[i];
        const auto& B = in[(i + 1) % n];
        float a = axis == 0 ? A.first : A.second, b = axis == 0 ? B.first : B.second;
        bool ia = keepBelow ? a <= lim : a >= lim, ib = keepBelow ? b <= lim : b >= lim;
        if (ia) out.push_back(A);
        if (ia != ib) {
            float t = (lim - a) / (b - a);
            out.push_back({ A.first + (B.first - A.first) * t, A.second + (B.second - A.second) * t });
        }
    }
    return out;
}

static float glass_area(const GPoly& p) {
    float s = 0.f;
    for (size_t i = 0; i < p.size(); ++i) {
        const auto& A = p[i];
        const auto& B = p[(i + 1) % p.size()];
        s += A.first * B.second - B.first * A.second;
    }
    return 0.5f * s;
}

/* One piece: a prism of poly (pane-local px around the center) through the
   pane's thickness, as a Jolt convex hull. */
static void glass_add_shard(int slot, const GlassFrame& f, GPoly poly, const float push[3],
                            float spin, bool stuck, unsigned& rs) {
    if (poly.size() < 3) return;
    if (glass_area(poly) < 0.f) std::reverse(poly.begin(), poly.end());
    float ppm = glass_ppm();
    float ca = 0.f, cb = 0.f;
    for (auto& v : poly) { ca += v.first; cb += v.second; }
    ca /= poly.size(); cb /= poly.size();
    float th = std::max(f.h[2] * 2.f / ppm, 0.002f);   /* seen thickness, m */
    float pth = std::max(th, 0.012f);                   /* physics: no thinner than 12 mm */
    Array<Vec3> pts;
    for (auto& v : poly) {
        float x = (v.first - ca) / ppm, y = (v.second - cb) / ppm;
        pts.push_back(Vec3(x, y, pth * 0.5f));
        pts.push_back(Vec3(x, y, -pth * 0.5f));
    }
    ConvexHullShapeSettings hs(pts, std::min(0.004f, pth * 0.25f));
    hs.SetDensity(2500.f);
    ShapeSettings::ShapeResult r = hs.Create();
    if (!r.IsValid()) return;
    RVec3 pos((f.c[0] + f.ax[0][0] * ca + f.ax[1][0] * cb) / ppm,
              (f.c[1] + f.ax[0][1] * ca + f.ax[1][1] * cb) / ppm,
              (f.c[2] + f.ax[0][2] * ca + f.ax[1][2] * cb) / ppm);
    Mat44 rm(Vec4(f.ax[0][0], f.ax[0][1], f.ax[0][2], 0.f), Vec4(f.ax[1][0], f.ax[1][1], f.ax[1][2], 0.f),
             Vec4(f.ax[2][0], f.ax[2][1], f.ax[2][2], 0.f), Vec4(0.f, 0.f, 0.f, 1.f));
    Quat q = rm.GetQuaternion().Normalized();
    BodyCreationSettings bs(r.Get(), pos, q, stuck ? EMotionType::Kinematic : EMotionType::Dynamic, JoltLayers::MOVING);
    bs.mAllowDynamicOrKinematic = true;
    bs.mFriction = 0.55f;
    bs.mRestitution = 0.12f;
    bs.mAngularDamping = 0.25f;
    bs.mMotionQuality = EMotionQuality::LinearCast;
    bs.mUserData = kShardTag | (uint64)(g_shardSerial++ & 0xffffffu);
    if (!stuck) {
        bs.mLinearVelocity = Vec3(push[0], push[1], push[2]);
        bs.mAngularVelocity = Vec3(glass_rf(rs) - 0.5f, glass_rf(rs) - 0.5f, glass_rf(rs) - 0.5f) * (2.f * spin);
    }
    BodyID id = g_jolt.system->GetBodyInterface().CreateAndAddBody(bs, EActivation::Activate);
    if (id.IsInvalid()) return;
    GlassShard s;
    s.body = id.GetIndexAndSequenceNumber();
    s.wasP = pos;
    s.wasQ = q;
    s.src = slot;
    s.srcId = g.entities[slot].id;
    s.stay = (float)g.entities[slot].glassStay;
    s.release = stuck ? 0.15f + 1.05f * glass_rf(rs) : -1.f;
    /* the seen prism: two faces and the sides */
    size_t k = poly.size();
    auto put = [&](float x, float y, float z, float nx, float ny, float nz) {
        s.pos.push_back(x); s.pos.push_back(y); s.pos.push_back(z);
        s.nrm.push_back(nx); s.nrm.push_back(ny); s.nrm.push_back(nz);
    };
    float hz = th * 0.5f;
    for (size_t i = 1; i + 1 < k; ++i) {
        float x0 = (poly[0].first - ca) / ppm, y0 = (poly[0].second - cb) / ppm;
        float x1 = (poly[i].first - ca) / ppm, y1 = (poly[i].second - cb) / ppm;
        float x2 = (poly[i + 1].first - ca) / ppm, y2 = (poly[i + 1].second - cb) / ppm;
        put(x0, y0, hz, 0, 0, 1); put(x1, y1, hz, 0, 0, 1); put(x2, y2, hz, 0, 0, 1);
        put(x0, y0, -hz, 0, 0, -1); put(x2, y2, -hz, 0, 0, -1); put(x1, y1, -hz, 0, 0, -1);
    }
    for (size_t i = 0; i < k; ++i) {
        float x0 = (poly[i].first - ca) / ppm, y0 = (poly[i].second - cb) / ppm;
        float x1 = (poly[(i + 1) % k].first - ca) / ppm, y1 = (poly[(i + 1) % k].second - cb) / ppm;
        float ex = x1 - x0, ey = y1 - y0, el = std::max(std::sqrt(ex * ex + ey * ey), 1e-6f);
        float nx = ey / el, ny = -ex / el;
        put(x0, y0, hz, nx, ny, 0); put(x0, y0, -hz, nx, ny, 0); put(x1, y1, -hz, nx, ny, 0);
        put(x0, y0, hz, nx, ny, 0); put(x1, y1, -hz, nx, ny, 0); put(x1, y1, hz, nx, ny, 0);
    }
    g_shards.push_back(std::move(s));
}

/* Breaks the pane at (a, b) (pane-local px), the hit going along dir
   (Jolt frame, unit), ratio times as hard as it takes. */
static void glass_shatter(int slot, float ha, float hb, const float dir[3], float ratio) {
    Entity& e = g.entities[slot];
    GlassFrame f;
    if (!glass_frame(e, f)) return;
    if (jolt_has(e)) jolt_destroy_body(e);
    e.glassBroken = true;
    e.glassRev++;
    float ppm = glass_ppm();
    unsigned rs = (unsigned)(e.id * 7919 + e.glassRev * 104729 + (int)(ha * 13.f) + (int)(hb * 17.f));
    float W = f.h[0], H = f.h[1];
    ha = std::clamp(ha, -W, W);
    hb = std::clamp(hb, -H, H);
    float far_ = 0.f;
    for (int c = 0; c < 4; ++c) {
        float x = (c & 1 ? W : -W) - ha, y = (c & 2 ? H : -H) - hb;
        far_ = std::max(far_, std::sqrt(x * x + y * y));
    }
    float amt = e.glassShards / 100.f;
    int K = 6 + (int)std::lround(amt * 12.f) + (int)std::min(4.f, (ratio - 1.f) * 2.f + 0.5f);
    K = std::clamp(K, 5, 22);
    int M = 3 + (int)std::lround(amt * 4.f);
    float r0 = std::min(far_ * 0.5f, std::max(0.035f * ppm, far_ * 0.03f));
    std::vector<float> ang((size_t)K), rad((size_t)K * M);
    for (int i = 0; i < K; ++i) ang[(size_t)i] = 6.2831853f * (i + (glass_rf(rs) - 0.5f) * 0.55f) / K;
    for (int j = 0; j < M; ++j) {
        float base = j == M - 1 ? far_ * 1.05f : r0 * std::pow(far_ / r0, (float)j / (M - 1));
        for (int i = 0; i < K; ++i)
            rad[(size_t)i * M + j] = j == M - 1 ? base : base * (0.82f + 0.36f * glass_rf(rs));
    }
    auto P = [&](int i, int j) {
        i = (i + K) % K;
        float r = rad[(size_t)i * M + j];
        return std::make_pair(ha + std::cos(ang[(size_t)i]) * r, hb + std::sin(ang[(size_t)i]) * r);
    };
    float minA = (0.012f * ppm) * (0.012f * ppm);
    float hitPush = 2.4f * std::clamp(ratio, 1.f, 4.f);
    bool moving = std::fabs(f.vel[0]) + std::fabs(f.vel[1]) + std::fabs(f.vel[2]) > 0.05f;
    int made = 0;
    for (int j = 0; j < M && made < 160; ++j)
        for (int i = 0; i < K && made < 160; ++i) {
            GPoly poly;
            if (j == 0) poly = { { ha, hb }, P(i, 0), P(i + 1, 0) };
            else poly = { P(i, j - 1), P(i, j), P(i + 1, j), P(i + 1, j - 1) };
            bool touched = false;
            for (auto& v : poly)
                if (std::fabs(v.first) > W || std::fabs(v.second) > H) touched = true;
            poly = glass_clip(poly, 0, W, true);
            poly = glass_clip(poly, 0, -W, false);
            poly = glass_clip(poly, 1, H, true);
            poly = glass_clip(poly, 1, -H, false);
            if (poly.size() < 3 || std::fabs(glass_area(poly)) < minA) continue;
            float ca = 0.f, cb = 0.f;
            for (auto& v : poly) { ca += v.first; cb += v.second; }
            ca /= poly.size(); cb /= poly.size();
            float dm = std::sqrt((ca - ha) * (ca - ha) + (cb - hb) * (cb - hb)) / ppm;   /* m from the hit */
            float k = hitPush * std::exp(-dm / 0.35f);
            float oa = (ca - ha) / ppm, ob = (cb - hb) / ppm, ol = std::max(std::sqrt(oa * oa + ob * ob), 1e-3f);
            float push[3];
            for (int c = 0; c < 3; ++c)
                push[c] = f.vel[c] + dir[c] * k
                        + (f.ax[0][c] * oa + f.ax[1][c] * ob) / ol * k * 0.35f
                        + (glass_rf(rs) - 0.5f) * 0.3f;
            bool stuck = !moving && touched && dm > far_ / ppm * 0.45f && glass_rf(rs) < 0.55f;
            glass_add_shard(slot, f, poly, push, 1.f + k * 2.f, stuck, rs);
            ++made;
        }
    /* too many about: the oldest start to go */
    int over = (int)g_shards.size() - kGlassMaxShards;
    for (int i = 0; i < (int)g_shards.size() && over > 0; ++i, --over)
        g_shards[(size_t)i].stay = std::min(g_shards[(size_t)i].stay, g_shards[(size_t)i].age + 0.8f);
    float sx = f.c[0] + f.ax[0][0] * ha + f.ax[1][0] * hb;
    float sy = f.c[1] + f.ax[0][1] * ha + f.ax[1][1] * hb;
    float sz = f.c[2] + f.ax[0][2] * ha + f.ax[1][2] * hb;
    glass_sound(0, sx, -sy, -sz, std::clamp(0.6f + 0.2f * ratio, 0.6f, 1.f));
}

/* A hit at scene point (x, y, z), going along dir (Jolt frame), ratio
   times what the glass takes. */
static void glass_apply_hit(int slot, float x, float y, float z, const float dir[3], float ratio) {
    if (!active_slot(slot)) return;
    Entity& e = g.entities[slot];
    if (!glass_breakable(e) || e.glassBroken) return;
    GlassFrame f;
    if (!glass_frame(e, f)) return;
    float a, b, n;
    glass_local(f, x, y, z, a, b, n);
    a = std::clamp(a, -f.h[0], f.h[0]);
    b = std::clamp(b, -f.h[1], f.h[1]);
    if (ratio >= 1.f || e.glassDamage + ratio * 0.45f >= 1.f) {
        if (jolt_active()) glass_shatter(slot, a, b, dir, std::max(ratio, 1.f));
        return;
    }
    if (ratio < 0.2f) return;
    float ppm = glass_ppm();
    float size = std::clamp((0.12f + 0.6f * ratio) * ppm, 8.f, 1.4f * std::max(f.h[0], f.h[1]));
    e.glassCracks.push_back(a);
    e.glassCracks.push_back(b);
    e.glassCracks.push_back(size);
    e.glassCracks.push_back((float)((e.glassRev * 31 + (int)e.glassCracks.size() * 17 + e.id) & 0xffff));
    if (e.glassCracks.size() > 4 * 12) e.glassCracks.erase(e.glassCracks.begin(), e.glassCracks.begin() + 4);
    e.glassDamage = std::min(1.f, e.glassDamage + ratio * 0.45f);
    e.glassRev++;
    glass_sound(1, x, y, z, std::clamp(0.4f + 0.5f * ratio, 0.4f, 0.9f));
}

/* ---------------- Play ---------------- */

static void glass_clear_shards() {
    for (GlassShard& s : g_shards) glass_remove_shard(s);
    g_shards.clear();
    std::lock_guard<std::mutex> lk(g_glassMx);
    g_glassHits.clear();
    g_glassTinks.clear();
}

/* every pane whole again, no cracks */
static void glass_restore_all() {
    for (Entity& e : g.entities) {
        if (e.glassBroken || !e.glassCracks.empty() || e.glassDamage > 0.f) e.glassRev++;
        e.glassBroken = false;
        e.glassDamage = 0.f;
        e.glassCracks.clear();
    }
    g_glassImg.clear();
}

static void glass_jolt_begin() {
    glass_clear_shards();
    glass_restore_all();
    if (g_jolt.system) g_jolt.system->SetContactListener(&g_glassContacts);
}

static void glass_jolt_end() {
    glass_clear_shards();
    if (g_jolt.system) g_jolt.system->SetContactListener(nullptr);
    glass_restore_all();
}

/* before each physics step */
static void glass_jolt_before() {
    if (g_shards.empty()) return;
    BodyInterface& bi = g_jolt.system->GetBodyInterfaceNoLock();
    for (GlassShard& s : g_shards)
        if (s.body != kJoltInvalid) bi.GetPositionAndRotation(BodyID(s.body), s.wasP, s.wasQ);
}

/* after the physics steps of a frame: hits become cracks or breaks, pieces land,
   hang on, shrink and go */
static void glass_jolt_after(float dt) {
    std::vector<GlassHit> hits;
    std::vector<GlassTink> tinks;
    {
        std::lock_guard<std::mutex> lk(g_glassMx);
        hits.swap(g_glassHits);
        tinks.swap(g_glassTinks);
    }
    float ppm = glass_ppm();
    /* one hit per pane per frame: the hardest */
    std::sort(hits.begin(), hits.end(), [](const GlassHit& a, const GlassHit& b) { return a.ratio > b.ratio; });
    std::vector<int> done;
    for (const GlassHit& h : hits) {
        if (std::find(done.begin(), done.end(), h.slot) != done.end()) continue;
        done.push_back(h.slot);
        glass_apply_hit(h.slot, h.p[0] * ppm, -h.p[1] * ppm, -h.p[2] * ppm, h.dir, h.ratio);
    }
    g_glassTinkWait -= dt;
    for (const GlassTink& t : tinks) {
        if (g_glassTinkWait > 0.f) break;
        g_glassTinkWait = 0.035f;
        glass_sound(2, t.p[0] * ppm, -t.p[1] * ppm, -t.p[2] * ppm, std::clamp(t.speed / 5.f, 0.12f, 0.6f));
    }
    if (g_shards.empty() || !g_jolt.system) return;
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    unsigned rs = g_shardSerial * 2654435761u;
    for (GlassShard& s : g_shards) {
        s.age += dt;
        if (s.release >= 0.f && s.age >= s.release && s.body != kJoltInvalid) {
            s.release = -1.f;
            BodyID id(s.body);
            bi.SetMotionType(id, EMotionType::Dynamic, EActivation::Activate);
            bi.SetLinearVelocity(id, Vec3(glass_rf(rs) - 0.5f, -0.2f, glass_rf(rs) - 0.5f) * 0.4f);
            bi.SetAngularVelocity(id, Vec3(glass_rf(rs) - 0.5f, glass_rf(rs) - 0.5f, glass_rf(rs) - 0.5f));
        }
        if (s.body != kJoltInvalid && bi.GetPosition(BodyID(s.body)).GetY() < -500.0) s.stay = s.age;
    }
    for (size_t i = 0; i < g_shards.size();) {
        GlassShard& s = g_shards[i];
        if (s.stay < 120.f && s.age >= s.stay) {
            glass_remove_shard(s);
            g_shards.erase(g_shards.begin() + (long)i);
        } else {
            ++i;
        }
    }
}

/* The pieces as world triangles for the renderer (render units: Jolt
   meters times ppm / 32), those from pane slot src only (or, with src -1,
   those whose pane is gone). They shrink over their last 0.8 s. */
static void glass_shard_tris(int src, float toRender, std::vector<float>& pos, std::vector<float>& nrm) {
    if (!g_jolt.system) return;
    BodyInterface& bi = g_jolt.system->GetBodyInterfaceNoLock();
    for (const GlassShard& s : g_shards) {
        bool mine = active_slot(s.src) && g.entities[s.src].id == s.srcId;
        if (src >= 0 ? (!mine || s.src != src) : mine) continue;
        if (s.body == kJoltInvalid) continue;
        RVec3 p;
        Quat q;
        bi.GetPositionAndRotation(BodyID(s.body), p, q);
        if (g_physAlpha < 1.f) {
            p = s.wasP + (p - s.wasP) * g_physAlpha;
            q = s.wasQ.SLERP(q, g_physAlpha).Normalized();
        }
        float k = s.stay < 120.f ? std::clamp((s.stay - s.age) / 0.8f, 0.f, 1.f) : 1.f;
        if (k <= 0.f) continue;
        Mat44 m = Mat44::sRotationTranslation(q, Vec3((float)p.GetX(), (float)p.GetY(), (float)p.GetZ()));
        for (size_t i = 0; i + 2 < s.pos.size(); i += 3) {
            Vec3 v = m * Vec3(s.pos[i] * k, s.pos[i + 1] * k, s.pos[i + 2] * k);
            Vec3 n = m.Multiply3x3(Vec3(s.nrm[i], s.nrm[i + 1], s.nrm[i + 2]));
            pos.push_back(v.GetX() * toRender); pos.push_back(v.GetY() * toRender); pos.push_back(v.GetZ() * toRender);
            nrm.push_back(n.GetX()); nrm.push_back(n.GetY()); nrm.push_back(n.GetZ());
        }
    }
}

/* the panes the pieces came from (still there), and -1 for any whose pane
   is gone */
static void glass_shard_sources(std::vector<int>& out) {
    out.clear();
    bool orphan = false;
    for (const GlassShard& s : g_shards) {
        bool mine = active_slot(s.src) && g.entities[s.src].id == s.srcId;
        if (!mine) { orphan = true; continue; }
        if (std::find(out.begin(), out.end(), s.src) == out.end()) out.push_back(s.src);
    }
    if (orphan) out.push_back(-1);
}

} // namespace

static void glass_on_scene_load() { g_glassImg.clear(); }

/* the renderer's camera, so a script's hit comes from where you look */
static void glass_note_eye(float x, float y, float z) {
    g_glassEye[0] = x; g_glassEye[1] = y; g_glassEye[2] = z;
    g_glassEyeSet = true;
}

/* ---------------- API ---------------- */

/* which: 0 glass on, 1 frost, 2 bend, 3 tint, 4 breakable, 5 strength,
   6 shards, 7 seconds the shards stay */
extern "C" int engine_entity_glass(int s, int which) {
    if (!active_slot(s)) return 0;
    const Entity& e = g.entities[s];
    switch (which) {
    case 0: return e.glass;
    case 1: return e.glassFrost;
    case 2: return e.glassBend;
    case 3: return e.glassTint;
    case 4: return e.glassBreak;
    case 5: return e.glassStrength;
    case 6: return e.glassShards;
    case 7: return e.glassStay;
    default: return 0;
    }
}

extern "C" void engine_entity_set_glass(int s, int which, int v) {
    if (!active_slot(s)) return;
    Entity& e = g.entities[s];
    bool body = glass_wants_body(e);
    switch (which) {
    case 0: e.glass = v ? 1 : 0; break;
    case 1: e.glassFrost = std::clamp(v, 0, 100); break;
    case 2: e.glassBend = std::clamp(v, 0, 100); break;
    case 3: e.glassTint = std::clamp(v, 0, 100); break;
    case 4: e.glassBreak = v ? 1 : 0; break;
    case 5: e.glassStrength = std::clamp(v, 0, 100); break;
    case 6: e.glassShards = std::clamp(v, 0, 100); break;
    case 7: e.glassStay = std::clamp(v, 2, 120); break;
    default: break;
    }
    /* turned breakable (or not) while playing: give it its body, or take it */
    if (jolt_active() && body != glass_wants_body(e) && !e.hasBody) jolt_rebuild_body(s);
}

/* A hit on glass at scene point x, y, z: power is how hard, in percent of
   what the glass takes (100 or more shatters it; 20..99 cracks it, and
   cracks add up). It comes from the camera. 1 if it was glass that can
   break and still whole. */
extern "C" int engine_glass_hit(int s, float x, float y, float z, float power) {
    if (!active_slot(s)) return 0;
    Entity& e = g.entities[s];
    if (!glass_breakable(e) || e.glassBroken || !jolt_active()) return 0;
    float dir[3] = { 0.f, 0.f, -1.f };
    GlassFrame f;
    if (glass_frame(e, f)) {
        float d[3] = { f.ax[2][0], f.ax[2][1], f.ax[2][2] };
        if (g_glassEyeSet) {
            float v[3] = { x - g_glassEye[0], -(y - g_glassEye[1]), -(z - g_glassEye[2]) };
            float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (l > 1e-3f) { d[0] = v[0] / l; d[1] = v[1] / l; d[2] = v[2] / l; }
        }
        dir[0] = d[0]; dir[1] = d[1]; dir[2] = d[2];
    }
    glass_apply_hit(s, x, y, z, dir, std::max(power, 0.f) / 100.f);
    return 1;
}

/* Shatter it from its middle (or its last crack). */
extern "C" int engine_glass_break(int s) {
    if (!active_slot(s)) return 0;
    const Entity& e = g.entities[s];
    if (!glass_breakable(e) || e.glassBroken || !jolt_active()) return 0;
    float a = 0.f, b = 0.f;
    if (e.glassCracks.size() >= 4) { a = e.glassCracks[e.glassCracks.size() - 4]; b = e.glassCracks[e.glassCracks.size() - 3]; }
    GlassFrame f;
    if (!glass_frame(e, f)) return 0;
    float dir[3] = { -f.ax[2][0], -f.ax[2][1], -f.ax[2][2] };
    glass_shatter(s, a, b, dir, 1.2f);
    return 1;
}

/* Whole again: no cracks, and solid while playing. */
extern "C" void engine_glass_repair(int s) {
    if (!active_slot(s)) return;
    Entity& e = g.entities[s];
    bool was = e.glassBroken;
    e.glassBroken = false;
    e.glassDamage = 0.f;
    e.glassCracks.clear();
    e.glassRev++;
    g_glassImg.erase(s);
    if (was && jolt_active() && glass_wants_body(e) && !jolt_has(e)) jolt_create_body(s);
}

extern "C" int engine_glass_broken(int s) {
    return active_slot(s) && g.entities[s].glassBroken ? 1 : 0;
}

/* 0..100: how close the cracks have brought it to breaking */
extern "C" int engine_glass_damage(int s) {
    if (!active_slot(s)) return 0;
    const Entity& e = g.entities[s];
    return e.glassBroken ? 100 : (int)std::lround(e.glassDamage * 100.f);
}

extern "C" int engine_glass_shard_count() { return (int)g_shards.size(); }
