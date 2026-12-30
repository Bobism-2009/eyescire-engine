/* Skeletons and animation clips. Included by render3d.inl inside namespace
   r3d, before the model loaders.

   A Rig belongs to a Model that can move: a character with a skin, or parts
   that move as a whole. Its vertices are kept in the pose they were bound in,
   each following up to four joints. A joint is a node of the file plus the
   matrix that takes a bind-pose point into that node's space.

   Everything here is in the file's own space (meters, y up). rig_palette
   turns a pose into matrices for the unit space models are drawn in. */

struct Quat { float x = 0, y = 0, z = 0, w = 1; };

static Quat q_mul(Quat a, Quat b) {
    return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
             a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
             a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
             a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
}
static Quat q_inv(Quat q) { return { -q.x, -q.y, -q.z, q.w }; }
static float q_dot(Quat a, Quat b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
static Quat q_norm(Quat q) {
    float l = std::sqrt(q_dot(q, q));
    if (!(l > 1e-8f)) return {};
    l = 1.f / l;
    return { q.x * l, q.y * l, q.z * l, q.w * l };
}
static Quat q_slerp(Quat a, Quat b, float t) {
    float d = q_dot(a, b);
    if (d < 0) { b = { -b.x, -b.y, -b.z, -b.w }; d = -d; }
    float ka = 1.f - t, kb = t;
    if (d < 0.9995f) {
        float th = std::acos(std::min(d, 1.f)), s = std::sin(th);
        ka = std::sin(ka * th) / s;
        kb = std::sin(kb * th) / s;
    }
    return q_norm({ a.x * ka + b.x * kb, a.y * ka + b.y * kb, a.z * ka + b.z * kb, a.w * ka + b.w * kb });
}
static V3 q_rot(Quat q, V3 v) {
    V3 u = v3(q.x, q.y, q.z), c = cross(u, v) * 2.f;
    return v + c * q.w + cross(u, c);
}

struct Trs { V3 t{ 0, 0, 0 }; Quat r; V3 s{ 1, 1, 1 }; };

/* Column-major, like the rest of the engine; the bottom row is 0 0 0 1. */
struct Mat { float m[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }; };

static Mat m_mul(const Mat& a, const Mat& b) {
    Mat o;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 3; ++r)
            o.m[c * 4 + r] = a.m[r] * b.m[c * 4] + a.m[4 + r] * b.m[c * 4 + 1] + a.m[8 + r] * b.m[c * 4 + 2]
                           + (c == 3 ? a.m[12 + r] : 0.f);
    return o;
}
static V3 m_dir(const Mat& a, V3 v) {
    return v3(a.m[0] * v.x + a.m[4] * v.y + a.m[8] * v.z, a.m[1] * v.x + a.m[5] * v.y + a.m[9] * v.z,
              a.m[2] * v.x + a.m[6] * v.y + a.m[10] * v.z);
}
static V3 m_at(const Mat& a) { return v3(a.m[12], a.m[13], a.m[14]); }
static V3 m_point(const Mat& a, V3 v) { return m_dir(a, v) + m_at(a); }
static float m_det(const Mat& a) {
    const float* m = a.m;
    return m[0] * (m[5] * m[10] - m[9] * m[6]) - m[4] * (m[1] * m[10] - m[9] * m[2]) + m[8] * (m[1] * m[6] - m[5] * m[2]);
}
static Mat m_inv(const Mat& a) {
    const float* m = a.m;
    float d = m_det(a);
    if (std::fabs(d) < 1e-20f) return Mat{};
    d = 1.f / d;
    Mat o;
    o.m[0] = (m[5] * m[10] - m[9] * m[6]) * d;  o.m[4] = (m[8] * m[6] - m[4] * m[10]) * d; o.m[8] = (m[4] * m[9] - m[8] * m[5]) * d;
    o.m[1] = (m[9] * m[2] - m[1] * m[10]) * d;  o.m[5] = (m[0] * m[10] - m[8] * m[2]) * d; o.m[9] = (m[8] * m[1] - m[0] * m[9]) * d;
    o.m[2] = (m[1] * m[6] - m[5] * m[2]) * d;   o.m[6] = (m[4] * m[2] - m[0] * m[6]) * d;  o.m[10] = (m[0] * m[5] - m[4] * m[1]) * d;
    V3 t = m_dir(o, m_at(a));
    o.m[12] = -t.x; o.m[13] = -t.y; o.m[14] = -t.z;
    return o;
}
/* Takes normals along with a: the cofactors, so a mirrored matrix is fine too. */
static V3 m_normal(const Mat& a, V3 n) {
    const float* m = a.m;
    V3 x = v3(m[0], m[1], m[2]), y = v3(m[4], m[5], m[6]), z = v3(m[8], m[9], m[10]);
    V3 o = cross(y, z) * n.x + cross(z, x) * n.y + cross(x, y) * n.z;
    return m_det(a) < 0 ? o * -1.f : o;
}
static Mat m_trs(const Trs& p) {
    Mat o;
    V3 x = q_rot(p.r, v3(p.s.x, 0, 0)), y = q_rot(p.r, v3(0, p.s.y, 0)), z = q_rot(p.r, v3(0, 0, p.s.z));
    float v[16] = { x.x, x.y, x.z, 0, y.x, y.y, y.z, 0, z.x, z.y, z.z, 0, p.t.x, p.t.y, p.t.z, 1 };
    std::memcpy(o.m, v, sizeof(v));
    return o;
}
static Quat m_quat(const Mat& a) {
    V3 x = norm(v3(a.m[0], a.m[1], a.m[2])), y = v3(a.m[4], a.m[5], a.m[6]);
    if (m_det(a) < 0) x = x * -1.f;
    y = norm(y - x * dot(x, y));
    V3 z = cross(x, y);
    float t = x.x + y.y + z.z;
    Quat q;
    if (t > 0) {
        float s = std::sqrt(t + 1.f) * 2.f;
        q = { (y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, s * 0.25f };
    } else if (x.x > y.y && x.x > z.z) {
        float s = std::sqrt(1.f + x.x - y.y - z.z) * 2.f;
        q = { s * 0.25f, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s };
    } else if (y.y > z.z) {
        float s = std::sqrt(1.f + y.y - x.x - z.z) * 2.f;
        q = { (y.x + x.y) / s, s * 0.25f, (z.y + y.z) / s, (z.x - x.z) / s };
    } else {
        float s = std::sqrt(1.f + z.z - x.x - y.y) * 2.f;
        q = { (z.x + x.z) / s, (z.y + y.z) / s, s * 0.25f, (x.y - y.x) / s };
    }
    return q_norm(q);
}

struct RigNode {
    std::string name;
    int parent = -1;         /* always before its children */
    Trs rest;
    bool bone = false;
};
struct RigJoint { int node = 0; Mat inv; };
struct RigTrack {
    int node = 0;
    std::vector<float> tt, rt, st;       /* key times, seconds */
    std::vector<V3> t, s;
    std::vector<Quat> r;
};
struct RigClip {
    std::string name;
    float len = 0;
    std::vector<RigTrack> tracks;
};
typedef std::vector<Trs> RigPose;        /* one per node, relative to its parent */

struct Rig {
    std::vector<RigNode> nodes;
    std::vector<RigJoint> joints;
    std::vector<RigClip> clips;
    V3 mid{ 0, 0, 0 };                   /* unit space = (p - mid) / ext */
    float ext = 1;
    int hips = -1;                       /* the node that carries the whole body */
    /* next to Model::pos */
    std::vector<V3> bind;
    std::vector<std::array<uint16_t, 4>> jo;
    std::vector<std::array<float, 4>> we;
    std::vector<V3> bindCn;              /* next to Model::cn */
};

static void rig_rest(const Rig& r, RigPose& p) {
    p.resize(r.nodes.size());
    for (size_t i = 0; i < p.size(); ++i) p[i] = r.nodes[i].rest;
}

static void rig_world(const Rig& r, const RigPose& p, std::vector<Mat>& w) {
    w.resize(r.nodes.size());
    for (size_t i = 0; i < w.size(); ++i) {
        Mat l = m_trs(p[i]);
        int up = r.nodes[i].parent;
        w[i] = up >= 0 ? m_mul(w[(size_t)up], l) : l;
    }
}

/* The key before t, and how far t is toward the next one. */
static size_t rig_key(const std::vector<float>& tt, float t, float& f) {
    f = 0;
    if (tt.size() < 2 || t <= tt.front()) return 0;
    if (t >= tt.back()) return tt.size() - 1;
    size_t i = (size_t)(std::upper_bound(tt.begin(), tt.end(), t) - tt.begin()) - 1;
    float d = tt[i + 1] - tt[i];
    f = d > 1e-7f ? (t - tt[i]) / d : 0.f;
    return i;
}

static void rig_track_at(const RigTrack& k, float t, Trs& o) {
    float f = 0;
    if (!k.t.empty()) {
        size_t i = rig_key(k.tt, t, f);
        o.t = f > 0 ? k.t[i] + (k.t[i + 1] - k.t[i]) * f : k.t[i];
    }
    if (!k.r.empty()) {
        size_t i = rig_key(k.rt, t, f);
        o.r = f > 0 ? q_slerp(k.r[i], k.r[i + 1], f) : k.r[i];
    }
    if (!k.s.empty()) {
        size_t i = rig_key(k.st, t, f);
        o.s = f > 0 ? k.s[i] + (k.s[i + 1] - k.s[i]) * f : k.s[i];
    }
}

/* Sets p to the clip at t seconds; nodes it does not move keep their rest.
   inPlace takes the walking distance out of the hips, up and down stay. */
static void rig_sample(const Rig& r, const RigClip& c, float t, bool inPlace, RigPose& p) {
    rig_rest(r, p);
    for (const RigTrack& k : c.tracks) {
        rig_track_at(k, t, p[(size_t)k.node]);
        if (!inPlace || k.node != r.hips || k.t.empty()) continue;
        Mat up;
        for (int n = r.nodes[(size_t)r.hips].parent; n >= 0; n = r.nodes[(size_t)n].parent)
            up = m_mul(m_trs(r.nodes[(size_t)n].rest), up);
        V3 d = m_dir(up, p[(size_t)k.node].t - k.t.front());
        d.y = 0;
        p[(size_t)k.node].t = p[(size_t)k.node].t - m_dir(m_inv(up), d);
    }
}

/* a toward b by w. With under set, only for the nodes below (and with) it. */
static void rig_blend(RigPose& a, const RigPose& b, float w, const std::vector<char>* under = nullptr) {
    w = std::clamp(w, 0.f, 1.f);
    if (w <= 0) return;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
        if (under && !(*under)[i]) continue;
        a[i].t = a[i].t + (b[i].t - a[i].t) * w;
        a[i].s = a[i].s + (b[i].s - a[i].s) * w;
        a[i].r = q_slerp(a[i].r, b[i].r, w);
    }
}

/* Skin matrices for the unit space the model is drawn in. */
static void rig_palette(const Rig& r, const std::vector<Mat>& w, std::vector<Mat>& out) {
    out.resize(r.joints.size());
    for (size_t j = 0; j < out.size(); ++j) {
        Mat s = m_mul(w[(size_t)r.joints[j].node], r.joints[j].inv);
        V3 t = (m_dir(s, r.mid) + m_at(s) - r.mid) * (1.f / r.ext);
        s.m[12] = t.x; s.m[13] = t.y; s.m[14] = t.z;
        out[j] = s;
    }
}

/* A joint for node with this bind matrix, shared when there is one already. */
static int rig_joint(Rig& r, int node, const Mat& inv) {
    for (size_t j = r.joints.size(); j-- > 0;) {
        if (r.joints[j].node != node) continue;
        bool same = true;
        for (int i = 0; i < 16 && same; ++i) {
            float a = r.joints[j].inv.m[i], b = inv.m[i];
            same = std::fabs(a - b) <= 1e-4f * (1.f + std::fabs(a) + std::fabs(b));
        }
        if (same) return (int)j;
    }
    r.joints.push_back({ node, inv });
    return (int)r.joints.size() - 1;
}

/* Keeps the four strongest joints, adding up to 1. */
static void rig_weigh(std::vector<std::pair<int, float>>& in, std::array<uint16_t, 4>& jo, std::array<float, 4>& we) {
    for (size_t i = 0; i < in.size(); ++i)
        for (size_t k = i + 1; k < in.size();)
            if (in[k].first == in[i].first) { in[i].second += in[k].second; in.erase(in.begin() + (long)k); }
            else ++k;
    std::sort(in.begin(), in.end(), [](const std::pair<int, float>& a, const std::pair<int, float>& b) { return a.second > b.second; });
    jo = {}; we = {};
    float sum = 0;
    for (size_t i = 0; i < in.size() && i < 4; ++i) sum += in[i].second;
    if (!(sum > 0)) { we[0] = 1; return; }
    for (size_t i = 0; i < in.size() && i < 4; ++i) { jo[i] = (uint16_t)in[i].first; we[i] = in[i].second / sum; }
}

static bool rig_v3_moves(const std::vector<V3>& k, V3 rest) {
    for (const V3& v : k) {
        V3 d = v - rest;
        if (dot(d, d) > 1e-8f * (1.f + dot(rest, rest))) return true;
    }
    return false;
}

/* Drops keys that say nothing, and clips where nothing moves. Finds the hips:
   the first node down the tree that is moved around and carries bones. */
static void rig_finish(Rig& r) {
    for (RigClip& c : r.clips) {
        for (RigTrack& k : c.tracks) {
            const Trs& rest = r.nodes[(size_t)k.node].rest;
            if (!rig_v3_moves(k.t, rest.t)) { k.t.clear(); k.tt.clear(); }
            if (!rig_v3_moves(k.s, rest.s)) { k.s.clear(); k.st.clear(); }
            bool turns = false;
            for (const Quat& q : k.r) if (std::fabs(q_dot(q, rest.r)) < 0.999999f) { turns = true; break; }
            if (!turns) { k.r.clear(); k.rt.clear(); }
        }
        c.tracks.erase(std::remove_if(c.tracks.begin(), c.tracks.end(), [](const RigTrack& k) {
            return k.t.empty() && k.r.empty() && k.s.empty(); }), c.tracks.end());
    }
    r.clips.erase(std::remove_if(r.clips.begin(), r.clips.end(), [](const RigClip& c) {
        return c.tracks.empty() || c.len <= 0.f; }), r.clips.end());
    /* the same name twice would leave one out of reach */
    for (size_t i = 0; i < r.clips.size(); ++i) {
        std::string base = r.clips[i].name;
        int n = 2;
        for (size_t k = 0; k < i; ++k)
            if (r.clips[k].name == r.clips[i].name) { r.clips[i].name = base + " " + std::to_string(n++); k = (size_t)-1; }
    }
    r.hips = -1;
    for (size_t i = 0; i < r.nodes.size() && r.hips < 0; ++i) {
        if (!r.nodes[i].bone) continue;
        for (const RigClip& c : r.clips)
            for (const RigTrack& k : c.tracks)
                if (k.node == (int)i && k.t.size() > 1) { r.hips = (int)i; break; }
    }
    /* a file with only a skeleton: the topmost bone with more than one child */
    std::vector<int> kids(r.nodes.size(), 0);
    for (const RigNode& n : r.nodes) if (n.parent >= 0 && n.bone) ++kids[(size_t)n.parent];
    for (size_t i = 0; i < r.nodes.size() && r.hips < 0; ++i) if (r.nodes[i].bone && kids[i] > 1) r.hips = (int)i;
    for (size_t i = 0; i < r.nodes.size() && r.hips < 0; ++i) if (r.nodes[i].bone) r.hips = (int)i;
}

/* ---- a clip made for one skeleton, on another ---- */

/* "mixamorig:Left_Arm" and "LeftArm" are the same bone. */
static std::string rig_bone_key(const std::string& name) {
    size_t at = name.find_last_of(":|");
    std::string s = model_lower(at == std::string::npos ? name : name.substr(at + 1)), o;
    for (char c : s) if (std::isalnum((unsigned char)c)) o += c;
    if (o.compare(0, 9, "mixamorig") == 0) {
        o = o.substr(9);
        while (!o.empty() && std::isdigit((unsigned char)o[0])) o.erase(o.begin());
    }
    return o;
}

/* for each node of `to`, its partner in `from`, or -1 */
static int rig_match(const Rig& from, const Rig& to, std::vector<int>& map) {
    std::unordered_map<std::string, int> by;
    for (size_t i = from.nodes.size(); i-- > 0;) by[rig_bone_key(from.nodes[i].name)] = (int)i;
    map.assign(to.nodes.size(), -1);
    int n = 0;
    for (size_t i = 0; i < to.nodes.size(); ++i) {
        if (!to.nodes[i].bone) continue;
        auto it = by.find(rig_bone_key(to.nodes[i].name));
        if (it == by.end() || it->first.empty()) continue;
        map[i] = it->second;
        ++n;
    }
    return n;
}

/* c plays on `from`; the result plays on `to`. Two files of one character
   can hold the same bones turned differently, so the clip is carried over by
   how each bone is turned in the world, 30 times a second. */
static bool rig_retarget(const Rig& from, const RigClip& c, const Rig& to, RigClip& out) {
    std::vector<int> map;
    if (rig_match(from, to, map) < 3) return false;
    RigPose p;
    std::vector<Mat> fromRest, toRest, w;
    rig_rest(from, p); rig_world(from, p, fromRest);
    rig_rest(to, p); rig_world(to, p, toRest);
    /* do both name the bones' own axes alike? then their angles carry over as
       they are, whatever pose each file rests in */
    float off = 0;
    int seen = 0;
    for (size_t i = 0; i < to.nodes.size(); ++i) {
        int up = to.nodes[i].parent;
        if (map[i] < 0 || up < 0 || map[(size_t)up] < 0 || from.nodes[(size_t)map[i]].parent != map[(size_t)up]) continue;
        V3 a = to.nodes[i].rest.t, b = from.nodes[(size_t)map[i]].rest.t;
        if (dot(a, a) < 1e-12f || dot(b, b) < 1e-12f) continue;
        off += std::acos(std::clamp(dot(norm(a), norm(b)), -1.f, 1.f));
        ++seen;
    }
    const bool alike = seen > 0 && off / seen < 0.2f;
    /* walking distance goes with the size of the body */
    int hip = -1;
    for (size_t i = 0; i < map.size() && hip < 0; ++i) if (map[i] >= 0 && map[i] == from.hips) hip = (int)i;
    for (size_t i = 0; i < map.size() && hip < 0; ++i) if (map[i] >= 0) hip = (int)i;
    auto height = [](const std::vector<Mat>& m, const Rig& r, int at) {
        float lo = 1e30f;
        for (size_t i = 0; i < m.size(); ++i) if (r.nodes[i].bone) lo = std::min(lo, m[i].m[13]);
        return m[(size_t)at].m[13] - lo;
    };
    float a = height(toRest, to, hip), b = height(fromRest, from, map[(size_t)hip]);
    const float size = a > 1e-5f && b > 1e-5f ? a / b : 1.f;

    std::vector<Quat> qFrom(from.nodes.size()), qTo(to.nodes.size());
    for (size_t i = 0; i < qFrom.size(); ++i) qFrom[i] = m_quat(fromRest[i]);
    for (size_t i = 0; i < qTo.size(); ++i) qTo[i] = m_quat(toRest[i]);
    out = RigClip{};
    out.name = c.name;
    out.len = c.len;
    std::vector<RigTrack> tr(to.nodes.size());
    const int steps = std::max(1, (int)std::ceil(c.len * 30.f - 1e-3f));
    std::vector<Quat> now(to.nodes.size());
    for (int k = 0; k <= steps; ++k) {
        const float t = std::min(c.len, (float)k / 30.f);
        rig_sample(from, c, t, false, p);
        rig_world(from, p, w);
        for (size_t i = 0; i < to.nodes.size(); ++i) {
            const int up = to.nodes[i].parent, s = map[i];
            const Quat above = up >= 0 ? now[(size_t)up] : Quat{};
            if (s < 0) { now[i] = q_mul(above, to.nodes[i].rest.r); continue; }
            Quat q = m_quat(w[(size_t)s]);
            now[i] = alike ? q : q_mul(q_mul(q, q_inv(qFrom[(size_t)s])), qTo[i]);
            tr[i].rt.push_back(t);
            tr[i].r.push_back(q_norm(q_mul(q_inv(above), now[i])));
            if ((int)i != hip) continue;
            V3 at = m_at(toRest[i]) + (m_at(w[(size_t)s]) - m_at(fromRest[(size_t)s])) * size;
            tr[i].tt.push_back(t);
            tr[i].t.push_back(up >= 0 ? m_point(m_inv(toRest[(size_t)up]), at) : at);
        }
    }
    for (size_t i = 0; i < tr.size(); ++i)
        if (!tr[i].r.empty()) { tr[i].node = (int)i; out.tracks.push_back(std::move(tr[i])); }
    return true;
}
