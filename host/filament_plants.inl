/* Plants from a .plants file (fb_plants). Included by filament_bridge.cpp
   inside its anonymous namespace, after filament_terrain.inl.

   The file holds everything: pictures (already compressed, with their small
   versions), meshes, kinds (a plant in up to three levels of detail, and for
   trees a picture from eight sides for far away), where each tree and rock
   stands, and a cover map that says how much grass grows where.

   Trees and rocks are in the file one by one. Grass is not: 8 m squares near
   the camera are filled from the cover map, always the same way, thickest up
   close. Every frame the plants in view are listed by kind and detail, and a
   list is one draw. Positions go to the shader in a float texture, two texels
   a plant. Everything is on the ground of the scene's terrains.

   File, little endian, in metres (x east, y up, z north), see plants_read. */

constexpr int kPlantRow = 256;          /* plants per row of the data texture */
constexpr float kPlantCell = 8.f;       /* metres a side */
constexpr int kPlantLods = 3;

struct PlantPart { int mesh, color, color2, data, leafy; };
struct PlantKind {
    int cls = 0;                        /* 0 tree, 1 tuft, 2 rock */
    float H = 1, R = 1, sway = 0;
    float end[kPlantLods] = {};         /* how far each level is drawn */
    float tint[3] = { 1, 1, 1 };
    int farColor = -1, farData = -1;
    float farTall = 0;
    std::vector<PlantPart> lod[kPlantLods];
    std::vector<PlantPart> dark;         /* what casts the shadow farther off: fewer, larger leaves */
};
struct PlantOne { float x, y, z, s, yaw, tilt, dry, snow; };   /* as the shader reads it */
struct PlantPlaced { PlantOne o; int kind; };
struct PlantTuft { int kind; float share, dry, size0, size1; };
struct PlantCell {
    int n = 0;                          /* places tried so far */
    uint32_t rng = 0;
    float lo = 0, hi = 0;
    bool flat = true;                   /* over no terrain: nothing grows */
    int seen = 0;
    struct One { PlantOne o; float rank; int kind; };
    std::vector<One> all;
};
struct PlantDraw { int kind, lod, start, count; };   /* lod 3: the picture */
struct PlantSet {
    std::vector<Texture*> tex;
    std::vector<GpuMesh> mesh;
    std::vector<PlantKind> kind;
    std::vector<PlantTuft> tuft;
    std::unordered_map<int64_t, std::vector<PlantPlaced>> placed;   /* by 64 m squares */
    std::vector<unsigned char> cover, canopy;   /* canopy: how much tree is over the ground, as large as the cover */
    Texture* coverTex = nullptr;
    int coverN = 0;
    float x0 = 0, z0 = 0, size = 1;     /* the cover map's corner and side */
    float density = 100, near = 4, reach = 70, farEnd = 700;
    float green[3] = {}, dry[3] = {};
    std::unordered_map<int64_t, PlantCell> cells;
    int lastFrame = 0;
    /* what the eye sees and what casts shadows, kept while the camera rests */
    float3 eye{ 1e9f }, fwd{ 0.f }, shEye{ 1e9f };
    float lens = 0;
    bool due = true;
    std::vector<PlantDraw> draws, casts;
    Texture* data[12] = {};
    int dataH[12] = {}, at = 0;
    Texture* castData = nullptr;
    int part = -1;
};
struct PlantState {
    bool tried = false, ok = false;
    Material* mat = nullptr;
    Material* depthMat = nullptr;
    GpuMesh quad;
    std::unordered_map<unsigned long long, PlantSet> sets;
};
PlantState g_plant;

Material* make_plant_mat(bool pre) {
    std::string v =
        "void materialVertex(inout MaterialVertexInputs material) {"
        "  vec3 P = getPosition().xyz; vec4 vc = mesh_color; vec2 uv = mesh_uv0.xy;"
        "  float who = materialParams.inst.z;"
        "  bool gone = false;"
        /* 1 draws for the eye alone, 2 for everything but the eye: see make_tree_mat */
        "  if (who > 0.5) {"
        "    bool eye = distance((getWorldFromModelMatrix() * vec4(materialParams.cam.xyz, 1.0)).xyz, getWorldCameraPosition()) < 0.002 + 1e-5 * length(materialParams.cam.xyz)"
        "            && distance(getWorldFromViewMatrix()[2].xyz, materialParams.back.xyz) < 0.0005;"
        "    gone = eye == (who > 1.5);"
        "  }"
        + std::string(pre ? "" :
        "\n#if defined(VARIANT_DEPTH)\n"
        "  if (who > 0.5 && who < 1.5) gone = true;"
        "\n#endif\n") +
        "  if (gone) {"
        "    material.worldPosition = vec4(0.0, 0.0, 0.0, 1.0);"
        "    material.pv0 = vec4(0.0); material.pv1 = vec4(0.0); material.pv2 = vec4(0.0);"
        "    return;"
        "  }"
        "  int ii = getInstanceIndex() + int(materialParams.inst.x);"
        "  ivec2 ib = ivec2((ii % " + std::to_string(kPlantRow) + ") * 2, ii / " + std::to_string(kPlantRow) + ");"
        "  highp vec4 ra = texelFetch(materialParams_data, ib, 0);"
        "  highp vec4 rb = texelFetch(materialParams_data, ib + ivec2(1, 0), 0);"
        "  highp vec3 o = ra.xyz; float sc = ra.w; float mode = materialParams.inst.y;"
        "  highp vec3 cam = materialParams.cam.xyz; float tm = materialParams.cam.w;"
        "  float U = materialParams.back.w;"                       /* world units a metre */
        "  float H = materialParams.shape.x * sc; float irand = fract(rb.x * 7.31);"
        "  float d = length(cam - (o + vec3(0.0, mode > 2.5 ? 0.0 : min(0.5 * H, 4.0 * U), 0.0)));"
        "  float fw = materialParams.band.z; float lo = materialParams.band.x;"
        "  float up = clamp((materialParams.band.y + 0.5 * fw - d) / fw, 0.0, 1.0);"
        "  float dn = lo > 0.0 ? clamp((d - (lo - 0.5 * fw)) / fw, 0.0, 1.0) : 1.0;"
        "  float wv = who > 1.5 ? 1.0 : min(2.0 * min(up, dn), 1.0);"
        "  vec2 wd = materialParams.wind.xy; float ws = materialParams.wind.z; vec3 wdir = vec3(wd.x, 0.0, wd.y);"
        "  float ph = dot(o.xz, wd) * 0.3 - materialParams.wind.w;"
        "  float gust = 0.5 + 0.5 * sin(ph) * (0.6 + 0.4 * sin(ph * 0.43 + 2.1));"
        "  float sway = materialParams.shape.z;"
        "  float cy = cos(rb.x); float sy = sin(rb.x);"
        "  highp vec3 wp; vec3 n = material.worldNormal; vec3 tg = vec3(1.0, 0.0, 0.0);"
        "\n#if defined(HAS_ATTRIBUTE_TANGENTS) && defined(MATERIAL_NEEDS_TBN)\n"
        "  tg = vertex_worldTangent.xyz;"
        "\n#endif\n"
        "  vec2 view = vec2(0.0);"
        "  if (mode > 0.5 && mode < 1.5) {"
        /* the picture: turns to the camera, and shows the side that faces it */
        "    vec3 f = cam - o; f.y = 0.0; f = length(f) > 1e-4 ? normalize(f) : vec3(0.0, 0.0, 1.0);"
        "    vec3 rt = vec3(f.z, 0.0, -f.x); float T = materialParams.shape.w * sc;"
        "    wp = o + rt * ((P.x - 0.5) * 0.5 * T) + vec3(0.0, P.y * T, 0.0) + wdir * (ws * (0.3 + 0.7 * gust) * P.y * P.y * T * 0.012 * sway);"
        "    vec2 lf = vec2(cy * f.x - sy * f.z, sy * f.x + cy * f.z);"
        "    view.x = fract(atan(lf.x, lf.y) / 6.2831853) * 8.0;"
        "    n = f; tg = rt; uv = vec2(P.x, P.y); vc = vec4(1.0, 0.0, 0.0, 1.0);"
        "  } else {"
        "    mat3 M = mat3(cy, 0.0, -sy, 0.0, 1.0, 0.0, sy, 0.0, cy);"
        "    vec3 lp = M * (P * U * sc);"
        "    n = M * n; tg = M * tg;"
        /* lies on the slope: rb.y packs which way up is */
        "    vec2 sl = vec2(floor(rb.y / 256.0), mod(rb.y, 256.0)) / 127.5 - 1.0;"
        "    if (mode > 1.5) { lp.y += dot(lp.xz, sl); n = normalize(n - vec3(sl.x, 0.0, sl.y) * n.y); }"
        "    if (mode > 2.5) {"
        /* grass: gusts, a flutter, things standing in it, and it grows out of the ground where it thins */
        "      float t = vc.g; float flut = sin(tm * 5.0 + irand * 37.0 + P.x * 9.0);"
        "      vec2 L = wd * ws * (0.10 + 0.9 * gust) * 0.55 + vec2(-wd.y, wd.x) * flut * ws * 0.07;"
        "      float flatK = 0.0;"
        "      for (int i = 0; i < 8; ++i) {"
        "        if (float(i) >= materialParams.inst.w) break;"
        "        vec4 bd = materialParams.benders[i]; vec2 dd = o.xz + lp.xz - bd.xz; float dl = length(dd);"
        "        float nr = (1.0 - smoothstep(bd.w * 0.7, bd.w * 1.5, dl)) * (1.0 - smoothstep(bd.w, bd.w + H * 1.5 + 0.3, bd.y - o.y));"
        "        L += dd / max(dl, 1e-3) * nr * 1.1; flatK = max(flatK, nr);"
        "      }"
        "      float ll = length(L); if (ll > 1.2) { L *= 1.2 / ll; ll = 1.2; }"
        "      lp.xz += L * t * H; lp.y -= (0.42 * ll * ll + 0.35 * flatK) * t * lp.y;"
        "    } else if (mode < 1.5) {"
        "      float h2 = clamp(P.y / max(materialParams.shape.x / U, 0.1), 0.0, 1.0); h2 *= h2;"
        "      lp += wdir * ((ws * (0.25 + 0.75 * gust) + 0.02) * h2 * H * 0.014 * sway);"
        "      float bwob = sin(tm * (1.5 + 0.9 * irand) + P.y * 2.3 + irand * 6.28 + P.x * 1.7);"
        "      lp += (wdir * 0.05 * gust + vec3(0.0, 0.05 * bwob, 0.0)) * (vc.g * (ws * 1.1 + 0.05) * U * sway);"
        "      if (vc.a > 0.5) lp += n * (sin(tm * 7.0 + P.x * 31.0 + P.z * 23.0) * 0.012 * ws * (0.5 + gust) * U);"
        "    }"
        "    wp = o + lp;"
        "  }"
        /* leaves right in front of the eye go away, or one of them fills the picture */
        "  if (who <= 1.5 && mode != 1.0 && materialParams.more.x > 0.5) wv *= smoothstep(0.45, 1.3, length(cam - wp) / U);"
        "  material.worldNormal = normalize(n);"
        "  material.worldPosition = getWorldFromModelMatrix() * vec4(wp, 1.0);"   /* Filament puts the camera at the origin */
        "\n#if defined(HAS_ATTRIBUTE_TANGENTS) && defined(MATERIAL_NEEDS_TBN)\n"
        "  vertex_worldTangent.xyz = normalize(tg);"
        "\n#endif\n"
        "  material.pv0 = vec4(uv, view.x, wv);"
        "  material.pv1 = vec4(vc.r, vc.g, rb.z, rb.w);"           /* shade, height, dry, snow */
        "  material.pv2 = vec4(irand, mode, vc.a, d / U);"
        "}";
    std::string f = std::string(pre ? "" : kCloudShader) +
        "void material(inout MaterialInputs material) {"
        "  float mode = variable_pv2.y; float cov = variable_pv0.w; bool pic = mode > 0.5 && mode < 1.5;"
        "  if (cov <= 0.0) discard;"
        "  vec2 uv = variable_pv0.xy; vec4 c; vec4 nd = vec4(0.5, 0.5, 1.0, 0.5);"
        "  if (pic) {"
        "    float k = floor(variable_pv0.z); float q = smoothstep(0.3, 0.7, variable_pv0.z - k);"
        "    vec2 u0 = vec2((mod(k, 8.0) + clamp(uv.x, 0.01, 0.99)) / 8.0, uv.y); vec2 u1 = vec2((mod(k + 1.0, 8.0) + clamp(uv.x, 0.01, 0.99)) / 8.0, uv.y);"
        "    vec2 gx = dFdx(uv) * vec2(0.125, 1.0); vec2 gy = dFdy(uv) * vec2(0.125, 1.0);"
        "    vec4 a0 = textureGrad(materialParams_color, u0, gx, gy); vec4 a1 = textureGrad(materialParams_color, u1, gx, gy);"
        "    c.a = mix(a0.a, a1.a, q); c.rgb = mix(a0.rgb * a0.a, a1.rgb * a1.a, q) / max(c.a, 1e-3);"
        "    nd = mix(textureGrad(materialParams_detail, u0, gx, gy), textureGrad(materialParams_detail, u1, gx, gy), q);"
        "  } else {"
        "    c = texture(materialParams_color, uv);"
        "    if (materialParams.look.w > 0.5 && variable_pv1.z > 0.004) c.rgb = mix(c.rgb, texture(materialParams_color2, uv).rgb, variable_pv1.z);"
        "  }"
        "  if (pic || materialParams.more.x > 0.5) cov *= clamp((c.a - 0.45) / max(fwidth(c.a), 0.04) + 0.5, 0.0, 1.0);"
        "  if (cov < 0.1) discard;" + std::string(pre ?
        "  prepareMaterial(material); material.baseColor = vec4(0.0, 0.0, 0.0, 0.1 + (cov - 0.5) * 0.0015);"
        "}" :
        "  if (!pic) nd = texture(materialParams_detail, uv);"
        /* the detail picture: normal in alpha and green, roughness in red, shade in blue */
        "  vec3 nm = vec3(nd.a * 2.0 - 1.0, nd.g * 2.0 - 1.0, 0.0); nm.z = sqrt(max(1.0 - dot(nm.xy, nm.xy), 0.05));"
        "  material.normal = nm;"
        "  prepareMaterial(material);"
        "  float leafy = variable_pv2.z; float ao = variable_pv1.x * nd.b;"
        "  vec3 col = c.rgb * materialParams.look.rgb;"
        /* no two plants quite alike */
        "  float r1 = variable_pv2.x; float r2 = fract(r1 * 17.3);"
        "  col *= mix(vec3(1.0), vec3(0.82 + 0.36 * r1) * mix(vec3(0.92, 1.0, 0.95), vec3(1.10, 1.0, 0.86), r2), 0.35 + 0.45 * leafy);"
        "  if (mode > 2.5) col *= mix(0.55, 1.12, smoothstep(0.0, 0.9, variable_pv1.y));"
        "  float snow = variable_pv1.w * smoothstep(0.25, 0.75, shading_normal.y + 0.25 * leafy * (r2 - 0.5));"
        "  col = mix(col, vec3(0.62, 0.66, 0.72), snow);"
        "  col = esWeatherFlat(col, shading_normal);"
        "  float cs = 1.0; if (ES_CLOUDS) cs = esCloudShadow();"
        "  vec3 wt = esWaterFlat(shading_normal);"
        "  material.baseColor = vec4(col * (0.5 + 0.5 * cs) * wt, 0.1 + (cov - 0.5) * 0.0015);"
        "  material.roughness = mix(clamp(nd.r, 0.3, 1.0), 0.85, max(snow, 0.5 * leafy));"
        "  material.reflectance = mix(0.4, 0.25, leafy);"
        "  material.ambientOcclusion = ao;"
        "  material.thickness = mix(1.0, 0.45, leafy);"
        "  material.subsurfacePower = 6.0;"
        "  material.subsurfaceColor = col * vec3(1.0, 1.05, 0.6) * (0.55 * leafy * ao * (1.0 - snow) * cs) * wt;"
        "}");
    filamat::MaterialBuilder b;
    b.name(pre ? "EyescirePlantDepth" : "EyescirePlant")
        .shading(pre ? Shading::UNLIT : Shading::SUBSURFACE)
        .blending(BlendingMode::MASKED)
        .maskThreshold(0.1f)
        .culling(backend::CullingMode::NONE)
        .doubleSided(false)
        .depthWrite(true)
        .depthCulling(true)
        .vertexDomain(VertexDomain::OBJECT)
        .instanced(true)
        .platform(kMatPlatform)
        .shadowFarAttenuation(true)
        .targetApi(filamat::MaterialBuilder::TargetApi::OPENGL)
        .optimization(kMatOptimize)
        .require(VertexAttribute::TANGENTS)
        .require(VertexAttribute::UV0)
        .require(VertexAttribute::COLOR)
        .variable(filamat::MaterialBuilder::Variable::CUSTOM0, "pv0")
        .variable(filamat::MaterialBuilder::Variable::CUSTOM1, "pv1")
        .variable(filamat::MaterialBuilder::Variable::CUSTOM2, "pv2")
        .parameter("data", backend::SamplerType::SAMPLER_2D, backend::SamplerFormat::FLOAT, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("color", backend::SamplerType::SAMPLER_2D)
        .parameter("color2", backend::SamplerType::SAMPLER_2D)
        .parameter("detail", backend::SamplerType::SAMPLER_2D)
        .parameter("inst", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cam", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("back", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("wind", backend::UniformType::FLOAT4)
        .parameter("band", backend::UniformType::FLOAT4)
        .parameter("shape", backend::UniformType::FLOAT4)
        .parameter("look", backend::UniformType::FLOAT4)
        .parameter("more", backend::UniformType::FLOAT4)
        .parameter("benders", 8, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH);
    if (!pre) b.parameter("cloudA", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cloudB", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cloudN", backend::SamplerType::SAMPLER_2D)
        .parameter("water", 20, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("waterT", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("wthr", 4, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("rainOcc", backend::SamplerType::SAMPLER_2D);
    b.materialVertex(v.c_str()).material(f.c_str());
    if (!pre) cloud_parts(b);
    return build_package(b, pre ? "EyescirePlantDepth" : "EyescirePlant");
}

struct PlantVtx { float p[3]; float q[4]; float uv[2]; unsigned char c[4]; };

bool plant_mesh(GpuMesh& g, const std::vector<PlantVtx>& vs, const uint32_t* ix, uint32_t ni) {
    if (vs.empty() || !ni) return false;
    auto* vh = new std::vector<unsigned char>((const unsigned char*)vs.data(), (const unsigned char*)(vs.data() + vs.size()));
    VertexBuffer* vb = VertexBuffer::Builder().vertexCount((uint32_t)vs.size()).bufferCount(1)
        .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, sizeof(PlantVtx))
        .attribute(VertexAttribute::TANGENTS, 0, VertexBuffer::AttributeType::FLOAT4, 12, sizeof(PlantVtx))
        .attribute(VertexAttribute::UV0, 0, VertexBuffer::AttributeType::FLOAT2, 28, sizeof(PlantVtx))
        .attribute(VertexAttribute::COLOR, 0, VertexBuffer::AttributeType::UBYTE4, 36, sizeof(PlantVtx))
        .normalized(VertexAttribute::COLOR).build(*A->engine);
    if (!vb) { delete vh; return false; }
    vb->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(vh->data(), vh->size(), free_buf, vh));
    const bool small = vs.size() < 65536;
    auto* ih = new std::vector<unsigned char>((size_t)ni * (small ? 2 : 4));
    for (uint32_t i = 0; i < ni; ++i) { if (small) { uint16_t s = (uint16_t)ix[i]; std::memcpy(&(*ih)[i * 2], &s, 2); } else std::memcpy(&(*ih)[i * 4], ix + i, 4); }
    IndexBuffer* ib = IndexBuffer::Builder().indexCount(ni).bufferType(small ? IndexBuffer::IndexType::USHORT : IndexBuffer::IndexType::UINT).build(*A->engine);
    if (!ib) { delete ih; A->engine->destroy(vb); return false; }
    ib->setBuffer(*A->engine, IndexBuffer::BufferDescriptor(ih->data(), ih->size(), free_buf, ih));
    g.vb = vb; g.ib = ib; g.count = ni;
    return true;
}

bool plant_ready() {
    if (g_plant.tried) return g_plant.ok;
    g_plant.tried = true;
    g_plant.mat = make_plant_mat(false);
    g_plant.depthMat = make_plant_mat(true);
    std::vector<PlantVtx> q;
    for (int i = 0; i < 4; ++i) { PlantVtx v{}; v.p[0] = (float)(i == 1 || i == 2); v.p[1] = (float)(i > 1); v.q[3] = 1.f; v.c[0] = v.c[3] = 255; q.push_back(v); }
    const uint32_t ix[6] = { 0, 1, 2, 0, 2, 3 };
    g_plant.ok = g_plant.mat && g_plant.depthMat && plant_mesh(g_plant.quad, q, ix, 6);
    if (!g_plant.ok) note("plants: material or mesh failed");
    return g_plant.ok;
}

void plant_free(PlantSet& s) {
    for (Texture* t : s.tex) if (t) A->engine->destroy(t);
    for (GpuMesh& m : s.mesh) destroy_mesh(m);
    for (Texture* t : s.data) if (t) A->engine->destroy(t);
    if (s.castData) A->engine->destroy(s.castData);
    if (s.coverTex) A->engine->destroy(s.coverTex);
    if (g_cover.tex == s.coverTex) g_cover = GroundCover();
}
void plant_gc() {
    for (auto it = g_plant.sets.begin(); it != g_plant.sets.end();) {
        if (A->frameNo - it->second.lastFrame > 600) { plant_free(it->second); it = g_plant.sets.erase(it); }
        else ++it;
    }
}
void plant_shutdown() {
    for (auto& kv : g_plant.sets) plant_free(kv.second);
    g_plant.sets.clear();
    destroy_mesh(g_plant.quad);
    if (g_plant.mat) A->engine->destroy(g_plant.mat);
    if (g_plant.depthMat) A->engine->destroy(g_plant.depthMat);
    g_plant = PlantState();
}

int64_t plant_key(int i, int j) { return ((int64_t)i << 32) ^ (uint32_t)j; }

/* U: world units a metre. Positions become world units with z toward the viewer. */
bool plants_read(PlantSet& s, const unsigned char* b, size_t n, float U) {
    /* "ESPLANTZ", how many blocks, each one's size open and packed, and the
       blocks: everything else, where things stand, the cover map, and what is
       solid (for the physics, filament_draw.inl) */
    std::vector<unsigned char> open;
    {
        auto rd = [&](size_t o) { uint32_t v = 0; if (o + 4 <= n) std::memcpy(&v, b + o, 4); return v; };
        if (n < 12 || std::memcmp(b, "ESPLANTZ", 8) != 0) return false;
        const uint32_t k = rd(8);
        size_t from = 12 + 8 * (size_t)k, sum = 0;
        if (k < 3 || k > 64 || from > n) return false;
        for (uint32_t i = 0; i < 3; ++i) sum += rd(12 + 8 * i);
        if (sum > (1ull << 30)) return false;
        open.resize(sum);
        size_t to = 0;
        std::vector<std::thread> work;
        std::atomic<bool> good{ true };
        for (uint32_t i = 0; i < 3; ++i) {
            const size_t raw = rd(12 + 8 * i), z = rd(16 + 8 * i);
            if (z > n - from) { good = false; break; }
            work.emplace_back([&good, raw, z, src = b + from, dst = open.data() + to]() {
                if (stbi_zlib_decode_buffer((char*)dst, (int)raw, (const char*)src, (int)z) != (int)raw) good = false;
            });
            from += z; to += raw;
        }
        for (auto& w : work) w.join();
        if (!good) return false;
        b = open.data(); n = open.size();
    }
    size_t at = 0;
    bool bad = false;
    auto take = [&](size_t k) -> const unsigned char* { if (bad || k > n - at) { bad = true; return nullptr; } const unsigned char* p = b + at; at += k; return p; };
    auto u32 = [&]() -> uint32_t { uint32_t v = 0; if (auto* p = take(4)) std::memcpy(&v, p, 4); return v; };
    auto f32 = [&]() -> float { float v = 0; if (auto* p = take(4)) std::memcpy(&v, p, 4); return std::isfinite(v) ? v : 0.f; };
    const uint32_t nt = u32(), nm = u32(), nk = u32(), ng = u32(), np = u32(), cn = u32();
    if (bad || nt > 512 || nm > 4096 || nk > 1024 || ng > 256 || np > 4000000 || cn > 8192) return false;
    s.x0 = f32(); s.z0 = f32(); s.size = std::max(f32(), 1.f);
    s.density = std::clamp(f32(), 0.f, 400.f); s.near = std::clamp(f32(), 0.5f, 50.f); s.reach = std::clamp(f32(), 0.f, 300.f); s.farEnd = std::clamp(f32(), 10.f, 5000.f);
    for (float& c : s.green) c = f32();
    for (float& c : s.dry) c = f32();
    for (uint32_t i = 0; i < nt; ++i) {
        const uint32_t w = u32(), h = u32(), lv = u32(), fmt = u32();
        if (bad || w < 4 || h < 4 || w > 8192 || h > 8192 || w % 4 || h % 4 || lv < 1 || lv > 14) return false;
        Texture* t = Texture::Builder().width(w).height(h).levels((uint8_t)lv).sampler(Texture::Sampler::SAMPLER_2D)
            .format(fmt ? Texture::InternalFormat::DXT5_RGBA : Texture::InternalFormat::DXT5_SRGBA).build(*A->engine);
        s.tex.push_back(t);
        for (uint32_t l = 0; l < lv; ++l) {
            const uint32_t lw = std::max(1u, w >> l), lh = std::max(1u, h >> l);
            const size_t sz = (size_t)((lw + 3) / 4) * ((lh + 3) / 4) * 16;
            const unsigned char* p = take(sz);
            if (!p) return false;
            if (!t) continue;
            auto* by = new std::vector<unsigned char>(p, p + sz);
            t->setImage(*A->engine, l, Texture::PixelBufferDescriptor(by->data(), by->size(),
                fmt ? backend::CompressedPixelDataType::DXT5_RGBA : backend::CompressedPixelDataType::DXT5_SRGBA, (uint32_t)sz, free_buf, by));
        }
    }
    std::vector<std::pair<std::vector<PlantVtx>, std::vector<uint32_t>>> kept;
    std::unordered_map<int, int> thin;
    for (uint32_t i = 0; i < nm; ++i) {
        const uint32_t nv = u32(), ni = u32();
        if (bad || nv > 4000000 || ni > 12000000) return false;
        const unsigned char* vp = take((size_t)nv * 32);
        const unsigned char* ip = take((size_t)ni * 4);
        if (bad) return false;
        std::vector<PlantVtx> vs(nv);
        for (uint32_t k = 0; k < nv; ++k) {
            const unsigned char* p = vp + (size_t)k * 32;   /* position 3f, normal and tangent 4 signed bytes each, uv 2f, paint 4 bytes */
            PlantVtx& o = vs[k];
            std::memcpy(o.p, p, 12);
            const signed char* q = (const signed char*)p + 12;
            float3 nn = normalize(float3{ q[0] / 127.f, q[1] / 127.f, q[2] / 127.f } + float3{ 0, 1e-5f, 0 });
            float3 t{ q[4] / 127.f, q[5] / 127.f, q[6] / 127.f };
            t = t - nn * dot(t, nn);
            t = length(t) > 1e-3f ? normalize(t) : normalize(cross(std::abs(nn.y) < 0.9f ? float3{ 0, 1, 0 } : float3{ 1, 0, 0 }, nn));
            quatf qt = mat3f::packTangentFrame(mat3f{ t, cross(nn, t) * (q[7] < 0 ? -1.f : 1.f), nn });
            o.q[0] = qt.x; o.q[1] = qt.y; o.q[2] = qt.z; o.q[3] = qt.w;
            std::memcpy(o.uv, p + 20, 8);
            std::memcpy(o.c, p + 28, 4);
        }
        std::vector<uint32_t> ix(ni);
        if (ni) std::memcpy(ix.data(), ip, (size_t)ni * 4);
        for (uint32_t k : ix) if (k >= nv) return false;
        GpuMesh g;
        plant_mesh(g, vs, ix.data(), ni);
        s.mesh.push_back(g);
        kept.push_back({ std::move(vs), std::move(ix) });
    }
    auto tex = [&](uint32_t v) { int t = (int)v; if (t >= (int)nt) bad = true; return t; };
    for (uint32_t i = 0; i < nk; ++i) {
        PlantKind k;
        k.cls = (int)u32(); k.H = f32(); k.R = f32(); k.sway = f32();
        for (float& e : k.end) e = f32() * U;
        for (float& e : k.tint) e = f32();
        k.farColor = tex(u32()); k.farData = tex(u32()); k.farTall = f32() * U;
        k.H *= U; k.R *= U;
        for (auto& l : k.lod) {
            const uint32_t c = u32();
            if (bad || c > 16) return false;
            for (uint32_t j = 0; j < c; ++j) {
                PlantPart p;
                p.mesh = (int)u32(); p.color = tex(u32()); p.color2 = tex(u32()); p.data = tex(u32()); p.leafy = (int)u32();
                if (p.mesh < 0 || p.mesh >= (int)nm || p.color < 0 || p.color2 < 0 || p.data < 0) return false;
                l.push_back(p);
            }
        }
        /* Every shadow map draws all of these once more, and nobody counts the
           leaves of a shadow: one triangle in four, twice as large. */
        for (const PlantPart& q : k.cls == 1 ? std::vector<PlantPart>() : k.lod[kPlantLods - 1]) {
            const std::vector<PlantVtx>& vs = kept[(size_t)q.mesh].first;
            const std::vector<uint32_t>& ix = kept[(size_t)q.mesh].second;
            PlantPart d = q;
            if (q.leafy && ix.size() > 900 && thin.count(q.mesh)) d.mesh = thin[q.mesh];
            else if (q.leafy && ix.size() > 900) {
                std::vector<PlantVtx> v2;
                std::vector<uint32_t> i2;
                for (size_t t = 0; t + 2 < ix.size(); t += 12) {
                    const PlantVtx* c[3] = { &vs[ix[t]], &vs[ix[t + 1]], &vs[ix[t + 2]] };
                    for (int a = 0; a < 3; ++a) {
                        PlantVtx v = *c[a];
                        for (int b = 0; b < 3; ++b) { const float m = (c[0]->p[b] + c[1]->p[b] + c[2]->p[b]) / 3.f; v.p[b] = m + (v.p[b] - m) * 1.9f; }
                        i2.push_back((uint32_t)v2.size());
                        v2.push_back(v);
                    }
                }
                GpuMesh g;
                plant_mesh(g, v2, i2.data(), (uint32_t)i2.size());
                d.mesh = thin[q.mesh] = (int)s.mesh.size();
                s.mesh.push_back(g);
            }
            k.dark.push_back(d);
        }
        s.kind.push_back(std::move(k));
    }
    kept.clear();
    float sum = 0;
    for (uint32_t i = 0; i < ng; ++i) {
        PlantTuft g;
        g.kind = (int)u32(); g.share = std::max(f32(), 0.f); g.dry = f32(); g.size0 = f32(); g.size1 = f32();
        if (g.kind < 0 || g.kind >= (int)nk) return false;
        sum += g.share;
        s.tuft.push_back(g);
    }
    (void)sum;
    for (uint32_t i = 0; i < np; ++i) {
        float v[9];
        for (float& q : v) q = f32();   /* x, up, north, size, turn, slope, dry, snow, kind */
        PlantPlaced p{ { v[0] * U, v[1] * U, -v[2] * U, v[3], v[4], v[5], v[6], v[7] }, (int)v[8] };
        if (p.kind < 0 || p.kind >= (int)nk) return false;
        s.placed[plant_key((int)std::floor(p.o.x / (64 * U)), (int)std::floor(p.o.z / (64 * U)))].push_back(p);
    }
    const unsigned char* c = take((size_t)cn * cn * 4);
    if (bad) return false;
    s.coverN = (int)cn;
    if (cn) {
        s.cover.assign(c, c + (size_t)cn * cn * 4);   /* rows from the south: grass, dry, path, snow */
        /* what stands over the ground: trees in red, bushes in green. Little
           grass grows under trees, and the ground there is needles. */
        std::vector<unsigned char> over((size_t)cn * cn * 4, 0);
        for (const auto& sq : s.placed)
            for (const PlantPlaced& p : sq.second) {
                const PlantKind& k = s.kind[(size_t)p.kind];
                bool leafy = false;
                for (const PlantPart& q : k.lod[0]) leafy = leafy || q.leafy;
                if (!leafy || k.cls == 1) continue;
                const int ch = k.cls == 0 ? 0 : 1;
                const float per = cn / s.size, r = std::max((ch ? 1.5f : 4.2f) * p.o.s, 1.2f) * per;
                const float u = (p.o.x / U - s.x0) * per - 0.5f, v = (-p.o.z / U - s.z0) * per - 0.5f;
                for (int j = std::max(0, (int)(v - r)); j <= std::min((int)cn - 1, (int)(v + r) + 1); ++j)
                    for (int i = std::max(0, (int)(u - r)); i <= std::min((int)cn - 1, (int)(u + r) + 1); ++i) {
                        const float d = std::sqrt((i - u) * (i - u) + (j - v) * (j - v)) / r;
                        if (d >= 1.f) continue;
                        unsigned char& o = over[((size_t)j * cn + i) * 4 + ch];
                        const float a = 0.85f * (1.f - d * d);
                        o = (unsigned char)(255.f - (255.f - o) * (1.f - a));
                    }
            }
        s.canopy.resize((size_t)cn * cn);
        for (size_t i = 0; i < s.canopy.size(); ++i) s.canopy[i] = over[i * 4];
        for (size_t i = 0; i < (size_t)cn * cn; ++i) s.cover[i * 4] = (unsigned char)(s.cover[i * 4] * (1.f - 0.62f * over[i * 4] / 255.f));
        s.coverTex = Texture::Builder().width(cn).height(cn * 2).levels(1).sampler(Texture::Sampler::SAMPLER_2D).format(Texture::InternalFormat::RGBA8).build(*A->engine);
        auto* by = new std::vector<unsigned char>(s.cover);
        by->insert(by->end(), over.begin(), over.end());
        if (s.coverTex) s.coverTex->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(by->data(), by->size(), Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, by));
        else delete by;
    }
    s.x0 *= U; s.z0 *= -U; s.size *= U;
    return true;
}

/* The ground at x, z and how it slopes; false over no terrain. */
bool plant_ground(float x, float z, float& y, float2& slope) {
    for (const auto& kv : g_terr.recs) {
        const TerrRec& r = kv.second;
        if (r.N < 2 || A->frameNo - r.lastFrame > 2) continue;
        const float u = (x - r.org.x) / r.W, w = (r.org.z - z) / r.D;
        if (u < 0.f || u > 1.f || w < 0.f || w > 1.f || r.h.size() != (size_t)r.N * r.N) continue;
        const float gx = u * (r.N - 1), gy = w * (r.N - 1);
        const int i = std::min((int)gx, r.N - 2), j = std::min((int)gy, r.N - 2);
        const float fx = gx - i, fy = gy - j;
        const float* h = r.h.data() + (size_t)j * r.N + i;
        const float a = h[0], b = h[1], c = h[r.N], d = h[r.N + 1];
        /* the two triangles the ground is drawn with (terr_build_ibs) */
        float dx, dy;
        if (fx + fy <= 1.f) { dx = b - a; dy = c - a; y = a + dx * fx + dy * fy; }
        else { dx = d - c; dy = d - b; y = d - dx * (1 - fx) - dy * (1 - fy); }
        y += r.org.y;
        slope = float2{ dx * (r.N - 1) / r.W, -dy * (r.N - 1) / r.D };
        return true;
    }
    return false;
}

/* The cover map at a place: grass, dry, path, snow, 0..255. */
void plant_cover(const PlantSet& s, float x, float z, float out[4]) {
    const int N = s.coverN;
    const float u = std::clamp((x - s.x0) / s.size * N - 0.5f, 0.f, N - 1.001f), v = std::clamp((s.z0 - z) / s.size * N - 0.5f, 0.f, N - 1.001f);
    const int i = (int)u, j = (int)v;
    const float fx = u - i, fy = v - j;
    const unsigned char* p = s.cover.data() + ((size_t)j * N + i) * 4;
    for (int k = 0; k < 4; ++k)
        out[k] = (p[k] * (1 - fx) + p[k + 4] * fx) * (1 - fy) + (p[N * 4 + k] * (1 - fx) + p[N * 4 + 4 + k] * fx) * fy;
}

float plant_slope_pack(float2 s) {
    auto q = [](float v) { return std::floor(std::clamp(v * 127.5f + 127.5f, 0.f, 255.f)); };
    return q(s.x) * 256.f + q(s.y);
}

float plant_noise(float x, float y) {
    auto hash = [](int a, int b) { uint32_t h = (uint32_t)a * 374761393u + (uint32_t)b * 668265263u; h = (h ^ (h >> 13)) * 1274126177u; return ((h ^ (h >> 16)) & 0xffff) / 65535.f; };
    const int i = (int)std::floor(x), j = (int)std::floor(y);
    float fx = x - i, fy = y - j;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    return (hash(i, j) * (1 - fx) + hash(i + 1, j) * fx) * (1 - fy) + (hash(i, j + 1) * (1 - fx) + hash(i + 1, j + 1) * fx) * fy;
}

/* Tries places in a square until it has tried `want`; more later only adds. */
void plant_grow(PlantSet& s, PlantCell& c, int ci, int cj, int want, int most, float U) {
    const float C = kPlantCell * U;
    if (!c.n) { c.rng = ((uint32_t)ci * 73856093u) ^ ((uint32_t)cj * 19349663u) ^ 0x9e3779b9u; if (!c.rng) c.rng = 1; c.lo = 1e9f; c.hi = -1e9f; }
    auto rnd = [&]() { c.rng ^= c.rng << 13; c.rng ^= c.rng >> 17; c.rng ^= c.rng << 5; return (c.rng >> 8) / 16777216.f; };
    for (; c.n < want; ++c.n) {
        const float x = (ci + rnd()) * C, z = (cj + rnd()) * C, r0 = rnd(), r1 = rnd(), r2 = rnd(), r3 = rnd();
        float cv[4];
        plant_cover(s, x, z, cv);
        /* clumps: full in places, bare in others, and ragged along a path */
        const float mx = x / U, mz = z / U;
        const float clump = plant_noise(mx * 0.35f, mz * 0.35f) * 0.6f + plant_noise(mx * 1.1f + 40.f, mz * 1.1f) * 0.4f;
        const float path = (cv[2] - 127.5f) / 16.f + (clump - 0.5f) * 1.5f + (r3 - 0.5f) * 0.5f;   /* metres into the path */
        const float grow = cv[0] / 255.f * std::clamp(0.35f + 1.5f * clump, 0.f, 1.f) * std::clamp(-path * 1.4f, 0.f, 1.f);
        if (r0 >= grow) continue;
        float y; float2 sl;
        if (!plant_ground(x, z, y, sl) || length(sl) > 1.3f) continue;
        const float dryN = plant_noise(mx * 0.16f + 9.f, mz * 0.16f) * 0.7f + plant_noise(mx * 0.5f, mz * 0.5f + 17.f) * 0.3f;
        const float dry = std::clamp((cv[1] / 255.f - dryN) * 2.5f + 0.5f + (r2 - 0.5f) * 0.9f, 0.f, 1.f);
        /* what does not care for dry or wet (ferns) likes the shade of trees */
        float wood = 1.f;
        if (!s.canopy.empty()) {
            const int N = s.coverN, pi = std::clamp((int)((x - s.x0) / s.size * N), 0, N - 1), pj = std::clamp((int)((s.z0 - z) / s.size * N), 0, N - 1);
            wood = 1.f + 45.f * s.canopy[(size_t)pj * N + pi] / 255.f * (plant_noise(mx * 0.09f + 3.f, mz * 0.09f) > 0.5f ? 1.f : 0.25f);
        }
        float sum = 0.f;
        for (const PlantTuft& t : s.tuft) sum += t.share * (t.dry < 0.f ? wood : std::max(0.03f, 1.f - std::abs(t.dry - dry) * 1.3f));
        float pick = r1 * sum;
        const PlantTuft* g = nullptr;
        for (const PlantTuft& t : s.tuft) { g = &t; pick -= t.share * (t.dry < 0.f ? wood : std::max(0.03f, 1.f - std::abs(t.dry - dry) * 1.3f)); if (pick <= 0.f) break; }
        if (!g) continue;
        PlantCell::One o;
        o.kind = g->kind;
        o.rank = (c.n + 0.5f) / most;
        const float size = (g->size0 + (g->size1 - g->size0) * r2) * (0.65f + 0.7f * clump) * (0.55f + 0.45f * std::min(cv[0] / 160.f, 1.f)) * (path > -0.6f ? 0.7f : 1.f);
        o.o = { x, y - 0.01f * U, z, size, r3 * 6.2831853f, plant_slope_pack(sl), dry, cv[3] / 255.f };
        c.lo = std::min(c.lo, y); c.hi = std::max(c.hi, y);
        c.all.push_back(o);
    }
}

Texture* plant_data(const std::vector<PlantOne>& v, Texture* t, int& cap) {
    const int need = std::max(1, ((int)v.size() + kPlantRow - 1) / kPlantRow);
    if (t && cap < need) { A->engine->destroy(t); t = nullptr; }
    if (!t) {
        cap = need + need / 4 + 2;
        t = Texture::Builder().width(kPlantRow * 2).height((uint32_t)cap).levels(1).sampler(Texture::Sampler::SAMPLER_2D).format(Texture::InternalFormat::RGBA32F).build(*A->engine);
    }
    if (!t) return nullptr;
    auto* by = new std::vector<unsigned char>((size_t)need * kPlantRow * sizeof(PlantOne), 0);
    if (!v.empty()) std::memcpy(by->data(), v.data(), v.size() * sizeof(PlantOne));
    t->setImage(*A->engine, 0, 0, 0, kPlantRow * 2, (uint32_t)need, Texture::PixelBufferDescriptor(by->data(), by->size(), Texture::Format::RGBA, Texture::Type::FLOAT, free_buf, by));
    return t;
}

/* p: world units a metre, grass amount 0..1, grass reach 0..1, tree reach 0..1 */
void plants_list(PlantSet& s, const float* p) {
    const float U = p[0];
    const float3 eye{ (float)A->eye.x, (float)A->eye.y, (float)A->eye.z };
    const float3 fwd = (float3)A->camera->getForwardVector();
    const float lens = (float)A->camera->getProjectionMatrix()[1][1] + 100.f * (float)A->camera->getProjectionMatrix()[0][0];
    const float C = kPlantCell * U, reach = s.reach * std::clamp(p[2], 0.1f, 1.f) * U, amount = std::clamp(p[1], 0.f, 1.f);
    float4 pl[6];
    const Frustum fr = A->camera->getFrustum();
    for (int i = 0; i < 6; ++i) pl[i] = fr.getNormalizedPlane((Frustum::Plane)i);
    auto inView = [&](const float3& c, float r) { for (const float4& e : pl) if (dot(e.xyz, c) + e.w > r) return false; return true; };
    static std::vector<std::vector<PlantOne>> bin;   /* by kind and level; level 3 the picture */
    bin.resize(s.kind.size() * 4);
    for (auto& b : bin) b.clear();

    /* grass: squares from near to far, a few milliseconds of new ones a frame */
    if (!s.cover.empty() && !s.tuft.empty() && amount > 0.f) {
        const int most = std::max(1, (int)(s.density * kPlantCell * kPlantCell));
        static std::vector<std::pair<float, int64_t>> ring;
        ring.clear();
        const int ic = (int)std::floor(eye.x / C), jc = (int)std::floor(eye.z / C), K = (int)std::ceil(reach / C);
        for (int j = -K; j <= K; ++j)
            for (int i = -K; i <= K; ++i) {
                const float gx = std::max({ (ic + i) * C - eye.x, eye.x - (ic + i + 1) * C, 0.f }), gz = std::max({ (jc + j) * C - eye.z, eye.z - (jc + j + 1) * C, 0.f });
                const float d = std::sqrt(gx * gx + gz * gz);
                if (d < reach) ring.push_back({ d, plant_key(ic + i, jc + j) });
            }
        std::sort(ring.begin(), ring.end());
        const auto t0 = std::chrono::steady_clock::now();
        const bool fresh = s.cells.empty();
        bool late = false;
        for (auto& [d, key] : ring) {
            const int ci = (int)(key >> 32), cj = (int)(uint32_t)key;
            PlantCell& c = s.cells[key];
            c.seen = A->frameNo;
            const int want = std::max(8, (int)(most * amount * std::min(1.f, s.near * U / std::max(d, 0.01f)) * 1.15f));
            if (c.n < want && !late) {
                plant_grow(s, c, ci, cj, want, most, U);
                late = !fresh && std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > 0.0025;
            } else if (c.n < want) s.due = true;
            if (c.all.empty()) continue;
            const float3 mid{ (ci + 0.5f) * C, 0.5f * (c.lo + c.hi), (cj + 0.5f) * C };
            if (!inView(mid, 0.71f * C + 0.5f * (c.hi - c.lo) + U + 0.03f * d)) continue;
            for (const PlantCell::One& o : c.all) {
                const float3 g = float3{ o.o.x, o.o.y, o.o.z } - eye;
                const float od = length(g);
                const float full = amount * std::min(1.f, s.near * U / od);
                if (o.rank > full * 1.02f) { if (d > 2 * C) break; continue; }   /* the rest of the square is sparser still */
                if (od > reach) continue;
                const PlantKind& k = s.kind[(size_t)o.kind];
                PlantOne v = o.o;
                /* the last to go shrink away, and the ones that stay grow to fill the gaps */
                v.s *= std::clamp((full - o.rank) / (0.2f * full), 0.f, 1.f) * std::clamp((reach - od) / (0.25f * reach), 0.f, 1.f) * (1.f + 0.022f * std::clamp(od / U - 12.f, 0.f, 45.f));
                if (v.s < 0.05f) continue;
                for (int l = 0; l < kPlantLods; ++l) {
                    const float hi = l == kPlantLods - 1 ? 1e9f : k.end[l], lo = l ? k.end[l - 1] : 0.f, fw = 1.2f * U;
                    if (od < hi + 0.5f * fw && (l == 0 || od > lo - 0.5f * fw)) bin[(size_t)o.kind * 4 + l].push_back(v);
                }
            }
        }
        /* squares left behind */
        if (s.cells.size() > ring.size() * 2 + 64)
            for (auto it = s.cells.begin(); it != s.cells.end();) { if (it->second.seen != A->frameNo) it = s.cells.erase(it); else ++it; }
    }

    /* trees and rocks */
    const float farEnd = s.farEnd * std::clamp(p[3], 0.1f, 1.f) * U, B = 64 * U;
    const bool cast = A->shadows != 0 && length(eye - s.shEye) > 3.f * U;
    static std::vector<std::vector<PlantOne>> dark;
    if (cast) { dark.resize(s.kind.size() * 4); for (auto& b : dark) b.clear(); }
    static std::vector<std::pair<float, const PlantPlaced*>> order;
    order.clear();
    const int bi = (int)std::floor(eye.x / B), bj = (int)std::floor(eye.z / B), BK = (int)std::ceil(farEnd / B);
    for (int j = -BK; j <= BK; ++j)
        for (int i = -BK; i <= BK; ++i) {
            auto it = s.placed.find(plant_key(bi + i, bj + j));
            if (it == s.placed.end()) continue;
            const float gx = std::max({ (bi + i) * B - eye.x, eye.x - (bi + i + 1) * B, 0.f }), gz = std::max({ (bj + j) * B - eye.z, eye.z - (bj + j + 1) * B, 0.f });
            const float sd = std::sqrt(gx * gx + gz * gz);
            const bool close = cast && sd < 90.f * U;
            if (sd > farEnd) continue;
            const float3 mid{ (bi + i + 0.5f) * B, 0.f, (bj + j + 0.5f) * B };
            bool seen = true;
            for (int q = 0; q < 6 && seen; ++q) if (std::abs(pl[q].y) < 0.5f && pl[q].x * mid.x + pl[q].z * mid.z + pl[q].w > 0.72f * B + 16.f * U + std::abs(pl[q].y) * (std::abs(eye.y) + 400.f * U)) seen = false;
            if (!seen && !close) continue;
            for (const PlantPlaced& o : it->second) {
                const PlantKind& k = s.kind[(size_t)o.kind];
                const float H = k.H * o.o.s;
                const float3 at{ o.o.x, o.o.y + std::min(0.5f * H, 4.f * U), o.o.z };
                const float od = length(at - eye);
                if (close && od < (k.cls == 2 && H < 2.f * U ? 25.f : 70.f) * U) dark[(size_t)o.kind * 4 + (od < 9.f * U ? 1 : 2)].push_back(o.o);
                if (!seen || od > farEnd || (k.cls == 2 && od > k.end[2] * std::max(o.o.s, 0.5f))) continue;
                const float rad = std::sqrt(k.R * k.R + 0.25f * k.H * k.H) * o.o.s * 1.1f + 0.5f * U + 0.03f * od;
                if (!inView(float3{ o.o.x, o.o.y + 0.5f * H, o.o.z }, rad)) continue;
                order.push_back({ od, &o });
            }
        }
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });   /* near ones hide the rest */
    for (auto& [od, o] : order) {
        const PlantKind& k = s.kind[(size_t)o->kind];
        const int last = k.farColor >= 0 ? 4 : 3;
        for (int l = 0; l < last; ++l) {
            const float fw = (k.cls == 2 ? 2.f : 6.f) * U, lo = l ? k.end[l - 1] : 0.f, hi = l == last - 1 ? 1e9f : k.end[l];
            if (od < hi + 0.5f * fw && (l == 0 || od > lo - 0.5f * fw)) bin[(size_t)o->kind * 4 + l].push_back(o->o);
        }
    }
    static std::vector<PlantOne> rows;
    auto lay = [&](std::vector<std::vector<PlantOne>>& from, std::vector<PlantDraw>& to) {
        rows.clear(); to.clear();
        for (size_t b = 0; b < from.size(); ++b) {
            if (from[b].empty()) continue;
            for (size_t a = 0; a < from[b].size(); a += 30000) to.push_back({ (int)(b / 4), (int)(b % 4), (int)(rows.size() + a), (int)std::min<size_t>(30000, from[b].size() - a) });
            rows.insert(rows.end(), from[b].begin(), from[b].end());
        }
    };
    lay(bin, s.draws);
    s.at = (s.at + 1) % (3 * std::clamp(A->part.n, 1, 4));
    s.data[s.at] = plant_data(rows, s.data[s.at], s.dataH[s.at]);
    if (cast) {
        lay(dark, s.casts);
        if (s.castData) A->junkTex.push_back(s.castData);
        int cap = 0;
        s.castData = plant_data(rows, nullptr, cap);
        s.shEye = eye;
    }
    s.eye = eye; s.fwd = fwd; s.lens = lens; s.part = A->part.i;
}

/* who: as in tree_draw_for; 0 is grass, which the eye sees and nothing else */
void plant_draw(PlantSet& s, const PlantDraw& d, Texture* data, int who, const float* p) {
    const PlantKind& k = s.kind[(size_t)d.kind];
    const float U = p[0];
    const bool pic = d.lod == 3, tuft = k.cls == 1;
    static const std::vector<PlantPart> one{ PlantPart{ -1, 0, 0, 0, 1 } };
    const int lod = std::min(d.lod, kPlantLods - 1);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - A->t0).count();
    const float last = k.farColor >= 0 ? 3 : 2, fw = (tuft ? 1.2f : k.cls == 2 ? 2.f : 6.f) * U;
    const float lo = d.lod ? k.end[d.lod - 1] : 0.f, hi = d.lod >= last ? 1e9f : k.end[d.lod];
    const float3 eye{ (float)A->eye.x, (float)A->eye.y, (float)A->eye.z };
    const float3 r{ (s.farEnd + 50.f) * U, 60.f * U, (s.farEnd + 50.f) * U };
    const Box box = tuft || who == 2 ? Box().set(eye - float3{ 90 * U, 40 * U, 90 * U }, eye + float3{ 90 * U, 40 * U, 90 * U }) : Box().set(eye - r, eye + r);
    for (const PlantPart& q : pic ? one : who == 2 && lod == kPlantLods - 1 && !k.dark.empty() ? k.dark : k.lod[lod]) {
        const GpuMesh& m = pic ? g_plant.quad : s.mesh[(size_t)q.mesh];
        if (!m.vb) continue;
        MaterialInstance* mi = who == 3 ? g_plant.depthMat->createInstance() : part_mi(g_plant.mat);
        if (who == 1) { mi->setDepthWrite(false); mi->setPolygonOffset(-2.f, -2.f); }
        auto t = [&](int i) { return i >= 0 && s.tex[(size_t)i] ? s.tex[(size_t)i] : A->white; };
        const double3 back = A->camera->getModelMatrix()[2].xyz;
        mi->setParameter("data", data, A->sampEdge);
        mi->setParameter("color", t(pic ? k.farColor : q.color), A->samp);
        mi->setParameter("color2", t(pic ? k.farColor : q.color2), A->samp);
        mi->setParameter("detail", t(pic ? k.farData : q.data), A->samp);
        mi->setParameter("inst", float4{ (float)d.start, pic ? 1.f : tuft ? 3.f : k.cls == 2 ? 2.f : 0.f, (float)(who == 3 ? 1 : who), (float)A->benderCount });
        mi->setParameter("cam", float4{ eye, (float)std::fmod(secs, 3600.0) });
        mi->setParameter("back", float4{ (float)back.x, (float)back.y, (float)back.z, U });
        mi->setParameter("wind", float4{ A->windDir[0], A->windDir[1], A->windStr, (float)A->windRoll });
        mi->setParameter("band", float4{ lo, hi, fw, 0.f });
        mi->setParameter("shape", float4{ k.H, k.R, k.sway, k.farTall });
        mi->setParameter("look", float4{ k.tint[0], k.tint[1], k.tint[2], q.color2 != q.color ? 1.f : 0.f });
        mi->setParameter("more", float4{ q.leafy ? 1.f : 0.f, 0.f, 0.f, 0.f });
        float4 bend[8];
        for (int i = 0; i < 8; ++i) bend[i] = i < A->benderCount ? float4{ A->benders[i][0], A->benders[i][1], A->benders[i][2], A->benders[i][3] } : float4{ 0, -1e6f, 0, 0 };
        mi->setParameter("benders", bend, 8);
        if (who != 3) cloud_bind(mi);
        add_instanced(m, mat4f(), mi, d.count, who == 2, who == 2 ? 1 : kLayerEye, box, who == 3 ? 3 : 4, who != 3);
    }
}

/* Returns 0 when it needs the file's bytes. */
int plants_submit(unsigned long long key, const unsigned char* bytes, size_t n, const float* p) {
    auto it = g_plant.sets.find(key);
    if (it == g_plant.sets.end()) {
        if (!bytes) return 0;
        PlantSet& s = g_plant.sets[key];
        s.lastFrame = A->frameNo;
        if (!plant_ready()) return 1;   /* stays empty: the file is not asked for again */
        if (!plants_read(s, bytes, n, p[0])) { plant_free(s); s = PlantSet(); s.lastFrame = A->frameNo; note("plants: the file is damaged or from another version"); }
        return 1;
    }
    PlantSet& s = it->second;
    s.lastFrame = A->frameNo;
    if (s.kind.empty() || !g_plant.ok) return 1;
    if (s.coverTex) g_cover = { s.coverTex, s.x0, s.z0, s.size, p[0], { s.green[0], s.green[1], s.green[2] }, { s.dry[0], s.dry[1], s.dry[2] }, A->frameNo };
    const float3 eye{ (float)A->eye.x, (float)A->eye.y, (float)A->eye.z };
    const float3 fwd = (float3)A->camera->getForwardVector();
    const float lens = (float)A->camera->getProjectionMatrix()[1][1] + 100.f * (float)A->camera->getProjectionMatrix()[0][0];
    if (s.due || s.part != A->part.i || s.lens != lens || length(eye - s.eye) > 0.12f * p[0] || dot(fwd, s.fwd) < 0.99985f) {
        s.due = false;
        plants_list(s, p);
    }
    if (Texture* t = s.data[s.at])
        for (const PlantDraw& d : s.draws) {
            /* a tree's picture is one board facing the eye: nothing to hide behind itself, and
               from far off the second step could miss the depth of the first and leave a hole */
            if (s.kind[(size_t)d.kind].cls || d.lod >= 2) plant_draw(s, d, t, 0, p);   /* only leaves need the two steps: the second one's
                depth offset lets a board seen edge-on through the wall before it */
            else { plant_draw(s, d, t, 3, p); plant_draw(s, d, t, 1, p); }
        }
    if (A->shadows && s.castData) for (const PlantDraw& d : s.casts) plant_draw(s, d, s.castData, 2, p);
    return 1;
}
