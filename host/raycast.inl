/* Raycasts for scripts: an invisible line sent through the physics world
   while playing, and what it met first. Included by engine.cpp after
   glass.inl. Scene pixels everywhere; y goes down, z into the screen.

   Only objects with a physics body can be hit, plus terrains, forest trunks
   and breakable glass. A ray that starts inside an object does not hit it. */

namespace {

struct RayHit {
    int   slot = -1;               /* -1: nothing, or a forest trunk */
    float pos[3] = { 0.f, 0.f, 0.f };
    float normal[3] = { 0.f, 0.f, 0.f };
    float distance = 0.f;
};
static RayHit g_rayHit;

/* Objects the ray goes through: the one whose script asks, what it is
   attached to and what is attached to it (a camera on a player, a gun). */
static bool ray_related(int a, int b) {
    for (int p = b, n = 0; active_slot(p) && n < 64; p = g.entities[p].parentSlot, ++n)
        if (p == a) return true;
    return false;
}
static bool ray_skips(int slot, int alsoSkip) {
    for (int who : { g.selfSlot, alsoSkip })
        if (active_slot(who) && (ray_related(who, slot) || ray_related(slot, who))) return true;
    return false;
}

class RayBodies : public BodyFilter {
public:
    explicit RayBodies(int alsoSkip) : skip(alsoSkip) {}
    bool ShouldCollideLocked(const Body& b) const override {
        uint64 u = b.GetUserData();
        if (u & kShardTag) return false;      /* loose pieces of glass */
        return u == 0 || !ray_skips((int)u - 1, skip);
    }
private:
    int skip;
};

class Ray2D : public b2RayCastCallback {
public:
    explicit Ray2D(int alsoSkip) : skip(alsoSkip) {}
    float ReportFixture(b2Fixture* f, const b2Vec2& p, const b2Vec2& n, float fraction) override {
        int s = (int)f->GetBody()->GetUserData().pointer - 1;
        if (ray_skips(s, skip)) return -1.f;  /* as if it were not there */
        slot = s; point = p; normal = n; at = fraction;
        return fraction;                      /* only nearer ones from here on */
    }
    int skip, slot = -1;
    b2Vec2 point{ 0.f, 0.f }, normal{ 0.f, 0.f };
    float at = 1.f;
};

static int ray_cast(const float from[3], const float toward[3], float distance, int alsoSkip) {
    g_rayHit = RayHit();
    for (int k = 0; k < 3; ++k) g_rayHit.pos[k] = from[k];
    const bool flat = !jolt_active();
    float d[3] = { toward[0], toward[1], flat ? 0.f : toward[2] };
    float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!(len > 0.f) || !std::isfinite(len) || !(distance > 0.f) || !std::isfinite(distance)) return 0;
    if (!std::isfinite(from[0]) || !std::isfinite(from[1]) || !std::isfinite(from[2])) return 0;
    for (float& v : d) v = v / len * distance;
    /* nothing hit: the end of the line, handy for drawing a laser */
    for (int k = 0; k < 3; ++k) g_rayHit.pos[k] = from[k] + d[k];
    g_rayHit.distance = distance;
    const float ppm = g.pixelsPerMeter < 1.f ? 50.f : g.pixelsPerMeter;

    if (flat) {
        if (!g.physWorld) return 0;
        Ray2D ray(alsoSkip);
        b2Vec2 a(from[0] / ppm, from[1] / ppm), b(a.x + d[0] / ppm, a.y + d[1] / ppm);
        if (!((b - a).LengthSquared() > 0.f)) return 0;
        g.physWorld->RayCast(&ray, a, b);
        if (ray.slot < 0) return 0;
        g_rayHit.slot = ray.slot;
        g_rayHit.pos[0] = ray.point.x * ppm;
        g_rayHit.pos[1] = ray.point.y * ppm;
        g_rayHit.normal[0] = ray.normal.x;
        g_rayHit.normal[1] = ray.normal.y;
        g_rayHit.distance = distance * ray.at;
        return 1;
    }

    if (!g_jolt.system) return 0;
    RRayCast ray(scene_to_jolt(from[0], from[1], from[2], ppm), Vec3(d[0] / ppm, -d[1] / ppm, -d[2] / ppm));
    RayCastSettings how;
    how.mBackFaceModeTriangles = EBackFaceMode::CollideWithBackFaces;   /* models with flipped faces */
    how.mTreatConvexAsSolid = false;
    ClosestHitCollisionCollector<CastRayCollector> hit;
    RayBodies bodies(alsoSkip);
    g_jolt.system->GetNarrowPhaseQuery().CastRay(ray, how, hit, {}, JoltNoShells(), bodies);
    if (!hit.HadHit()) return 0;
    RVec3 p = ray.GetPointOnRay(hit.mHit.mFraction);
    Vec3 n = Vec3::sZero();
    {
        BodyLockRead lock(g_jolt.system->GetBodyLockInterface(), hit.mHit.mBodyID);
        if (!lock.Succeeded()) return 0;
        const Body& b = lock.GetBody();
        n = b.GetWorldSpaceSurfaceNormal(hit.mHit.mSubShapeID2, p);
        if (n.Dot(ray.mDirection) > 0.f) n = -n;
        uint64 u = b.GetUserData();
        if (u) g_rayHit.slot = (int)u - 1;
    }
    for (const JoltTerrain& t : g_terrBodies)
        if (BodyID(t.body) == hit.mHit.mBodyID) g_rayHit.slot = t.slot;
    jolt_to_scene(p, ppm, g_rayHit.pos[0], g_rayHit.pos[1], g_rayHit.pos[2]);
    g_rayHit.normal[0] = n.GetX();
    g_rayHit.normal[1] = -n.GetY();
    g_rayHit.normal[2] = -n.GetZ();
    g_rayHit.distance = distance * hit.mHit.mFraction;
    return 1;
}

} // namespace

extern "C" int engine_raycast(float x, float y, float z, float dx, float dy, float dz, float distance) {
    float from[3] = { x, y, z }, toward[3] = { dx, dy, dz };
    return ray_cast(from, toward, distance, -1);
}

/* From the main camera through the middle of the screen. The same view the
   players set up: a "look" camera sees from its middle, any other one from
   where its frame fills the screen. */
extern "C" int engine_raycast_from_camera(float distance) {
    g_rayHit = RayHit();
    int s = engine_find_main_camera();
    if (!jolt_active() || !active_slot(s)) return 0;
    const Entity& e = g.entities[s];
    const float rad = 0.017453292f;
    float from[3] = { e.x + e.w * 0.5f, e.y + e.h * 0.5f, (float)e.z }, d[3];
    if (e.text == "look") {
        float yaw = engine_entity_look_yaw(s) * rad;
        float pitch = std::clamp(engine_entity_look_pitch(s), -89.f, 89.f) * rad;
        d[0] = std::cos(pitch) * std::cos(yaw);
        d[1] = -std::sin(pitch);
        d[2] = std::cos(pitch) * std::sin(yaw);
        from[2] += e.depth * 0.5f;
        for (int k = 0; k < 3; ++k) from[k] += d[k] * 42.f;
    } else {
        int tilt = e.rotDeg > 180 ? e.rotDeg - 360 : e.rotDeg;
        float pitch = std::clamp(tilt, -80, 80) * rad, yaw = e.rotY * rad;
        d[0] = -std::sin(yaw) * std::cos(pitch);
        d[1] = std::sin(pitch);
        d[2] = std::cos(yaw) * std::cos(pitch);
        float back = e.h * 0.5f / std::tan(g.sceneFov * 0.5f * rad);
        for (int k = 0; k < 3; ++k) from[k] -= d[k] * back;
    }
    return ray_cast(from, d, distance, s);
}

extern "C" int engine_ray_hit_object() { return active_slot(g_rayHit.slot) ? g_rayHit.slot : -1; }

/* 1299.9999 is 1300: scripts drop the decimals when they place an object. */
static float ray_tidy(float v) {
    float r = std::round(v);
    return std::fabs(v - r) < 0.01f ? r : v;
}

/* which: 0..2 where (x, y, z), 3..5 the way the surface faces, 6 distance */
extern "C" float engine_ray_hit_value(int which) {
    if (which >= 0 && which < 3) return ray_tidy(g_rayHit.pos[which]);
    if (which >= 3 && which < 6) return g_rayHit.normal[which - 3];
    return which == 6 ? ray_tidy(g_rayHit.distance) : 0.f;
}
