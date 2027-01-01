/* Vertex lighting (fb_vertex): the look of older 3D games. Light is worked out
   at the corners of each triangle and blended across it, instead of at every
   pixel. Included by filament_bridge.cpp inside its anonymous namespace.

   The lit materials have a second version for this, made from the same parts
   with ES_VERTEX on. Its vertex stage (kVertexLight) adds up the sky, bounce
   light and every lamp. The sun's share goes along on its own, as the sun's
   shadow, the clouds and the water still belong to the pixel. Filament calls
   surfaceShading for each light: there the sun is added with its shadow, and
   what a lamp's shadow takes away is taken off again (ES_VERTEX in
   kContactShader). So shadows look as they always do, if the game has them.
   Normal and height maps, reflections and ambient occlusion are left out.

   A wall of two triangles has only four corners, and a lamp in the middle of
   it would light none of them. So boxes and cylinders are drawn as a grid,
   with a corner at least every `cell` meters. */

constexpr int kVtxLamps = 32;    /* the nearest; at the same number in kVertexLight */
constexpr int kVtxShadows = 6;   /* of these, how many can have a shadow */

struct VtxLamp { float3 pos, dir, color; float radius, cosIn, cosOut; bool cast; };
struct VtxState {
    bool on = false;
    float cell = 1.f;
    bool tried = false;
    Material* mats[4] = {};                  /* plain, plain fading, mapped, mapped fading */
    Material* terrain = nullptr;
    std::vector<VtxLamp> lamps;              /* this frame's */
    std::vector<MaterialInstance*> mis;      /* this frame's: they get the lamps at the end */
    std::unordered_map<uint32_t, GpuMesh> shapes;
};
VtxState g_vtx;

const char* kVertexLight = R"GLSL(
#ifndef ES_VROUGH
#define ES_VROUGH materialParams.roughness
#endif
/* a: light for the surface's own color, and how squarely the sun hits it.
   b: shine, and the sun's shine. c, d: what each lamp with a shadow gave. */
void esVertexLight(highp vec3 sp, vec3 nrm, out vec4 a, out vec4 b, out vec4 c, out vec4 d) {
    a = vec4(0.0); b = vec4(0.0); c = vec4(0.0); d = vec4(0.0);
#if !defined(VARIANT_DEPTH)
    vec3 n = normalize(nrm);
    highp vec3 wp = (getUserWorldFromWorldMatrix() * vec4(sp, 1.0)).xyz;
    vec3 v = normalize(getWorldCameraPosition() - sp);
    float r2 = ES_VROUGH * ES_VROUGH;
    float shine = clamp(2.0 / max(r2 * r2, 1e-3) - 2.0, 2.0, 64.0);
    float gain = (shine + 8.0) / 25.1327412;

    vec3 sky = max(frameUniforms.iblSH[0].rgb + frameUniforms.iblSH[1].rgb * n.y
                 + frameUniforms.iblSH[2].rgb * n.z + frameUniforms.iblSH[3].rgb * n.x, vec3(0.0))
             * frameUniforms.iblLuminance;
    if (ES_GI) {
        vec3 E; float open;
        if (giLight(wp, n, E, open)) sky = sky * open + E;
    }
    a.rgb = sky;

    vec3 L = frameUniforms.lightDirection;
    a.w = max(dot(n, L), 0.0);
    b.w = gain * pow(max(dot(n, normalize(L + v)), 0.0), shine) * a.w;
    for (int i = 0; i < CONFIG_MAX_EXTRA_DIRECTIONAL_LIGHTS; ++i) {
        if (i >= frameUniforms.extraLightCount) break;
        vec3 l = frameUniforms.extraLightDirection[i].xyz;
        vec3 I = frameUniforms.extraLightColorIntensity[i].rgb * frameUniforms.extraLightColorIntensity[i].w;
        float nl = max(dot(n, l), 0.0);
        a.rgb += I * (nl * 0.31830989);
        b.rgb += I * (nl * gain * pow(max(dot(n, normalize(l + v)), 0.0), shine));
    }
    int count = int(materialParams.vtxInfo.x + 0.5);
    int casting = int(materialParams.vtxInfo.y + 0.5);
    for (int i = 0; i < 32; ++i) {
        if (i >= count) break;
        highp vec4 at = materialParams.vtxLamps[i * 3];
        vec4 col = materialParams.vtxLamps[i * 3 + 1];
        vec4 dir = materialParams.vtxLamps[i * 3 + 2];
        highp vec3 to = at.xyz - wp;
        highp float d2 = dot(to, to);
        float f = d2 * at.w;
        if (f >= 1.0) continue;
        vec3 l = to / sqrt(max(d2, 1e-6));
        float nl = dot(n, l);
        if (nl <= 0.0) continue;
        float s = 1.0 - f * f;
        float k = s * s / max(d2, 1e-4) * nl;
        if (col.w > 0.0) {   /* a cone */
            float cone = clamp((dot(-dir.xyz, l) - dir.w) * col.w, 0.0, 1.0);
            k *= cone * cone;
        }
        k *= getExposure();
        a.rgb += col.rgb * (k * 0.31830989);
        b.rgb += col.rgb * (k * gain * pow(max(dot(n, normalize(l + v)), 0.0), shine));
        if (i < casting) { if (i < 4) c[i] = k * 0.31830989; else d[i - 4] = k * 0.31830989; }
    }
#endif
}
)GLSL";

void vtx_params(filamat::MaterialBuilder& b) {
    b.parameter("vtxLamps", kVtxLamps * 3, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH);
    b.parameter("vtxInfo", backend::UniformType::FLOAT4);
}

void vtx_make() {
    const bool manyTex = A->engine->getActiveFeatureLevel() >= backend::FeatureLevel::FEATURE_LEVEL_3;
    const std::string shared = std::string("#define ES_VERTEX\n") + kCloudShader + kContactShader;
    const std::string plain = shared +
        "void material(inout MaterialInputs material) {"
        "  prepareMaterial(material);"
        "  material.baseColor = materialParams.baseColor;"
        "  material.roughness = materialParams.roughness;"
        "  material.metallic = materialParams.metallic;"
        "  material.emissive = vec4(materialParams.emissive.rgb, 0.0);"
        "  esWaterApply(material);"
        "  esVertexApply(material);"
        "}";
    const std::string mapped = (manyTex ? "" : "#define ES_CLOUD_MATH\n") + shared +
        "void material(inout MaterialInputs material) {"
        "  vec2 uv = getUV0() * max(materialParams.tile, 0.25);"
        "  prepareMaterial(material);"
        "  material.baseColor = texture(materialParams_albedo, uv) * materialParams.baseColor;"
        "  if (materialParams.pom.z > 0.5) material.baseColor.rgb *= texture(materialParams_aoMap, uv).r;"
        "  vec2 rmv = texture(materialParams_roughMetalMap, uv).rg;"
        "  material.roughness = rmv.x * materialParams.roughness;"
        "  material.metallic = rmv.y * materialParams.metallic;"
        "  material.emissive = vec4(materialParams.emissive.rgb * texture(materialParams_emissiveMap, uv).rgb, 0.0);"
        "  esWaterApply(material);"
        "  esVertexApply(material);"
        "}";
    const std::string vert = std::string(kGiLight) + kVertexLight +
        "void materialVertex(inout MaterialVertexInputs material) {"
        "  esVertexLight(material.worldPosition.xyz, material.worldNormal, material.vl0, material.vl1, material.vl2, material.vl3);"
        "}";
    static const char* names[4] = { "EyescireVertex", "EyescireVertexFade", "EyescireVertexTex", "EyescireVertexTexFade" };
    for (int i = 0; i < 4; ++i) {
        const bool fade = i & 1, tex = i >= 2;
        g_vtx.mats[i] = make_mat(names[i], Shading::LIT, fade ? BlendingMode::TRANSPARENT : BlendingMode::OPAQUE, !fade, true,
                                 VertexDomain::OBJECT, tex, tex, tex ? mapped.c_str() : plain.c_str(), vert.c_str(),
                                 false, backend::CullingMode::NONE, false, true);
    }
}

/* The material to use instead of a lit one, or null. */
Material* vtx_mat(bool textured, bool fade) {
    if (!g_vtx.on) return nullptr;
    if (!g_vtx.tried) { g_vtx.tried = true; vtx_make(); }
    return g_vtx.mats[(textured ? 2 : 0) + (fade ? 1 : 0)];
}

void vtx_add(MaterialInstance* mi) { g_vtx.mis.push_back(mi); }

void vtx_lamp(const VtxLamp& l) { if (g_vtx.on) g_vtx.lamps.push_back(l); }

void vtx_frame() {
    g_vtx.lamps.clear();
    g_vtx.mis.clear();
}

/* Everything is there now: hand out the lamps, those with a shadow first. */
void vtx_send() {
    if (g_vtx.mis.empty()) return;
    std::vector<VtxLamp>& L = g_vtx.lamps;
    const float3 eye{ (float)A->eye.x, (float)A->eye.y, (float)A->eye.z };
    auto gap = [&](const VtxLamp& l) { return length(l.pos - eye) - l.radius; };
    std::stable_sort(L.begin(), L.end(), [&](const VtxLamp& x, const VtxLamp& y) {
        return x.cast != y.cast ? x.cast : gap(x) < gap(y);
    });
    float4 v[kVtxLamps * 3] = {};
    int n = 0, cast = 0;
    for (const VtxLamp& l : L) {
        if (n == kVtxLamps) break;
        const bool cone = l.cosOut > -1.5f;
        v[n * 3] = float4{ l.pos, 1.f / (l.radius * l.radius) };
        v[n * 3 + 1] = float4{ l.color, cone ? 1.f / std::max(l.cosIn - l.cosOut, 1.f / 1024.f) : 0.f };
        v[n * 3 + 2] = float4{ l.dir, l.cosOut };
        if (l.cast && cast < kVtxShadows) ++cast;
        ++n;
    }
    for (MaterialInstance* mi : g_vtx.mis) {
        mi->setParameter("vtxLamps", v, kVtxLamps * 3);
        mi->setParameter("vtxInfo", float4{ (float)n, (float)cast, 0.f, 0.f });
    }
}

/* A box (kind 1) or cylinder (3) with enough corners for its size. Null: the
   plain one will do. */
const GpuMesh* vtx_shape(int kind, const mat4f& xf) {
    if (!g_vtx.on || (kind != 1 && kind != 3)) return nullptr;
    auto cuts = [&](float len, int most) {
        int n = 1;
        while (n < most && len / (float)n > g_vtx.cell) n *= 2;
        return n;
    };
    const float sx = length(xf[0].xyz), sy = length(xf[1].xyz), sz = length(xf[2].xyz);
    const int nx = kind == 1 ? cuts(sx, 64) : cuts(std::max(sx, sz) * 0.5f, 32), ny = cuts(sy, 64), nz = kind == 1 ? cuts(sz, 64) : 1;
    if (nx * ny * nz == 1) return nullptr;
    GpuMesh& m = g_vtx.shapes[(uint32_t)kind << 24 | (uint32_t)nx << 16 | (uint32_t)ny << 8 | (uint32_t)nz];
    if (m.vb) return &m;
    std::vector<float> p, n, uv;
    /* a grid over the four corners of a face: a to b in nu steps, a to d in nv */
    struct P { float v[8]; };
    auto face = [&](const P& a, const P& b, const P& c, const P& d, int nu, int nv) {
        auto at = [&](int i, int j) {
            const float s = (float)i / nu, t = (float)j / nv;
            P o;
            for (int k = 0; k < 8; ++k)
                o.v[k] = (a.v[k] * (1.f - s) + b.v[k] * s) * (1.f - t) + (d.v[k] * (1.f - s) + c.v[k] * s) * t;
            return o;
        };
        auto put = [&](const P& q) {
            p.insert(p.end(), q.v, q.v + 3);
            n.insert(n.end(), q.v + 3, q.v + 6);
            uv.insert(uv.end(), q.v + 6, q.v + 8);
        };
        for (int j = 0; j < nv; ++j)
            for (int i = 0; i < nu; ++i) {
                const P q[4] = { at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j + 1) };
                for (int k : { 0, 1, 2, 0, 2, 3 }) put(q[k]);
            }
    };
    if (kind == 1) {
        for (int f = 0; f < 6; ++f) {
            P q[4];
            for (int i = 0; i < 4; ++i) {
                const float* F = kBoxFace[f][i];
                const float* N = kBoxNormal[f];
                const float u = kBoxUv[i][0], v = kBoxUv[i][1];
                q[i] = P{ { F[0], F[1], F[2], N[0], N[1], N[2], f >= 4 ? v : u, f >= 4 ? u : v } };
            }
            auto along = [&](const P& a, const P& b) { return a.v[0] != b.v[0] ? nx : a.v[1] != b.v[1] ? ny : nz; };
            face(q[0], q[1], q[2], q[3], along(q[0], q[1]), along(q[0], q[3]));
        }
    } else {
        for (int i = 0; i < kCylSides; ++i) {
            const float a0 = (float)i / kCylSides * 6.2831853f, a1 = (float)(i + 1) / kCylSides * 6.2831853f;
            const float x0 = std::cos(a0), z0 = std::sin(a0), x1 = std::cos(a1), z1 = std::sin(a1);
            const float u0 = (float)i / kCylSides, u1 = (float)(i + 1) / kCylSides;
            face(P{ { x0 * .5f, .5f, z0 * .5f, x0, 0, z0, u0, 1 } }, P{ { x1 * .5f, .5f, z1 * .5f, x1, 0, z1, u1, 1 } },
                 P{ { x1 * .5f, -.5f, z1 * .5f, x1, 0, z1, u1, 0 } }, P{ { x0 * .5f, -.5f, z0 * .5f, x0, 0, z0, u0, 0 } }, 1, ny);
            for (int cap = 0; cap < 2; ++cap) {
                const float y = cap ? -.5f : .5f, ny1 = cap ? -1.f : 1.f;
                auto rim = [&](float x, float z, float r) { return P{ { x * r, y, z * r, 0, ny1, 0, x * r + .5f, z * r + .5f } }; };
                for (int k = 0; k < nx; ++k) {
                    const float r0 = .5f * k / nx, r1 = .5f * (k + 1) / nx;
                    if (cap) face(rim(x0, z0, r0), rim(x0, z0, r1), rim(x1, z1, r1), rim(x1, z1, r0), 1, 1);
                    else face(rim(x1, z1, r0), rim(x1, z1, r1), rim(x0, z0, r1), rim(x0, z0, r0), 1, 1);
                }
            }
        }
    }
    return cache_mesh(m, p.data(), n.data(), uv.data(), (int)p.size() / 3) ? &m : nullptr;
}

void vtx_shutdown() {
    for (auto& kv : g_vtx.shapes) destroy_mesh(kv.second);
    for (Material* m : g_vtx.mats) if (m) A->engine->destroy(m);
    if (g_vtx.terrain) A->engine->destroy(g_vtx.terrain);
    g_vtx = VtxState();
}
