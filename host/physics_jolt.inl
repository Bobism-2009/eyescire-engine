/* Jolt Physics for RENDER 3D scenes. Included from engine.cpp.
   Scene coords: +Y down the screen, +Z into the screen.
   Jolt coords:  +Y up, +Z out of the screen (right-handed). */

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <thread>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Geometry/Triangle.h>
#include <Jolt/Physics/Collision/GroupFilter.h>
#include <Jolt/Physics/SoftBody/SoftBodyCreationSettings.h>
#include <Jolt/Physics/SoftBody/SoftBodyMotionProperties.h>
#include <Jolt/Physics/SoftBody/SoftBodyContactListener.h>
#include <array>
#include <map>
#include <set>

JPH_SUPPRESS_WARNINGS

/* render3d side (filament_draw.inl): the corners of a model, in its unit box;
   where a cloth's object is, bones and keyframes included, in metres; the wind
   in metres a second. */
namespace r3d {
static bool soft_model_points(const Entity& e, std::vector<float>& out);
static bool cloth_frame(const Entity& e, float ppm, float out[16]);
static void cloth_wind(float out[3]);
}

/* Implementation lives in the TU anonymous namespace (same as HitCache / solid_depth). */
namespace {

using namespace JPH;

constexpr uint32_t kJoltInvalid = 0xffffffffu;

namespace JoltLayers {
    static constexpr ObjectLayer NON_MOVING = 0;
    static constexpr ObjectLayer MOVING = 1;
    static constexpr ObjectLayer SOFT = 2;      /* soft bodies */
    static constexpr ObjectLayer SHELL = 3;     /* what soft bodies feel of each other, and nothing else does */
    static constexpr ObjectLayer CLOTH = 4;     /* feels solid things; no question about the world finds it */
    static constexpr ObjectLayer NUM_LAYERS = 5;
}

class JoltObjectLayerPairFilter : public ObjectLayerPairFilter {
public:
    bool ShouldCollide(ObjectLayer a, ObjectLayer b) const override {
        switch (a) {
        case JoltLayers::NON_MOVING: return b == JoltLayers::MOVING || b == JoltLayers::SOFT || b == JoltLayers::CLOTH;
        case JoltLayers::MOVING:     return b != JoltLayers::SHELL;
        case JoltLayers::SOFT:       return b != JoltLayers::CLOTH;
        case JoltLayers::SHELL:      return b == JoltLayers::SOFT;
        case JoltLayers::CLOTH:      return b == JoltLayers::NON_MOVING || b == JoltLayers::MOVING;
        default:                     return false;
        }
    }
};

/* For questions asked of the world: soft bodies answer for themselves. */
struct JoltNoShells : ObjectLayerFilter {
    bool ShouldCollide(ObjectLayer l) const override { return l != JoltLayers::SHELL && l != JoltLayers::CLOTH; }
};

namespace JoltBPLayers {
    static constexpr BroadPhaseLayer NON_MOVING(0);
    static constexpr BroadPhaseLayer MOVING(1);
    static constexpr uint NUM_LAYERS(2);
}

class JoltBPLayerInterface final : public BroadPhaseLayerInterface {
public:
    JoltBPLayerInterface() {
        mMap[JoltLayers::NON_MOVING] = JoltBPLayers::NON_MOVING;
        mMap[JoltLayers::MOVING] = JoltBPLayers::MOVING;
        mMap[JoltLayers::SOFT] = JoltBPLayers::MOVING;
        mMap[JoltLayers::SHELL] = JoltBPLayers::MOVING;
        mMap[JoltLayers::CLOTH] = JoltBPLayers::MOVING;
    }
    uint GetNumBroadPhaseLayers() const override { return JoltBPLayers::NUM_LAYERS; }
    BroadPhaseLayer GetBroadPhaseLayer(ObjectLayer inLayer) const override {
        return mMap[inLayer];
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(BroadPhaseLayer inLayer) const override {
        switch ((BroadPhaseLayer::Type)inLayer) {
        case (BroadPhaseLayer::Type)JoltBPLayers::NON_MOVING: return "NON_MOVING";
        case (BroadPhaseLayer::Type)JoltBPLayers::MOVING:     return "MOVING";
        default: return "INVALID";
        }
    }
#endif
private:
    BroadPhaseLayer mMap[JoltLayers::NUM_LAYERS];
};

class JoltObjectVsBroadPhaseFilter : public ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(ObjectLayer inLayer1, BroadPhaseLayer inLayer2) const override {
        switch (inLayer1) {
        case JoltLayers::NON_MOVING: return inLayer2 == JoltBPLayers::MOVING;
        case JoltLayers::MOVING:
        case JoltLayers::SOFT:
        case JoltLayers::CLOTH:      return true;
        case JoltLayers::SHELL:      return inLayer2 == JoltBPLayers::MOVING;
        default:                     return false;
        }
    }
};

struct JoltWorld {
    bool inited = false;
    TempAllocatorImpl* temp = nullptr;
    JobSystem* jobs = nullptr;
    PhysicsSystem* system = nullptr;
    JoltBPLayerInterface bpLayers;
    JoltObjectVsBroadPhaseFilter objVsBp;
    JoltObjectLayerPairFilter objPair;
};

static JoltWorld g_jolt;

/* glass.inl: breakable glass hooks */
static bool glass_wants_body(const Entity& e);
static void glass_jolt_begin();
static void glass_jolt_before();
static void glass_jolt_after(float dt);
static void glass_jolt_end();
static bool g_joltTypes = false;
/* The first frames after Play often include a shader-compile hitch. Those
   must not fast-forward the pile, or every launch settles differently. */
static int g_joltHold = 0;

static void jolt_ensure_types() {
    if (g_joltTypes) return;
    RegisterDefaultAllocator();
    Factory::sInstance = new Factory();
    RegisterTypes();
    g_joltTypes = true;
}

static bool jolt_active() { return g_jolt.system != nullptr; }

static BodyID jolt_id(const Entity& e) {
    return BodyID(e.joltBody);
}

static bool jolt_has(const Entity& e) {
    return e.joltBody != kJoltInvalid;
}

/* Scene center (px) → Jolt meters. */
static RVec3 scene_to_jolt(float cx, float cy, float cz, float ppm) {
    return RVec3(cx / ppm, -cy / ppm, -cz / ppm);
}

static void jolt_to_scene(RVec3Arg p, float ppm, float& cx, float& cy, float& cz) {
    cx = (float)p.GetX() * ppm;
    cy = -(float)p.GetY() * ppm;
    cz = -(float)p.GetZ() * ppm;
}

/* Match orient_matrix: orient_matrix already produces a right-handed Y-up /
   Z-out rotation matrix (identical to Filament, OpenGL, and Vulkan), which is
   the exact same coordinate frame Jolt uses. Do not flip Y/Z again. */
static Quat scene_orient_to_jolt(int rotX, int rotY, int rotDeg) {
    float m[16];
    orient_matrix(m, rotX, rotY, rotDeg);
    Vec3 jx(m[0], m[1], m[2]);
    Vec3 jy(m[4], m[5], m[6]);
    Vec3 jz(m[8], m[9], m[10]);
    /* Re-orthonormalize in case of float drift. */
    jx = jx.Normalized();
    jz = jx.Cross(jy).Normalized();
    jy = jz.Cross(jx);
    Mat44 mat = Mat44::sIdentity();
    mat.SetAxisX(jx);
    mat.SetAxisY(jy);
    mat.SetAxisZ(jz);
    return mat.GetQuaternion().Normalized();
}

static void jolt_orient_to_scene(QuatArg q, int& rotX, int& rotY, int& rotDeg) {
    Mat44 mat = Mat44::sRotation(q);
    Vec3 jx = mat.GetAxisX();
    Vec3 jy = mat.GetAxisY();
    Vec3 jz = mat.GetAxisZ();
    float m[16];
    mat4_ident(m);
    m[0] = jx.GetX(); m[1] = jx.GetY(); m[2] = jx.GetZ();
    m[4] = jy.GetX(); m[5] = jy.GetY(); m[6] = jy.GetZ();
    m[8] = jz.GetX(); m[9] = jz.GetY(); m[10] = jz.GetZ();
    orient_extract(m, &rotX, &rotY, &rotDeg);
}

static EMotionType jolt_motion(int bodyType) {
    if (bodyType == 0) return EMotionType::Static;
    if (bodyType == 2) return EMotionType::Kinematic;
    return EMotionType::Dynamic;
}

static ObjectLayer jolt_layer(int bodyType) {
    return bodyType == 0 ? JoltLayers::NON_MOVING : JoltLayers::MOVING;
}

static ShapeRefC jolt_make_shape(const Entity& e, float ppm) {
    int w = e.w < 4 ? 4 : e.w;
    int h = e.h < 4 ? 4 : e.h;
    int d = solid_depth(e);
    if (d < 4) d = w;

    /* Model mesh hitboxes: compound of XY pieces extruded in Z, or triangle mesh. */
    if (e.hitbox > 0 && e.kind == "model") {
        const HitCache& cache = hitbox_cache(e);
        if (!cache.pieces.empty()) {
            StaticCompoundShapeSettings compound;
            compound.SetEmbedded();
            float hz = (float)d * 0.5f / ppm;
            if (hz < 0.05f) hz = 0.05f;
            for (const HitPiece& p : cache.pieces) {
                float hx = p.hw / ppm;
                float hy = p.hh / ppm;
                if (hx < 0.01f) hx = 0.01f;
                if (hy < 0.01f) hy = 0.01f;
                /* Piece offsets are scene px (Y down); flip Y into Jolt. */
                Vec3 offset(p.cx / ppm, -p.cy / ppm, 0.f);
                /* Jolt makes no box thinner than its edge rounding, and a
                   failed result holds no shape */
                float round = std::min(cDefaultConvexRadius, std::min({ hx, hy, hz }) * 0.5f);
                BoxShapeSettings box(Vec3(hx, hy, hz), round);
                box.SetEmbedded();
                ShapeSettings::ShapeResult piece = box.Create();
                if (piece.IsValid()) compound.AddShape(offset, Quat::sIdentity(), piece.Get());
            }
            ShapeSettings::ShapeResult r = compound.Create();
            if (r.IsValid()) return r.Get();
        } else if (!cache.skin.empty() && e.bodyType == 0) {
            /* Static triangle mesh from skin (scene offsets → Jolt). */
            TriangleList tris;
            for (size_t i = 0; i + 8 < cache.skin.size(); i += 9) {
                Float3 v0(cache.skin[i] / ppm, -cache.skin[i + 1] / ppm, -cache.skin[i + 2] / ppm);
                Float3 v1(cache.skin[i + 3] / ppm, -cache.skin[i + 4] / ppm, -cache.skin[i + 5] / ppm);
                Float3 v2(cache.skin[i + 6] / ppm, -cache.skin[i + 7] / ppm, -cache.skin[i + 8] / ppm);
                tris.push_back(Triangle(v0, v1, v2));
            }
            if (!tris.empty()) {
                MeshShapeSettings mesh(tris);
                mesh.SetEmbedded();
                ShapeSettings::ShapeResult r = mesh.Create();
                if (r.IsValid()) return r.Get();
            }
        }
    }

    if (e.kind == "sphere") {
        float rad = (float)(w < h ? w : h) * 0.5f / ppm;
        if (rad < 0.05f) rad = 0.05f;
        return new SphereShape(rad);
    }
    if (e.kind == "capsule" || (e.kind == "model" && e.hitbox == HITBOX_CAPSULE)) {
        float rad = (float)w * 0.5f / ppm;
        if (rad < 0.05f) rad = 0.05f;
        float halfCyl = ((float)h * 0.5f / ppm) - rad;
        if (halfCyl < 0.01f) {
            /* Too short for a capsule cylinder — use a sphere. */
            return new SphereShape(rad);
        }
        return new CapsuleShape(halfCyl, rad);
    }
    if (e.kind == "tree") {
        /* the trunk only: a cylinder up the middle of the box, from the
           ground to where the crown starts, so nothing rests on the crown */
        static const float kTrunk[5] = { 0.048f, 0.026f, 0.022f, 0.f, 0.f };
        float rad = (float)h * kTrunk[std::clamp(e.treeSpecies, 0, 4)] / ppm;
        float halfH = (float)h * 0.35f / ppm;
        if (rad < 0.05f) rad = 0.05f;
        if (halfH < 0.05f) halfH = 0.05f;
        float drop = (float)h * 0.5f / ppm - halfH;
        return new RotatedTranslatedShape(Vec3(0.f, -drop, 0.f), Quat::sIdentity(), new CylinderShape(halfH, rad));
    }
    if (e.kind == "cylinder") {
        float rad = (float)w * 0.5f / ppm;
        float halfH = (float)h * 0.5f / ppm;
        if (rad < 0.05f) rad = 0.05f;
        if (halfH < 0.05f) halfH = 0.05f;
        return new CylinderShape(halfH, rad);
    }

    /* cube / model AABB / extruded rect */
    float hx = (float)w * 0.5f / ppm;
    float hy = (float)h * 0.5f / ppm;
    float hz = (float)d * 0.5f / ppm;
    if (hx < 0.05f) hx = 0.05f;
    if (hy < 0.05f) hy = 0.05f;
    if (hz < 0.05f) hz = 0.05f;
    return new BoxShape(Vec3(hx, hy, hz));
}

static uint32_t g_forestBody = kJoltInvalid;   /* all forest trunks while playing */
static std::vector<uint32_t> g_plantBodies;   /* trunks and rocks of .plants files, a body for each 128 m square */

static void jolt_add_plants(float ppm) {
    const float M = 100.f / ppm;   /* a metre */
    std::map<std::pair<int, int>, std::vector<std::pair<const PlantSolidKind*, const float*>>> squares;
    plants_each_solid(-1e9f, -1e9f, 1e9f, 1e9f, [&](const PlantSolidKind& q, const float* p) {
        squares[{ (int)std::floor(p[0] / 128.f), (int)std::floor(p[2] / 128.f) }].push_back({ &q, p });
    });
    std::unordered_map<const PlantSolidKind*, ShapeRefC> hulls;
    for (const auto& sq : squares) {
        StaticCompoundShapeSettings comp;
        comp.SetEmbedded();
        const Vec3 mid((sq.first.first + 0.5f) * 128.f * M, 0.f, -(sq.first.second + 0.5f) * 128.f * M);
        for (const auto& it : sq.second) {
            const PlantSolidKind& q = *it.first;
            const float* p = it.second;
            const Quat turn = Quat::sRotation(Vec3::sAxisY(), p[4]);
            const Vec3 o = Vec3(p[0] * M, p[1] * M, -p[2] * M) - mid;
            if (q.type == 1) {
                const float hh = std::max(0.5f * q.h * p[3] * M, 0.05f), r = std::max(q.r * p[3] * M, 0.03f);
                comp.AddShape(o + turn * Vec3(q.x * p[3] * M, 0.f, q.z * p[3] * M) + Vec3(0.f, hh, 0.f), Quat::sIdentity(), new CylinderShape(hh, r, std::min(0.05f, r * 0.5f)));
                continue;
            }
            auto h = hulls.find(&q);
            if (h == hulls.end()) {
                Array<Vec3> pts;
                for (size_t k = 0; k + 2 < q.pts.size(); k += 3) pts.push_back(Vec3(q.pts[k], q.pts[k + 1], q.pts[k + 2]) * M);
                ConvexHullShapeSettings hs(pts, 0.01f);
                hs.SetEmbedded();
                ShapeSettings::ShapeResult r = hs.Create();
                h = hulls.emplace(&q, r.IsValid() ? ShapeRefC(r.Get()) : ShapeRefC()).first;
            }
            if (h->second == nullptr) continue;
            /* it lies on the slope: see the shader in filament_plants.inl */
            const float sx = std::floor(p[5] / 256.f) / 127.5f - 1.f, sz = std::fmod(p[5], 256.f) / 127.5f - 1.f;
            const Quat lie = Quat::sFromTo(Vec3::sAxisY(), Vec3(-sx, 1.f, -sz).Normalized());
            comp.AddShape(o, lie * turn, new ScaledShape(h->second, Vec3::sReplicate(std::max(p[3], 0.01f))));
        }
        ShapeSettings::ShapeResult r = comp.Create();
        if (!r.IsValid()) continue;
        BodyCreationSettings bs(r.Get(), RVec3(mid), Quat::sIdentity(), EMotionType::Static, jolt_layer(0));
        const BodyID id = g_jolt.system->GetBodyInterface().CreateAndAddBody(bs, EActivation::DontActivate);
        if (!id.IsInvalid()) g_plantBodies.push_back(id.GetIndexAndSequenceNumber());
    }
}

struct JoltTerrain { uint32_t body; int slot; std::array<int, 8> made; };   /* made: what it was built from */
static std::vector<JoltTerrain> g_terrBodies;   /* one static height field per terrain */

static std::array<int, 8> terr_solid_key(const Entity& e) {
    return { e.id, e.terrRev, e.x, e.y, e.z, e.w, e.h, terr_depth(e) };
}

/* A terrain's ground as a Jolt height field (rows flipped so +z runs the
   way Jolt expects and the surface faces up). */
static void jolt_add_terrain(const Entity& e, float ppm) {
    if (!terr_ok(e)) return;
    int N = e.terrN;
    std::vector<float> samples((size_t)N * N);
    for (int r = 0; r < N; ++r)
        for (int i = 0; i < N; ++i) samples[(size_t)r * N + i] = terr_at(e, i, N - 1 - r);
    float depth = (float)terr_depth(e);
    Vec3 offset(e.x / ppm, -(float)(e.y + e.h) / ppm, -((float)e.z + depth) / ppm);
    Vec3 scale((float)e.w / (N - 1) / ppm, (float)e.h / ppm, depth / (N - 1) / ppm);
    HeightFieldShapeSettings hs(samples.data(), offset, scale, (uint32)N);
    hs.SetEmbedded();
    ShapeSettings::ShapeResult r = hs.Create();
    if (!r.IsValid()) return;
    BodyCreationSettings bs(r.Get(), RVec3::sZero(), Quat::sIdentity(), EMotionType::Static, jolt_layer(0));
    bs.mFriction = 0.8f;
    BodyID id = g_jolt.system->GetBodyInterface().CreateAndAddBody(bs, EActivation::DontActivate);
    if (!id.IsInvalid()) g_terrBodies.push_back({ id.GetIndexAndSequenceNumber(), (int)(&e - g.entities.data()), terr_solid_key(e) });
}

/* The ground stays what you see when a script sculpts a terrain, loads a
   height map, moves, resizes, makes or deletes one while playing. */
static void jolt_sync_terrains(float ppm) {
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    for (size_t k = 0; k < g_terrBodies.size();) {
        const JoltTerrain t = g_terrBodies[k];
        if (active_slot(t.slot) && terr_ok(g.entities[t.slot]) && terr_solid_key(g.entities[t.slot]) == t.made) { ++k; continue; }
        BodyID id(t.body);
        AABox was = bi.GetTransformedShape(id).GetWorldSpaceBounds();
        bi.RemoveBody(id);
        bi.DestroyBody(id);
        g_terrBodies.erase(g_terrBodies.begin() + k);
        was.ExpandBy(Vec3::sReplicate(0.5f));
        bi.ActivateBodiesInAABox(was, BroadPhaseLayerFilter(), ObjectLayerFilter());   /* whatever slept on it */
    }
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || !terr_ok(e)) continue;
        bool have = false;
        for (const JoltTerrain& t : g_terrBodies) have = have || t.slot == s;
        if (!have) jolt_add_terrain(e, ppm);
    }
}

/* render3d.inl: the water surface under scene x, z and how the water moves. */
extern "C" int eyescire_water_probe(double x, double z, double* y, float* vel);

#include "softbody.inl"
#include "cloth.inl"

static void jolt_snap(Entity& e);
static void jolt_create_body(int slot) {
    if (!g_jolt.system || !active_slot(slot)) return;
    Entity& e = g.entities[slot];
    if (soft_wants(e) && soft_create(slot)) return;
    float ppm = g.pixelsPerMeter;
    if (ppm < 1.f) ppm = 50.f;

    int w = e.w < 4 ? 4 : e.w;
    int h = e.h < 4 ? 4 : e.h;
    int d = solid_depth(e);
    if (d < 4) d = w;
    float cx = e.x + w * 0.5f;
    float cy = e.y + h * 0.5f;
    float cz = e.z + d * 0.5f;

    if (e.kind == "tree" && e.treeSpecies >= 3) return;   /* bushes and ferns: walk-through */
    if (e.kind == "cloth") return;     /* cloth.inl */
    if (e.kind == "terrain") return;   /* its height field is made in jolt_begin */
    ShapeRefC shape = jolt_make_shape(e, ppm);
    if (shape == nullptr) return;

    /* breakable glass without a rigidbody of its own stands still */
    int type = e.hasBody ? e.bodyType : 0;
    EMotionType motion = jolt_motion(type);
    ObjectLayer layer = jolt_layer(type);
    Quat rot = scene_orient_to_jolt(e.rotX, e.rotY, e.rotDeg);

    BodyCreationSettings settings(shape, scene_to_jolt(cx, cy, cz, ppm), rot, motion, layer);
    settings.mFriction = e.friction;
    settings.mRestitution = e.restitution;
    settings.mGravityFactor = e.gravityScale;
    settings.mUserData = (uint64)(slot + 1);
    if (e.density > 0.f && motion == EMotionType::Dynamic) {
        settings.mOverrideMassProperties = EOverrideMassProperties::CalculateInertia;
        settings.mMassPropertiesOverride.mMass = e.density * shape->GetVolume();
        if (settings.mMassPropertiesOverride.mMass < 0.01f)
            settings.mMassPropertiesOverride.mMass = 0.01f;
    }
    if (e.fixedRotation) {
        settings.mAllowedDOFs = EAllowedDOFs::TranslationX | EAllowedDOFs::TranslationY | EAllowedDOFs::TranslationZ;
    }
    if (motion == EMotionType::Dynamic && e.ccd) {
        settings.mMotionQuality = EMotionQuality::LinearCast;
    }

    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    BodyID id = bi.CreateAndAddBody(settings, motion == EMotionType::Static ? EActivation::DontActivate : EActivation::Activate);
    if (id.IsInvalid()) {
        e.joltBody = kJoltInvalid;
        return;
    }
    e.joltBody = id.GetIndexAndSequenceNumber();
    jolt_snap(e);
    e.physFX = e.physFY = e.physFZ = e.physJX = e.physJY = e.physJZ = 0.f;
    e.physLive = true;
    e.physKin = false;
}

/* The body was put somewhere, not moved there: draw it there at once. */
static void jolt_snap_rotation(Entity& e) {
    if (!g_jolt.system || !jolt_has(e)) return;
    Quat q = g_jolt.system->GetBodyInterfaceNoLock().GetRotation(jolt_id(e));
    e.physPQ[0] = q.GetX(); e.physPQ[1] = q.GetY(); e.physPQ[2] = q.GetZ(); e.physPQ[3] = q.GetW();
}
static void jolt_snap(Entity& e) {
    if (!g_jolt.system || !jolt_has(e)) return;
    RVec3 p = g_jolt.system->GetBodyInterfaceNoLock().GetPosition(jolt_id(e));
    e.physPX = (float)p.GetX(); e.physPY = (float)p.GetY(); e.physPZ = (float)p.GetZ();
    jolt_snap_rotation(e);
}

static void jolt_destroy_body(Entity& e) {
    if (!g_jolt.system || !jolt_has(e)) return;
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    BodyID id = jolt_id(e);
    if (SoftLive* soft = soft_of(e)) soft_shell_drop(*soft);
    bi.RemoveBody(id);
    bi.DestroyBody(id);
    e.joltBody = kJoltInvalid;
    g_soft.erase(soft_slot(e));
}

static void jolt_rebuild_body(int slot) {
    if (!g_jolt.system || !active_slot(slot)) return;
    Entity& e = g.entities[slot];
    jolt_destroy_body(e);
    if (e.active && (e.hasBody || glass_wants_body(e))) jolt_create_body(slot);
}

static void jolt_begin() {
    jolt_ensure_types();
    if (g_jolt.system) return;

    g_jolt.temp = new TempAllocatorImpl(8 * 1024 * 1024);
    /* Extra worker threads (main thread also runs jobs). Cap so small scenes
       do not pay more in scheduling than they gain. */
    int workers = (int)job::cores();
    if (workers > 1) workers -= 1;
    if (workers < 1) workers = 1;
    if (workers > 6) workers = 6;
#ifdef __EMSCRIPTEN__
    g_jolt.jobs = new JobSystemSingleThreaded(cMaxPhysicsJobs);
#else
    g_jolt.jobs = new JobSystemThreadPool(cMaxPhysicsJobs, cMaxPhysicsBarriers, workers);
#endif
    g_jolt.system = new PhysicsSystem();
    const uint cMaxBodies = 4096;
    const uint cMaxBodyPairs = 4096;
    const uint cMaxContacts = 4096;
    g_jolt.system->Init(cMaxBodies, 0, cMaxBodyPairs, cMaxContacts,
                        g_jolt.bpLayers, g_jolt.objVsBp, g_jolt.objPair);

    g_jolt.system->SetSoftBodyContactListener(&g_clothContacts);

    float ppm = g.pixelsPerMeter;
    if (ppm < 1.f) ppm = 50.f;
    /* Scene +Y gravity pulls down the screen → negative Jolt Y. */
    g_jolt.system->SetGravity(Vec3(g.gravityX / ppm, -g.gravityY / ppm, 0.f));

    for (int s = 0; s < (int)g.entities.size(); ++s) {
        g.entities[s].joltBody = kJoltInvalid;
        g.entities[s].body = nullptr;
        if (g.entities[s].active && (g.entities[s].hasBody || glass_wants_body(g.entities[s])))
            jolt_create_body(s);
    }
    /* Terrains: always solid ground. */
    for (const Entity& e : g.entities)
        if (e.active && e.kind == "terrain") jolt_add_terrain(e, ppm);
    /* Forest trunks: one static body holding them all. */
    {
        std::vector<float> tr;
        eyescire_forest_trunks(tr);
        if (!tr.empty()) {
            StaticCompoundShapeSettings comp;
            comp.SetEmbedded();
            for (size_t i = 0; i + 4 < tr.size(); i += 5) {
                float rad = std::max(tr[i + 3] / ppm, 0.03f), hh = std::max(tr[i + 4] / ppm, 0.05f);
                RVec3 c = scene_to_jolt(tr[i], tr[i + 1], tr[i + 2], ppm);
                comp.AddShape(Vec3((float)c.GetX(), (float)c.GetY(), (float)c.GetZ()), Quat::sIdentity(),
                              new CylinderShape(hh, rad));
            }
            ShapeSettings::ShapeResult r = comp.Create();
            if (r.IsValid()) {
                BodyCreationSettings bs(r.Get(), RVec3::sZero(), Quat::sIdentity(), EMotionType::Static, jolt_layer(0));
                BodyID id = g_jolt.system->GetBodyInterface().CreateAndAddBody(bs, EActivation::DontActivate);
                g_forestBody = id.IsInvalid() ? kJoltInvalid : id.GetIndexAndSequenceNumber();
            }
        }
    }
    jolt_add_plants(ppm);
    glass_jolt_begin();
    g_jolt.system->OptimizeBroadPhase();
    g_jolt.inited = true;
    g_joltHold = 2;
}

static void jolt_end() {
    if (!g_jolt.system) return;
    glass_jolt_end();
    cloth_end();
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    if (g_forestBody != kJoltInvalid) {
        BodyID fid(g_forestBody);
        bi.RemoveBody(fid);
        bi.DestroyBody(fid);
        g_forestBody = kJoltInvalid;
    }
    for (uint32_t b : g_plantBodies) {
        bi.RemoveBody(BodyID(b));
        bi.DestroyBody(BodyID(b));
    }
    g_plantBodies.clear();
    for (const JoltTerrain& t : g_terrBodies) {
        BodyID tid(t.body);
        bi.RemoveBody(tid);
        bi.DestroyBody(tid);
    }
    g_terrBodies.clear();
    for (Entity& e : g.entities) {
        if (jolt_has(e)) {
            BodyID id = jolt_id(e);
            bi.RemoveBody(id);
            bi.DestroyBody(id);
            e.joltBody = kJoltInvalid;
        }
    }
    g_soft.clear();
    delete g_jolt.system;
    g_jolt.system = nullptr;
    delete g_jolt.jobs;
    g_jolt.jobs = nullptr;
    delete g_jolt.temp;
    g_jolt.temp = nullptr;
    g_jolt.inited = false;
    g_joltHold = 0;
}

/* Floating: before each slice, every dynamic body over water gets Jolt's
   buoyancy and drag against the moving surface there. The surface is a
   plane through the water height under the body's centre, tilted by the
   heights to either side, so things bob, roll and pitch with the waves; the
   water's motion (flow, wind drift, the waves' to-and-fro) carries them. */
static void jolt_buoyancy(float dt) {
    bool any = false;
    for (const Entity& w : g.entities)
        if (w.active && w.kind == "water") { any = true; break; }
    if (!any) return;
    float ppm = g.pixelsPerMeter;
    if (ppm < 1.f) ppm = 50.f;
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    Vec3 grav = g_jolt.system->GetGravity();
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        Entity& e = g.entities[s];
        if (!e.active || !e.hasBody || e.bodyType != 1 || e.buoyancy <= 0 || !jolt_has(e) || soft_of(e)) continue;
        if (e.kind == "water" || e.kind == "terrain") continue;
        BodyID id = jolt_id(e);
        RVec3 p = bi.GetCenterOfMassPosition(id);
        float cx, cy, cz;
        jolt_to_scene(p, ppm, cx, cy, cz);
        int d = solid_depth(e);
        if (d < 4) d = e.w;
        float r = 0.5f * (float)std::max({ e.w, e.h, d, 4 });
        double wy;
        float vel[3];
        if (!eyescire_water_probe(cx, cz, &wy, vel)) continue;
        if (cy + r * 1.8f < wy) continue;          /* well above the surface */
        /* tilt of the surface across the body */
        float sx = std::max(r, 16.f);
        double a0, a1, b0, b1;
        if (!eyescire_water_probe(cx + sx, cz, &a1, nullptr)) a1 = wy;
        if (!eyescire_water_probe(cx - sx, cz, &a0, nullptr)) a0 = wy;
        if (!eyescire_water_probe(cx, cz + sx, &b1, nullptr)) b1 = wy;
        if (!eyescire_water_probe(cx, cz - sx, &b0, nullptr)) b0 = wy;
        /* Jolt: up = -scene y, z = -scene z; the height rises as scene y falls */
        float dHdX = -(float)(a1 - a0) / (2.f * sx);
        float dHdZ = (float)(b1 - b0) / (2.f * sx);
        Vec3 n = Vec3(-dHdX, 1.f, -dHdZ).Normalized();
        float dens = e.density > 0.f ? e.density : 1.f;
        float buoy = 2.f * (e.buoyancy / 100.f) / std::max(dens, 0.05f);
        float lin = 0.1f + 0.9f * e.waterDrag / 100.f;
        float ang = 0.005f + 0.06f * e.waterDrag / 100.f;
        Vec3 fluid(vel[0] / ppm, -vel[1] / ppm, -vel[2] / ppm);
        bi.ApplyBuoyancyImpulse(id, scene_to_jolt(cx, (float)wy, cz, ppm), n, buoy, lin, ang, fluid, grav, dt);
        /* Water is thick: drag that grows with speed, on the part under, so
           heavy things sink at a walking pace and settle instead of
           dropping as through air, and spins die down. */
        float sub = std::clamp(((cy + r) - (float)wy) / (2.f * r), 0.f, 1.f);
        if (sub > 0.f) {
            Vec3 v = bi.GetLinearVelocity(id);
            Vec3 rel = v - fluid;
            float c = (2.f + 30.f * e.waterDrag / 100.f) * sub;
            float k = std::min(c * rel.Length() * dt, 0.9f);
            bi.SetLinearVelocity(id, v - rel * k);
            float ks = std::min((0.5f + 3.f * e.waterDrag / 100.f) * sub * dt, 0.5f);
            bi.SetAngularVelocity(id, bi.GetAngularVelocity(id) * (1.f - ks));
        }
    }
}

extern "C" int eyescire_water_splash(double x, double z, float strength, float sizePx, int kind);

/* Splashes and wakes, after the step: a body whose bottom has just gone
   under the surface while falling splashes, harder the faster and bigger
   it is; one at the surface that moves through the water or bobs leaves a
   ring every quarter second, so a moving one trails a wake. */
static void jolt_water_events(float dt) {
    bool any = false;
    for (const Entity& w : g.entities)
        if (w.active && w.kind == "water") { any = true; break; }
    if (!any) return;
    float ppm = g.pixelsPerMeter;
    if (ppm < 1.f) ppm = 50.f;
    BodyInterface& bi = g_jolt.system->GetBodyInterfaceNoLock();
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        Entity& e = g.entities[s];
        if (!e.active || !e.hasBody || e.bodyType != 1 || !jolt_has(e)) continue;
        if (e.kind == "water" || e.kind == "terrain") continue;
        BodyID id = jolt_id(e);
        if (!bi.IsActive(id)) continue;
        RVec3 p = bi.GetCenterOfMassPosition(id);
        float cx, cy, cz;
        jolt_to_scene(p, ppm, cx, cy, cz);
        double wy;
        float vel[3];
        if (!eyescire_water_probe(cx, cz, &wy, vel)) { e.wPrev = -1e9f; continue; }
        int d = solid_depth(e);
        if (d < 4) d = e.w;
        float r = 0.5f * (float)std::max({ e.w, e.h, d, 4 });
        float hh = 0.5f * (float)std::max(e.h, 4);
        float under = cy - (float)wy;
        Vec3 v = bi.GetLinearVelocity(id);
        float vx = v.GetX() * ppm, vy = -v.GetY() * ppm, vz = -v.GetZ() * ppm;   /* scene px/s */
        if (e.wPrev > -1e8f && e.wPrev <= -hh && under > -hh && vy > 60.f) {
            float str = std::clamp(vy / 500.f, 0.1f, 2.f) * std::clamp(r / 40.f, 0.5f, 2.5f);
            eyescire_water_splash(cx, cz, std::min(str, 2.f), 2.f * r, 0);
        }
        e.wPrev = under;
        if (under > -hh && under < hh + r) {
            float sp = std::sqrt((vx - vel[0]) * (vx - vel[0]) + (vz - vel[2]) * (vz - vel[2]));
            float str = std::clamp(sp / 250.f + std::fabs(vy) / 300.f, 0.f, 1.2f);
            e.wWake += dt;
            if (e.wWake > 0.25f && str > 0.06f) {
                e.wWake = 0.f;
                eyescire_water_splash(cx, cz, str * 0.6f, 2.f * r, 1);
            }
        }
    }
}

/* Where the entity itself is, as a body pose. */
static void jolt_entity_pose(const Entity& e, float ppm, RVec3& p, Quat& q) {
    int w = e.w < 4 ? 4 : e.w;
    int h = e.h < 4 ? 4 : e.h;
    int d = solid_depth(e);
    if (d < 4) d = w;
    p = scene_to_jolt(e.x + w * 0.5f, e.y + h * 0.5f, e.z + d * 0.5f, ppm);
    q = scene_orient_to_jolt(e.rotX, e.rotY, e.rotDeg);
    /* on keyframes: the place with its fractions, or what stands on a slow
       platform would hop from pixel to pixel */
    float m[16];
    if (pose3d_exact_hook(e, m)) {
        const float toBody = 32.f / ppm;       /* the 3D view has 32 px to a unit */
        p = RVec3(m[12] * toBody, m[13] * toBody, m[14] * toBody);
        const Vec3 jx = Vec3(m[0], m[1], m[2]).Normalized();
        const Vec3 jz = jx.Cross(Vec3(m[4], m[5], m[6])).Normalized();
        Mat44 mat = Mat44::sIdentity();
        mat.SetAxisX(jx);
        mat.SetAxisY(jz.Cross(jx));
        mat.SetAxisZ(jz);
        q = mat.GetQuaternion().Normalized();
    }
}

/* Runs the 3D world up to the clock (see phys_clock). */
static void jolt_step(float dt) {
    if (!g_jolt.system) return;
    const float h = (float)kPhysStep;
    /* The first frames after loading are long; do not play that time back. */
    if (g_joltHold > 0) {
        g_joltHold--;
        dt = std::min(dt, h);
    }
    const int steps = phys_clock(dt);
    cloth_sync();
    const float scenePpm = g.pixelsPerMeter < 1.f ? 50.f : g.pixelsPerMeter;
    BodyInterface& sbi = g_jolt.system->GetBodyInterface();
    jolt_sync_terrains(scenePpm);

    /* A force acts for the length of the frame it was applied in: keep it as
       a push and spread that over the next steps. */
    for (Entity& e : g.entities) {
        if (e.joltBody == kJoltInvalid) continue;
        e.physJX += e.physFX * dt;
        e.physJY += e.physFY * dt;
        e.physJZ += e.physFZ * dt;
        e.physFX = e.physFY = e.physFZ = 0.f;
    }
    for (int i = 0; i < steps; ++i) {
        for (Entity& e : g.entities) {
            if (e.joltBody == kJoltInvalid || !e.active || !e.hasBody || e.bodyType == 0) continue;
            if (soft_of(e)) continue;   /* soft_before */
            BodyID id = jolt_id(e);
            if (e.physJX != 0.f || e.physJY != 0.f || e.physJZ != 0.f)
                sbi.AddForce(id, Vec3(e.physJX, e.physJY, e.physJZ) / (h * steps));
            if (e.physKin) {
                /* reach the new place on the last step, pushing what is in the way */
                RVec3 p;
                Quat q;
                jolt_entity_pose(e, scenePpm, p, q);
                sbi.MoveKinematic(id, p, q, h * (steps - i));
            }
            if (sbi.IsActive(id)) e.physLive = true;
            if (e.physLive) jolt_snap(e);
        }
        glass_jolt_before();
        jolt_buoyancy(h);
        soft_before(h, steps);
        cloth_before(h, i, steps);
        g_jolt.system->Update(h, 1, g_jolt.temp, g_jolt.jobs);
        soft_after(h);
        cloth_after();
    }
    if (steps > 0) {
        for (Entity& e : g.entities) {
            if (e.joltBody == kJoltInvalid) continue;
            e.physJX = e.physJY = e.physJZ = 0.f;
            if (!e.physKin) continue;
            e.physKin = false;
            if (e.bodyType == 2) {
                sbi.SetLinearAndAngularVelocity(jolt_id(e), Vec3::sZero(), Vec3::sZero());
                jolt_snap(e);
            }
        }
        jolt_water_events(h * steps);
        glass_jolt_after(h * steps);
    }
    cloth_write_back();

    float ppm = g.pixelsPerMeter;
    if (ppm < 1.f) ppm = 50.f;
    /* NoLock is safe here: Update finished on this thread, and scripts run after. */
    BodyInterface& bi = g_jolt.system->GetBodyInterfaceNoLock();

    for (int s = 0; s < (int)g.entities.size(); ++s) {
        Entity& e = g.entities[s];
        if (!e.active || !e.hasBody || !jolt_has(e)) continue;
        if (e.bodyType == 0) continue;

        BodyID id = jolt_id(e);
        if (e.physKin) continue;   /* already where navigation put it */
        if (e.poseOn && e.bodyType == 2) continue;   /* its keyframes say where it is */
        /* Sleeping bodies have not moved since they were last drawn. */
        const bool awake = bi.IsActive(id);
        if (!awake && !e.physLive) continue;

        RVec3 p;
        Quat q;
        SoftLive* soft = soft_at(s);
        if (soft) {
            soft_pose(*soft, p, q);
            if (!awake) { e.physLive = false; soft->prev = soft->cur; }
            else e.physLive = true;
        } else bi.GetPositionAndRotation(id, p, q);
        const RVec3 was(e.physPX, e.physPY, e.physPZ);
        const Quat wasQ(e.physPQ[0], e.physPQ[1], e.physPQ[2], e.physPQ[3]);
        if (soft) {}
        else if (!awake && (g_physAlpha >= 1.f || (was == p && wasQ == q))) {
            e.physLive = false;
            jolt_snap(e);
        } else if (g_physAlpha < 1.f) {
            p = was + (p - was) * g_physAlpha;
            q = wasQ.SLERP(q, g_physAlpha).Normalized();
        }
        float cx, cy, cz;
        jolt_to_scene(p, ppm, cx, cy, cz);
        int w = e.w < 4 ? 4 : e.w;
        int h = e.h < 4 ? 4 : e.h;
        int d = solid_depth(e);
        if (d < 4) d = w;
        int nx = (int)lroundf(cx - w * 0.5f);
        int ny = (int)lroundf(cy - h * 0.5f);
        int nz = (int)lroundf(cz - d * 0.5f);

        /* Direct write — avoid set_x/set_y (physics_apply) on every body. */
        int dx = nx - e.x;
        int dy = ny - e.y;
        int dz = nz - e.z;
        if (dx != 0 || dy != 0 || dz != 0) {
            e.x = nx;
            e.y = ny;
            e.z = nz;
            if (dx != 0 || dy != 0) entity_propagate_delta(s, dx, dy);
            if (dz != 0) entity_propagate_dz(s, dz);
        }

        /* A plain sphere looks the same however it turns, so skip the costly
           quat→euler. One with a picture or a surface has to be seen rolling. */
        const bool plainBall = !soft && e.kind == "sphere" && e.texAlbedo.empty() && e.texNormal.empty() &&
                               e.texEmissive.empty() && e.matSurface == 0;
        if ((soft || !e.fixedRotation) && !plainBall) {
            int rx = 0, ry = 0, rz = 0;
            jolt_orient_to_scene(q, rx, ry, rz);
            e.rotX = rx;
            e.rotY = ry;
            e.rotDeg = rz;
            if (soft) { soft->rot[0] = rx; soft->rot[1] = ry; soft->rot[2] = rz; }
        }

        /* and the rest of the pixel and the degree, for drawing */
        float axes[9];
        const bool turns = (soft || !e.fixedRotation) && !plainBall;
        if (turns) {
            const Vec3 a[3] = { q.RotateAxisX(), q.RotateAxisY(), q.RotateAxisZ() };
            for (int c = 0; c < 3; ++c) for (int k = 0; k < 3; ++k) axes[c * 3 + k] = a[c][k];
        }
        pose3d_fine_hook(e, cx - w * 0.5f - nx, cy - h * 0.5f - ny, cz - d * 0.5f - nz, turns ? axes : nullptr);
    }
}

static void jolt_apply_entity(Entity& e) {
    if (!g_jolt.system || !e.hasBody || !jolt_has(e)) return;
    float ppm = g.pixelsPerMeter;
    if (ppm < 1.f) ppm = 50.f;
    RVec3 p;
    Quat q;
    jolt_entity_pose(e, ppm, p, q);
    if (SoftLive* soft = soft_of(e)) { soft_follow(e, *soft, p, true); return; }
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    BodyID id = jolt_id(e);
    bi.SetPositionAndRotation(id, p, q, EActivation::Activate);
    bi.SetLinearVelocity(id, Vec3::sZero());
    bi.SetAngularVelocity(id, Vec3::sZero());
    jolt_snap(e);
    e.physKin = false;
}

static void jolt_set_gravity(float gx, float gy) {
    if (!g_jolt.system) return;
    float ppm = g.pixelsPerMeter;
    if (ppm < 1.f) ppm = 50.f;
    g_jolt.system->SetGravity(Vec3(gx / ppm, -gy / ppm, 0.f));
}

/* Force/impulse/velocity: scene px/s² and px/s → Jolt (flip Y/Z). */
static void jolt_apply_force(Entity& e, float fx, float fy, float fz) {
    if (!g_jolt.system || !jolt_has(e)) return;
    float ppm = g.pixelsPerMeter;
    if (ppm < 1.f) ppm = 50.f;
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    if (e.bodyType != 1) return;
    e.physFX += fx / ppm;
    e.physFY -= fy / ppm;
    e.physFZ -= fz / ppm;
    bi.ActivateBody(jolt_id(e));
}

static void jolt_apply_impulse(Entity& e, float ix, float iy, float iz) {
    if (!g_jolt.system || !jolt_has(e)) return;
    float ppm = g.pixelsPerMeter;
    if (ppm < 1.f) ppm = 50.f;
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    const Vec3 push(ix / ppm, -iy / ppm, -iz / ppm);
    if (SoftLive* soft = soft_of(e)) { soft_push(e, push / soft->mass); bi.ActivateBody(jolt_id(e)); return; }
    bi.AddImpulse(jolt_id(e), push);
}

static void jolt_set_velocity(Entity& e, float vx, float vy, float vz) {
    if (!g_jolt.system || !jolt_has(e)) return;
    float ppm = g.pixelsPerMeter;
    if (ppm < 1.f) ppm = 50.f;
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    const Vec3 v(vx / ppm, -vy / ppm, -vz / ppm);
    if (soft_of(e)) { soft_velocity(e, v); bi.ActivateBody(jolt_id(e)); return; }
    bi.SetLinearVelocity(jolt_id(e), v);
}

/* The object was turned (it faces where it walks): the body with it. */
static void jolt_turn(Entity& e) {
    if (!g_jolt.system || !jolt_has(e)) return;
    const Quat q = scene_orient_to_jolt(e.rotX, e.rotY, e.rotDeg);
    if (SoftLive* soft = soft_of(e)) {
        const Quat by = (q * soft->turn.Conjugated()).Normalized();
        soft_move(e, *soft, Vec3::sZero(), by, false);
        soft->rot[0] = e.rotX; soft->rot[1] = e.rotY; soft->rot[2] = e.rotDeg;
        return;
    }
    g_jolt.system->GetBodyInterface().SetRotation(jolt_id(e), q, EActivation::Activate);
    jolt_snap_rotation(e);
}

static void jolt_get_velocity(const Entity& e, float& vx, float& vy, float& vz) {
    vx = vy = vz = 0.f;
    if (!g_jolt.system || !jolt_has(e)) return;
    float ppm = g.pixelsPerMeter;
    if (ppm < 1.f) ppm = 50.f;
    Vec3 v = g_jolt.system->GetBodyInterface().GetLinearVelocity(jolt_id(e));
    vx = v.GetX() * ppm;
    vy = -v.GetY() * ppm;
    vz = -v.GetZ() * ppm;
}

static void jolt_set_body_type(Entity& e, int t) {
    if (!g_jolt.system || !jolt_has(e)) return;
    if (e.softOn) { jolt_rebuild_body(soft_slot(e)); return; }
    BodyInterface& bi = g_jolt.system->GetBodyInterface();
    bi.SetMotionType(jolt_id(e), jolt_motion(t), EActivation::Activate);
    bi.SetObjectLayer(jolt_id(e), jolt_layer(t));
}

static void jolt_set_friction(Entity& e, float v) {
    if (!g_jolt.system || !jolt_has(e)) return;
    BodyLockWrite lock(g_jolt.system->GetBodyLockInterface(), jolt_id(e));
    if (lock.Succeeded()) lock.GetBody().SetFriction(v);
}

static void jolt_set_restitution(Entity& e, float v) {
    if (!g_jolt.system || !jolt_has(e)) return;
    BodyLockWrite lock(g_jolt.system->GetBodyLockInterface(), jolt_id(e));
    if (lock.Succeeded()) lock.GetBody().SetRestitution(v);
}

static void jolt_set_gravity_scale(Entity& e, float v) {
    if (!g_jolt.system || !jolt_has(e)) return;
    g_jolt.system->GetBodyInterface().SetGravityFactor(jolt_id(e), v);
}

static void jolt_set_fixed_rotation(Entity& e, int on) {
    /* DOFs are set at creation; rebuild to apply. */
    (void)on;
    if (!g_jolt.system || !jolt_has(e)) return;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        if (&g.entities[s] == &e) { jolt_rebuild_body(s); return; }
    }
}

static void jolt_set_ccd(Entity& e, int on) {
    if (!g_jolt.system || !jolt_has(e) || soft_of(e)) return;
    g_jolt.system->GetBodyInterface().SetMotionQuality(
        jolt_id(e), on ? EMotionQuality::LinearCast : EMotionQuality::Discrete);
}

} // namespace
