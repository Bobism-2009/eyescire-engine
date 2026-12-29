/* Volumetric fog and light beams (Filament).

   Filament has no volumetric lighting and no custom full-screen passes, so
   the fog is a stack of slices facing the camera, from near to the fog's
   reach, spaced further apart with distance. Each slice is a transparent
   surface. Filament lights it with the sun as if it were a wall facing the
   sun, so the sun's shadow map cuts the sunlit fog into beams; lamps and
   spot lights (and the lights of glowing objects) are summed in the
   shader as glow round each one, and the sky adds an even glow (dimmed
   indoors, where Light Probe Volumes say how open a spot is). Scene
   depth (the depth pass Filament keeps for contact shadows) trims the
   last slice before a wall, so fog only fills the air between the camera
   and the scene and walls show no slice edges.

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
const int kFogSlices[3] = { 24, 40, 64 };   /* quality Low, Medium, High */

struct FogState {
    bool tried = false, ok = false;
    Material* mat = nullptr;
    GpuMesh slices[3];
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
    "  float nearD = materialParams.slab.x; float farD = materialParams.slab.y;"
    "  float N = materialParams.slab.z;"
    "  float d = nearD * pow(farD / nearD, P.z);"
    /* a point on the pixel's ray, moved out to view depth d */
    "  vec4 vp = getViewFromClipMatrix() * vec4(P.xy, 0.5, 1.0);"
    "  vec3 dir = vp.xyz / vp.w;"
    "  vec3 v = dir * (d / max(-dir.z, 1e-4));"
    "  vec4 wp = getWorldFromViewMatrix() * vec4(v, 1.0);"
    "  material.worldPosition = wp;"
    "  vec3 sd = materialParams.sunDir.xyz;"
    "  material.worldNormal = dot(sd, sd) > 0.5 ? sd : normalize(getWorldCameraPosition() - wp.xyz);"
    "\n#if defined(HAS_ATTRIBUTE_TANGENTS) && defined(MATERIAL_NEEDS_TBN)\n"
    "  vertex_worldTangent.xyz = normalize(cross(material.worldNormal, vec3(0.0, 1.0, 0.001)));\n"
    "#endif\n"
    /* how deep this slice is: up to the next one */
    "  float r = pow(farD / nearD, 1.0 / N);"
    "  material.vf = vec4(d * (r - 1.0), d, 0.0, 0.0);"
    "}";

const char* kFogFragment =
    "void material(inout MaterialInputs material) {"
    "  prepareMaterial(material);"
    "  highp vec3 wp = getUserWorldPosition();"
    "  float tm = materialParams.misc.x;"
    /* even haze, and ground fog that thins above the floor */
    "  float hgt = wp.y - materialParams.fogA.y;"
    "  float gh = max(materialParams.fogA.w, 0.05);"
    "  float ground = materialParams.fogA.z * exp(-max(hgt, 0.0) / gh - max(-hgt, 0.0) / max(gh * 0.5, 0.5));"
    "  float dens = materialParams.fogA.x + ground;"
    "  vec3 col = materialParams.fogB.rgb * dens;"
    /* fog volumes: rows 0..2 map the world into the box (-0.5..0.5), row 3
       is color and density; volEdge holds how soft each one's edge is */
    "  int nv = int(materialParams.misc.y + 0.5);"
    "  for (int i = 0; i < " "8" "; ++i) {"
    "    if (i >= nv) break;"
    "    vec4 r0 = materialParams.vols[i * 4]; vec4 r1 = materialParams.vols[i * 4 + 1];"
    "    vec4 r2 = materialParams.vols[i * 4 + 2]; vec4 c = materialParams.vols[i * 4 + 3];"
    "    vec3 l = vec3(dot(r0.xyz, wp) + r0.w, dot(r1.xyz, wp) + r1.w, dot(r2.xyz, wp) + r2.w);"
    "    vec3 e = 0.5 - abs(l);"
    "    float m = min(e.x, min(e.y, e.z));"
    "    if (m <= 0.0) continue;"
    "    float soft = max(materialParams.volEdge[i / 4][i % 4], 0.001);"
    "    float w = smoothstep(0.0, soft, m) * c.w;"
    "    dens += w; col += c.rgb * w;"
    "  }"
    "  if (dens <= 1e-5) discard;"
    "  col /= dens;"
    /* drifting patches */
    "  vec2 wd = materialParams.wind.xy;"
    "  float flow = tm * (0.15 + 1.6 * materialParams.wind.z);"
    "  vec3 q = wp * 0.07 - vec3(wd.x, 0.0, wd.y) * flow * 0.07 + vec3(0.0, tm * 0.01, 0.0);"
    "  float n = sNoise3(q) * 0.62 + sNoise3(q * 2.7 + 9.1) * 0.38;"
    "  float patchy = materialParams.misc.z;"
    "  dens *= mix(1.0, smoothstep(0.2, 0.8, n) * 2.0, patchy);"
    /* the slice's depth along this pixel's ray */
    "  float camD = distance(getWorldCameraPosition(), getWorldPosition());"
    "  float segD = variable_vf.x;"
    /* where the scene behind this pixel is (the depth pass Filament keeps
       for contact shadows), so the last slice before a wall only covers
       the air up to it. Without this every slice ends in a hard step where
       it meets the wall, which shows as stripes along walls seen edge-on. */
    /* Depth-only variants (with soft shadows Filament builds some for
       transparent materials too) have no depth-pass sampler; nothing there
       uses the fog anyway. */
    "\n#if defined(VARIANT_DEPTH)\n"
    "  highp float zb = 1.0;"
    "\n#else\n"
    "  highp vec2 suv = gl_FragCoord.xy * frameUniforms.resolution.zw;"
    "  highp float zb = textureLod(sampler0_structure, uvToRenderTargetUV(suv), 0.0).r;"
    "\n#endif\n"
    "  if (zb < 0.99999) {"
    "    highp mat4 pm = getViewFromClipMatrix();"
    "    highp float sz = -(zb * pm[2].z + pm[3].z) / max(zb * pm[2].w + pm[3].w, 1.0 / 16777216.0);"
    "    segD = clamp(sz - variable_vf.y, 0.0, segD);"
    "  }"
    "  float ds = segD * camD / max(variable_vf.y, 1e-3);"
    /* fade in over the first slices and out at the reach, so neither end
       shows as an edge */
    "  float reach = materialParams.slab.y;"
    "  ds *= smoothstep(reach, reach * 0.7, camD);"
    "  float a = 1.0 - exp(-dens * ds);"
    "  if (a < 0.0015) discard;"
    /* Sunlight. Filament's subsurface model never shadows the light it
       scatters, so the slice is lit as a plain surface instead, its normal
       aimed at the sun (see the vertex shader): the sun's shadow map then
       darkens fog in the shade of trees and walls, which is what draws the
       beams. More light looking towards the sun (forward scattering). */
    "  vec3 V = normalize(getWorldPosition() - getWorldCameraPosition());"
    "  float cs = max(dot(V, materialParams.sun.xyz), 0.0);"
    /* phase: the forward lobe is scaled so the light scattered all round
       stays the same whatever the beams setting (6/18 + 1.5/6 = 0.583) */
    "  float bw = materialParams.sun.w;"
    "  float beam = (1.0 + bw * (6.0 * pow(cs, 8.0) + 1.5 * pow(cs, 2.0))) / (1.0 + bw * 0.583);"
    "  vec3 alb = col * materialParams.fogB.w;"
    /* Filament lights the slice like a matte wall (1/pi); air scatters
       evenly into the whole sphere (1/4pi) */
    "  material.baseColor = vec4(alb * (beam * 0.25 * a), a);"
    "  material.roughness = 1.0;"
    "  material.metallic = 0.0;"
    "  material.reflectance = 0.0;"
    /* no shine at all: even with no reflectance Filament keeps a grazing
       sheen (f90), which summed over every slice turns into a pale veil
       that follows the sunlight */
    "  material.specularFactor = 0.0;"
    "  material.ambientOcclusion = 0.0;"
    /* lamps and spots, worked out here (their own light skips the fog):
       glow round each one, brightest looking towards it, and inside a
       spot's cone only */
    "  vec3 glow = vec3(0.0);"
    "  int nl = int(materialParams.misc.w + 0.5);"
    "  for (int i = 0; i < " "16" "; ++i) {"
    "    if (i >= nl) break;"
    "    vec4 l0 = materialParams.lamps[i * 3]; vec4 l1 = materialParams.lamps[i * 3 + 1];"
    "    vec4 l2 = materialParams.lamps[i * 3 + 2];"
    "    vec3 L = l0.xyz - wp;"
    "    float d2 = dot(L, L);"
    "    float f = d2 / (l0.w * l0.w);"
    "    float win = clamp(1.0 - f * f, 0.0, 1.0);"
    "    float att = win * win / max(d2, 0.04);"
    "    vec3 Lh = L * inversesqrt(max(d2, 1e-6));"
    "    if (l2.w > -1.5) att *= smoothstep(l2.w, l1.w, dot(-Lh, l2.xyz));"
    /* a tight forward lobe: the halo round a lamp you look at
       (normalised as for the sun: 12/34 + 2/6 = 0.686) */
    "    float cl = max(dot(V, Lh), 0.0);"
    "    float ph = (1.0 + bw * (12.0 * pow(cl, 16.0) + 2.0 * cl * cl)) / (1.0 + bw * 0.686);"
    "    glow += l1.rgb * (att * ph);"
    "  }"
    /* Sky light, dimmed indoors, plus bounce light: the probe volumes say
       how open to the sky this point is and what bounces round it (the
       same lookup lit surfaces use). Filament multiplies emissive by alpha;
       w 0 means already scaled by exposure, as giApply's light is. */
    "  MaterialInputs gm = material;"
    "  gm.baseColor = vec4(1.0); gm.metallic = 0.0; gm.emissive = vec4(0.0); gm.ambientOcclusion = 1.0;"
    "  giApply(gm);"
    "  vec3 lit = (materialParams.amb.rgb * gm.ambientOcclusion + glow * 0.5) * (getExposure() / 3.14159265);"
    "  material.emissive = vec4(alb * (lit + gm.emissive.rgb), 0.0);"
    "}";

Material* make_fog_mat() {
    std::string f = std::string(kScatterNoise) + kGiShader + kFogFragment;
    filamat::MaterialBuilder b;
    b.name("EyescireFog")
        .shading(Shading::LIT)
        .blending(BlendingMode::TRANSPARENT)
        .culling(backend::CullingMode::NONE)
        .doubleSided(false)
        .depthWrite(false)
        .depthCulling(true)
        .vertexDomain(VertexDomain::OBJECT)
        .platform(filamat::MaterialBuilder::Platform::DESKTOP)
        .shadowFarAttenuation(true)   /* shadows fade out before the shadow distance */
        .targetApi(filamat::MaterialBuilder::TargetApi::OPENGL)
        .optimization(filamat::MaterialBuilder::Optimization::NONE)
        .require(VertexAttribute::TANGENTS)
        /* no sky reflection off the slices: Filament's ambient specular is
           not zero even with no reflectance, and summed over every slice it
           turns into a pale veil. Occlusion 0 shuts it off. */
        .specularAmbientOcclusion(filamat::MaterialBuilder::SpecularAmbientOcclusion::SIMPLE)
        /* nor the view's distance fog: added to each slice it stacks up
           into a white veil (the scene behind already has it) */
        .variantFilter((UserVariantFilterMask)UserVariantFilterBit::FOG)
        .variable(filamat::MaterialBuilder::Variable::CUSTOM0, "vf")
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
        .parameter("gi", backend::SamplerType::SAMPLER_3D)
        .parameter("giVol", 80, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("giCount", backend::UniformType::FLOAT)
        .materialVertex(kFogVertex)
        .material(f.c_str());
    return build_package(b, "EyescireFog");
}

/* One quad per slice, far ones first so they blend back to front. Each
   corner is (x, y) on screen and z = how far through the stack (0..1). */
bool fog_slices(GpuMesh& m, int n) {
    std::vector<TreeVtx> v;
    std::vector<uint32_t> ix;
    quatf qf = mat3f::packTangentFrame(mat3f{ float3{ 1, 0, 0 }, float3{ 0, 1, 0 }, float3{ 0, 0, 1 } });
    const float cs[4][2] = { { -1.02f, -1.02f }, { 1.02f, -1.02f }, { 1.02f, 1.02f }, { -1.02f, 1.02f } };
    for (int i = n - 1; i >= 0; --i) {
        uint32_t a = (uint32_t)v.size();
        for (auto& c : cs) {
            TreeVtx t{};
            t.p[0] = c[0]; t.p[1] = c[1]; t.p[2] = (float)i / n;
            t.q[0] = qf.x; t.q[1] = qf.y; t.q[2] = qf.z; t.q[3] = qf.w;
            v.push_back(t);
        }
        ix.insert(ix.end(), { a, a + 1, a + 2, a, a + 2, a + 3 });
    }
    return upload_tree_mesh(m, v, ix);
}

bool fog_ready() {
    if (g_fog.tried) return g_fog.ok;
    g_fog.tried = true;
    g_fog.mat = make_fog_mat();
    g_fog.ok = g_fog.mat != nullptr;
    for (int q = 0; q < 3 && g_fog.ok; ++q) g_fog.ok = fog_slices(g_fog.slices[q], kFogSlices[q]);
    if (!g_fog.ok) note("fog: material or slices failed");
    return g_fog.ok;
}

void fog_shutdown() {
    for (GpuMesh& m : g_fog.slices) destroy_mesh(m);
    if (g_fog.mat) A->engine->destroy(g_fog.mat);
    g_fog = FogState();
}

/* Adds this frame's fog to the scene (main view only: layer 8). */
bool g_depthWanted = false;   /* depth_helper_emit: someone reads the depth pass this frame */

void fog_emit() {
    if (!g_fog.on || !fog_ready()) return;
    const float* p = g_fog.p;
    int q = std::clamp((int)std::lround(p[13]), 0, 2);
    GpuMesh& m = g_fog.slices[q];
    if (!m.vb) return;
    float reach = std::clamp(p[12], 10.f, A->camFar * 0.9f);
    float nearD = std::max(A->camNear * 4.f, 0.25f);
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - A->t0).count();
    float tm = (float)std::fmod(secs, 3600.0);
    MaterialInstance* mi = g_fog.mat->createInstance();
    mi->setParameter("slab", float4{ nearD, reach, (float)kFogSlices[q], 0.f });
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
    mi->setParameter("wind", float4{ A->windDir[0], A->windDir[1], A->windStr, 0.f });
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

