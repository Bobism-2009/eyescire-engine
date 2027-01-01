/* =============================================================================
 * Bounce light (Light Probe Volumes) for the Filament bridge.
 *
 * A volume is a box with a grid of probes inside. Each probe renders the
 * scene around it into six tiny views (no sky), reads them back and keeps:
 *   - the light arriving from every direction, as four numbers per color
 *     (an L1 spherical harmonic), so a surface can ask "how much bounced
 *     light reaches a face pointing this way";
 *   - how much of the sky it can see, the same way, so the flat sky light
 *     is blocked indoors and only comes in through openings;
 *   - how far it can see along each axis of the box before a solid shape
 *     (a wall), so a pixel never takes light from a probe behind a wall.
 * A probe that sits inside a solid shape is marked invalid and skipped.
 * Lit materials look up the eight probes around each pixel and weigh them
 * by distance, by which side of the surface they are on and by whether the
 * probe can see the pixel; the bounce is added to the surface (times its
 * color) and the sky light is scaled by the openness. Emissive surfaces show
 * up in the captures, so glowing things light rooms.
 *
 * Baked volumes capture every probe three times (each pass sees the last
 * one's bounce, so light goes around corners), then hold still; a finished
 * bake can be read out and handed back later (saved with the scene), so a
 * load does not bake again. The engine sends a key that changes when what
 * is in the volume changes; a new key re-bakes, starting from the light it
 * already has so nothing goes dark meanwhile. Live volumes keep recapturing
 * within a time budget, the probes near the camera most often.
 *
 * Up to kGiMaxVol volumes, each up to kGiAxis probes a side. All share one
 * 3D texture: six strips along x (R, G, B, sky, reach, reach+valid), each
 * volume a slab of slices along z. Smaller volumes win where they overlap.
 *
 * Follow volumes (the scene's Bounce Light setting) are live volumes nobody
 * places: three grids of the same shape around the camera, each coarser and
 * wider than the last. Their probes sit on a fixed world lattice; when the
 * camera moves a cell, the grid slides over, keeps what it knows and asks for
 * only the new edge. Their light comes from filament_bounce.inl. Placed
 * volumes win over them.
 *
 * Included inside the anonymous namespace of filament_bridge.cpp.
 * ============================================================================= */

constexpr int kGiMaxVol = 16;
constexpr int kGiPasses = 3;                /* a bake gathers at least this many bounces */
constexpr int kGiMaxPasses = 8;             /* and stops here even if the light still moves */
constexpr int kGiDone = 100;                /* pass value of a finished bake */
/* In the probes' own captures, bounced light counts this much before it
   bounces again. Without it a white room soaks up bounce after bounce and
   ends washed out and blotchy; with it the light settles quickly, close to
   three bounces, and live and baked agree. */
constexpr float kGiBounce = 0.75f;
constexpr int kGiAxis = 32;                 /* most probes along one side */
constexpr int kGiMaxProbes = 4096;          /* most probes in one volume */
constexpr int kGiStrips = 6;                /* texels a probe: R, G, B, sky, reach x/y, reach z + valid */
constexpr int kGiAtlasW = kGiAxis * kGiStrips;
constexpr int kGiAtlasMaxZ = 512;
constexpr uint32_t kGiFace = 16;            /* pixels per side of a capture view */
constexpr int kGiSlots = 32;                /* probes captured in one frame, most */
constexpr int kGiFloats = 24;               /* saved per probe: 16 SH, 6 reach, valid, spare */

struct GiVol {
    int id = 0;
    mat4f xf;                                /* -1..1 box -> world */
    mat4f inv;                               /* world -> -1..1 box */
    int n[3] = { 0, 0, 0 };
    int zOff = -1;                           /* first slice in the atlas, -1 = none */
    float strength = 1.f;
    float energy = -1.f;                     /* total light at the end of the last pass */
    int live = 0, detail = 2;
    std::vector<float> sh;                   /* 16 floats a probe: R, G, B, sky (4 each) */
    std::vector<float> reach;                /* 6 a probe: cells it sees along +x -x +y -y +z -z */
    std::vector<uint8_t> valid;              /* 0 = inside a solid shape */
    std::vector<uint8_t> checked;            /* reach and valid worked out this pass */
    int cursor = 0;                          /* next probe to capture */
    int nearCursor = 0;                      /* live: next probe near the camera */
    std::deque<int> urgent;                  /* live: probes near a change, nearest first */
    std::vector<uint8_t> queued;             /* in urgent already */
    int pass = 0;                            /* finished passes since the last (re)bake */
    int startPass = 0;                       /* the pass the current (re)bake began at */
    bool hasData = false;                    /* finished at least one pass, or loaded */
    bool dirty = false;                      /* atlas slab needs an upload */
    int gen = 0;                             /* bumped when the grid is rebuilt */
    uint64_t shapeKey = 0;
    uint64_t contentKey = 0;
    int bakeSerial = -1;
    int lastFrame = 0;
    /* follow volumes only */
    bool follow = false;
    float cell = 0.f;                        /* world units between probes */
    int base[3] = { 0, 0, 0 };               /* lattice cell of probe 0 */
    std::vector<float> shown;                /* what the atlas holds; eases toward sh */
    std::vector<uint8_t> age;                /* captures so far (255 = many) */
    std::vector<uint8_t> near;               /* something is drawn within a cell of it */
    std::deque<int> fill;                    /* waiting for a routine capture, nearest first */
    int airCursor = 0;
    int round = 0;                           /* times the whole grid was queued */
    bool moved = false;                      /* slid: the atlas must follow at once */
    bool slid = false;                       /* moved since the last look at what is near */
    bool refill = false;                     /* light changed everywhere: go round again */
    bool easing = false;                     /* shown has not reached sh yet */
    bool playing = false;                    /* a game runs: smaller time budget */
    float3 eye{ 0.f };
};

struct GiSlot {
    Texture* color[6] = {};
    RenderTarget* rt[6] = {};
    View* view[6] = {};
    Camera* cam[6] = {};
    utils::Entity camEnt[6];
};

struct GiRead {                              /* one probe whose faces are on their way back */
    int vol = 0, probe = 0, gen = 0, got = 0;
    std::vector<float> px;                   /* 6 faces * S*S * RGBA */
};

struct GiSolid {                             /* an opaque shape drawn this frame */
    mat4f inv;                               /* world -> its unit (-0.5..0.5) space */
    int kind = 1;                            /* 1 box, 2 sphere, 3 cylinder */
    float mid = 0.f;                         /* middle of its three side lengths (world) */
    float3 c{ 0.f };                         /* a ball around it */
    float rad = 0.f;
};

struct GiBox { float3 lo, hi; };             /* world bounds of something drawn */

struct GiSaved {                             /* a finished bake handed in by the engine */
    uint64_t key = 0;
    int n[3] = { 0, 0, 0 };
    std::vector<float> data;                 /* kGiFloats a probe */
};

struct GiState {
    std::vector<GiVol> vols;
    Texture* atlas = nullptr;
    int atlasZ = 0;                          /* slices the atlas holds now */
    Texture* none = nullptr;                 /* 1x1x1 stand-in until a volume exists */
    Texture* depth = nullptr;
    GiSlot slot[kGiSlots];
    std::vector<GiRead*> reads;
    std::vector<GiSolid> solids;
    std::vector<GiBox> boxes;                /* this frame, while a follow volume is on */
    bool following = false;                  /* a follow volume was sent this frame */
    std::unordered_map<int, GiSaved> saved;
    int serial = -1;
    int frame = 0;
    std::vector<int> show;                   /* volume ids whose probes are drawn this frame */
    bool tried = false, ok = false;
    int rowsFrame = -1;                      /* frame the uniform rows were built for */
    int rowsCount = 0;
    float4 rows[kGiMaxVol * 5];
    TextureSampler samp{ TextureSampler::MinFilter::LINEAR, TextureSampler::MagFilter::LINEAR,
                         TextureSampler::WrapMode::CLAMP_TO_EDGE };
};
GiState g_gi;

/* Up the frame, so a pixel's direction comes straight from its camera. */
const double kGiDir[6][6] = {
    {  1, 0, 0,   0, 1, 0 },
    { -1, 0, 0,   0, 1, 0 },
    {  0, 1, 0,   0, 0, 1 },
    {  0, -1, 0,  0, 0, -1 },
    {  0, 0, 1,   0, 1, 0 },
    {  0, 0, -1,  0, 1, 0 },
};

Texture* gi_tex3d(int w, int h, int d) {
    return Texture::Builder()
        .width((uint32_t)w).height((uint32_t)h).depth((uint32_t)d).levels(1)
        .sampler(Texture::Sampler::SAMPLER_3D)
        .format(Texture::InternalFormat::RGBA16F)
        .build(*A->engine);
}

bool gi_ready() {
    if (g_gi.tried) return g_gi.ok;
    g_gi.tried = true;
    g_gi.none = gi_tex3d(1, 1, 1);
    if (!g_gi.none) return false;
    A->giScene = A->engine->createScene();
    if (!A->giScene) return false;
    auto* z = new std::vector<float>(4, 0.f);
    g_gi.none->setImage(*A->engine, 0, 0, 0, 0, 1, 1, 1,
        Texture::PixelBufferDescriptor(z->data(), z->size() * sizeof(float),
            Texture::Format::RGBA, Texture::Type::FLOAT,
            [](void*, size_t, void* u) { delete static_cast<std::vector<float>*>(u); }, z));
    g_gi.depth = Texture::Builder()
        .width(kGiFace).height(kGiFace).levels(1)
        .sampler(Texture::Sampler::SAMPLER_2D)
        .format(Texture::InternalFormat::DEPTH24)
        .usage(Texture::Usage::DEPTH_ATTACHMENT)
        .build(*A->engine);
    if (!g_gi.depth) return false;
    for (GiSlot& s : g_gi.slot) {
        for (int f = 0; f < 6; ++f) {
            s.color[f] = Texture::Builder()
                .width(kGiFace).height(kGiFace).levels(1)
                .sampler(Texture::Sampler::SAMPLER_2D)
                .format(Texture::InternalFormat::RGBA16F)
                .usage(Texture::Usage::COLOR_ATTACHMENT | Texture::Usage::SAMPLEABLE | Texture::Usage::BLIT_SRC)
                .build(*A->engine);
            if (!s.color[f]) return false;
            s.rt[f] = RenderTarget::Builder()
                .texture(RenderTarget::AttachmentPoint::COLOR0, s.color[f])
                .texture(RenderTarget::AttachmentPoint::DEPTH, g_gi.depth)
                .build(*A->engine);
            s.camEnt[f] = utils::EntityManager::get().create();
            s.cam[f] = A->engine->createCamera(s.camEnt[f]);
            s.view[f] = A->engine->createView();
            s.view[f]->setCamera(s.cam[f]);
            s.view[f]->setRenderTarget(s.rt[f]);
            s.view[f]->setViewport({ 0, 0, kGiFace, kGiFace });
        }
    }
    g_gi.ok = true;
    return true;
}

void bk_shutdown();                          /* filament_bounce.inl */

void gi_shutdown() {
    bk_shutdown();
    for (GiRead* r : g_gi.reads) delete r;   /* callbacks that still come find nothing */
    g_gi.reads.clear();
    for (GiSlot& s : g_gi.slot)
        for (int f = 0; f < 6; ++f) {
            if (s.view[f]) { A->engine->destroy(s.view[f]); s.view[f] = nullptr; }
            if (s.cam[f]) { A->engine->destroyCameraComponent(s.camEnt[f]); s.cam[f] = nullptr;
                            utils::EntityManager::get().destroy(s.camEnt[f]); }
            if (s.rt[f]) { A->engine->destroy(s.rt[f]); s.rt[f] = nullptr; }
            if (s.color[f]) { A->engine->destroy(s.color[f]); s.color[f] = nullptr; }
        }
    if (g_gi.depth) { A->engine->destroy(g_gi.depth); g_gi.depth = nullptr; }
    if (g_gi.atlas) { A->engine->destroy(g_gi.atlas); g_gi.atlas = nullptr; }
    if (g_gi.none) { A->engine->destroy(g_gi.none); g_gi.none = nullptr; }
    if (A->giScene) { A->engine->destroy(A->giScene); A->giScene = nullptr; }
    A->giActive = false;
    g_gi.atlasZ = 0;
    g_gi.vols.clear();
    g_gi.solids.clear();
    g_gi.boxes.clear();
    g_gi.saved.clear();
    g_gi.rowsFrame = -1;
    g_gi.tried = g_gi.ok = false;
}

int gi_count(const GiVol& v) { return v.n[0] * v.n[1] * v.n[2]; }

float3 gi_probe_pos(const GiVol& v, int i) {
    int x = i % v.n[0], y = (i / v.n[0]) % v.n[1], z = i / (v.n[0] * v.n[1]);
    float3 q{ -1.f + 2.f * (x + 0.5f) / v.n[0], -1.f + 2.f * (y + 0.5f) / v.n[1], -1.f + 2.f * (z + 0.5f) / v.n[2] };
    float4 w = v.xf * float4{ q, 1.f };
    return w.xyz;
}

/* Start capturing again. With light already there, start from it (pass 1),
   so a re-bake never shows a dark first pass. */
void gi_restart(GiVol& v) {
    v.cursor = 0;
    v.pass = v.hasData ? 1 : 0;
    v.startPass = v.pass;
    std::fill(v.checked.begin(), v.checked.end(), 0);
}

/* A new grid: no bounce yet, open sky everywhere, every probe valid. */
void gi_alloc(GiVol& v) {
    int count = gi_count(v);
    v.sh.assign((size_t)count * 16, 0.f);
    for (int i = 0; i < count; ++i) v.sh[(size_t)i * 16 + 12] = 1.f;
    v.reach.assign((size_t)count * 6, 64.f);
    v.valid.assign((size_t)count, 1);
    v.checked.assign((size_t)count, 0);
    v.queued.assign((size_t)count, 0);
    v.urgent.clear();
    v.hasData = false;
    v.energy = -1.f;
    v.dirty = true;
    v.nearCursor = 0;
    v.shown.clear();
    ++v.gen;
    gi_restart(v);
}

/* Take a saved bake if it was made for exactly this volume and contents. */
bool gi_adopt_saved(GiVol& v) {
    auto it = g_gi.saved.find(v.id);
    if (it == g_gi.saved.end()) return false;
    const GiSaved& s = it->second;
    if (s.key != v.contentKey || s.n[0] != v.n[0] || s.n[1] != v.n[1] || s.n[2] != v.n[2]) return false;
    int count = gi_count(v);
    if ((int)s.data.size() != count * kGiFloats) return false;
    for (int i = 0; i < count; ++i) {
        const float* d = s.data.data() + (size_t)i * kGiFloats;
        std::copy(d, d + 16, v.sh.begin() + (ptrdiff_t)i * 16);
        std::copy(d + 16, d + 22, v.reach.begin() + (ptrdiff_t)i * 6);
        v.valid[(size_t)i] = d[22] > 0.5f ? 1 : 0;
    }
    v.hasData = true;
    v.pass = kGiDone;
    double e = 0.0;
    for (size_t k = 0; k < v.sh.size(); k += 16) e += (double)v.sh[k] + v.sh[k + 4] + v.sh[k + 8];
    v.energy = (float)e;
    v.cursor = 0;
    std::fill(v.checked.begin(), v.checked.end(), 1);
    v.dirty = true;
    g_gi.saved.erase(it);
    return true;
}

/* A pass went round the grid. Light keeps growing with each bounce; stop
   once a pass adds under 3% (or at kGiMaxPasses), so a bake ends where live
   updating would settle and both look the same. */
void gi_pass_done(GiVol& v) {
    if (v.pass < kGiPasses) return;
    double e = 0.0;
    for (size_t i = 0; i < v.sh.size(); i += 16) e += (double)v.sh[i] + v.sh[i + 4] + v.sh[i + 8];
    bool settled = v.energy > 0.f && std::abs(e - v.energy) <= 0.03 * std::max(e, 1e-3);
    v.energy = (float)e;
    if (settled || v.pass >= kGiMaxPasses) {
        v.pass = kGiDone;
        v.hasData = true;                    /* first light shows whole, not half-baked */
    }
}

/* Keep a finished bake of a volume that is going away (hidden, or a scene
   reload), so it comes back at once if nothing changed meanwhile. */
void gi_stash(const GiVol& v) {
    if (v.follow || !v.hasData || v.pass < kGiDone) return;
    int count = gi_count(v);
    GiSaved s;
    s.key = v.contentKey;
    s.n[0] = v.n[0]; s.n[1] = v.n[1]; s.n[2] = v.n[2];
    s.data.resize((size_t)count * kGiFloats);
    for (int i = 0; i < count; ++i) {
        float* d = s.data.data() + (size_t)i * kGiFloats;
        std::copy(v.sh.begin() + (ptrdiff_t)i * 16, v.sh.begin() + (ptrdiff_t)i * 16 + 16, d);
        std::copy(v.reach.begin() + (ptrdiff_t)i * 6, v.reach.begin() + (ptrdiff_t)i * 6 + 6, d + 16);
        d[22] = v.valid[(size_t)i] ? 1.f : 0.f;
        d[23] = 0.f;
    }
    if (g_gi.saved.size() > 64) g_gi.saved.clear();
    g_gi.saved[v.id] = std::move(s);
}

/* ---- solid shapes: probes inside them, and how far a probe sees ---------- */

bool gi_inside_solid(const float3& p) {
    for (const GiSolid& s : g_gi.solids) {
        float3 gap = p - s.c;
        if (dot(gap, gap) > s.rad * s.rad) continue;
        float3 l = (s.inv * float4{ p, 1.f }).xyz;
        if (s.kind == 2) { if (dot(l, l) < 0.25f) return true; continue; }
        if (std::abs(l.y) >= 0.5f) continue;
        if (s.kind == 3) { if (l.x * l.x + l.z * l.z < 0.25f) return true; continue; }
        if (std::abs(l.x) < 0.5f && std::abs(l.z) < 0.5f) return true;
    }
    return false;
}

/* Distance from p along unit direction d to the first wall: a box at least
   minMid across in two directions. Props (small boxes, balls, cylinders)
   do not hide a probe's view, or every prop would get a halo. */
float gi_ray(const float3& p, const float3& d, float maxT, float minMid) {
    float best = maxT;
    for (const GiSolid& s : g_gi.solids) {
        if (s.kind != 1 || s.mid < minMid) continue;
        float3 o = (s.inv * float4{ p, 1.f }).xyz;
        float3 r = (s.inv * float4{ d, 0.f }).xyz;
        float t0 = 0.f, t1 = best;
        bool hit = true;
        for (int a = 0; a < 3 && hit; ++a) {
            if (std::abs(r[a]) < 1e-9f) {
                if (o[a] < -0.5f || o[a] > 0.5f) hit = false;
                continue;
            }
            float ta = (-0.5f - o[a]) / r[a], tb = (0.5f - o[a]) / r[a];
            if (ta > tb) std::swap(ta, tb);
            t0 = std::max(t0, ta);
            t1 = std::min(t1, tb);
            if (t0 > t1) hit = false;
        }
        if (hit && t0 > 0.f && t0 < best) best = t0;
    }
    return best;
}

/* Is this probe usable, and how many cells does it see along each axis? */
void gi_check_probe(GiVol& v, int i) {
    if (v.checked[(size_t)i]) return;
    v.checked[(size_t)i] = 1;
    float3 p = gi_probe_pos(v, i);
    uint8_t ok = gi_inside_solid(p) ? 0 : 1;
    if (ok != v.valid[(size_t)i]) { v.valid[(size_t)i] = ok; v.dirty = true; }
    for (int a = 0; a < 3; ++a) {
        float3 axis = v.xf[a].xyz;
        float len = length(axis);
        if (len < 1e-6f) continue;
        float cell = 2.f * len / (float)v.n[a];
        float3 d = axis / len;
        for (int sgn = 0; sgn < 2; ++sgn) {
            float t = gi_ray(p, sgn == 0 ? d : -d, cell * 64.f, 3.f * cell);
            float c = std::min(64.f, t / cell);
            float& dst = v.reach[(size_t)i * 6 + (size_t)(a * 2 + sgn)];
            if (std::abs(dst - c) > 1e-3f) { dst = c; v.dirty = true; }
        }
    }
}

/* Spherical harmonics from six faces of RGBA floats (alpha 0 = sky). Stored
   so a surface's light is albedo * dot(c, (1, n.y, n.z, n.x)). */
void gi_solve(GiVol& v, GiRead& r) {
    const int S = (int)kGiFace;
    double acc[4][4] = {};
    for (int f = 0; f < 6; ++f) {
        double3 fw{ kGiDir[f][0], kGiDir[f][1], kGiDir[f][2] };
        double3 up{ kGiDir[f][3], kGiDir[f][4], kGiDir[f][5] };
        double3 rt = cross(fw, up);
        const float* px = r.px.data() + (size_t)f * S * S * 4;
        for (int y = 0; y < S; ++y)
            for (int x = 0; x < S; ++x) {
                double u = 2.0 * (x + 0.5) / S - 1.0, w = 2.0 * (y + 0.5) / S - 1.0;
                double3 d = normalize(fw + rt * u + up * w);
                double dw = 4.0 / (S * S) / std::pow(1.0 + u * u + w * w, 1.5);
                const float* p = px + ((size_t)y * S + x) * 4;
                double basis[4] = { 0.282095, 0.488603 * d.y, 0.488603 * d.z, 0.488603 * d.x };
                bool sky = p[3] < 0.5f;
                double c[4] = { sky ? 0.0 : std::max(0.f, p[0]), sky ? 0.0 : std::max(0.f, p[1]),
                                sky ? 0.0 : std::max(0.f, p[2]), sky ? 1.0 : 0.0 };
                for (int ch = 0; ch < 4; ++ch)
                    for (int k = 0; k < 4; ++k) acc[ch][k] += c[ch] * basis[k] * dw;
            }
    }
    float* out = v.sh.data() + (size_t)r.probe * 16;
    for (int ch = 0; ch < 4; ++ch) {
        out[ch * 4 + 0] = (float)(acc[ch][0] * 0.282095);
        for (int k = 1; k < 4; ++k) out[ch * 4 + k] = (float)(acc[ch][k] * 0.488603 * (2.0 / 3.0));
    }
    /* A runaway bright capture (looking into a lamp) should not flood a room. */
    for (int ch = 0; ch < 3; ++ch) {
        float m = std::max(out[ch * 4], 1e-6f);
        if (m > 4.f) for (int k = 0; k < 4; ++k) out[ch * 4 + k] *= 4.f / m;
    }
    v.dirty = true;
}

/* ---- follow volumes --------------------------------------------------------- */

/* Slide the grid by d cells: probe data moves along, probes new to the grid
   start from the light a wider grid has there (else open sky, no bounce). */
void gi_slide(GiVol& v, const int d[3]) {
    const int count = gi_count(v);
    const GiVol* wide = nullptr;
    for (const GiVol& o : g_gi.vols)
        if (o.follow && o.cell > v.cell && !o.shown.empty() && (!wide || o.cell < wide->cell)) wide = &o;
    GiVol old;
    old.sh.swap(v.sh); old.shown.swap(v.shown); old.reach.swap(v.reach);
    old.valid.swap(v.valid); old.age.swap(v.age); old.near.swap(v.near);
    v.sh.assign((size_t)count * 16, 0.f);
    v.reach.assign((size_t)count * 6, 64.f);
    v.valid.assign((size_t)count, 1);
    v.age.assign((size_t)count, 0);
    v.near.assign((size_t)count, 0);
    v.checked.assign((size_t)count, 0);
    v.queued.assign((size_t)count, 0);
    for (int a = 0; a < 3; ++a) v.base[a] += d[a];
    float3 lo{ v.base[0] * v.cell, v.base[1] * v.cell, v.base[2] * v.cell };
    float3 half{ v.n[0] * v.cell * 0.5f, v.n[1] * v.cell * 0.5f, v.n[2] * v.cell * 0.5f };
    float3 mid = lo + half;
    v.xf = mat4f(float4{ half.x, 0, 0, 0 }, float4{ 0, half.y, 0, 0 }, float4{ 0, 0, half.z, 0 }, float4{ mid, 1 });
    v.inv = inverse(v.xf);
    v.shown = v.sh;
    for (int z = 0; z < v.n[2]; ++z)
        for (int y = 0; y < v.n[1]; ++y)
            for (int x = 0; x < v.n[0]; ++x) {
                size_t i = (size_t)(x + v.n[0] * (y + v.n[1] * z));
                int X = x + d[0], Y = y + d[1], Z = z + d[2];
                if (X >= 0 && Y >= 0 && Z >= 0 && X < v.n[0] && Y < v.n[1] && Z < v.n[2] && !old.sh.empty()) {
                    size_t j = (size_t)(X + v.n[0] * (Y + v.n[1] * Z));
                    std::copy_n(old.sh.begin() + (ptrdiff_t)j * 16, 16, v.sh.begin() + (ptrdiff_t)i * 16);
                    std::copy_n(old.shown.begin() + (ptrdiff_t)j * 16, 16, v.shown.begin() + (ptrdiff_t)i * 16);
                    std::copy_n(old.reach.begin() + (ptrdiff_t)j * 6, 6, v.reach.begin() + (ptrdiff_t)i * 6);
                    v.valid[i] = old.valid[j];
                    v.age[i] = old.age[j];
                    v.near[i] = old.near[j];
                    continue;
                }
                float* s = v.sh.data() + i * 16;
                s[12] = 1.f;
                if (wide) {
                    float3 p = lo + float3{ x + 0.5f, y + 0.5f, z + 0.5f } * v.cell;
                    int w[3];
                    bool in = true;
                    for (int a = 0; a < 3; ++a) {
                        w[a] = (int)std::floor(p[a] / wide->cell) - wide->base[a];
                        in = in && w[a] >= 0 && w[a] < wide->n[a];
                    }
                    if (in) {
                        size_t j = (size_t)(w[0] + wide->n[0] * (w[1] + wide->n[1] * w[2]));
                        if (wide->valid[j]) std::copy_n(wide->shown.begin() + (ptrdiff_t)j * 16, 16, s);
                    }
                }
                std::copy_n(s, 16, v.shown.begin() + (ptrdiff_t)i * 16);
            }
    auto move = [&](std::deque<int>& q, uint8_t mark) {
        std::deque<int> out;
        for (int j : q) {
            int x = j % v.n[0] - d[0], y = (j / v.n[0]) % v.n[1] - d[1], z = j / (v.n[0] * v.n[1]) - d[2];
            if (x < 0 || y < 0 || z < 0 || x >= v.n[0] || y >= v.n[1] || z >= v.n[2]) continue;
            int i = x + v.n[0] * (y + v.n[1] * z);
            v.queued[(size_t)i] |= mark;
            out.push_back(i);
        }
        q.swap(out);
    };
    move(v.urgent, 1);
    move(v.fill, 2);
    v.slid = v.moved = true;
    v.dirty = true;
}

/* Keep the grid around the eye. An axis only moves once the eye is most of a
   cell off center, so standing on a border does not slide it back and forth. */
void gi_follow_eye(GiVol& v) {
    int d[3];
    bool any = false, far = v.sh.empty();
    for (int a = 0; a < 3; ++a) {
        float c = v.eye[a] / v.cell - (float)(v.base[a] + v.n[a] / 2);
        d[a] = std::abs(c) > 0.8f ? (int)std::lround(c) : 0;
        any = any || d[a] != 0;
        far = far || std::abs(d[a]) >= v.n[a];
    }
    if (!any && !far) return;
    if (far) {                               /* first use, or a jump: nothing to keep */
        gi_alloc(v);
        v.sh.clear();
        v.fill.clear();
        v.pass = kGiDone;
        v.hasData = true;
        v.round = 0;
    }
    gi_slide(v, d);
}

bool terr_near(const float3& p, float dist);  /* filament_terrain.inl */

/* Which probes have something drawn within a cell of them. The others light
   nothing (a surface only reads the eight probes around it). */
void gi_mark_near(GiVol& v) {
    std::fill(v.near.begin(), v.near.end(), 0);
    for (const GiBox& b : g_gi.boxes) {
        int lo[3], hi[3];
        bool out = false;
        for (int a = 0; a < 3; ++a) {
            /* a probe is half a cell into its own; it serves one cell each way,
               and a little more: surfaces read from a step off (kGiShader) */
            lo[a] = std::max(0, (int)std::floor(b.lo[a] / v.cell - 0.85f) - v.base[a]);
            hi[a] = std::min(v.n[a] - 1, (int)std::ceil(b.hi[a] / v.cell - 0.15f) - v.base[a]);
            out = out || lo[a] > hi[a];
        }
        if (out) continue;
        for (int z = lo[2]; z <= hi[2]; ++z)
            for (int y = lo[1]; y <= hi[1]; ++y) {
                size_t row = (size_t)v.n[0] * (size_t)(y + v.n[1] * z);
                std::fill(v.near.begin() + (ptrdiff_t)(row + (size_t)lo[0]),
                          v.near.begin() + (ptrdiff_t)(row + (size_t)hi[0] + 1), 1);
            }
    }
    const int count = gi_count(v);
    for (int i = 0; i < count; ++i)
        if (!v.near[(size_t)i] && terr_near(gi_probe_pos(v, i), v.cell)) v.near[(size_t)i] = 1;
}

/* Queue what needs a look: after a slide the new probes, and the whole grid
   while the light is still building up (each round adds a bounce). */
void gi_plan_follow(GiVol& v) {
    const int count = gi_count(v);
    if (v.refill && v.fill.empty()) { v.round = std::min(v.round, 1); v.refill = false; }
    bool whole = v.fill.empty() && v.round < kGiPasses;
    if (!whole && !v.slid && g_gi.frame % 61 != 0) return;
    gi_mark_near(v);
    if (!whole && !v.slid) return;
    std::vector<std::pair<float, int>> list;
    for (int i = 0; i < count; ++i) {
        if (v.queued[(size_t)i] & 2) continue;
        if (v.near[(size_t)i] && (whole || v.age[(size_t)i] == 0)) list.push_back({ length(gi_probe_pos(v, i) - v.eye), i });
    }
    std::sort(list.begin(), list.end());
    if (whole) {
        ++v.round;
        for (auto& p : list) v.fill.push_back(p.second);
    } else {
        for (auto it = list.rbegin(); it != list.rend(); ++it) v.fill.push_front(it->second);
    }
    for (auto& p : list) v.queued[(size_t)p.second] |= 2;
    v.slid = false;
}

/* A change in the scene: the probes near it, the closest first and not more
   than two hundred, so something that never stops moving cannot take all the
   work. Changes a grid is too coarse to see are left to the finer ones. */
void gi_change_follow(GiVol& v, const float3& c, float r) {
    if (r < v.cell * 0.75f) return;
    if (r > v.cell * (float)v.n[0]) { v.refill = true; return; }
    std::vector<std::pair<float, int>> hits;
    int lo[3], hi[3];
    for (int a = 0; a < 3; ++a) {
        lo[a] = std::max(0, (int)std::floor((c[a] - r) / v.cell) - v.base[a]);
        hi[a] = std::min(v.n[a] - 1, (int)std::floor((c[a] + r) / v.cell) - v.base[a]);
    }
    for (int z = lo[2]; z <= hi[2]; ++z)
        for (int y = lo[1]; y <= hi[1]; ++y)
            for (int x = lo[0]; x <= hi[0]; ++x) {
                int i = x + v.n[0] * (y + v.n[1] * z);
                if (v.queued[(size_t)i] & 1) continue;
                float d = length(gi_probe_pos(v, i) - c);
                if (d <= r && (v.near[(size_t)i] || d <= r * 0.5f)) hits.push_back({ d, i });
            }
    std::sort(hits.begin(), hits.end());
    if (hits.size() > 200) hits.resize(200);
    for (auto& h : hits) {
        if (v.urgent.size() >= 512) break;
        v.urgent.push_back(h.second);
        v.queued[(size_t)h.second] |= 1;
    }
}

/* The next probe to capture: changes and routine work in turns, then a slow
   walk over the probes that light something, with one of the others (they
   matter to things that fly through) every eighth time. */
int gi_next_follow(GiVol& v) {
    bool change = !v.urgent.empty() && (v.fill.empty() || (v.nearCursor++ & 1));
    if (change || !v.fill.empty()) {
        std::deque<int>& q = change ? v.urgent : v.fill;
        int i = q.front();
        q.pop_front();
        v.queued[(size_t)i] &= (uint8_t)~(change ? 1 : 2);
        return i;
    }
    const int count = gi_count(v);
    const bool air = (v.nearCursor++ & 7) == 0;
    int& at = air ? v.airCursor : v.cursor;
    int i = at % count;
    for (int k = 0; k < count && (v.near[(size_t)i] != 0) == air; ++k) i = (i + 1) % count;
    at = (i + 1) % count;
    return i;
}

/* Something drawn this frame, by the bounds of its mesh. */
void gi_note_box(const float xform[16], const float3& lo, const float3& hi) {
    if (!g_gi.following || !(A->drawLayer & 1)) return;
    mat4f m = mat_from(xform);
    float3 c = (m * float4{ (lo + hi) * 0.5f, 1.f }).xyz, h = (hi - lo) * 0.5f;
    float3 e = abs(m[0].xyz) * h.x + abs(m[1].xyz) * h.y + abs(m[2].xyz) * h.z;
    g_gi.boxes.push_back({ c - e, c + e });
}

/* ---- atlas slabs ---------------------------------------------------------- */

/* First free run of n[2] slices; grows the atlas when it is full. */
bool gi_place(GiVol& v) {
    int need = v.n[2];
    for (;;) {
        std::vector<std::pair<int, int>> used;
        for (const GiVol& o : g_gi.vols)
            if (&o != &v && o.zOff >= 0) used.push_back({ o.zOff, o.zOff + o.n[2] });
        std::sort(used.begin(), used.end());
        int at = 0;
        for (auto& u : used) {
            if (u.first - at >= need) break;
            at = std::max(at, u.second);
        }
        if (at + need <= g_gi.atlasZ) { v.zOff = at; v.dirty = true; return true; }
        /* grow: 64, 128, 256, 512 slices, then give up */
        int next = std::max(64, g_gi.atlasZ * 2);
        while (next < at + need && next < kGiAtlasMaxZ) next *= 2;
        if (next > kGiAtlasMaxZ || at + need > kGiAtlasMaxZ) {
            /* no room even at full size: drop slabs of volumes not seen this frame */
            bool freed = false;
            for (GiVol& o : g_gi.vols)
                if (&o != &v && o.zOff >= 0 && o.lastFrame != g_gi.frame) { o.zOff = -1; freed = true; }
            if (!freed) return false;
            continue;
        }
        Texture* t = gi_tex3d(kGiAtlasW, kGiAxis, next);
        if (!t) return false;
        if (g_gi.atlas) A->engine->destroy(g_gi.atlas);
        g_gi.atlas = t;
        g_gi.atlasZ = next;
        for (GiVol& o : g_gi.vols) o.dirty = true;   /* all slabs go up again */
    }
}

/* Copy a volume's probes into its slab of the atlas: texel strip ch at
   x = ch * kGiAxis. Invalid probes get their valid neighbors' light, so plain
   (unweighted) blending near walls stays sensible. */
void gi_upload(GiVol& v) {
    if (v.zOff < 0 || !g_gi.atlas) return;
    const int count = gi_count(v);
    if (v.follow) {
        /* ease in, so light grows and moves instead of popping probe by probe */
        float most = 0.f;
        for (size_t k = 0; k < v.sh.size(); ++k) {
            float d = v.sh[k] - v.shown[k];
            most = std::max(most, std::abs(d));
            v.shown[k] += d * 0.3f;
        }
        v.easing = most > 0.004f;
        if (!v.easing) v.shown = v.sh;
    }
    std::vector<float> sh = v.follow ? v.shown : v.sh;
    std::vector<uint8_t> have = v.valid;
    for (int it = 0; it < 4; ++it) {
        bool more = false;
        std::vector<uint8_t> next = have;
        for (int i = 0; i < count; ++i) {
            if (have[(size_t)i]) continue;
            int x = i % v.n[0], y = (i / v.n[0]) % v.n[1], z = i / (v.n[0] * v.n[1]);
            float sum[16] = {};
            int k = 0;
            const int nb[6][3] = { {1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1} };
            for (auto& o : nb) {
                int X = x + o[0], Y = y + o[1], Z = z + o[2];
                if (X < 0 || Y < 0 || Z < 0 || X >= v.n[0] || Y >= v.n[1] || Z >= v.n[2]) continue;
                int j = X + v.n[0] * (Y + v.n[1] * Z);
                if (!have[(size_t)j]) continue;
                for (int c = 0; c < 16; ++c) sum[c] += sh[(size_t)j * 16 + (size_t)c];
                ++k;
            }
            if (!k) { more = true; continue; }
            for (int c = 0; c < 16; ++c) sh[(size_t)i * 16 + (size_t)c] = sum[c] / (float)k;
            next[(size_t)i] = 1;
        }
        have.swap(next);
        if (!more) break;
    }
    /* One soft blur across neighbours that can see each other (no wall
       between): a small light seen by one probe and missed by the next no
       longer leaves blotches on a wall. */
    {
        const std::vector<float> src = sh;
        const int nb[6][3] = { {1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1} };   /* reach order */
        for (int i = 0; i < count; ++i) {
            if (!v.valid[(size_t)i]) continue;
            int x = i % v.n[0], y = (i / v.n[0]) % v.n[1], z = i / (v.n[0] * v.n[1]);
            float sum[16];
            for (int c = 0; c < 16; ++c) sum[c] = 2.f * src[(size_t)i * 16 + (size_t)c];
            float w = 2.f;
            for (int d = 0; d < 6; ++d) {
                int X = x + nb[d][0], Y = y + nb[d][1], Z = z + nb[d][2];
                if (X < 0 || Y < 0 || Z < 0 || X >= v.n[0] || Y >= v.n[1] || Z >= v.n[2]) continue;
                int j = X + v.n[0] * (Y + v.n[1] * Z);
                if (!v.valid[(size_t)j] || v.reach[(size_t)i * 6 + (size_t)d] < 1.f) continue;
                for (int c = 0; c < 16; ++c) sum[c] += src[(size_t)j * 16 + (size_t)c];
                w += 1.f;
            }
            for (int c = 0; c < 16; ++c) sh[(size_t)i * 16 + (size_t)c] = sum[c] / w;
        }
    }
    auto* buf = new std::vector<float>((size_t)kGiAtlasW * kGiAxis * v.n[2] * 4, 0.f);
    for (int z = 0; z < v.n[2]; ++z)
        for (int y = 0; y < v.n[1]; ++y)
            for (int x = 0; x < v.n[0]; ++x) {
                int i = x + v.n[0] * (y + v.n[1] * z);
                auto at = [&](int ch) { return buf->data() + (((size_t)z * kGiAxis + y) * kGiAtlasW + (size_t)(ch * kGiAxis + x)) * 4; };
                for (int ch = 0; ch < 4; ++ch) {
                    const float* s = sh.data() + (size_t)i * 16 + ch * 4;
                    float* d = at(ch);
                    d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
                }
                const float* r = v.reach.data() + (size_t)i * 6;
                float* d4 = at(4);
                d4[0] = r[0]; d4[1] = r[1]; d4[2] = r[2]; d4[3] = r[3];
                float* d5 = at(5);
                d5[0] = r[4]; d5[1] = r[5]; d5[2] = v.valid[(size_t)i] ? 1.f : 0.f; d5[3] = 0.f;
            }
    g_gi.atlas->setImage(*A->engine, 0, 0, 0, (uint32_t)v.zOff, kGiAtlasW, kGiAxis, (uint32_t)v.n[2],
        Texture::PixelBufferDescriptor(buf->data(), buf->size() * sizeof(float),
            Texture::Format::RGBA, Texture::Type::FLOAT,
            [](void*, size_t, void* u) { delete static_cast<std::vector<float>*>(u); }, buf));
    v.dirty = false;
}

/* ---- materials ------------------------------------------------------------ */

/* This frame's volumes as shader rows, smallest box first (it wins). */
void gi_build_rows() {
    if (g_gi.rowsFrame == g_gi.frame) return;
    g_gi.rowsFrame = g_gi.frame;
    std::vector<const GiVol*> list;
    for (const GiVol& v : g_gi.vols)
        if (v.lastFrame == g_gi.frame && v.zOff >= 0 && g_gi.atlas) list.push_back(&v);
    auto size = [](const GiVol* v) {
        return length(v->xf[0].xyz) * length(v->xf[1].xyz) * length(v->xf[2].xyz);
    };
    std::sort(list.begin(), list.end(), [&](const GiVol* a, const GiVol* b) {
        if (a->follow != b->follow) return b->follow;
        return size(a) < size(b);
    });
    int nv = 0;
    for (const GiVol* v : list) {
        if (nv >= kGiMaxVol) break;
        const mat4f& m = v->inv;
        g_gi.rows[nv * 5 + 0] = float4{ m[0].x, m[1].x, m[2].x, m[3].x };
        g_gi.rows[nv * 5 + 1] = float4{ m[0].y, m[1].y, m[2].y, m[3].y };
        g_gi.rows[nv * 5 + 2] = float4{ m[0].z, m[1].z, m[2].z, m[3].z };
        g_gi.rows[nv * 5 + 3] = float4{ (float)v->n[0], (float)v->n[1], (float)v->n[2], (float)v->zOff };
        if (v->follow) {
            /* marked by a negative count; a grid along the world axes leaves
               room in its matrix for the eye, which its edge fades around */
            float3 q = (v->inv * float4{ v->eye, 1.f }).xyz;
            g_gi.rows[nv * 5 + 0].y = q.x;
            g_gi.rows[nv * 5 + 1].x = q.y;
            g_gi.rows[nv * 5 + 2].x = q.z;
            g_gi.rows[nv * 5 + 3].x = -(float)v->n[0];
        }
        /* x, y: strength and "show it" for the view; z, w: the same for the
           probes' own captures, which see a first bake from its second pass
           on and take bounced light at kGiBounce. Material parameters hold
           for a whole frame, so the shader tells a capture by its size. */
        g_gi.rows[nv * 5 + 4] = float4{ v->strength, v->hasData ? 1.f : 0.f,
                                        v->strength * kGiBounce, (v->hasData || v->pass >= 1) ? 1.f : 0.f };
        ++nv;
    }
    for (int i = nv * 5; i < kGiMaxVol * 5; ++i) g_gi.rows[i] = float4{ 0, 0, 0, 0 };
    g_gi.rowsCount = nv;
}

/* Every lit material instance gets the probe grids (or none). */
void gi_bind(MaterialInstance* mi) {
    gi_ready();                              /* the sampler wants a 3D texture from the start */
    if (!g_gi.ok) {
        mi->setParameter("giCount", 0.f);
        return;
    }
    gi_build_rows();
    mi->setParameter("gi", g_gi.atlas ? g_gi.atlas : g_gi.none, g_gi.samp);
    mi->setParameter("giVol", g_gi.rows, kGiMaxVol * 5);
    mi->setParameter("giCount", (float)g_gi.rowsCount);
}

/* Shader for lit materials. For each volume around the pixel (smallest
   first, until one covers it fully): fetch the eight probes around it and
   weigh each by
     - plain trilinear distance,
     - which side of the surface it is on (behind the surface: almost none),
     - whether it can see the pixel (its reach along each axis),
     - whether it is valid (not inside a solid).
   If every probe drops out, fall back to the plain blend. */
#define GI_STR2(x) #x
#define GI_STR(x) GI_STR2(x)
/* For either stage: the light that arrives at wp, facing n, and how much of the
   sky's still does. False where no volume reaches. */
const char* kGiLight =
    "\n#ifndef ES_GI\n#define ES_GI true\n#endif\n"
    "bool giLight(highp vec3 wp, vec3 n, out vec3 Esum, out float sky) {"
    "  Esum = vec3(0.0);"
    "  sky = 1.0;"
    "  int nv = int(materialParams.giCount + 0.5);"
    "  if (nv == 0) return false;"
    "  float left = 1.0;"
    "  float openSum = 0.0;"
    "  float kSum = 0.0;"
    "  bool cap = getResolution().x < " GI_STR(17) ".0;"   /* a probe capture (kGiFace square) */
    "  for (int i = 0; i < " GI_STR(16) "; ++i) {"
    "    if (i >= nv || left < 0.001) break;"
    "    highp vec4 r0 = materialParams.giVol[i * 5 + 0];"
    "    highp vec4 r1 = materialParams.giVol[i * 5 + 1];"
    "    highp vec4 r2 = materialParams.giVol[i * 5 + 2];"
    "    vec4 dims = materialParams.giVol[i * 5 + 3];"
    "    vec4 misc = materialParams.giVol[i * 5 + 4];"
    "    if (cap) misc.xy = misc.zw;"
    "    if (misc.y < 0.5) continue;"
    "    bool fol = dims.x < 0.0;"             /* around the camera: see gi_build_rows */
    "    highp vec3 fc = vec3(0.0);"
    "    if (fol) { fc = vec3(r0.y, r1.x, r2.x); r0.y = 0.0; r1.x = 0.0; r2.x = 0.0; dims.x = -dims.x; }"
    "    vec3 e = 1.0 / max(vec3(length(r0.xyz), length(r1.xyz), length(r2.xyz)), vec3(1e-6));"
    "    vec3 cell = 2.0 * e / dims.xyz;"
    "    vec3 nb = vec3(dot(r0.xyz, n), dot(r1.xyz, n), dot(r2.xyz, n)) * e;"
    "    float off = min(0.3 * min(cell.x, min(cell.y, cell.z)), 1.0);"
    "    highp vec4 p4 = vec4(wp + n * off, 1.0);"
    "    highp vec3 q = vec3(dot(r0, p4), dot(r1, p4), dot(r2, p4));"
    "    vec3 aq = fol ? abs(q - fc) / (1.0 - 1.6 / dims.xyz) : abs(q);"
    "    float far = max(aq.x, max(aq.y, aq.z));"
    "    if (far > 1.04) continue;"
    "    float edge = 1.0 - (fol ? smoothstep(0.7, 1.0, far) : smoothstep(1.0, 1.04, far));"
    "    vec3 g = clamp((q * 0.5 + 0.5) * dims.xyz - 0.5, vec3(0.0), dims.xyz - 1.0);"
    "    ivec3 gmax = ivec3(dims.xyz + 0.5) - 1;"
    "    ivec3 g0 = min(ivec3(floor(g)), gmax);"
    "    vec3 f = g - vec3(g0);"
    "    int zo = int(dims.w + 0.5);"
    "    float wa[8]; float wf[8]; float wp0[8];"
    "    float ws = 0.0;"
    "    float wsf = 0.0;"
    /* Around the camera: how well each probe sees along each axis toward the
       pixel. A probe diagonally past a corner sees along both walls and so
       seems to see in; it counts only if its neighbor on one way round the
       corner sees the rest of the way. */
    "    vec3 sees[8]; vec4 d0[8]; vec4 d1[8];"
    "    for (int c = 0; c < 8; ++c) {"
    "      ivec3 o = ivec3(c & 1, (c >> 1) & 1, (c >> 2) & 1);"
    "      ivec3 gc = min(g0 + o, gmax);"
    "      ivec3 tc = ivec3(gc.x, gc.y, gc.z + zo);"
    "      vec4 D0 = texelFetch(materialParams_gi, tc + ivec3(" GI_STR(128) ", 0, 0), 0);"
    "      vec4 D1 = texelFetch(materialParams_gi, tc + ivec3(" GI_STR(160) ", 0, 0), 0);"
    "      d0[c] = D0; d1[c] = D1;"
    "      if (!fol) continue;"
    "      vec3 dg = vec3(gc) - g;"
    "      vec3 have = vec3(dg.x > 0.0 ? D0.y : D0.x, dg.y > 0.0 ? D0.w : D0.z, dg.z > 0.0 ? D1.y : D1.x);"
    "      sees[c] = D1.z > 0.5 ? clamp((have + 0.2 - abs(dg)) / 0.4, 0.0, 1.0) : vec3(0.5);"
    "    }"
    "    for (int c = 0; c < 8; ++c) {"
    "      ivec3 o = ivec3(c & 1, (c >> 1) & 1, (c >> 2) & 1);"
    "      ivec3 gc = min(g0 + o, gmax);"
    "      vec3 t = mix(1.0 - f, f, vec3(o));"
    "      float w = t.x * t.y * t.z;"
    "      vec4 D0 = d0[c]; vec4 D1 = d1[c];"
    "      vec3 dg = vec3(gc) - g;"
    "      vec3 dw = dg * cell;"
    /* around the camera: measured from the surface itself, or a probe near a
       wall counts in between the probes and not in front of them */
    "      if (fol) dw += nb * off;"
    "      float len = length(dw);"
    "      float cosv = len > 1e-4 ? dot(nb, dw) / len : 1.0;"
    "      float side = (cosv + 1.0) * 0.5;"
    "      side = side * side + 0.02;"
    "      float vis;"
    "      wf[c] = 0.0;"
    "      if (fol) {"
    "        vec3 see = sees[c]; vec3 sx = sees[c ^ 1]; vec3 sy = sees[c ^ 2]; vec3 sz = sees[c ^ 4];"
    "        vis = see.x * see.y * see.z * max(sx.y, sy.x) * max(sx.z, sz.x) * max(sy.z, sz.y);"
    "        wf[c] = w * side * D1.z;"         /* for spots no probe sees: at least none from inside a wall */
    "        wsf += wf[c];"
    "      } else {"
    "        vec3 need = abs(dg);"
    "        vec3 have = vec3(dg.x > 0.0 ? D0.y : D0.x, dg.y > 0.0 ? D0.w : D0.z, dg.z > 0.0 ? D1.y : D1.x);"
    "        vis = (need.x <= have.x + 0.15 && need.y <= have.y + 0.15 && need.z <= have.z + 0.15) ? 1.0 : 0.0;"
    "      }"
    "      wp0[c] = w;"
    "      wa[c] = w * side * vis * D1.z;"
    "      ws += wa[c];"
    "    }"
    /* one weight a probe, then the light itself: two neighbors along x come
       in one filtered read, placed between them by their weights */
    "    float sure = fol && wsf > 1e-4 ? clamp(ws / (0.08 * wsf), 0.0, 1.0) : 1.0;"
    "    vec4 aR = vec4(0.0); vec4 aG = vec4(0.0); vec4 aB = vec4(0.0); vec4 aS = vec4(0.0);"
    "    vec3 inv = 1.0 / vec3(textureSize(materialParams_gi, 0));"
    "    for (int c = 0; c < 8; c += 2) {"
    "      vec2 w2 = ws > 1e-4 ? vec2(wa[c], wa[c + 1]) / ws : vec2(wp0[c], wp0[c + 1]);"
    "      if (sure < 1.0) w2 = mix(vec2(wf[c], wf[c + 1]) / wsf, w2, sure);"
    "      float w = w2.x + w2.y;"
    "      if (w < 1e-5) continue;"
    "      ivec3 gc = min(g0 + ivec3(0, (c >> 1) & 1, (c >> 2) & 1), gmax);"
    "      vec3 tc = vec3(gc.x, gc.y, gc.z + zo) + 0.5;"
    "      if (g0.x < gmax.x) tc.x += w2.y / w;"
    "      tc *= inv;"
    "      float s = 32.0 * inv.x;"
    "      aR += textureLod(materialParams_gi, tc, 0.0) * w;"
    "      aG += textureLod(materialParams_gi, tc + vec3(s, 0.0, 0.0), 0.0) * w;"
    "      aB += textureLod(materialParams_gi, tc + vec3(2.0 * s, 0.0, 0.0), 0.0) * w;"
    "      aS += textureLod(materialParams_gi, tc + vec3(3.0 * s, 0.0, 0.0), 0.0) * w;"
    "    }"
    "    vec4 basis = vec4(1.0, n.y, n.z, n.x);"
    "    vec3 E = max(vec3(dot(aR, basis), dot(aG, basis), dot(aB, basis)), vec3(0.0));"
    "    float open = clamp(dot(aS, basis), 0.0, 1.0);"
    "    float wv = edge * left;"
    "    Esum += E * misc.x * wv;"
    "    openSum += open * wv;"
    "    kSum += wv;"
    "    left -= wv;"
    "  }"
    "  if (kSum <= 0.0) return false;"
    "  sky = (1.0 - kSum) + openSum;"
    "  return true;"
    "}";
const std::string kGiShader = std::string(kGiLight) +
    "void giApply(inout MaterialInputs material) {"
    "  vec3 E; float sky;"
    "  if (!giLight(getUserWorldPosition(), normalize(shading_normal), E, sky)) return;"
    /* w 0: as bright as it is. Filament starts at 1, dimmed by the camera's exposure to nothing */
    "  material.emissive = vec4(material.emissive.rgb + material.baseColor.rgb * (1.0 - material.metallic) * E, 0.0);"
    "  material.ambientOcclusion *= sky;"
    "}";
static_assert(kGiMaxVol == 16 && kGiAxis == 32 && kGiFace == 16, "kGiShader spells out these numbers");

/* Size the grid for a box: spacing by detail, at most kGiAxis a side and
   kGiMaxProbes in all. */
void gi_size(GiVol& v, const float3& ext) {
    const float spacing = v.detail <= 1 ? 4.f : (v.detail >= 3 ? 1.5f : 2.5f);
    for (int a = 0; a < 3; ++a) {
        float side = 2.f * (a == 0 ? ext.x : (a == 1 ? ext.y : ext.z));
        v.n[a] = std::clamp((int)std::lround(side / spacing), 1, kGiAxis);
    }
    while (v.n[0] * v.n[1] * v.n[2] > kGiMaxProbes) {
        int a = 0;
        for (int k = 1; k < 3; ++k) if (v.n[k] > v.n[a]) a = k;
        --v.n[a];
    }
}

/* ---- capturing -------------------------------------------------------------- */

/* Main camera position, for "near the camera first". */
float3 gi_camera_pos() {
    if (!A->camera) return float3{ 0, 0, 0 };
    mat4 m = A->camera->getModelMatrix();
    return float3{ (float)m[3].x, (float)m[3].y, (float)m[3].z };
}

/* Live: queue the probes within r of c, nearest first (most of what a
   change does to the light is close to it). */
void gi_mark_dirty(GiVol& v, const float3& c, float r) {
    int count = gi_count(v);
    if ((int)v.queued.size() != count) return;
    std::vector<std::pair<float, int>> hits;
    for (int i = 0; i < count; ++i) {
        float d = length(gi_probe_pos(v, i) - c);
        if (d <= r && !v.queued[(size_t)i]) hits.push_back({ d, i });
    }
    std::sort(hits.begin(), hits.end());
    /* the nearest go to the front, ahead of older work */
    for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
        v.urgent.push_front(it->second);
        v.queued[(size_t)it->second] = 1;
    }
}

/* The probe a live volume should do next: first anything near a change,
   then every other one from the block around the camera, the rest round the
   whole grid. */
int gi_next_live(GiVol& v, bool nearTurn, const float3& cam) {
    int count = gi_count(v);
    while (!v.urgent.empty()) {
        int i = v.urgent.front();
        v.urgent.pop_front();
        if (i < count) { v.queued[(size_t)i] = 0; return i; }
    }
    if (nearTurn) {
        float4 q4 = v.inv * float4{ cam, 1.f };
        float3 q = q4.xyz;
        if (std::abs(q.x) <= 1.3f && std::abs(q.y) <= 1.3f && std::abs(q.z) <= 1.3f) {
            int c[3], lo[3], hi[3];
            for (int a = 0; a < 3; ++a) {
                c[a] = std::clamp((int)std::floor((q[a] * 0.5f + 0.5f) * v.n[a]), 0, v.n[a] - 1);
                lo[a] = std::max(0, c[a] - 3);
                hi[a] = std::min(v.n[a] - 1, c[a] + 3);
            }
            int sx = hi[0] - lo[0] + 1, sy = hi[1] - lo[1] + 1, sz = hi[2] - lo[2] + 1;
            int block = sx * sy * sz;
            int k = v.nearCursor++ % block;
            int x = lo[0] + k % sx, y = lo[1] + (k / sx) % sy, z = lo[2] + k / (sx * sy);
            return x + v.n[0] * (y + v.n[1] * z);
        }
    }
    int i = v.cursor;
    if (++v.cursor >= count) v.cursor = 0;
    return i;
}

/* This frame's capture work, inside beginFrame / endFrame. The sky is taken
   away while the probes look around, so whatever is left in the clear color
   (alpha 0) is where the sky would be. Work stops at a time budget: more
   while a volume bakes, a little for live ones. */
void gi_capture() {
    if (!g_gi.ok || g_gi.vols.empty() || !g_gi.atlas) return;
    bool baking = false, live = false, urgent = false;
    for (const GiVol& v : g_gi.vols) {
        if (v.follow || v.lastFrame != g_gi.frame || v.zOff < 0) continue;   /* those are traced: filament_bounce.inl */
        if (v.pass < kGiDone) baking = true;
        else if (v.live) { live = true; if (!v.urgent.empty()) urgent = true; }
    }
    if (!baking && !live) return;
    /* Live with nothing changing only trickles (one probe every fourth frame:
       a probe is six renders), so a still scene costs little; a change gets
       the full budget. */
    if (!baking && !urgent && (g_gi.frame & 3) != 0) return;
    const double budgetMs = baking ? 7.0 : (urgent ? 1.5 : 0.25);
    auto t0 = std::chrono::steady_clock::now();
    auto elapsed = [&]() {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    };

    Skybox* sky = A->scene->getSkybox();
    A->scene->setSkybox(nullptr);
    /* The first pass sees walls without sky light: inside a room most of it
       would be blocked, and starting from full sky leaves rooms too bright
       after a short bake. Later passes use what the probes found. */
    IndirectLight* ibl = A->scene->getIndirectLight();
    float iblK = ibl ? ibl->getIntensity() : 0.f;
    /* The main clear is opaque black; probes need alpha 0 where nothing is. */
    Renderer::ClearOptions mainClear = A->renderer->getClearOptions();
    Renderer::ClearOptions probeClear = mainClear;
    probeClear.clear = true;
    probeClear.clearColor = { 0, 0, 0, 0 };
    A->renderer->setClearOptions(probeClear);
    const float3 cam = gi_camera_pos();
    A->giScene->setIndirectLight(ibl);       /* borrowed for the captures only */

    /* Bakes go one volume at a time, the one nearest the camera first, so
       the room you look at gets its light soonest; live volumes take turns
       with what time is left. */
    std::vector<size_t> order;
    for (size_t k = 0; k < g_gi.vols.size(); ++k) {
        const GiVol& v = g_gi.vols[k];
        if (!v.follow && v.lastFrame == g_gi.frame && v.zOff >= 0 && (v.pass < kGiDone || v.live)) order.push_back(k);
    }
    auto dist = [&](const GiVol& v) {
        float3 q = (v.inv * float4{ cam, 1.f }).xyz;
        float3 o{ std::max(std::abs(q.x) - 1.f, 0.f) * length(v.xf[0].xyz),
                  std::max(std::abs(q.y) - 1.f, 0.f) * length(v.xf[1].xyz),
                  std::max(std::abs(q.z) - 1.f, 0.f) * length(v.xf[2].xyz) };
        return length(o);
    };
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        const GiVol& A1 = g_gi.vols[a];
        const GiVol& B1 = g_gi.vols[b];
        bool ba = A1.pass < kGiDone, bb = B1.pass < kGiDone;
        if (ba != bb) return ba;
        return dist(A1) < dist(B1);
    });
    if (!order.empty() && g_gi.vols[order[0]].pass >= kGiDone) {
        /* only live work: rotate who goes first so all of them move */
        std::rotate(order.begin(), order.begin() + (ptrdiff_t)(g_gi.frame % (int)order.size()), order.end());
    }

    size_t firstLive = order.size();
    for (size_t k = 0; k < order.size(); ++k)
        if (g_gi.vols[order[k]].pass >= kGiDone) { firstLive = k; break; }
    int jobs = 0;
    size_t oi = 0;
    int liveRun = 0;
    while (jobs < kGiSlots && elapsed() < budgetMs && oi < order.size()) {
        GiVol& v = g_gi.vols[order[oi]];
        int count = gi_count(v);
        int probe = -1, pass = v.pass;
        if (v.pass < kGiDone) {
            /* baking: walk the grid; probes inside solids cost nothing */
            while (v.pass < kGiDone && probe < 0 && elapsed() < budgetMs) {
                int i = v.cursor;
                pass = v.pass;
                if (++v.cursor >= count) {
                    v.cursor = 0;
                    ++v.pass;
                    gi_pass_done(v);
                }
                gi_check_probe(v, i);
                if (v.valid[(size_t)i]) probe = i;
            }
        } else if (v.live) {
            for (int tries = 0; tries < 8 && probe < 0; ++tries) {
                int i = gi_next_live(v, ((g_gi.frame + jobs + tries) & 1) == 0, cam);
                v.checked[(size_t)i] = 0;        /* things move: look again */
                gi_check_probe(v, i);
                if (v.valid[(size_t)i]) probe = i;
            }
        }
        if (probe < 0) { ++oi; liveRun = 0; continue; }   /* this one is done for now */
        if (v.pass >= kGiDone && ++liveRun >= 4) {   /* live: a few each, then the next, round again */
            liveRun = 0;
            if (++oi >= order.size()) oi = firstLive;
        }
        if (ibl) ibl->setIntensity(pass == 0 ? 0.f : iblK);
        GiSlot& s = g_gi.slot[jobs++];
        float3 p = gi_probe_pos(v, probe);
        auto* rd = new GiRead();
        rd->vol = v.id;
        rd->probe = probe;
        rd->gen = v.gen;
        rd->px.assign((size_t)6 * kGiFace * kGiFace * 4, 0.f);
        g_gi.reads.push_back(rd);
        for (int f = 0; f < 6; ++f) {
            View* view = s.view[f];
            view_like_main(view);
            view->setScene(A->giScene);
            view->setViewport({ 0, 0, kGiFace, kGiFace });
            view->setRenderTarget(s.rt[f]);
            view->setBlendMode(View::BlendMode::TRANSLUCENT);   /* keep alpha 0 where nothing was drawn */
            Camera* c = s.cam[f];
            c->setExposure(8.0f, 1.0f / 125.0f, 100.0f);
            c->setProjection(90.0, 1.0, 0.02, (double)A->camFar, Camera::Fov::VERTICAL);
            double3 pos{ p.x, p.y, p.z };
            double3 dir{ kGiDir[f][0], kGiDir[f][1], kGiDir[f][2] };
            double3 up{ kGiDir[f][3], kGiDir[f][4], kGiDir[f][5] };
            c->lookAt(pos, pos + dir, up);
            A->renderer->render(view);
            struct Ctx { GiRead* r; int face; };
            auto* ctx = new Ctx{ rd, f };
            float* dst = rd->px.data() + (size_t)f * kGiFace * kGiFace * 4;
            A->renderer->readPixels(s.rt[f], 0, 0, kGiFace, kGiFace,
                Texture::PixelBufferDescriptor(dst, (size_t)kGiFace * kGiFace * 4 * sizeof(float),
                    Texture::Format::RGBA, Texture::Type::FLOAT,
                    [](void*, size_t, void* u) {
                        auto* c = static_cast<Ctx*>(u);
                        c->r->got |= 1 << c->face;
                        delete c;
                    }, ctx));
        }
    }
    if (ibl) ibl->setIntensity(iblK);
    A->giScene->setIndirectLight(nullptr);   /* it is rebuilt every frame */
    A->renderer->setClearOptions(mainClear);
    A->scene->setSkybox(sky);
}

/* Probes whose six faces are back: turn them into light. */
void gi_collect() {
    for (size_t i = 0; i < g_gi.reads.size();) {
        GiRead* r = g_gi.reads[i];
        if (r->got != 0x3F) { ++i; continue; }
        for (GiVol& v : g_gi.vols)
            if (v.id == r->vol && v.gen == r->gen && r->probe < gi_count(v)) gi_solve(v, *r);
        delete r;
        g_gi.reads.erase(g_gi.reads.begin() + (long)i);
    }
    /* follow volumes ease and go up sixty times a second at most, whatever
       the frame rate: light settles in the same time on every computer */
    static std::chrono::steady_clock::time_point last;
    static int ticks = 0;
    const auto now = std::chrono::steady_clock::now();
    const bool tick = now - last >= std::chrono::milliseconds(15);
    if (tick) { last = now; ++ticks; }
    int turn = ticks;
    for (GiVol& v : g_gi.vols) {
        if (!v.dirty && !v.easing) continue;
        if (v.follow && !v.moved && (++turn % 3 != 0 || !tick)) continue;   /* they take turns: it is a lot to send */
        v.moved = false;
        gi_upload(v);
    }
}

/* Editor view of a volume: one small ball a probe, lit by what it holds.
   Probes inside solids are left out; big grids show every second or third
   probe along each side, so the editor stays fast. */
void gi_draw_probes() {
    if (!g_gi.ok) return;
    for (int id : g_gi.show) {
        for (const GiVol& v : g_gi.vols) {
            if (v.id != id) continue;
            int count = gi_count(v);
            int step = count > 6400 ? 3 : (count > 800 ? 2 : 1);   /* each one is a draw */
            float3 ext{ length(v.xf[0].xyz), length(v.xf[1].xyz), length(v.xf[2].xyz) };
            float rad = std::clamp(std::min({ ext.x / v.n[0], ext.y / v.n[1], ext.z / v.n[2] }) * 0.18f * step, 0.06f, 0.35f);
            for (int i = 0; i < count; ++i) {
                int x = i % v.n[0], y = (i / v.n[0]) % v.n[1], z = i / (v.n[0] * v.n[1]);
                if (step > 1 && (x % step || y % step || z % step)) continue;
                if (!v.valid[(size_t)i]) continue;
                const float* s = v.sh.data() + (size_t)i * 16;
                /* what an upward face here would get, plus a share of the sky */
                float open = std::clamp(s[12] + s[13], 0.f, 1.f);
                float c[3];
                for (int ch = 0; ch < 3; ++ch) c[ch] = std::max(0.f, s[ch * 4] + s[ch * 4 + 1]) + open * 0.35f;
                float m = std::max({ c[0], c[1], c[2], 1.f });
                auto to8 = [&](float q) { return (int)std::lround(std::pow(std::clamp(q / m, 0.f, 1.f), 1.f / 2.2f) * 255.f); };
                float3 p = gi_probe_pos(v, i);
                float xf[16] = { rad * 2, 0, 0, 0,  0, rad * 2, 0, 0,  0, 0, rad * 2, 0,  p.x, p.y, p.z, 1 };
                MaterialInstance* mi = unlit_mi(to8(c[0]), to8(c[1]), to8(c[2]), 255, 0);
                add_mesh(A->unit[2].vb, A->unit[2].ib, A->unit[2].count, mat_from(xf), mi, 0, 6, true, 2);
            }
        }
    }
}

/* An opaque shape of the scene layer: a probe inside it is skipped, and it
   stops what probes see. Only kept while there are volumes. */
void gi_note_solid(int kind, const float xform[16]) {
    if (g_gi.vols.empty() || g_gi.solids.size() >= 20000) return;
    mat4f m = mat_from(xform);
    float3 sx = m[0].xyz, sy = m[1].xyz, sz = m[2].xyz;
    if (dot(sx, sx) < 1e-8f || dot(sy, sy) < 1e-8f || dot(sz, sz) < 1e-8f) return;
    float l[3] = { length(sx), length(sy), length(sz) };
    std::sort(l, l + 3);
    g_gi.solids.push_back({ inverse(m), kind, l[1], m[3].xyz, 0.5f * std::sqrt(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]) });
}
