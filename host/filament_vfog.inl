/* Volumetric fog and light beams (Filament).

   Filament has no volumetric lighting and no custom full-screen passes, so
   the fog is one see-through triangle right in front of the camera whose
   shader walks the pixel's ray from near to the fog's reach, in steps that
   grow with distance, and stops at the scene (the depth pass Filament keeps
   for contact shadows). At each step it asks the sun's shadow map whether
   the fog there is sunlit, which cuts the beams; lamps and spot lights (and
   the lights of glowing objects) glow round each one, and the sky adds an
   even glow (dimmed indoors, where Light Probe Volumes say how open a spot
   is). It used to be a stack of up to 64 full-screen layers, each lit like
   a wall: the same picture for many times the work.

   Density at a point: an even haze, ground fog that thins with height
   above the fog floor, fog volumes (boxes with soft edges and their own
   color), broken into drifting patches that move with the wind. */

constexpr int kFogMaxVol = 8;
constexpr int kFogMaxLamp = 16;

/* a point or spot light this frame, for the fog's glow */
struct FogLamp {
    float3 pos, dir, col;   /* col: color times candela */
    float radius, cosIn, cosOut;   /* cosOut -2: point light */
};
const int kFogSteps[3] = { 24, 40, 64 };   /* quality Low, Medium, High */

struct FogState {
    bool tried = false, ok = false;
    Material* mat = nullptr;
    GpuMesh screen;
    Texture* noise = nullptr;
    /* this frame's settings (fb_vfog) and volumes (fb_fog_volume) */
    float p[16] = {};
    bool on = false;
    float4 vol[kFogMaxVol * 4] = {};
    float edge[kFogMaxVol] = {};
    int volCount = 0;
    float amb[3] = { 0.4f, 0.42f, 0.45f };
    std::vector<FogLamp> lamps;
};
FogState g_fog;

const char* kFogVertex =
    "void materialVertex(inout MaterialVertexInputs material) {"
    "  vec3 P = getPosition().xyz;"
    "  float d = materialParams.slab.x;"
    /* a point on the pixel's ray, at the depth of the first step */
    "  vec4 vp = getViewFromClipMatrix() * vec4(P.xy, 0.5, 1.0);"
    "  vec3 dir = vp.xyz / vp.w;"
    "  vec3 v = dir * (d / max(-dir.z, 1e-4));"
    "  vec4 wp = getWorldFromViewMatrix() * vec4(v, 1.0);"
    "  material.worldPosition = wp;"
    "  vec3 sd = materialParams.sunDir.xyz;"
    "  material.worldNormal = dot(sd, sd) > 0.5 ? sd : vec3(0.0, 1.0, 0.0);"
    "\n#if defined(HAS_ATTRIBUTE_TANGENTS) && defined(MATERIAL_NEEDS_TBN)\n"
    "  vertex_worldTangent.xyz = normalize(cross(material.worldNormal, vec3(0.0, 1.0, 0.001)));\n"
    "#endif\n"
    "}";

const char* kFogFragment = R"GLSL(
/* value noise from a small tiling block of random bytes: one filtered read */
float fogNoise(vec3 p) {
    vec3 i = floor(p), f = p - i;
    f = f * f * (3.0 - 2.0 * f);
    return textureLod(materialParams_noise3, (i + f + 0.5) / 32.0, 0.0).r;
}

#if defined(VARIANT_HAS_SHADOWING) && !defined(VARIANT_DEPTH)
float ShadowSample_PCF_Hard(const mediump sampler2DArrayShadow map, const highp vec4 scissorNormalized,
        const uint layer, const highp vec4 shadowPosition);
float ShadowSample_VSM(const bool DIRECTIONAL, const highp sampler2DArray shadowMap,
        const highp vec4 scissorNormalized, const uint layer, const int index,
        const highp vec4 shadowPosition, const highp float zLight);
/* one read each: the walk along the ray softens the beams by itself */
float fogShadowRead(const mediump sampler2DArrayShadow map, int c, highp vec4 p) {
    return ShadowSample_PCF_Hard(map, shadowUniforms.shadows[c].scissorNormalized,
                                 shadowUniforms.shadows[c].evsm4_layer & 0xFFu, p);
}
float fogShadowRead(const highp sampler2DArray map, int c, highp vec4 p) {
    return ShadowSample_VSM(true, map, shadowUniforms.shadows[c].scissorNormalized,
                            shadowUniforms.shadows[c].evsm4_layer & 0xFFu, c, p, 0.0);
}
#endif

/* how much of the sun reaches the point p (Filament's world), d in front of the eye */
float fogSun(highp vec3 p, float d) {
#if defined(VARIANT_HAS_SHADOWING) && !defined(VARIANT_DEPTH)
    if ((frameUniforms.directionalShadows & 1) == 0) return 1.0;
    ivec4 g = ivec4(greaterThan(frameUniforms.cascadeSplits, vec4(-d)));
    int c = clamp(g.x + g.y + g.z + g.w, 0, (frameUniforms.cascades & 0xF) - 1);
    if ((frameUniforms.cascades & ((1 << c) << 8)) == 0) return 1.0;
    float v = fogShadowRead(sampler0_shadowMap, c, shadowUniforms.shadows[c].lightFromWorldMatrix * vec4(p, 1.0));
    highp vec2 q = frameUniforms.shadowFarAttenuationParams;   /* fade out before the shadow distance */
    return 1.0 - (1.0 - v) * clamp(q.x - d * d * q.y, 0.0, 1.0);
#else
    return 1.0;
#endif
}

/* Bounce light (rgb) and how open to the sky (a) the air is here: the grids
   giApply reads, but with filtered reads. Air has no side a wall could hide,
   and it is looked up all along the ray. */
vec4 fogBounce(highp vec3 wp, vec3 n) {
    int nv = int(materialParams.giCount + 0.5);
    vec4 basis = vec4(1.0, n.y, n.z, n.x);
    float left = 1.0;
    vec4 sum = vec4(0.0);
    vec3 size = vec3(textureSize(materialParams_gi, 0));
    for (int i = 0; i < 16; ++i) {
        if (i >= nv || left < 0.001) break;
        vec4 misc = materialParams.giVol[i * 5 + 4];
        if (misc.y < 0.5) continue;
        highp vec4 r0 = materialParams.giVol[i * 5];
        highp vec4 r1 = materialParams.giVol[i * 5 + 1];
        highp vec4 r2 = materialParams.giVol[i * 5 + 2];
        vec4 dims = materialParams.giVol[i * 5 + 3];
        bool fol = dims.x < 0.0;
        highp vec3 fc = vec3(0.0);
        if (fol) { fc = vec3(r0.y, r1.x, r2.x); r0.y = 0.0; r1.x = 0.0; r2.x = 0.0; dims.x = -dims.x; }
        highp vec4 p4 = vec4(wp, 1.0);
        highp vec3 q = vec3(dot(r0, p4), dot(r1, p4), dot(r2, p4));
        vec3 aq = fol ? abs(q - fc) / (1.0 - 1.6 / dims.xyz) : abs(q);
        float far = max(aq.x, max(aq.y, aq.z));
        if (far > 1.04) continue;
        float wv = left * (1.0 - (fol ? smoothstep(0.7, 1.0, far) : smoothstep(1.0, 1.04, far)));
        vec3 g = clamp((q * 0.5 + 0.5) * dims.xyz, vec3(0.5), dims.xyz - 0.5);
        g.z += floor(dims.w + 0.5);
        vec3 E = vec3(dot(textureLod(materialParams_gi, g / size, 0.0), basis),
                      dot(textureLod(materialParams_gi, (g + vec3(32.0, 0.0, 0.0)) / size, 0.0), basis),
                      dot(textureLod(materialParams_gi, (g + vec3(64.0, 0.0, 0.0)) / size, 0.0), basis));
        float open = clamp(dot(textureLod(materialParams_gi, (g + vec3(96.0, 0.0, 0.0)) / size, 0.0), basis), 0.0, 1.0);
        sum += vec4(max(E, vec3(0.0)) * misc.x, open) * wv;
        left -= wv;
    }
    return vec4(sum.rgb, sum.a + left);
}

/* The graphics card shades pixels in blocks of 2 x 2, and the slopes between
   them give their exact average (needs per-pixel slopes: GLSL 4.5). */
#if __VERSION__ >= 450
#define FOG_SHARE
vec4 fogQuad(vec4 v) {
    vec2 to = 0.5 - vec2(ivec2(gl_FragCoord.xy) & 1);
    v += dFdxFine(v) * to.x;
    return v + dFdyFine(v) * to.y;
}
#endif

void material(inout MaterialInputs material) {
    prepareMaterial(material);
    float tm = materialParams.misc.x;
    float nearD = materialParams.slab.x, reach = materialParams.slab.y;
    float steps = materialParams.slab.z;
    float least = 0.5;                       /* shortest step: finer ones right before the eye hold next to no fog */
    float phase = 0.5;                       /* where in its step a pixel looks */

    /* the pixel's ray, per meter of depth, and where the scene ends it */
    highp vec3 cam = getWorldCameraPosition();
    highp vec3 ray = (getWorldPosition() - cam) / nearD;
    highp vec3 ucam = getUserWorldPosition() - ray * nearD;   /* the two worlds differ by a shift */
    float rayLen = length(ray);
    vec3 V = ray / rayLen;
    float sceneD = 1e9;
#if !defined(VARIANT_DEPTH)
    highp vec2 suv = gl_FragCoord.xy * frameUniforms.resolution.zw;
    highp float zb = textureLod(sampler0_structure, uvToRenderTargetUV(suv), 0.0).r;
    if (zb < 0.99999) {
        highp mat4 pm = getViewFromClipMatrix();
        sceneD = -(zb * pm[2].z + pm[3].z) / max(zb * pm[2].w + pm[3].w, 1.0 / 16777216.0);
    }
#endif

    /* The four pixels of a block split the work: each takes a third of the
       steps, at depths between the others', and at the end they share the
       average. Where an edge runs through the block, each walks alone. */
#ifdef FOG_SHARE
    float endD = min(sceneD, reach);
    float midD = fogQuad(vec4(endD)).x;
    bool share = fogQuad(vec4(abs(endD - midD))).x < 0.03 * midD;
    if (share) {
        ivec2 px = ivec2(gl_FragCoord.xy) & 1;
        phase = (float((px.x ^ px.y) * 2 + px.y) + 0.5) * 0.25;
        steps *= 0.34;
        least = 1.5;
    }
#endif
    int N = int(steps + 0.5);
    float ratio = pow(reach / nearD, 1.0 / float(N));

    /* More light looking towards the sun (forward scattering): the forward
       lobe is scaled so the light scattered all round stays the same whatever
       the beams setting (6/18 + 1.5/6 = 0.583). Air scatters evenly into the
       whole sphere (1/4pi). */
    float bw = materialParams.sun.w;
    float cs = max(dot(V, materialParams.sun.xyz), 0.0);
    float beam = (1.0 + bw * (6.0 * pow(cs, 8.0) + 1.5 * pow(cs, 2.0))) / (1.0 + bw * 0.583);
    vec3 sunDir = materialParams.sunDir.xyz;
    bool sunOn = dot(sunDir, sunDir) > 0.5;
    vec3 sunC = sunOn ? frameUniforms.lightColorIntensity.rgb * (frameUniforms.lightColorIntensity.w * beam * 0.25 / 3.14159265) : vec3(0.0);
    float amb = getExposure() / 3.14159265;

    int nv = int(materialParams.misc.y + 0.5);
    int nl = int(materialParams.misc.w + 0.5);
    float patchy = materialParams.misc.z;
    highp vec3 drift = vec3(-materialParams.wind.x * materialParams.wind.w * 0.07, tm * 0.01,
                            -materialParams.wind.y * materialParams.wind.w * 0.07);
    float gh = max(materialParams.fogA.w, 0.05);

    vec3 S = vec3(0.0);
    float T = 1.0;
    vec4 air0 = vec4(0.0), air1 = vec4(0.0);   /* the probes' light at airD0 and airD1 */
    float airD0 = 0.0, airD1 = -1.0;
    float d = nearD;
    for (int i = 0; i < 64; ++i) {
        if (i >= N || d >= sceneD || T < 0.004) break;
        float dn = max(d * ratio, d + least);
        float segD = min(dn, sceneD) - d;
        float at = d + segD * phase;
        highp vec3 rel = ray * at;
        highp vec3 wp = ucam + rel;
        float camD = at * rayLen;
        d = dn;

        /* even haze, and ground fog that thins above the floor */
        float hgt = wp.y - materialParams.fogA.y;
        float ground = materialParams.fogA.z * exp(-max(hgt, 0.0) / gh - max(-hgt, 0.0) / max(gh * 0.5, 0.5));
        /* the air right round the eye can be clear */
        float dens = materialParams.fogA.x * (materialParams.slab.w > 0.0 ? smoothstep(0.15, 1.0, camD / materialParams.slab.w) : 1.0) + ground;
        vec3 col = materialParams.fogB.rgb * dens;
        /* fog volumes: rows 0..2 map the world into the box (-0.5..0.5), row 3
           is color and density; volEdge holds how soft each one's edge is */
        for (int k = 0; k < 8; ++k) {
            if (k >= nv) break;
            highp vec4 r0 = materialParams.vols[k * 4];
            highp vec4 r1 = materialParams.vols[k * 4 + 1];
            highp vec4 r2 = materialParams.vols[k * 4 + 2];
            vec3 l = vec3(dot(r0.xyz, wp) + r0.w, dot(r1.xyz, wp) + r1.w, dot(r2.xyz, wp) + r2.w);
            vec3 e = 0.5 - abs(l);
            float m = min(e.x, min(e.y, e.z));
            if (m <= 0.0) continue;
            vec4 c = materialParams.vols[k * 4 + 3];
            float w = smoothstep(0.0, max(materialParams.volEdge[k / 4][k % 4], 0.001), m) * c.w;
            dens += w; col += c.rgb * w;
        }
        if (dens <= 1e-5) continue;
        col /= dens;
        /* drifting patches */
        if (patchy > 0.0) {
            vec3 q = wp * 0.07 + drift;
            float n = fogNoise(q) * 0.62 + fogNoise(q * 2.7 + 9.1) * 0.38;
            dens *= mix(1.0, smoothstep(0.2, 0.8, n) * 2.0, patchy);
        }
        /* fades out at the reach, so it does not end in an edge */
        float ds = segD * rayLen * smoothstep(reach, reach * 0.7, camD);
        float a = 1.0 - exp(-dens * ds);
        if (a < 1e-5) continue;

        vec3 lit = vec3(0.0);
        if (sunOn) lit += sunC * fogSun(cam + rel, at);
        /* lamps and spots: glow round each one, brightest looking towards it
           (12/34 + 2/6 = 0.686 keeps the total), inside a spot's cone only */
        vec3 glow = vec3(0.0);
        for (int k = 0; k < 16; ++k) {
            if (k >= nl) break;
            vec4 l0 = materialParams.lamps[k * 3];
            vec3 L = l0.xyz - wp;
            float d2 = dot(L, L);
            float f = d2 / (l0.w * l0.w);
            if (f >= 1.0) continue;
            vec4 l1 = materialParams.lamps[k * 3 + 1];
            vec4 l2 = materialParams.lamps[k * 3 + 2];
            float win = 1.0 - f * f;
            float att = win * win / max(d2, 0.04 + 0.005 * l0.w * l0.w);   /* a soft core: a bare point would look like a ball */
            vec3 Lh = L * inversesqrt(max(d2, 1e-6));
            if (l2.w > -1.5) att *= smoothstep(l2.w, l1.w, dot(-Lh, l2.xyz));
            float cl = max(dot(V, Lh), 0.0);
            glow += l1.rgb * (att * (1.0 + bw * (12.0 * pow(cl, 16.0) + 2.0 * cl * cl)) / (1.0 + bw * 0.686));
        }
        /* the probes' light changes slowly along a ray: look it up at a few
           spots, each half again as far as the last, and blend between */
        if (airD1 < 0.0) { airD1 = camD; air1 = fogBounce(wp, shading_normal); }
        for (int k = 0; k < 4 && airD1 < camD; ++k) {
            airD0 = airD1; air0 = air1;
            airD1 = airD0 + max(1.0, airD0 * 0.5);
            air1 = fogBounce(ucam + V * min(airD1, sceneD * rayLen), shading_normal);
        }
        vec4 air = airD1 > airD0 ? mix(air0, air1, clamp((camD - airD0) / (airD1 - airD0), 0.0, 1.0)) : air1;
        lit += (materialParams.amb.rgb * air.a + glow * 0.5) * amb + air.rgb;

        S += (T * a * materialParams.fogB.w) * col * lit;
        T *= 1.0 - a;
    }
#ifdef FOG_SHARE
    if (share) { vec4 all = fogQuad(vec4(S, T)); S = all.rgb; T = all.a; }
#endif
    float alpha = 1.0 - T;
    if (alpha < 0.0005) discard;
    /* All the light is worked out above: Filament's own is shut off (black,
       fully occluded). It multiplies emissive by alpha; w 0 means the
       exposure is already in. */
    material.baseColor = vec4(0.0, 0.0, 0.0, alpha);
    material.roughness = 1.0;
    material.metallic = 0.0;
    material.reflectance = 0.0;
    material.specularFactor = 0.0;
    material.ambientOcclusion = 0.0;
    material.emissive = vec4(S / alpha, 0.0);
}
)GLSL";

/* 32 x 32 x 32 random bytes, tiling */
Texture* make_fog_noise() {
    auto* px = new std::vector<unsigned char>(32 * 32 * 32);
    uint32_t h = 0x9e3779b9u;
    for (unsigned char& c : *px) { h ^= h << 13; h ^= h >> 17; h ^= h << 5; c = (unsigned char)(h >> 24); }
    Texture* t = Texture::Builder().width(32).height(32).depth(32).levels(1)
        .sampler(Texture::Sampler::SAMPLER_3D).format(Texture::InternalFormat::R8).build(*A->engine);
    if (!t) { delete px; return nullptr; }
    t->setImage(*A->engine, 0, 0, 0, 0, 32, 32, 32,
        Texture::PixelBufferDescriptor(px->data(), px->size(), Texture::Format::R, Texture::Type::UBYTE, free_buf, px));
    return t;
}

Material* make_fog_mat() {
    filamat::MaterialBuilder b;
    b.name("EyescireFog")
        .shading(Shading::LIT)
        .blending(BlendingMode::TRANSPARENT)
        .culling(backend::CullingMode::NONE)
        .doubleSided(false)
        .depthWrite(false)
        .depthCulling(true)
        .vertexDomain(VertexDomain::OBJECT)
        .platform(kMatPlatform)
        .targetApi(filamat::MaterialBuilder::TargetApi::OPENGL)
        .optimization(kMatOptimize)
        .require(VertexAttribute::TANGENTS)
        /* no sky reflection off the fog: occlusion 0 shuts it off */
        .specularAmbientOcclusion(filamat::MaterialBuilder::SpecularAmbientOcclusion::SIMPLE)
        /* nor the view's distance fog: the scene behind already has it */
        .variantFilter((UserVariantFilterMask)UserVariantFilterBit::FOG)
        .parameter("slab", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("fogA", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("fogB", backend::UniformType::FLOAT4)
        .parameter("misc", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("wind", backend::UniformType::FLOAT4)
        .parameter("sun", backend::UniformType::FLOAT4)
        .parameter("sunDir", backend::UniformType::FLOAT4)
        .parameter("amb", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("lamps", kFogMaxLamp * 3, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("vols", kFogMaxVol * 4, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("volEdge", 2, backend::UniformType::FLOAT4)
        .parameter("noise3", backend::SamplerType::SAMPLER_3D)
        .parameter("gi", backend::SamplerType::SAMPLER_3D)
        .parameter("giVol", 80, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("giCount", backend::UniformType::FLOAT)
        .materialVertex(kFogVertex)
        .material(kFogFragment);
    if (A->engine->getActiveFeatureLevel() >= backend::FeatureLevel::FEATURE_LEVEL_3)
        b.featureLevel(backend::FeatureLevel::FEATURE_LEVEL_3);   /* GLSL 4.5: fogQuad */
    part_param(b, "ES_GI", "bounce");
    return build_package(b, "EyescireFog");
}

/* one triangle over the whole view */
bool fog_screen(GpuMesh& m) {
    std::vector<TreeVtx> v;
    quatf qf = mat3f::packTangentFrame(mat3f{ float3{ 1, 0, 0 }, float3{ 0, 1, 0 }, float3{ 0, 0, 1 } });
    const float cs[3][2] = { { -1.f, -1.f }, { 3.f, -1.f }, { -1.f, 3.f } };
    for (auto& c : cs) {
        TreeVtx t{};
        t.p[0] = c[0]; t.p[1] = c[1];
        t.q[0] = qf.x; t.q[1] = qf.y; t.q[2] = qf.z; t.q[3] = qf.w;
        v.push_back(t);
    }
    return upload_tree_mesh(m, v, { 0, 1, 2 });
}

bool fog_ready() {
    if (g_fog.tried) return g_fog.ok;
    g_fog.tried = true;
    g_fog.mat = make_fog_mat();
    g_fog.noise = make_fog_noise();
    g_fog.ok = g_fog.mat && g_fog.noise && fog_screen(g_fog.screen);
    if (!g_fog.ok) note("fog: material or mesh failed");
    return g_fog.ok;
}

void fog_shutdown() {
    destroy_mesh(g_fog.screen);
    if (g_fog.noise) A->engine->destroy(g_fog.noise);
    if (g_fog.mat) A->engine->destroy(g_fog.mat);
    g_fog = FogState();
}

/* Adds this frame's fog to the scene (main view only: layer 8). */
bool g_depthWanted = false;   /* depth_helper_emit: someone reads the depth pass this frame */

void fog_emit() {
    if (!g_fog.on || !fog_ready()) return;
    const float* p = g_fog.p;
    int q = std::clamp((int)std::lround(p[13]), 0, 2);
    GpuMesh& m = g_fog.screen;
    if (!m.vb) return;
    float reach = std::clamp(p[12], 10.f, A->camFar * 0.9f);
    float nearD = std::max(A->camNear * 4.f, 0.25f);
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - A->t0).count();
    float tm = (float)std::fmod(secs, 3600.0);
    MaterialInstance* mi = part_mi(g_fog.mat);
    mi->setParameter("slab", float4{ nearD, reach, (float)kFogSteps[q], std::max(p[14], 0.f) });
    /* p: 0 haze, 1 floor y, 2 ground fog, 3 ground height, 4..6 color,
       7 light, 8 beams, 9 patchy, 10 ambient, 11 haze added by weather */
    mi->setParameter("fogA", float4{ p[0] + p[11], p[1], p[2], p[3] });
    mi->setParameter("fogB", float4{ p[4], p[5], p[6], p[7] });
    /* lamps nearest the camera first */
    std::vector<FogLamp>& L = g_fog.lamps;
    float3 eye{ (float)A->eye.x, (float)A->eye.y, (float)A->eye.z };
    auto lampKey = [&](const FogLamp& l) { return length(l.pos - eye) - l.radius; };
    if ((int)L.size() > kFogMaxLamp)
        std::partial_sort(L.begin(), L.begin() + kFogMaxLamp, L.end(),
                          [&](const FogLamp& x, const FogLamp& y) { return lampKey(x) < lampKey(y); });
    int nl = std::min((int)L.size(), kFogMaxLamp);
    float4 lamps[kFogMaxLamp * 3] = {};
    for (int i = 0; i < nl; ++i) {
        lamps[i * 3] = float4{ L[i].pos, L[i].radius };
        lamps[i * 3 + 1] = float4{ L[i].col, L[i].cosIn };
        lamps[i * 3 + 2] = float4{ L[i].dir, L[i].cosOut };
    }
    mi->setParameter("lamps", lamps, kFogMaxLamp * 3);
    mi->setParameter("misc", float4{ tm, (float)g_fog.volCount, p[9], (float)nl });
    mi->setParameter("wind", float4{ A->windDir[0], A->windDir[1], A->windStr, (float)A->windFog });
    /* towards the sun: the reverse of the way its light travels */
    bool sun = A->sunCol[0] + A->sunCol[1] + A->sunCol[2] > 0.f;
    mi->setParameter("sun", float4{ -A->sunDir[0], -A->sunDir[1], -A->sunDir[2], sun ? p[8] : 0.f });
    mi->setParameter("sunDir", sun ? float4{ -A->sunDir[0], -A->sunDir[1], -A->sunDir[2], 0.f } : float4{});
    /* the sky's light as fb_ambient sets it: 32000/pi per unit of color */
    const float ambK = p[10] * 32000.f;
    mi->setParameter("amb", float4{ g_fog.amb[0] * ambK, g_fog.amb[1] * ambK, g_fog.amb[2] * ambK, 0.f });
    mi->setParameter("vols", g_fog.vol, kFogMaxVol * 4);
    float4 edges[2] = {};
    for (int i = 0; i < g_fog.volCount; ++i) edges[i / 4][i % 4] = g_fog.edge[i];
    mi->setParameter("volEdge", edges, 2);
    gi_bind(mi);
    TextureSampler lin(TextureSampler::MinFilter::LINEAR, TextureSampler::MagFilter::LINEAR, TextureSampler::WrapMode::CLAMP_TO_EDGE);
    mi->setParameter("gi", g_gi.atlas ? g_gi.atlas : g_gi.none, lin);
    TextureSampler rep(TextureSampler::MinFilter::LINEAR, TextureSampler::MagFilter::LINEAR, TextureSampler::WrapMode::REPEAT);
    mi->setParameter("noise3", g_fog.noise, rep);
    auto& em = utils::EntityManager::get();
    utils::Entity e = em.create();
    A->engine->getTransformManager().create(e, {}, mat4f());
    float3 c = eye;
    RenderableManager::Builder(1)
        .boundingBox({ c - float3{ reach, reach, reach }, c + float3{ reach, reach, reach } })
        .material(0, mi)
        .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, m.vb, m.ib, 0, m.count)
        .culling(false)
        .castShadows(false)
        .receiveShadows(true)
        .fog(false)   /* the material has no distance-fog variant; asking for it aborts */
        .lightChannel(0, false)   /* only the sun's fog channel lights it */
        .lightChannel(1, true)
        .screenSpaceContactShadows(true)   /* makes Filament bind its depth pass */
        .priority(7)
        .layerMask(0xFF, 8)
        .build(*A->engine, e);
    A->scene->addEntity(e);
    track_entity(e);
    A->mats.push_back(mi);
    g_depthWanted = true;
}

MaterialInstance* unlit_mi(int r, int g, int b, int a, int front);

/* Filament only hands materials its depth pass when a visible light uses
   contact shadows and a visible renderable asks for them. The fog and the
   lit materials' contact shadows read it. This light and a tiny clear box
   sit just in front of the camera on light channel 7, which nothing else
   uses, so they light and show nothing. Only that box asks for contact
   shadows: Filament can hand a light's contact flag to a shadowed lamp, and
   its own march speckles anything that asks. */
void depth_helper_emit() {
    if (!g_depthWanted) return;
    g_depthWanted = false;
    auto& em = utils::EntityManager::get();
    utils::Entity le = em.create();
    LightManager::ShadowOptions so;
    so.screenSpaceContactShadows = true;
    float3 c = (float3)A->camera->getPosition();
    float3 fwd = (float3)A->camera->getForwardVector();
    float nearD = std::max(A->camNear * 4.f, 0.25f);
    LightManager::Builder(LightManager::Type::POINT)
        .color(LinearColor{ 1, 1, 1 })
        .intensity(1e-4f)
        .position(c + fwd * (nearD * 2.f))
        .falloff(0.01f)
        .castShadows(false)
        .shadowOptions(so)
        .lightChannel(0, false)
        .lightChannel(7, true)
        .build(*A->engine, le);
    A->scene->addEntity(le);
    track_entity(le);
    if (!A->unit[1].vb) return;
    float3 bc = c + fwd * (nearD * 3.f);
    mat4f xf = mat4f::translation(bc) * mat4f::scaling(float3{ 0.001f, 0.001f, 0.001f });
    MaterialInstance* mi = unlit_mi(0, 0, 0, 0, 0);
    utils::Entity be = em.create();
    A->engine->getTransformManager().create(be, {}, xf);
    RenderableManager::Builder(1)
        .boundingBox({ { -1, -1, -1 }, { 1, 1, 1 } })
        .material(0, mi)
        .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, A->unit[1].vb, A->unit[1].ib, 0, A->unit[1].count)
        .culling(false)
        .castShadows(false)
        .receiveShadows(false)
        .lightChannel(0, false)
        .lightChannel(7, true)
        .screenSpaceContactShadows(true)
        .build(*A->engine, be);
    A->scene->addEntity(be);
    track_entity(be);
    A->mats.push_back(mi);
}

