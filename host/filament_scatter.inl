/* Grass and rocks scattered over a surface (fb_scatter). Included by
   filament_bridge.cpp inside its anonymous namespace.

   Grass: one patch of blades per 2 x 2 unit chunk, drawn with manual
   instancing. The processor picks the chunks in view, nearest first, and
   writes their places into a small texture; blades are shaped, coloured,
   blown by the wind and pushed aside entirely on the GPU. The blades of the
   patch are in a shuffled order, and a place this far away keeps only the
   first so many of them (gKeep), each a little wider. So the grass thins out
   blade by blade and no ring shows, and what is not there is not drawn.
   Under the blades lies the lawn: the same colour painted on the ground,
   which takes over where blades get smaller than a pixel. Terrains mix it
   into their own ground, other surfaces get a sheet of it.
   Everything is computed in the surface's own frame (x across, y up,
   z = -local y) and Filament applies the surface transform, so
   camera-relative world origins work.

   Rocks: a few generated stone meshes, placed on the CPU when the surface or
   its settings change, then drawn instanced from a float texture of
   transforms. */

/* A terrain under the surface lifts grass and rocks onto its ground
   (filament_terrain.inl, included later). */
struct TerrRec;
const TerrRec* terr_find(int id);
float terr_rec_h(const TerrRec& r, float u, float v);
Texture* terr_hmap_of(const TerrRec& r);
int terr_n_of(const TerrRec& r);
float terr_top_of(const TerrRec& r);
int terr_rev_of(const TerrRec& r);
Texture* g_scatterNoH = nullptr;   /* 1 x 1 R32F zero, for surfaces without a terrain */

constexpr float kChunk = 2.0f;            /* patch size, units; far chunks stretch it */
constexpr float kGrassFull = 9.0f;        /* every blade out to here */
constexpr float kGrassFar = 130.0f;       /* the last ones; beyond is only the lawn */
constexpr int kGrassBlades = 768;         /* in a full patch */
constexpr int kGrassListW = 256;          /* width of the chunk list texture */
constexpr int kRockVariants = 6;
constexpr int kRockMax = 6000;

/* Shared GLSL: hash and value noise. */
const char* kScatterNoise =
    "float sHash2(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }"
    "float sNoise2(vec2 p) {"
    "  vec2 i = floor(p); vec2 f = fract(p); f = f * f * (3.0 - 2.0 * f);"
    "  return mix(mix(sHash2(i), sHash2(i + vec2(1.0, 0.0)), f.x),"
    "             mix(sHash2(i + vec2(0.0, 1.0)), sHash2(i + vec2(1.0, 1.0)), f.x), f.y);"
    "}"
    "float sHash3(vec3 p) { return fract(sin(dot(p, vec3(127.1, 311.7, 74.7))) * 43758.5453); }"
    "float sNoise3(vec3 p) {"
    "  vec3 i = floor(p); vec3 f = fract(p); f = f * f * (3.0 - 2.0 * f);"
    "  float a = mix(mix(sHash3(i), sHash3(i + vec3(1,0,0)), f.x), mix(sHash3(i + vec3(0,1,0)), sHash3(i + vec3(1,1,0)), f.x), f.y);"
    "  float b = mix(mix(sHash3(i + vec3(0,0,1)), sHash3(i + vec3(1,0,1)), f.x), mix(sHash3(i + vec3(0,1,1)), sHash3(i + vec3(1,1,1)), f.x), f.y);"
    "  return mix(a, b, f.z);"
    "}";

/* The colour of grass seen from afar, for blades, the sheet and terrains.
   r: place on the surface from its middle; dry, flowers: 0..1. */
const char* kLawnShader =
    "float lHash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }"
    "float lNoise(vec2 p) {"
    "  vec2 i = floor(p); vec2 f = fract(p); f = f * f * (3.0 - 2.0 * f);"
    "  return mix(mix(lHash(i), lHash(i + vec2(1.0, 0.0)), f.x),"
    "             mix(lHash(i + vec2(0.0, 1.0)), lHash(i + vec2(1.0, 1.0)), f.x), f.y);"
    "}"
    "vec3 lawnColor(vec2 r, float dry, float flowers) {"
    /* turned against each other, or the noise's squares show from above */
    "  vec2 a = vec2(0.8 * r.x - 0.6 * r.y, 0.6 * r.x + 0.8 * r.y);"
    "  vec2 b = vec2(0.35 * r.x + 0.94 * r.y, 0.35 * r.y - 0.94 * r.x);"
    "  float hueN = lNoise(a * 0.075 + 17.0) * 0.45 + lNoise(b * 0.19 + 4.0) * 0.33 + lNoise(a * 0.47) * 0.22;"
    "  vec3 c = mix(vec3(0.070, 0.107, 0.030), vec3(0.090, 0.121, 0.034), smoothstep(0.2, 0.8, hueN));"
    "  c = mix(c, vec3(0.265, 0.20, 0.10), dry * 0.88);"
    "  c = mix(c, vec3(0.30, 0.30, 0.26), flowers * 0.08);"
    "  return c * mix(vec3(1.0), vec3(1.08, 1.0, 0.8), lNoise(b * 0.05) * 0.3) * (0.88 + 0.22 * lNoise(a * 0.021 + 3.0));"
    "}";
/* Tufts and shade in the lawn: each size of them fades before it is finer
   than a pixel. For fragment shaders. */
const char* kLawnDetail =
    "float lawnTufts(vec2 r) {"
    "  vec2 w = fwidth(r); float fw = max(w.x, w.y);"
    "  float d = 0.0;"
    "  d += (lNoise(r * 0.9 + 11.0) - 0.5) * 0.34 * (1.0 - smoothstep(0.2, 0.6, fw * 0.9));"
    "  d += (lNoise(vec2(0.6 * r.x + 0.8 * r.y, 0.6 * r.y - 0.8 * r.x) * 2.7 + 5.0) - 0.5) * 0.40 * (1.0 - smoothstep(0.25, 1.0, fw * 2.7));"
    "  d += (lNoise(r * 8.0) - 0.5) * 0.45 * (1.0 - smoothstep(0.25, 1.0, fw * 8.0));"
    "  return 0.95 + d;"
    "}";

/* key: the material's name; its options and code are fixed in this build */
Material* build_package(filamat::MaterialBuilder& b, const char* key) {
    return build_package_keyed(b, std::string("pkg|") + key);
}

Material* make_grass_mat() {
    std::string v = std::string(kScatterNoise) + kLawnShader +
        /* ground height under r (surface frame), bilinear from the terrain's heights */
        "float gH(vec2 r) {"
        "  if (materialParams.grassGround.y < 0.5) return 0.0;"
        "  vec2 q = r / materialParams.area.xy;"
        "  float N = materialParams.grassGround.x;"
        "  vec2 g = clamp(vec2(q.x, -q.y) * 0.5 + 0.5, 0.0, 1.0) * (N - 1.0);"
        "  ivec2 i = min(ivec2(floor(g)), ivec2(int(N) - 2));"
        "  vec2 f = g - vec2(i);"
        "  float a = texelFetch(materialParams_hmap, i, 0).r;"
        "  float b = texelFetch(materialParams_hmap, i + ivec2(1, 0), 0).r;"
        "  float c = texelFetch(materialParams_hmap, i + ivec2(0, 1), 0).r;"
        "  float d = texelFetch(materialParams_hmap, i + ivec2(1, 1), 0).r;"
        "  return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);"
        "}"
        "void materialVertex(inout MaterialVertexInputs material) {"
        "  vec3 P = getPosition().xyz;"
        "  vec4 c0 = getCustom0();"
        "  vec4 c1 = getCustom1();"
        "  float side = c0.x; float kind = c0.y; float yaw = c0.z; float r0 = c0.w;"
        "  float S = materialParams.grid.y;"
        "  int idx = getInstanceIndex() + int(materialParams.grid.x);"
        "  vec2 cell = texelFetch(materialParams_list, ivec2(idx & 255, idx >> 8), 0).rg;"
        /* Each chunk turns the patch a quarter turn or more so it does not tile. */
        "  float rot = floor(sHash2(cell * 1.37 + 5.1) * 4.0) * 1.5707963;"
        "  float cr = cos(rot); float sr = sin(rot);"
        "  vec2 lp = (P.xz - 1.0) * (S * 0.5);"
        "  lp = vec2(cr * lp.x - sr * lp.y, sr * lp.x + cr * lp.y);"
        "  yaw += rot;"
        "  vec2 root = cell * S + 0.5 * S + lp;"
        "  float t = P.y;"
        "  vec2 q = root / materialParams.area.xy;"
        "  float inside = materialParams.band.w > 0.5 ? step(dot(q, q), 1.0)"
        "                                           : step(abs(q.x), 1.0) * step(abs(q.y), 1.0);"
        "  float m = textureLod(materialParams_mask, vec2(q.x, -q.y) * 0.5 + 0.5, 0.0).r;"
        "  vec3 cam = materialParams.cam.xyz;"
        "  float gh = gH(root);"
        "  float db = length(vec3(root.x, gh, root.y) - cam);"
        /* c1.w: the blade's place in the order, + 2 when it can flower */
        "  float isH = step(1.5, c1.w); float rank = c1.w - 2.0 * isH;"
        "  float keep = min(1.0, pow(materialParams.band.x / max(db, 0.01), 1.2));"
        "  float full = keep * materialParams.grassLook.x * m * inside;"
        "  if (rank >= full || db >= materialParams.band.y) {"
        "    material.gcol = vec4(0.0);"
        "    material.worldPosition = getWorldFromModelMatrix() * vec4(root.x, gh, root.y, 1.0);"
        "    return;"
        "  }"
        /* the next to go is already short: nothing pops */
        "  float vis = clamp((full - rank) / (0.18 * full + 1e-4), 0.0, 1.0);"
        "  float isF = isH * step(c1.z, materialParams.grassLook.z);"
        "  float fade = 1.0 - smoothstep(materialParams.band.y * 0.5, materialParams.band.y, db);"
        "  float patchN = sNoise2(root * 0.06);"
        "  float H = materialParams.grassLook.y * (0.55 + 0.9 * c1.x) * (0.75 + 0.5 * patchN)"
        "          * mix(0.45, 1.0, m) * fade * vis * (1.0 + 0.4 * isF);"
        "  float pix = 2.0 * db / max(abs(getClipFromViewMatrix()[1][1]) * frameUniforms.resolution.y, 1.0);"
        /* fewer blades are wider ones, and none much thinner than a pixel */
        "  float W0 = materialParams.grassLook.y * 0.055;"
        "  float wide = clamp(max(min(pow(keep, -0.5), 2.0), 1.1 * pix / W0), 1.0, 6.0);"
        "  float W = W0 * wide * (0.6 + 0.8 * c1.y) * (1.0 - 0.55 * isF);"
        /* a blade that is not there must be a point: flat but still wide, its
           slivers light up lone pixels far outside the grass. Stubs that are
           fading in or out get thinner too, or they stand there as dots. */
        "  W *= clamp(H / max(materialParams.grassLook.y * 0.3, 1e-3), 0.0, 1.0);"
        /* Dark roots, pale tips, straw and flowers are detail for the near
           field: on a blade of a pixel or two they are only flecks, so far
           grass takes one color, the lawn's. */
        "  float farK = max(smoothstep(0.1, 0.45, pix / max(materialParams.grassLook.y * 0.11 * wide, 1e-4)), smoothstep(10.0, 48.0, db));"
        "  vec2 f = vec2(cos(yaw), sin(yaw));"
        "  vec2 s = vec2(-f.y, f.x);"
        "  float bend = (0.12 + 0.5 * c1.y) * (1.0 - 0.75 * isF);"
        /* Wind: slow gusts roll across the field, each blade flutters a little. */
        "  vec2 wd = materialParams.wind.xy; float ws = materialParams.wind.z;"
        "  float ph = dot(root, wd) * 0.3 - materialParams.grassGround.z;"
        "  float gust = 0.5 + 0.5 * sin(ph) * (0.6 + 0.4 * sin(ph * 0.43 + 2.1));"
        "  float flut = sin(materialParams.grassGround.w + r0 * 37.0);"
        "  vec2 L = f * bend + wd * ws * (0.15 + 0.85 * gust) * 1.1 + s * flut * ws * 0.12;"
        /* Things standing in the grass push it outward and flatten it. */
        "  float flatK = 0.0;"
        "  for (int i = 0; i < 8; ++i) {"
        "    if (float(i) >= materialParams.benderCount) break;"
        "    vec4 bd = materialParams.benders[i];"
        "    vec2 d = root - bd.xz;"
        "    float dl = length(d);"
        "    float near = (1.0 - smoothstep(bd.w * 0.85, bd.w * 1.5, dl))"
        "               * (1.0 - smoothstep(bd.w, bd.w + H * 1.5 + 0.3, bd.y - gh));"
        "    L += (d / max(dl, 1e-3)) * near * 1.3;"
        "    flatK = max(flatK, near);"
        "  }"
        "  float ll = length(L);"
        "  if (ll > 1.25) { L *= 1.25 / ll; ll = 1.25; }"
        "  H *= 1.0 - 0.5 * flatK;"
        /* on a terrain the ground has open sides: wide far blades stop short of them */
        "  if (materialParams.grassGround.y > 0.5) {"
        "    float edge = min(materialParams.area.x - abs(root.x), materialParams.area.y - abs(root.y));"
        "    H *= smoothstep(0.0, 0.35 * wide + 0.1, edge);"
        "  }"
        "  float lean = max(1.0 - 0.55 * ll * ll * t, 0.2);"
        "  vec3 lpos = vec3(root.x + L.x * H * t * t * 0.85, gh + H * t * sqrt(lean), root.y + L.y * H * t * t * 0.85);"
        "  vec3 dir = normalize(vec3(L.x * H * 1.7 * t + 1e-4, max(H, 1e-4) * lean, L.y * H * 1.7 * t));"
        "  vec3 sv = vec3(s.x, 0.0, s.y);"
        "  vec3 n;"
        "  if (kind < 0.5) {"
        "    lpos += sv * (W * side * pow(max(1.0 - t, 0.0), 0.75));"
        "    n = normalize(cross(sv, dir));"
        "    n = normalize(mix(n * sign(dot(n, vec3(0.0, 1.0, 0.0)) + 1e-4), vec3(0.0, 1.0, 0.0), 0.3) + sv * side * 0.3);"
        "  } else {"
        "    float a = side * 1.2566 + r0 * 6.283;"
        /* A small cup of petals, tipped toward where its stem leans; flowers
           are tiny, so they shrink away with distance instead of growing. */
        "    float rad = step(0.5, side) * materialParams.grassLook.y * 0.08 * (0.8 + 0.6 * c1.x) * isF * fade * vis"
        "              * (1.0 - smoothstep(22.0, 38.0, db)) * min(0.85 + 0.15 * wide, 1.3);"
        "    vec2 po = vec2(cos(a), sin(a)) * rad;"
        "    float tip = 0.55 + 0.3 * c1.y;"
        "    lpos += vec3(po.x, (side > 0.5 ? 0.3 * rad : -0.05 * rad) + dot(po, f) * tip + 0.002, po.y);"
        "    n = normalize(vec3(-tip * f.x, 1.0, -tip * f.y));"
        "  }"
        /* Colour: dark roots, lighter tips, a little variety per blade and
           across the field, some dry straw and flowers when asked. */
        "  float dry = step(fract(r0 * 13.37 + c1.x * 7.1), materialParams.grassLook.w);"
        "  float hueN = smoothstep(0.2, 0.8, sNoise2(root * 0.13 + 17.0));"
        "  vec3 cRoot = mix(vec3(0.028, 0.045, 0.018), vec3(0.08, 0.065, 0.035), dry);"
        "  vec3 cMid = mix(mix(vec3(0.06, 0.12, 0.04), vec3(0.09, 0.115, 0.04), hueN), vec3(0.27, 0.22, 0.11), dry);"
        "  vec3 cTip = mix(mix(vec3(0.13, 0.22, 0.07), vec3(0.21, 0.235, 0.085), hueN), vec3(0.46, 0.39, 0.21), dry);"
        "  cTip *= (0.75 + 0.4 * c1.y) * mix(vec3(1.0), vec3(1.08, 1.0, 0.8), patchN * 0.5);"
        "  vec3 col = mix(mix(cRoot, cMid, smoothstep(0.0, 0.45, t)), cTip, smoothstep(0.35, 1.0, t));"
        "  float fi = floor(fract(r0 * 7.31) * 4.0);"
        "  vec3 fc = fi < 0.5 ? vec3(0.52, 0.51, 0.43) : (fi < 1.5 ? vec3(0.80, 0.58, 0.07)"
        "          : (fi < 2.5 ? vec3(0.45, 0.18, 0.62) : vec3(0.30, 0.38, 0.85)));"
        "  if (kind > 0.5) col = side > 0.5 ? fc : vec3(0.55, 0.40, 0.06);"
        "  else if (isF > 0.5) col = mix(vec3(0.03, 0.06, 0.02), vec3(0.08, 0.15, 0.04), t);"
        "  float ao = kind > 0.5 ? 1.0 : mix(0.3, 1.0, smoothstep(0.0, 0.7, t));"
        "  vec3 cFar = lawnColor(root, materialParams.grassLook.w, materialParams.grassLook.z) * (0.86 + 0.28 * r0) * mix(0.8, 1.12, t);"
        "  col = mix(col, cFar, farK * (kind > 0.5 ? 0.4 : 0.96)); ao = mix(ao, 0.95, farK);"
        "  n = normalize(mix(n, vec3(0.0, 1.0, 0.0), 0.92 * farK));"
        "  material.gcol = vec4(col, ao);"
        "  material.worldPosition = getWorldFromModelMatrix() * vec4(lpos, 1.0);"
        "  material.worldNormal = normalize(getWorldFromModelNormalMatrix() * n);"
        "}";
    /* under a cloud's shadow the sun's share goes (an approximation: this
       shading model has no hook on the sun alone) */
    std::string f = std::string(kCloudShader) +
        "void material(inout MaterialInputs material) {"
        "  prepareMaterial(material);"
        "  float cs = 1.0; if (ES_CLOUDS) cs = esCloudShadow();"
        "  vec3 wt = esWaterFlat(vec3(0.0, 1.0, 0.0));"
        "  vec3 gc = esWeatherFlat(variable_gcol.rgb, vec3(0.0, 1.0, 0.0));"
        "  material.baseColor = vec4(gc * (0.5 + 0.5 * cs) * wt, 1.0);"
        "  material.roughness = 0.7;"
        "  material.ambientOcclusion = variable_gcol.a;"
        "  material.thickness = 0.45;"
        "  material.subsurfacePower = 6.0;"
        "  material.subsurfaceColor = gc * vec3(0.8, 0.95, 0.45) * cs * wt;"
        "}";
    filamat::MaterialBuilder b;
    b.name("EyescireGrass")
        .shading(Shading::SUBSURFACE)
        .blending(BlendingMode::OPAQUE)
        .culling(backend::CullingMode::NONE)
        .doubleSided(false)   /* no flip on back faces: blades keep their up-leaning normal, so the shadow test runs */
        .depthWrite(true)
        .depthCulling(true)
        .vertexDomain(VertexDomain::OBJECT)
        .instanced(true)
        .platform(kMatPlatform)
        .shadowFarAttenuation(true)   /* shadows fade out before the shadow distance */
        .targetApi(filamat::MaterialBuilder::TargetApi::OPENGL)
        .optimization(kMatOptimize)
        .require(VertexAttribute::TANGENTS)
        .require(VertexAttribute::CUSTOM0)
        .require(VertexAttribute::CUSTOM1)
        .variable(filamat::MaterialBuilder::Variable::CUSTOM0, "gcol")
        .parameter("mask", backend::SamplerType::SAMPLER_2D)
        .parameter("hmap", backend::SamplerType::SAMPLER_2D, backend::SamplerFormat::FLOAT,
                   filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("list", backend::SamplerType::SAMPLER_2D, backend::SamplerFormat::FLOAT,
                   filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("grassGround", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("grid", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cam", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("band", backend::UniformType::FLOAT4)
        .parameter("area", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("grassLook", backend::UniformType::FLOAT4)
        .parameter("wind", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("benders", 8, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("benderCount", backend::UniformType::FLOAT)
        .parameter("cloudA", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cloudB", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cloudN", backend::SamplerType::SAMPLER_2D)
        .parameter("water", 20, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("waterT", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("wthr", 4, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("rainOcc", backend::SamplerType::SAMPLER_2D)
        .materialVertex(v.c_str())
        .material(f.c_str());
    cloud_parts(b);
    return build_package(b, "EyescireGrass");
}

/* The lawn on a flat surface: a see-through sheet, darker and thinner near
   the camera, where it is the shade between the blades. */
Material* make_lawn_mat() {
    const char* v =
        "void materialVertex(inout MaterialVertexInputs material) {"
        "  material.lp = vec4(getPosition().xyz, 0.0);"
        "}";
    std::string f = std::string(kLawnShader) + kLawnDetail + kCloudShader +
        "void material(inout MaterialInputs material) {"
        "  prepareMaterial(material);"
        "  vec2 r = variable_lp.xz;"
        "  vec2 q = r / materialParams.area.xy;"
        "  float m = texture(materialParams_mask, vec2(q.x, -q.y) * 0.5 + 0.5).r;"
        "  if (materialParams.area.z > 0.5) m *= step(dot(q, q), 1.0);"
        "  float d = length(vec3(r.x, 0.0, r.y) - materialParams.cam.xyz);"
        "  float far = smoothstep(6.0, 50.0, d);"
        "  float cover = clamp(m * materialParams.grassLook.x * mix(2.2, 3.2, far), 0.0, 1.0) * mix(0.6, 1.0, far);"
        "  if (cover < 0.004) discard;"
        "  vec3 c = lawnColor(r, materialParams.grassLook.w, materialParams.grassLook.z) * mix(0.45, 1.0, far) * lawnTufts(r);"
        "  float cs = 1.0; if (ES_CLOUDS) cs = esCloudShadow();"
        "  vec3 wt = esWaterFlat(vec3(0.0, 1.0, 0.0));"
        "  c = esWeatherFlat(c, vec3(0.0, 1.0, 0.0));"
        "  material.baseColor = vec4(c * (0.5 + 0.5 * cs) * wt * cover, cover);"
        "  material.roughness = 0.7;"
        "  material.ambientOcclusion = mix(0.6, 0.95, far);"
        "  material.thickness = 0.45;"
        "  material.subsurfacePower = 6.0;"
        "  material.subsurfaceColor = c * vec3(0.8, 0.95, 0.45) * cs * wt;"
        "}";
    filamat::MaterialBuilder b;
    b.name("EyescireLawn")
        .shading(Shading::SUBSURFACE)
        .blending(BlendingMode::FADE)   /* its shine too goes where there is no grass */
        .culling(backend::CullingMode::NONE)
        .depthWrite(false)
        .depthCulling(true)
        .vertexDomain(VertexDomain::OBJECT)
        .platform(kMatPlatform)
        .shadowFarAttenuation(true)
        .targetApi(filamat::MaterialBuilder::TargetApi::OPENGL)
        .optimization(kMatOptimize)
        .require(VertexAttribute::TANGENTS)
        .variable(filamat::MaterialBuilder::Variable::CUSTOM0, "lp")
        .parameter("mask", backend::SamplerType::SAMPLER_2D)
        .parameter("cam", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("area", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("grassLook", backend::UniformType::FLOAT4)
        .parameter("cloudA", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cloudB", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cloudN", backend::SamplerType::SAMPLER_2D)
        .parameter("water", 20, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("waterT", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("wthr", 4, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("rainOcc", backend::SamplerType::SAMPLER_2D)
        .materialVertex(v)
        .material(f.c_str());
    cloud_parts(b);
    return build_package(b, "EyescireLawn");
}

Material* make_rock_mat() {
    const char* v =
        "void materialVertex(inout MaterialVertexInputs material) {"
        "  int i = getInstanceIndex() + int(materialParams.offset);"
        "  vec4 a = texelFetch(materialParams_data, ivec2(0, i), 0);"
        "  vec4 b = texelFetch(materialParams_data, ivec2(1, i), 0);"
        "  vec4 c = texelFetch(materialParams_data, ivec2(2, i), 0);"
        "  mat3 M = mat3(a.x, b.x, c.x, a.y, b.y, c.y, a.z, b.z, c.z);"
        "  vec3 p = getPosition().xyz;"
        "  vec3 lp = M * p + vec3(a.w, b.w, c.w);"
        "  mat3 NM = getWorldFromModelNormalMatrix();"
        "  vec3 mn = transpose(NM) * material.worldNormal;"
        "  vec3 nl = normalize(transpose(inverse(M)) * mn);"
        "  material.worldNormal = normalize(NM * nl);"
        "  material.worldPosition = getWorldFromModelMatrix() * vec4(lp, 1.0);"
        "  material.rp = vec4(p * 2.5 + vec3(float(i) * 3.17), fract(float(i) * 0.6180339));"
        "  material.rn = vec4(nl, 0.0);"
        "}";
    std::string f = std::string(kScatterNoise) + kCloudShader +
        "float rFbm(vec3 p) {"
        "  float s = 0.0; float a = 0.5;"
        "  for (int k = 0; k < 4; ++k) { s += a * sNoise3(p); p *= 2.07; a *= 0.5; }"
        "  return s;"
        "}"
        "void material(inout MaterialInputs material) {"
        "  prepareMaterial(material);"
        "  vec3 p = variable_rp.xyz;"
        "  float n = rFbm(p);"
        "  float fine = sNoise3(p * 6.0);"
        "  vec3 base = mix(vec3(0.045, 0.043, 0.04), vec3(0.19, 0.175, 0.155), smoothstep(0.25, 0.8, n));"
        "  base = mix(base, vec3(0.16, 0.12, 0.08), variable_rp.w * 0.5);"
        "  base *= 0.85 + 0.3 * fine;"
        "  float moss = smoothstep(0.45, 0.85, variable_rn.y) * smoothstep(0.45, 0.7, sNoise3(p * 1.3 + 7.0)) * 0.7;"
        "  base = mix(base, vec3(0.05, 0.08, 0.02), moss);"
        "  base = esWeatherFlat(base, normalize(variable_rn.xyz));"
        "  float cs = 1.0; if (ES_CLOUDS) cs = esCloudShadow();"
        "  material.baseColor = vec4(base * (0.5 + 0.5 * cs) * esWaterFlat(normalize(variable_rn.xyz)), 1.0);"
        "  material.roughness = mix(0.82, 0.95, moss);"
        "  material.metallic = 0.0;"
        "  material.reflectance = 0.35;"
        "}";
    filamat::MaterialBuilder b;
    b.name("EyescireRock")
        .shading(Shading::LIT)
        .blending(BlendingMode::OPAQUE)
        .culling(backend::CullingMode::BACK)
        .doubleSided(false)
        .depthWrite(true)
        .depthCulling(true)
        .vertexDomain(VertexDomain::OBJECT)
        .instanced(true)
        .platform(kMatPlatform)
        .shadowFarAttenuation(true)   /* shadows fade out before the shadow distance */
        .targetApi(filamat::MaterialBuilder::TargetApi::OPENGL)
        .optimization(kMatOptimize)
        .require(VertexAttribute::TANGENTS)
        .variable(filamat::MaterialBuilder::Variable::CUSTOM0, "rp")
        .variable(filamat::MaterialBuilder::Variable::CUSTOM1, "rn")
        .parameter("data", backend::SamplerType::SAMPLER_2D, backend::SamplerFormat::FLOAT,
                   filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("offset", backend::UniformType::FLOAT)
        .parameter("cloudA", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cloudB", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cloudN", backend::SamplerType::SAMPLER_2D)
        .parameter("water", 20, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("waterT", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("wthr", 4, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("rainOcc", backend::SamplerType::SAMPLER_2D)
        .materialVertex(v)
        .material(f.c_str());
    cloud_parts(b);
    return build_package(b, "EyescireRock");
}

/* Small deterministic random numbers. */
struct SRand {
    uint32_t s;
    explicit SRand(uint32_t seed) : s(seed * 2654435761u + 0x9E3779B9u) { if (!s) s = 1; }
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float f() { return (next() >> 8) * (1.0f / 16777216.0f); }
};

/* Indices of the first n blades of each patch. */
std::vector<uint32_t> g_grassEnd[3];

/* The same patch of blades three times, with fewer bends; the last also
   without flowers. The blades are in one shuffled order, so a blade keeps its
   place and look when its chunk changes detail. */
bool build_grass_lods() {
    const int kBlades = kGrassBlades;
    struct Blade { float x, z, yaw, r0, r1, r2, r3; int head; };
    std::vector<Blade> bl;
    SRand rng(1234);
    const int G = 28;
    for (int j = 0; j < G; ++j)
        for (int i = 0; i < G; ++i) {
            Blade b;
            b.x = (i + rng.f()) / G * kChunk;
            b.z = (j + rng.f()) / G * kChunk;
            b.yaw = rng.f() * 6.2831853f;
            b.r0 = rng.f(); b.r1 = rng.f(); b.r2 = rng.f(); b.r3 = rng.f();
            b.head = 0;
            bl.push_back(b);
        }
    for (int i = (int)bl.size() - 1; i > 0; --i) std::swap(bl[(size_t)i], bl[rng.next() % (uint32_t)(i + 1)]);
    bl.resize(kBlades);
    for (int i = 0; i < kBlades; ++i) bl[(size_t)i].head = (i % 5 == 0) ? 1 : 0;

    quatf q = mat3f::packTangentFrame(mat3f{ float3{ 1, 0, 0 }, float3{ 0, 0, -1 }, float3{ 0, 1, 0 } });
    const int segs[3] = { 5, 3, 1 };
    for (int lod = 0; lod < 3; ++lod) {
        struct GV { float p[3]; float q[4]; float c0[4]; float c1[4]; };
        std::vector<GV> vs;
        std::vector<uint32_t> ix;
        g_grassEnd[lod].assign(1, 0u);
        for (int bi = 0; bi < kBlades; ++bi) {
            const Blade& b = bl[(size_t)bi];
            auto put = [&](float t, float side, float kind) {
                GV g;
                g.p[0] = b.x; g.p[1] = t; g.p[2] = b.z;
                g.q[0] = q.x; g.q[1] = q.y; g.q[2] = q.z; g.q[3] = q.w;
                g.c0[0] = side; g.c0[1] = kind; g.c0[2] = b.yaw; g.c0[3] = b.r0;
                g.c1[0] = b.r1; g.c1[1] = b.r2; g.c1[2] = b.r3; g.c1[3] = (bi + 0.5f) / kBlades + (b.head ? 2.f : 0.f);
                vs.push_back(g);
                return (uint32_t)(vs.size() - 1);
            };
            int n = segs[lod];
            uint32_t first = 0;
            for (int k = 0; k < n; ++k) {
                float t = (float)k / n;
                uint32_t a = put(t, -1.f, 0.f);
                put(t, 1.f, 0.f);
                if (k == 0) first = a;
            }
            uint32_t tip = put(1.f, 0.f, 0.f);
            for (int k = 0; k < n; ++k) {
                uint32_t a = first + (uint32_t)(2 * k), c = a + 1;
                if (k + 1 < n) {
                    uint32_t a2 = a + 2, c2 = a + 3;
                    ix.insert(ix.end(), { a, c, a2, c, c2, a2 });
                } else {
                    ix.insert(ix.end(), { a, c, tip });
                }
            }
            if (b.head && lod < 2) {
                uint32_t ctr = put(1.f, 0.f, 1.f);
                for (int k = 1; k <= 5; ++k) put(1.f, (float)k, 1.f);
                for (int k = 0; k < 5; ++k) {
                    uint32_t p0 = ctr + 1 + (uint32_t)k, p1 = ctr + 1 + (uint32_t)((k + 1) % 5);
                    ix.insert(ix.end(), { ctr, p0, p1 });
                }
            }
            g_grassEnd[lod].push_back((uint32_t)ix.size());
        }
        auto* vheap = new std::vector<unsigned char>((unsigned char*)vs.data(), (unsigned char*)vs.data() + vs.size() * sizeof(GV));
        VertexBuffer* vb = VertexBuffer::Builder()
            .vertexCount((uint32_t)vs.size())
            .bufferCount(1)
            .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, sizeof(GV))
            .attribute(VertexAttribute::TANGENTS, 0, VertexBuffer::AttributeType::FLOAT4, 12, sizeof(GV))
            .attribute(VertexAttribute::CUSTOM0, 0, VertexBuffer::AttributeType::FLOAT4, 28, sizeof(GV))
            .attribute(VertexAttribute::CUSTOM1, 0, VertexBuffer::AttributeType::FLOAT4, 44, sizeof(GV))
            .build(*A->engine);
        if (!vb) { delete vheap; return false; }
        vb->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(vheap->data(), vheap->size(), free_buf, vheap));
        auto* iheap = new std::vector<unsigned char>((unsigned char*)ix.data(), (unsigned char*)ix.data() + ix.size() * 4);
        IndexBuffer* ib = IndexBuffer::Builder()
            .indexCount((uint32_t)ix.size())
            .bufferType(IndexBuffer::IndexType::UINT)
            .build(*A->engine);
        if (!ib) { delete iheap; A->engine->destroy(vb); return false; }
        ib->setBuffer(*A->engine, IndexBuffer::BufferDescriptor(iheap->data(), iheap->size(), free_buf, iheap));
        A->grassLod[lod].vb = vb;
        A->grassLod[lod].ib = ib;
        A->grassLod[lod].count = (uint32_t)ix.size();
    }
    return true;
}

/* Rough stones: a lumpy ball with a few flat chipped faces and a flattened
   bottom, lightly faceted. Radius about 1. */
bool build_rock_meshes() {
    std::vector<float3> P;
    std::vector<uint32_t> T;
    const float t = (1.f + std::sqrt(5.f)) * 0.5f;
    float3 v0[12] = { {-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t},
                      {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1} };
    for (auto& p : v0) P.push_back(normalize(p));
    uint32_t f0[60] = { 0,11,5, 0,5,1, 0,1,7, 0,7,10, 0,10,11, 1,5,9, 5,11,4, 11,10,2, 10,7,6, 7,1,8,
                        3,9,4, 3,4,2, 3,2,6, 3,6,8, 3,8,9, 4,9,5, 2,4,11, 6,2,10, 8,6,7, 9,8,1 };
    T.assign(f0, f0 + 60);
    for (int sub = 0; sub < 2; ++sub) {
        std::vector<uint32_t> nt;
        std::unordered_map<uint64_t, uint32_t> mid;
        auto midp = [&](uint32_t a, uint32_t b) {
            uint64_t k = a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
            auto it = mid.find(k);
            if (it != mid.end()) return it->second;
            P.push_back(normalize((P[a] + P[b]) * 0.5f));
            uint32_t id = (uint32_t)P.size() - 1;
            mid[k] = id;
            return id;
        };
        for (size_t i = 0; i < T.size(); i += 3) {
            uint32_t a = T[i], b = T[i + 1], c = T[i + 2];
            uint32_t ab = midp(a, b), bc = midp(b, c), ca = midp(c, a);
            nt.insert(nt.end(), { a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca });
        }
        T.swap(nt);
    }
    auto vnoise = [](float3 p, uint32_t seed) {
        float s = 0.f;
        float amp = 1.f;
        for (int o = 0; o < 3; ++o) {
            s += amp * std::sin(p.x * (1.7f + o) + seed * 0.37f) * std::sin(p.y * (2.1f + o * 1.3f) + seed * 1.1f)
                     * std::sin(p.z * (1.9f + o * 0.7f) + seed * 2.3f);
            amp *= 0.5f;
        }
        return s;
    };
    for (int v = 0; v < kRockVariants; ++v) {
        SRand rng(77u + (uint32_t)v * 13u);
        std::vector<float3> Q = P;
        int cuts = 5 + (int)(rng.f() * 4.f);
        std::vector<float3> cn;
        std::vector<float> cd;
        for (int c = 0; c < cuts; ++c) {
            float th = rng.f() * 6.2831853f, ph = std::acos(1.f - 1.6f * rng.f());
            cn.push_back(float3{ std::sin(ph) * std::cos(th), std::cos(ph), std::sin(ph) * std::sin(th) });
            cd.push_back(0.62f + rng.f() * 0.25f);
        }
        for (auto& p : Q) {
            float r = 1.f + 0.2f * vnoise(p, (uint32_t)v) ;
            p = p * r;
            for (size_t c = 0; c < cn.size(); ++c) {
                float d = dot(p, cn[c]);
                if (d > cd[c]) p = p - cn[c] * (d - cd[c]);
            }
            if (p.y < -0.4f) p.y = -0.4f + (p.y + 0.4f) * 0.25f;
        }
        std::vector<float3> vn(Q.size(), float3{ 0, 0, 0 });
        for (size_t i = 0; i < T.size(); i += 3) {
            float3 fn = cross(Q[T[i + 1]] - Q[T[i]], Q[T[i + 2]] - Q[T[i]]);
            vn[T[i]] += fn; vn[T[i + 1]] += fn; vn[T[i + 2]] += fn;
        }
        std::vector<float> pos, nrm, uv;
        for (size_t i = 0; i < T.size(); i += 3) {
            float3 fn = normalize(cross(Q[T[i + 1]] - Q[T[i]], Q[T[i + 2]] - Q[T[i]]));
            for (int k = 0; k < 3; ++k) {
                uint32_t id = T[i + (size_t)k];
                float3 n = normalize(normalize(vn[id]) * 0.55f + fn * 0.45f);
                pos.insert(pos.end(), { Q[id].x, Q[id].y, Q[id].z });
                nrm.insert(nrm.end(), { n.x, n.y, n.z });
                uv.insert(uv.end(), { std::atan2(Q[id].z, Q[id].x) * 0.159f + 0.5f, Q[id].y * 0.5f + 0.5f });
            }
        }
        if (!cache_mesh(A->rockMesh[v], pos.data(), nrm.data(), uv.data(), (int)(pos.size() / 3))) return false;
    }
    return true;
}

/* Adds one renderable drawn `instances` times (manual instancing). */
/* a layer only the main view shows: not in mirrors or probes */
constexpr int kLayerEye = 0x20;

void add_instanced(const GpuMesh& m, const mat4f& xf, MaterialInstance* mi, int instances,
                   bool castShadow, int layer, const Box& box, int priority = 4, bool receive = true) {
    auto& em = utils::EntityManager::get();
    utils::Entity e = em.create();
    A->engine->getTransformManager().create(e, {}, xf);
    RenderableManager::Builder(1)
        .boundingBox(box)    /* the whole surface: shadows are fitted to it */
        .material(0, mi)
        .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, m.vb, m.ib, 0, m.count)
        .instances((size_t)std::clamp(instances, 1, 32767))
        .culling(false)
        .castShadows(castShadow)
        .receiveShadows(receive)   /* soft shadows also draw what receives into their maps */
        .priority((uint8_t)priority)
        .layerMask(0xFF, (uint8_t)layer)
        .build(*A->engine, e);
    A->scene->addEntity(e);
    track_entity(e);
    A->mats.push_back(mi);
}

float mask_at(const std::vector<unsigned char>& mk, int mw, int mh, int ch, float u, float v) {
    if (mk.empty() || mw < 1 || mh < 1) return 1.f;
    float x = std::clamp(u * mw - 0.5f, 0.f, (float)(mw - 1));
    float y = std::clamp(v * mh - 0.5f, 0.f, (float)(mh - 1));
    int x0 = (int)x, y0 = (int)y;
    int x1 = std::min(x0 + 1, mw - 1), y1 = std::min(y0 + 1, mh - 1);
    float fx = x - x0, fy = y - y0;
    auto at = [&](int i, int j) { return mk[((size_t)j * mw + i) * 2 + ch] / 255.f; };
    return (at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) + (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy;
}

/* Places the rocks of one surface; rows of the data texture are the top
   three rows of each rock's local transform, grouped by mesh. */
void build_rocks(App::ScatterRec& r, int id, float hx, float hy, bool round,
                 const std::vector<unsigned char>& mk, int mw, int mh, float density, float size,
                 const TerrRec* terr) {
    for (int v = 0; v < kRockVariants; ++v) { r.rockStart[v] = 0; r.rockCount[v] = 0; }
    if (r.rockData) { A->engine->destroy(r.rockData); r.rockData = nullptr; }
    if (density <= 0.f || size <= 0.f) return;
    float area = 4.f * hx * hy * (round ? 0.785f : 1.f);
    int want = std::min(kRockMax, (int)(area * 0.08f * density));
    if (want < 1) return;
    SRand rng((uint32_t)id * 7919u + 17u);
    struct RI { float m[12]; int v; };
    std::vector<RI> list;
    for (int tries = 0; tries < want * 3 && (int)list.size() < want; ++tries) {
        float a = (rng.f() * 2.f - 1.f) * hx, b = (rng.f() * 2.f - 1.f) * hy;
        float qa = a / hx, qb = b / hy;
        if (round && qa * qa + qb * qb > 1.f) continue;
        float m = mask_at(mk, mw, mh, 1, qa * 0.5f + 0.5f, qb * 0.5f + 0.5f);
        if (rng.f() >= m) continue;
        float s = size * 0.5f * (0.12f + 0.88f * std::pow(rng.f(), 3.f));
        float sx = s * (0.8f + 0.4f * rng.f()), sy = s * (0.5f + 0.4f * rng.f()), sz = s * (0.8f + 0.4f * rng.f());
        float yaw = rng.f() * 6.2831853f, tx = (rng.f() - 0.5f) * 0.5f, tz = (rng.f() - 0.5f) * 0.5f;
        mat3f R = mat3f::rotation(yaw, float3{ 0, 1, 0 }) * mat3f::rotation(tx, float3{ 1, 0, 0 })
                * mat3f::rotation(tz, float3{ 0, 0, 1 });
        mat3f M = R * mat3f(float3{ sx, 0, 0 }, float3{ 0, sy, 0 }, float3{ 0, 0, sz });
        RI ri;
        float gy = terr ? terr_rec_h(*terr, qa * 0.5f + 0.5f, qb * 0.5f + 0.5f) - 0.12f * sy : 0.f;
        float3 o{ a, -0.25f * sy + gy, -b };
        for (int row = 0; row < 3; ++row) {
            ri.m[row * 4 + 0] = M[0][row];
            ri.m[row * 4 + 1] = M[1][row];
            ri.m[row * 4 + 2] = M[2][row];
            ri.m[row * 4 + 3] = o[row];
        }
        ri.v = (int)(rng.next() % kRockVariants);
        list.push_back(ri);
    }
    if (list.empty()) return;
    std::stable_sort(list.begin(), list.end(), [](const RI& x, const RI& y) { return x.v < y.v; });
    int n = (int)list.size();
    auto* bytes = new std::vector<unsigned char>((size_t)n * 4 * 16, 0);
    float* px = reinterpret_cast<float*>(bytes->data());
    for (int i = 0; i < n; ++i) {
        for (int row = 0; row < 3; ++row)
            for (int k = 0; k < 4; ++k) px[((size_t)i * 4 + row) * 4 + k] = list[(size_t)i].m[row * 4 + k];
        int v = list[(size_t)i].v;
        if (r.rockCount[v] == 0) r.rockStart[v] = i;
        ++r.rockCount[v];
    }
    r.rockData = Texture::Builder()
        .width(4).height((uint32_t)n).levels(1)
        .sampler(Texture::Sampler::SAMPLER_2D)
        .format(Texture::InternalFormat::RGBA32F)
        .build(*A->engine);
    if (!r.rockData) { delete bytes; return; }
    r.rockData->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(
        bytes->data(), bytes->size(), Texture::Format::RGBA, Texture::Type::FLOAT, free_buf, bytes));
}

void scatter_free(App::ScatterRec& r) {
    if (r.mask) A->engine->destroy(r.mask);
    if (r.rockData) A->engine->destroy(r.rockData);
    for (auto& t : r.list) { if (t) A->engine->destroy(t); t = nullptr; }
    if (r.sheetV) A->engine->destroy(r.sheetV);
    if (r.sheetI) A->engine->destroy(r.sheetI);
    r.sheetV = nullptr;
    r.sheetI = nullptr;
    r.mask = nullptr;
    r.rockData = nullptr;
}

Material* g_lawnMat = nullptr;

/* Drops surfaces that have not been drawn for a while. */
void scatter_gc() {
    for (auto it = A->scatter.begin(); it != A->scatter.end();) {
        if (A->frameNo - it->second.lastFrame > 120) {
            scatter_free(it->second);
            it = A->scatter.erase(it);
        } else {
            ++it;
        }
    }
}

void scatter_shutdown() {
    for (auto& kv : A->scatter) scatter_free(kv.second);
    A->scatter.clear();
    for (auto& m : A->grassLod) destroy_mesh(m);
    for (auto& m : A->rockMesh) destroy_mesh(m);
    if (A->grassMat) { A->engine->destroy(A->grassMat); A->grassMat = nullptr; }
    if (A->rockMat) { A->engine->destroy(A->rockMat); A->rockMat = nullptr; }
    if (g_lawnMat) { A->engine->destroy(g_lawnMat); g_lawnMat = nullptr; }
    if (g_scatterNoH) { A->engine->destroy(g_scatterNoH); g_scatterNoH = nullptr; }
}

/* Built the first time a surface asks; a failure only switches scatter off. */
bool scatter_ready() {
    if (A->scatterTried) return A->scatterOk;
    A->scatterTried = true;
    A->grassMat = make_grass_mat();
    A->rockMat = make_rock_mat();
    g_lawnMat = make_lawn_mat();
    g_scatterNoH = Texture::Builder().width(1).height(1).levels(1)
        .sampler(Texture::Sampler::SAMPLER_2D).format(Texture::InternalFormat::R32F).build(*A->engine);
    if (g_scatterNoH) {
        auto* z = new std::vector<unsigned char>(4, 0);
        g_scatterNoH->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(
            z->data(), z->size(), Texture::Format::R, Texture::Type::FLOAT, free_buf, z));
    }
    A->scatterOk = A->grassMat && A->rockMat && g_lawnMat && g_scatterNoH && build_grass_lods() && build_rock_meshes();
    if (!A->scatterOk) note("scatter: materials or meshes failed");
    return A->scatterOk;
}

/* The sheet of lawn over a flat surface. */
void lawn_draw(App::ScatterRec& r, const mat4f& F, float hx, float hy, const float3& cam, bool round, const float* p) {
    if (!r.sheetV || r.sheetX != hx || r.sheetY != hy) {
        if (r.sheetV) A->engine->destroy(r.sheetV);
        r.sheetX = hx; r.sheetY = hy;
        quatf q = mat3f::packTangentFrame(mat3f{ float3{ 1, 0, 0 }, float3{ 0, 0, -1 }, float3{ 0, 1, 0 } });
        auto* v = new std::vector<unsigned char>(4 * 28);
        float* d = (float*)v->data();
        for (int i = 0; i < 4; ++i, d += 7) {
            d[0] = i & 1 ? hx : -hx; d[1] = 0.f; d[2] = i & 2 ? hy : -hy;
            d[3] = q.x; d[4] = q.y; d[5] = q.z; d[6] = q.w;
        }
        r.sheetV = VertexBuffer::Builder().vertexCount(4).bufferCount(1)
            .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, 28)
            .attribute(VertexAttribute::TANGENTS, 0, VertexBuffer::AttributeType::FLOAT4, 12, 28)
            .build(*A->engine);
        if (!r.sheetV) { delete v; return; }
        r.sheetV->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(v->data(), v->size(), free_buf, v));
    }
    if (!r.sheetI) {
        static const uint32_t ix[6] = { 0, 2, 1, 1, 2, 3 };
        r.sheetI = IndexBuffer::Builder().indexCount(6).bufferType(IndexBuffer::IndexType::UINT).build(*A->engine);
        if (!r.sheetI) return;
        r.sheetI->setBuffer(*A->engine, IndexBuffer::BufferDescriptor(ix, sizeof ix));
    }
    MaterialInstance* mi = part_mi(g_lawnMat);
    mi->setParameter("mask", r.mask ? r.mask : A->white, A->sampSprite);
    mi->setParameter("cam", float4{ cam, 0.f });
    mi->setParameter("area", float4{ hx, hy, round ? 1.f : 0.f, 0.f });
    mi->setParameter("grassLook", float4{ p[0], p[1], p[2], p[3] });
    cloud_bind(mi);
    GpuMesh m;
    m.vb = r.sheetV; m.ib = r.sheetI; m.count = 6;
    /* before all else that is see-through: water and glass go over it */
    add_instanced(m, F, mi, 1, false, 1, Box().set(float3{ -hx, -0.01f, -hy }, float3{ hx, 0.01f, hy }), 0);
}

void scatter_draw(int id, const float* xform, const unsigned char* mask, int mw, int mh, int rev, const float* p) {
    if (!scatter_ready()) return;
    mat4f X = mat_from(xform);
    float3 ax{ X[0].x, X[0].y, X[0].z }, ay{ X[1].x, X[1].y, X[1].z };
    float hx = length(ax), hy = length(ay);
    if (hx < 1e-3f || hy < 1e-3f) return;
    float3 ex = ax / hx, ey = ay / hy;
    float3 en = normalize(cross(ex, ey));
    float3 o{ X[3].x, X[3].y, X[3].z };
    /* The surface frame: x across, y up, z = -local y (right-handed). */
    mat4f F(mat4f::NO_INIT);
    F[0] = float4{ ex, 0 };
    F[1] = float4{ en, 0 };
    F[2] = float4{ -ey, 0 };
    F[3] = float4{ o, 1 };
    auto toLocal = [&](float3 w) { float3 d = w - o; return float3{ dot(d, ex), dot(d, en), -dot(d, ey) }; };
    auto dirLocal = [&](float3 d) { return float3{ dot(d, ex), dot(d, en), -dot(d, ey) }; };

    App::ScatterRec& r = A->scatter[id];
    r.lastFrame = A->frameNo;
    const TerrRec* terr = terr_find(id);
    float ground = terr ? terr_top_of(*terr) : 0.f;
    const float tall = std::max(p[1] * 2.f, p[5]) + 0.5f + ground;
    const Box box = Box().set(float3{ -hx, -0.5f, -hy }, float3{ hx, tall, hy });
    bool haveMask = mask && mw > 0 && mh > 0;
    if (haveMask && (r.rev != rev || r.mw != mw || r.mh != mh || !r.mask)) {
        /* the ground (terrain_submit) may show it this frame: it goes with the frame */
        if (r.mask) A->junkTex.push_back(r.mask);
        r.mask = Texture::Builder()
            .width((uint32_t)mw).height((uint32_t)mh).levels(1)
            .sampler(Texture::Sampler::SAMPLER_2D)
            .format(Texture::InternalFormat::RG8)
            .build(*A->engine);
        if (r.mask) {
            auto* bytes = new std::vector<unsigned char>(mask, mask + (size_t)mw * mh * 2);
            r.mask->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(
                bytes->data(), bytes->size(), Texture::Format::RG, Texture::Type::UBYTE, free_buf, bytes));
        }
        r.mw = mw; r.mh = mh;
        r.maskCopy.assign(mask, mask + (size_t)mw * mh * 2);
    } else if (!haveMask) {
        if (r.mask) { A->junkTex.push_back(r.mask); r.mask = nullptr; }
        r.maskCopy.clear();
        r.mw = r.mh = 0;
    }
    r.rev = rev;
    for (int i = 0; i < 4; ++i) r.lawn[i] = p[i];
    bool round = p[6] > 0.5f;

    /* Rocks: re-placed only when something that moves them changed. */
    uint64_t key = 1469598103934665603ull;
    auto mix = [&](const void* d, size_t n) {
        const unsigned char* c = (const unsigned char*)d;
        for (size_t i = 0; i < n; ++i) { key ^= c[i]; key *= 1099511628211ull; }
    };
    mix(&hx, 4); mix(&hy, 4); mix(&p[4], 8); mix(&p[6], 4); mix(&rev, 4); mix(&haveMask, 1);
    int trev = terr ? terr_rev_of(*terr) : -7;
    mix(&trev, 4);
    if (key != r.rockKey) {
        r.rockKey = key;
        build_rocks(r, id, hx, hy, round, r.maskCopy, r.mw, r.mh, p[4], p[5], terr);
    }
    if (r.rockData) {
        for (int v = 0; v < kRockVariants; ++v) {
            if (r.rockCount[v] <= 0 || !A->rockMesh[v].vb) continue;
            MaterialInstance* mi = part_mi(A->rockMat);
            mi->setParameter("data", r.rockData, A->sampEdge);
            mi->setParameter("offset", (float)r.rockStart[v]);
            cloud_bind(mi);
            add_instanced(A->rockMesh[v], F, mi, r.rockCount[v], A->shadows != 0, 1, box);
        }
    }

    /* Grass around the camera. */
    if (p[0] <= 0.f || p[1] <= 0.f) return;
    float3 cam = toLocal(float3{ (float)A->eye.x, (float)A->eye.y, (float)A->eye.z });
    float ca = std::clamp(cam.x, -hx, hx), cb = std::clamp(-cam.z, -hy, hy);
    float camUp = cam.y - (terr ? terr_rec_h(*terr, ca / hx * 0.5f + 0.5f, cb / hy * 0.5f + 0.5f) : 0.f);
    float gap = std::sqrt((cam.x - ca) * (cam.x - ca) + (-cam.z - cb) * (-cam.z - cb) + camUp * camUp);
    if (!terr) lawn_draw(r, F, hx, hy, cam, round, p);
    if (gap > kGrassFar) return;
    float3 wd = dirLocal(float3{ A->windDir[0], 0.f, A->windDir[1] });
    float wl = std::sqrt(wd.x * wd.x + wd.z * wd.z);
    float2 wind2 = wl > 1e-4f ? float2{ wd.x / wl, wd.z / wl } : float2{ 1, 0 };
    float4 bend[8];
    int nb = 0;
    for (int i = 0; i < A->benderCount && nb < 8; ++i) {
        float3 b = toLocal(float3{ A->benders[i][0], A->benders[i][1], A->benders[i][2] });
        bend[nb++] = float4{ b.x, b.y, b.z, A->benders[i][3] };
    }
    for (int i = nb; i < 8; ++i) bend[i] = float4{ 0, -1000, 0, 0 };
    /* The most grass in each chunk by the mask, so bare ground costs nothing. */
    const float S = kChunk;
    const int mx = (int)std::ceil(hx / S), mz = (int)std::ceil(hy / S);
    const bool sparse = !r.maskCopy.empty() && (size_t)mx * mz < 250000;
    if (sparse && (r.mostRev != rev || r.mostX != mx || r.mostZ != mz)) {
        r.mostRev = rev; r.mostX = mx; r.mostZ = mz;
        r.most.assign((size_t)mx * 2 * mz * 2, 0);
        for (int cz = -mz; cz < mz; ++cz)
            for (int cx = -mx; cx < mx; ++cx) {
                /* texels the bilinear lookup can touch */
                auto lo = [](float a, int n) { return std::clamp((int)std::floor(a * n - 0.5f), 0, n - 1); };
                auto hi = [](float a, int n) { return std::clamp((int)std::floor(a * n - 0.5f) + 1, 0, n - 1); };
                int i0 = lo(cx * S / hx * 0.5f + 0.5f, r.mw), i1 = hi((cx + 1) * S / hx * 0.5f + 0.5f, r.mw);
                int j0 = lo(-(cz + 1) * S / hy * 0.5f + 0.5f, r.mh), j1 = hi(-cz * S / hy * 0.5f + 0.5f, r.mh);
                unsigned char top = 0;
                for (int j = j0; j <= j1 && top < 255; ++j)
                    for (int i = i0; i <= i1; ++i) top = std::max(top, r.maskCopy[((size_t)j * r.mw + i) * 2]);
                r.most[(size_t)(cz + mz) * mx * 2 + (cx + mx)] = top;
            }
    }

    /* The view's six planes in the surface's frame. */
    float4 pl[6];
    {
        const Frustum fr = A->camera->getFrustum();
        for (int i = 0; i < 6; ++i) {
            float4 w = fr.getNormalizedPlane((Frustum::Plane)i);
            float3 n = dirLocal(w.xyz);
            pl[i] = float4{ n, w.w + dot(w.xyz, o) };
        }
    }
    auto seen = [&](const float3& c, const float3& h) {
        for (const float4& q : pl)
            if (dot(q.xyz, c) - (std::fabs(q.x) * h.x + std::fabs(q.y) * h.y + std::fabs(q.z) * h.z) + q.w > 0.f) return false;
        return true;
    };

    /* Chunks in view, in bins by detail and number of blades. */
    static const int kSteps[] = { 768, 540, 380, 270, 190, 134, 95, 67, 47, 33, 23, 16, 11, 7, 4 };
    constexpr int kStepN = (int)(sizeof kSteps / sizeof kSteps[0]);
    struct Pick { float d; int16_t x, z; float y0, y1; };
    static std::vector<Pick> bins[3][kStepN];
    for (auto& a : bins) for (auto& b : a) b.clear();
    const float up = p[1] * 1.9f + 0.3f;   /* the tallest flower */
    const float side = p[1] * 1.3f;        /* how far a blade can lean out of its chunk */
    const float topG = ground;
    constexpr int B = 8;                   /* chunks are first tried in blocks */
    const int bx0 = (int)std::floor(std::max(cam.x - kGrassFar, -hx) / (S * B)), bx1 = (int)std::floor(std::min(cam.x + kGrassFar, hx) / (S * B));
    const int bz0 = (int)std::floor(std::max(cam.z - kGrassFar, -hy) / (S * B)), bz1 = (int)std::floor(std::min(cam.z + kGrassFar, hy) / (S * B));
    auto near2 = [&](float x0, float y0, float z0, float x1, float y1, float z1) {
        float dx = std::max({ x0 - cam.x, 0.f, cam.x - x1 }), dy = std::max({ y0 - cam.y, 0.f, cam.y - y1 }), dz = std::max({ z0 - cam.z, 0.f, cam.z - z1 });
        return dx * dx + dy * dy + dz * dz;
    };
    int total = 0;
    for (int bz = bz0; bz <= bz1; ++bz)
        for (int bx = bx0; bx <= bx1; ++bx) {
            const float X0 = bx * S * B, Z0 = bz * S * B, X1 = X0 + S * B, Z1 = Z0 + S * B;
            if (near2(X0, 0.f, Z0, X1, topG, Z1) > kGrassFar * kGrassFar) continue;
            if (!seen(float3{ (X0 + X1) * 0.5f, (topG + up) * 0.5f, (Z0 + Z1) * 0.5f }, float3{ S * B * 0.5f + side, (topG + up) * 0.5f, S * B * 0.5f + side })) continue;
            for (int cz = std::max(bz * B, -mz); cz < std::min(bz * B + B, mz); ++cz)
                for (int cx = std::max(bx * B, -mx); cx < std::min(bx * B + B, mx); ++cx) {
                    float thick = p[0];
                    if (sparse) thick *= r.most[(size_t)(cz + mz) * mx * 2 + (cx + mx)] / 255.f;
                    if (thick <= 0.f) continue;
                    const float x0 = cx * S, z0 = cz * S;
                    float y0 = 0.f, y1 = 0.f;
                    if (terr) {
                        y0 = 1e9f; y1 = -1e9f;
                        for (int k = 0; k < 5; ++k) {
                            float x = x0 + (k == 4 ? 0.5f : (float)(k & 1)) * S, z = z0 + (k == 4 ? 0.5f : (float)(k >> 1)) * S;
                            float h = terr_rec_h(*terr, x / hx * 0.5f + 0.5f, -z / hy * 0.5f + 0.5f);
                            y0 = std::min(y0, h); y1 = std::max(y1, h);
                        }
                        y0 -= 0.4f; y1 += 0.4f;
                    }
                    const float d2 = near2(x0, y0, z0, x0 + S, y1, z0 + S);
                    if (d2 >= kGrassFar * kGrassFar) continue;
                    if (!seen(float3{ x0 + S * 0.5f, (y0 + y1 + up) * 0.5f, z0 + S * 0.5f }, float3{ S * 0.5f + side, (y1 - y0 + up) * 0.5f, S * 0.5f + side })) continue;
                    const float d = std::sqrt(d2);
                    const float n = kGrassBlades * std::min(1.f, std::pow(kGrassFull / std::max(d, 0.01f), 1.2f)) * std::min(thick, 1.f);
                    int k = 0;
                    while (k + 1 < kStepN && kSteps[k + 1] >= n + 1.f) ++k;
                    bins[d < 9.f ? 0 : d < 38.f ? 1 : 2][k].push_back({ d, (int16_t)cx, (int16_t)cz, y0, y1 });
                    ++total;
                }
        }
    if (total == 0) return;
    const int rows = 64;
    static std::vector<float> cells;
    cells.clear();
    for (auto& a : bins)
        for (auto& b : a) {
            std::sort(b.begin(), b.end(), [](const Pick& u, const Pick& w) { return u.d < w.d; });
            for (const Pick& c : b) { cells.push_back((float)c.x); cells.push_back((float)c.z); }
        }
    if (cells.size() > (size_t)kGrassListW * rows * 2) cells.resize((size_t)kGrassListW * rows * 2);
    if (cells != r.cells || !r.list[r.listAt]) {   /* a camera that stands still sends nothing */
        r.cells = cells;
        r.listAt = (r.listAt + 1) % (3 * A->part.n);             /* the last ones may still be drawn from */
        Texture*& t = r.list[r.listAt];
        if (!t) t = Texture::Builder().width(kGrassListW).height(rows).levels(1)
                .sampler(Texture::Sampler::SAMPLER_2D).format(Texture::InternalFormat::RG32F).build(*A->engine);
        if (!t) return;
        const int used = (int)((cells.size() / 2 + kGrassListW - 1) / kGrassListW);
        auto* bytes = new std::vector<unsigned char>((size_t)used * kGrassListW * 8, 0);
        std::memcpy(bytes->data(), cells.data(), cells.size() * 4);
        t->setImage(*A->engine, 0, 0, 0, kGrassListW, (uint32_t)used, Texture::PixelBufferDescriptor(
            bytes->data(), bytes->size(), Texture::Format::RG, Texture::Type::FLOAT, free_buf, bytes));
    }
    int first = 0;
    for (int lod = 0; lod < 3; ++lod)
        for (int k = 0; k < kStepN; ++k) {
            const auto& b = bins[lod][k];
            const int n = std::min((int)b.size(), kGrassListW * rows - first);
            if (n <= 0) continue;
            GpuMesh mesh = A->grassLod[lod];
            if (!mesh.vb) return;
            mesh.count = g_grassEnd[lod][(size_t)kSteps[k]];
            float3 lo{ 1e9f }, hi{ -1e9f };
            for (const Pick& c : b) {
                lo = min(lo, float3{ c.x * S - side, c.y0, c.z * S - side });
                hi = max(hi, float3{ (c.x + 1) * S + side, c.y1 + up, (c.z + 1) * S + side });
            }
            MaterialInstance* mi = part_mi(A->grassMat);
            mi->setParameter("mask", r.mask ? r.mask : A->white, A->sampSprite);
            Texture* hm = terr ? terr_hmap_of(*terr) : nullptr;
            mi->setParameter("hmap", hm ? hm : g_scatterNoH, A->sampEdge);
            mi->setParameter("list", r.list[r.listAt], A->sampEdge);
            mi->setParameter("grassGround", float4{ hm ? (float)terr_n_of(*terr) : 2.f, hm ? 1.f : 0.f, (float)A->windRoll, (float)A->windFlut });
            mi->setParameter("grid", float4{ (float)first, S, 0.f, 0.f });
            mi->setParameter("cam", float4{ cam.x, cam.y, cam.z, 0.f });
            mi->setParameter("band", float4{ kGrassFull, kGrassFar, 0.f, round ? 1.f : 0.f });
            mi->setParameter("area", float4{ hx, hy, 0, 0 });
            mi->setParameter("grassLook", float4{ p[0], p[1], p[2], p[3] });
            mi->setParameter("wind", float4{ wind2.x, wind2.y, A->windStr, 0.f });
            mi->setParameter("benders", bend, 8);
            mi->setParameter("benderCount", (float)nb);
            cloud_bind(mi);
            add_instanced(mesh, F, mi, n, false, 8, Box().set(lo, hi));
            first += n;
        }
}
