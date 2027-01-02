/* Particle effects (fx.inl) for the renderer: each layer's numbers in metres
   and seconds, its curves as a picture, and the ground under it. Included by
   render3d.inl, inside r3d. */

static const int kFxDataW = 128, kFxDataRows = 12, kFxGridN = 32;

static float fx_lin(float c) {
    c = std::clamp(c / 255.f, 0.f, 1.f);
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

/* rows 0 and 1: the curves */
static void fx_bake(const FxLayer& l, std::vector<float>& d) {
    d.assign((size_t)kFxDataW * kFxDataRows * 4, 0.f);
    for (int i = 0; i < kFxDataW; ++i) {
        float x = i / (float)(kFxDataW - 1), v[3];
        float* a = &d[(size_t)i * 4];
        float* b = &d[(size_t)(kFxDataW + i) * 4];
        fx_line_at(FX_COLOR, l.line[FX_COLOR], x, v);
        for (int k = 0; k < 3; ++k) a[k] = fx_lin(v[k]);
        fx_line_at(FX_FADE, l.line[FX_FADE], x, v);
        a[3] = std::clamp(v[0] / 100.f, 0.f, 1.f);
        fx_line_at(FX_GROW, l.line[FX_GROW], x, v);
        b[0] = v[0] / 100.f;
        fx_line_at(FX_PACE, l.line[FX_PACE], x, v);
        b[1] = v[0] / 100.f;
        fx_line_at(FX_SHINE, l.line[FX_SHINE], x, v);
        b[2] = v[0] / 100.f;
    }
    for (size_t i = (size_t)kFxDataW * 4 * 4; i < d.size(); i += 4) d[i] = -1e6f;
}

static float ray_entity(const Entity& e, V3 o, V3 dir);

static bool fx_solid(const Entity& e) {
    return e.kind == "cube" || e.kind == "sphere" || e.kind == "cylinder" || e.kind == "capsule" || e.kind == "model" || e.kind == "terrain";
}

/* Heights of what is below, on a grid round the effect: looked up a part at
   a time, so an effect that moves or a scene that changes costs little. */
static void fx_ground(FxRun& r, V3 c, float half) {
    const int N = kFxGridN * kFxGridN;
    const float cell = 2.f * half / (kFxGridN - 1);
    const bool fresh = r.ground.empty() || std::fabs(cell - r.gcell) > 1e-4f
                     || std::fabs(c.x - (r.gx + half)) > cell * 4.f || std::fabs(c.z - (r.gz + half)) > cell * 4.f;
    int todo = 0;
    if (fresh) {
        r.ground.assign((size_t)N, -1e6f);
        r.gcell = cell;
        r.gx = c.x - half;
        r.gz = c.z - half;
        r.gnext = 0;
        todo = N;
    } else if (g_fxNow - r.gat > 0.03) todo = 48;
    if (!todo) return;
    r.gat = g_fxNow;
    std::vector<int> near_;
    const float reach = half * 1.45f;
    for (int s = 0; s < (int)g.entities.size(); ++s) {
        const Entity& e = g.entities[s];
        if (!e.active || s == r.slot || !fx_solid(e) || !entity_shown(s)) continue;
        float w = e.w * kUnit, d = depth_of(e) * kUnit, h = e.h * kUnit;
        float x = (e.x + e.w * 0.5f) * kUnit - c.x, z = -(e.z + depth_of(e) * 0.5f) * kUnit - c.z;
        float big = 0.5f * std::sqrt(w * w + d * d + h * h);
        if (x * x + z * z < (reach + big) * (reach + big)) near_.push_back(s);
    }
    const float top = c.y + 1.2f;   /* from just above it: a roof overhead is not ground */
    bool changed = fresh;
    for (int k = 0; k < todo; ++k) {
        int i = r.gnext;
        r.gnext = (r.gnext + 1) % N;
        V3 o = v3(r.gx + (i % kFxGridN) * r.gcell, top, r.gz + (i / kFxGridN) * r.gcell);
        float best = 1e30f;
        for (int s : near_) {
            float t = ray_entity(g.entities[s], o, v3(0, -1, 0));
            if (t > 0.f && t < best) best = t;
        }
        float y = best < 200.f ? top - best : -1e6f;
        if (std::fabs(y - r.ground[(size_t)i]) > 0.005f) { r.ground[(size_t)i] = y; changed = true; }
    }
    if (changed) ++r.gmade;
}

static bool fx_soft(const FxLayer& l) {
    return l.face == 0 && !l.stretch && l.shape != FXS_LIGHT && l.size >= 16;
}

/* how many times its own size away a particle is still drawn */
constexpr float kFxFar = 150.f;

static bool fx_gpu() { return p_fb_particles && g_useFilament; }

static void fil_fx() {
    if (!p_fb_particles) return;
    /* A game's first frame draws one particle that is not born yet, so the
       shader is made with the rest ("Preparing shaders") and not at the
       first explosion. */
    static bool warmed = false;
    if (!warmed && engine_ui_playing()) {
        warmed = true;
        static float p[88], d[128 * 12 * 4];
        p[0] = p[2] = 1.f;
        p[5] = -1.f;
        p[8] = p[9] = 1.f;
        V3 at = C.eye + C.fwd * 2.f;
        p[84] = at.x; p[85] = at.y; p[86] = at.z; p[87] = 0.1f;
        p_fb_particles(0, 1, p, 88, d, 1, nullptr, nullptr, 0, 0);
    }
    float wx = 0.f, wz = 0.f;
    env_snow_wind(wx, wz);
    struct Lamp { float d; V3 p; float c[3]; float cd, range; };
    std::vector<Lamp> lamps;
    static float P[88];
    for (auto& up : g_fxRuns) {
        FxRun& r = *up;
        const std::vector<FxLayer>& ls = fx_layers(r);
        V3 c;
        float m[16];
        if (r.entity) {
            if (!active_slot(r.slot) || !entity_shown(r.slot)) continue;
            const Entity& e = g.entities[r.slot];
            c = trail_center(e);
            ::orient_matrix(m, e.rotX, e.rotY, e.rotDeg);
        } else {
            c = v3(r.x * kUnit, -r.y * kUnit, -r.z * kUnit);
            ::orient_matrix(m, 0, 0, 0);
        }
        const int lineRev = r.entity ? fx_of(r.slot).rev : r.rev;
        const float S = kUnit * r.scale;
        /* where it has been, for particles that stay behind */
        float most = 0.f;
        for (const FxLayer& l : ls) if (l.on && !l.follow && l.shape != FXS_LIGHT) most = std::max(most, l.life / 1000.f);
        if (r.entity) {
            auto& b = r.been;
            if (!b.empty()) {
                V3 q = v3(b.back().p[0], b.back().p[1], b.back().p[2]);
                V3 gap = c - q;
                if (dot(gap, gap) > 400.f) b.clear();   /* a jump, not motion */
            }
            if (b.empty() || b.back().t < g_fxNow) b.push_back({ g_fxNow, { c.x, c.y, c.z } });
            else b.back() = { g_fxNow, { c.x, c.y, c.z } };
            /* standing still, only the last moment is worth keeping */
            size_t n = b.size();
            if (n >= 3) {
                auto same = [&](size_t i, size_t j) {
                    return std::fabs(b[i].p[0] - b[j].p[0]) + std::fabs(b[i].p[1] - b[j].p[1]) + std::fabs(b[i].p[2] - b[j].p[2]) < 1e-5f;
                };
                if (same(n - 1, n - 2) && same(n - 2, n - 3)) b.erase(b.begin() + (long)(n - 2));
            }
            size_t drop = 0;
            while (drop + 1 < b.size() && b[drop + 1].t < g_fxNow - most) ++drop;
            if (drop > 64 || (drop && b.size() < 8)) b.erase(b.begin(), b.begin() + (long)drop);
        }
        float away = 0.f;
        if (r.entity) for (const auto& a : r.been) if (a.t >= g_fxNow - most - 0.1)
            away = std::max(away, std::sqrt((a.p[0] - c.x) * (a.p[0] - c.x) + (a.p[1] - c.y) * (a.p[1] - c.y) + (a.p[2] - c.z) * (a.p[2] - c.z)));
        const bool moved = away > 1e-4f;

        for (int li = 0; li < (int)ls.size() && li < kFxLayers; ++li) {
            const FxLayer& l = ls[(size_t)li];
            if (!l.on) continue;
            const float life = l.life / 1000.f, over = l.over / 1000.f, again = l.again / 1000.f;
            const float lifeMin = life * (1.f - l.lifevar / 100.f);
            double age = g_fxNow - r.start - l.delay / 1000.0;
            const double since = r.stop >= 0 ? g_fxNow - r.stop : -1.0;
            if (since > life || age < 0) continue;

            if (l.shape == FXS_LIGHT) {
                float k = 1.f, at = 0.f;
                if (l.burst) {
                    double a = again > 0.f ? std::fmod(age, (double)std::max(again, life)) : age;
                    at = (float)(a / life);
                    if (at >= 1.f) continue;
                    float v[3];
                    fx_line_at(FX_FADE, l.line[FX_FADE], at, v);
                    k = v[0] / 100.f;
                } else if (since >= 0) k = std::max(0.f, 1.f - (float)since * 4.f);
                if (l.flicker > 0) {
                    float t = (float)std::fmod(g_fxNow, 1000.0) + r.uid * 7.3f;
                    float f = 0.5f + 0.25f * std::sin(t * 11.3f) + 0.15f * std::sin(t * 23.1f + 1.7f) + 0.1f * std::sin(t * 41.f + 0.6f);
                    k *= 1.f - l.flicker / 100.f * f;
                }
                float v[3];
                fx_line_at(FX_COLOR, l.line[FX_COLOR], at, v);
                Lamp L;
                L.p = c + v3(m[0] * l.ox - m[4] * l.oy - m[8] * l.oz, m[1] * l.ox - m[5] * l.oy - m[9] * l.oz,
                             m[2] * l.ox - m[6] * l.oy - m[10] * l.oz) * S;
                for (int q = 0; q < 3; ++q) L.c[q] = fx_lin(v[q]);
                L.range = std::max(0.2f, l.range * S);
                /* as a Point Light of this brightness and range */
                L.cd = k * l.bright / 100.f * 600.f * L.range * L.range;
                if (L.cd <= 1.f) continue;
                V3 gap = L.p - C.eye;
                L.d = std::sqrt(dot(gap, gap)) - L.range;
                lamps.push_back(L);
                continue;
            }
            const PartPix* pix = nullptr;
            if (l.shape == FXS_PICTURE) {
                if (l.image.empty()) continue;
                if (!l.imageId) const_cast<FxLayer&>(l).imageId = engine_image_load(asset_resolve(l.image).c_str());
                pix = l.imageId ? part_pixels(l.imageId) : nullptr;
                if (!pix || pix->w < 1) continue;
            }

            /* births: count of them spread over the window, every period */
            float period, window;
            int count;
            bool loop = true;
            double turns = 0;
            if (!l.burst) {
                double rate = std::max(0.001, (double)l.rate * r.amount);
                if (r.amount <= 0.f) continue;
                count = (int)std::clamp(std::ceil(rate * life), 1.0, 200000.0);
                period = (float)std::max(count / rate, (double)life);
                window = period;
                if (l.warm) age += life;
            } else {
                count = (int)std::clamp(l.count * r.amount, 0.f, 200000.f);
                if (count < 1) continue;
                window = over;
                loop = again > 0.f;
                period = loop ? std::max(again, over + life) : 1.f;
                if (!loop && age > over + life) continue;
            }
            double cyc = loop ? std::floor(age / period) : 0.0;
            if (loop) turns = age / period - cyc;
            if (l.burst && loop) {
                /* a burst's births all belong to this round */
                double a = turns * period;
                if (a > over + life) continue;
                age = a;
                loop = false;
            }
            std::memset(P, 0, sizeof(P));
            auto set = [&](int row, float a, float b, float c2, float d) {
                P[row * 4] = a; P[row * 4 + 1] = b; P[row * 4 + 2] = c2; P[row * 4 + 3] = d;
            };
            const int turn = l.burst ? r.turn + (int)std::fmod(cyc, 1000.0) : (int)std::fmod(cyc, 4096.0);
            set(0, period, window, (float)count, (float)turns);
            set(1, (float)(turn % 8192), (float)std::min(age, 1e5), (float)((r.uid * 31) % 256 * 16 + li), loop ? 1.f : 0.f);
            set(2, lifeMin, life, (float)l.from, (float)since);
            set(3, l.sx * S, l.sy * S, l.sz * S, l.shell / 100.f);
            set(4, l.mx * S, -l.my * S, -l.mz * S, (float)l.dir);
            set(5, l.speed * S * (1.f - l.speedvar / 100.f), l.speed * S, l.spread * 0.0174532925f, -l.grav * S);
            set(6, l.drag / 100.f, l.stir * S, 1.f / std::max(l.stirsize * S, 0.01f), l.swirl * 0.0174532925f);
            set(7, l.pull * S, (float)l.hit, l.bounce / 100.f, l.stretch / 1000.f);
            set(8, l.size * S * (1.f - l.sizevar / 100.f), l.size * S, l.spin * 0.0174532925f, l.turn ? 1.f : 0.f);
            static const float cells[FXS_COUNT] = { 0, 1, 2, 6, 10, 11, 12, 13, 14, 15, 16, -1, 0 };
            set(9, cells[l.shape], l.add / 100.f, l.bright / 100.f, l.lit / 100.f);
            set(10, wx * kUnit * l.wind / 100.f, 0.f, -wz * kUnit * l.wind / 100.f, (float)std::fmod(g_fxNow, 3600.0));
            const bool behind = moved && !l.follow;
            set(11, l.hue / 100.f, l.hueall / 100.f, (float)l.face, behind ? 1.f : 0.f);
            bool pace = l.line[FX_PACE].size() > 1 || l.line[FX_PACE][0].v[0] != 100.f;
            set(16, l.stirspeed / 100.f, pace ? 1.f : 0.f, 0.f, l.flicker / 100.f);
            for (int k = 0; k < 3; ++k) set(17 + k, m[k * 4], m[k * 4 + 1], m[k * 4 + 2], 0.f);
            set(20, l.ox * S, -l.oy * S, -l.oz * S, 0.f);

            /* how far they can get, for what is out of view */
            const float V = l.speed * S, G = std::fabs((float)l.grav) * S, Dk = l.drag / 100.f;
            auto run = [&](float v) { return Dk > 0.01f ? v / Dk * (1.f - std::exp(-Dk * life)) : v * life; };
            float fall = Dk > 0.01f ? G / Dk * std::max(0.f, life - (1.f - std::exp(-Dk * life)) / Dk) : 0.5f * G * life * life;
            float airy = std::sqrt(P[40] * P[40] + P[42] * P[42]);
            float travel = run(V) + fall + (l.stir * S + airy) * life + std::fabs((float)l.pull) * S * life * life * 0.5f;
            float start = std::sqrt(P[12] * P[12] + P[13] * P[13] + P[14] * P[14])
                          + std::sqrt(P[80] * P[80] + P[81] * P[81] + P[82] * P[82]) + std::sqrt(P[16] * P[16] + P[17] * P[17] + P[18] * P[18]);
            float big = 0.f;
            for (const FxPoint& q : l.line[FX_GROW]) big = std::max(big, q.v[0]);
            float reach = travel + start + l.size * S * big / 100.f + (l.stretch ? l.size * S * 20.f : 0.f) + (behind ? away : 0.f);
            set(21, c.x, c.y, c.z, std::min(reach, 2000.f));
            /* too small to see from here: nothing is worked out or drawn. A
               town has a fire in every house, and most of them are far off.
               When it comes near it goes on as if it had been there. */
            {
                V3 gap = c - C.eye;
                const float seen = std::max(50.f, l.size * S * std::max(big, 100.f) / 100.f * kFxFar) + std::min(reach, 2000.f);
                if (dot(gap, gap) > seen * seen) continue;
            }

            std::vector<float>& d = r.data[li];
            if (r.lineRev[li] != lineRev || d.empty()) {
                fx_bake(l, d);
                r.lineRev[li] = lineRev;
                r.dataRev[li] = ++g_fxRev;
                r.gmade |= 1 << 20;
            }
            if (behind) {
                size_t k = r.been.size() - 1;
                for (int i = 0; i < kFxDataW; ++i) {
                    double t = g_fxNow - (double)life * i / (kFxDataW - 1);
                    while (k > 0 && r.been[k - 1].t > t) --k;
                    const FxRun::At& b = r.been[k];
                    const FxRun::At& a = r.been[k ? k - 1 : 0];
                    float f = b.t > a.t ? (float)std::clamp((t - a.t) / (b.t - a.t), 0.0, 1.0) : 1.f;
                    float* o = &d[(size_t)(2 * kFxDataW + i) * 4];
                    o[0] = a.p[0] + (b.p[0] - a.p[0]) * f - c.x;
                    o[1] = a.p[1] + (b.p[1] - a.p[1]) * f - c.y;
                    o[2] = a.p[2] + (b.p[2] - a.p[2]) * f - c.z;
                }
                r.dataRev[li] = ++g_fxRev;
            }
            /* what is large and faces the camera fades out at the floor
               instead of being cut off by it */
            const bool floor = l.hit > 0 || fx_soft(l);
            if (floor) {
                float half = 0.f;
                for (const FxLayer& o : ls)
                    if (o.on && (o.hit > 0 || fx_soft(o)))
                        half = std::max(half, (std::max(o.sx, o.sz) + o.speed * std::min(o.life / 1000.f, 1.5f)) * S);
                fx_ground(r, c, std::clamp(half, 1.f, 16.f));
                set(12, r.gx - c.x, r.gz - c.z, r.gcell, 1.f);
                /* measured from the middle, so it is written again when that moves */
                float* o = &d[(size_t)4 * kFxDataW * 4];
                bool diff = false;
                for (int i = 0; i < kFxGridN * kFxGridN; ++i) {
                    float y = r.ground[(size_t)i] < -1e5f ? -1e6f : r.ground[(size_t)i] - c.y;
                    if (o[i * 4] != y) { o[i * 4] = y; diff = true; }
                }
                if (diff) r.dataRev[li] = ++g_fxRev;
            }
            p_fb_particles(((unsigned long long)r.uid << 4) | (unsigned)li, count, P, 88, d.data(), r.dataRev[li],
                           pix, pix ? pix->rgba.data() : nullptr, pix ? pix->w : 0, pix ? pix->h : 0);
        }
    }
    /* a scene full of fires: the nearest eight light it */
    std::sort(lamps.begin(), lamps.end(), [](const Lamp& a, const Lamp& b) { return a.d < b.d; });
    if (lamps.size() > 8) lamps.resize(8);
    for (const Lamp& L : lamps) {
        if (p_fb_light_shadow) p_fb_light_shadow(0, 1.f);
        if (p_fb_point) p_fb_point(L.p.x, L.p.y, L.p.z, L.c[0], L.c[1], L.c[2], L.cd, L.range);
    }
}
