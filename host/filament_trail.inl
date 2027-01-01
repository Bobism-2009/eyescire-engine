/* Trail 3D (Filament): ribbons, tubes and beams built on the host each
   frame as world-space triangles with a color per vertex.

   Unlit trails use premultiplied blending, so one material covers both a
   plain see-through color (smoke, tire marks) and light that adds onto
   what is behind it (glow, lasers): the output alpha shrinks as the glow
   grows, and colors past 1 feed bloom. Lit trails are shaded by the
   scene's lights like a thin transparent surface, with the glow as
   emission. */

struct TrailState {
    bool tried = false, ok = false;
    Material* unlit = nullptr;
    Material* lit = nullptr;
};
TrailState g_trail;

const char* kTrailUnlit =
    "void material(inout MaterialInputs material) {"
    "  prepareMaterial(material);"
    "  vec4 c = getColor();"
    "  float k = materialParams.color.x;"
    "  float add = materialParams.color.y;"
    "  material.baseColor = vec4(c.rgb * c.a * k, c.a * (1.0 - add));"
    "}";

const char* kTrailLit =
    "void material(inout MaterialInputs material) {"
    "  prepareMaterial(material);"
    "  vec4 c = getColor();"
    /* Filament's transparent blend is premultiplied */
    "  material.baseColor = vec4(c.rgb * c.a, c.a);"
    "  material.roughness = 0.55;"
    "  material.metallic = 0.0;"
    "  material.reflectance = 0.3;"
    "  material.emissive = vec4(c.rgb * c.a * materialParams.emissive.x, 0.0);"
    "  if (ES_GI) giApply(material);"
    "}";

bool trail_ready() {
    if (g_trail.tried) return g_trail.ok;
    g_trail.tried = true;
    g_trail.unlit = make_mat("EyescireTrail", Shading::UNLIT, BlendingMode::TRANSPARENT, false, true,
                             VertexDomain::OBJECT, false, false, kTrailUnlit);
    std::string lit = std::string(kGiShader) + kTrailLit;
    g_trail.lit = make_mat("EyescireTrailLit", Shading::LIT, BlendingMode::TRANSPARENT, false, true,
                           VertexDomain::OBJECT, false, false, lit.c_str());
    g_trail.ok = g_trail.unlit && g_trail.lit;
    if (!g_trail.ok) note("trail: material failed");
    return g_trail.ok;
}

void trail_shutdown() {
    if (g_trail.unlit) A->engine->destroy(g_trail.unlit);
    if (g_trail.lit) A->engine->destroy(g_trail.lit);
    g_trail = TrailState();
}

static float trail_lin(float v) {
    v = std::clamp(v, 0.f, 1.f);
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}

/* fb_trail's body; the export itself is in filament_bridge.cpp, outside
   this file's unnamed namespace. */
void trail_submit(const float* pos, const float* nrm, const float* rgba, int count,
                  int lit, float glow, float additive) {
    if (!A || !A->engine || !pos || !nrm || !rgba || count < 3 || !trail_ready()) return;
    /* Bounds: the mesh is stored around its center and scaled by its
       largest half extent, so the renderable's unit box culls it right
       (a uniform scale keeps the normals true). */
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    for (int i = 0; i < count; ++i)
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], pos[i * 3 + k]);
            hi[k] = std::max(hi[k], pos[i * 3 + k]);
        }
    float c[3], h = 1e-3f;
    for (int k = 0; k < 3; ++k) {
        c[k] = 0.5f * (lo[k] + hi[k]);
        h = std::max(h, 0.5f * (hi[k] - lo[k]));
    }
    std::vector<quatf> q;
    build_tangents(pos, nrm, nullptr, count, q);
    struct V { float p[3]; float q[4]; float c[4]; };
    auto* heap = new std::vector<unsigned char>((size_t)count * sizeof(V));
    auto* v = reinterpret_cast<V*>(heap->data());
    for (int i = 0; i < count; ++i) {
        for (int k = 0; k < 3; ++k) v[i].p[k] = (pos[i * 3 + k] - c[k]) / h;
        v[i].q[0] = q[i].x; v[i].q[1] = q[i].y; v[i].q[2] = q[i].z; v[i].q[3] = q[i].w;
        v[i].c[0] = trail_lin(rgba[i * 4]);
        v[i].c[1] = trail_lin(rgba[i * 4 + 1]);
        v[i].c[2] = trail_lin(rgba[i * 4 + 2]);
        v[i].c[3] = std::clamp(rgba[i * 4 + 3], 0.f, 1.f);
    }
    VertexBuffer* vb = VertexBuffer::Builder()
        .vertexCount((uint32_t)count)
        .bufferCount(1)
        .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, sizeof(V))
        .attribute(VertexAttribute::TANGENTS, 0, VertexBuffer::AttributeType::FLOAT4, 12, sizeof(V))
        .attribute(VertexAttribute::COLOR, 0, VertexBuffer::AttributeType::FLOAT4, 28, sizeof(V))
        .build(*A->engine);
    IndexBuffer* ib = make_ib((uint32_t)count);
    if (!vb || !ib) {
        delete heap;
        if (vb) A->engine->destroy(vb);
        if (ib) A->engine->destroy(ib);
        return;
    }
    vb->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(heap->data(), heap->size(), free_buf, heap));
    MaterialInstance* mi;
    if (lit) {
        mi = part_mi(g_trail.lit);
        mi->setParameter("emissive", float4{ glow, 0.f, 0.f, 0.f });
        gi_bind(mi);
    } else {
        mi = g_trail.unlit->createInstance();
        mi->setParameter("color", float4{ 1.f + glow, std::clamp(additive, 0.f, 1.f), 0.f, 0.f });
    }
    mat4f xf = mat4f::translation(float3{ c[0], c[1], c[2] }) * mat4f::scaling(float3{ h, h, h });
    add_mesh(vb, ib, (uint32_t)count, xf, mi, 0, 5, false, A->drawLayer);
    /* With soft (VSM) shadows Filament makes every shadow receiver a caster
       too; a trail must never darken the ground. */
    auto& rcm = A->engine->getRenderableManager();
    rcm.setReceiveShadows(rcm.getInstance(A->ents.back()), false);
}
