/* Submit one frame of the 3D scene to Filament. Shapes match the OpenGL path:
   unit box, sphere, and cylinder, plus capsules and .obj models. */

static std::vector<int> g_filSel;

static void fil_ident(float* m) {
    std::memset(m, 0, 64);
    m[0] = m[5] = m[10] = m[15] = 1;
}

static void fil_mul(float* o, const float* a, const float* b) {
    float r[16];
    for (int c = 0; c < 4; ++c) {
        for (int row = 0; row < 4; ++row) {
            r[c * 4 + row] = a[row] * b[c * 4] + a[4 + row] * b[c * 4 + 1]
                + a[8 + row] * b[c * 4 + 2] + a[12 + row] * b[c * 4 + 3];
        }
    }
    std::memcpy(o, r, sizeof(r));
}

static bool fil_is_floor(float c0, float c1, float c2) {
    float a = c0, b = c1, c = c2;
    if (a > b) { float t = a; a = b; b = t; }
    if (b > c) { float t = b; b = c; c = t; }
    if (a > b) { float t = a; a = b; b = t; }
    return c > 18.f && a < c * 0.08f;
}

struct FilModelCpu {
    std::vector<float> pos, nrm, uv;
};

static std::unordered_map<const Model*, FilModelCpu> g_filModels;

static const FilModelCpu& fil_model_cpu(const Model& m) {
    auto it = g_filModels.find(&m);
    if (it != g_filModels.end()) return it->second;
    FilModelCpu cpu;
    cpu.pos.reserve(m.tri.size());
    cpu.nrm.reserve(m.tri.size());
    cpu.uv.reserve(m.tri.size() / 3 * 2);
    for (size_t k = 0; k + 2 < m.tri.size(); k += 3) {
        V3 p[3], nm[3];
        for (int c = 0; c < 3; ++c) {
            p[c] = m.pos[m.tri[k + c]];
            nm[c] = (k + c < m.cn.size() && dot(m.cn[k + c], m.cn[k + c]) > 1e-8f)
                ? norm(m.cn[k + c]) : v3(0, 0, 0);
        }
        V3 face = norm(cross(p[1] - p[0], p[2] - p[0]));
        for (int c = 0; c < 3; ++c) {
            if (dot(nm[c], nm[c]) < 1e-8f) nm[c] = face;
            cpu.pos.push_back(p[c].x); cpu.pos.push_back(p[c].y); cpu.pos.push_back(p[c].z);
            cpu.nrm.push_back(nm[c].x); cpu.nrm.push_back(nm[c].y); cpu.nrm.push_back(nm[c].z);
            float u = (k + c) * 2 + 1 < m.cuv.size() ? m.cuv[(k + c) * 2] : 0;
            float v = (k + c) * 2 + 1 < m.cuv.size() ? m.cuv[(k + c) * 2 + 1] : 0;
            cpu.uv.push_back(u); cpu.uv.push_back(v);
        }
    }
    auto ins = g_filModels.emplace(&m, std::move(cpu));
    return ins.first->second;
}

/* A model with bones, as points in its bind pose. The card takes 255 bones
   per draw, so one with more is split. */
struct FilSkinPart {
    FilModelCpu cpu;
    std::vector<unsigned short> jo;
    std::vector<float> we;
    std::vector<int> joints;                 /* the part's own numbers -> the rig's */
};

static std::unordered_map<const Model*, std::vector<std::unique_ptr<FilSkinPart>>> g_filSkins;

static const std::vector<std::unique_ptr<FilSkinPart>>& fil_skin_parts(const Model& m) {
    auto it = g_filSkins.find(&m);
    if (it != g_filSkins.end()) return it->second;
    auto& parts = g_filSkins[&m];
    const Rig& r = *m.rig;
    if (r.bind.size() != m.pos.size() || r.we.size() != m.pos.size()) return parts;
    std::vector<int> to;
    for (size_t k = 0; k + 2 < m.tri.size(); k += 3) {
        int fresh[12], n = 0;
        for (int c = 0; c < 3; ++c)
            for (int j = 0; j < 4; ++j) {
                const size_t v = (size_t)m.tri[k + (size_t)c];
                const int b = r.jo[v][(size_t)j];
                if (r.we[v][(size_t)j] <= 0 || (!to.empty() && to[(size_t)b] >= 0) || std::find(fresh, fresh + n, b) != fresh + n) continue;
                fresh[n++] = b;
            }
        if (parts.empty() || parts.back()->joints.size() + (size_t)n > 255) {
            parts.push_back(std::make_unique<FilSkinPart>());
            to.assign(r.joints.size(), -1);
        }
        FilSkinPart& p = *parts.back();
        V3 q[3];
        for (int c = 0; c < 3; ++c) q[c] = (r.bind[(size_t)m.tri[k + (size_t)c]] - r.mid) * (1.f / r.ext);
        const V3 face = norm(cross(q[1] - q[0], q[2] - q[0]));
        for (size_t c = 0; c < 3; ++c) {
            V3 nm = k + c < r.bindCn.size() ? r.bindCn[k + c] : v3(0, 0, 0);
            nm = dot(nm, nm) > 1e-8f ? norm(nm) : face;
            const size_t v = (size_t)m.tri[k + c];
            for (float f : { q[c].x, q[c].y, q[c].z }) p.cpu.pos.push_back(f);
            for (float f : { nm.x, nm.y, nm.z }) p.cpu.nrm.push_back(f);
            const bool has = (k + c) * 2 + 1 < m.cuv.size();
            p.cpu.uv.push_back(has ? m.cuv[(k + c) * 2] : 0);
            p.cpu.uv.push_back(has ? m.cuv[(k + c) * 2 + 1] : 0);
            for (size_t j = 0; j < 4; ++j) {
                const float w = r.we[v][j];
                int& own = to[r.jo[v][j]];
                if (w > 0 && own < 0) { own = (int)p.joints.size(); p.joints.push_back(r.jo[v][j]); }
                p.jo.push_back(w > 0 ? (unsigned short)own : 0);
                p.we.push_back(w);
            }
        }
    }
    return parts;
}

/* A posed model's points, in the space the model is drawn in. */
static void fil_skin_cpu(const Model& m, const std::vector<Mat>& skin, std::vector<float>& pos, std::vector<float>& nrm) {
    const Rig& r = *m.rig;
    std::vector<V3> p(r.bind.size());
    for (size_t i = 0; i < p.size(); ++i) {
        const V3 u = (r.bind[i] - r.mid) * (1.f / r.ext);
        p[i] = v3(0, 0, 0);
        for (size_t j = 0; j < 4; ++j)
            if (r.we[i][j] > 0) p[i] = p[i] + m_point(skin[r.jo[i][j]], u) * r.we[i][j];
    }
    pos.reserve(m.tri.size() * 3);
    nrm.reserve(m.tri.size() * 3);
    for (size_t k = 0; k + 2 < m.tri.size(); k += 3) {
        const V3 &a = p[(size_t)m.tri[k]], &b = p[(size_t)m.tri[k + 1]], &c = p[(size_t)m.tri[k + 2]];
        const V3 n = norm(cross(b - a, c - a));
        for (const V3* q : { &a, &b, &c }) {
            pos.push_back(q->x); pos.push_back(q->y); pos.push_back(q->z);
            nrm.push_back(n.x); nrm.push_back(n.y); nrm.push_back(n.z);
        }
    }
}

/* Height maps on primitives displace a dense mesh along the surface normal,
   so the silhouette is bumpy too. Normal maps alone only change shading. */
struct FilHeightGrid {
    int w = 0, h = 0;
    std::vector<float> v;
};

static std::unordered_map<const void*, FilHeightGrid> g_filHeights;

/* Box-filtered down to at most 512 so a vertex samples an area, not one texel. */
static const FilHeightGrid& fil_height_grid(const MapImg& im) {
    FilHeightGrid& g = g_filHeights[im.rgb.data()];
    if (!g.v.empty()) return g;
    int f = 1;
    while (im.w / f > 512 || im.h / f > 512) f *= 2;
    g.w = std::max(1, im.w / f);
    g.h = std::max(1, im.h / f);
    g.v.assign((size_t)g.w * g.h, 0.f);
    for (int y = 0; y < g.h; ++y) {
        for (int x = 0; x < g.w; ++x) {
            float s = 0;
            int n = 0;
            for (int yy = y * f; yy < std::min(im.h, (y + 1) * f); ++yy)
                for (int xx = x * f; xx < std::min(im.w, (x + 1) * f); ++xx, ++n)
                    s += im.rgb[((size_t)yy * im.w + xx) * 3];
            g.v[(size_t)y * g.w + x] = n ? s / (255.f * n) : 0.f;
        }
    }
    return g;
}

/* Same texel the GPU reads at (u, v). The bridge uploads rows flipped and its
   materials flip V back, so v indexes MapImg rows directly (row 0 = v 0). */
static float fil_height_at(const FilHeightGrid& g, float u, float v) {
    u -= std::floor(u);
    v -= std::floor(v);
    float x = u * g.w - 0.5f, y = v * g.h - 0.5f;
    int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
    float fx = x - x0, fy = y - y0;
    auto at = [&](int xx, int yy) {
        xx %= g.w; if (xx < 0) xx += g.w;
        yy %= g.h; if (yy < 0) yy += g.h;
        return g.v[(size_t)yy * g.w + xx];
    };
    float a = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * fx;
    float b = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * fx;
    return a + (b - a) * fy;
}

struct FilDisp {
    int kind = 0;
    const void* height = nullptr;
    int hw = 0, hh = 0;
    float tile = 0, amp = 0;
    float rise = 0; /* furthest any vertex moved outward, unit space */
    FilModelCpu cpu;
};

static std::unordered_map<int, std::unique_ptr<FilDisp>> g_filDisp;

/* Unit-space surface point for patch (face) at grid coords s, t in [0, 1].
   Positions, normals and UVs match the bridge's unit meshes. */
static void fil_disp_eval(int kind, int face, float s, float t, V3& p, V3& n, float& u, float& v) {
    if (kind == 2) {
        static const float B[6][9] = {
            { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, { -1, 0, 0, 0, 1, 0, 0, 0, 1 },
            { 0, 1, 0, 1, 0, 0, 0, 0, 1 }, { 0, -1, 0, 1, 0, 0, 0, 0, 1 },
            { 0, 0, 1, 1, 0, 0, 0, 1, 0 }, { 0, 0, -1, 1, 0, 0, 0, 1, 0 },
        };
        const float* b = B[face];
        float ss = std::tan((s * 2.f - 1.f) * 0.78539816f);
        float tt = std::tan((t * 2.f - 1.f) * 0.78539816f);
        n = norm(v3(b[0] + b[3] * ss + b[6] * tt, b[1] + b[4] * ss + b[7] * tt, b[2] + b[5] * ss + b[8] * tt));
        p = n * 0.5f;
        float sg = (face & 1) ? -1.f : 1.f;
        if (face < 2) { u = sg * p.z + 0.5f; v = p.y + 0.5f; }
        else if (face < 4) { u = p.x + 0.5f; v = sg * p.z + 0.5f; }
        else { u = sg * p.x + 0.5f; v = p.y + 0.5f; }
    } else if (kind == 1) {
        static const float F[6][4][3] = {
            { { .5f,-.5f,-.5f},{ .5f, .5f,-.5f},{ .5f, .5f, .5f},{ .5f,-.5f, .5f} },
            { {-.5f,-.5f, .5f},{-.5f, .5f, .5f},{-.5f, .5f,-.5f},{-.5f,-.5f,-.5f} },
            { {-.5f, .5f,-.5f},{-.5f, .5f, .5f},{ .5f, .5f, .5f},{ .5f, .5f,-.5f} },
            { {-.5f,-.5f, .5f},{-.5f,-.5f,-.5f},{ .5f,-.5f,-.5f},{ .5f,-.5f, .5f} },
            { {-.5f,-.5f, .5f},{ .5f,-.5f, .5f},{ .5f, .5f, .5f},{-.5f, .5f, .5f} },
            { { .5f,-.5f,-.5f},{-.5f,-.5f,-.5f},{-.5f, .5f,-.5f},{ .5f, .5f,-.5f} },
        };
        static const float N[6][3] = { {1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1} };
        const float (*c)[3] = F[face];
        V3 c0 = v3(c[0][0], c[0][1], c[0][2]);
        V3 c1 = v3(c[1][0], c[1][1], c[1][2]);
        V3 c3 = v3(c[3][0], c[3][1], c[3][2]);
        p = c0 + (c3 - c0) * s + (c1 - c0) * t;
        n = v3(N[face][0], N[face][1], N[face][2]);
        /* as the plain cube: v runs up on every side face */
        if (face >= 4) { u = t; v = s; } else { u = s; v = t; }
    } else {
        float a = s * 6.2831853f, ca = std::cos(a), sa = std::sin(a);
        if (face == 0) {
            p = v3(ca * .5f, t - .5f, sa * .5f);
            n = v3(ca, 0, sa);
            u = s; v = t;
        } else {
            float y = face == 1 ? .5f : -.5f;
            p = v3(ca * .5f * t, y, sa * .5f * t);
            n = v3(0, y * 2.f, 0);
            u = ca * .5f * t + .5f; v = sa * .5f * t + .5f;
        }
    }
}

/* less: every side in this many times fewer pieces (soft bodies bend it, so it
   needs some, but not a texture's worth). */
static void fil_disp_build(FilDisp& d, const FilHeightGrid& hg, int less = 1) {
    struct Patch { int face, nu, nv, base; };
    std::vector<Patch> patches;
    if (d.kind == 2) for (int f = 0; f < 6; ++f) patches.push_back({ f, 112, 112, 0 });
    else if (d.kind == 1) for (int f = 0; f < 6; ++f) patches.push_back({ f, 96, 96, 0 });
    else { patches.push_back({ 0, 192, 96, 0 }); patches.push_back({ 1, 192, 24, 0 }); patches.push_back({ 2, 192, 24, 0 }); }
    for (Patch& pt : patches) { pt.nu /= less; pt.nv /= less; }
    std::vector<V3> P, N0, D;
    std::vector<float> UV;
    for (Patch& pt : patches) {
        pt.base = (int)P.size();
        for (int j = 0; j <= pt.nv; ++j) {
            for (int i = 0; i <= pt.nu; ++i) {
                V3 p, n;
                float u, v;
                fil_disp_eval(d.kind, pt.face, (float)i / pt.nu, (float)j / pt.nv, p, n, u, v);
                float h = fil_height_at(hg, u * d.tile, v * d.tile);
                d.rise = std::max(d.rise, (h - 0.5f) * d.amp);
                P.push_back(p);
                N0.push_back(n);
                D.push_back(p + n * ((h - 0.5f) * d.amp));
                UV.push_back(u);
                UV.push_back(v);
            }
        }
    }
    /* Patch edges meet at the same point with different UVs. Averaging the
       displaced copies of a point keeps those seams closed. */
    std::unordered_map<uint64_t, std::vector<int>> groups;
    auto key = [](V3 p) {
        auto q = [](float f) { return (uint64_t)((int64_t)std::lround(f * 65536.f) + (1 << 20)) & 0x1FFFFF; };
        return (q(p.x) << 42) | (q(p.y) << 21) | q(p.z);
    };
    for (int i = 0; i < (int)P.size(); ++i) groups[key(P[i])].push_back(i);
    for (auto& kv : groups) {
        if (kv.second.size() < 2) continue;
        V3 s = v3(0, 0, 0);
        for (int i : kv.second) s = s + D[i];
        s = s * (1.f / kv.second.size());
        for (int i : kv.second) D[i] = s;
    }
    std::vector<V3> NN(P.size());
    for (const Patch& pt : patches) {
        int row = pt.nu + 1;
        for (int j = 0; j <= pt.nv; ++j) {
            for (int i = 0; i <= pt.nu; ++i) {
                int k = pt.base + j * row + i;
                V3 du = D[pt.base + j * row + std::min(i + 1, pt.nu)] - D[pt.base + j * row + std::max(i - 1, 0)];
                V3 dv = D[pt.base + std::min(j + 1, pt.nv) * row + i] - D[pt.base + std::max(j - 1, 0) * row + i];
                V3 c = cross(du, dv);
                if (dot(c, c) < 1e-14f) c = N0[k];
                else if (dot(c, N0[k]) < 0) c = c * -1.f;
                NN[k] = norm(c);
            }
        }
    }
    /* Smooth across seams, but keep a box's edges hard. */
    std::vector<V3> NS = NN;
    for (auto& kv : groups) {
        if (kv.second.size() < 2) continue;
        for (int i : kv.second) {
            V3 s = v3(0, 0, 0);
            for (int j : kv.second) if (dot(N0[i], N0[j]) > 0.7f) s = s + NN[j];
            NS[i] = norm(s);
        }
    }
    FilModelCpu& cpu = d.cpu;
    cpu = {};
    auto emit = [&](int k) {
        cpu.pos.push_back(D[k].x); cpu.pos.push_back(D[k].y); cpu.pos.push_back(D[k].z);
        cpu.nrm.push_back(NS[k].x); cpu.nrm.push_back(NS[k].y); cpu.nrm.push_back(NS[k].z);
        cpu.uv.push_back(UV[k * 2]); cpu.uv.push_back(UV[k * 2 + 1]);
    };
    auto tri = [&](int a, int b, int c) {
        V3 f = cross(P[b] - P[a], P[c] - P[a]);
        if (dot(f, f) < 1e-16f) return;
        if (dot(f, N0[a] + N0[b] + N0[c]) < 0) std::swap(b, c);
        emit(a); emit(b); emit(c);
    };
    for (const Patch& pt : patches) {
        int row = pt.nu + 1;
        for (int j = 0; j < pt.nv; ++j) {
            for (int i = 0; i < pt.nu; ++i) {
                int a = pt.base + j * row + i, b = a + 1, c = a + row + 1, e = a + row;
                tri(a, b, c);
                tri(a, c, e);
            }
        }
    }
}

static const FilDisp* fil_disp_for(int slot, int kind, const MapImg& height, float tile, float amp) {
    std::unique_ptr<FilDisp>& slotDisp = g_filDisp[slot];
    if (!slotDisp) slotDisp = std::make_unique<FilDisp>();
    FilDisp& d = *slotDisp;
    if (d.kind == kind && d.height == height.rgb.data() && d.hw == height.w && d.hh == height.h
        && d.tile == tile && d.amp == amp && !d.cpu.pos.empty())
        return &d;
    if (!d.cpu.pos.empty() && p_fb_model_forget) p_fb_model_forget(&d);
    d.kind = kind;
    d.height = height.rgb.data();
    d.hw = height.w;
    d.hh = height.h;
    d.tile = tile;
    d.amp = amp;
    d.rise = 0;
    fil_disp_build(d, fil_height_grid(height));
    return &d;
}

/* A corner of every triangle of a model, for softbody.inl. */
static bool soft_model_points(const Entity& e, std::vector<float>& out) {
    if (e.model.empty()) return false;
    const Model& m = model_load(model_path(e.model));
    if (!m.ok || m.tri.size() < 3) return false;
    /* and points across the big ones, so none slips between two cells */
    for (size_t t = 0; t + 2 < m.tri.size(); t += 3) {
        const V3 a = m.pos[m.tri[t]], b = m.pos[m.tri[t + 1]], c = m.pos[m.tri[t + 2]];
        const V3 ab = b - a, ac = c - a, bc = c - b;
        const float longest = std::sqrt(std::max(dot(ab, ab), std::max(dot(ac, ac), dot(bc, bc))));
        const int n = std::clamp((int)std::ceil(longest / 0.05f), 1, 24);
        for (int i = 0; i <= n; ++i)
            for (int j = 0; j <= n - i; ++j) {
                const V3 p = a + ab * ((float)i / n) + ac * ((float)j / n);
                out.push_back(p.x); out.push_back(p.y); out.push_back(p.z);
            }
    }
    return true;
}

/* Where a cloth's object is, for cloth.inl: turn and place, sizes left out. */
static bool fil_shape(const Entity& e, float* shape, int* kind, const Model** model);
static bool cloth_frame(const Entity& e, float ppm, float out[16]) {
    int kind;
    const Model* model;
    if (!fil_shape(e, out, &kind, &model)) return false;
    for (int c = 0; c < 3; ++c) {
        const V3 a = norm(v3(out[c * 4], out[c * 4 + 1], out[c * 4 + 2]));
        out[c * 4] = a.x; out[c * 4 + 1] = a.y; out[c * 4 + 2] = a.z;
        out[12 + c] /= ppm * kUnit;
    }
    return true;
}

static void cloth_wind(float out[3]) {
    const float a = g_env.windDir * 0.017453293f, v = 9.f * std::min(2.f, env_wind_now());
    out[0] = std::cos(a) * v; out[1] = 0.f; out[2] = -std::sin(a) * v;
}

/* A cloth's sheet, for drawing. */
struct FilCloth { std::vector<float> node, fine; };
static std::unordered_map<int, std::unique_ptr<FilCloth>> g_filCloth;

/* A curve through the nodes, `times` points a cell, along both ways. */
static void fil_cloth_smooth(const std::vector<float>& in, int& cols, int& rows, int times, std::vector<float>& out) {
    auto curve = [&](const float* p, int n, int step, float* o, int ostep) {
        auto at = [&](int i, int k) {
            if (i < 0) return 2.f * p[k] - p[step + k];
            if (i >= n) return 2.f * p[(n - 1) * step + k] - p[(n - 2) * step + k];
            return p[i * step + k];
        };
        for (int i = 0; i < n; ++i)
            for (int s = 0; s < (i + 1 < n ? times : 1); ++s) {
                const float t = (float)s / times;
                for (int k = 0; k < 3; ++k) {
                    const float a = at(i - 1, k), b = at(i, k), c = at(i + 1, k), d = i + 2 <= n ? at(i + 2, k) : c;
                    o[(i * times + s) * ostep + k] = s == 0 ? b
                        : 0.5f * (2.f * b + (c - a) * t + (2.f * a - 5.f * b + 4.f * c - d) * t * t + (3.f * b - a - 3.f * c + d) * t * t * t);
                }
            }
    };
    const int fc = (cols - 1) * times + 1, fr = (rows - 1) * times + 1;
    std::vector<float> mid((size_t)fc * rows * 3);
    for (int j = 0; j < rows; ++j) curve(&in[(size_t)j * cols * 3], cols, 3, &mid[(size_t)j * fc * 3], 3);
    out.resize((size_t)fc * fr * 3);
    for (int i = 0; i < fc; ++i) curve(&mid[(size_t)i * 3], rows, fc * 3, &out[(size_t)i * 3], fc * 3);
    cols = fc;
    rows = fr;
}

/* What a soft body in Play is drawn with: the object's mesh at its own size,
   each corner hung on the four nodes around it. */
struct FilSoft {
    uint32_t stamp = 0;
    const void* height = nullptr;
    FilModelCpu cpu;
    std::vector<unsigned short> jo;
    std::vector<float> we, bones;
};
static std::unordered_map<int, std::unique_ptr<FilSoft>> g_filSoft;

static void fil_soft_clear() {
    if (g_filSoft.empty() || !g_soft.empty()) return;
    for (auto& kv : g_filSoft) if (p_fb_model_forget) p_fb_model_forget(kv.second.get());
    g_filSoft.clear();
}

static void fil_soft_hang(FilSoft& s, const SoftView& v) {
    const float unit = v.ppm * kUnit;
    struct Tet { V3 o, r0, r1, r2; int n[4]; };
    std::vector<Tet> tets;
    auto at = [&](int i) { const auto& p = (*v.rest)[(size_t)i]; return v3(p.GetX() * unit, p.GetY() * unit, p.GetZ() * unit); };
    for (const auto& t : *v.tets) {
        const V3 o = at(t[0]), a = at(t[1]) - o, b = at(t[2]) - o, c = at(t[3]) - o;
        const float d = dot(a, cross(b, c));
        if (std::fabs(d) < 1e-12f) continue;
        tets.push_back({ o, cross(b, c) * (1.f / d), cross(c, a) * (1.f / d), cross(a, b) * (1.f / d), { t[0], t[1], t[2], t[3] } });
    }
    const size_t n = s.cpu.pos.size() / 3;
    s.jo.assign(n * 4, 0);
    s.we.assign(n * 4, 0.f);
    std::unordered_map<uint64_t, size_t> done;      /* corners meet: work each place out once */
    size_t last = 0;
    for (size_t i = 0; i < n; ++i) {
        const V3 p = v3(s.cpu.pos[i * 3], s.cpu.pos[i * 3 + 1], s.cpu.pos[i * 3 + 2]);
        uint32_t bits[3];
        std::memcpy(bits, &s.cpu.pos[i * 3], 12);
        const uint64_t key = (bits[0] * 0x9E3779B97F4A7C15ull) ^ (bits[1] * 0xC2B2AE3D27D4EB4Full) ^ (bits[2] * 0x165667B19E3779F9ull);
        auto it = done.find(key);
        if (it != done.end()) {
            for (int k = 0; k < 4; ++k) { s.jo[i * 4 + k] = s.jo[it->second * 4 + k]; s.we[i * 4 + k] = s.we[it->second * 4 + k]; }
            continue;
        }
        done[key] = i;
        float best = -1e30f, bw[4] = { 1, 0, 0, 0 };
        size_t bt = 0;
        auto test = [&](size_t t) {
            const V3 q = p - tets[t].o;
            float w[4] = { 0, dot(q, tets[t].r0), dot(q, tets[t].r1), dot(q, tets[t].r2) };
            w[0] = 1.f - w[1] - w[2] - w[3];
            const float m = std::min(std::min(w[0], w[1]), std::min(w[2], w[3]));
            if (m > best) { best = m; bt = t; std::memcpy(bw, w, sizeof(bw)); }
        };
        if (last < tets.size()) test(last);
        for (size_t t = 0; t < tets.size() && best < -1e-4f; ++t) test(t);
        last = bt;
        float sum = 0;
        for (float& w : bw) { w = std::max(w, 0.f); sum += w; }
        for (int k = 0; k < 4; ++k) {
            s.jo[i * 4 + k] = tets.empty() ? 0 : (unsigned short)tets[bt].n[k];
            s.we[i * 4 + k] = bw[k] / std::max(sum, 1e-6f);
        }
    }
}

/* Kinds that are drawn as something solid. */
static bool fil_mesh_kind(const Entity& e) {
    return e.kind == "cube" || e.kind == "sphere" || e.kind == "cylinder" || e.kind == "capsule" || e.kind == "model"
        || e.kind == "rect" || e.kind == "sprite2d" || e.kind == "cloth";
}

static bool fil_shape(const Entity& e, float* shape, int* kind, const Model** model) {
    *model = nullptr;
    *kind = 1;
    float w = (float)e.w, h = (float)e.h, d = (float)depth_of(e);
    if (w <= 0 || h <= 0) return false;
    float sx, sy, sz;
    if (e.kind == "reflection_probe") {
        /* Editor marker: a small chrome ball where the probe captures from. */
        float t[16], sc[16];
        fil_ident(t); fil_ident(sc);
        t[12] = (e.x + w * 0.5f) * kUnit;
        t[13] = -(e.y + h * 0.5f) * kUnit;
        t[14] = -e.z * kUnit;
        sc[0] = sc[5] = sc[10] = 0.6f;
        fil_mul(shape, t, sc);
        *kind = 2;
        return true;
    }
    if (e.kind == "sphere") {
        float dm = std::min(w, h) * kUnit;
        sx = sy = sz = dm;
        *kind = 2;
    } else if (e.kind == "cylinder") {
        sx = w * kUnit; sy = h * kUnit; sz = w * kUnit;
        *kind = 3;
    } else if (e.kind == "capsule") {
        sx = w * kUnit; sy = h * kUnit; sz = w * kUnit;
        *kind = 4;
    } else {
        const Model* m = nullptr;
        if (e.kind == "model" && !e.model.empty()) m = &model_load(model_path(e.model));
        if (m && m->ok) {
            float s = std::max(w, h) * kUnit;
            sx = sy = sz = s;
            *kind = 5;
            *model = m;
        } else {
            sx = w * kUnit; sy = h * kUnit; sz = d * kUnit;
        }
    }
    float t[16], r[16], sc[16], tr[16];
    fil_ident(t); fil_ident(sc);
    t[12] = (e.x + w * 0.5f) * kUnit;
    t[13] = -(e.y + h * 0.5f) * kUnit;
    t[14] = -(e.z + d * 0.5f) * kUnit;
    ::orient_matrix(r, e.rotX, e.rotY, e.rotDeg);
    sc[0] = sx; sc[5] = sy; sc[10] = sz;
    fil_mul(tr, t, r);
    if (const Mat* held = anim_held(e)) std::memcpy(tr, held->m, sizeof(tr));
    else if (const Mat* at = pose_exact(e)) std::memcpy(tr, at->m, sizeof(tr));
    fil_mul(shape, tr, sc);
    return true;
}

/* Kinds whose top face can carry grass and rocks. */
static bool scatter_kind(const Entity& e) { return e.kind == "cube" || e.kind == "cylinder" || e.kind == "terrain"; }

/* The top face of a cube or cylinder as the square -1..1 (local x across,
   local y into the scene, +z up), lifted a hair so grass roots do not
   flicker against the face. */
static bool scatter_frame(const Entity& e, float* out) {
    if (!scatter_kind(e)) return false;
    if (e.kind == "terrain") {
        /* a terrain's base (height 0), not rotated; grass and rocks are
           lifted onto the ground from its heights */
        float d = (float)terr_depth(e);
        for (int i = 0; i < 16; ++i) out[i] = 0.f;
        out[0] = e.w * 0.5f * kUnit;
        out[6] = -d * 0.5f * kUnit;
        out[9] = 1.f;
        out[12] = (e.x + e.w * 0.5f) * kUnit;
        out[13] = -(float)(e.y + e.h) * kUnit + 0.002f;
        out[14] = -(e.z + d * 0.5f) * kUnit;
        out[15] = 1.f;
        return true;
    }
    float shape[16];
    int kind = 1;
    const Model* model = nullptr;
    if (!fil_shape(e, shape, &kind, &model)) return false;
    float c1 = std::sqrt(shape[4] * shape[4] + shape[5] * shape[5] + shape[6] * shape[6]);
    if (c1 < 1e-5f) return false;
    for (int i = 0; i < 3; ++i) {
        out[i] = shape[i] * 0.5f;
        out[4 + i] = -shape[8 + i] * 0.5f;
        out[8 + i] = shape[4 + i] / c1;
        out[12 + i] = shape[12 + i] + shape[4 + i] * (0.5f + 0.002f / c1);
    }
    out[3] = out[7] = out[11] = 0.f;
    out[15] = 1.f;
    return true;
}

/* A terrain's grass and rock mask: what was painted, times where the ground
   lets grass grow (none on rock, sand or snow). */
struct FilTerrMask { int scatterRev = -1, splatRev = -1, rev = 0; std::vector<uint8_t> m; };
static std::unordered_map<int, FilTerrMask> g_filTerrMask;
static int g_filTerrMaskSeq = 1 << 24;

static const FilTerrMask& fil_terr_mask(const Entity& e) {
    FilTerrMask& c = g_filTerrMask[e.id];
    if (c.scatterRev == e.scatterRev && c.splatRev == e.terrSplatRev && !c.m.empty()) return c;
    c.scatterRev = e.scatterRev;
    c.splatRev = e.terrSplatRev;
    c.rev = ++g_filTerrMaskSeq;
    const int N = kScatterMask;
    const std::vector<uint8_t>& sp = terr_splat_cached(e);
    bool painted = e.scatterMask.size() == (size_t)N * N * 2;
    c.m.assign((size_t)N * N * 2, 255);
    int TN = e.terrN;
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            float u = (i + 0.5f) / N, v = (j + 0.5f) / N;
            int ti = std::clamp((int)std::lround(u * (TN - 1)), 0, TN - 1), tj = std::clamp((int)std::lround(v * (TN - 1)), 0, TN - 1);
            const uint8_t* w = &sp[((size_t)tj * TN + ti) * 8];
            float grass = std::clamp((w[0] + 0.35f * w[1]) / 255.f, 0.f, 1.f);
            float rocks = std::clamp(1.f - (w[3] * 0.8f + w[4]) / 255.f, 0.f, 1.f);
            size_t k = ((size_t)j * N + i) * 2;
            float pg = painted ? e.scatterMask[k] / 255.f : 1.f, pr = painted ? e.scatterMask[k + 1] / 255.f : 1.f;
            c.m[k] = (uint8_t)std::lround(pg * grass * 255.f);
            c.m[k + 1] = (uint8_t)std::lround(pr * rocks * 255.f);
        }
    return c;
}

static void fil_scatter(const Entity& e) {
    if (!p_fb_scatter || !e.scatterOn) return;
    float sf[16];
    if (!scatter_frame(e, sf)) return;
    float p[8] = {
        e.grassDensity / 100.f,
        e.grassHeight > 0 ? 0.2f + e.grassHeight * 0.038f : 0.f,
        e.flowerMix / 100.f,
        e.dryMix / 100.f,
        e.rockDensity / 100.f,
        e.rockSize > 0 ? 0.2f + e.rockSize * 0.058f : 0.f,
        e.kind == "cylinder" ? 1.f : 0.f,
        0.f,
    };
    bool painted = e.scatterMask.size() == (size_t)kScatterMask * kScatterMask * 2;
    if (terr_ok(e)) {
        const FilTerrMask& tm = fil_terr_mask(e);
        p_fb_scatter(e.id, sf, tm.m.data(), kScatterMask, kScatterMask, tm.rev, p);
    } else {
        p_fb_scatter(e.id, sf, painted ? e.scatterMask.data() : nullptr,
                     painted ? kScatterMask : 0, painted ? kScatterMask : 0, e.scatterRev, p);
    }
    if (p_fb_forest && (e.forestTrees > 0 || e.forestBushes > 0)) {
        float hx = std::sqrt(sf[0] * sf[0] + sf[1] * sf[1] + sf[2] * sf[2]);
        float hy = std::sqrt(sf[4] * sf[4] + sf[5] * sf[5] + sf[6] * sf[6]);
        const ForestLayout& L = forest_layout(e, hx, hy, e.kind == "cylinder");
        if (!L.inst.empty()) {
            if (terr_ok(e) && p_fb_forest2 && L.lift.size() * 6 == L.inst.size()) {
                /* with each tree's ground height */
                static std::vector<float> in7;
                size_t n = L.lift.size();
                in7.resize(n * 7);
                for (size_t i = 0; i < n; ++i) {
                    for (int k = 0; k < 6; ++k) in7[i * 7 + k] = L.inst[i * 6 + k];
                    in7[i * 7 + 6] = L.lift[i];
                }
                p_fb_forest2(e.id, sf, in7.data(), (int)n, L.rev);
            } else {
                p_fb_forest(e.id, sf, L.inst.data(), (int)(L.inst.size() / 6), L.rev);
            }
        }
    }
}

/* A terrain: its heights (world units above the base), layer weights and
   layer images, to the renderer. */
struct FilTerrHeights { int rev = -1, tall = 0; std::vector<float> h; };
static std::unordered_map<int, FilTerrHeights> g_filTerrH;
struct FilTerrTex { MapImg img; int tries = 0; };
static std::unordered_map<std::string, FilTerrTex> g_filTerrTex;

/* "ground.png" with "ground_normal.png" and "ground_rough.png" beside it has
   relief; false when there is none. */
static std::string terr_map_beside(const std::string& tex, const char* what) {
    const size_t dot = tex.find_last_of('.');
    return dot == std::string::npos ? std::string() : tex.substr(0, dot) + what + tex.substr(dot);
}

static void fil_terrain(const Entity& e) {
    if (!p_fb_terrain || !terr_ok(e)) return;
    int N = e.terrN;
    FilTerrHeights& H = g_filTerrH[e.id];
    if (H.rev != e.terrRev || H.tall != e.h || H.h.size() != (size_t)N * N) {
        H.rev = e.terrRev;
        H.tall = e.h;
        H.h.resize((size_t)N * N);
        float k = e.h * kUnit / 65535.f;
        for (size_t i = 0; i < H.h.size(); ++i) H.h[i] = e.terrH[i] * k;
    }
    const std::vector<uint8_t>& sp = terr_splat_cached(e);
    const unsigned char* tex[5] = {};
    int wh[10] = {};
    for (int l = 0; l < 5; ++l) {
        if (e.terrTex[l].empty()) continue;
        FilTerrTex& t = g_filTerrTex[e.terrTex[l]];
        /* a picture still decoding on a worker does not use up a try */
        if (t.img.w <= 0 && t.tries < 3) { if (ent_load_map_path(e.terrTex[l], t.img) >= 0) ++t.tries; }
        if (t.img.w > 0) { tex[l] = t.img.rgb.data(); wh[l * 2] = t.img.w; wh[l * 2 + 1] = t.img.h; }
    }
    if (p_fb_terrain_maps) {
        const unsigned char* px[10] = {};
        int mwh[20] = {};
        for (int i = 0; i < 10; ++i) {
            const std::string& base = e.terrTex[i % 5];
            if (base.empty()) continue;
            const std::string path = terr_map_beside(base, i < 5 ? "_normal" : "_rough");
            FilTerrTex& t = g_filTerrTex[path];
            if (t.img.w <= 0 && t.tries < 3) { if (ent_load_map_path(path, t.img) >= 0) ++t.tries; }
            if (t.img.w > 0) { px[i] = t.img.rgb.data(); mwh[i * 2] = t.img.w; mwh[i * 2 + 1] = t.img.h; }
        }
        p_fb_terrain_maps(px, mwh);
    }
    float d = (float)terr_depth(e);
    float xf[16] = { 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,
                     e.x * kUnit, -(float)(e.y + e.h) * kUnit, -(float)e.z * kUnit, 1 };
    float p[8] = { e.w * kUnit, d * kUnit, e.h * kUnit, (float)e.terrTile, e.terrVary / 100.f, 0, 0, 0 };
    p_fb_terrain(e.id, xf, H.h.data(), N, e.terrRev, sp.data(), e.terrSplatRev, p, tex, wh);
}

/* A model object whose file is a .plants: grass, trees and rocks standing
   where the file says, on the scene's terrains. 100 pixels are a metre. */
static bool is_plants(const Entity& e) {
    return e.kind == "model" && e.model.size() > 7 && e.model.compare(e.model.size() - 7, 7, ".plants") == 0;
}
static void fil_plants(const Entity& e) {
    if (!p_fb_plants || !C.valid) return;
    static std::unordered_map<std::string, unsigned long long> keys;
    const std::string path = model_path(e.model);
    auto it = keys.find(path);
    if (it == keys.end()) {
        std::error_code ec;
        const auto t = fs::last_write_time(path, ec);
        it = keys.emplace(path, (unsigned long long)std::hash<std::string>{}(path) ^ (ec ? 1ull : (unsigned long long)t.time_since_epoch().count())).first;
    }
    const float p[4] = { 100.f * kUnit, 1.f, 1.f, 1.f };
    if (p_fb_plants(it->second, nullptr, 0, p)) return;
    const std::vector<uint8_t> b = content_read_bytes(path);
    if (b.empty()) { log_push("[plants] could not read " + e.model); }
    static const uint8_t none = 0;
    p_fb_plants(it->second, b.empty() ? &none : b.data(), b.size(), p);
}

/* A tree object: its box, ground to top, and the tree's settings. */
static void fil_tree(const Entity& e) {
    if (!p_fb_tree) return;
    Entity box = e;
    box.kind = "cube";
    float shape[16];
    int kind = 1;
    const Model* model = nullptr;
    if (!fil_shape(box, shape, &kind, &model)) return;
    float xf[16];
    for (int i = 0; i < 16; ++i) xf[i] = shape[i];
    /* origin at the bottom of the box */
    for (int i = 0; i < 3; ++i) xf[12 + i] = shape[12 + i] - shape[4 + i] * 0.5f;
    float p[8] = { (float)e.treeSpecies, (float)e.treeLook, e.treeLeaves / 100.f, 0, 0, 0, 0, 0 };
    p_fb_tree(e.id, xf, p);
}

/* A Light Probe Volume's box as a -1..1 -> world matrix (its cube shape,
   which spans -0.5..0.5, at twice the size). */
static bool gi_frame(const Entity& e, float out[16]) {
    Entity c = e;
    c.kind = "cube";
    c.scatterMask.clear();
    float shape[16];
    int k = 1;
    const Model* m = nullptr;
    if (!fil_shape(c, shape, &k, &m)) return false;
    for (int i = 0; i < 16; ++i) out[i] = shape[i];
    for (int col = 0; col < 3; ++col)
        for (int r = 0; r < 3; ++r) out[col * 4 + r] *= 0.5f;
    return true;
}

/* Editor marker: the box's edges, and its probes when asked. */
static void fil_gi_marker(const Entity& e) {
    float xf[16];
    if (!gi_frame(e, xf) || !p_fb_line) return;
    V3 c = v3(xf[12], xf[13], xf[14]);
    V3 ax[3] = { v3(xf[0], xf[1], xf[2]), v3(xf[4], xf[5], xf[6]), v3(xf[8], xf[9], xf[10]) };
    int r = e.selected ? 255 : e.r, g = e.selected ? 214 : e.g, b = e.selected ? 120 : e.b;
    auto corner = [&](int i) {
        return c + ax[0] * ((i & 1) ? 1.f : -1.f) + ax[1] * ((i & 2) ? 1.f : -1.f) + ax[2] * ((i & 4) ? 1.f : -1.f);
    };
    for (int i = 0; i < 8; ++i)
        for (int bit = 1; bit < 8; bit <<= 1) {
            if (i & bit) continue;
            V3 p = corner(i), q = corner(i | bit);
            p_fb_line(p.x, p.y, p.z, q.x, q.y, q.z, r, g, b, e.selected ? 255 : 170, 0);
        }
    if (e.kind == "light_probe_volume" && e.giShow && e.selected && p_fb_gi_show) p_fb_gi_show(e.id);   /* probes only for the one being edited */
}

/* Scene-px boxes of this frame's light probe volumes, a wall's thickness
   bigger. A thin slab normally casts no shadow (it is taken for a floor);
   one that touches a volume is a room's wall or roof and must keep the sun
   out. */
struct FilGiBox { float x0, y0, z0, x1, y1, z1; };
static std::vector<FilGiBox> g_filGiBoxes;

static float fil_depth_px(const Entity& e) { return (float)entity_visual_depth(e); }

static bool fil_in_gi_box(const Entity& e) {
    float x0 = (float)e.x, y0 = (float)e.y, z0 = (float)e.z;
    float x1 = x0 + (float)e.w, y1 = y0 + (float)e.h, z1 = z0 + fil_depth_px(e);
    for (const FilGiBox& b : g_filGiBoxes)
        if (x0 <= b.x1 && x1 >= b.x0 && y0 <= b.y1 && y1 >= b.y0 && z0 <= b.z1 && z1 >= b.z0) return true;
    return false;
}

/* What a volume's light depends on, as one number: the box and detail, the
   sky and time of day, the lights that can reach it and the still things
   around it (within its own size on each side). Moving things are left out
   (dynamic bodies, scripted entities), so a game does not re-bake when the
   player walks in. A new key re-bakes the volume; in the editor it must hold
   for a moment first, so dragging a wall does not restart the bake each
   frame, and during Play it is frozen. */
struct FilGiKey { unsigned long long now = 0, cand = 0; int stable = 0; bool set = false; };
static std::unordered_map<int, FilGiKey> g_filGiKeys;
static int g_filGiSerialSeen = -1;

static unsigned long long fil_gi_key(const Entity& vol, const float* xf) {
    unsigned long long k = 1469598103934665603ull;
    auto mix = [&](const void* d, size_t n) {
        const unsigned char* c = (const unsigned char*)d;
        for (size_t i = 0; i < n; ++i) { k ^= c[i]; k *= 1099511628211ull; }
    };
    auto mixi = [&](int v) { mix(&v, sizeof v); };
    auto mixs = [&](const std::string& v) { mix(v.data(), v.size()); mixi((int)v.size()); };
    for (int i = 0; i < 16; ++i) mixi((int)std::lround(xf[i] * 1000.f));
    mixi(vol.giDetail);
    mixi(g.skyMode); mixi(g.clearR); mixi(g.clearG); mixi(g.clearB);
    for (int i = 0; i < 6; ++i) mixs(g.skyFace[i]);
    mixi(g_env.dayCycle); mixi((int)std::lround(g_env.dayTime * 200.f));
    float vx0 = (float)vol.x, vy0 = (float)vol.y, vz0 = (float)vol.z;
    float vx1 = vx0 + (float)vol.w, vy1 = vy0 + (float)vol.h, vz1 = vz0 + fil_depth_px(vol);
    float px = (float)vol.w, py = (float)vol.h, pz = fil_depth_px(vol);
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || !entity_shown(s) || &e == &vol) continue;
        bool light = e.kind.rfind("light_", 0) == 0;
        bool solid = e.kind == "cube" || e.kind == "sphere" || e.kind == "cylinder" || e.kind == "capsule"
                  || e.kind == "model" || e.kind == "water" || e.kind == "mirror";
        if (!light && !solid) continue;
        if (!e.script.empty()) continue;
        if (e.hasBody && e.bodyType == 1) continue;
        if (!(light && (e.kind == "light_directional" || e.kind == "light_ambient"))) {
            float r = light ? (float)e.lightRange : 0.f;
            float x0 = (float)e.x - r, y0 = (float)e.y - r, z0 = (float)e.z - r;
            float x1 = (float)(e.x + e.w) + r, y1 = (float)(e.y + e.h) + r, z1 = (float)e.z + fil_depth_px(e) + r;
            if (x1 < vx0 - px || x0 > vx1 + px || y1 < vy0 - py || y0 > vy1 + py || z1 < vz0 - pz || z0 > vz1 + pz) continue;
        }
        mixs(e.kind);
        mixi(e.x); mixi(e.y); mixi(e.z); mixi(e.w); mixi(e.h); mixi(e.depth);
        mixi(e.rotDeg); mixi(e.rotX); mixi(e.rotY);
        mixi(e.r); mixi(e.g); mixi(e.b); mixi(e.a);
        mixi(e.emisR); mixi(e.emisG); mixi(e.emisB); mixi(e.emisStr); mixi(e.emisLight);
        mixi(e.matRough); mixi(e.matMetal);
        if (light) { mixi(e.lightIntensity); mixi(e.lightRange); mixi(e.lightAngle); mixi(e.lightTilt); }
        mixs(e.model); mixs(e.texAlbedo); mixs(e.texEmissive);
    }
    return k;
}

/* Live volumes: what changed since last frame, as world boxes with how far
   the change reaches (a light: its range; something glowing: a room's
   worth; anything else: a little). Moving things count here, unlike in the
   bake key. With the scene's Bounce Light on, things that appear or go away
   and the ground count too, and a move counts once it adds up to something. */
struct FilGiChange { float lo[3], hi[3], reach; };
struct FilGiSeen { unsigned long long h = 0; int frame = 0; FilGiChange c; };
static std::unordered_map<int, FilGiSeen> g_filGiEntHash;
static int g_filGiFrame = 0;
static unsigned long long g_filGiEnvHash = 0;

static void fil_gi_changes(std::vector<FilGiChange>& out, bool& everything) {
    everything = false;
    const bool bounce = g_env.bounce[0] != 0;
    const bool begun = !g_filGiEntHash.empty();
    ++g_filGiFrame;
    unsigned long long envH = 1469598103934665603ull;
    auto mixTo = [](unsigned long long& k, const void* d, size_t n) {
        const unsigned char* c = (const unsigned char*)d;
        for (size_t i = 0; i < n; ++i) { k ^= c[i]; k *= 1099511628211ull; }
    };
    int envv[6] = { g.skyMode, g.clearR, g.clearG, g.clearB, g_env.dayCycle, (int)std::lround(g_env.dayTime * 400.f) };
    mixTo(envH, envv, sizeof envv);
    if (envH != g_filGiEnvHash) { everything = g_filGiEnvHash != 0; g_filGiEnvHash = envH; }
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active) continue;
        bool light = e.kind.rfind("light_", 0) == 0;
        bool solid = e.kind == "cube" || e.kind == "sphere" || e.kind == "cylinder" || e.kind == "capsule"
                  || e.kind == "model" || (bounce && e.kind == "terrain");
        if (!light && !solid) continue;
        unsigned long long h = 1469598103934665603ull;
        int v[22] = { e.x, e.y, e.z, e.w, e.h, e.depth, e.rotDeg, e.rotX, e.rotY, e.r, e.g, e.b, e.a,
                      e.emisR, e.emisG, e.emisB, e.emisStr, e.lightIntensity, e.lightRange, e.lightTilt,
                      e.lightAngle, entity_shown(s) ? 1 : 0 };
        if (bounce) {
            for (int i = 0; i < 3; ++i) v[i] = (int)std::lround(v[i] / 8.f);
            for (int i = 6; i < 9; ++i) v[i] = (int)std::lround(v[i] / 5.f);
            int more[7] = { e.terrRev, e.terrSplatRev, e.matMetal, (int)std::hash<std::string>{}(e.texAlbedo),
                            e.scatterOn ? e.scatterRev + 1 : 0, e.grassDensity, e.dryMix };
            mixTo(h, more, sizeof more);
        }
        mixTo(h, v, sizeof v);
        auto it = g_filGiEntHash.find(e.id);
        if (it != g_filGiEntHash.end() && it->second.h == h) { it->second.frame = g_filGiFrame; continue; }
        bool fresh = it == g_filGiEntHash.end();
        FilGiSeen& seen = g_filGiEntHash[e.id];
        seen.h = h;
        seen.frame = g_filGiFrame;
        FilGiChange& c = seen.c;
        FilGiChange was = c;                 /* where it was matters as much */
        float d = fil_depth_px(e);
        c.lo[0] = e.x * kUnit;            c.hi[0] = (e.x + e.w) * kUnit;
        c.lo[1] = -(e.y + e.h) * kUnit;   c.hi[1] = -e.y * kUnit;
        c.lo[2] = -(e.z + d) * kUnit;     c.hi[2] = -e.z * kUnit;
        c.reach = light ? e.lightRange * kUnit : (e.emisStr > 0 ? 6.f + e.emisStr * 0.03f : 3.f);
        bool sun = light && (e.kind == "light_directional" || e.kind == "light_ambient");
        if (sun) c.reach = -1.f;
        if (fresh && !(bounce && begun)) continue;   /* first sight is not a change */
        if (fresh && !entity_shown(s)) continue;
        if (sun) { everything = true; continue; }
        out.push_back(c);
        if (!bounce || fresh) continue;
        float gap = 0.f;
        for (int a = 0; a < 3; ++a) gap = std::max(gap, std::fabs(was.lo[a] - c.lo[a]));
        if (gap > 2.f) out.push_back(was);
    }
    for (auto it = g_filGiEntHash.begin(); it != g_filGiEntHash.end();) {
        if (it->second.frame == g_filGiFrame) { ++it; continue; }
        if (bounce) { if (it->second.c.reach < 0.f) everything = true; else out.push_back(it->second.c); }
        it = g_filGiEntHash.erase(it);
    }
}

static void fil_gi() {
    g_filGiBoxes.clear();
    if (!p_fb_gi_begin2 || !p_fb_gi_volume2) return;
    p_fb_gi_begin2(g_giSerial, g_giBakeSerial);
    if (g_filGiSerialSeen != g_giSerial) {
        g_filGiSerialSeen = g_giSerial;
        g_filGiKeys.clear();
        g_filGiEntHash.clear();
        g_filGiEnvHash = 0;
    }
    const bool frozen = jolt_active() || g.physWorld != nullptr;   /* Play / exported game */
    std::vector<FilGiChange> giChanges;
    bool giEverything = false;
    const bool bounce = g_env.bounce[0] && p_fb_gi_follow;
    bool anyVolume = bounce;
    for (const Entity& e : g.entities) if (e.active && e.kind == "light_probe_volume") { anyVolume = true; break; }
    if (anyVolume) fil_gi_changes(giChanges, giEverything);
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || e.kind != "light_probe_volume" || !entity_shown(s)) continue;
        float xf[16];
        if (!gi_frame(e, xf)) continue;
        FilGiKey& K = g_filGiKeys[e.id];
        if (!K.set || !frozen) {
            unsigned long long k = fil_gi_key(e, xf);
            if (!K.set) { K.now = K.cand = k; K.set = true; }
            else if (k != K.now) {
                if (k != K.cand) { K.cand = k; K.stable = 0; }
                else if (++K.stable >= 20) K.now = k;
            } else K.cand = k;
        }
        /* a saved bake goes over once per scene load */
        auto it = g_giSaved.find(e.id);
        if (it != g_giSaved.end() && it->second.sentSerial != g_giSerial && p_fb_gi_load) {
            it->second.sentSerial = g_giSerial;
            p_fb_gi_load(e.id, it->second.key, it->second.n, it->second.data.data(), (int)it->second.data.size());
        }
        float p[4] = { e.giStrength / 100.f, (float)e.giLive, (float)e.giDetail, 0.f };
        p_fb_gi_volume2(e.id, xf, p, K.now);
        if (e.giLive && p_fb_gi_dirty) {
            if (giEverything) {
                float lo[3] = { xf[12], xf[13], xf[14] }, hi[3] = { xf[12], xf[13], xf[14] };
                p_fb_gi_dirty(e.id, lo, hi, 1e6f);
            }
            for (const FilGiChange& c : giChanges) p_fb_gi_dirty(e.id, c.lo, c.hi, c.reach);
        }
        /* rotation ignored: the unrotated box, padded, is close enough here */
        const float pad = 96.f;
        g_filGiBoxes.push_back({ (float)e.x - pad, (float)e.y - pad, (float)e.z - pad,
                                 (float)(e.x + e.w) + pad, (float)(e.y + e.h) + pad,
                                 (float)e.z + fil_depth_px(e) + pad });
    }
    if (!bounce) return;
    /* The scene's Bounce Light: three grids around the camera, fine to coarse. */
    static const int n[3] = { 20, 8, 20 };
    static const float cell[3] = { 2.f, 4.5f, 10.f };
    for (int k = 0; k < 3; ++k) {
        /* A little ahead of the eye, so more of the grid is in view. The editor
           often looks from far away: there it sits where the view turns around. */
        float ahead = 0.2f * n[0] * cell[k];
        if (!frozen) { V3 t = C.target - C.eye; ahead = std::max(ahead, std::sqrt(dot(t, t))); }
        V3 at = C.eye + C.fwd * ahead;
        if (g_split.n > 1) {   /* split screen shares one: between the players */
            const int m = g_split.seen ? g_split.seen : 1;
            at = v3(0, 0, 0);
            for (int i = 0; i < m; ++i) at = at + (g_split.seen ? g_split.eye[i] : C.eye) * (1.f / m);
        }
        float p[6] = { g_env.bounce[1] / 100.f, cell[k], frozen ? 1.f : 0.f, at.x, at.y, at.z };
        int id = -1 - k;                     /* no entity has these */
        p_fb_gi_follow(id, n, p);
        if (!p_fb_gi_dirty) continue;
        if (giEverything) {
            float at[3] = { C.eye.x, C.eye.y, C.eye.z };
            p_fb_gi_dirty(id, at, at, 1e6f);
        }
        for (const FilGiChange& c : giChanges) p_fb_gi_dirty(id, c.lo, c.hi, c.reach);
    }
}

static int fil_gi_progress(int id) {
    if (!g_useFilament || !p_fb_gi_progress) return -1;
    return p_fb_gi_progress(id);
}

/* Finished bakes to write next to the scene: from the renderer, or the one
   loaded with the scene while it still fits what is there. */
static void fil_gi_save(std::vector<std::pair<int, GiSavedBake>>& out) {
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || e.kind != "light_probe_volume") continue;
        GiSavedBake b;
        if (p_fb_gi_export) {
            int floats = p_fb_gi_export(e.id, &b.key, b.n, nullptr, 0);
            if (floats > 0) {
                b.data.resize((size_t)floats);
                if (p_fb_gi_export(e.id, &b.key, b.n, b.data.data(), floats) == floats) {
                    out.push_back({ e.id, std::move(b) });
                    continue;
                }
            }
        }
        auto it = g_giSaved.find(e.id);
        auto kt = g_filGiKeys.find(e.id);
        if (it != g_giSaved.end() && (kt == g_filGiKeys.end() || kt->second.now == it->second.key))
            out.push_back({ e.id, it->second });
    }
}

/* Glass: the shape with the glass material. A cube is a pane (its
   thinnest side is the thickness), with a matrix taking world points onto
   its crack map. */
static void fil_glass(const Entity& e, int slot, int kind, const float* shape, const Model* model) {
    if (!p_fb_glass) return;
    float p[21] = {};
    p[0] = e.glassFrost / 100.f;
    p[1] = e.glassBend / 100.f;
    p[2] = e.glassTint / 100.f;
    float th = std::min({ (float)e.w, (float)e.h, (float)depth_of(e) }) * kUnit;
    const uint8_t* crack = nullptr;
    int cn = 0;
    GlassFrame f;
    if (e.kind == "cube" && glass_frame(e, f)) {
        th = 2.f * f.h[2] * kUnit;
        float c[3] = { f.c[0] * kUnit, f.c[1] * kUnit, f.c[2] * kUnit };
        for (int r = 0; r < 3; ++r) {
            float sc = 1.f / (2.f * f.h[r] * kUnit);
            float row[3] = { f.ax[r][0] * sc, f.ax[r][1] * sc, f.ax[r][2] * sc };
            for (int k = 0; k < 3; ++k) p[4 + k * 4 + r] = row[k];
            p[4 + 12 + r] = -(row[0] * c[0] + row[1] * c[1] + row[2] * c[2]) + (r < 2 ? 0.5f : 0.f);
        }
        p[4 + 15] = 1.f;
        crack = glass_crack_rgb(slot, &cn);
        p[20] = crack ? 1.f : 0.f;
    }
    p[3] = th;
    if (kind == 5 && model) {
        const FilModelCpu& cpu = fil_model_cpu(*model);
        if (cpu.pos.empty()) return;
        p_fb_glass(e.id, 5, cpu.pos.data(), cpu.nrm.data(), (int)cpu.pos.size() / 3, shape, e.r, e.g, e.b,
                   p, 21, crack, cn, (unsigned)e.glassRev);
        return;
    }
    if (kind == 4) {
        CapsuleLocal cap = capsule_local((float)e.w, (float)e.h);
        std::vector<float> pos, nrm;
        capsule_emit(cap, 1, 1, 1, [&](float px, float py, float pz, float nx, float ny, float nz) {
            float n2 = nx * nx + ny * ny + nz * nz;
            float inv = n2 > 1e-8f ? 1.0f / std::sqrt(n2) : 0;
            pos.push_back(px); pos.push_back(py); pos.push_back(pz);
            nrm.push_back(nx * inv); nrm.push_back(ny * inv); nrm.push_back(nz * inv);
        });
        if (pos.size() >= 9)
            p_fb_glass(e.id, 0, pos.data(), nrm.data(), (int)pos.size() / 3, shape, e.r, e.g, e.b,
                       p, 21, nullptr, 0, 0);
        return;
    }
    p_fb_glass(e.id, kind, nullptr, nullptr, 0, shape, e.r, e.g, e.b, p, 21, crack, cn, (unsigned)e.glassRev);
}

/* The pieces of broken glass, with the look of the pane each came from. */
static void fil_glass_shards() {
    if (!p_fb_glass) return;
    std::vector<int> srcs;
    glass_shard_sources(srcs);
    float ppm = g.pixelsPerMeter < 1.f ? 50.f : g.pixelsPerMeter;
    std::vector<float> pos, nrm;
    for (int src : srcs) {
        pos.clear(); nrm.clear();
        glass_shard_tris(src, ppm * kUnit, pos, nrm);
        if (pos.size() < 9) continue;
        float p[21] = {};
        int r = 235, gg = 240, b = 238;
        p[1] = 0.4f; p[2] = 0.3f;
        if (src >= 0) {
            const Entity& e = g.entities[src];
            p[0] = e.glassFrost / 100.f; p[1] = e.glassBend / 100.f; p[2] = e.glassTint / 100.f;
            r = e.r; gg = e.g; b = e.b;
        }
        p[3] = 0.01f;
        float id[16];
        fil_ident(id);
        p_fb_glass(-1, 0, pos.data(), nrm.data(), (int)pos.size() / 3, id, r, gg, b, p, 21, nullptr, 0, 0);
    }
}

static void water_waves_send(const Entity& e);   /* water_waves.inl */

static void fil_entity(const Entity& e, int slot, int outline, int or_, int og, int ob) {
    if (!p_fb_prim || !p_fb_model || !p_fb_tris) return;
    if (e.kind == "light_probe_volume" || e.kind == "fog_volume" || e.kind == "trail3d"
        || e.kind == "nav_area" || e.kind == "trigger_zone" || e.kind == "look_zone" || e.kind == "waypoint") return;   /* the editor draws a marker */
    if (e.kind == "tree") { if (!outline) fil_tree(e); return; }
    if (is_plants(e)) return;   /* fil_all_plants: they stand all over the scene, not where the object is */
    if (e.kind == "terrain") {
        if (!outline) {
            if (!terr_ok(e)) terr_generate(g.entities[slot]);
            fil_terrain(e);
            fil_scatter(e);
        }
        return;
    }
    float shape[16];
    int kind = 1;
    const Model* model = nullptr;
    if (!fil_shape(e, shape, &kind, &model)) return;
    if (!outline && C.valid && !(e.emisLight) && (kind == 5 || e.kind == "cube" || e.kind == "cylinder" || e.kind == "sphere" || e.kind == "capsule")) {
        /* too far away to cover two pixels: a big world has many of these */
        const V3 gap = C.eye - v3(shape[12], shape[13], shape[14]);
        const float across = (float)std::max({ e.w, e.h, e.depth }) * kUnit * C.f;
        if (across * across < 4.f * dot(gap, gap)) return;
    }
    int r = outline ? or_ : e.r;
    int g = outline ? og : e.g;
    int b = outline ? ob : e.b;
    if (outline && e.kind == "cloth" && p_fb_line) {
        /* along the edge of the sheet; a box would cut through its folds */
        std::vector<float> n;
        int cols, rows;
        cloth_view(slot, e, cloth_ppm() * kUnit, n, cols, rows);
        auto line = [&](int p, int q) {
            const float* u = &n[(size_t)p * 3];
            const float* v = &n[(size_t)q * 3];
            const V3 mid = v3(u[0], u[1], u[2]);
            const V3 to = C.eye - mid;
            const float px = std::sqrt(dot(to, to)) / (C.f > 1.f ? C.f : 1.f);
            for (int k = 0; k < 2; ++k) {   /* two pixels wide */
                const V3 o = (std::fabs(v[1] - u[1]) > std::fabs(v[0] - u[0]) + std::fabs(v[2] - u[2]) ? C.right : C.up) * (px * k);
                p_fb_line(u[0] + o.x, u[1] + o.y, u[2] + o.z, v[0] + o.x, v[1] + o.y, v[2] + o.z, r, g, b, 255, 0);
            }
        };
        for (int i = 0; i + 1 < cols; ++i) { line(i, i + 1); line((rows - 1) * cols + i, (rows - 1) * cols + i + 1); }
        for (int j = 0; j + 1 < rows; ++j) { line(j * cols, (j + 1) * cols); line(j * cols + cols - 1, (j + 1) * cols + cols - 1); }
        return;
    }
    int a = outline ? 255 : std::clamp(e.a, 0, 255);
    if (outline) {
        /* A fixed scale (the old 3%) is a hairline on a small prop and a wide
           band on a large box. Push each axis out by ~1.5 pixels instead. */
        V3 center = v3(shape[12], shape[13], shape[14]);
        V3 gap = center - C.eye;
        float dist = std::sqrt(dot(gap, gap));
        if (dist < 0.05f) dist = 0.05f;
        float pad = 1.5f * dist / (C.f > 1.f ? C.f : 1.f);
        auto dit = g_filDisp.find(slot);
        if (kind >= 1 && kind <= 3 && !e.texHeight.empty() && e.matBump > 0
            && dit != g_filDisp.end() && dit->second && dit->second->kind == kind) {
            float ax = std::sqrt(shape[0] * shape[0] + shape[1] * shape[1] + shape[2] * shape[2]);
            pad += dit->second->rise * ax;
        }
        auto inflate = [&](int i) {
            float len = std::sqrt(shape[i] * shape[i] + shape[i + 1] * shape[i + 1] + shape[i + 2] * shape[i + 2]);
            if (len < 1e-5f) return;
            float s = (len + pad) / len;
            shape[i] *= s; shape[i + 1] *= s; shape[i + 2] *= s;
        };
        inflate(0); inflate(4); inflate(8);
    } else if (e.selected) {
        g_filSel.push_back(slot);
    }
    float c0 = std::sqrt(shape[0] * shape[0] + shape[1] * shape[1] + shape[2] * shape[2]);
    float c1 = std::sqrt(shape[4] * shape[4] + shape[5] * shape[5] + shape[6] * shape[6]);
    float c2 = std::sqrt(shape[8] * shape[8] + shape[9] * shape[9] + shape[10] * shape[10]);
    bool floorLike = e.kind != "cloth" && fil_is_floor(c0, c1, c2) && !(g_env.bounce[0] && p_fb_gi_follow)
                  && !(g_filGiBoxes.size() && fil_in_gi_box(e));
    int cast = (!outline && a >= 250 && g_shadows && !floorLike) ? 1 : 0;
    int mode = outline ? 2 : 0;
    if (!outline && e.kind == "reflection_probe") {
        /* Editor only (layer 2), so the probe never captures its own marker. */
        if (p_fb_mat_params) p_fb_mat_params(0.04f, 1.f, 1.f, 1.f, 0.f);
        if (p_fb_layer) p_fb_layer(2);
        p_fb_prim(2, shape, 240, 240, 244, 255, 0, 0);
        if (p_fb_layer) p_fb_layer(1);
        return;
    }
    if (!outline && e.kind == "mirror") {
        /* A frame in the object's color, with the glass on its front (+z) face,
           inset by a 6 px border. */
        if (p_fb_mat_params) p_fb_mat_params(0.45f, 0.f, 1.f, 1.f, 0.f);
        p_fb_prim(1, shape, r, g, b, 255, cast, 0);
        if (p_fb_mirror) {
            float bx = e.w > 24 ? 1.f - 12.f / (float)e.w : 0.5f;
            float by = e.h > 24 ? 1.f - 12.f / (float)e.h : 0.5f;
            float dz = std::max(c2, 1e-3f);
            float loc[16], glass[16];
            fil_ident(loc);
            loc[0] = 0.5f * bx;
            loc[5] = 0.5f * by;
            loc[14] = 0.5f + 0.004f / dz;
            fil_mul(glass, shape, loc);
            p_fb_mirror(glass, 235, 238, 242);
        }
        return;
    }
    if (!outline && e.kind == "water") {
        /* The surface is the top of the box: local x across, local y into
           the scene (so flow 90 degrees runs away from the default view),
           +z up. Without the bridge's water it draws as a plain box. */
        if (p_fb_water) {
            float c1n = std::max(c1, 1e-5f);
            float wx[16];
            for (int i = 0; i < 3; ++i) {
                wx[i] = shape[i] * 0.5f;
                wx[4 + i] = -shape[8 + i] * 0.5f;
                wx[8 + i] = shape[4 + i] / c1n;
                wx[12 + i] = shape[12 + i] + shape[4 + i] * 0.5f;
            }
            wx[3] = wx[7] = wx[11] = 0.f;
            wx[15] = 1.f;
            /* Clear water overrides clarity, visibility and deep color. */
            const bool clearOn = e.waterClearOn != 0;
            p_fb_water(wx, r, g, b, clearOn ? 1.f : e.waterClarity / 100.f, e.waterWave / 100.f,
                       e.waterSpeed / 100.f, (float)e.waterFlowDir, e.waterFlow / 100.f);
            if (p_fb_water_look) {
                float look[10] = { clearOn ? 120.f : (float)e.waterDeepR, clearOn ? 190.f : (float)e.waterDeepG,
                                   clearOn ? 200.f : (float)e.waterDeepB,
                                   clearOn ? 100.f : (float)e.waterVis, e.waterCaustic / 100.f, e.waterBend / 100.f, c1,
                                   e.waterFoam / 100.f, e.waterFoamW / 50.f, (float)e.waterWet };
                p_fb_water_look(look, 10);
            }
            water_waves_send(e);
            return;
        }
    }
    if (!outline && e.glass && e.kind != "water" && e.kind != "mirror") {
        if (!e.glassBroken) fil_glass(e, slot, kind, shape, model);
        return;
    }
    if (outline && e.glassBroken) return;
    if (!outline) fil_scatter(e);
    const MapImg* baseM = nullptr;
    const MapImg* nrmM = nullptr;
    const MapImg* metalM = nullptr;
    const MapImg* roughM = nullptr;
    const MapImg* heightM = nullptr;
    const MapImg* aoM = nullptr;
    bool haveMaps = false;
    /* A built-in surface replaces the object's own maps. */
    const EntMapSet* surfM = (!outline && e.matSurface > 0 && kind != 4)
        ? surface_maps(e.matSurface, e.matWear) : nullptr;
    if (surfM) {
        baseM = &surfM->base; nrmM = &surfM->nrm; metalM = &surfM->metal;
        roughM = &surfM->rough; heightM = &surfM->height; aoM = &surfM->ao;
        haveMaps = true;
    } else if (!outline) {
        if (kind == 5 && model) {
            if (ent_has_tex(e)) {
                const EntMapSet* maps = ent_maps_for_draw(slot, e, model, true);
                if (maps) {
                    baseM = &maps->base; nrmM = &maps->nrm; metalM = &maps->metal;
                    roughM = &maps->rough; heightM = &maps->height; aoM = &maps->ao;
                    haveMaps = ent_maps_any(*maps);
                }
            } else if (!g_plainModel) {
                baseM = &model->base; nrmM = &model->nrm; metalM = &model->metal;
                roughM = &model->rough; heightM = &model->height;
                haveMaps = model->base.w > 0 || model->nrm.w > 0 || model->metal.w > 0
                        || model->rough.w > 0 || model->height.w > 0;
            }
        } else if (ent_has_tex(e)) {
            const EntMapSet* maps = ent_maps_for_draw(slot, e, nullptr, true);
            if (maps) {
                baseM = &maps->base; nrmM = &maps->nrm; metalM = &maps->metal;
                roughM = &maps->rough; heightM = &maps->height; aoM = &maps->ao;
                haveMaps = ent_maps_any(*maps);
            }
        }
    }
    auto map_ptr = [](const MapImg* im) -> const unsigned char* {
        return im && im->w > 0 ? im->rgb.data() : nullptr;
    };
    auto map_w = [](const MapImg* im) { return im ? im->w : 0; };
    auto map_h = [](const MapImg* im) { return im ? im->h : 0; };
    /* Albedo map already has color; multiply by entity tint would wash it to flat orange. */
    if (!outline && map_ptr(baseM)) {
        r = 255;
        g = 255;
        b = 255;
        /* Tint: a built-in surface takes on the object's color, brightened
           so a dark color does not just darken it. */
        if (surfM && e.matTint > 0) {
            float t = e.matTint / 100.f;
            int mx = std::max(1, std::max(e.r, std::max(e.g, e.b)));
            auto tint = [&](int c) { return (int)std::lround(255.f * (1.f - t) + c * 255.f / mx * t); };
            r = tint(e.r); g = tint(e.g); b = tint(e.b);
        }
    }
    /* If this entity returns before drawing, do not let its glow reach the next one. */
    bool emisSent = false;
    struct EmisGuard {
        bool& sent;
        ~EmisGuard() { if (sent && p_fb_emissive) p_fb_emissive(0, 0, 0, nullptr, 0, 0); }
    } emisGuard{ emisSent };
    /* What the bridge forgets after each draw. */
    auto again = [&] {
        /* Depth of the height map (parallax) and the AO map, for this draw. */
        if (!outline && haveMaps && p_fb_mat_surface) {
            float depth = map_ptr(heightM) ? e.matDepth / 100.f * 0.06f : 0.f;
            p_fb_mat_surface(depth, 0.8f, map_ptr(aoM), map_w(aoM), map_h(aoM));
        }
        /* Glow for this draw only; the bridge clears it after the next draw call.
           The color is sRGB 0..255, sent linear and scaled by strength. A map on
           a primitive needs the mapped path, which has UVs. */
        if (!outline && p_fb_emissive && e.emisStr > 0) {
            auto lin = [](int c) {
                float v = std::clamp(c, 0, 255) / 255.0f;
                return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
            };
            float k = e.emisStr / 100.0f;
            const MapImg* em = ent_emis_map(e);
            p_fb_emissive(lin(e.emisR) * k, lin(e.emisG) * k, lin(e.emisB) * k,
                          em ? em->rgb.data() : nullptr, em ? em->w : 0, em ? em->h : 0);
            emisSent = true;
            if (em && kind >= 1 && kind <= 3) haveMaps = true;
        }
        if (!outline && p_fb_mat_params) {
            float rough = (float)e.matRough / 100.f;
            float metal = (float)e.matMetal / 100.f;
            float bump = (float)e.matBump / 100.f;
            /* a built-in surface's own shine; Roughness 55 keeps it, lower is glossier */
            if (surfM) { rough = (float)e.matRough / 55.f; metal = 1.f; }
            if (rough < 0.04f) rough = 0.04f;
            if (rough > 1.f) rough = 1.f;
            if (metal < 0.f) metal = 0.f;
            if (metal > 1.f) metal = 1.f;
            if (bump < 0.f) bump = 0.f;
            if (bump > 4.f) bump = 4.f;
            /* .obj models carry their own authored UV atlas (keep tile = 1.0,
               matching OpenGL 3.3); primitives tile seamless textures by e.matTile. */
            float tile = (kind == 5 && model && !surfM) ? 1.f : (float)e.matTile;
            p_fb_mat_params(rough, metal, bump, tile, 0.f);
        }
    };
    again();
    if (!outline && p_fb_sheet && e.kind == "cloth") {
        std::unique_ptr<FilCloth>& own = g_filCloth[slot];
        if (!own) own = std::make_unique<FilCloth>();
        FilCloth& s = *own;
        int cols = 2, rows = 2;
        cloth_view(slot, e, cloth_ppm() * kUnit, s.node, cols, rows);
        fil_cloth_smooth(s.node, cols, rows, 3, s.fine);
        p_fb_sheet(&s, s.fine.data(), cols, rows, r, g, b, a, cast,
                   map_ptr(baseM), map_w(baseM), map_h(baseM),
                   map_ptr(nrmM), map_w(nrmM), map_h(nrmM),
                   map_ptr(metalM), map_w(metalM), map_h(metalM),
                   map_ptr(roughM), map_w(roughM), map_h(roughM),
                   map_ptr(heightM), map_w(heightM), map_h(heightM));
        return;
    }
    SoftView soft;
    if (p_fb_skin && p_fb_model_forget && soft_view(slot, soft)) {
        if (outline) return;
        std::unique_ptr<FilSoft>& own = g_filSoft[slot];
        if (!own) own = std::make_unique<FilSoft>();
        FilSoft& s = *own;
        const float bump = std::clamp((float)e.matBump / 100.f, 0.f, 4.f);
        const MapImg* rise = haveMaps && !surfM && kind >= 1 && kind <= 3 && map_ptr(heightM) && bump > 0.01f ? heightM : nullptr;
        const void* rk = rise ? (const void*)rise->rgb.data() : nullptr;
        if (s.stamp != soft.stamp || s.height != rk || s.cpu.pos.empty()) {
            if (!s.cpu.pos.empty()) p_fb_model_forget(&s);
            s.stamp = soft.stamp;
            s.height = rk;
            s.cpu = {};
            if (kind == 5 && model) s.cpu = fil_model_cpu(*model);
            else if (kind == 4) {
                capsule_emit(capsule_local((float)e.w, (float)e.h), c0, c1, c2, [&](float x, float y, float z, float nx, float ny, float nz) {
                    s.cpu.pos.insert(s.cpu.pos.end(), { x, y, z });
                    s.cpu.nrm.insert(s.cpu.nrm.end(), { nx, ny, nz });
                    s.cpu.uv.insert(s.cpu.uv.end(), { 0.f, 0.f });
                });
            } else {
                FilDisp d;
                static const FilHeightGrid kFlat = [] { FilHeightGrid h; h.w = h.h = 1; h.v = { 0.5f }; return h; }();
                d.kind = kind;
                d.tile = std::clamp((float)e.matTile, 0.25f, 32.f);
                d.amp = rise ? 0.05f * bump : 0.f;
                fil_disp_build(d, rise ? fil_height_grid(*rise) : kFlat, rise ? 1 : 4);
                s.cpu = std::move(d.cpu);
            }
            /* the object's size goes into the mesh, so the bones only turn and bend */
            for (size_t i = 0; i + 2 < s.cpu.pos.size(); i += 3) {
                s.cpu.pos[i] *= c0; s.cpu.pos[i + 1] *= c1; s.cpu.pos[i + 2] *= c2;
                V3 nn = norm(v3(s.cpu.nrm[i] / c0, s.cpu.nrm[i + 1] / c1, s.cpu.nrm[i + 2] / c2));
                s.cpu.nrm[i] = nn.x; s.cpu.nrm[i + 1] = nn.y; s.cpu.nrm[i + 2] = nn.z;
            }
            fil_soft_hang(s, soft);
        }
        soft_bones(slot, soft.ppm * kUnit, s.bones);
        float at[16];
        fil_ident(at);
        for (int k = 0; k < 3; ++k) at[12 + k] = shape[12 + k];
        for (size_t i = 0; i + 15 < s.bones.size(); i += 16)
            for (int k = 0; k < 3; ++k) s.bones[i + 12 + k] -= at[12 + k];
        p_fb_skin(s.jo.data(), s.we.data(), s.bones.data(), (int)s.bones.size() / 16);
        p_fb_model(&s, s.cpu.pos.data(), s.cpu.nrm.data(), s.cpu.uv.data(), (int)s.cpu.pos.size() / 3,
                   at, r, g, b, a, cast,
                   map_ptr(baseM), map_w(baseM), map_h(baseM),
                   map_ptr(nrmM), map_w(nrmM), map_h(nrmM),
                   map_ptr(metalM), map_w(metalM), map_h(metalM),
                   map_ptr(roughM), map_w(roughM), map_h(roughM),
                   map_ptr(heightM), map_w(heightM), map_h(heightM));
        return;
    }
    if (kind == 4) {
        CapsuleLocal cap = capsule_local((float)e.w, (float)e.h);
        float sx = shape[0], sy = shape[5], sz = shape[10];
        (void)sx; (void)sy; (void)sz;
        std::vector<float> pos, nrm;
        capsule_emit(cap, 1, 1, 1, [&](float px, float py, float pz, float nx, float ny, float nz) {
            float n2 = nx * nx + ny * ny + nz * nz;
            float inv = n2 > 1e-8f ? 1.0f / std::sqrt(n2) : 0;
            pos.push_back(px); pos.push_back(py); pos.push_back(pz);
            nrm.push_back(nx * inv); nrm.push_back(ny * inv); nrm.push_back(nz * inv);
        });
        if (pos.size() >= 9)
            p_fb_tris(pos.data(), nrm.data(), (int)pos.size() / 3, shape, r, g, b, a,
                      mode == 0, outline ? 2 : 1, mode == 0, cast);
        return;
    }
    if (kind == 5 && model) {
        const std::vector<Mat>* skin = p_fb_skin ? anim_skin(e, *model) : nullptr;
        FilModelCpu posed;
        if (skin && outline) fil_skin_cpu(*model, *skin, posed.pos, posed.nrm);
        const FilModelCpu& cpu = posed.pos.empty() ? fil_model_cpu(*model) : posed;
        if (cpu.pos.empty()) return;
        if (outline) {
            std::vector<float> wp, wn;
            wp.reserve(cpu.pos.size());
            wn.reserve(cpu.nrm.size());
            int n = (int)cpu.pos.size() / 3;
            for (int i = 0; i < n; ++i) {
                float x = cpu.pos[i * 3], y = cpu.pos[i * 3 + 1], z = cpu.pos[i * 3 + 2];
                wp.push_back(shape[0] * x + shape[4] * y + shape[8] * z + shape[12]);
                wp.push_back(shape[1] * x + shape[5] * y + shape[9] * z + shape[13]);
                wp.push_back(shape[2] * x + shape[6] * y + shape[10] * z + shape[14]);
                float nx = cpu.nrm[i * 3], ny = cpu.nrm[i * 3 + 1], nz = cpu.nrm[i * 3 + 2];
                wn.push_back(nx); wn.push_back(ny); wn.push_back(nz);
            }
            float id[16];
            fil_ident(id);
            p_fb_tris(wp.data(), wn.data(), n, id, r, g, b, a, 0, 2, 0, 0);
            return;
        }
        if (skin) {
            /* each draw clears what was set for it, so set it again per part */
            std::vector<Mat> own;
            bool firstPart = true;
            for (const auto& part : fil_skin_parts(*model)) {
                own.clear();
                for (int j : part->joints) own.push_back((*skin)[(size_t)j]);
                if (own.empty()) own.emplace_back();
                if (!firstPart) again();
                firstPart = false;
                p_fb_skin(part->jo.data(), part->we.data(), own[0].m, (int)own.size());
                p_fb_model(part.get(), part->cpu.pos.data(), part->cpu.nrm.data(), part->cpu.uv.data(), (int)part->cpu.pos.size() / 3,
                           shape, r, g, b, a, cast,
                           map_ptr(baseM), map_w(baseM), map_h(baseM),
                           map_ptr(nrmM), map_w(nrmM), map_h(nrmM),
                           map_ptr(metalM), map_w(metalM), map_h(metalM),
                           map_ptr(roughM), map_w(roughM), map_h(roughM),
                           map_ptr(heightM), map_w(heightM), map_h(heightM));
            }
            return;
        }
        p_fb_model(model, cpu.pos.data(), cpu.nrm.data(), cpu.uv.data(), (int)cpu.pos.size() / 3,
                   shape, r, g, b, a, cast,
                   map_ptr(baseM), map_w(baseM), map_h(baseM),
                   map_ptr(nrmM), map_w(nrmM), map_h(nrmM),
                   map_ptr(metalM), map_w(metalM), map_h(metalM),
                   map_ptr(roughM), map_w(roughM), map_h(roughM),
                   map_ptr(heightM), map_w(heightM), map_h(heightM));
        return;
    }
    float bumpAmt = std::clamp((float)e.matBump / 100.f, 0.f, 4.f);
    if (haveMaps && !surfM && mode == 0 && kind >= 1 && kind <= 3 && map_ptr(heightM) && bumpAmt > 0.01f
        && p_fb_model && p_fb_model_forget) {
        float tile = std::clamp((float)e.matTile, 0.25f, 32.f);
        const FilDisp* disp = fil_disp_for(slot, kind, *heightM, tile, 0.05f * bumpAmt);
        const FilModelCpu& cpu = disp->cpu;
        if (!cpu.pos.empty()) {
            p_fb_model(disp, cpu.pos.data(), cpu.nrm.data(), cpu.uv.data(), (int)cpu.pos.size() / 3,
                       shape, r, g, b, a, cast,
                       map_ptr(baseM), map_w(baseM), map_h(baseM),
                       map_ptr(nrmM), map_w(nrmM), map_h(nrmM),
                       map_ptr(metalM), map_w(metalM), map_h(metalM),
                       map_ptr(roughM), map_w(roughM), map_h(roughM),
                       map_ptr(heightM), map_w(heightM), map_h(heightM));
            return;
        }
    }
    if (haveMaps && p_fb_prim_maps && mode == 0) {
        p_fb_prim_maps(kind, shape, r, g, b, a, cast, mode,
                       map_ptr(baseM), map_w(baseM), map_h(baseM),
                       map_ptr(nrmM), map_w(nrmM), map_h(nrmM),
                       map_ptr(metalM), map_w(metalM), map_h(metalM),
                       map_ptr(roughM), map_w(roughM), map_h(roughM),
                       map_ptr(heightM), map_w(heightM), map_h(heightM));
        return;
    }
    p_fb_prim(kind, shape, r, g, b, a, cast, mode);
}

/* How bright rain is: lit by the sky, so a share of the ambient light. */
static float g_rainGain = 1.1f;

static void fil_particles() {
    if (!p_fb_sprite) return;
    PartDraw buf[kPartMax];
    int n = part_collect_3d(buf, kPartMax);
    struct WxBatch { int image; bool rain; const PartPix* pix; std::vector<float> pos; std::vector<unsigned char> col; };
    std::vector<WxBatch> batches;
    for (int i = 0; i < n; ++i) {
        const PartDraw& d = buf[i];
        const PartPix* pix = part_pixels(d.image);
        if (!pix || pix->w < 1) continue;
        float cx = d.x * kUnit, cy = -d.y * kUnit, cz = -d.z * kUnit;
        V3 c = v3(cx, cy, cz), p0, p1, p2, p3;
        if (d.streak) {
            /* along its motion, so wind-driven rain slants */
            V3 along = v3(d.vx, -d.vy, -d.vz);
            if (dot(along, along) < 1e-6f) along = v3(0, -1, 0);
            along = norm(along);
            V3 across = cross(C.fwd, along);
            if (dot(across, across) < 1e-8f) across = C.right;
            across = norm(across);
            float hw = d.size * kUnit * 0.06f;
            float hh = d.size * kUnit * 0.35f;
            if (hw < 0.01f) hw = 0.01f;
            p0 = c - across * hw - along * hh;
            p1 = c + across * hw - along * hh;
            p2 = c + across * hw + along * hh;
            p3 = c - across * hw + along * hh;
        } else {
            float hs = d.size * kUnit * 0.5f;
            p0 = c - C.right * hs - C.up * hs;
            p1 = c + C.right * hs - C.up * hs;
            p2 = c + C.right * hs + C.up * hs;
            p3 = c - C.right * hs + C.up * hs;
        }
        float pos[12] = { p0.x, p0.y, p0.z, p1.x, p1.y, p1.z, p2.x, p2.y, p2.z, p3.x, p3.y, p3.z };
        /* rain catches the light rather than darkening what is behind */
        bool rain = d.streak && d.image == g_env.rainImg;
        /* weather (rain, snow, splashes): hundreds alike, one draw a picture */
        if (p_fb_sprite_batch && (d.tag == -2 || d.tag == -3 || d.tag == -5)) {
            WxBatch* bt = nullptr;
            for (WxBatch& w : batches) if (w.image == d.image && w.rain == rain) { bt = &w; break; }
            if (!bt) { batches.push_back(WxBatch{ d.image, rain, pix, {}, {} }); bt = &batches.back(); }
            bt->pos.insert(bt->pos.end(), pos, pos + 12);
            unsigned char c4[4] = { (unsigned char)d.r, (unsigned char)d.g, (unsigned char)d.b, (unsigned char)std::clamp(d.a, 0, 255) };
            bt->col.insert(bt->col.end(), c4, c4 + 4);
            continue;
        }
        /* Row 0 of the picture is the top. v = 0 is that row, so the top of the quad uses it. */
        float uv[8] = { 0, 1, 1, 1, 1, 0, 0, 0 };
        if (p_fb_sprite_add) p_fb_sprite_add(rain ? 1.f : 0.f, rain ? g_rainGain : 1.f);
        p_fb_sprite(pix, pix->rgba.data(), pix->w, pix->h, pos, uv, d.r, d.g, d.b, d.a);
    }
    if (p_fb_sprite_add) p_fb_sprite_add(0.f, 1.f);
    for (const WxBatch& w : batches)
        p_fb_sprite_batch(w.pix, w.pix->rgba.data(), w.pix->w, w.pix->h, w.pos.data(), w.col.data(),
                          (int)w.col.size() / 4, w.rain ? 1.f : 0.f, w.rain ? g_rainGain : 1.f);
}

static void fil_outline(int or_, int og, int ob) {
    for (int s : g_filSel) {
        if (!active_slot(s)) continue;
        fil_entity(g.entities[s], s, 1, or_, og, ob);
    }
}

static float fil_peak(float r, float g, float b) {
    float m = r;
    if (g > m) m = g;
    if (b > m) m = b;
    return m < 1e-4f ? 1e-4f : m;
}

/* Scene shadow settings (Settings > Scene > Shadows) and the quality pref. */
static void fil_shadows() {
    if (p_fb_vertex) p_fb_vertex(g_env.vertex[0], g_env.vertex[1] / 100.f);
    if (!p_fb_shadows) return;
    const int* v = g_env.shad;
    float p[5] = { (float)g_shadowQuality, v[0] / 100.f, (float)v[1], (float)v[2], v[3] / 100.f };
    p_fb_shadows(p, 5);
}

static void fil_lights() {
    if (!p_fb_sun || !p_fb_ambient) return;
    /* Lamp shadows cost a map each (six for a point light), so only the
       shadowed lamps nearest the camera keep them. */
    const int lampMax = g_shadowQuality >= 2 ? 6 : (g_shadowQuality == 1 ? 3 : 1);
    std::vector<std::pair<float, int>> shadowed;
    for (int i = 0; i < (int)g_lights.size(); ++i) {
        const Light& l = g_lights[i];
        if ((l.type == 1 || l.type == 2) && l.shadow) {
            V3 gap = l.pos - C.eye;
            float d = std::sqrt(dot(gap, gap)) - l.range * 0.5f;
            shadowed.push_back({ d, i });
        }
    }
    std::sort(shadowed.begin(), shadowed.end());
    std::vector<char> lampCast(g_lights.size(), 0);
    for (int k = 0; k < (int)shadowed.size() && k < lampMax; ++k) lampCast[shadowed[k].second] = 1;
    int anyAmb = 0;
    float ar = 0.42f, ag = 0.42f, ab = 0.44f;
    int sun = 0;
    for (const Light& l : g_lights) {
        if (l.type == 3) {
            if (!anyAmb) { ar = ag = ab = 0; anyAmb = 1; }
            ar += l.r; ag += l.g; ab += l.b;
        }
    }
    /* a grey sky holds back the sun and spreads its light round */
    float sunK = 1.f;
    if (g.skyMode == 5 && !g_stage) {
        float oc = g_skyLiveNow.overcast;
        sunK = 1.f - 0.85f * oc;
        float lum = (ar + ag + ab) / 3.f;
        float k = 1.f + 0.35f * oc;
        ar = (ar + (lum - ar) * oc * 0.6f) * k;
        ag = (ag + (lum - ag) * oc * 0.6f) * k;
        ab = (ab + (lum - ab) * oc * 0.6f) * k;
    }
    /* lightning lights everything from the sky for a moment */
    float fl = g_stage ? 0.f : env_flash();
    if (fl > 0.f) {
        float k = fl * (1.2f + 1.5f * g_env.storm);
        ar += 0.75f * k; ag += 0.8f * k; ab += 1.f * k;
    }
    p_fb_ambient(ar, ag, ab);
    for (int li = 0; li < (int)g_lights.size(); ++li) {
        const Light& l = g_lights[li];
        float m = fil_peak(l.r, l.g, l.b);
        if (p_fb_light_shadow && l.type != 3)
            p_fb_light_shadow(l.type == 0 ? (l.shadow ? -1 : 0) : (lampCast[li] ? 1 : 0), l.soft > 0.f ? l.soft : 0.f);
        float cr = l.r / m, cg = l.g / m, cb = l.b / m;
        if (l.type == 0) {
            p_fb_sun(l.dir.x, l.dir.y, l.dir.z, cr, cg, cb, m * 32000.0f * sunK, sun == 0 && (g_shadows || g_stage));
            sun = 1;
        } else if (l.type == 1 && p_fb_point) {
            float range = l.range > 0.05f ? l.range : 0.05f;
            p_fb_point(l.pos.x, l.pos.y, l.pos.z, cr, cg, cb, m * 600.0f * range * range, range);
        } else if (l.type == 2 && p_fb_spot) {
            float range = l.range > 0.05f ? l.range : 0.05f;
            float outer = std::clamp(l.cone * 0.5f, 1.0f, 89.0f) * 0.0174532925f;
            float inner = outer * 0.65f;
            p_fb_spot(l.pos.x, l.pos.y, l.pos.z, l.dir.x, l.dir.y, l.dir.z,
                      cr, cg, cb, m * 800.0f * range * range, range, inner, outer);
        }
    }
}

static void fil_sky_submit() {
    if (!p_fb_sky) return;
    const SkyCpu* sky = sky_cpu();
    if (!sky || sky->face[0].w < 1 || sky->face[0].rgb.empty()) {
        p_fb_sky(nullptr, nullptr, nullptr);
        return;
    }
    const unsigned char* faces[6];
    int wh[12];
    for (int i = 0; i < 6; ++i) {
        faces[i] = sky->face[i].rgb.empty() ? nullptr : sky->face[i].rgb.data();
        wh[i * 2] = sky->face[i].w;
        wh[i * 2 + 1] = sky->face[i].h;
    }
    p_fb_sky(faces, wh, sky->stamp.c_str());
}

/* Live sky (sky mode 5): sun, moon, clouds and weather for filament_sky.inl.
   fil_sky_submit has just worked out g_skyLiveNow through sky_cpu. */
static void fil_sky_live() {
    if (!p_fb_sky_live) return;
    if (g.skyMode != 5) { p_fb_sky_live(nullptr, 0); return; }
    const SkyLive& L = g_skyLiveNow;
    const int* c = g_env.cloud;
    float a = g_env.windDir * 0.017453293f;
    float speed = c[3] / 100.f * (1.5f + 16.f * std::min(1.5f, env_wind_now()));
    /* the flash lights the clouds most toward the bolt */
    V3 bd = v3(g_env.bolt[0] - C.eye.x, std::max(g_env.cloud[2] * 0.5f, 300.f), g_env.bolt[2] - C.eye.z);
    bd = norm(bd);
    float p[27] = {
        L.sun[0], L.sun[1], L.sun[2], 1.f,
        L.moon[0], L.moon[1], L.moon[2], L.moonPhase,
        (float)c[7], L.cover, L.density, (float)c[2], L.overcast, L.dark,
        c[4] / 255.f, c[5] / 255.f, c[6] / 255.f, L.starRot,
        std::cos(a) * speed, -std::sin(a) * speed,
        c[9] / 100.f, c[8] / 100.f, env_flash(), bd.x, bd.y, bd.z, L.haze
    };
    p_fb_sky_live(p, 27);
}

/* Post-processing settings, in the order of filament_bridge.h's FB_POST_*.
   Grading off sends the plain look (default tone mapper, no grade or vignette). */
static void fil_post() {
    if (!p_fb_post) return;
    const int grade = g_ppGrade != 0;
    constexpr int kLookAt = 14;   /* FB_POST_LOOK */
    float v[kLookAt + LOOK_COUNT] = {
        g_ppBloom ? 1.f : 0.f,
        g_ppBloomStr / 100.f,
        g_ppAo ? 1.f : 0.f,
        g_ppAoRadius / 100.f,
        g_ppAoStr / 100.f,
        grade ? (float)g_ppTone : 0.f,
        grade ? g_ppExposure / 10.f : 0.f,
        grade ? g_ppContrast / 100.f : 1.f,
        grade ? g_ppSaturation / 100.f : 1.f,
        grade ? g_ppVignette / 100.f : 0.f,
        (float)g_aaMode,
        g_reflSky ? 1.f : 0.f,
        g_reflSsr ? 1.f : 0.f,
        (float)g_reflSsrDist,
    };
    /* the scene's look, or that of the Look Zone this view is in */
    const float* look = look_now(g_split.n > 1 ? g_split.at : 0, C.eye.x / kUnit, C.eye.y / kUnit, C.eye.z / kUnit);
    std::copy(look, look + LOOK_COUNT, v + kLookAt);
    p_fb_post(v, (int)(sizeof(v) / sizeof(v[0])));
}

/* The first shown reflection probe in the scene, or none. */
static void fil_probe() {
    if (!p_fb_probe) return;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || e.kind != "reflection_probe" || !entity_shown(s)) continue;
        p_fb_probe(1, (e.x + e.w * 0.5f) * kUnit, -(e.y + e.h * 0.5f) * kUnit, -e.z * kUnit, g_probeSerial);
        return;
    }
    p_fb_probe(0, 0, 0, 0, 0);
}

/* Wind for the grass, and the things standing in it: the nearest moving
   objects (physics bodies that are not static, or objects with a script),
   up to eight. */
/* Volumetric fog: the scene's settings and every Fog Volume, once a frame.
   Rain and snow thicken it, and with the day cycle on, mornings are misty. */
static float g_filFogFloor = 0.f;
static int g_filFogFloorAge = 1000;

static float fog_lin(int c) { float v = c / 255.f; return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }

/* The fog floor: the top of the biggest ground-like object (the widest
   cube or cylinder), looked up again every half second or so. */
static float fil_fog_floor() {
    if (++g_filFogFloorAge < 30) return g_filFogFloor;
    g_filFogFloorAge = 0;
    float best = -1.f, top = 0.f;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || !entity_shown(s) || (e.kind != "cube" && e.kind != "cylinder")) continue;
        float area = (float)e.w * (float)depth_of(e);
        if (area > best) { best = area; top = -(float)e.y * kUnit; }
    }
    g_filFogFloor = best > 0.f ? top : 0.f;
    return g_filFogFloor;
}

static void fil_vfog() {
    if (!p_fb_vfog) return;
    const int* v = g_env.vfog;
    bool vols = false;
    for (const Entity& e : g.entities) if (e.active && e.kind == "fog_volume") { vols = true; break; }
    /* weather: rain and snow hang in the air and hide the distance */
    float hz = g_env.wx[8] / 50.f;
    float weather = (0.004f * env_rain_now() + 0.006f * env_snow_now()) * hz;
    if (!v[0] && !vols && weather <= 0.0005f) return;
    float on = v[0] ? 1.f : 0.f;
    float haze = on * std::pow(v[1] / 100.f, 2.f) * 0.08f;
    float ground = on * std::pow(v[2] / 100.f, 2.f) * 0.3f;
    float height = 0.5f + v[3] / 100.f * 20.f;
    /* a misty morning around sunrise when the day goes round */
    if (g_env.dayCycle) {
        float t = g_env.dayTime;
        float mist = std::exp(-std::pow((t - 0.27f) / 0.05f, 2.f));
        ground *= 1.f + 2.5f * mist;
        haze += on * 0.01f * mist;
    }
    float p[15] = {
        haze, fil_fog_floor() + (float)v[4], ground, height,
        fog_lin(v[5]), fog_lin(v[6]), fog_lin(v[7]),
        v[8] / 100.f, v[9] / 100.f, v[10] / 100.f, 1.f, weather,
        (float)v[11], (float)g_fogQuality, g_fogClear
    };
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || e.kind != "fog_volume" || !entity_shown(s) || !p_fb_fog_volume) continue;
        float xf[16];
        if (!gi_frame(e, xf)) continue;
        float d = std::pow(e.fogDensity / 100.f, 2.f) * 0.6f;
        p_fb_fog_volume(xf, fog_lin(e.r), fog_lin(e.g), fog_lin(e.b), d, 0.01f + e.fogEdge / 100.f * 0.49f);
    }
    p_fb_vfog(p, 15);
}

static void fil_all_plants() {
    for (int s = 0; s < (int)g.entities.size(); ++s)
        if (g.entities[s].active && is_plants(g.entities[s]) && entity_shown(s)) fil_plants(g.entities[s]);
}

static void fil_wind() {
    if (p_fb_wind) {
        float a = g_env.windDir * 0.017453293f;
        p_fb_wind(std::min(1.4f, env_wind_now()), std::cos(a), -std::sin(a));
    }
    if (p_fb_season) p_fb_season(g_env.season / 100.f, g_env.snowCover);
    if (!p_fb_benders) return;
    struct B { float d; float v[4]; };
    std::vector<B> list;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || e.scatterOn || !entity_shown(s)) continue;
        if (e.kind != "cube" && e.kind != "sphere" && e.kind != "cylinder" && e.kind != "capsule" && e.kind != "model") continue;
        bool moving = (e.hasBody && e.bodyType != 0) || !e.script.empty();
        if (!moving) continue;
        float w = (float)e.w, h = (float)e.h, d = (float)depth_of(e);
        float rad = 0.5f * std::max(w, d) * kUnit;
        if (e.kind == "sphere") rad = 0.5f * std::min(w, h) * kUnit;
        B b;
        b.v[0] = (e.x + w * 0.5f) * kUnit;
        b.v[1] = -(e.y + h) * kUnit;
        b.v[2] = -(e.z + d * 0.5f) * kUnit;
        b.v[3] = rad * 1.2f + 0.15f;
        V3 gap = v3(b.v[0], b.v[1], b.v[2]) - C.eye;
        b.d = dot(gap, gap);
        list.push_back(b);
    }
    std::sort(list.begin(), list.end(), [](const B& x, const B& y) { return x.d < y.d; });
    float out[32];
    int n = 0;
    for (const B& b : list) {
        if (n >= 8) break;
        for (int k = 0; k < 4; ++k) out[n * 4 + k] = b.v[k];
        ++n;
    }
    p_fb_benders(out, n);
}

#include "trail3d.inl"
#include "fx_draw.inl"

/* ---- weather: where rain and snow cannot reach, and what to draw ----
   The shelter map: looking down on a square around the camera, the top of
   whatever is highest in each cell (roofs, objects, terrain), in render
   meters. Rain stops on it; surfaces under it stay dry and free of snow. */
constexpr int kOccN = 128;
constexpr float kOccSize = 64.f;   /* meters across */
struct RainOcc {
    float cx = 0.f, cz = 0.f;      /* middle, render x and z */
    float base = 0.f, range = 1.f;
    std::vector<float> h;          /* -1e9 where nothing is */
    std::vector<float> bot;        /* the underside of what h is the top of */
    std::vector<unsigned char> tex;
    unsigned rev = 0;
    double built = -1.0;
    bool any = false;
};
static RainOcc g_rocc;

static bool rocc_kind(const Entity& e) {
    if (e.isCamera || e.glassBroken) return false;
    return e.kind == "cube" || e.kind == "sphere" || e.kind == "cylinder" || e.kind == "capsule"
        || e.kind == "model" || e.kind == "terrain";
}

/* A model seen from above: for each cell the top of it and how far down it goes
   from there without a gap, so the grass between the trees of a grove is out in
   the open and a house keeps the inside dry. In the model's own space. */
struct OccGrid {
    size_t tris = 0;
    int nx = 0, nz = 0;
    float x0 = 0.f, z0 = 0.f, y0 = 0.f, cell = 1.f, range = 1.f;
    std::vector<unsigned short> top, bot;      /* 0 = nothing there */
};
static const OccGrid& occ_grid(const std::string& name, const Model& m, float meters) {
    static std::unordered_map<std::string, OccGrid> all;
    OccGrid& o = all[name];
    if (o.tris == m.tri.size() && o.nx) return o;
    o = OccGrid{};
    o.tris = m.tri.size();
    V3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    for (const V3& p : m.pos) {
        lo = v3(std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z));
        hi = v3(std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z));
    }
    /* as fine as the map itself, or 192 cells across */
    o.cell = std::max({ kOccSize / kOccN / meters, (hi.x - lo.x) / 190.f, (hi.z - lo.z) / 190.f, 1e-6f });
    o.x0 = lo.x; o.z0 = lo.z; o.y0 = lo.y; o.range = std::max(hi.y - lo.y, 1e-6f);
    o.nx = std::max(1, (int)((hi.x - lo.x) / o.cell) + 1);
    o.nz = std::max(1, (int)((hi.z - lo.z) / o.cell) + 1);
    o.top.assign((size_t)o.nx * o.nz, 0);
    o.bot.assign((size_t)o.nx * o.nz, 65535);
    auto q = [&](float y) { return std::clamp((int)((y - o.y0) / o.range * 65534.f) + 1, 1, 65535); };
    const int gap = std::max(1, (int)(1.5f / meters / o.range * 65534.f));
    for (int pass = 0; pass < 2; ++pass)
        for (size_t t = 0; t + 2 < m.tri.size(); t += 3) {
            const V3 v[3] = { m.pos[m.tri[t]], m.pos[m.tri[t + 1]], m.pos[m.tri[t + 2]] };
            const float yl = std::min({ v[0].y, v[1].y, v[2].y }), yh = std::max({ v[0].y, v[1].y, v[2].y });
            auto put = [&](int i, int j, float y, bool steep) {
                if (i < 0 || j < 0 || i >= o.nx || j >= o.nz) return;
                const size_t k = (size_t)j * o.nx + i;
                if (pass == 0) o.top[k] = (unsigned short)std::max((int)o.top[k], q(steep ? yh : y));
                else if (q(steep ? yh : y) + gap >= o.top[k]) o.bot[k] = (unsigned short)std::min((int)o.bot[k], q(steep ? yl : y));
            };
            float fx[3], fz[3];
            for (int c = 0; c < 3; ++c) { fx[c] = (v[c].x - o.x0) / o.cell; fz[c] = (v[c].z - o.z0) / o.cell; }
            const float area = (fx[1] - fx[0]) * (fz[2] - fz[0]) - (fx[2] - fx[0]) * (fz[1] - fz[0]);
            const V3 n = cross(v[1] - v[0], v[2] - v[0]);
            const bool steep = std::fabs(n.y) < 0.2f * std::sqrt(dot(n, n));
            /* along its edges, so thin parts and walls are not missed */
            for (int c = 0; c < 3; ++c) {
                const int d = (c + 1) % 3;
                const int steps = std::min(400, 1 + (int)std::max(std::fabs(fx[d] - fx[c]), std::fabs(fz[d] - fz[c])));
                for (int k = 0; k <= steps; ++k) {
                    const float f = (float)k / steps;
                    put((int)(fx[c] + (fx[d] - fx[c]) * f), (int)(fz[c] + (fz[d] - fz[c]) * f), v[c].y + (v[d].y - v[c].y) * f, steep);
                }
            }
            if (steep || std::fabs(area) < 1e-6f) continue;
            const int i0 = std::max(0, (int)std::min({ fx[0], fx[1], fx[2] })), i1 = std::min(o.nx - 1, (int)std::max({ fx[0], fx[1], fx[2] }));
            const int j0 = std::max(0, (int)std::min({ fz[0], fz[1], fz[2] })), j1 = std::min(o.nz - 1, (int)std::max({ fz[0], fz[1], fz[2] }));
            for (int j = j0; j <= j1; ++j)
                for (int i = i0; i <= i1; ++i) {
                    const float px = i + 0.5f - fx[0], pz = j + 0.5f - fz[0];
                    const float b1 = (px * (fz[2] - fz[0]) - pz * (fx[2] - fx[0])) / area;
                    const float b2 = (pz * (fx[1] - fx[0]) - px * (fz[1] - fz[0])) / area;
                    if (b1 < 0.f || b2 < 0.f || b1 + b2 > 1.f) continue;
                    put(i, j, v[0].y + (v[1].y - v[0].y) * b1 + (v[2].y - v[0].y) * b2, false);
                }
        }
    return o;
}

static void rain_occ_build() {
    double now = env_clock();
    float ex = C.eye.x, ez = C.eye.z;
    bool moved = std::fabs(ex - g_rocc.cx) > 4.f || std::fabs(ez - g_rocc.cz) > 4.f;
    if (!moved && g_rocc.built >= 0.0 && now - g_rocc.built < 0.25) return;
    g_rocc.built = now;
    g_rocc.cx = std::round(ex * 2.f) * 0.5f;
    g_rocc.cz = std::round(ez * 2.f) * 0.5f;
    const float cell = kOccSize / kOccN;
    const float x0 = g_rocc.cx - kOccSize * 0.5f, z0 = g_rocc.cz - kOccSize * 0.5f;
    g_rocc.h.assign((size_t)kOccN * kOccN, -1e9f);
    g_rocc.bot.assign((size_t)kOccN * kOccN, -1e9f);
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || !rocc_kind(e) || !entity_shown(s)) continue;
        if (e.kind == "terrain") {
            for (int j = 0; j < kOccN; ++j)
                for (int i = 0; i < kOccN; ++i) {
                    float wx = x0 + (i + 0.5f) * cell, wz = z0 + (j + 0.5f) * cell;
                    float sy;
                    if (!terr_surface_y(e, wx / kUnit, -wz / kUnit, sy)) continue;
                    size_t k = (size_t)j * kOccN + i;
                    if (-sy * kUnit > g_rocc.h[k]) { g_rocc.h[k] = -sy * kUnit; g_rocc.bot[k] = -1e9f; }
                }
            continue;
        }
        float shape[16];
        int kind = 1;
        const Model* model = nullptr;
        if (!fil_shape(e, shape, &kind, &model)) continue;
        /* the box's corners in the world */
        float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
        for (int k = 0; k < 8; ++k) {
            float a = (k & 1) ? 0.5f : -0.5f, b = (k & 2) ? 0.5f : -0.5f, c = (k & 4) ? 0.5f : -0.5f;
            for (int d = 0; d < 3; ++d) {
                float v = shape[d] * a + shape[4 + d] * b + shape[8 + d] * c + shape[12 + d];
                lo[d] = std::min(lo[d], v); hi[d] = std::max(hi[d], v);
            }
        }
        int i0 = (int)std::floor((lo[0] - x0) / cell), i1 = (int)std::floor((hi[0] - x0) / cell);
        int j0 = (int)std::floor((lo[2] - z0) / cell), j1 = (int)std::floor((hi[2] - z0) / cell);
        if (i1 < 0 || j1 < 0 || i0 >= kOccN || j0 >= kOccN) continue;
        i0 = std::max(i0, 0); j0 = std::max(j0, 0);
        i1 = std::min(i1, kOccN - 1); j1 = std::min(j1, kOccN - 1);
        const float size = std::sqrt(shape[4] * shape[4] + shape[5] * shape[5] + shape[6] * shape[6]);
        if (model && !model->tri.empty() && !model->rig && size > 0.f && shape[5] > 0.98f * size) {   /* upright: by its real shape */
            const OccGrid& o = occ_grid(e.model, *model, size);
            for (int j = j0; j <= j1; ++j)
                for (int i = i0; i <= i1; ++i) {
                    const float dx = x0 + (i + 0.5f) * cell - shape[12], dz = z0 + (j + 0.5f) * cell - shape[14];
                    const int gi = (int)std::floor(((dx * shape[0] + dz * shape[2]) / (size * size) - o.x0) / o.cell);
                    const int gj = (int)std::floor(((dx * shape[8] + dz * shape[10]) / (size * size) - o.z0) / o.cell);
                    if (gi < 0 || gj < 0 || gi >= o.nx || gj >= o.nz) continue;
                    const size_t g1 = (size_t)gj * o.nx + gi;
                    if (!o.top[g1]) continue;
                    const float top = shape[13] + shape[5] * (o.y0 + (o.top[g1] - 1) / 65534.f * o.range);
                    const size_t k = (size_t)j * kOccN + i;
                    if (top > g_rocc.h[k]) {
                        g_rocc.h[k] = top;
                        g_rocc.bot[k] = shape[13] + shape[5] * (o.y0 + (std::min(o.bot[g1], o.top[g1]) - 1) / 65534.f * o.range);
                    }
                }
            continue;
        }
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i) {
                size_t k = (size_t)j * kOccN + i;
                if (hi[1] > g_rocc.h[k]) { g_rocc.h[k] = hi[1]; g_rocc.bot[k] = lo[1]; }
            }
    }
    float mn = 1e30f, mx = -1e30f;
    for (float v : g_rocc.h) if (v > -1e8f) { mn = std::min(mn, v); mx = std::max(mx, v); }
    g_rocc.any = mx > -1e29f;
    g_rocc.base = g_rocc.any ? mn - 1.f : 0.f;
    g_rocc.range = g_rocc.any ? std::max(2.f, mx - g_rocc.base + 1.f) : 1.f;
    /* two bytes of height (0 = nothing there), one of the underside */
    g_rocc.tex.assign((size_t)kOccN * kOccN * 3, 0);
    for (size_t k = 0; k < g_rocc.h.size(); ++k) {
        float v = g_rocc.h[k];
        if (v < -1e8f) continue;
        int q = std::clamp((int)std::lround((v - g_rocc.base) / g_rocc.range * 65535.f), 1, 65535);
        g_rocc.tex[k * 3] = (unsigned char)(q >> 8);
        g_rocc.tex[k * 3 + 1] = (unsigned char)(q & 255);
        /* its underside, coarser: a roof stands clear of the ground, a box
           sits on it (and the ground beside the box stays out in the rain) */
        float b = g_rocc.bot[k];
        g_rocc.tex[k * 3 + 2] = b < -1e8f ? 0 : (unsigned char)std::clamp((int)std::lround((b - g_rocc.base) / g_rocc.range * 255.f), 0, 255);
    }
    ++g_rocc.rev;
}

/* The top of whatever is under scene x, z (scene y, so smaller is higher),
   or 1e30 when nothing is or it is off the map. */
static float rain_occ_top_scene(float sx, float sz) {
    if (!g_rocc.any || g_rocc.h.empty()) return 1e30f;
    const float cell = kOccSize / kOccN;
    float wx = sx * kUnit, wz = -sz * kUnit;
    int i = (int)std::floor((wx - (g_rocc.cx - kOccSize * 0.5f)) / cell);
    int j = (int)std::floor((wz - (g_rocc.cz - kOccSize * 0.5f)) / cell);
    if (i < 0 || j < 0 || i >= kOccN || j >= kOccN) return 1e30f;
    float v = g_rocc.h[(size_t)j * kOccN + i];
    return v < -1e8f ? 1e30f : -v / kUnit;
}

/* The lightning bolt: a jagged glowing stroke from the clouds down, with a
   branch or two, for the moment of the flash. */
static void fil_bolt() {
    if (!p_fb_trail || g_env.boltAge > 0.35f) return;
    float fl = env_flash();
    if (fl < 0.05f) return;
    unsigned r = g_env.boltSeed * 2654435761u + 7u;
    auto rnd = [&]() { r = r * 1664525u + 1013904223u; return (r >> 8) * (1.f / 16777216.f); };
    float top = std::max(g_env.cloud[2] * 0.6f, 350.f);
    V3 a = v3(g_env.bolt[0], g_env.bolt[1] + top, g_env.bolt[2]);
    V3 b = v3(g_env.bolt[0], g_env.bolt[1] - 2.f, g_env.bolt[2]);
    std::vector<float> pos, nrm, col;
    /* the path: halve each step and push the middle aside, again and again,
       so it is jagged at every size like the real thing */
    auto path = [&](V3 p0, V3 p1, int depth, float rough) {
        std::vector<V3> pts = { p0, p1 };
        for (int d = 0; d < depth; ++d) {
            std::vector<V3> nx;
            for (size_t k = 0; k + 1 < pts.size(); ++k) {
                V3 m = (pts[k] + pts[k + 1]) * 0.5f;
                float len = std::sqrt(dot(pts[k + 1] - pts[k], pts[k + 1] - pts[k]));
                float j = len * rough;
                m = m + v3((rnd() - 0.5f) * j, (rnd() - 0.5f) * j * 0.3f, (rnd() - 0.5f) * j);
                nx.push_back(pts[k]);
                nx.push_back(m);
            }
            nx.push_back(pts.back());
            pts.swap(nx);
        }
        return pts;
    };
    auto stroke = [&](const std::vector<V3>& pts, float width, float alpha) {
        for (size_t k = 1; k < pts.size(); ++k) {
            V3 prev = pts[k - 1], p = pts[k];
            V3 mid = (prev + p) * 0.5f;
            V3 side = cross(p - prev, mid - C.eye);
            if (dot(side, side) < 1e-8f) side = C.right;
            side = norm(side) * (width * 0.5f);
            V3 q[4] = { prev - side, prev + side, p + side, p - side };
            int idx[6] = { 0, 1, 2, 0, 2, 3 };
            V3 n = norm(C.eye - mid);
            for (int m = 0; m < 6; ++m) {
                pos.push_back(q[idx[m]].x); pos.push_back(q[idx[m]].y); pos.push_back(q[idx[m]].z);
                nrm.push_back(n.x); nrm.push_back(n.y); nrm.push_back(n.z);
                col.push_back(0.85f); col.push_back(0.9f); col.push_back(1.f); col.push_back(alpha * fl);
            }
        }
    };
    float dist = std::sqrt(dot(a - C.eye, a - C.eye));
    float w = std::max(0.6f, dist * 0.0018f);
    std::vector<V3> main = path(a, b, 6, 0.8f);
    stroke(main, w * 3.5f, 0.05f);   /* the glow round it */
    stroke(main, w, 1.f);
    int branches = 2 + (int)(rnd() * 3.f);
    for (int k = 0; k < branches; ++k) {
        size_t at = (size_t)((0.1f + 0.55f * rnd()) * (main.size() - 1));
        V3 from = main[at];
        V3 to = from + v3((rnd() - 0.5f) * top * 0.5f, -top * (0.1f + 0.2f * rnd()), (rnd() - 0.5f) * top * 0.5f);
        std::vector<V3> br = path(from, to, 4, 0.8f);
        stroke(br, w * 0.5f, 0.6f);
    }
    if (pos.size() >= 9) p_fb_trail(pos.data(), nrm.data(), col.data(), (int)pos.size() / 3, 0, 12.f, 1.f);
}

/* What the materials need this frame: how wet and snowy, the puddles and
   rain, the wind, the shelter map and the flash. */
static void fil_weather() {
    if (C.fwd.x * C.fwd.x + C.fwd.z * C.fwd.z > 1e-6f) { g_env.camFx = C.fwd.x; g_env.camFz = C.fwd.z; }
    rain_occ_build();
    if (p_fb_weather) {
        float wa = g_env.windDir * 0.017453293f;
        float wv = env_wind_now();
        float p[16] = {
            g_env.wetness, g_env.snowCover, env_rain_now(), (float)env_clock(),
            g_env.puddle * g_env.wx[0] / 50.f, g_rocc.cx, g_rocc.cz, 1.f / kOccSize,
            g_rocc.base, g_rocc.range, (g_env.wx[7] && g_rocc.any) ? 1.f : 0.f, env_flash(),
            std::cos(wa) * wv, -std::sin(wa) * wv, env_snow_now(), g_env.gust
        };
        p_fb_weather(p, 16, g_rocc.tex.empty() ? nullptr : g_rocc.tex.data(), kOccN, g_rocc.rev);
    }
    fil_bolt();
}

static int fil_frame(int w, int h, double fov, int br, int bg, int bb) {
    if (!p_fb_begin) return 0;
    g_filSel.clear();
    fil_soft_clear();
    float aspect = h > 0 ? (float)w / (float)h : 1.f;
    float dist = (g_fog && g_fogDist > 0) ? g_fogDist * kUnit : 0.f;
    p_fb_begin(C.eye.x, C.eye.y, C.eye.z, C.target.x, C.target.y, C.target.z,
               C.up.x, C.up.y, C.up.z, (float)fov, aspect, w, h, br, bg, bb,
               g_aa, g_stage ? 1 : g_shadows, g_stage ? 0 : g_fog, g_fogR, g_fogG, g_fogB, dist);
    if (g_stage) {
        if (p_fb_post) {
            const float v[] = { 0, 0, 1, 0.3f, 1, 0, 0, 1, 1, 0, (float)std::max(1, g_aaMode), 1, 0, 0 };
            p_fb_post(v, (int)(sizeof(v) / sizeof(v[0])));
        }
        fil_shadows();
        if (p_fb_probe) p_fb_probe(0, 0, 0, 0, 0);
        if (p_fb_sky) p_fb_sky(nullptr, nullptr, nullptr);
        fil_lights();
        if (p_fb_sky_live) p_fb_sky_live(nullptr, 0);
        const float dry[16] = {};
        if (p_fb_weather) p_fb_weather(dry, 16, nullptr, kOccN, 0);
        return 1;
    }
    env_weather_view();
    glass_note_eye(C.eye.x / kUnit, -C.eye.y / kUnit, -C.eye.z / kUnit);
    fil_post();
    fil_shadows();
    fil_probe();
    fil_gi();
    fil_wind();
    fil_vfog();
    fil_sky_submit();
    fil_lights();
    fil_sky_live();
    fil_trails();
    fil_fx();
    fil_weather();
    fil_all_plants();
    return 1;
}
