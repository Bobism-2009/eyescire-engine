/* .fbx models, read with ufbx (third_party/ufbx). Included by render3d.inl
   inside namespace r3d, before model_load.

   The renderers give a model one set of maps, while an FBX has a material
   per part. So the materials are laid out on one sheet when the file loads:
   every picture and every plain color gets its own cell, and the texture
   coordinates point into it. Pictures that repeat are cut at each repeat.

   The mesh itself is in the pose the file is saved in. A file with bones or
   animation clips also gets a Rig (rig.inl), which plays them. See-through
   materials come in solid. */

static std::string fbx_str(ufbx_string s) { return std::string(s.data, s.length); }

static std::string fbx_base_name(const std::string& p) {
    size_t at = p.find_last_of("\\/");
    return at == std::string::npos ? p : p.substr(at + 1);
}

static bool path_is_fbx(const std::string& path) {
    return path.size() > 4 && model_lower(path.substr(path.size() - 4)) == ".fbx";
}

static fs::path fbx_picture_dir(const std::string& model) {
    fs::path p = fs::path(model);
    return p.parent_path() / (p.stem().string() + ".fbm");
}

/* A picture by name in a folder: as written, in other letter case, or saved
   as another picture type (files often point at a .psd or .tif). */
static std::string fbx_find_in(const fs::path& dir, const std::string& name) {
    std::error_code ec;
    if (name.empty() || !fs::is_directory(dir, ec)) return "";
    std::string stem = model_lower(fs::path(name).stem().string()), low = model_lower(name), other;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        std::string n = it->path().filename().string();
        if (!model_path_has_image_ext(n)) continue;
        if (model_lower(n) == low) return it->path().string();
        if (other.empty() && model_lower(it->path().stem().string()) == stem) other = it->path().string();
    }
    return other;
}

/* Where a texture's picture is on this computer, "" when it is not. */
static std::string fbx_picture_file(const std::string& model, const ufbx_texture* t, bool anywhere) {
    std::string rel = fbx_str(t->relative_filename), full = fbx_str(t->filename);
    std::string name = fbx_base_name(rel.empty() ? full : rel);
    if (name.empty()) return "";
    fs::path dir = fs::path(model).parent_path();
    for (const fs::path& d : { fbx_picture_dir(model), dir, dir / "textures", dir / "texture" }) {
        std::string f = fbx_find_in(d, name);
        if (!f.empty()) return f;
    }
    /* the model was renamed: its pictures sit under the old name */
    std::error_code ec;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
        if (model_lower(it->path().extension().string()) == ".fbm") {
            std::string f = fbx_find_in(it->path(), name);
            if (!f.empty()) return f;
        }
    for (char& c : rel) if (c == '\\') c = '/';
    for (char& c : full) if (c == '\\') c = '/';
    if (!rel.empty() && !fs::path(rel).is_absolute()) {
        std::string f = fbx_find_in((dir / rel).parent_path(), name);
        if (!f.empty()) return f;
    }
    /* where it was on the maker's computer: only while importing, as a game
       could not take a file from there along */
    if (anywhere && fs::path(full).is_absolute()) return fbx_find_in(fs::path(full).parent_path(), name);
    return "";
}

static ufbx_scene* fbx_open(const std::string& path, bool forImport) {
    auto bytes = content_read_bytes(path);
    if (bytes.empty()) return nullptr;
    ufbx_load_opts o = {};
    o.target_axes = ufbx_axes_right_handed_y_up;
    o.target_unit_meters = 1.0f;
    o.generate_missing_normals = true;
    o.inherit_mode_handling = UFBX_INHERIT_MODE_HANDLING_COMPENSATE;   /* so a node is its parent times its own */
    o.evaluate_skinning = !forImport;
    o.ignore_geometry = forImport;
    o.ignore_animation = forImport;
    ufbx_error err;
    ufbx_scene* s = ufbx_load_memory(bytes.data(), bytes.size(), &o, &err);
    if (!s) log_push("[model] could not read " + fbx_base_name(path) + ": " + fbx_str(err.description));
    return s;
}

/* Pictures the file uses that are not inside it. */
static void fbx_each_picture(const std::string& path, const std::function<void(const ufbx_texture*)>& fn) {
    ufbx_scene* s = fbx_open(path, true);
    if (!s) return;
    for (const ufbx_texture* t : s->textures)
        if (t->type == UFBX_TEXTURE_FILE && t->content.size == 0) fn(t);
    ufbx_free_scene(s);
}

/* After src was copied into the project as dst: bring its pictures along,
   into "<model>.fbm" beside it, the folder FBX tools use for this. */
void fbx_bring_pictures(const std::string& src, const std::string& dst) {
    int copied = 0, missing = 0;
    fbx_each_picture(src, [&](const ufbx_texture* t) {
        std::string from = fbx_picture_file(src, t, true);
        if (from.empty()) { ++missing; return; }
        std::error_code ec;
        fs::path to = fbx_picture_dir(dst) / fbx_base_name(from);
        if (fs::exists(to, ec)) return;
        fs::create_directories(to.parent_path(), ec);
        if (fs::copy_file(from, to, ec)) ++copied;
    });
    if (copied) log_push("[model] brought " + std::to_string(copied) + " picture(s) along with " + fbx_base_name(dst));
    if (missing) log_push("[model] " + std::to_string(missing) + " picture(s) of " + fbx_base_name(dst)
                          + " were not found; put them next to the model");
}

/* For exporting: the picture files a model in the project uses. */
std::vector<std::string> fbx_pictures(const std::string& path) {
    std::vector<std::string> out;
    fbx_each_picture(path, [&](const ufbx_texture* t) {
        std::string f = fbx_picture_file(path, t, false);
        if (!f.empty()) out.push_back(f);
    });
    return out;
}

/* A picture of a material, whichever kind of file it came from. */
struct ModelTex {
    std::string key;                            /* the same picture has the same key */
    std::string name;                           /* for "not found" */
    std::string file;                           /* on disk, "" when it is inside the model */
    const unsigned char* data = nullptr;
    size_t size = 0;
    int channel = -1;                           /* 0..2: only that color holds the values */
    float mul[3] = { 1, 1, 1 };
};

/* One look on the sheet. */
struct FbxLook {
    const ModelTex* tex[4] = {};                /* color, normal, roughness, metal */
    std::shared_ptr<MapImg> img[4];
    unsigned char plain[4][3] = { { 255, 255, 255 }, { 128, 128, 255 }, { 153, 153, 153 }, { 0, 0, 0 } };
    bool colored = false;                       /* the file names a color */
    bool textured = false;
    int x = 0, y = 0;                           /* cell, or the middle of the color patch */
};

static unsigned char look_srgb(double v) {
    double s = std::clamp(v, 0.0, 1.0);
    s = s <= 0.0031308 ? s * 12.92 : 1.055 * std::pow(s, 1.0 / 2.4) - 0.055;   /* files store linear light */
    return (unsigned char)std::lround(s * 255.0);
}

static const ufbx_texture* fbx_file_texture(const ufbx_texture* t) {
    if (!t) return nullptr;
    if (t->type == UFBX_TEXTURE_FILE) return t;
    return t->file_textures.count ? t->file_textures.data[0] : nullptr;   /* layers: the first */
}

struct FbxMat { const ufbx_texture* tex[4] = {}; double color[3] = { 1, 1, 1 }; bool colored = false; };

static FbxMat fbx_look(const ufbx_material* m) {
    FbxMat k;
    if (!m) return k;
    k.tex[0] = fbx_file_texture(m->pbr.base_color.texture);
    if (!k.tex[0]) k.tex[0] = fbx_file_texture(m->fbx.diffuse_color.texture);
    k.tex[1] = fbx_file_texture(m->pbr.normal_map.texture);
    if (!k.tex[1]) {
        /* a normal map in the bump slot is common; a gray bump map is not one */
        const ufbx_texture* b = fbx_file_texture(m->fbx.bump.texture);
        std::string n = b ? model_lower(fbx_base_name(fbx_str(b->filename))) : "";
        if (n.find("norm") != std::string::npos || n.find("nrm") != std::string::npos
            || n.find("_n.") != std::string::npos) k.tex[1] = b;
    }
    k.tex[2] = fbx_file_texture(m->pbr.roughness.texture);
    k.tex[3] = fbx_file_texture(m->pbr.metalness.texture);
    const ufbx_material_map& c = m->pbr.base_color;
    if (c.has_value) {
        double f = m->pbr.base_factor.has_value ? m->pbr.base_factor.value_real : 1.0;
        k.color[0] = c.value_vec3.x * f; k.color[1] = c.value_vec3.y * f; k.color[2] = c.value_vec3.z * f;
        k.colored = true;
    }
    return k;
}

/* Fills a cell with a repeating picture, averaged down when it is bigger. */
static void fbx_paint(MapImg& sheet, const MapImg& im, int cx, int cy, int cell, int gutter) {
    const int inner = cell - gutter * 2;
    std::vector<std::array<int, 2>> col((size_t)cell), row((size_t)cell);
    auto spans = [&](std::vector<std::array<int, 2>>& s, int size) {
        for (int i = 0; i < cell; ++i) {
            int k = ((i - gutter) % inner + inner) % inner;
            int a = (int)((long long)k * size / inner), b = (int)((long long)(k + 1) * size / inner);
            s[(size_t)i] = { a, std::max(b, a + 1) };
        }
    };
    spans(col, im.w);
    spans(row, im.h);
    for (int j = 0; j < cell; ++j) {
        unsigned char* out = &sheet.rgb[((size_t)(cy + j) * sheet.w + cx) * 3];
        for (int i = 0; i < cell; ++i, out += 3) {
            unsigned sum[3] = {}, n = 0;
            for (int y = row[(size_t)j][0]; y < row[(size_t)j][1]; ++y) {
                const unsigned char* px = &im.rgb[((size_t)y * im.w + col[(size_t)i][0]) * 3];
                for (int x = col[(size_t)i][0]; x < col[(size_t)i][1]; ++x, px += 3, ++n)
                    for (int c = 0; c < 3; ++c) sum[c] += px[c];
            }
            for (int c = 0; c < 3; ++c) out[c] = (unsigned char)(sum[c] / n);
        }
    }
}

struct FbxCorner {
    V3 p, n;
    float u, v;
    int at;                  /* index in Model::pos, -1 = new */
    V3 bn;                   /* normal in the bind pose (with a rig) */
    V3 b;                    /* while cutting: share of the triangle's corners */
};

/* Keeps the part of a polygon on one side of a line of texture space. */
static void fbx_cut(std::vector<FbxCorner>& poly, bool alongV, float at, bool keepAbove) {
    std::vector<FbxCorner> out;
    auto side = [&](const FbxCorner& c) { float d = (alongV ? c.v : c.u) - at; return keepAbove ? d : -d; };
    for (size_t i = 0; i < poly.size(); ++i) {
        const FbxCorner& a = poly[i];
        const FbxCorner& b = poly[(i + 1) % poly.size()];
        float da = side(a), db = side(b);
        if (da >= 0) out.push_back(a);
        if ((da > 0 && db < 0) || (da < 0 && db > 0)) {
            float t = da / (da - db);
            out.push_back({ a.p + (b.p - a.p) * t, a.n + (b.n - a.n) * t,
                            a.u + (b.u - a.u) * t, a.v + (b.v - a.v) * t, -1,
                            a.bn + (b.bn - a.bn) * t, a.b + (b.b - a.b) * t });
        }
    }
    poly.swap(out);
}

/* Shapes and materials from a file, in the pose it rests in, become the
   model: centered, one unit big, its pictures on one sheet. raw holds the
   points; the rig, if any, has its bind data next to raw. */
static void model_lay_out(const std::string& path, Model& m, std::vector<V3>& raw, std::vector<FbxCorner>& corners,
                          const std::vector<int>& triLook, std::vector<FbxLook>& looks, const std::shared_ptr<Rig>& rig) {
    const std::string file = fbx_base_name(path);
    if (corners.empty()) {
        m.rig = rig;                      /* a file with only animations in it */
        log_push("[model] " + file + (rig && !rig->clips.empty() ? " holds only animations, for use on another model" : " has no shapes to show"));
        return;
    }

    V3 lo = raw[(size_t)corners[0].at], hi = lo;
    for (const FbxCorner& c : corners) {
        const V3& p = raw[(size_t)c.at];
        lo = v3(std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z));
        hi = v3(std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z));
    }
    const V3 mid = (lo + hi) * 0.5f;
    float ext = std::max({ hi.x - lo.x, hi.y - lo.y, hi.z - lo.z });
    if (!(ext > 0.f)) ext = 1.f;
    for (V3& p : raw) m.pos.push_back((p - mid) * (1.f / ext));
    for (FbxCorner& c : corners) c.p = m.pos[(size_t)c.at];
    if (rig) { rig->mid = mid; rig->ext = ext; }

    /* ---- pictures, each one read once, on all cores ---- */
    std::unordered_map<std::string, std::future<MapImg>> jobs;
    std::unordered_map<std::string, std::shared_ptr<MapImg>> pics;
    std::string missing;
    for (FbxLook& k : looks)
        for (const ModelTex* t : k.tex) {
            if (!t) continue;
            if (t->key.empty()) {
                if (missing.find(t->name) == std::string::npos) missing += (missing.empty() ? "" : ", ") + t->name;
                continue;
            }
            if (jobs.count(t->key)) continue;
            jobs.emplace(t->key, job::async(std::launch::async, [t] {
                img_slots().acquire();
                MapImg r;
                if (!t->file.empty()) r = model_decode_any(t->file);
                else if (!model_decode_bytes(t->data, t->size, r)) r = MapImg{};
                img_slots().release();
                if (t->channel >= 0 || t->mul[0] != 1.f || t->mul[1] != 1.f || t->mul[2] != 1.f)
                    for (size_t i = 0; i + 2 < r.rgb.size(); i += 3) {
                        unsigned char q[3] = { r.rgb[i], r.rgb[i + 1], r.rgb[i + 2] };
                        for (int c = 0; c < 3; ++c)
                            r.rgb[i + c] = (unsigned char)std::clamp(q[t->channel >= 0 ? t->channel : c] * t->mul[c] + 0.5f, 0.f, 255.f);
                    }
                return r;
            }));
        }
    for (auto& j : jobs) pics[j.first] = std::make_shared<MapImg>(j.second.get());
    bool any[4] = {};
    int pictured = 0, plains = 0, big = 0;
    for (FbxLook& k : looks) {
        for (int c = 0; c < 4; ++c) {
            if (!k.tex[c]) continue;
            const std::string& key = k.tex[c]->key;
            if (key.empty() || pics[key]->w < 1) continue;
            k.img[c] = pics[key];
            k.textured = any[c] = true;
            big = std::max({ big, k.img[c]->w, k.img[c]->h });
        }
        if (k.img[0]) std::fill(k.plain[0], k.plain[0] + 3, (unsigned char)255);
        if (k.textured) ++pictured; else ++plains;
    }
    if (!missing.empty()) log_push("[model] " + file + ": picture(s) not found: " + missing + ". Put them next to the model.");

    /* ---- one sheet ---- */
    bool inside = true;
    for (const FbxCorner& c : corners)
        if (c.u < -0.001f || c.u > 1.001f || c.v < -0.001f || c.v > 1.001f) { inside = false; break; }
    bool colored = false;
    for (const FbxLook& k : looks) if (k.colored) colored = true;
    MapImg* maps[4] = { &m.base, &m.nrm, &m.rough, &m.metal };
    int cell = 0, gutter = 0, sheetW = 0, sheetH = 0;
    const bool own = pictured == 0;
    if (own) model_bind_maps(m, path, "", true);   /* pictures named after the model */
    const bool named = own && (m.base.w || m.nrm.w || m.rough.w || m.metal.w || m.height.w);
    if (!named && pictured == 1 && plains == 0 && inside) {
        for (int c = 0; c < 4; ++c) if (looks[0].img[c]) *maps[c] = *looks[0].img[c];
        if (!m.base.w && colored) {
            m.base.w = m.base.h = 1;
            m.base.rgb.assign(looks[0].plain[0], looks[0].plain[0] + 3);
        }
    } else if (!named && (pictured || colored)) {
        const int patch = 16;
        if (pictured) {
            int full = 64, slots = 0, across = 1;
            while (full < big) full *= 2;
            for (;; ++across) {
                /* plain colors share cells, as many as they need */
                cell = std::min(full, 4096 / across);
                const int fit = std::max(1, cell / patch) * std::max(1, cell / patch);
                slots = pictured + (plains + fit - 1) / fit;
                if (across * across >= slots) break;
            }
            gutter = std::max(2, cell / 64);
            sheetW = across * cell;
            sheetH = (slots + across - 1) / across * cell;
            any[0] = true;
        } else {
            int across = 1;
            while (across * across < plains) ++across;
            cell = across * patch;
            sheetW = sheetH = cell;
            any[0] = true;
        }
        int s = 0, p = 0;
        const int per = std::max(1, cell / patch), cols = sheetW / cell;
        for (FbxLook& k : looks) {
            if (k.textured) { k.x = s % cols * cell; k.y = s / cols * cell; ++s; }
            else {
                const int at = pictured + p / (per * per), q = p % (per * per);
                k.x = at % cols * cell + q % per * patch;
                k.y = at / cols * cell + q / per * patch;
                ++p;
            }
        }
        std::vector<std::future<void>> painting;
        for (int c = 0; c < 4; ++c) {
            if (!any[c]) continue;
            painting.push_back(job::async(std::launch::async, [&, c] {
                MapImg& sheet = *maps[c];
                sheet.w = sheetW;
                sheet.h = sheetH;
                sheet.rgb.assign((size_t)sheetW * sheetH * 3, 0);
                for (const FbxLook& k : looks) {
                    if (k.textured && k.img[c]) { fbx_paint(sheet, *k.img[c], k.x, k.y, cell, gutter); continue; }
                    const int side = k.textured ? cell : patch;
                    for (int j = 0; j < side; ++j)
                        for (int i = 0; i < side; ++i)
                            std::memcpy(&sheet.rgb[((size_t)(k.y + j) * sheetW + k.x + i) * 3], k.plain[c], 3);
                }
            }));
        }
        for (auto& f : painting) f.get();
    }

    /* ---- triangles ---- */
    const bool sheet = sheetW > 0;
    const size_t most = corners.size() / 3 + 1000000;   /* room for cutting repeats */
    const FbxCorner* whole = nullptr;                   /* the triangle being cut */
    auto put = [&](const FbxCorner& c, float u, float v) {
        int at = c.at;
        if (at < 0) {
            at = (int)m.pos.size();
            m.pos.push_back(c.p);
            if (rig) {
                /* the new point follows the same bones as the corners around it */
                const float share[3] = { c.b.x, c.b.y, c.b.z };
                std::vector<std::pair<int, float>> in;
                V3 b = v3(0, 0, 0);
                for (int i = 0; i < 3; ++i) {
                    const size_t from = (size_t)whole[i].at;
                    b = b + rig->bind[from] * share[i];
                    for (int j = 0; j < 4; ++j)
                        if (rig->we[from][j] * share[i] > 0) in.push_back({ rig->jo[from][j], rig->we[from][j] * share[i] });
                }
                rig->bind.push_back(b);
                rig->jo.emplace_back();
                rig->we.emplace_back();
                rig_weigh(in, rig->jo.back(), rig->we.back());
            }
        }
        m.tri.push_back(at);
        m.cn.push_back(c.n);
        if (rig) rig->bindCn.push_back(c.bn);
        m.cuv.push_back(u);
        m.cuv.push_back(v);
    };
    std::vector<FbxCorner> poly;
    for (size_t t = 0; t < triLook.size(); ++t) {
        const FbxCorner* c = &corners[t * 3];
        const FbxLook& k = looks[(size_t)triLook[t]];
        if (!sheet) { for (int i = 0; i < 3; ++i) put(c[i], c[i].u, c[i].v); continue; }
        if (!k.textured) {
            for (int i = 0; i < 3; ++i) put(c[i], (k.x + 8.f) / sheetW, (k.y + 8.f) / sheetH);
            continue;
        }
        const float eps = 0.001f, inner = (float)(cell - gutter * 2);
        const float u0 = std::floor(std::min({ c[0].u, c[1].u, c[2].u }) + eps), v0 = std::floor(std::min({ c[0].v, c[1].v, c[2].v }) + eps);
        const float u1 = std::max(std::ceil(std::max({ c[0].u, c[1].u, c[2].u }) - eps), u0 + 1.f);
        const float v1 = std::max(std::ceil(std::max({ c[0].v, c[1].v, c[2].v }) - eps), v0 + 1.f);
        auto place = [&](const FbxCorner& q, float u, float v) {
            put(q, (k.x + gutter + std::clamp(u, 0.f, 1.f) * inner) / sheetW,
                   (k.y + gutter + std::clamp(v, 0.f, 1.f) * inner) / sheetH);
        };
        const float repeats = (u1 - u0) * (v1 - v0);
        if (repeats <= 1.f) { for (int i = 0; i < 3; ++i) place(c[i], c[i].u - u0, c[i].v - v0); continue; }
        if (repeats > 4096.f || m.tri.size() / 3 > most) {
            /* too many to cut: the picture once across the face */
            for (int i = 0; i < 3; ++i) place(c[i], (c[i].u - u0) / (u1 - u0), (c[i].v - v0) / (v1 - v0));
            continue;
        }
        whole = c;
        for (float iu = u0; iu < u1; iu += 1.f)
            for (float iv = v0; iv < v1; iv += 1.f) {
                poly.assign(c, c + 3);
                for (int i = 0; i < 3; ++i) poly[(size_t)i].b = v3(i == 0, i == 1, i == 2);
                fbx_cut(poly, false, iu, true);
                fbx_cut(poly, false, iu + 1.f, false);
                fbx_cut(poly, true, iv, true);
                fbx_cut(poly, true, iv + 1.f, false);
                for (size_t i = 1; i + 1 < poly.size(); ++i)
                    for (const FbxCorner* q : { &poly[0], &poly[i], &poly[i + 1] }) place(*q, q->u - iu, q->v - iv);
            }
    }
    m.ok = !m.tri.empty();
    std::string note = "[model] " + file + ": " + std::to_string(m.tri.size() / 3) + " triangles, "
                     + std::to_string(looks.size()) + (looks.size() == 1 ? " material" : " materials");
    if (sheet && pictured) note += ", textures on one " + std::to_string(sheetW) + "x" + std::to_string(sheetH) + " sheet";
    m.rig = rig;
    if (rig) {
        int bones = 0;
        for (const RigNode& n : rig->nodes) if (n.bone) ++bones;
        if (bones) note += ", " + std::to_string(bones) + " bones";
        if (!rig->clips.empty()) note += ", " + std::to_string(rig->clips.size()) + (rig->clips.size() == 1 ? " animation" : " animations");
    }
    log_push(note);
}

/* ---- bones and clips ---- */

static Mat fbx_mat(const ufbx_matrix& x) {
    Mat o;
    for (int c = 0; c < 4; ++c) {
        o.m[c * 4] = (float)x.cols[c].x;
        o.m[c * 4 + 1] = (float)x.cols[c].y;
        o.m[c * 4 + 2] = (float)x.cols[c].z;
    }
    return o;
}

/* The file's nodes (same order as scene->nodes) and clips; nothing when it
   neither has a skin nor moves. */
static std::shared_ptr<Rig> fbx_rig(const ufbx_scene* scene) {
    auto rig = std::make_shared<Rig>();
    auto v3of = [](const ufbx_vec3& v) { return v3((float)v.x, (float)v.y, (float)v.z); };
    auto qof = [](const ufbx_quat& q) { return Quat{ (float)q.x, (float)q.y, (float)q.z, (float)q.w }; };
    for (const ufbx_node* n : scene->nodes) {
        RigNode k;
        k.name = fbx_str(n->name);
        k.parent = n->parent ? (int)n->parent->typed_id : -1;
        k.rest = { v3of(n->local_transform.translation), qof(n->local_transform.rotation), v3of(n->local_transform.scale) };
        k.bone = n->bone != nullptr;
        if (k.parent >= (int)rig->nodes.size()) return nullptr;      /* parents come first in ufbx */
        rig->nodes.push_back(k);
    }
    for (const ufbx_skin_cluster* c : scene->skin_clusters) if (c->bone_node) rig->nodes[c->bone_node->typed_id].bone = true;
    for (const ufbx_anim_stack* a : scene->anim_stacks) {
        ufbx_bake_opts o = {};
        o.trim_start_time = true;
        o.key_reduction_enabled = true;
        o.key_reduction_rotation = true;
        ufbx_baked_anim* b = ufbx_bake_anim(scene, a->anim, &o, nullptr);
        if (!b) continue;
        RigClip c;
        c.name = fbx_str(a->name);
        size_t bar = c.name.find_last_of('|');                       /* Blender: "Armature|Walk" */
        if (bar != std::string::npos && bar + 1 < c.name.size()) c.name = c.name.substr(bar + 1);
        if (c.name.empty()) c.name = "Animation";
        c.len = (float)b->playback_duration;
        for (const ufbx_baked_node& n : b->nodes) {
            RigTrack k;
            k.node = (int)n.typed_id;
            for (const ufbx_baked_vec3& v : n.translation_keys) { k.tt.push_back((float)v.time); k.t.push_back(v3of(v.value)); }
            for (const ufbx_baked_quat& v : n.rotation_keys) { k.rt.push_back((float)v.time); k.r.push_back(qof(v.value)); }
            for (const ufbx_baked_vec3& v : n.scale_keys) { k.st.push_back((float)v.time); k.s.push_back(v3of(v.value)); }
            c.tracks.push_back(std::move(k));
        }
        rig->clips.push_back(std::move(c));
        ufbx_free_baked_anim(b);
    }
    rig_finish(*rig);
    if (rig->clips.empty() && !scene->skin_clusters.count) return nullptr;
    return rig;
}

/* Adds a mesh's bind pose and weights to the rig. Returns what takes its own
   points to the bind pose. */
static Mat fbx_bind(Rig& r, const ufbx_node* node, const ufbx_mesh* mesh) {
    const ufbx_skin_deformer* skin = mesh->skin_deformers.count ? mesh->skin_deformers.data[0] : nullptr;
    Mat toBind = fbx_mat(node->geometry_to_world);
    int self = -1;
    std::vector<int> joint;
    if (skin && skin->clusters.count) {
        const ufbx_skin_cluster* a = skin->clusters.data[0];
        toBind = m_mul(fbx_mat(a->bind_to_world), fbx_mat(a->geometry_to_bone));
        const Mat back = m_inv(toBind);
        for (const ufbx_skin_cluster* c : skin->clusters)
            joint.push_back(rig_joint(r, (int)c->bone_node->typed_id, m_mul(fbx_mat(c->geometry_to_bone), back)));
    }
    std::vector<std::pair<int, float>> in;
    for (size_t v = 0; v < mesh->num_vertices; ++v) {
        const ufbx_vec3& p = mesh->vertices.data[v];
        in.clear();
        if (!joint.empty() && v < skin->vertices.count) {
            const ufbx_skin_vertex& w = skin->vertices.data[v];
            for (uint32_t i = 0; i < w.num_weights; ++i) {
                const ufbx_skin_weight& k = skin->weights.data[w.weight_begin + i];
                if (k.weight > 0) in.push_back({ joint[k.cluster_index], (float)k.weight });
            }
        }
        if (in.empty()) {
            if (self < 0) self = rig_joint(r, (int)node->typed_id, m_mul(m_inv(fbx_mat(node->node_to_world)), m_mul(fbx_mat(node->geometry_to_world), m_inv(toBind))));
            in.push_back({ self, 1.f });
        }
        r.bind.push_back(m_point(toBind, v3((float)p.x, (float)p.y, (float)p.z)));
        r.jo.emplace_back();
        r.we.emplace_back();
        rig_weigh(in, r.jo.back(), r.we.back());
    }
    return toBind;
}

static void fbx_load(const std::string& path, Model& m) {
    ufbx_scene* scene = fbx_open(path, false);
    if (!scene) return;
    std::unique_ptr<ufbx_scene, void (*)(ufbx_scene*)> hold(scene, ufbx_free_scene);

    std::vector<FbxLook> looks;
    std::unordered_map<const ufbx_material*, int> lookOf;
    std::unordered_map<const ufbx_texture*, std::unique_ptr<ModelTex>> texs;
    std::vector<const ufbx_texture*> uvTex;     /* per look: whose uv set it uses */
    std::shared_ptr<Rig> rig = fbx_rig(scene);
    auto look_for = [&](const ufbx_material* mat) {
        auto it = lookOf.find(mat);
        if (it != lookOf.end()) return it->second;
        FbxMat f = fbx_look(mat);
        FbxLook k;
        k.colored = f.colored;
        if (f.colored) for (int i = 0; i < 3; ++i) k.plain[0][i] = look_srgb(f.color[i]);
        for (int i = 0; i < 4; ++i) {
            const ufbx_texture* t = f.tex[i];
            if (!t) continue;
            auto& slot = texs[t];
            if (!slot) {
                slot = std::make_unique<ModelTex>();
                if (t->content.size) {
                    slot->key = "in:" + std::to_string((uintptr_t)t->content.data);
                    slot->data = (const unsigned char*)t->content.data;
                    slot->size = t->content.size;
                } else slot->key = slot->file = fbx_picture_file(path, t, false);
                slot->name = fbx_base_name(fbx_str(t->relative_filename.length ? t->relative_filename : t->filename));
            }
            k.tex[i] = slot.get();
        }
        int at = -1;
        for (size_t i = 0; i < looks.size() && at < 0; ++i)
            if (std::equal(k.tex, k.tex + 4, looks[i].tex) && k.colored == looks[i].colored && uvTex[i] == (f.tex[0] ? f.tex[0] : f.tex[1])
                && std::equal(k.plain[0], k.plain[0] + 3, looks[i].plain[0])) at = (int)i;
        if (at < 0) { at = (int)looks.size(); looks.push_back(k); uvTex.push_back(f.tex[0] ? f.tex[0] : f.tex[1]); }
        return lookOf[mat] = at;
    };

    /* ---- shapes ---- */
    std::vector<V3> raw;
    std::vector<FbxCorner> corners;
    std::vector<int> triLook;
    std::vector<uint32_t> idx;
    auto v3of = [](const ufbx_vec3& v) { return v3((float)v.x, (float)v.y, (float)v.z); };
    auto add_mesh = [&](const ufbx_node* node, const ufbx_mesh* mesh) {
        if (!mesh->num_faces || !mesh->vertex_position.exists) return;
        const bool local = mesh->skinned_is_local;
        const ufbx_matrix& xf = node->geometry_to_world;
        const ufbx_matrix nxf = ufbx_matrix_for_normals(&xf);
        const bool flip = local && ufbx_matrix_determinant(&xf) < 0;
        const ufbx_vertex_vec3& P = mesh->skinned_position;
        const ufbx_vertex_vec3& N = mesh->skinned_normal;
        const int first = (int)raw.size();
        for (const ufbx_vec3& p : P.values) raw.push_back(v3of(local ? ufbx_transform_position(&xf, p) : p));
        Mat toBind;
        if (rig) {
            toBind = fbx_bind(*rig, node, mesh);
            rig->bind.resize(raw.size());
            rig->jo.resize(raw.size());
            rig->we.resize(raw.size(), { 1, 0, 0, 0 });
        }
        idx.resize(mesh->max_face_triangles * 3);
        for (size_t f = 0; f < mesh->num_faces; ++f) {
            uint32_t n = ufbx_triangulate_face(idx.data(), idx.size(), mesh, mesh->faces.data[f]);
            const ufbx_material* mat = nullptr;
            if (mesh->face_material.count) {
                uint32_t k = mesh->face_material.data[f];
                const ufbx_material_list& list = node->materials.count ? node->materials : mesh->materials;
                if (k < list.count) mat = list.data[k];
            }
            const int look = look_for(mat);
            const ufbx_texture* t = uvTex[(size_t)look];
            const ufbx_vertex_vec2* uvs = &mesh->vertex_uv;
            if (t && t->uv_set.length)
                for (const ufbx_uv_set& set : mesh->uv_sets)
                    if (fbx_str(set.name) == fbx_str(t->uv_set)) uvs = &set.vertex_uv;
            for (uint32_t i = 0; i < n; ++i) {
                for (int c = 0; c < 3; ++c) {
                    uint32_t ix = idx[i * 3 + (flip && c ? 3 - c : c)];
                    FbxCorner k{};
                    k.at = first + (int)P.indices.data[ix];
                    if (N.exists) {
                        ufbx_vec3 nv = ufbx_get_vertex_vec3(&N, ix);
                        k.n = v3of(local ? ufbx_transform_direction(&nxf, nv) : nv);
                    }
                    if (rig && mesh->vertex_normal.exists)
                        k.bn = m_normal(toBind, v3of(ufbx_get_vertex_vec3(&mesh->vertex_normal, ix)));
                    if (uvs->exists) {
                        ufbx_vec2 uv = ufbx_get_vertex_vec2(uvs, ix);
                        if (t && t->has_uv_transform) {
                            ufbx_vec3 moved = ufbx_transform_position(&t->uv_to_texture, ufbx_vec3{ { { uv.x, uv.y, 0 } } });
                            uv.x = moved.x; uv.y = moved.y;
                        }
                        k.u = std::isfinite(uv.x) ? (float)uv.x : 0.f;
                        k.v = std::isfinite(uv.y) ? (float)uv.y : 0.f;
                    }
                    corners.push_back(k);
                }
                triLook.push_back(look);
            }
        }
    };
    std::function<void(const ufbx_node*)> walk = [&](const ufbx_node* node) {
        if (!node->visible) return;
        std::string name = model_lower(fbx_str(node->name)).substr(0, 4);
        if (name == "ucx_" || name == "ubx_" || name == "usp_" || name == "ucp_") return;   /* collision shapes */
        if (node->mesh) add_mesh(node, node->mesh);
        /* detail levels: the first is the finest */
        size_t n = node->attrib_type == UFBX_ELEMENT_LOD_GROUP ? std::min<size_t>(node->children.count, 1) : node->children.count;
        for (size_t i = 0; i < n; ++i) walk(node->children.data[i]);
    };
    walk(scene->root_node);
    model_lay_out(path, m, raw, corners, triLook, looks, rig);
}
