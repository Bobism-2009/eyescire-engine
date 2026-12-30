/* The fine surface of water (included in filament_bridge.cpp, before the
   water material).

   Two small textures, made once when the first water is drawn:

   ripTex: a square of wind ripples, 64 pictures that loop. It is built from
   a spectrum of thousands of short waves, each moving at the speed a real
   wave of its length has, so nothing repeats in stripes. Red and green hold
   the slope, blue the slope squared: read from far away the slopes average
   out, and what blue has left over says how rough the water still is there.

   foamTex: a net of bubbles, evened out so that keeping the values above
   1 - c covers just the share c of the surface. */

const int kRipN = 128, kRipFrames = 64;
const float kRipTile = 4.7f;      /* metres across, for the speeds */
const float kRipLoop = 4.f;       /* seconds */
const int kFoamN = 256;

struct WaterTex { Texture* rip = nullptr; Texture* foam = nullptr; bool tried = false; };
WaterTex g_wtex;

using cpx = std::complex<float>;

void water_fft(cpx* a, int n, int stride) {
    static thread_local std::vector<cpx> b;
    b.resize((size_t)n);
    for (int i = 0, j = 0; i < n; ++i) {
        b[(size_t)j] = a[i * stride];
        int m = n >> 1;
        while (m >= 1 && (j & m)) { j ^= m; m >>= 1; }
        j |= m;
    }
    for (int len = 2; len <= n; len <<= 1) {
        cpx wl = std::polar(1.f, 6.2831853f / (float)len);
        for (int i = 0; i < n; i += len) {
            cpx w(1.f, 0.f);
            for (int k = 0; k < len / 2; ++k) {
                cpx u = b[(size_t)(i + k)], v = b[(size_t)(i + k + len / 2)] * w;
                b[(size_t)(i + k)] = u + v;
                b[(size_t)(i + k + len / 2)] = u - v;
                w *= wl;
            }
        }
    }
    for (int i = 0; i < n; ++i) a[i * stride] = b[(size_t)i];
}

Texture* water_make_ripples() {
    const int N = kRipN;
    std::mt19937 rng(7u);
    std::normal_distribution<float> gauss(0.f, 1.f);
    std::vector<cpx> h0((size_t)N * N);
    std::vector<float> om((size_t)N * N, 0.f);
    const float k0 = 6.2831853f / kRipTile, w0 = 6.2831853f / kRipLoop;
    auto wrap = [&](int i) { return i < N / 2 ? i : i - N; };
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            float gx = gauss(rng), gy = gauss(rng);
            int kx = wrap(i), ky = wrap(j);
            float n = std::sqrt((float)(kx * kx + ky * ky));
            if (n < 1.5f) continue;
            /* the same steepness in every octave, less in the tiniest */
            float a = 1.f / (n * n) * std::exp(-(n * n) / (30.f * 30.f));
            /* most run with the wind (+x), many across it, few against it */
            float c = kx / n;
            float d = 0.3f + 0.7f * c * c;
            if (c < 0.f) d *= 0.35f;
            h0[(size_t)j * N + i] = cpx(gx, gy) * (a * d);
            /* whole turns in one loop */
            om[(size_t)j * N + i] = std::max(1.f, std::round(std::sqrt(9.8f * k0 * n) / w0)) * w0;
        }
    std::vector<float> sx((size_t)N * N * kRipFrames), sy(sx.size()), hh(sx.size());
    auto frame = [&](int f) {
        float t = kRipLoop * f / kRipFrames;
        std::vector<cpx> s((size_t)N * N), h((size_t)N * N);
        for (int j = 0; j < N; ++j)
            for (int i = 0; i < N; ++i) {
                size_t c = (size_t)j * N + i, m = (size_t)((N - j) % N) * N + (N - i) % N;
                cpx v = h0[c] * std::polar(1.f, -om[c] * t) + std::conj(h0[m] * std::polar(1.f, -om[m] * t));
                float kx = (float)wrap(i), ky = (float)wrap(j);
                h[c] = v;
                s[c] = cpx(0.f, 1.f) * v * kx - v * ky;      /* slope x + i slope y */
            }
        for (auto* a : { &s, &h }) {
            for (int j = 0; j < N; ++j) water_fft(a->data() + (size_t)j * N, N, 1);
            for (int i = 0; i < N; ++i) water_fft(a->data() + i, N, N);
        }
        for (int c = 0; c < N * N; ++c) {
            size_t o = (size_t)f * N * N + c;
            sx[o] = s[(size_t)c].real(); sy[o] = s[(size_t)c].imag(); hh[o] = h[(size_t)c].real();
        }
    };
    {
        std::vector<std::thread> pool;
        for (int k = 0; k < 4; ++k)
            pool.emplace_back([&, k]() { for (int f = k; f < kRipFrames; f += 4) frame(f); });
        for (auto& th : pool) th.join();
    }
    /* steeper toward the crests and flatter in the troughs, as water is */
    double v = 0, vh = 0;
    for (float q : hh) vh += (double)q * q;
    float ih = 1.f / std::sqrt((float)(vh / hh.size()) + 1e-20f);
    for (size_t o = 0; o < sx.size(); ++o) {
        float g = std::clamp(1.f + 0.35f * hh[o] * ih, 0.4f, 2.f);
        sx[o] *= g; sy[o] *= g;
        v += (double)sx[o] * sx[o] + (double)sy[o] * sy[o];
    }
    float is = 1.f / std::sqrt((float)(v / sx.size()) + 1e-20f);
    auto* px = new std::vector<unsigned char>(sx.size() * 4);
    auto b8 = [](float q) { return (unsigned char)std::lround(std::clamp(q, 0.f, 1.f) * 255.f); };
    for (size_t o = 0; o < sx.size(); ++o) {
        float x = std::clamp(sx[o] * is, -4.f, 4.f), y = std::clamp(sy[o] * is, -4.f, 4.f);
        (*px)[o * 4] = b8(x / 8.f + 0.5f);
        (*px)[o * 4 + 1] = b8(y / 8.f + 0.5f);
        (*px)[o * 4 + 2] = b8((x * x + y * y) / 16.f);
        (*px)[o * 4 + 3] = 255;
    }
    Texture* t = Texture::Builder().width(N).height(N).depth(kRipFrames).levels(8)
        .sampler(Texture::Sampler::SAMPLER_2D_ARRAY).format(Texture::InternalFormat::RGBA8)
        .usage(Texture::Usage::DEFAULT | Texture::Usage::GEN_MIPMAPPABLE).build(*A->engine);
    if (!t) { delete px; return nullptr; }
    t->setImage(*A->engine, 0, 0, 0, 0, N, N, kRipFrames, Texture::PixelBufferDescriptor(px->data(), px->size(),
        Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, px));
    t->generateMipmaps(*A->engine);
    return t;
}

Texture* water_make_foam() {
    const int N = kFoamN;
    std::vector<float> val((size_t)N * N);
    /* thin walls between round cells, cells per side n */
    auto net = [](float u, float v, int n, unsigned seed) {
        float x = u * n, y = v * n;
        int ix = (int)std::floor(x), iy = (int)std::floor(y);
        float f1 = 9.f, f2 = 9.f;
        for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i) {
                unsigned a = (unsigned)(((ix + i) % n + n) % n), b = (unsigned)(((iy + j) % n + n) % n);
                unsigned h = (a * 0x8da6b343u) ^ (b * 0xd8163841u) ^ (seed * 0xcb1ab31fu);
                h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
                float cx = ix + i + (h & 0xffffu) / 65535.f, cy = iy + j + (h >> 16) / 65535.f;
                float d = std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy));
                if (d < f1) { f2 = f1; f1 = d; } else if (d < f2) f2 = d;
            }
        return 1.f - std::clamp((f2 - f1) * 1.6f, 0.f, 1.f);
    };
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            float u = (x + 0.5f) / N, v = (y + 0.5f) / N;
            /* pulled about, so the cells are uneven */
            float wu = u + 0.018f * std::sin(6.2831853f * (3.f * v + 0.2f)) + 0.009f * std::sin(6.2831853f * (7.f * v + 2.f * u));
            float wv = v + 0.018f * std::sin(6.2831853f * (2.f * u + 0.7f)) + 0.009f * std::sin(6.2831853f * (6.f * u - 3.f * v));
            float big = net(wu, wv, 7, 3u), mid = net(wu, wv, 17, 5u), fine = net(wu, wv, 41, 9u);
            float cloud = 0.5f + 0.25f * std::sin(6.2831853f * (u + 2.f * v)) + 0.25f * std::sin(6.2831853f * (2.f * u - v + 0.3f));
            val[(size_t)y * N + x] = big * big * 0.9f + mid * 0.5f + fine * 0.25f + cloud * 0.25f;
        }
    std::vector<int> ord((size_t)N * N);
    std::iota(ord.begin(), ord.end(), 0);
    std::sort(ord.begin(), ord.end(), [&](int a, int b) { return val[(size_t)a] < val[(size_t)b]; });
    auto* px = new std::vector<unsigned char>((size_t)N * N);
    for (size_t i = 0; i < ord.size(); ++i) (*px)[(size_t)ord[i]] = (unsigned char)(i * 255 / (ord.size() - 1));
    Texture* t = Texture::Builder().width(N).height(N).levels(9)
        .sampler(Texture::Sampler::SAMPLER_2D).format(Texture::InternalFormat::R8)
        .usage(Texture::Usage::DEFAULT | Texture::Usage::GEN_MIPMAPPABLE).build(*A->engine);
    if (!t) { delete px; return nullptr; }
    t->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(px->data(), px->size(),
        Texture::Format::R, Texture::Type::UBYTE, free_buf, px));
    t->generateMipmaps(*A->engine);
    return t;
}

bool water_textures() {
    if (!g_wtex.tried) {
        g_wtex.tried = true;
        g_wtex.rip = water_make_ripples();
        g_wtex.foam = water_make_foam();
    }
    return g_wtex.rip && g_wtex.foam;
}

void water_textures_free() {
    if (g_wtex.rip) A->engine->destroy(g_wtex.rip);
    if (g_wtex.foam) A->engine->destroy(g_wtex.foam);
    g_wtex = WaterTex{};
}

/* The fragment stage's side of it. */
const char* kWaterFine = R"GLSL(
vec2 esDx = vec2(0.0), esDy = vec2(0.0);   /* one pixel over, in metres on the surface */

/* one size of ripples: tile metres across, amp its steepness, ang where its
   wind blows. Adds its slope to g and what the distance hides of it to var. */
void esRipLayer(highp vec2 q, float tile, float amp, float ang, float pix, inout vec2 g, inout float var) {
    float keep = 1.0 - smoothstep(0.03, 0.15, pix / tile);
    if (keep <= 0.0) { var += amp * amp; return; }
    float ca = cos(ang), sa = sin(ang);
    highp vec2 uv = vec2(ca * q.x + sa * q.y, -sa * q.x + ca * q.y) / tile;
    highp float fr = materialParams.time * materialParams.wave.y * 16.0 * sqrt(4.7 / tile) + ang * 40.0;
    fr = mod(fr, 64.0);
    float f0 = floor(fr);
    /* a little coarser than a pixel: single-pixel ripples only look like grain */
    vec2 gx = 2.0 * vec2(ca * esDx.x + sa * esDx.y, -sa * esDx.x + ca * esDx.y) / tile;
    vec2 gy = 2.0 * vec2(ca * esDy.x + sa * esDy.y, -sa * esDy.x + ca * esDy.y) / tile;
    vec3 a = textureGrad(materialParams_ripTex, vec3(uv, f0), gx, gy).rgb;
    vec3 b = textureGrad(materialParams_ripTex, vec3(uv, mod(f0 + 1.0, 64.0)), gx, gy).rgb;
    vec3 r = mix(a, b, fr - f0);
    vec2 s = (r.rg * 2.0 - 256.0 / 255.0) * 4.0;
    /* far off, where the squares would show side by side, only its roughness */
    var += mix(1.0, max(r.b * 16.0 - dot(s, s), 0.0), keep) * amp * amp;
    g += vec2(ca * s.x - sa * s.y, sa * s.x + ca * s.y) * amp * keep;
}

/* the foam picture's detail at this distance: log2 of its texels a pixel, for
   a metre across */
float esFoamLod = 0.0;

/* foam over the share cov of the water round p: strands, then a net, then
   nearly closed */
float esLace(highp vec2 p, float t, float cov) {
    if (cov < 0.01) return 0.0;
    float a = textureLod(materialParams_foamTex, p / 2.9 + vec2(t * 0.011, -t * 0.007), esFoamLod - 1.54).r;
    float b = textureLod(materialParams_foamTex, vec2(p.y, -p.x) / 1.27 + vec2(-t * 0.017, t * 0.013), esFoamLod - 0.34).r;
    float v = a * 0.62 + b * 0.38;
    float e = 1.0 - cov * 0.95;
    return smoothstep(e - 0.1, e + 0.34, v) * smoothstep(0.0, 0.08, cov);
}
)GLSL";
