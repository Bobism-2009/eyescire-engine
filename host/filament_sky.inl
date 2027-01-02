/* Live sky (sky mode 5): atmosphere from the sun's height, sun disc, moon
   with phases, turning stars, and clouds that drift with the wind. Drawn as
   one full-screen triangle at the far plane, like Filament's own skybox
   (which is taken off the scene while this is up). Clouds are a flat layer
   on Low and raymarched through a slab on Medium and High.

   Cloud shapes come from one tiling noise picture (two fbm channels), and
   the lit materials work out the same noise from its formula to put the
   clouds' shadows on the ground (esCloudShadow in kContactShader), so the
   shadows sit under the clouds that cast them. */

struct SkyLiveGpu {
    Material* mat = nullptr;
    MaterialInstance* mi = nullptr;
    VertexBuffer* vb = nullptr;
    IndexBuffer* ib = nullptr;
    utils::Entity ent{};
    bool made = false, failed = false, shown = false;
    Texture* n2 = nullptr;   /* 256^2 RG8: two fbm layers, tiling */
    Texture* n3 = nullptr;   /* 32^3 R8: detail noise, tiling */
    double last = -1.0;
    double off[4] = { 0, 0, 0, 0 };
    float time = 0.f;
};
SkyLiveGpu g_sl;
float4 g_cloudA{ 0, 0, 0, 0 };   /* lit materials: cloud offsets (layer 1 xy, layer 2 zw) */
float4 g_cloudB{ 0, 0, 0, 0 };   /* threshold, shadow strength (0 off), height, 1/scale */

constexpr int kSkyN2 = 256;
constexpr int kSkyN3 = 32;
constexpr float kCloudScale = 10000.f;   /* meters across one tile of the noise */

/* The noise in the clouds' picture. The clouds and their shadows on the ground
   (esCloudShadow) both read it, so they agree. */
uint32_t sky_hash(uint32_t x, uint32_t y, uint32_t s) {
    uint32_t h = (x * 0x8da6b343u) ^ (y * 0xd8163841u) ^ (s * 0xcb1ab31fu);
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return h;
}

float sky_lat(int x, int y, int c, uint32_t s) {
    return (float)(sky_hash((uint32_t)(x % c), (uint32_t)(y % c), s) & 0xffffu) / 65535.f;
}

float sky_vnoise(float qx, float qy, int c, uint32_t s) {
    float px = qx * c, py = qy * c;
    float ix = std::floor(px), iy = std::floor(py);
    float fx = px - ix, fy = py - iy;
    fx = fx * fx * (3.f - 2.f * fx);
    fy = fy * fy * (3.f - 2.f * fy);
    int x = (int)ix, y = (int)iy;
    float a = sky_lat(x, y, c, s), b = sky_lat(x + 1, y, c, s);
    float d = sky_lat(x, y + 1, c, s), e = sky_lat(x + 1, y + 1, c, s);
    float top = a + (b - a) * fx, bot = d + (e - d) * fx;
    return top + (bot - top) * fy;
}

float sky_fbm(float qx, float qy, uint32_t s) {
    qx -= std::floor(qx); qy -= std::floor(qy);
    float sum = 0.f, w = 0.5f, n = 0.f;
    int c = 4;
    for (int o = 0; o < 5; ++o) {
        sum += w * sky_vnoise(qx, qy, c, s + (uint32_t)o);
        n += w; w *= 0.5f; c *= 2;
    }
    return sum / n;
}

float sky_vnoise3(float x, float y, float z, int c, uint32_t s) {
    float px = x * c, py = y * c, pz = z * c;
    int ix = (int)std::floor(px), iy = (int)std::floor(py), iz = (int)std::floor(pz);
    float fx = px - ix, fy = py - iy, fz = pz - iz;
    fx = fx * fx * (3.f - 2.f * fx); fy = fy * fy * (3.f - 2.f * fy); fz = fz * fz * (3.f - 2.f * fz);
    auto L = [&](int a, int b, int d) {
        return (float)(sky_hash((uint32_t)(a % c), (uint32_t)(b % c), s + 97u * (uint32_t)(d % c)) & 0xffffu) / 65535.f;
    };
    float v[2];
    for (int k = 0; k < 2; ++k) {
        float a = L(ix, iy, iz + k), b = L(ix + 1, iy, iz + k);
        float d = L(ix, iy + 1, iz + k), e = L(ix + 1, iy + 1, iz + k);
        float t = a + (b - a) * fx, u = d + (e - d) * fx;
        v[k] = t + (u - t) * fy;
    }
    return v[0] + (v[1] - v[0]) * fz;
}

bool sky_make_noise() {
    if (g_sl.n2 && g_sl.n3) return true;
    const int N = kSkyN2;
    int levels = 1;
    while ((N >> levels) > 0) ++levels;
    g_sl.n2 = Texture::Builder().width(N).height(N).levels((uint8_t)levels)
        .sampler(Texture::Sampler::SAMPLER_2D).format(Texture::InternalFormat::RG8)
        .usage(Texture::Usage::DEFAULT | Texture::Usage::GEN_MIPMAPPABLE).build(*A->engine);
    if (!g_sl.n2) return false;
    auto* px = new std::vector<unsigned char>((size_t)N * N * 2);
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            float qx = (x + 0.5f) / N, qy = (y + 0.5f) / N;
            (*px)[((size_t)y * N + x) * 2] = (unsigned char)std::lround(sky_fbm(qx, qy, 1u) * 255.f);
            (*px)[((size_t)y * N + x) * 2 + 1] = (unsigned char)std::lround(sky_fbm(qx, qy, 17u) * 255.f);
        }
    g_sl.n2->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(px->data(), px->size(),
        Texture::Format::RG, Texture::Type::UBYTE, free_buf, px));
    g_sl.n2->generateMipmaps(*A->engine);

    const int M = kSkyN3;
    g_sl.n3 = Texture::Builder().width(M).height(M).depth(M).levels(1)
        .sampler(Texture::Sampler::SAMPLER_3D).format(Texture::InternalFormat::R8).build(*A->engine);
    if (!g_sl.n3) return false;
    auto* vx = new std::vector<unsigned char>((size_t)M * M * M);
    for (int z = 0; z < M; ++z)
        for (int y = 0; y < M; ++y)
            for (int x = 0; x < M; ++x) {
                float qx = (x + 0.5f) / M, qy = (y + 0.5f) / M, qz = (z + 0.5f) / M;
                /* billowy: folded value noise, three octaves */
                float sum = 0.f, w = 0.5f, n = 0.f;
                int c = 4;
                for (int o = 0; o < 3; ++o) {
                    float v = sky_vnoise3(qx, qy, qz, c, 31u + (uint32_t)o);
                    v = 1.f - std::fabs(v * 2.f - 1.f);
                    sum += w * v; n += w; w *= 0.5f; c *= 2;
                }
                (*vx)[((size_t)z * M + y) * M + x] = (unsigned char)std::lround(std::clamp(sum / n, 0.f, 1.f) * 255.f);
            }
    g_sl.n3->setImage(*A->engine, 0, 0, 0, 0, M, M, M, Texture::PixelBufferDescriptor(vx->data(), vx->size(),
        Texture::Format::R, Texture::Type::UBYTE, free_buf, vx));
    return true;
}

/* sky0 sun (toward, w disc on), sky1 moon (w phase), sky2 eye (w quality),
   sky3 thickness, time, overcast, storm dark; sky4 tint, star turn;
   cloudA offsets; cloudB threshold, opacity, base height, 1/scale. */
const char* kSkyFrag = R"GLSL(
uint esHashS(uint x, uint y, uint s) {
    uint h = (x * 0x8da6b343u) ^ (y * 0xd8163841u) ^ (s * 0xcb1ab31fu);
    h ^= h >> 13u; h *= 0x5bd1e995u; h ^= h >> 15u;
    return h;
}

float esSmooth(float a, float b, float x) { return smoothstep(a, b, x); }

/* the atmosphere alone, display colour (environ.inl env_sky_atmos) */
vec3 esAtmos(vec3 d, vec3 s) {
    float e = s.y;
    float y = clamp(d.y, 0.0, 1.0);
    float day = esSmooth(-0.06, 0.3, e), dusk = esSmooth(-0.22, 0.0, e);
    float twi = dusk * (1.0 - esSmooth(0.0, 0.3, e));
    vec2 sxz = s.xz, dxz = d.xz;
    float face = (length(sxz) > 1e-4 && length(dxz) > 1e-4) ? dot(normalize(dxz), normalize(sxz)) * 0.5 + 0.5 : 0.5;
    vec3 zD = vec3(0.20, 0.42, 0.80), hD = vec3(0.66, 0.80, 0.94);
    vec3 zT = vec3(0.17, 0.21, 0.31), hTS = vec3(1.0, 0.52, 0.24), hTA = vec3(0.43, 0.40, 0.47);
    vec3 zN = vec3(0.05, 0.08, 0.18), hN = vec3(0.10, 0.12, 0.20);
    vec3 hT = mix(hTA, hTS, face * face);
    vec3 zen = mix(mix(zN, zT, dusk), zD, day);
    vec3 hor = mix(mix(hN, hT, dusk), hD, day);
    hor = mix(hor, hT, twi * 0.85);
    float grad = pow(1.0 - y, 3.0);
    vec3 c = mix(zen, hor, grad);
    float mu = clamp(dot(d, s), 0.0, 1.0);
    float am = 1.0 / (max(e, 0.0) + 0.15 * pow(93.885 - acos(clamp(e, 0.0, 1.0)) * 57.29578, -1.253));
    vec3 T = exp(-vec3(0.021, 0.052, 0.12) * am);
    float glow = 0.25 * pow(mu, 8.0) + 0.6 * pow(mu, 64.0) + 1.5 * twi * pow(mu, 4.0) * pow(1.0 - y, 3.0);
    c += glow * T * esSmooth(-0.12, 0.02, e);
    if (d.y < 0.0) c = hor * mix(0.9, 0.65, esSmooth(0.0, 0.2, -d.y));
    /* thin high haze takes the color out and evens it */
    float g = dot(c, vec3(0.25, 0.5, 0.25));
    return mix(c, vec3(g * 1.06) * vec3(0.96, 1.0, 1.05) + 0.05 * day, materialParams.sky0.w);
}

vec3 esSunTrans(float e) {
    float am = 1.0 / (max(e, 0.0) + 0.15 * pow(93.885 - acos(clamp(e, 0.0, 1.0)) * 57.29578, -1.253));
    return exp(-vec3(0.021, 0.052, 0.12) * am) * esSmooth(-0.05, 0.04, e);
}

vec3 esOvercast(vec3 d, vec3 s) {
    float e = s.y;
    float day = esSmooth(-0.06, 0.3, e), dusk = esSmooth(-0.22, 0.0, e);
    float twi = dusk * (1.0 - esSmooth(0.0, 0.3, e));
    float y = clamp(d.y, 0.0, 1.0);
    float grey = (0.06 + 0.62 * day + 0.12 * twi) * (1.0 - 0.55 * materialParams.sky3.w)
               * (d.y < 0.0 ? 0.8 : 0.85 + 0.15 * y);
    return grey * vec3(0.97, 1.0, 1.04);
}

vec3 esStars(vec3 d) {
    float a = materialParams.sky4.w;
    vec3 k = vec3(0.0, 0.8, 0.6);
    float ca = cos(a), sa = sin(a);
    vec3 r = d * ca + cross(k, d) * sa + k * dot(k, d) * (1.0 - ca);
    vec3 g = r * 150.0;
    vec3 cell = floor(g);
    vec3 f = g - cell - 0.5;
    uvec3 ci = uvec3(ivec3(cell) + 1000);
    uint h = esHashS(ci.x, ci.y, ci.z * 7u + 3u);
    float v = float(h & 0xffffu) / 65535.0;
    vec3 col = vec3(0.0);
    if (v > 0.955) {
        vec3 j = vec3(float((h >> 16u) & 0xffu), float((h >> 24u) & 0xffu), float((h >> 8u) & 0xffu)) / 255.0 - 0.5;
        float dist = length(f - j * 0.6);
        float b = pow((v - 0.955) / 0.045, 3.0) * 1.6 + 0.25;
        float tw = 0.7 + 0.3 * sin(materialParams.sky3.y * (1.5 + v * 7.0) + v * 400.0);
        float core = 1.0 - smoothstep(0.0, 0.22, dist);
        vec3 tint = mix(vec3(0.75, 0.85, 1.0), vec3(1.0, 0.86, 0.7), fract(v * 997.0));
        col = tint * b * tw * core * 1.4;
    }
    /* a faint band of the galaxy */
    vec3 axis = normalize(vec3(0.3, 0.2, 0.93));
    float band = exp(-pow(dot(r, axis) / 0.2, 2.0));
    float n = textureLod(materialParams_noise3, r * 0.9, 0.0).r;
    col += vec3(0.035, 0.04, 0.055) * band * esSmooth(0.45, 0.85, n);
    return col;
}

/* the moon disc over the sky, phase from sky1.w; mask is how much of it covers */
vec3 esMoon(vec3 col, vec3 d, float day, out float mask) {
    mask = 0.0;
    vec3 m = normalize(materialParams.sky1.xyz);
    float cm = dot(d, m);
    float ph = materialParams.sky1.w * 6.2831853;
    float full = 0.5 - 0.5 * cos(ph);
    /* a soft halo round it at night */
    col += vec3(0.55, 0.6, 0.7) * 0.05 * full * pow(max(cm, 0.0), 600.0) * (1.0 - day);
    col += vec3(0.4, 0.45, 0.55) * 0.03 * full * pow(max(cm, 0.0), 40.0) * (1.0 - day);
    if (cm <= 0.0) return col;
    const float rad = 0.017;
    vec3 rt = normalize(cross(m, abs(m.y) > 0.99 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0)));
    vec3 up = cross(rt, m);
    vec2 l = vec2(dot(d, rt), dot(d, up)) / rad;
    float r2 = dot(l, l);
    if (r2 >= 1.0) return col;
    vec3 n = vec3(l, sqrt(1.0 - r2));
    vec3 lv = vec3(sin(ph), 0.0, -cos(ph));
    float lit = esSmooth(-0.04, 0.1, dot(n, lv));
    float mar = textureLod(materialParams_noise2, l * 0.22 + 0.37, 0.0).r;
    float alb = 0.78 - 0.4 * esSmooth(0.47, 0.6, mar);
    vec3 mc = vec3(1.0, 0.98, 0.93) * alb * lit * 1.15 + vec3(0.012, 0.015, 0.022);
    mask = 1.0 - esSmooth(0.85, 1.0, r2);
    /* by day only the lit part shows, faint */
    vec3 dayMoon = col + mc * 0.45;
    return mix(col, mix(mc, dayMoon, day), mask);
}

float esMap(vec2 xz, float lod) {
    vec2 q = xz * materialParams.cloudB.w + materialParams.cloudA.xy;
    float a = textureLod(materialParams_noise2, q, lod).r;
    float b = textureLod(materialParams_noise2, q * 1.7 + materialParams.cloudA.zw, lod).g;
    return a * 0.62 + b * 0.38;
}

float esCov(vec2 xz, float lod) {
    return clamp((esMap(xz, lod) - materialParams.cloudB.x) / 0.11, 0.0, 1.0);
}

float esDens(vec3 p, float lod, bool detail) {
    float base = materialParams.cloudB.z, thick = materialParams.sky3.x;
    float h = (p.y - base) / thick;
    if (h <= 0.0 || h >= 1.0) return 0.0;
    float c = esCov(p.xz, lod);
    if (c <= 0.0) return 0.0;
    /* heaps: flat bottoms, the thicker the cover the taller the cloud */
    float top = 0.2 + 0.8 * c;
    float prof = esSmooth(0.0, 0.06, h) * (1.0 - esSmooth(top * 0.55, top, h));
    float d = c * prof;
    if (detail && d > 0.0) {
        float t = materialParams.sky3.y;
        vec3 dp = p * (1.0 / 1100.0) + vec3(t * 0.0021, -t * 0.0013, t * 0.0017);
        float n = textureLod(materialParams_noise3, dp, 0.0).r;
        float n2 = textureLod(materialParams_noise3, dp * 3.7, 0.0).r;
        /* eat away the thin edges into billows, leave the cores */
        float er = 1.0 - (n * 0.65 + n2 * 0.35);
        d = d - er * 0.55 * (1.0 - d);
        d = clamp(d * 2.2, 0.0, 1.0);
    }
    return d;
}

float esHG(float mu, float g) {
    float g2 = g * g;
    return (1.0 - g2) / pow(max(1.0 + g2 - 2.0 * g * mu, 1e-4), 1.5);
}

/* clouds along the ray: rgb light that reaches the eye, a transmittance */
vec4 esClouds(vec3 ro, vec3 rd, vec3 L, vec3 keyC, vec3 ambC, out float tHit) {
    tHit = 0.0;
    float opac = materialParams.cloudB.y;
    float base = materialParams.cloudB.z, thick = materialParams.sky3.x;
    float q = materialParams.sky2.w;
    if (opac <= 0.0 || abs(rd.y) < 1e-4) return vec4(0.0, 0.0, 0.0, 1.0);
    float mu = dot(rd, L);
    float ph = mix(esHG(mu, 0.6), esHG(mu, -0.2), 0.4) * 0.6 + 0.4;
    if (q < 0.5) {
        /* flat layer at mid height */
        float mid = base + thick * 0.35;
        float t = (mid - ro.y) / rd.y;
        if (t <= 0.0 || t > 90000.0) return vec4(0.0, 0.0, 0.0, 1.0);
        vec3 p = ro + rd * t;
        float lod = clamp(log2(t / 5000.0 + 1.0) * 1.6, 0.0, 6.0);
        float c = esCov(p.xz, lod);
        if (c <= 0.0) return vec4(0.0, 0.0, 0.0, 1.0);
        vec2 toL = L.xz / max(abs(L.y), 0.15);
        float cl = esCov(p.xz + toL * 220.0, lod);
        float cl2 = esCov(p.xz + toL * 600.0, lod + 0.5);
        float alpha = esSmooth(0.0, 0.65, c) * min(opac * 1.3, 1.0);
        float lt = exp(-(cl * 1.6 + cl2 * 0.9));
        vec3 lc = keyC * lt * ph * 1.2 + ambC * (0.75 + 0.25 * (1.0 - c));
        tHit = t;
        return vec4(lc * alpha, 1.0 - alpha);
    }
    float tA = (base - ro.y) / rd.y, tB = (base + thick - ro.y) / rd.y;
    float t0 = max(min(tA, tB), 0.0), t1 = max(tA, tB);
    if (t1 <= 0.0 || t0 > 90000.0) return vec4(0.0, 0.0, 0.0, 1.0);
    t1 = min(t1, t0 + thick * 7.0);
    int N = q > 1.5 ? 56 : 28;
    int NL = q > 1.5 ? 5 : 3;
    float dt = (t1 - t0) / float(N);
    float jit = interleavedGradientNoise(gl_FragCoord.xy);
    float lod = clamp(log2(t0 / 5000.0 + 1.0) * 1.6, 0.0, 6.0);
    float sigma = 0.03 * opac + 0.004;
    vec3 S = vec3(0.0);
    float T = 1.0, tw = 0.0, ws = 0.0;
    /* long steps until there is cloud, then back one and on in short ones: with
       long steps alone the edges show the noise as rows of dots */
    float fine = dt * 0.2, t = t0 + dt * jit, f = dt;
    int gap = 0;
    for (int i = 0; i < 160; i++) {
        if (t >= t1) break;
        vec3 p = ro + rd * t;
        float dens = esDens(p, lod, f < dt);
        if (f == dt) {
            if (dens > 0.002) { t = max(t - dt, t0 + fine * jit); f = fine; gap = 0; } else t += dt;
            continue;
        }
        t += fine;
        if (dens <= 0.002) { if (++gap > 9) f = dt; continue; }
        gap = 0;
        float od = 0.0, ls = thick * 0.1, lt0 = 0.0;
        for (int j = 0; j < 6; j++) {
            if (j >= NL) break;
            lt0 += ls * 0.5;
            od += esDens(p + L * lt0, lod + 0.5, j == 0) * ls;
            lt0 += ls * 0.5;
            ls *= 1.7;
        }
        float x = od * sigma * 0.55;
        float lt = exp(-x) * 0.75 + exp(-x * 0.2) * 0.25;
        float h = (p.y - materialParams.cloudB.z) / thick;
        float powder = 1.0 - exp(-dens * 6.0);
        vec3 lc = keyC * lt * ph * mix(0.5, 1.0, powder) * 1.7 + ambC * (0.25 + 0.75 * h);
        float a = exp(-dens * sigma * fine);
        S += T * lc * (1.0 - a);
        tw += T * (1.0 - a) * (t - fine);
        ws += T * (1.0 - a);
        T *= a;
        if (T < 0.015) break;
    }
    tHit = ws > 0.0 ? tw / ws : t0;
    return vec4(S, T);
}

void material(inout MaterialInputs material) {
    prepareMaterial(material);
    highp vec3 d = normalize(variable_eyeDir.xyz);
    vec3 s = normalize(materialParams.sky0.xyz);
    float e = s.y;
    float day = esSmooth(-0.06, 0.3, e);
    float night = 1.0 - esSmooth(-0.2, 0.02, e);
    vec3 col = esAtmos(d, s);
    float clearSky = 1.0 - materialParams.sky3.z;
    if (night > 0.0 && d.y > -0.05) col += esStars(d) * night * esSmooth(-0.05, 0.12, d.y) * clearSky;
    float moonMask;
    col = esMoon(col, d, day, moonMask);
    vec3 lin = pow(max(col, vec3(0.0)), vec3(2.2));
    vec3 Ts = esSunTrans(e);
    float mu = dot(d, s);
    float disc = esSmooth(0.99993, 0.99997, mu);
    lin += Ts * disc * 40.0 * (1.0 - moonMask);

    /* clouds: lit by the sun, or by the moon once it is down */
    vec3 m = normalize(materialParams.sky1.xyz);
    float moonFull = 0.5 - 0.5 * cos(materialParams.sky1.w * 6.2831853);
    bool sunKey = e > -0.04;
    vec3 L = sunKey ? s : m;
    vec3 keyC = sunKey ? Ts : vec3(0.035, 0.045, 0.065) * moonFull;
    vec3 zen = pow(esAtmos(vec3(0.0, 1.0, 0.0), s), vec3(2.2));
    vec3 hor = pow(esAtmos(normalize(vec3(-s.x, 0.05, -s.z) + vec3(1e-3, 0.0, 0.0)), s), vec3(2.2));
    vec3 ambC = (zen * 0.6 + hor * 0.4) * 1.1 + vec3(0.004, 0.006, 0.01);
    float tHit;
    highp vec3 ro = materialParams.sky2.xyz;
    vec4 cl = esClouds(ro, d, L, keyC, ambC, tHit);
    vec3 tint = materialParams.sky4.rgb * (1.0 - 0.6 * materialParams.sky3.w);
    vec3 cs = cl.rgb * tint;
    /* far clouds sink into the haze at the horizon */
    float fade = exp(-tHit / 32000.0);
    vec3 behind = lin;
    cs = mix(behind * (1.0 - cl.a), cs, fade);
    lin = lin * cl.a + cs;

    /* overcast: the whole sky greys over */
    float oc = materialParams.sky3.z;
    if (oc > 0.0) lin = mix(lin, pow(esOvercast(d, s), vec3(2.2)), oc);
    /* lightning: the clouds light up from inside, most toward the bolt */
    float fl = materialParams.sky5.x;
    if (fl > 0.0) {
        float toward = 0.35 + 0.65 * esSmooth(0.2, 0.95, dot(d, normalize(materialParams.sky5.yzw)));
        float cloudy = max(1.0 - cl.a, oc);
        lin += vec3(0.7, 0.76, 0.95) * fl * toward * (0.15 + 2.2 * cloudy) * esSmooth(-0.1, 0.05, d.y);
    }
    /* one bad pixel would smear through bloom over the whole frame */
    if (any(isnan(lin)) || any(isinf(lin))) lin = vec3(0.0);
    material.baseColor = vec4(min(lin, vec3(64.0)) * frameUniforms.iblLuminance, 1.0);
}
)GLSL";

/* The view ray from the projection's own scale and offset, so no depth goes
   into it (a depth through the inverse projection can land on w = 0). */
const char* kSkyVert =
    "void materialVertex(inout MaterialVertexInputs material) {"
    "  highp mat4 P = getClipFromViewMatrix();"
    "  highp vec2 c = getPosition().xy;"
    "  highp vec3 v = vec3((c.x + P[2][0]) / P[0][0], (c.y + P[2][1]) / P[1][1], -1.0);"
    "  material.eyeDir = vec4(mat3(getWorldFromViewMatrix()) * v, 0.0);"
    "}";

Material* sky_make_mat() {
    filamat::MaterialBuilder b;
    b.name("EyescireSkyLive")
        .shading(Shading::UNLIT)
        .blending(BlendingMode::OPAQUE)
        .culling(backend::CullingMode::NONE)
        .doubleSided(true)
        .depthWrite(false)
        .depthCulling(true)
        .vertexDomain(VertexDomain::DEVICE)
        .platform(kMatPlatform)
        .targetApi(filamat::MaterialBuilder::TargetApi::OPENGL)
        .optimization(kMatOptimize)
        .variable(filamat::MaterialBuilder::Variable::CUSTOM0, "eyeDir")
        .parameter("sky0", backend::UniformType::FLOAT4)
        .parameter("sky1", backend::UniformType::FLOAT4)
        .parameter("sky2", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("sky3", backend::UniformType::FLOAT4)
        .parameter("sky4", backend::UniformType::FLOAT4)
        .parameter("sky5", backend::UniformType::FLOAT4)
        .parameter("cloudA", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cloudB", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("noise2", backend::SamplerType::SAMPLER_2D)
        .parameter("noise3", backend::SamplerType::SAMPLER_3D)
        .materialVertex(kSkyVert)
        .material(kSkyFrag);
    return build_package(b, "EyescireSkyLive");
}

bool sky_live_make() {
    if (g_sl.made) return true;
    if (g_sl.failed) return false;
    g_sl.failed = true;
    if (!sky_make_noise()) return false;
    g_sl.mat = sky_make_mat();
    if (!g_sl.mat) { note("[sky] live sky material failed"); return false; }
    g_sl.mi = g_sl.mat->createInstance();
    static const float tri[12] = { -1, -1, 1, 1,   3, -1, 1, 1,   -1, 3, 1, 1 };
    static const uint16_t idx[3] = { 0, 1, 2 };
    g_sl.vb = VertexBuffer::Builder().vertexCount(3).bufferCount(1)
        .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT4, 0, 16)
        .build(*A->engine);
    g_sl.vb->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(tri, sizeof tri, nullptr));
    g_sl.ib = IndexBuffer::Builder().indexCount(3).bufferType(IndexBuffer::IndexType::USHORT).build(*A->engine);
    g_sl.ib->setBuffer(*A->engine, IndexBuffer::BufferDescriptor(idx, sizeof idx, nullptr));
    g_sl.ent = utils::EntityManager::get().create();
    RenderableManager::Builder(1)
        .boundingBox({ { -1, -1, -1 }, { 1, 1, 1 } })
        .material(0, g_sl.mi)
        .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, g_sl.vb, g_sl.ib, 0, 3)
        .culling(false)
        .castShadows(false)
        .receiveShadows(false)
        .priority(7)
        .build(*A->engine, g_sl.ent);
    TextureSampler rep(TextureSampler::MinFilter::LINEAR_MIPMAP_LINEAR, TextureSampler::MagFilter::LINEAR,
                       TextureSampler::WrapMode::REPEAT);
    TextureSampler rep3(TextureSampler::MinFilter::LINEAR, TextureSampler::MagFilter::LINEAR,
                        TextureSampler::WrapMode::REPEAT);
    g_sl.mi->setParameter("noise2", g_sl.n2, rep);
    g_sl.mi->setParameter("noise3", g_sl.n3, rep3);
    g_sl.made = true;
    g_sl.failed = false;
    return true;
}

void sky_live_show(bool on) {
    /* the skybox can come back with a new cubemap or a flat clear */
    if (on && g_sl.shown && A->scene->getSkybox()) A->scene->setSkybox(nullptr);
    if (on == g_sl.shown) return;
    if (on) {
        A->scene->setSkybox(nullptr);
        A->scene->addEntity(g_sl.ent);
    } else {
        A->scene->remove(g_sl.ent);
        if (A->sky) A->scene->setSkybox(A->sky);
    }
    g_sl.shown = on;
}

/* p: 0..2 toward the sun, 3 sun disc on, 4..6 moon direction, 7 moon phase,
   8 quality, 9 cover, 10 density, 11 base height (m), 12 overcast, 13 storm
   dark, 14..16 tint, 17 star turn (rad), 18..19 wind (x, z, m/s with the
   drift speed in), 20 shadow strength, 21 cover change. */
void sky_live_frame(const float* p, int n) {
    if (!p || n < 22) { sky_live_show(false); g_cloudB = float4{ 0, 0, 0, 0 }; return; }
    if (!sky_live_make()) { sky_live_show(false); g_cloudB = float4{ 0, 0, 0, 0 }; return; }
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - A->t0).count();
    float dt = g_sl.last < 0.0 ? 0.f : (float)std::clamp(secs - g_sl.last, 0.0, 0.25);
    g_sl.last = secs;
    g_sl.time += dt;
    /* drift: the second layer a little slower and across, so shapes change */
    double inv = 1.0 / kCloudScale;
    double wx = p[18], wz = p[19];
    g_sl.off[0] -= wx * dt * inv;
    g_sl.off[1] -= wz * dt * inv;
    g_sl.off[2] -= (wx * 0.7 - wz * 0.25) * dt * inv * 1.7 + dt * 0.00012 * (0.3 + p[21]);
    g_sl.off[3] -= (wz * 0.7 + wx * 0.25) * dt * inv * 1.7 + dt * 0.00007 * (0.3 + p[21]);
    for (double& o : g_sl.off) o -= std::floor(o);

    float cover = std::clamp(p[9], 0.f, 1.f);
    /* the noise is about 0.53 +- 0.08: this threshold leaves roughly the
       cover asked for, and closes the last gaps as it nears 1 */
    float full = std::clamp((cover - 0.85f) / 0.15f, 0.f, 1.f);
    float thr = 0.69f - 0.29f * cover - 0.2f * full * full * (3.f - 2.f * full);
    float base = p[11];
    float thick = std::clamp(base * 0.55f, 500.f, 1600.f);
    float opac = std::clamp(p[10], 0.f, 1.f);
    float4 ca{ (float)g_sl.off[0], (float)g_sl.off[1], (float)g_sl.off[2], (float)g_sl.off[3] };
    float4 cb{ thr, opac, base, (float)inv };
    MaterialInstance* mi = g_sl.mi;
    mi->setParameter("sky0", float4{ p[0], p[1], p[2], n >= 27 ? p[26] : 0.f });   /* 26 haze */
    mi->setParameter("sky1", float4{ p[4], p[5], p[6], p[7] });
    mi->setParameter("sky2", float4{ (float)A->eye.x, (float)A->eye.y, (float)A->eye.z, p[8] });
    mi->setParameter("sky3", float4{ thick, g_sl.time, p[12], p[13] });
    mi->setParameter("sky4", float4{ p[14], p[15], p[16], p[17] });
    /* 22 lightning flash, 23..25 toward the bolt */
    if (n >= 26) mi->setParameter("sky5", float4{ p[22], p[23], p[24], p[25] });
    else mi->setParameter("sky5", float4{ 0, 0, 1, 0 });
    mi->setParameter("cloudA", ca);
    mi->setParameter("cloudB", cb);
    /* ground shadows: under the middle of the slab, a touch softer than the
       clouds look, and none once the sun is down */
    float sunUp = std::clamp((p[1] + 0.02f) / 0.08f, 0.f, 1.f);
    g_cloudA = ca;
    g_cloudB = float4{ thr, std::clamp(p[20], 0.f, 1.f) * std::min(1.f, 0.4f + opac * 0.8f) * sunUp, base + thick * 0.35f, (float)inv };
    sky_live_show(true);
}

#ifdef __EMSCRIPTEN__
unsigned parts_now(Material* m) {   /* what part_build reads */
    unsigned mask = 0;
    gi_ready();
    if (g_gi.ok) gi_build_rows();
    if (m->hasParameter("giCount") && g_gi.ok && g_gi.rowsCount > 0) mask |= 1;
    if (m->hasParameter("contact") && A->contactParam.x > 0.f) mask |= 2;
    if (m->hasParameter("waterT")) {
        if (g_cloudB.y > 0.f) mask |= 4;
        if (g_waterT.y > 0.f) mask |= 8;
        if (g_wthr[0].x >= 0.003f || g_wthr[0].y >= 0.003f) mask |= 16;
    }
    return mask;
}

MaterialInstance* prog_speck() { return unlit_mi(0, 0, 0, 0, 0); }

/* Compiling makes the material an instance that all others start as copies of.
   A picture missing in it is reported for every copy, so it gets plain ones. */
void part_fill(Material* m) {
    std::vector<Material::ParameterInfo> ps(m->getParameterCount());
    m->getParameters(ps.data(), ps.size());
    for (auto& p : ps) {
        if (!p.isSampler) continue;
        Texture* t = p.samplerType == backend::SamplerType::SAMPLER_2D ? A->white
                   : p.samplerType == backend::SamplerType::SAMPLER_3D ? g_gi.none
                   : p.samplerType == backend::SamplerType::SAMPLER_2D_ARRAY ? g_terr.blank : nullptr;
        if (t) m->getDefaultInstance()->setParameter(p.name, t, A->sampEdge);
    }
}
#endif

void cloud_bind(MaterialInstance* mi) {
    mi->setParameter("cloudA", g_cloudA);
    mi->setParameter("cloudB", g_cloudB);
    if (mi->getMaterial()->hasParameter("cloudN"))
        mi->setParameter("cloudN", g_sl.n2 ? g_sl.n2 : A->white, A->samp);
    water_bind(mi);   /* every material with the cloud shadow has the water too */
}

void sky_live_shutdown() {
    if (!A || !A->engine) return;
    if (g_sl.shown) { A->scene->remove(g_sl.ent); g_sl.shown = false; }
    if (g_sl.made) {
        A->engine->destroy(g_sl.ent);
        utils::EntityManager::get().destroy(g_sl.ent);
        A->engine->destroy(g_sl.mi);
        A->engine->destroy(g_sl.mat);
        A->engine->destroy(g_sl.vb);
        A->engine->destroy(g_sl.ib);
    }
    if (g_sl.n2) A->engine->destroy(g_sl.n2);
    if (g_sl.n3) A->engine->destroy(g_sl.n3);
    g_sl = SkyLiveGpu{};
}
