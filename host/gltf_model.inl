/* .glb and .gltf models, read with cgltf (third_party/cgltf). Included by
   render3d.inl inside namespace r3d, after fbx_model.inl, whose
   model_lay_out turns both kinds of file into a Model. */

static bool path_is_gltf(const std::string& path) {
    std::string s = model_lower(path);
    return (s.size() > 4 && s.compare(s.size() - 4, 4, ".glb") == 0) || (s.size() > 5 && s.compare(s.size() - 5, 5, ".gltf") == 0);
}

static std::string gltf_uri(const char* uri) {
    std::string s = uri ? uri : "";
    if (!s.empty()) { s.push_back('\0'); s.resize(cgltf_decode_uri(&s[0])); }
    return s;
}

struct GltfFile {
    std::vector<uint8_t> bytes;
    cgltf_data* d = nullptr;
    ~GltfFile() { if (d) cgltf_free(d); }
};

static bool gltf_open(const std::string& path, GltfFile& f, bool buffers) {
    f.bytes = content_read_bytes(path);
    if (f.bytes.empty()) return false;
    cgltf_options o = {};
    /* pieces beside the .gltf can be packed in an exported game too */
    o.file.read = [](const cgltf_memory_options*, const cgltf_file_options*, const char* p, cgltf_size* size, void** data) {
        auto b = content_read_bytes(p);
        if (b.empty() || (*size && b.size() < *size)) return cgltf_result_file_not_found;
        *data = std::malloc(b.size());
        if (!*data) return cgltf_result_out_of_memory;
        std::memcpy(*data, b.data(), b.size());
        *size = b.size();
        return cgltf_result_success;
    };
    o.file.release = [](const cgltf_memory_options*, const cgltf_file_options*, void* data) { std::free(data); };
    cgltf_result r = cgltf_parse(&o, f.bytes.data(), f.bytes.size(), &f.d);
    std::string why;
    if (r != cgltf_result_success) why = "it is not a glTF file this version knows";
    else {
        for (cgltf_size i = 0; i < f.d->extensions_required_count; ++i) {
            std::string e = f.d->extensions_required[i];
            if (e.find("draco") != std::string::npos || e.find("meshopt") != std::string::npos || e.find("basisu") != std::string::npos)
                why = "it is compressed (" + e + "); export it again without compression";
        }
        if (why.empty() && buffers && cgltf_load_buffers(&o, f.d, path.c_str()) != cgltf_result_success)
            why = "its .bin file is missing; keep it next to the model";
        if (why.empty() && buffers && cgltf_validate(f.d) != cgltf_result_success) why = "the file is damaged";
    }
    if (why.empty()) return true;
    log_push("[model] could not read " + fbx_base_name(path) + ": " + why);
    return false;
}

/* The files a .gltf keeps beside itself, relative to it. */
static std::vector<std::string> gltf_parts(const std::string& path) {
    std::vector<std::string> out;
    GltfFile f;
    if (!gltf_open(path, f, false)) return out;
    auto add = [&](const char* uri) {
        std::string u = gltf_uri(uri);
        if (u.empty() || u.compare(0, 5, "data:") == 0 || fs::path(u).is_absolute() || u.find("..") != std::string::npos) return;
        if (std::find(out.begin(), out.end(), u) == out.end()) out.push_back(u);
    };
    for (cgltf_size i = 0; i < f.d->buffers_count; ++i) add(f.d->buffers[i].uri);
    for (cgltf_size i = 0; i < f.d->images_count; ++i) add(f.d->images[i].uri);
    return out;
}

/* After src was copied into the project as dst: bring those along. */
void gltf_bring_parts(const std::string& src, const std::string& dst) {
    int copied = 0;
    for (const std::string& p : gltf_parts(src)) {
        std::error_code ec;
        fs::path from = fs::path(src).parent_path() / p, to = fs::path(dst).parent_path() / p;
        if (!fs::exists(from, ec)) { log_push("[model] " + p + " was not found; put it next to " + fbx_base_name(dst)); continue; }
        if (fs::exists(to, ec)) continue;
        fs::create_directories(to.parent_path(), ec);
        if (fs::copy_file(from, to, ec)) ++copied;
    }
    if (copied) log_push("[model] brought " + std::to_string(copied) + " file(s) along with " + fbx_base_name(dst));
}

/* For exporting: the files a .gltf in the project needs. */
std::vector<std::string> gltf_files(const std::string& path) {
    std::vector<std::string> out;
    for (const std::string& p : gltf_parts(path)) out.push_back((fs::path(path).parent_path() / p).string());
    return out;
}

static Mat gltf_mat(const float* m) { Mat o; std::memcpy(o.m, m, sizeof(o.m)); return o; }

/* place: where each of the file's nodes went, parents first */
static std::shared_ptr<Rig> gltf_rig(const cgltf_data* d, std::vector<int>& place) {
    auto rig = std::make_shared<Rig>();
    place.assign(d->nodes_count, -1);
    std::function<void(const cgltf_node*, int)> walk = [&](const cgltf_node* n, int parent) {
        int& at = place[(size_t)(n - d->nodes)];
        if (at >= 0) return;
        at = (int)rig->nodes.size();
        RigNode k;
        k.name = n->name ? n->name : "Node " + std::to_string(n - d->nodes);
        k.parent = parent;
        if (n->has_matrix) {
            Mat m = gltf_mat(n->matrix);
            auto len = [&](int c) { return std::sqrt(m.m[c] * m.m[c] + m.m[c + 1] * m.m[c + 1] + m.m[c + 2] * m.m[c + 2]); };
            k.rest = { m_at(m), m_quat(m), v3(len(0) * (m_det(m) < 0 ? -1.f : 1.f), len(4), len(8)) };
        } else {
            if (n->has_translation) k.rest.t = v3(n->translation[0], n->translation[1], n->translation[2]);
            if (n->has_rotation) k.rest.r = q_norm({ n->rotation[0], n->rotation[1], n->rotation[2], n->rotation[3] });
            if (n->has_scale) k.rest.s = v3(n->scale[0], n->scale[1], n->scale[2]);
        }
        rig->nodes.push_back(k);
        const int self = at;
        for (cgltf_size i = 0; i < n->children_count; ++i) walk(n->children[i], self);
    };
    for (cgltf_size i = 0; i < d->nodes_count; ++i) if (!d->nodes[i].parent) walk(&d->nodes[i], -1);
    for (cgltf_size i = 0; i < d->skins_count; ++i)
        for (cgltf_size j = 0; j < d->skins[i].joints_count; ++j)
            rig->nodes[(size_t)place[(size_t)(d->skins[i].joints[j] - d->nodes)]].bone = true;

    for (cgltf_size i = 0; i < d->animations_count; ++i) {
        const cgltf_animation& a = d->animations[i];
        RigClip c;
        c.name = a.name && *a.name ? a.name : "Animation";
        size_t bar = c.name.find_last_of('|');
        if (bar != std::string::npos && bar + 1 < c.name.size()) c.name = c.name.substr(bar + 1);
        float t0 = 1e30f, t1 = 0;
        for (cgltf_size k = 0; k < a.channels_count; ++k) {
            const cgltf_accessor* in = a.channels[k].sampler->input;
            float v = 0;
            if (!in->count) continue;
            cgltf_accessor_read_float(in, 0, &v, 1);
            t0 = std::min(t0, v);
            cgltf_accessor_read_float(in, in->count - 1, &v, 1);
            t1 = std::max(t1, v);
        }
        if (t1 <= t0) continue;
        c.len = t1 - t0;
        std::unordered_map<int, size_t> trackOf;
        for (cgltf_size k = 0; k < a.channels_count; ++k) {
            const cgltf_animation_channel& ch = a.channels[k];
            if (!ch.target_node || ch.target_path == cgltf_animation_path_type_weights || ch.target_path == cgltf_animation_path_type_invalid) continue;
            const int node = place[(size_t)(ch.target_node - d->nodes)];
            if (!trackOf.count(node)) { trackOf[node] = c.tracks.size(); c.tracks.emplace_back(); c.tracks.back().node = node; }
            RigTrack& tr = c.tracks[trackOf[node]];
            const cgltf_accessor* in = ch.sampler->input;
            const cgltf_accessor* val = ch.sampler->output;
            const bool cubic = ch.sampler->interpolation == cgltf_interpolation_type_cubic_spline;
            const bool step = ch.sampler->interpolation == cgltf_interpolation_type_step;
            const size_t n = std::min<size_t>(in->count, cubic ? val->count / 3 : val->count);
            const int w = ch.target_path == cgltf_animation_path_type_rotation ? 4 : 3;
            std::vector<float> tt(n);
            std::vector<std::array<float, 4>> v(n), inT(cubic ? n : 0), outT(cubic ? n : 0);
            for (size_t j = 0; j < n; ++j) {
                cgltf_accessor_read_float(in, j, &tt[j], 1);
                tt[j] -= t0;
                if (cubic) {
                    cgltf_accessor_read_float(val, j * 3, inT[j].data(), (cgltf_size)w);
                    cgltf_accessor_read_float(val, j * 3 + 1, v[j].data(), (cgltf_size)w);
                    cgltf_accessor_read_float(val, j * 3 + 2, outT[j].data(), (cgltf_size)w);
                } else cgltf_accessor_read_float(val, j, v[j].data(), (cgltf_size)w);
            }
            auto key = [&](float t, const std::array<float, 4>& x) {
                if (w == 4) { tr.rt.push_back(t); tr.r.push_back(q_norm({ x[0], x[1], x[2], x[3] })); }
                else if (ch.target_path == cgltf_animation_path_type_translation) { tr.tt.push_back(t); tr.t.push_back(v3(x[0], x[1], x[2])); }
                else { tr.st.push_back(t); tr.s.push_back(v3(x[0], x[1], x[2])); }
            };
            for (size_t j = 0; j < n; ++j) {
                if (step && j > 0 && tt[j] - tt[j - 1] > 0.002f) key(tt[j] - 0.001f, v[j - 1]);
                key(tt[j], v[j]);
                if (!cubic || j + 1 >= n) continue;
                const float span = tt[j + 1] - tt[j];
                const int mid = (int)(span * 30.f);
                for (int s = 1; s <= mid; ++s) {
                    const float f = (float)s / (float)(mid + 1), f2 = f * f, f3 = f2 * f;
                    std::array<float, 4> x{};
                    for (int q = 0; q < w; ++q)
                        x[(size_t)q] = (2 * f3 - 3 * f2 + 1) * v[j][(size_t)q] + (f3 - 2 * f2 + f) * span * outT[j][(size_t)q]
                                     + (3 * f2 - 2 * f3) * v[j + 1][(size_t)q] + (f3 - f2) * span * inT[j + 1][(size_t)q];
                    key(tt[j] + span * f, x);
                }
            }
        }
        rig->clips.push_back(std::move(c));
    }
    rig_finish(*rig);
    return rig;
}

static void gltf_load(const std::string& path, Model& m) {
    GltfFile file;
    if (!gltf_open(path, file, true)) return;
    const cgltf_data* d = file.d;
    std::vector<int> place;
    std::shared_ptr<Rig> rig = gltf_rig(d, place);
    std::vector<Mat> world;
    RigPose rest;
    rig_rest(*rig, rest);
    rig_world(*rig, rest, world);

    /* ---- materials ---- */
    std::vector<FbxLook> looks;
    std::unordered_map<const cgltf_material*, int> lookOf;
    std::map<std::string, std::unique_ptr<ModelTex>> texs;
    std::vector<std::vector<uint8_t>> inlined;       /* pictures written into the text */
    inlined.reserve(d->images_count);
    std::unordered_map<const cgltf_image*, const std::vector<uint8_t>*> inlineOf;
    auto tex = [&](const cgltf_texture_view& v, int channel, const float* mul) -> const ModelTex* {
        if (!v.texture || !v.texture->image) return nullptr;
        const cgltf_image* im = v.texture->image;
        std::string key = std::to_string(im - d->images) + "/" + std::to_string(channel);
        if (mul) for (int i = 0; i < 3; ++i) key += "/" + std::to_string(mul[i]);
        auto& slot = texs[key];
        if (slot) return slot.get();
        slot = std::make_unique<ModelTex>();
        slot->channel = channel;
        if (mul) std::copy(mul, mul + 3, slot->mul);
        std::string uri = gltf_uri(im->uri);
        slot->name = im->name ? im->name : fbx_base_name(uri);
        if (im->buffer_view) {
            slot->data = cgltf_buffer_view_data(im->buffer_view);
            slot->size = im->buffer_view->size;
        } else if (uri.compare(0, 5, "data:") == 0) {
            auto& got = inlineOf[im];
            if (!got) {
                size_t at = uri.find(',');
                std::string b64 = at == std::string::npos ? "" : uri.substr(at + 1);
                size_t n = b64.size() / 4 * 3;
                while (!b64.empty() && b64.back() == '=') { b64.pop_back(); --n; }
                cgltf_options o = {};
                void* data = nullptr;
                inlined.emplace_back();
                if (n && cgltf_load_buffer_base64(&o, n, b64.c_str(), &data) == cgltf_result_success) {
                    inlined.back().assign((uint8_t*)data, (uint8_t*)data + n);
                    std::free(data);
                }
                got = &inlined.back();
            }
            slot->data = got->data();
            slot->size = got->size();
        } else {
            std::error_code ec;
            fs::path f = fs::path(path).parent_path() / uri;
            if (!uri.empty() && fs::exists(f, ec)) slot->file = f.string();
            else slot->file = fbx_find_in(f.parent_path(), fbx_base_name(uri));
        }
        if (slot->size || !slot->file.empty()) slot->key = key;
        return slot.get();
    };
    auto look_for = [&](const cgltf_material* mat) {
        auto it = lookOf.find(mat);
        if (it != lookOf.end()) return it->second;
        FbxLook k;
        if (mat) {
            const float* c = mat->pbr_metallic_roughness.base_color_factor;
            const cgltf_texture_view* base = &mat->pbr_metallic_roughness.base_color_texture;
            if (!mat->has_pbr_metallic_roughness && mat->has_pbr_specular_glossiness) {
                c = mat->pbr_specular_glossiness.diffuse_factor;
                base = &mat->pbr_specular_glossiness.diffuse_texture;
            }
            for (int i = 0; i < 3; ++i) k.plain[0][i] = look_srgb(c[i]);
            k.colored = true;
            const float mul[3] = { k.plain[0][0] / 255.f, k.plain[0][1] / 255.f, k.plain[0][2] / 255.f };
            k.tex[0] = tex(*base, -1, mul);
            k.tex[1] = tex(mat->normal_texture, -1, nullptr);
            k.tex[2] = tex(mat->pbr_metallic_roughness.metallic_roughness_texture, 1, nullptr);
            k.tex[3] = tex(mat->pbr_metallic_roughness.metallic_roughness_texture, 2, nullptr);
        }
        int at = -1;
        for (size_t i = 0; i < looks.size() && at < 0; ++i)
            if (std::equal(k.tex, k.tex + 4, looks[i].tex) && k.colored == looks[i].colored
                && std::equal(k.plain[0], k.plain[0] + 3, looks[i].plain[0])) at = (int)i;
        if (at < 0) { at = (int)looks.size(); looks.push_back(k); }
        return lookOf[mat] = at;
    };

    /* ---- shapes ---- */
    std::vector<V3> raw;
    std::vector<FbxCorner> corners;
    std::vector<int> triLook;
    std::function<void(const cgltf_node*)> walk = [&](const cgltf_node* node) {
        const int self = place[(size_t)(node - d->nodes)];
        const cgltf_mesh* mesh = node->mesh;
        for (cgltf_size pi = 0; mesh && pi < mesh->primitives_count; ++pi) {
            const cgltf_primitive& p = mesh->primitives[pi];
            const cgltf_accessor *P = nullptr, *N = nullptr, *J = nullptr, *W = nullptr;
            const cgltf_texture_view* view = nullptr;
            if (p.material) {
                view = &p.material->pbr_metallic_roughness.base_color_texture;
                if (!view->texture) view = &p.material->normal_texture;
            }
            const int uvSet = view && view->texture ? (view->has_transform && view->transform.has_texcoord ? view->transform.texcoord : view->texcoord) : 0;
            const cgltf_accessor* T = nullptr;
            for (cgltf_size i = 0; i < p.attributes_count; ++i) {
                const cgltf_attribute& a = p.attributes[i];
                if (a.type == cgltf_attribute_type_position) P = a.data;
                else if (a.type == cgltf_attribute_type_normal) N = a.data;
                else if (a.type == cgltf_attribute_type_texcoord && a.index == uvSet) T = a.data;
                else if (a.type == cgltf_attribute_type_joints && a.index == 0) J = a.data;
                else if (a.type == cgltf_attribute_type_weights && a.index == 0) W = a.data;
            }
            if (!P || P->count < 3) continue;
            if (p.type != cgltf_primitive_type_triangles && p.type != cgltf_primitive_type_triangle_strip && p.type != cgltf_primitive_type_triangle_fan) continue;
            const cgltf_skin* skin = J && W ? node->skin : nullptr;
            const Mat toBind = skin ? Mat{} : world[(size_t)self];
            std::vector<int> joint;
            if (skin) {
                for (cgltf_size j = 0; j < skin->joints_count; ++j) {
                    float mm[16];
                    Mat inv;
                    if (skin->inverse_bind_matrices && cgltf_accessor_read_float(skin->inverse_bind_matrices, j, mm, 16)) inv = gltf_mat(mm);
                    joint.push_back(rig_joint(*rig, place[(size_t)(skin->joints[j] - d->nodes)], inv));
                }
            } else joint.push_back(rig_joint(*rig, self, m_inv(toBind)));
            const int first = (int)raw.size();
            std::vector<std::pair<int, float>> in;
            for (cgltf_size v = 0; v < P->count; ++v) {
                float q[4] = {};
                cgltf_accessor_read_float(P, v, q, 3);
                in.clear();
                if (skin) {
                    cgltf_uint ji[4] = {};
                    float wi[4] = {};
                    cgltf_accessor_read_uint(J, v, ji, 4);
                    cgltf_accessor_read_float(W, v, wi, 4);
                    for (int k = 0; k < 4; ++k) if (wi[k] > 0 && ji[k] < joint.size()) in.push_back({ joint[ji[k]], wi[k] });
                }
                if (in.empty()) in.push_back({ joint[0], 1.f });
                const V3 b = m_point(toBind, v3(q[0], q[1], q[2]));
                rig->bind.push_back(b);
                rig->jo.emplace_back();
                rig->we.emplace_back();
                rig_weigh(in, rig->jo.back(), rig->we.back());
                V3 at = v3(0, 0, 0);
                for (int k = 0; k < 4; ++k) {
                    if (rig->we.back()[(size_t)k] <= 0) continue;
                    const RigJoint& jt = rig->joints[rig->jo.back()[(size_t)k]];
                    at = at + m_point(world[(size_t)jt.node], m_point(jt.inv, b)) * rig->we.back()[(size_t)k];
                }
                raw.push_back(at);
            }
            const bool flip = !skin && m_det(toBind) < 0;
            const int look = look_for(p.material);
            const size_t n = p.indices ? p.indices->count : P->count;
            auto corner = [&](size_t i) {
                size_t v = p.indices ? cgltf_accessor_read_index(p.indices, i) : i;
                if (v >= P->count) v = 0;
                FbxCorner k{};
                k.at = first + (int)v;
                float q[3] = {};
                if (N && cgltf_accessor_read_float(N, v, q, 3)) {
                    k.bn = m_normal(toBind, v3(q[0], q[1], q[2]));
                    const size_t at = (size_t)k.at;
                    for (int s = 0; s < 4; ++s) {
                        if (rig->we[at][(size_t)s] <= 0) continue;
                        const RigJoint& jt = rig->joints[rig->jo[at][(size_t)s]];
                        k.n = k.n + norm(m_normal(m_mul(world[(size_t)jt.node], jt.inv), k.bn)) * rig->we[at][(size_t)s];
                    }
                }
                if (T && cgltf_accessor_read_float(T, v, q, 2)) {
                    if (view && view->has_transform) {
                        const cgltf_texture_transform& x = view->transform;
                        const float a = q[0] * x.scale[0], b = q[1] * x.scale[1], c = std::cos(x.rotation), s = std::sin(x.rotation);
                        q[0] = a * c + b * s + x.offset[0];
                        q[1] = b * c - a * s + x.offset[1];
                    }
                    k.u = std::isfinite(q[0]) ? q[0] : 0.f;
                    k.v = std::isfinite(q[1]) ? 1.f - q[1] : 0.f;
                }
                return k;
            };
            const bool strip = p.type == cgltf_primitive_type_triangle_strip, fan = p.type == cgltf_primitive_type_triangle_fan;
            for (size_t t = 0; t + 2 < n; t += strip || fan ? 1 : 3) {
                size_t i[3] = { fan ? 0 : t, t + 1, t + 2 };
                if ((strip && (t & 1)) != flip) std::swap(i[1], i[2]);
                for (size_t c : i) corners.push_back(corner(c));
                triLook.push_back(look);
            }
        }
        for (cgltf_size i = 0; i < node->children_count; ++i) walk(node->children[i]);
    };
    const cgltf_scene* sc = d->scene ? d->scene : d->scenes_count ? &d->scenes[0] : nullptr;
    if (sc) for (cgltf_size i = 0; i < sc->nodes_count; ++i) walk(sc->nodes[i]);
    else for (cgltf_size i = 0; i < d->nodes_count; ++i) if (!d->nodes[i].parent) walk(&d->nodes[i]);
    if (rig->clips.empty() && !d->skins_count) rig.reset();
    model_lay_out(path, m, raw, corners, triLook, looks, rig);
}
