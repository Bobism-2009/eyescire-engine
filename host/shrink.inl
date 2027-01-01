/* Lighter copies of pictures and models that are more detailed than a game
   needs. The editor looks at a file (engine_shrink_probe), makes the copy on
   another thread (engine_shrink_make), shows both and keeps the copy or not
   (examples/shrink.nxa). The copy waits in a folder of its own in the temp
   folder until the editor imports it; the file it came from is never touched.

   A picture stays the kind of file it was. An .obj stays an .obj, with its
   pictures beside it as before. Every other model becomes one .glb holding
   what the engine shows of it: shape, pictures, bones and animations. */

#ifndef __EMSCRIPTEN__

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#include "../third_party/stb/stb_image_write.h"
#define MESHOPTIMIZER_API static
#include "../third_party/meshopt/simplifier.cpp"
#undef TRACESTATS
#undef TRACE
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace shrink {

using r3d::V3;
using r3d::MapImg;
using r3d::Model;

struct Pixels {
    int w = 0, h = 0, n = 0;              /* n: 1 gray, 2 gray and alpha, 3 color, 4 color and alpha */
    std::vector<unsigned char> px;        /* top row first */
};

struct Facts { int kind = 0, w = 0, h = 0, tris = 0, side = 0; long long bytes = 0; };   /* kind: 1 picture, 2 model */

struct Job {
    int state = 0;                        /* see engine_shrink_state */
    std::string src, made, dir, error;
    std::string shown;                    /* the model to load for src: src, or a copy with its pictures */
    Facts was, now;
    std::future<Facts> look;
    std::future<bool> work;
    std::vector<Pixels> mips;             /* the picture as it was, then halves of it */
    std::vector<Pixels> small;            /* the copy, the same way */
    int view = 0;
};
static Job g_job;

static std::string lower_ext(const std::string& path) { return r3d::model_lower(fs::path(path).extension().string()); }

static int kind_of(const std::string& path) {
    const std::string e = lower_ext(path);
    if (e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".bmp" || e == ".tga") return 1;
    if (e == ".obj" || e == ".fbx" || e == ".glb" || e == ".gltf") return 2;
    return 0;
}

static bool write_file(const std::string& path, const std::vector<unsigned char>& b) {
    std::ofstream f(fs::path(path), std::ios::binary);
    f.write((const char*)b.data(), (std::streamsize)b.size());
    f.close();
    return !f.fail();
}

/* ---- pictures ---- */

/* Every new pixel is the average of the area it covers. See-through pixels
   have no say in the color, or edges of sprites would turn dark. */
static Pixels scaled(const Pixels& a, int w, int h) {
    if (w == a.w && h == a.h) return a;
    Pixels o;
    o.w = w; o.h = h; o.n = a.n;
    o.px.resize((size_t)w * h * a.n);
    const int colors = a.n == 2 ? 1 : a.n == 4 ? 3 : a.n;
    const bool alpha = a.n == 2 || a.n == 4;
    const double sx = (double)a.w / w, sy = (double)a.h / h;
    struct Span { int from, to; float first, last; };
    auto span = [](int i, double s, int size) {
        const double lo = i * s, hi = (i + 1) * s;
        Span p;
        p.from = std::min((int)lo, size - 1);
        p.to = std::max(p.from + 1, std::min((int)std::ceil(hi - 1e-9), size));
        p.first = (float)(std::min<double>(p.from + 1, hi) - lo);
        p.last = (float)(hi - (p.to - 1));
        return p;
    };
    std::vector<Span> cols((size_t)w);
    for (int x = 0; x < w; ++x) cols[(size_t)x] = span(x, sx, a.w);
    std::vector<std::future<void>> parts;
    const int team = std::clamp((int)job::cores() - 1, 1, 6);
    for (int t = 0; t < team; ++t)
        parts.push_back(job::async(std::launch::async, [&, t] {
            std::vector<float> row((size_t)w * 5);
            for (int y = h * t / team; y < h * (t + 1) / team; ++y) {
                std::fill(row.begin(), row.end(), 0.f);
                const Span v = span(y, sy, a.h);
                for (int j = v.from; j < v.to; ++j) {
                    const float wy = v.to - v.from == 1 ? 1.f : j == v.from ? v.first : j == v.to - 1 ? v.last : 1.f;
                    const unsigned char* line = &a.px[(size_t)j * a.w * a.n];
                    for (int x = 0; x < w; ++x) {
                        const Span& u = cols[(size_t)x];
                        float* sum = &row[(size_t)x * 5];
                        for (int i = u.from; i < u.to; ++i) {
                            const float k = wy * (u.to - u.from == 1 ? 1.f : i == u.from ? u.first : i == u.to - 1 ? u.last : 1.f);
                            const unsigned char* p = line + (size_t)i * a.n;
                            const float ka = alpha ? k * p[colors] : k;
                            for (int c = 0; c < colors; ++c) sum[c] += p[c] * ka;
                            sum[3] += ka;
                            sum[4] += k;
                        }
                    }
                }
                unsigned char* out = &o.px[(size_t)y * w * a.n];
                for (int x = 0; x < w; ++x, out += a.n) {
                    const float* sum = &row[(size_t)x * 5];
                    for (int c = 0; c < colors; ++c) out[c] = sum[3] > 0 ? (unsigned char)std::min(255.f, sum[c] / sum[3] + 0.5f) : 0;
                    if (alpha) out[colors] = (unsigned char)std::min(255.f, sum[3] / sum[4] + 0.5f);
                }
            }
        }));
    for (auto& p : parts) p.get();
    return o;
}

static Pixels fitted(const Pixels& a, int most) {
    const int side = std::max(a.w, a.h);
    if (side <= most) return a;
    return scaled(a, std::max(1, (int)((long long)a.w * most / side)), std::max(1, (int)((long long)a.h * most / side)));
}

static std::vector<Pixels> halves(const Pixels& a) {
    std::vector<Pixels> out{ a };
    while (std::max(out.back().w, out.back().h) > 256)
        out.push_back(scaled(out.back(), std::max(1, out.back().w / 2), std::max(1, out.back().h / 2)));
    return out;
}

static bool encode(const Pixels& p, const std::string& ext, std::vector<unsigned char>& out) {
    out.clear();
    auto put = [](void* to, void* data, int size) {
        auto& v = *(std::vector<unsigned char>*)to;
        v.insert(v.end(), (unsigned char*)data, (unsigned char*)data + size);
    };
    if (ext == ".jpg" || ext == ".jpeg") return stbi_write_jpg_to_func(put, &out, p.w, p.h, p.n, p.px.data(), 93) != 0;
    if (ext == ".bmp") return stbi_write_bmp_to_func(put, &out, p.w, p.h, p.n, p.px.data()) != 0;
    if (ext == ".tga") return stbi_write_tga_to_func(put, &out, p.w, p.h, p.n, p.px.data()) != 0;
    return stbi_write_png_to_func(put, &out, p.w, p.h, p.n, p.px.data(), p.w * p.n) != 0;
}

static bool make_picture(Job& j, int most) {
    auto bytes = content_read_bytes(j.src);
    Pixels p;
    unsigned char* px = bytes.empty() || bytes.size() > 0x7fffffff ? nullptr
                      : stbi_load_from_memory(bytes.data(), (int)bytes.size(), &p.w, &p.h, &p.n, 0);
    if (!px) { j.error = "The picture could not be read."; return false; }
    p.px.assign(px, px + (size_t)p.w * p.h * p.n);
    stbi_image_free(px);
    const Pixels q = fitted(p, most);
    std::vector<unsigned char> file;
    if (!encode(q, lower_ext(j.src), file) || !write_file(j.made, file)) { j.error = "The lighter copy could not be written."; return false; }
    j.now = j.was;
    j.now.w = q.w; j.now.h = q.h;
    j.now.side = std::max(q.w, q.h);
    j.now.bytes = (long long)file.size();
    j.mips = halves(p);
    j.small = halves(q);
    return true;
}

/* ---- models ---- */

/* The shape with about `want` triangles: the corners that stay, as numbers
   of corners of m. nrm gets a normal for each, bind one for the rest pose. */
static void fewer(const Model& m, size_t want, std::vector<int>& keep, std::vector<V3>& nrm, std::vector<V3>& bind) {
    const size_t n = m.tri.size();
    const bool rigged = m.rig && m.rig->bindCn.size() == n;
    /* points that differ only in their normal count as one, or a model with
       hard edges everywhere could not lose a triangle */
    struct Key { int at; float u, v; bool operator==(const Key& o) const { return at == o.at && u == o.u && v == o.v; } };
    struct Hash { size_t operator()(const Key& k) const {
        uint32_t a, b;
        std::memcpy(&a, &k.u, 4); std::memcpy(&b, &k.v, 4);
        uint64_t x = ((uint64_t)(uint32_t)k.at * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)a * 0xC2B2AE3D27D4EB4Full) ^ ((uint64_t)b << 17);
        return (size_t)(x ^ (x >> 31));
    } };
    /* the same place under two numbers is one place (an .obj may repeat itself) */
    std::unordered_map<Key, int, Hash> ids;
    ids.reserve(n / 3);
    std::vector<unsigned> idx(n);
    std::vector<int> corner;                       /* a corner of m with that point */
    for (size_t i = 0; i < n; ++i) {
        Key k{ m.tri[i], i * 2 + 1 < m.cuv.size() ? m.cuv[i * 2] + 0.f : 0.f, i * 2 + 1 < m.cuv.size() ? m.cuv[i * 2 + 1] + 0.f : 0.f };
        auto it = ids.emplace(k, (int)corner.size());
        if (it.second) corner.push_back((int)i);
        idx[i] = (unsigned)it.first->second;
    }
    const size_t count = corner.size();
    std::vector<V3> face(n / 3);
    for (size_t t = 0; t < n / 3; ++t) {
        const V3 a = m.pos[(size_t)m.tri[t * 3]];
        face[t] = r3d::norm(r3d::cross(m.pos[(size_t)m.tri[t * 3 + 1]] - a, m.pos[(size_t)m.tri[t * 3 + 2]] - a));
    }
    auto normal_of = [&](size_t c) { return c < m.cn.size() && dot(m.cn[c], m.cn[c]) > 1e-8f ? r3d::norm(m.cn[c]) : face[c / 3]; };
    /* corners of each point */
    std::vector<unsigned> first(count + 1, 0), list(n);
    for (unsigned i : idx) ++first[i + 1];
    for (size_t i = 0; i < count; ++i) first[i + 1] += first[i];
    {
        std::vector<unsigned> at(first.begin(), first.end() - 1);
        for (size_t i = 0; i < n; ++i) list[at[idx[i]]++] = (unsigned)i;
    }
    std::vector<float> pos(count * 3), att(count * 5);
    for (size_t i = 0; i < count; ++i) {
        const size_t c = (size_t)corner[i];
        const V3 p = m.pos[(size_t)m.tri[c]];
        pos[i * 3] = p.x; pos[i * 3 + 1] = p.y; pos[i * 3 + 2] = p.z;
        V3 q = r3d::v3(0, 0, 0);
        for (unsigned k = first[i]; k < first[i + 1]; ++k) q = q + normal_of(list[k]);
        q = r3d::norm(q);
        att[i * 5] = q.x; att[i * 5 + 1] = q.y; att[i * 5 + 2] = q.z;
        att[i * 5 + 3] = c * 2 + 1 < m.cuv.size() ? m.cuv[c * 2] : 0.f;
        att[i * 5 + 4] = c * 2 + 1 < m.cuv.size() ? m.cuv[c * 2 + 1] : 0.f;
    }
    const float weight[5] = { 0.25f, 0.25f, 0.25f, 1.f, 1.f };
    std::vector<unsigned> out(n);
    size_t got = n;
    const size_t goal = std::max<size_t>(want, 4) * 3;
    if (goal < n) {
        /* Seams of the pictures stay whole at first. Only when that leaves far
           too much may they give, and only then may small loose parts go. */
        const unsigned how[3] = { 0, meshopt_SimplifyPermissive, meshopt_SimplifyPermissive | meshopt_SimplifyPrune };
        std::vector<unsigned> from = idx;
        for (const unsigned way : how) {
            got = meshopt_simplifyWithAttributes(out.data(), from.data(), from.size(), pos.data(), count, 12, att.data(), 20, weight, 5, nullptr,
                                                 goal, 1.f, way, nullptr);
            if (got <= goal + goal / 5) break;
            from.assign(out.begin(), out.begin() + (long)got);
        }
    } else out = idx;
    out.resize(got);

    keep.clear(); nrm.clear(); bind.clear();
    /* a model without normals shows every side flat. One with this many sides
       only looked smooth because they were tiny: its copy is given normals */
    const bool bare = n / 3 < 20000 && (m.cn.empty() || std::all_of(m.cn.begin(), m.cn.end(), [](const V3& v) { return dot(v, v) < 1e-8f; }));
    for (size_t t = 0; t + 2 < got; t += 3) {
        V3 p[3];
        for (int c = 0; c < 3; ++c) p[c] = m.pos[(size_t)m.tri[(size_t)corner[out[t + c]]]];
        const V3 f = r3d::norm(r3d::cross(p[1] - p[0], p[2] - p[0]));
        for (int c = 0; c < 3; ++c) {
            const unsigned v = out[t + c];
            /* smooth over the sides that face about the same way, so edges stay edges */
            V3 a = r3d::v3(0, 0, 0), b = a;
            unsigned best = list[first[v]];
            float most = -2;
            bool any = false;
            for (unsigned k = first[v]; k < first[v + 1]; ++k) {
                const unsigned at = list[k];
                const float d = dot(face[at / 3], f);
                if (d > most) { most = d; best = at; }
                if (d < 0.6f) continue;
                any = true;
                a = a + normal_of(at);
                if (rigged) b = b + r3d::norm(m.rig->bindCn[at]);
            }
            if (!any || dot(a, a) < 1e-8f) { a = normal_of(best); if (rigged) b = m.rig->bindCn[best]; }
            keep.push_back(corner[v]);
            nrm.push_back(bare ? r3d::v3(0, 0, 0) : r3d::norm(a));
            if (rigged) bind.push_back(r3d::norm(b));
        }
    }
}

static std::string num(float v) {
    if (!std::isfinite(v)) v = 0;
    char b[32];
    std::snprintf(b, sizeof(b), "%.9g", (double)v);
    for (char* c = b; *c; ++c) if (*c == ',') *c = '.';
    return b;
}
static std::string quoted(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 32) { char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}

/* Writes the parts of a .glb: every list goes into the one buffer. */
struct Glb {
    std::vector<unsigned char> bin;
    std::string views, lists;
    int nViews = 0, nLists = 0;
    int view(const void* data, size_t size, int target = 0) {
        while (bin.size() % 4) bin.push_back(0);
        views += (nViews ? "," : "") + std::string("{\"buffer\":0,\"byteOffset\":") + std::to_string(bin.size()) + ",\"byteLength\":" + std::to_string(size)
               + (target ? ",\"target\":" + std::to_string(target) : std::string()) + "}";
        bin.insert(bin.end(), (const unsigned char*)data, (const unsigned char*)data + size);
        return nViews++;
    }
    int list(const void* data, size_t size, size_t count, int type, const char* shape, int target = 0, const std::string& more = "") {
        const int v = view(data, size, target);
        lists += (nLists ? "," : "") + std::string("{\"bufferView\":") + std::to_string(v) + ",\"componentType\":" + std::to_string(type)
               + ",\"count\":" + std::to_string(count) + ",\"type\":\"" + shape + "\"" + more + "}";
        return nLists++;
    }
    int floats(const std::vector<float>& f, int each, const char* shape, int target = 0, bool range = false) {
        std::string more;
        if (range && !f.empty()) {
            std::vector<float> lo(f.begin(), f.begin() + each), hi = lo;
            for (size_t i = 0; i < f.size(); ++i) { lo[i % each] = std::min(lo[i % each], f[i]); hi[i % each] = std::max(hi[i % each], f[i]); }
            std::string a, b;
            for (int i = 0; i < each; ++i) { a += (i ? "," : "") + num(lo[(size_t)i]); b += (i ? "," : "") + num(hi[(size_t)i]); }
            more = ",\"min\":[" + a + "],\"max\":[" + b + "]";
        }
        return list(f.data(), f.size() * 4, f.size() / each, 5126, shape, target, more);
    }
};

static Pixels pixels_of(const MapImg& m) {
    Pixels p;
    p.w = m.w; p.h = m.h; p.n = 3;
    p.px.resize((size_t)m.w * m.h * 3);
    for (int y = 0; y < m.h; ++y) std::memcpy(&p.px[(size_t)y * m.w * 3], &m.rgb[(size_t)(m.h - 1 - y) * m.w * 3], (size_t)m.w * 3);
    return p;
}

static bool write_glb(Job& j, const Model& m, const std::vector<int>& keep, const std::vector<V3>& nrm, const std::vector<V3>& bind, int most) {
    const r3d::Rig* rig = m.rig.get();
    if (rig && (rig->bind.size() < m.pos.size() || rig->joints.empty() || rig->joints.size() > 65535)) rig = nullptr;
    Glb g;
    /* ---- shape ---- */
    std::vector<float> pos, nor, uv, we;
    std::vector<uint16_t> jo;
    std::vector<uint32_t> idx;
    std::unordered_map<std::string, uint32_t> seen;
    bool inside = true;
    for (size_t i = 0; i < keep.size(); ++i) {
        const size_t c = (size_t)keep[i], at = (size_t)m.tri[c];
        const V3 p = rig ? rig->bind[at] : m.pos[at], n = rig && !bind.empty() ? bind[i] : nrm[i];
        const float u = c * 2 + 1 < m.cuv.size() ? m.cuv[c * 2] : 0.f, v = c * 2 + 1 < m.cuv.size() ? m.cuv[c * 2 + 1] : 0.f;
        if (u < -0.001f || u > 1.001f || v < -0.001f || v > 1.001f) inside = false;
        const float all[5] = { u, v, std::round(n.x * 2000.f), std::round(n.y * 2000.f), std::round(n.z * 2000.f) };
        std::string key((const char*)&at, sizeof(at));
        key.append((const char*)all, sizeof(all));
        auto it = seen.emplace(key, (uint32_t)(pos.size() / 3));
        idx.push_back(it.first->second);
        if (!it.second) continue;
        pos.insert(pos.end(), { p.x, p.y, p.z });
        nor.insert(nor.end(), { n.x, n.y, n.z });
        uv.insert(uv.end(), { u, 1.f - v });
        if (rig) for (int k = 0; k < 4; ++k) { jo.push_back(rig->jo[at][(size_t)k]); we.push_back(rig->we[at][(size_t)k]); }
    }
    const bool bare = std::all_of(nor.begin(), nor.end(), [](float f) { return f == 0.f; });
    std::string att = "\"POSITION\":" + std::to_string(g.floats(pos, 3, "VEC3", 34962, true));
    if (!bare) att += ",\"NORMAL\":" + std::to_string(g.floats(nor, 3, "VEC3", 34962));
    att += ",\"TEXCOORD_0\":" + std::to_string(g.floats(uv, 2, "VEC2", 34962));
    if (rig) {
        att += ",\"JOINTS_0\":" + std::to_string(g.list(jo.data(), jo.size() * 2, jo.size() / 4, 5123, "VEC4", 34962));
        att += ",\"WEIGHTS_0\":" + std::to_string(g.floats(we, 4, "VEC4", 34962));
    }
    const int tris = g.list(idx.data(), idx.size() * 4, idx.size(), 5125, "SCALAR", 34963);

    /* ---- pictures: a model whose picture repeats finds its own beside it, by name ---- */
    std::string images, textures, material;
    j.now.side = 0;
    if (inside) {
        struct Pic { Pixels p; std::vector<unsigned char> file; bool png = false; };
        Pic pic[3];
        std::vector<std::future<void>> parts;
        auto add = [&](int i, std::function<Pixels()> get) {
            parts.push_back(job::async(std::launch::async, [&pic, i, get, most] {
                pic[i].p = fitted(get(), most);
                pic[i].png = (long long)pic[i].p.w * pic[i].p.h <= 65536;      /* patches of plain color keep their edges */
                encode(pic[i].p, pic[i].png ? ".png" : ".jpg", pic[i].file);
            }));
        };
        if (m.base.w > 0) add(0, [&m] { return pixels_of(m.base); });
        if (m.nrm.w > 0) add(1, [&m] { return pixels_of(m.nrm); });
        if (m.rough.w > 0 || m.metal.w > 0) add(2, [&m] {
            const MapImg& big = m.rough.w >= m.metal.w ? m.rough : m.metal;
            Pixels a = pixels_of(big);
            Pixels r = m.rough.w > 0 ? scaled(pixels_of(m.rough), a.w, a.h) : Pixels{}, t = m.metal.w > 0 ? scaled(pixels_of(m.metal), a.w, a.h) : Pixels{};
            for (size_t i = 0; i < a.px.size(); i += 3) { a.px[i] = 255; a.px[i + 1] = r.w ? r.px[i] : 153; a.px[i + 2] = t.w ? t.px[i] : 0; }
            return a;
        });
        for (auto& p : parts) p.get();
        int id[3] = { -1, -1, -1 }, n = 0;
        for (int i = 0; i < 3; ++i) {
            if (pic[i].file.empty()) continue;
            const int v = g.view(pic[i].file.data(), pic[i].file.size());
            images += (n ? "," : "") + std::string("{\"bufferView\":") + std::to_string(v) + ",\"mimeType\":\"image/" + (pic[i].png ? "png" : "jpeg") + "\"}";
            textures += (n ? "," : "") + std::string("{\"source\":") + std::to_string(n) + "}";
            id[i] = n++;
            j.now.side = std::max({ j.now.side, pic[i].p.w, pic[i].p.h });
        }
        if (n) {
            material = "{\"pbrMetallicRoughness\":{";
            if (id[0] >= 0) material += "\"baseColorTexture\":{\"index\":" + std::to_string(id[0]) + "}";
            if (id[2] >= 0) material += (id[0] >= 0 ? "," : "") + std::string("\"metallicRoughnessTexture\":{\"index\":") + std::to_string(id[2]) + "}";
            else material += (id[0] >= 0 ? "," : "") + std::string("\"metallicFactor\":0,\"roughnessFactor\":0.6");
            material += "}";
            if (id[1] >= 0) material += ",\"normalTexture\":{\"index\":" + std::to_string(id[1]) + "}";
            material += "}";
        }
    }

    /* ---- bones ---- */
    std::string nodes, roots, skin, anims;
    const std::string stem = fs::path(j.src).stem().string();
    if (rig) {
        const int n = (int)rig->nodes.size();
        std::vector<std::string> kids((size_t)n);
        for (int i = 0; i < n; ++i) {
            const int p = rig->nodes[(size_t)i].parent;
            std::string& to = p >= 0 ? kids[(size_t)p] : roots;
            to += (to.empty() ? "" : ",") + std::to_string(i);
        }
        for (int i = 0; i < n; ++i) {
            const r3d::RigNode& k = rig->nodes[(size_t)i];
            nodes += (i ? "," : "") + std::string("{\"name\":") + quoted(k.name)
                   + ",\"translation\":[" + num(k.rest.t.x) + "," + num(k.rest.t.y) + "," + num(k.rest.t.z)
                   + "],\"rotation\":[" + num(k.rest.r.x) + "," + num(k.rest.r.y) + "," + num(k.rest.r.z) + "," + num(k.rest.r.w)
                   + "],\"scale\":[" + num(k.rest.s.x) + "," + num(k.rest.s.y) + "," + num(k.rest.s.z) + "]"
                   + (kids[(size_t)i].empty() ? "" : ",\"children\":[" + kids[(size_t)i] + "]") + "}";
        }
        nodes += ",{\"name\":" + quoted(stem + " mesh") + ",\"mesh\":0,\"skin\":0}";
        roots += (roots.empty() ? "" : ",") + std::to_string(n);
        std::vector<float> inv;
        std::string joints;
        for (const r3d::RigJoint& k : rig->joints) {
            inv.insert(inv.end(), k.inv.m, k.inv.m + 16);
            joints += (joints.empty() ? "" : ",") + std::to_string(k.node);
        }
        /* bones no point follows are bones still: things can be held by them */
        for (int i = 0; i < n; ++i) {
            if (!rig->nodes[(size_t)i].bone || std::any_of(rig->joints.begin(), rig->joints.end(), [i](const r3d::RigJoint& k) { return k.node == i; })) continue;
            const r3d::Mat none;
            inv.insert(inv.end(), none.m, none.m + 16);
            joints += "," + std::to_string(i);
        }
        skin = "{\"inverseBindMatrices\":" + std::to_string(g.floats(inv, 16, "MAT4")) + ",\"joints\":[" + joints + "]}";
        for (const r3d::RigClip& c : rig->clips) {
            std::string samplers, channels;
            int ns = 0;
            auto track = [&](int node, std::vector<float> t, std::vector<float> v, int each, const char* path) {
                if (t.empty()) return;
                if (!ns) {
                    /* the first one spells out where the clip begins and ends */
                    if (t.front() > 1e-5f) { t.insert(t.begin(), 0.f); const std::vector<float> a(v.begin(), v.begin() + each); v.insert(v.begin(), a.begin(), a.end()); }
                    if (t.back() < c.len - 1e-5f) { t.push_back(c.len); const std::vector<float> a(v.end() - each, v.end()); v.insert(v.end(), a.begin(), a.end()); }
                }
                const int in = g.floats(t, 1, "SCALAR", 0, true), out = g.floats(v, each, each == 4 ? "VEC4" : "VEC3");
                samplers += (ns ? "," : "") + std::string("{\"input\":") + std::to_string(in) + ",\"output\":" + std::to_string(out) + "}";
                channels += (ns ? "," : "") + std::string("{\"sampler\":") + std::to_string(ns) + ",\"target\":{\"node\":" + std::to_string(node) + ",\"path\":\"" + path + "\"}}";
                ++ns;
            };
            auto flat = [](const std::vector<V3>& a) { std::vector<float> o; for (const V3& v : a) o.insert(o.end(), { v.x, v.y, v.z }); return o; };
            for (const r3d::RigTrack& k : c.tracks) {
                std::vector<float> r;
                for (const r3d::Quat& q : k.r) r.insert(r.end(), { q.x, q.y, q.z, q.w });
                track(k.node, k.tt, flat(k.t), 3, "translation");
                track(k.node, k.rt, r, 4, "rotation");
                track(k.node, k.st, flat(k.s), 3, "scale");
            }
            if (ns) anims += (anims.empty() ? "" : ",") + std::string("{\"name\":") + quoted(c.name) + ",\"samplers\":[" + samplers + "],\"channels\":[" + channels + "]}";
        }
    } else {
        nodes = "{\"name\":" + quoted(stem) + ",\"mesh\":0}";
        roots = "0";
    }

    std::string js = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"Eyescire Engine\"},\"scene\":0,\"scenes\":[{\"nodes\":[" + roots + "]}],\"nodes\":[" + nodes
                   + "],\"meshes\":[{\"primitives\":[{\"attributes\":{" + att + "},\"indices\":" + std::to_string(tris) + (material.empty() ? "" : ",\"material\":0") + "}]}]";
    if (!material.empty()) js += ",\"materials\":[" + material + "],\"textures\":[" + textures + "],\"images\":[" + images + "]";
    if (!skin.empty()) js += ",\"skins\":[" + skin + "]";
    if (!anims.empty()) js += ",\"animations\":[" + anims + "]";
    while (g.bin.size() % 4) g.bin.push_back(0);
    js += ",\"accessors\":[" + g.lists + "],\"bufferViews\":[" + g.views + "],\"buffers\":[{\"byteLength\":" + std::to_string(g.bin.size()) + "}]}";
    while (js.size() % 4) js += ' ';
    std::vector<unsigned char> out;
    out.reserve(js.size() + g.bin.size() + 28);
    auto u32 = [&](size_t v) { for (int i = 0; i < 4; ++i) out.push_back((unsigned char)(v >> (i * 8))); };
    u32(0x46546C67); u32(2); u32(28 + js.size() + g.bin.size());
    u32(js.size()); u32(0x4E4F534A);
    out.insert(out.end(), js.begin(), js.end());
    u32(g.bin.size()); u32(0x004E4942);
    out.insert(out.end(), g.bin.begin(), g.bin.end());
    j.now.bytes = (long long)out.size();
    return write_file(j.made, out);
}

static bool write_obj(Job& j, const Model& m, const std::vector<int>& keep, const std::vector<V3>& nrm) {
    std::string o = "# A lighter copy, made by Eyescire Engine\n";
    {
        /* the material file it named, for its pictures */
        auto b = content_read_bytes(j.src);
        const std::string text(b.begin(), b.end());
        size_t at = text.compare(0, 7, "mtllib ") == 0 ? 0 : text.find("\nmtllib ");
        if (at != std::string::npos) {
            if (at || text[0] == '\n') ++at;
            std::string line = text.substr(at, text.find('\n', at) - at);
            while (!line.empty() && line.back() == '\r') line.pop_back();
            o += line + "\n";
        }
    }
    std::unordered_map<int, int> v;
    std::map<std::pair<float, float>, int> t;
    std::map<std::array<int, 3>, int> n;
    std::string vs, ts, ns, fs_;
    bool bare = true;
    for (const V3& q : nrm) if (dot(q, q) > 0) { bare = false; break; }
    for (size_t i = 0; i < keep.size(); ++i) {
        const size_t c = (size_t)keep[i];
        const int at = m.tri[c];
        auto a = v.emplace(at, (int)v.size() + 1);
        if (a.second) { const V3 p = m.pos[(size_t)at]; vs += "v " + num(p.x) + " " + num(p.y) + " " + num(p.z) + "\n"; }
        const std::pair<float, float> uv = c * 2 + 1 < m.cuv.size() ? std::make_pair(m.cuv[c * 2], m.cuv[c * 2 + 1]) : std::make_pair(0.f, 0.f);
        auto b = t.emplace(uv, (int)t.size() + 1);
        if (b.second) ts += "vt " + num(uv.first) + " " + num(uv.second) + "\n";
        fs_ += (i % 3 ? " " : "f ") + std::to_string(a.first->second) + "/" + std::to_string(b.first->second);
        if (!bare) {
            const std::array<int, 3> q = { (int)std::lround(nrm[i].x * 1000), (int)std::lround(nrm[i].y * 1000), (int)std::lround(nrm[i].z * 1000) };
            auto d = n.emplace(q, (int)n.size() + 1);
            if (d.second) ns += "vn " + num(q[0] / 1000.f) + " " + num(q[1] / 1000.f) + " " + num(q[2] / 1000.f) + "\n";
            fs_ += "/" + std::to_string(d.first->second);
        }
        if (i % 3 == 2) fs_ += "\n";
    }
    o += vs + ts + ns + fs_;
    j.now.bytes = (long long)o.size();
    j.now.side = 0;
    return write_file(j.made, std::vector<unsigned char>(o.begin(), o.end()));
}

static bool make_model(Job& j, const Model* m, int most, int tris) {
    std::vector<int> keep;
    std::vector<V3> nrm, bind;
    fewer(*m, (size_t)std::max(tris, 4), keep, nrm, bind);
    if (keep.empty()) { j.error = "Nothing would be left of this model."; return false; }
    j.now = j.was;
    j.now.tris = (int)(keep.size() / 3);
    if (lower_ext(j.made) == ".obj" ? write_obj(j, *m, keep, nrm) : write_glb(j, *m, keep, nrm, bind, most)) return true;
    j.error = "The lighter copy could not be written.";
    return false;
}

/* ---- looking at a file, without loading it into the engine ---- */

static int side_of(const unsigned char* data, size_t size) {
    int w = 0, h = 0, n = 0;
    if (!data || !size || size > 0x7fffffff || !stbi_info_from_memory(data, (int)size, &w, &h, &n)) return 0;
    return std::max(w, h);
}
static int side_of_file(const std::string& path) {
    auto b = content_read_bytes(path);
    return side_of(b.data(), b.size());
}

static Facts look_at(std::string path) {
    Facts f;
    f.kind = kind_of(path);
    std::error_code ec;
    f.bytes = (long long)fs::file_size(fs::path(path), ec);
    if (ec || !f.kind) return Facts{};
    auto b = content_read_bytes(path);
    const std::string ext = lower_ext(path), dir = fs::path(path).parent_path().string();
    if (f.kind == 1) {
        int n = 0;
        if (b.empty() || b.size() > 0x7fffffff || !stbi_info_from_memory(b.data(), (int)b.size(), &f.w, &f.h, &n)) return Facts{};
        f.side = std::max(f.w, f.h);
    } else if (ext == ".obj") {
        for (size_t i = 0; i < b.size();) {
            size_t e = i;
            while (e < b.size() && b[e] != '\n') ++e;
            if (e > i + 2 && b[i] == 'f' && (b[i + 1] == ' ' || b[i + 1] == '\t')) {
                int words = 0;
                for (size_t k = i + 1; k < e; ++k) if (b[k] > ' ' && b[k - 1] <= ' ') ++words;
                f.tris += std::max(0, words - 2);
            }
            i = e + 1;
        }
    } else if (ext == ".fbx") {
        ufbx_load_opts o = {};
        o.ignore_animation = true;
        ufbx_scene* s = b.empty() ? nullptr : ufbx_load_memory(b.data(), b.size(), &o, nullptr);
        if (!s) return Facts{};
        for (const ufbx_node* n : s->nodes) if (n->mesh && n->visible) f.tris += (int)n->mesh->num_triangles;
        for (const ufbx_texture* t : s->textures)
            if (t->content.size) f.side = std::max(f.side, side_of((const unsigned char*)t->content.data, t->content.size));
            else if (t->type == UFBX_TEXTURE_FILE) {
                const std::string file = r3d::fbx_picture_file(path, t, true);
                if (!file.empty()) f.side = std::max(f.side, side_of_file(file));
            }
        ufbx_free_scene(s);
    } else {
        cgltf_options o = {};
        cgltf_data* d = nullptr;
        if (b.empty() || cgltf_parse(&o, b.data(), b.size(), &d) != cgltf_result_success) return Facts{};
        for (cgltf_size i = 0; i < d->nodes_count; ++i)
            for (cgltf_size p = 0; d->nodes[i].mesh && p < d->nodes[i].mesh->primitives_count; ++p) {
                const cgltf_primitive& q = d->nodes[i].mesh->primitives[p];
                cgltf_size n = q.indices ? q.indices->count : q.attributes_count ? q.attributes[0].data->count : 0;
                f.tris += (int)(q.type == cgltf_primitive_type_triangles ? n / 3 : n > 2 ? n - 2 : 0);
            }
        for (cgltf_size i = 0; i < d->images_count; ++i) {
            const cgltf_image& im = d->images[i];
            const std::string uri = r3d::gltf_uri(im.uri);
            if (im.buffer_view) {
                const cgltf_buffer_view& v = *im.buffer_view;
                if (v.buffer == d->buffers && d->bin && v.offset + v.size <= d->bin_size)
                    f.side = std::max(f.side, side_of((const unsigned char*)d->bin + v.offset, v.size));
            } else if (!uri.empty() && uri.compare(0, 5, "data:") != 0) f.side = std::max(f.side, side_of_file((fs::path(dir) / uri).string()));
        }
        cgltf_free(d);
    }
    return f;
}

/* ---- the one job ---- */

static void forget_model(const std::string& path) {
    if (path.empty()) return;
    if (g_mvEdges.of) { g_mvEdges.of = nullptr; g_mvEdges.ab.clear(); }
    r3d::g_animSets.erase(path);
    auto it = r3d::g_models.find(path);
    if (it == r3d::g_models.end()) return;
    if (r3d::p_fb_model_forget) r3d::p_fb_model_forget(&it->second);
    r3d::g_filModels.erase(&it->second);
    r3d::g_models.erase(it);
}

/* The viewer lets go of a file that is about to leave. */
static void unshow(const Job& j) {
    const std::string& m = r3d::g_modelView.model;
    if (!m.empty() && (m == j.made || (!j.src.empty() && (m == proj_relativise(j.shown))))) engine_model_view("");
}

static void drop_copy(Job& j) {
    if (j.view) { engine_image_free(j.view); j.view = 0; }
    j.mips.clear();
    j.small.clear();
    if (j.made.empty()) return;
    forget_model(j.made);
    std::error_code ec;
    fs::remove(fs::path(j.made), ec);
    j.made.clear();
}

static bool is_inside_project(const std::string& path) { return g.projLoaded && !fs::path(proj_relativise(path)).is_absolute(); }

/* Finishes whatever a thread still does, and takes its files away. */
static void finish(Job& j) {
    if (j.look.valid()) j.look.get();
    if (j.work.valid()) j.work.get();
    unshow(j);
    drop_copy(j);
    if (!j.src.empty() && !is_inside_project(j.src)) { forget_model(j.src); if (j.shown != j.src) forget_model(j.shown); }
    std::error_code ec;
    if (!j.dir.empty()) fs::remove_all(fs::path(j.dir), ec);
    j = Job{};
}

static std::string own_dir() {
    static int n = 0;
    std::error_code ec;
#ifdef _WIN32
    const unsigned long pid = GetCurrentProcessId();
#else
    const unsigned long pid = (unsigned long)getpid();
#endif
    if (!n) {
        /* what an editor that crashed left here, once it is a day old */
        for (fs::directory_iterator it(fs::temp_directory_path(ec), ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            if (it->path().filename().string().rfind("eyescire_lighter_", 0) != 0) continue;
            if (fs::file_time_type::clock::now() - fs::last_write_time(it->path(), e2) > std::chrono::hours(24) && !e2) fs::remove_all(it->path(), e2);
        }
        ec.clear();
    }
    fs::path d = fs::temp_directory_path(ec) / ("eyescire_lighter_" + std::to_string(pid) + "_" + std::to_string(++n));
    fs::remove_all(d, ec);
    fs::create_directories(d, ec);
    return d.string();
}

}  // namespace shrink

/* Looks at a picture or model on another thread: engine_shrink_state is 1
   until it knows, then 2. Drops what the last one left behind. */
extern "C" void engine_shrink_probe(const char* path) {
    OS_PATH(path);
    shrink::Job& j = shrink::g_job;
    shrink::finish(j);
    if (!path || !*path) return;
    j.src = j.shown = path;
    j.state = 1;
    j.look = job::async(std::launch::async, shrink::look_at, j.src);
}

/* 0 nothing, 1 looking, 2 looked, 3 making the copy, 4 made, 5 it failed */
extern "C" int engine_shrink_state() {
    shrink::Job& j = shrink::g_job;
    if (j.state == 1 && j.look.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        j.was = j.look.get();
        j.state = 2;
    }
    if (j.state == 3 && j.work.wait_for(std::chrono::seconds(0)) == std::future_status::ready) j.state = j.work.get() ? 4 : 5;
    return j.state;
}

/* About the file: 0 kind (0 neither, 1 picture, 2 model), 1 width, 2 height,
   3 triangles, 4 longest side of its pictures, 5 KB. The copy: the same + 10. */
extern "C" int engine_shrink_info(int what) {
    const shrink::Facts& f = what >= 10 ? shrink::g_job.now : shrink::g_job.was;
    switch (what % 10) {
    case 0: return f.kind;
    case 1: return f.w;
    case 2: return f.h;
    case 3: return f.tris;
    case 4: return f.side;
    case 5: return (int)std::min<long long>((f.bytes + 1023) / 1024, 0x7fffffff);
    }
    return 0;
}

/* Reads a model into the engine, which can take a moment. 1 when it can be shown. */
extern "C" int engine_shrink_open() {
    shrink::Job& j = shrink::g_job;
    if (j.was.kind != 2) return j.was.kind;
    if (j.dir.empty()) j.dir = shrink::own_dir();
    if (shrink::lower_ext(j.src) == ".fbx" && j.shown == j.src && !shrink::is_inside_project(j.src)) {
        /* its pictures can be anywhere on this computer: gather them like an import does */
        std::error_code ec;
        const fs::path d = fs::path(j.dir) / "source";
        fs::create_directories(d, ec);
        const fs::path to = d / fs::path(j.src).filename();
        if (fs::copy_file(fs::path(j.src), to, fs::copy_options::overwrite_existing, ec)) {
            r3d::fbx_bring_pictures(j.src, to.string());
            j.shown = to.string();
        }
    }
    const r3d::Model& m = r3d::model_load(j.shown);
    if (m.ok) j.was.tris = (int)(m.tri.size() / 3);     /* what is drawn, with repeats of its pictures cut */
    return m.ok ? 1 : 0;
}

/* Makes the copy: pictures at most `side` long, models with about `tris`
   triangles. The name is the one it will have in the project. */
extern "C" void engine_shrink_make(int side, int tris, const char* name) {
    shrink::Job& j = shrink::g_job;
    if (engine_shrink_state() < 2 || j.state == 3 || !j.was.kind || !name || !*name) return;
    if (j.dir.empty()) j.dir = shrink::own_dir();
    j.error.clear();
    const r3d::Model* m = nullptr;
    if (j.was.kind == 2) {
        if (!engine_shrink_open()) { j.error = "The model could not be read."; j.state = 5; return; }
        m = &r3d::model_load(j.shown);
    }
    shrink::unshow(j);
    shrink::drop_copy(j);
    j.made = (fs::path(j.dir) / name).string();
    side = std::clamp(side, 16, 16384);
    j.state = 3;
    j.work = job::async(std::launch::async, [&j, m, side, tris] {
        try { return m ? shrink::make_model(j, m, side, tris) : shrink::make_picture(j, side); }
        catch (const std::bad_alloc&) { j.error = "There is not enough memory for it."; return false; }
    });
}

/* 0 the file to show before, 1 the copy, 2 what went wrong */
extern "C" const char* engine_shrink_text(int what) {
    const shrink::Job& j = shrink::g_job;
    return what == 0 ? j.shown.c_str() : what == 1 ? j.made.c_str() : j.error.c_str();
}

/* A picture of both, w x h: left of `split` the file, right of it the copy.
   x, y: the place of the file's picture at the middle, 0 to 1. zoom: screen
   pixels per pixel of the file. The image is the engine's to free. */
extern "C" int engine_shrink_view(int w, int h, double x, double y, double zoom, int split) {
    shrink::Job& j = shrink::g_job;
    if (j.view) { engine_image_free(j.view); j.view = 0; }
    if (j.state != 4 || j.mips.empty() || j.small.empty() || w < 1 || h < 1 || w > 8192 || h > 8192 || !(zoom > 0)) return 0;
    std::vector<unsigned char> out((size_t)w * h * 4);
    const double fw = j.mips[0].w, fh = j.mips[0].h;
    auto paint = [&](const std::vector<shrink::Pixels>& from, int x0, int x1, int y0, int y1) {
        /* the smallest of its sizes that still has a pixel for every one on the screen */
        size_t lv = 0;
        while (lv + 1 < from.size() && from[lv + 1].w >= fw * zoom) ++lv;
        const shrink::Pixels& p = from[lv];
        const bool soft = p.w > fw * zoom * 1.001;
        const int colors = p.n >= 3 ? 3 : 1;
        for (int v = y0; v < y1; ++v)
            for (int u = x0; u < x1; ++u) {
                unsigned char* to = &out[((size_t)v * w + u) * 4];
                to[0] = to[1] = to[2] = 22; to[3] = 255;
                const double a = x + (u + 0.5 - w * 0.5) / (fw * zoom), b = y + (v + 0.5 - h * 0.5) / (fh * zoom);
                if (a < 0 || b < 0 || a >= 1 || b >= 1) continue;
                float c[4] = { 0, 0, 0, 255 };
                if (!soft) {
                    const unsigned char* q = &p.px[((size_t)std::min((int)(b * p.h), p.h - 1) * p.w + std::min((int)(a * p.w), p.w - 1)) * p.n];
                    for (int k = 0; k < 3; ++k) c[k] = q[colors == 3 ? k : 0];
                    if (p.n == 2 || p.n == 4) c[3] = q[p.n - 1];
                } else {
                    const double fx = std::max(0.0, a * p.w - 0.5), fy = std::max(0.0, b * p.h - 0.5);
                    const int ix = std::min((int)fx, p.w - 1), iy = std::min((int)fy, p.h - 1);
                    const float tx = (float)(fx - ix), ty = (float)(fy - iy);
                    c[3] = p.n == 2 || p.n == 4 ? 0.f : 255.f;
                    for (int s = 0; s < 4; ++s) {
                        const float k = (s & 1 ? tx : 1 - tx) * (s & 2 ? ty : 1 - ty);
                        const unsigned char* q = &p.px[((size_t)std::min(iy + (s >> 1), p.h - 1) * p.w + std::min(ix + (s & 1), p.w - 1)) * p.n];
                        for (int e = 0; e < 3; ++e) c[e] += q[colors == 3 ? e : 0] * k;
                        if (p.n == 2 || p.n == 4) c[3] += q[p.n - 1] * k;
                    }
                }
                const float back = ((u >> 3) + (v >> 3)) & 1 ? 92.f : 72.f, al = c[3] / 255.f;
                for (int k = 0; k < 3; ++k) to[k] = (unsigned char)(c[k] * al + back * (1 - al) + 0.5f);
            }
    };
    split = std::clamp(split, 0, w);
    std::vector<std::future<void>> parts;
    const int team = std::clamp((int)job::cores() - 1, 1, 6);
    for (int t = 0; t < team; ++t)
        parts.push_back(job::async(std::launch::async, [&, t] {
            paint(j.mips, 0, split, h * t / team, h * (t + 1) / team);
            paint(j.small, split, w, h * t / team, h * (t + 1) / team);
        }));
    for (auto& p : parts) p.get();
    return j.view = env_make_rgba_image(w, h, out);
}

/* After the copy came into the project as rel: what goes with it. */
extern "C" void engine_shrink_kept(const char* rel) {
    const shrink::Job& j = shrink::g_job;
    if (!rel || !*rel || j.was.kind != 2 || !shrink::is_inside_project(j.src)) return;
    /* how its animations are set up */
    std::error_code ec;
    const fs::path from = fs::path(j.src + ".anim"), to = fs::path(asset_resolve(rel) + ".anim");
    if (fs::exists(from, ec) && !fs::exists(to, ec)) fs::copy_file(from, to, ec);
}

/* Objects of the open scene that use one file use the other from now on.
   Returns how many; `look` only counts them. */
extern "C" int engine_shrink_swap(const char* from, const char* to, int look) {
    if (!from || !*from || (!look && (!to || !*to))) return 0;
    const std::string a = r3d::model_lower(proj_relativise(from));
    int n = 0;
    if (!look) engine_undo_begin_group();
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (!g.entities[(size_t)s].active) continue;
        std::string Entity::* const slots[] = { &Entity::texAlbedo, &Entity::texNormal, &Entity::texRough, &Entity::texMetal, &Entity::texHeight, &Entity::texAO, &Entity::texEmissive };
        Entity& e = g.entities[(size_t)s];
        const bool model = r3d::model_lower(e.model) == a, sprite = r3d::model_lower(e.sprite) == a;
        bool any = model || sprite;
        for (auto t : slots) any = any || r3d::model_lower(e.*t) == a;
        if (!any) continue;
        ++n;
        if (look) continue;
        engine_undo_save_modify(s);
        if (model) engine_entity_set_model(s, to);
        if (sprite) engine_entity_set_sprite(s, to);
        for (auto t : slots) if (r3d::model_lower(e.*t) == a) e.*t = proj_relativise(to);
    }
    if (!look) { engine_undo_end_group(); r3d::ent_maps_invalidate(); }
    return n;
}

/* The copy was kept or is not wanted: nothing of it stays. */
extern "C" void engine_shrink_end() { shrink::finish(shrink::g_job); }

#else   /* games in the browser: there is no editor there */

extern "C" void engine_shrink_probe(const char*) {}
extern "C" int engine_shrink_state() { return 0; }
extern "C" int engine_shrink_info(int) { return 0; }
extern "C" int engine_shrink_open() { return 0; }
extern "C" void engine_shrink_make(int, int, const char*) {}
extern "C" const char* engine_shrink_text(int) { return ""; }
extern "C" int engine_shrink_view(int, int, double, double, double, int) { return 0; }
extern "C" void engine_shrink_kept(const char*) {}
extern "C" int engine_shrink_swap(const char*, const char*, int) { return 0; }
extern "C" void engine_shrink_end() {}

#endif
