/* The model viewer of the editor: one model file on the stage, without an
   object in the scene. It has a slot number of its own, so everything about
   clips and bones (anim3d_api.inl) works on it like on an object. */

namespace {
r3d::Model* mv_model() {
    if (!r3d::g_modelView.active) return nullptr;
    r3d::Model& m = const_cast<r3d::Model&>(r3d::model_load(r3d::model_path(r3d::g_modelView.model)));
    return m.ok ? &m : nullptr;
}
const r3d::MapImg* mv_map(int i) {
    r3d::Model* m = mv_model();
    if (!m) return nullptr;
    const r3d::MapImg* all[5] = { &m->base, &m->nrm, &m->rough, &m->metal, &m->height };
    return i >= 0 && i < 5 && all[i]->w > 0 && all[i]->rgb.size() >= (size_t)all[i]->w * all[i]->h * 3 ? all[i] : nullptr;
}
int g_mvPic[5] = {};

/* Each edge once, as two corners of the triangle list. */
struct MvEdges { const r3d::Model* of = nullptr; size_t tris = 0; std::vector<int> ab; } g_mvEdges;
void mv_edges(const r3d::Model& m) {
    if (g_mvEdges.of == &m && g_mvEdges.tris == m.tri.size()) return;
    g_mvEdges.of = &m;
    g_mvEdges.tris = m.tri.size();
    g_mvEdges.ab.clear();
    std::vector<std::array<int, 4>> all;
    all.reserve(m.tri.size());
    for (int k = 0; k + 2 < (int)m.tri.size(); k += 3)
        for (int c = 0; c < 3; ++c) {
            const int i = k + c, j = k + (c + 1) % 3;
            all.push_back({ std::min(m.tri[(size_t)i], m.tri[(size_t)j]), std::max(m.tri[(size_t)i], m.tri[(size_t)j]), i, j });
        }
    std::sort(all.begin(), all.end());
    for (size_t i = 0; i < all.size(); ++i)
        if (!i || all[i][0] != all[i - 1][0] || all[i][1] != all[i - 1][1]) {
            g_mvEdges.ab.push_back(all[i][2]);
            g_mvEdges.ab.push_back(all[i][3]);
        }
}
}  // namespace

/* Puts a model file on the stage. Returns its slot number, or -1 when the file
   cannot be read. "" takes it off again. */
extern "C" int engine_model_view(const char* path) {
    OS_PATH(path);
    for (int& p : g_mvPic) { if (p) engine_image_free(p); p = 0; }
    r3d::g_modelView = Entity{};
    if (!path || !*path) return -1;
    Entity& e = r3d::g_modelView;
    e.active = true;
    e.id = -77;
    e.kind = "model";
    e.model = proj_relativise(path);
    const r3d::Model* m = mv_model();
    if (!m || m->pos.empty()) { e.active = false; return -1; }
    /* the box a dropped model gets: its own proportions, longest side 64 */
    float half[3] = { 0, 0, 0 };
    for (const r3d::V3& p : m->pos) {
        half[0] = std::max(half[0], std::fabs(p.x));
        half[1] = std::max(half[1], std::fabs(p.y));
        half[2] = std::max(half[2], std::fabs(p.z));
    }
    int box[3];
    for (int i = 0; i < 3; ++i) box[i] = std::max(1, (int)std::lround(half[i] * 128.f));
    if (box[0] < 64 && box[1] < 64) box[0] = 64;
    e.w = box[0]; e.h = box[1]; e.depth = box[2];
    e.x = -e.w / 2; e.y = -e.h / 2; e.z = -e.depth / 2;
    e.r = e.g = e.b = m->base.w > 0 ? 255 : 205;
    e.a = 255;
    return r3d::kModelViewSlot;
}

/* 0 corner points, 1 triangles, 2 bones, 3 size of the file in KB,
   4..6 width, height and depth when placed, 7 edges drawn by the wireframe,
   10 + 2 * map and 11 + 2 * map its width and height (0 color, 1 normal,
   2 roughness, 3 metal, 4 height; 0 when it has none) */
extern "C" int engine_model_view_info(int what) {
    const r3d::Model* m = mv_model();
    if (!m) return 0;
    if (what >= 10 && what < 20) {
        const r3d::MapImg* p = mv_map((what - 10) / 2);
        return !p ? 0 : what % 2 ? p->h : p->w;
    }
    const Entity& e = r3d::g_modelView;
    switch (what) {
    case 0: return (int)m->pos.size();
    case 1: return (int)m->tri.size() / 3;
    case 2: { int n = 0; if (m->rig) for (const auto& b : m->rig->nodes) if (b.bone) ++n; return n; }
    case 3: {
        std::error_code ec;
        const auto n = std::filesystem::file_size(std::filesystem::u8path(r3d::model_path(e.model)), ec);
        return ec ? 0 : (int)((n + 1023) / 1024);
    }
    case 4: return e.w;
    case 5: return e.h;
    case 6: return e.depth;
    case 7: mv_edges(*m); return (int)g_mvEdges.ab.size() / 2;
    }
    return 0;
}

/* A small picture of one of its maps, or 0. */
extern "C" int engine_model_view_picture(int i) {
    const r3d::MapImg* p = mv_map(i);
    if (!p) return 0;
    if (g_mvPic[i]) return g_mvPic[i];
    const int side = std::max(p->w, p->h), most = 128;
    const int w = side > most ? std::max(1, p->w * most / side) : p->w, h = side > most ? std::max(1, p->h * most / side) : p->h;
    std::vector<unsigned char> px((size_t)w * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            /* the average of what falls on this pixel; row 0 of a map is its bottom */
            const int x0 = x * p->w / w, x1 = std::max(x0 + 1, (x + 1) * p->w / w);
            const int y0 = y * p->h / h, y1 = std::max(y0 + 1, (y + 1) * p->h / h);
            unsigned sum[3] = { 0, 0, 0 }, n = 0;
            for (int v = y0; v < y1; ++v)
                for (int u = x0; u < x1; ++u, ++n)
                    for (int c = 0; c < 3; ++c) sum[c] += p->rgb[((size_t)(p->h - 1 - v) * p->w + u) * 3 + c];
            unsigned char* to = &px[((size_t)y * w + x) * 4];
            for (int c = 0; c < 3; ++c) to[c] = (unsigned char)(sum[c] / n);
            to[3] = 255;
        }
    return g_mvPic[i] = env_make_rgba_image(w, h, px);
}

/* plain 1: without its pictures, as gray clay. wire 1: its edges on top. */
extern "C" void engine_model_view_draw(int with_floor, int plain, int wire) {
    using namespace r3d;
    const Model* m = mv_model();
    if (!m || !C.valid || !g_useFilament) return;
    Entity& e = g_modelView;
    const int was = e.r;
    if (plain) e.r = e.g = e.b = 178;
    g_plainModel = plain != 0;
    engine_am_draw(kModelViewSlot, with_floor);
    g_plainModel = false;
    e.r = e.g = e.b = was;
    if (!wire || !p_fb_line) return;
    mv_edges(*m);
    float shape[16];
    int kind = 0;
    const Model* same = nullptr;
    if (!fil_shape(e, shape, &kind, &same)) return;
    FilModelCpu posed;
    if (m->rig && !m->rig->joints.empty() && g_animView.slot == kModelViewSlot && g_animView.run.posed)
        fil_skin_cpu(*m, g_animView.run.skin, posed.pos, posed.nrm);
    const std::vector<float>& pos = posed.pos.empty() ? fil_model_cpu(*m).pos : posed.pos;
    auto at = [&](int i) {
        const float x = pos[(size_t)i * 3], y = pos[(size_t)i * 3 + 1], z = pos[(size_t)i * 3 + 2];
        const V3 p = v3(shape[0] * x + shape[4] * y + shape[8] * z + shape[12], shape[1] * x + shape[5] * y + shape[9] * z + shape[13],
                        shape[2] * x + shape[6] * y + shape[10] * z + shape[14]);
        return p + (C.eye - p) * 0.002f;    /* just in front of the surface */
    };
    for (size_t k = 0; k + 1 < g_mvEdges.ab.size(); k += 2) {
        const V3 a = at(g_mvEdges.ab[k]), b = at(g_mvEdges.ab[k + 1]);
        p_fb_line(a.x, a.y, a.z, b.x, b.y, b.z, 10, 108, 220, 190, 1);
    }
}
