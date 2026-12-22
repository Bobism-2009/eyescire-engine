/* Glass (Filament): a lit material that lets the scene through. Filament's
   screen-space refraction draws it after the opaque scene and reads that
   picture through it, bent by the surface (ior, thickness) and blurred by
   its roughness, so frosted glass shows a soft blur. On top go the usual
   reflections (SSR, probe or sky) with glass's 4% at head-on angles rising
   toward the edges, and sun highlights.

   The surface itself is bent here in world space, after prepareMaterial:
   frost (fine bumps), cracks (from a map over the pane: white lines that
   scatter light, with the glass tilted along them, and a crushed patch at
   the impact), rain on the glass (beads and drops running down when it
   rains and the glass is out in it), and the edge faces of a pane look
   green as real glass does through its thickness. */

const char* kGlassFrag = R"GLSL(
float esGlassN(highp vec2 q, uint s) {
    return esVNoise(fract(q / 6.0), 64, s) * 0.65 + esVNoise(fract(q / 1.7), 64, s + 1u) * 0.35;
}

void material(inout MaterialInputs material) {
    prepareMaterial(material);
    highp vec3 wp = getUserWorldPosition();
    vec4 lk = materialParams.look;     /* frost, bend, thickness (m), crack map on */
    vec4 tn = materialParams.tint;     /* linear color, how much it tints */
    highp vec3 N = shading_normal;
    vec3 Ng = getWorldGeometricNormalVector();
    vec3 up = abs(N.y) < 0.95 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 T = normalize(cross(up, N));
    vec3 B = cross(N, T);               /* up along a wall */
    highp vec2 fq = vec2(dot(wp, T), dot(wp, B));
    vec3 bend = vec3(0.0);
    float cr = 0.0, crush = 0.0, edge = 0.0;
    float drop = 0.0, rim = 0.0;   /* inside a raindrop, and its dark rim */

    highp mat4 cxf = materialParams.crackXf;
    vec3 rowU = vec3(cxf[0][0], cxf[1][0], cxf[2][0]);
    vec3 rowV = vec3(cxf[0][1], cxf[1][1], cxf[2][1]);
    vec3 rowN = vec3(cxf[0][2], cxf[1][2], cxf[2][2]);
    if (dot(rowN, rowN) > 0.0) {
        vec3 Pn = normalize(rowN);
        edge = 1.0 - smoothstep(0.35, 0.6, abs(dot(Ng, Pn)));
        if (lk.w > 0.5) {
            highp vec2 cu = (cxf * vec4(wp, 1.0)).xy;
            if (cu.x > 0.0 && cu.y > 0.0 && cu.x < 1.0 && cu.y < 1.0) {
                float s = 1.0 / 512.0;
                vec3 c0 = textureLod(materialParams_crackMap, cu, 0.0).rgb;
                float gx = textureLod(materialParams_crackMap, cu + vec2(s, 0.0), 0.0).r
                         - textureLod(materialParams_crackMap, cu - vec2(s, 0.0), 0.0).r;
                float gy = textureLod(materialParams_crackMap, cu + vec2(0.0, s), 0.0).r
                         - textureLod(materialParams_crackMap, cu - vec2(0.0, s), 0.0).r;
                cr = c0.r * (1.0 - edge);
                crush = c0.g * (1.0 - edge);
                vec3 U = normalize(rowU), V = normalize(rowV);
                bend += (U * gx + V * gy) * 1.6;
                /* the crushed patch: many tiny facets, each tilted its own way */
                float fa = c0.b * 6.2831853;
                bend += (U * cos(fa) + V * sin(fa)) * crush * 0.45;
            }
        }
    }

    /* frost: soft, broad waviness (the blur itself comes from roughness) */
    if (lk.x > 0.01) {
        highp vec2 q = fq * 6.0;
        float e = 0.08;
        float n0 = esGlassN(q, 41u);
        float nx = esGlassN(q + vec2(e, 0.0), 41u);
        float ny = esGlassN(q + vec2(0.0, e), 41u);
        bend += (T * (nx - n0) + B * (ny - n0)) / e * lk.x * 0.04;
    }

    /* rain on the glass, where it is out in the rain */
    vec4 w0 = materialParams.wthr[0];
    if ((w0.x > 0.02 || w0.z > 0.02) && edge < 0.5) {
        float open = 1.0 - esShelter(wp, N, 1);
        if (open > 0.02) {
            float wet = max(w0.x, w0.z) * open;
            /* beads that sit on it (cells in world units, faded out
               where a cell gets smaller than a few pixels) */
            for (int L = 0; L < 2; ++L) {
                highp vec2 q = fq * (L == 0 ? 4.0 : 7.5) + vec2(float(L) * 0.37, float(L) * 0.71);
                float px = max(length(dFdx(q)), length(dFdy(q)));
                float vis = 1.0 - smoothstep(0.12, 0.35, px);
                if (vis <= 0.0) continue;
                highp vec2 c = floor(q);
                vec2 f = vec2(q - c);
                uint h = esHash(uint(int(c.x) & 0xffff), uint(int(c.y) & 0xffff), uint(L) + 51u);
                if (float(h & 255u) / 255.0 > wet * (L == 0 ? 0.45 : 0.7)) continue;
                vec2 ctr = 0.3 + 0.4 * vec2(float((h >> 8) & 255u), float((h >> 16) & 255u)) / 255.0;
                float r = 0.08 + 0.2 * float((h >> 24) & 255u) / 255.0;
                vec2 d = f - ctr;
                d.y *= 0.85;   /* a bead sags a little */
                float dl = length(d);
                if (dl < r) {
                    float k = dl / r;
                    bend += (T * d.x + B * d.y) / r * (1.1 * (1.0 - k * k * 0.3)) * vis;
                    drop = max(drop, vis);
                    rim = max(rim, smoothstep(0.6, 1.0, k) * vis);
                }
            }
            /* drops running down a steep pane, each with a thin wet trail */
            float steep = 1.0 - smoothstep(0.5, 0.8, abs(N.y));
            if (steep > 0.0 && w0.z > 0.02) {
                highp float col = fq.x * 6.0;
                highp float ci = floor(col);
                float fx = float(col - ci) - 0.5;
                float px = max(length(dFdx(fq * 6.0)), length(dFdy(fq * 6.0)));
                float vis = 1.0 - smoothstep(0.08, 0.25, px);
                uint h = esHash(uint(int(ci) & 0xffff), 7u, 61u);
                if (vis > 0.0 && float(h & 255u) / 255.0 < w0.z * open * 0.7) {
                    float spd = 0.25 + 0.35 * float((h >> 8) & 255u) / 255.0;
                    highp float period = 3.0;
                    highp float y = fq.y + w0.w * spd + float((h >> 16) & 1023u) / 1023.0 * period;
                    float fy = float(mod(y, period));          /* 0 at the head, up the trail */
                    float wob = sin(float(fq.y) * 3.0 + float(ci) * 1.7) * 0.1;
                    float dx = fx - wob;
                    vec2 d = vec2(dx / 0.2, (fy - 0.045) / 0.05);
                    float dl = length(d);
                    if (dl < 1.0) {
                        bend += (T * d.x + B * d.y) * 1.0 * steep * vis;
                        drop = max(drop, vis * steep);
                        rim = max(rim, smoothstep(0.6, 1.0, dl) * vis * steep);
                    }
                    else if (fy < 0.9 && abs(dx) < 0.06)
                        bend += T * (dx / 0.06) * 0.25 * (1.0 - fy / 0.9) * steep * vis;
                }
            }
        }
    }

    float bl = dot(bend, bend);
    if (bl > 1e-8) {
        bend -= N * dot(bend, N);
        highp vec3 N2 = normalize(N + bend);
        shading_normal = N2;
        shading_reflected = reflect(-shading_view, N2);
        shading_NoV = clampNoV(dot(N2, shading_view));
    }
    vec3 col = mix(vec3(1.0), tn.rgb, tn.a);
    col *= mix(vec3(1.0), vec3(0.55, 0.8, 0.7), edge * 0.8);
    col = mix(col, vec3(0.9), max(cr * 0.6, crush * 0.4));
    /* frosted glass is a little milky: some light scatters back off it */
    col = mix(col, vec3(0.92), lk.x * 0.15);
    /* a drop's edge bends the light away: darker */
    col *= 1.0 - 0.45 * rim;
    material.baseColor = vec4(col, 1.0);
    material.metallic = 0.0;
    material.reflectance = 0.5;
    material.roughness = max(mix(0.03, 0.9, sqrt(lk.x)), max(cr * 0.35, crush * 0.3));
    material.transmission = 1.0 - clamp(cr * 0.75 + crush * 0.45 + edge * 0.3 + lk.x * 0.2 + rim * 0.35, 0.0, 0.9);
    material.ior = 1.0 + 0.5 * lk.y;
    /* a drop is a small lens: what is behind shifts inside it */
    material.thickness = lk.z * (0.25 + 2.5 * lk.y) + drop * 0.35;
    material.absorption = vec3(0.0);
}
)GLSL";

struct GlassTex { Texture* tex = nullptr; unsigned rev = 0xffffffffu; int n = 0; };

struct GlassState {
    bool tried = false, ok = false;
    Material* mat = nullptr;
    TextureSampler samp;
    std::unordered_map<int, GlassTex> crack;   /* by entity id */
};
GlassState g_glass;

bool glass_ready() {
    if (g_glass.tried) return g_glass.ok;
    g_glass.tried = true;
    std::string f = std::string(kCloudShader) + kGlassFrag;
    filamat::MaterialBuilder b;
    b.name("EyescireGlass")
        .shading(Shading::LIT)
        .blending(BlendingMode::OPAQUE)
        .refractionMode(filamat::MaterialBuilder::RefractionMode::SCREEN_SPACE)
        .refractionType(filamat::MaterialBuilder::RefractionType::SOLID)
        .reflectionMode(filamat::MaterialBuilder::ReflectionMode::SCREEN_SPACE)
        .culling(backend::CullingMode::NONE)
        .doubleSided(true)
        .depthWrite(true)
        .depthCulling(true)
        .vertexDomain(VertexDomain::OBJECT)
        .platform(filamat::MaterialBuilder::Platform::DESKTOP)
        .shadowFarAttenuation(true)
        .targetApi(filamat::MaterialBuilder::TargetApi::OPENGL)
        .optimization(filamat::MaterialBuilder::Optimization::NONE)
        .specularAmbientOcclusion(filamat::MaterialBuilder::SpecularAmbientOcclusion::SIMPLE)
        .parameter("look", backend::UniformType::FLOAT4)
        .parameter("tint", backend::UniformType::FLOAT4)
        .parameter("crackXf", backend::UniformType::MAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("crackMap", backend::SamplerType::SAMPLER_2D)
        .parameter("cloudA", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cloudB", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .material(f.c_str());
    water_params(b);
    filamat::Package pkg = b.build(A->engine->getJobSystem());
    if (pkg.isValid() && pkg.getSize() > 0)
        g_glass.mat = Material::Builder().package(pkg.getData(), pkg.getSize()).build(*A->engine);
    g_glass.samp = TextureSampler(TextureSampler::MinFilter::LINEAR, TextureSampler::MagFilter::LINEAR,
                                  TextureSampler::WrapMode::CLAMP_TO_EDGE);
    g_glass.ok = g_glass.mat != nullptr;
    if (!g_glass.ok) note("glass: material failed");
    return g_glass.ok;
}

void glass_shutdown() {
    if (!A || !A->engine) return;
    for (auto& kv : g_glass.crack) if (kv.second.tex) A->engine->destroy(kv.second.tex);
    if (g_glass.mat) A->engine->destroy(g_glass.mat);
    g_glass = GlassState();
}

/* the crack map of entity id: n x n RGB, sent again only when rev changes */
Texture* glass_crack_tex(int id, const unsigned char* rgb, int n, unsigned rev) {
    if (!rgb || n < 2) return nullptr;
    GlassTex& gt = g_glass.crack[id];
    if (gt.tex && gt.rev == rev && gt.n == n) return gt.tex;
    if (gt.tex && gt.n != n) { A->engine->destroy(gt.tex); gt.tex = nullptr; }
    if (!gt.tex) {
        gt.tex = Texture::Builder()
            .width((uint32_t)n).height((uint32_t)n).levels(1)
            .sampler(Texture::Sampler::SAMPLER_2D)
            .format(Texture::InternalFormat::RGBA8)
            .build(*A->engine);
        gt.n = n;
        if (!gt.tex) return nullptr;
    }
    gt.rev = rev;
    auto* bytes = new std::vector<unsigned char>((size_t)n * n * 4);
    for (size_t k = 0; k < (size_t)n * n; ++k) {
        (*bytes)[k * 4] = rgb[k * 3];
        (*bytes)[k * 4 + 1] = rgb[k * 3 + 1];
        (*bytes)[k * 4 + 2] = rgb[k * 3 + 2];
        (*bytes)[k * 4 + 3] = 255;
    }
    gt.tex->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(
        bytes->data(), bytes->size(), Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, bytes));
    return gt.tex;
}

/* fb_glass's body (the export is in filament_bridge.cpp, outside this
   file's unnamed namespace). */
void glass_submit(int id, int kind, const float* pos, const float* nrm, int count, const float* xform,
                  int r, int g, int b, const float* p, int np, const unsigned char* crack, int cn, unsigned rev) {
    if (!A || !A->engine || !glass_ready()) return;
    float v[21] = { 0.f, 0.4f, 0.3f, 0.01f };
    for (int i = 0; i < 21 && i < np && p; ++i) v[i] = p[i];
    VertexBuffer* vb = nullptr;
    IndexBuffer* ib = nullptr;
    uint32_t n = 0;
    bool keep = true, unit = false;
    if (kind >= 1 && kind <= 3) {
        if (!A->unit[kind].vb) return;
        vb = A->unit[kind].vb; ib = A->unit[kind].ib; n = A->unit[kind].count;
        unit = true;
    } else if (kind == 5) {
        if (!pos || !nrm || count < 3) return;
        GpuMesh& mesh = A->models[pos];
        if (!cache_mesh(mesh, pos, nrm, nullptr, count)) return;
        vb = mesh.vb; ib = mesh.ib; n = mesh.count;
    } else {
        if (!pos || !nrm || count < 3) return;
        std::vector<quatf> q;
        build_tangents(pos, nrm, nullptr, count, q);
        vb = make_vb(pos, q.data(), nullptr, count, false);
        ib = make_ib((uint32_t)count);
        if (!vb || !ib) {
            if (vb) A->engine->destroy(vb);
            if (ib) A->engine->destroy(ib);
            return;
        }
        n = (uint32_t)count;
        keep = false;
    }
    auto lin = [](int c) {
        float x = std::clamp(c, 0, 255) / 255.f;
        return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
    };
    MaterialInstance* mi = g_glass.mat->createInstance();
    /* look.w: whether the crack map is there */
    Texture* ct = (crack && cn >= 2 && v[20] > 0.5f) ? glass_crack_tex(id, crack, cn, rev) : nullptr;
    mi->setParameter("look", float4{ std::clamp(v[0], 0.f, 1.f), std::clamp(v[1], 0.f, 1.f),
                                     std::max(v[3], 0.001f), ct ? 1.f : 0.f });
    mi->setParameter("tint", float4{ lin(r), lin(g), lin(b), std::clamp(v[2], 0.f, 1.f) });
    mi->setParameter("crackXf", mat_from(v + 4));
    mi->setParameter("crackMap", ct ? ct : A->black, g_glass.samp);
    cloud_bind(mi);
    A->meshCull = unit;
    add_mesh(vb, ib, n, mat_from(xform), mi, 0, 4, keep, A->drawLayer);
    A->meshCull = false;
}
