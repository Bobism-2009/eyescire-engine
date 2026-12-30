/* Keyframes in 3D scenes. Included by render3d.inl inside namespace r3d.

   An object's motion (Entity::animMotion) is a list of keys, each an offset
   from where the object stands. In a 3D scene the pose of a frame is worked
   out with fractions of a pixel for drawing, moves what hangs from the object
   along with it, and pushes its physics body, so a platform carries what is
   on it. engine_anim_pose_begin/end call this around a frame. */

struct Pose3d { Mat at; float rx = 0, ry = 0, rz = 0; };
static std::unordered_map<int, Pose3d> g_poseNow;       /* entity id -> exact place this frame */

/* While playing: the part of a pixel that x, y and z of an object leave out.
   Physics and engine_entity_set_exact write it, drawing adds it back, so slow
   things glide instead of hopping from pixel to pixel. It only counts while
   the object is still where it was written. */
struct Fine3d {
    int x, y, z;
    float fx, fy, fz;
    bool turned = false;                 /* the body's own turn, for these angles */
    int rx = 0, ry = 0, rz = 0;
    float axes[9];
};
static std::unordered_map<int, Fine3d> g_fineNow;       /* by entity id */

static Mat m_euler(float rx, float ry, float rz);

static const Fine3d* fine_at(const Entity& e) {
    auto it = g_fineNow.find(e.id);
    if (it == g_fineNow.end()) return nullptr;
    const Fine3d& f = it->second;
    return f.x == e.x && f.y == e.y && f.z == e.z ? &f : nullptr;
}

/* What is attached to an object moves by whole pixels along with it, so it
   leaves out the same part. The result is good until the next call. */
static const Mat* fine_exact(const Entity& e) {
    const Fine3d* own = fine_at(e);
    const Fine3d* f = own;
    const Entity* up = &e;
    for (int n = 0; !f && n < 64; ++n) {
        if (up->hasBody && up->bodyType != 0) return nullptr;
        if (!active_slot(up->parentSlot)) return nullptr;
        up = &g.entities[(size_t)up->parentSlot];
        f = fine_at(*up);
    }
    if (!f) return nullptr;
    static Mat at;
    if (e.lookFine) at = m_euler(e.lookPitch, e.lookYaw, (float)e.rotDeg);
    else ::orient_matrix(at.m, e.rotX, e.rotY, e.rotDeg);
    if (own && f->turned && f->rx == e.rotX && f->ry == e.rotY && f->rz == e.rotDeg)
        for (int c = 0; c < 3; ++c) for (int r = 0; r < 3; ++r) at.m[c * 4 + r] = f->axes[c * 3 + r];
    at.m[12] = (e.x + f->fx + e.w * 0.5f) * kUnit;
    at.m[13] = -(e.y + f->fy + e.h * 0.5f) * kUnit;
    at.m[14] = -(e.z + f->fz + depth_of(e) * 0.5f) * kUnit;
    return &at;
}

static const Mat* pose_exact(const Entity& e) {
    if (!e.poseOn) return g_fineNow.empty() ? nullptr : fine_exact(e);
    auto it = g_poseNow.find(e.id);
    return it != g_poseNow.end() ? &it->second.at : nullptr;
}

static Mat m_euler(float rx, float ry, float rz) {
    const float k = 0.00872664626f;      /* half, in radians */
    const Quat x{ std::sin(rx * k), 0, 0, std::cos(rx * k) }, y{ 0, std::sin(ry * k), 0, std::cos(ry * k) },
               z{ 0, 0, std::sin(-rz * k), std::cos(-rz * k) };
    return m_trs({ v3(0, 0, 0), q_mul(y, q_mul(x, z)), v3(1, 1, 1) });
}

static void pose_keep(Entity& e) {
    e.poseX = e.x; e.poseY = e.y; e.poseZ = e.z;
    e.poseW = e.w; e.poseH = e.h; e.poseD = e.depth;
    e.poseRot = e.rotDeg; e.poseRX = e.rotX; e.poseRY = e.rotY; e.poseA = e.a;
    e.poseOn = 2;
}

/* only >= 0: that object at ms, whatever its clock says (editing). */
static void pose3d_begin(int only, int ms) {
    g_poseNow.clear();
    const size_t n = g.entities.size();
    bool any = only >= 0;
    for (size_t i = 0; i < n && !any; ++i) any = g.entities[i].active && !g.entities[i].animMotion.empty();
    if (!any) return;
    std::vector<char> done(n, 0), moved(n, 0);
    std::vector<Mat> by(n);              /* from where it stands to where it is now */
    std::function<void(int, int)> go = [&](int s, int deep) {
        if (done[(size_t)s]) return;
        done[(size_t)s] = 1;
        Entity& e = g.entities[(size_t)s];
        if (!e.active || e.poseOn || engine_entity_is_ui(s)) return;
        const int up = e.parentSlot;
        const bool parent = up >= 0 && active_slot(up) && deep < 64;
        if (parent) go(up, deep + 1);
        const bool own = only >= 0 ? s == only : !e.animMotion.empty();
        /* a bone or gravity says where these are */
        if (!e.animBone.empty() || (g_animPlaying && e.hasBody && e.bodyType == 1 && !own)) return;
        const bool carried = parent && moved[(size_t)up];
        if (!own && !carried) return;
        const Mat was = anim_frame(e);
        Pose3d p;
        p.at = was;
        p.rx = (float)e.rotX; p.ry = (float)e.rotY; p.rz = (float)e.rotDeg;
        pose_keep(e);
        if (own) {
            const MotionPose k = motion_pose(e, only >= 0 ? ms / 1000.0 : e.animTime);
            const int d0 = depth_of(e);
            e.w = std::max(1, e.w + (int)std::lround(k.dw));
            e.h = std::max(1, e.h + (int)std::lround(k.dh));
            if (std::lround(k.dd) != 0) e.depth = std::max(1, d0 + (int)std::lround(k.dd));
            e.a = std::clamp(e.a + (int)std::lround(k.da), 0, 255);
            p.rx += (float)k.rx; p.ry += (float)k.ry; p.rz += (float)k.rz;
            p.at = m_euler(p.rx, p.ry, p.rz);
            p.at.m[12] = (e.poseX + (float)k.dx + e.w * 0.5f) * kUnit;
            p.at.m[13] = -(e.poseY + (float)k.dy + e.h * 0.5f) * kUnit;
            p.at.m[14] = -(e.poseZ + (float)k.dz + depth_of(e) * 0.5f) * kUnit;
        }
        if (carried) p.at = m_mul(by[(size_t)up], p.at);
        /* children go with the turn and the move, not with the size */
        by[(size_t)s] = m_mul(p.at, m_inv(was));
        moved[(size_t)s] = 1;
        e.x = (int)std::lround(p.at.m[12] / kUnit - e.w * 0.5f);
        e.y = (int)std::lround(-p.at.m[13] / kUnit - e.h * 0.5f);
        e.z = (int)std::lround(-p.at.m[14] / kUnit - depth_of(e) * 0.5f);
        if (carried) {
            ::orient_extract(p.at.m, &e.rotX, &e.rotY, &e.rotDeg);
            p.rx = (float)e.rotX; p.ry = (float)e.rotY; p.rz = (float)e.rotDeg;
        } else {
            e.rotX = wrap360((int)std::lround(p.rx));
            e.rotY = wrap360((int)std::lround(p.ry));
            e.rotDeg = wrap360((int)std::lround(p.rz));
        }
        e.poseSX = e.x; e.poseSY = e.y; e.poseSZ = e.z;
        if (g_animPlaying && e.hasBody && e.bodyType == 2) e.physKin = true;
        g_poseNow[e.id] = p;
    };
    for (size_t s = 0; s < n; ++s) go((int)s, 0);
}
