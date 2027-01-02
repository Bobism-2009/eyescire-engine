/* Terrain (fb_terrain). Included by filament_bridge.cpp inside its anonymous
   namespace, after filament_gi.inl.

   The height grid is cut into chunks of 32 x 32 cells. Each chunk keeps its
   own full-detail vertex buffer (plus a skirt: a copy of its border hung a
   little below the ground, which hides the cracks where a neighbour draws
   coarser). Every chunk shares four index buffers, one per level of detail
   (every 1st, 2nd, 4th or 8th vertex), so picking a level is free. When the
   heights change only the chunks whose numbers changed are rebuilt.

   The surface material blends five layers (grass, dirt, rock, sand, snow) by
   a weight texture from the host, with a little height per layer so the
   edges between them break up naturally (rock pokes through grass, snow
   settles in hollows). A layer is either drawn procedurally or from the
   user's picture, sampled from three sides so cliffs do not smear. A picture
   can come with its relief and roughness (fb_terrain_maps). */

constexpr int kTerrChunk = 32;
constexpr int kTerrLods = 4;

/* Where plants grow and paths run (filament_plants.inl), for the ground under
   them: RGBA8 rows from the south: grass, dry, path, snow. */
struct GroundCover {
    Texture* tex = nullptr;
    float x0 = 0, z0 = 0, size = 1, unit = 1;   /* its south-west corner, its side, world units a metre */
    float3 green{ 0.f }, dry{ 0.f };
    int frame = -100;
};
GroundCover g_cover;

struct TerrRec {
    int N = 0, rev = -1, splatRev = -1, lastFrame = 0;
    float W = 0, D = 0, H = 0;
    float3 org{ 0.f };                       /* world corner: x runs along +x, y along -z */
    std::vector<float> h;                    /* metres, N * N */
    std::vector<unsigned char> splatCopy;    /* the host's weights last uploaded, N * N * 8 */
    int cx = 0;                              /* chunks per side */
    std::vector<VertexBuffer*> vbs;
    std::vector<float> lo, hi;               /* height range per chunk */
    std::shared_ptr<BkMesh> bounce;          /* for filament_bounce.inl */
    int bounceRev = -1, bounceSplat = -1;
    uint64_t bounceGrass = 0;
    Texture* splat = nullptr;                /* RGBA8: grass, dirt, rock, sand (snow is the rest) */
    Texture* hmap = nullptr;                 /* R32F heights, for grass */
    struct TerrLayers* layers = nullptr;     /* the user's layer pictures, shared */
};

/* One set of layer pictures as two arrays: color, and relief (normal x, y,
   roughness). Terrains with the same pictures share it. */
struct TerrMaps { const unsigned char* px[15] = {}; int wh[30] = {}; };   /* 5 color, 5 normal, 5 roughness */
struct TerrLayers { TerrMaps key; Texture* color = nullptr; Texture* relief = nullptr; int lastFrame = 0; };


struct TerrState {
    bool tried = false, ok = false;
    Material* mat = nullptr;
    IndexBuffer* ib[kTerrLods] = {};
    uint32_t count[kTerrLods] = {};
    Texture* blank = nullptr;                /* 1 x 1 x 5 white array */
    Texture* flat = nullptr;                 /* the same, no relief */
    std::vector<std::unique_ptr<TerrLayers>> layerSets;
    TerrMaps maps;                           /* fb_terrain_maps, for the next terrain */
    std::unordered_map<int, TerrRec> recs;
};
TerrState g_terr;

const char* kTerrFrag = R"GLSL(
float tHash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float tNoise(vec2 p) {
    vec2 i = floor(p); vec2 f = fract(p); f = f * f * (3.0 - 2.0 * f);
    return mix(mix(tHash(i), tHash(i + vec2(1.0, 0.0)), f.x),
               mix(tHash(i + vec2(0.0, 1.0)), tHash(i + vec2(1.0, 1.0)), f.x), f.y);
}
float tFbm(vec2 p) {
    float s = 0.0; float a = 0.5;
    for (int k = 0; k < 4; ++k) { s += a * tNoise(p); p = p * 2.03 + vec2(17.1, 9.3); a *= 0.5; }
    return s / 0.9375;
}
float tHash3(vec3 p) { return fract(sin(dot(p, vec3(127.1, 311.7, 74.7))) * 43758.5453); }
float tNoise3(vec3 p) {
    vec3 i = floor(p); vec3 f = fract(p); f = f * f * (3.0 - 2.0 * f);
    float a = mix(mix(tHash3(i), tHash3(i + vec3(1,0,0)), f.x), mix(tHash3(i + vec3(0,1,0)), tHash3(i + vec3(1,1,0)), f.x), f.y);
    float b = mix(mix(tHash3(i + vec3(0,0,1)), tHash3(i + vec3(1,0,1)), f.x), mix(tHash3(i + vec3(0,1,1)), tHash3(i + vec3(1,1,1)), f.x), f.y);
    return mix(a, b, f.z);
}
/* The bump of the ground: fine grain and coarser lumps, weighed per layer. */
float tBump(vec2 q, vec2 amp) {
    return amp.x * (tNoise(q * 3.1) * 0.65 + tNoise(q * 7.3) * 0.35) + amp.y * tFbm(q * 0.7);
}
/* Three-sided picture lookup. The gradients come from outside the layer
   loop: inside it the GPU cannot tell how far apart pixels are and would
   fetch the tiniest mip, a flat smear of color. */
/* One lookup. With "break up" on, the ground is split into soft patches and
   each takes the picture from another place, so the eye finds no grid from
   afar. The patches meet where the two pictures look alike. */
vec3 tPic(vec2 uv, float layer, vec2 dx, vec2 dy, bool relief, out vec3 rel) {
    float vary = materialParams.info.z;
    rel = vec3(0.5, 0.5, 0.9);
    vec3 c = vec3(0.0);
    if (vary < 0.999) {
        c = textureGrad(materialParams_layers, vec3(uv, layer), dx, dy).rgb;
        if (relief) rel = textureGrad(materialParams_relief, vec3(uv, layer), dx, dy).rgb;
    }
    if (vary <= 0.0) return c;
    float k = (tNoise(uv * 0.83 + 31.7) * 0.65 + tNoise(uv * 2.1 + 7.3) * 0.35) * 8.0;
    float i = floor(k);
    vec3 a = textureGrad(materialParams_layers, vec3(uv + sin(vec2(3.0, 7.0) * i), layer), dx, dy).rgb;
    vec3 b = textureGrad(materialParams_layers, vec3(uv + sin(vec2(3.0, 7.0) * (i + 1.0)), layer), dx, dy).rgb;
    vec3 d = a - b;
    float m = smoothstep(0.2, 0.8, k - i - 0.1 * (d.r + d.g + d.b));
    if (relief) {
        vec3 ra = m < 0.999 ? textureGrad(materialParams_relief, vec3(uv + sin(vec2(3.0, 7.0) * i), layer), dx, dy).rgb : vec3(0.0);
        vec3 rb = m > 0.001 ? textureGrad(materialParams_relief, vec3(uv + sin(vec2(3.0, 7.0) * (i + 1.0)), layer), dx, dy).rgb : vec3(0.0);
        rel = mix(rel, mix(ra, rb, m), vary);
    }
    return mix(c, mix(a, b, m), vary);
}
/* dn: how the picture's relief tips the ground, in the world; rough its roughness */
vec3 tTri(float layer, vec3 p, vec3 n, vec3 dx, vec3 dy, bool relief, out vec3 dn, out float rough) {
    vec3 w = pow(abs(n), vec3(4.0));
    w /= max(w.x + w.y + w.z, 1e-4);
    float s = 1.0 / max(materialParams.size.w, 0.05);
    /* a side that hardly shows is left out */
    vec3 c = vec3(0.0);
    float t = 0.0;
    vec3 r; dn = vec3(0.0); rough = 0.0;
    if (w.x > 0.02) { c += w.x * tPic(p.zy * s, layer, dx.zy * s, dy.zy * s, relief, r); t += w.x; r.xy = r.xy * 2.0 - 1.0; dn += w.x * vec3(0.0, r.y, r.x); rough += w.x * r.z; }
    if (w.y > 0.02) { c += w.y * tPic(p.xz * s, layer, dx.xz * s, dy.xz * s, relief, r); t += w.y; r.xy = r.xy * 2.0 - 1.0; dn += w.y * vec3(r.x, 0.0, r.y); rough += w.y * r.z; }
    if (w.z > 0.02) { c += w.z * tPic(p.xy * s, layer, dx.xy * s, dy.xy * s, relief, r); t += w.z; r.xy = r.xy * 2.0 - 1.0; dn += w.z * vec3(r.x, r.y, 0.0); rough += w.z * r.z; }
    t = max(t, 1e-4); dn /= t; rough /= t;
    return c / t;
}

void material(inout MaterialInputs material) {
    vec3 p = variable_tp.xyz;
#ifdef ES_VERTEX
    vec3 gn = normalize(getWorldGeometricNormalVector());
#else
    vec3 gn = normalize(variable_tn.xyz);
#endif
    vec2 q = p.xz;
    vec3 pdx = dFdx(p);
    vec3 pdy = dFdy(p);
    if (variable_tp.w > 0.5) {
        /* the side of the terrain (and the hidden skirts): layered earth,
           a darker band of topsoil under the grass */
        float along = p.x + p.z;
        float band = tNoise(vec2(p.y * 2.3 + tNoise(vec2(along * 0.4, p.y)) * 1.2, along * 0.05));
        vec3 soil = mix(vec3(0.07, 0.048, 0.03), vec3(0.16, 0.11, 0.07), band);
        soil *= 0.8 + 0.3 * tNoise(vec2(along * 3.0, p.y * 3.0));
        float stones = smoothstep(0.78, 0.86, tNoise(vec2(along * 2.3, p.y * 2.3) + 3.0));
        soil = mix(soil, vec3(0.13, 0.12, 0.105), stones * 0.8);
        material.normal = vec3(0.0, 0.0, 1.0);
        prepareMaterial(material);
        material.baseColor = vec4(soil, 1.0);
        material.roughness = 0.95;
        material.metallic = 0.0;
#ifdef ES_VERTEX
        esWaterApply(material);
        esVertexApply(material);
#else
        material.reflectance = 0.3;
        if (ES_GI) giApply(material);
        esWaterApply(material);
#endif
        return;
    }
    float N = materialParams.info.x;
    vec2 uv = clamp(vec2(p.x / materialParams.size.x, -p.z / materialParams.size.y), 0.0, 1.0);
    vec4 s = texture(materialParams_splat, (uv * (N - 1.0) + 0.5) / N);
    float w[5];
    w[0] = s.r; w[1] = s.g; w[2] = s.b; w[3] = s.a;
    w[4] = max(1.0 - (s.r + s.g + s.b + s.a), 0.0);

    float eyeD = length(getWorldPosition() - getWorldCameraPosition());
    /* a path: the dirt layer, with an edge finer than the painted weights */
    vec4 cv = vec4(0.0);
    vec2 cm = vec2(0.0);
    vec2 over = vec2(0.0);                   /* under trees, under bushes */
    float wy = 0.0;
    if (materialParams.coverB.w > 0.0) {
        highp vec3 wp = getUserWorldPosition();
        vec2 cuv = vec2(wp.x - materialParams.coverA.x, materialParams.coverA.y - wp.z) * materialParams.coverA.z;
        if (all(greaterThan(cuv, vec2(0.0))) && all(lessThan(cuv, vec2(1.0)))) {
            /* the lower half of the picture is the cover, the upper half what stands there */
            cuv.y = clamp(cuv.y, materialParams.coverB.x, 1.0 - materialParams.coverB.x) * 0.5;
            cv = texture(materialParams_cover, cuv);
            over = texture(materialParams_cover, cuv + vec2(0.0, 0.5)).rg;
        }
        cm = wp.xz / materialParams.coverB.w; wy = wp.y / materialParams.coverB.w;
        float ragged = tNoise(cm * 0.9) * 0.55 + tNoise(cm * 2.7 + 7.0) * 0.3 + tNoise(cm * 9.0) * 0.15 - 0.5;
        float path = smoothstep(-0.3, 0.3, (cv.b - 0.5) * 16.0 + ragged * 1.5);
        for (int i = 0; i < 5; ++i) w[i] *= 1.0 - path;
        w[1] += path;
    }
    float n1 = tFbm(q * 0.31);
    float n2 = tFbm(q * 1.27 + 5.0);
    float n3 = tNoise(q * 4.1);
    /* Heights of the layers: the higher one wins where two meet. */
    float hl[5];
    hl[0] = 0.30 + 0.35 * n2;
    hl[1] = 0.25 + 0.30 * n1 * n3 + 0.1 * n2;
    hl[2] = 0.45 + 0.55 * n1;
    hl[3] = 0.25 + 0.20 * n3;
    hl[4] = 0.35 + 0.30 * (1.0 - n2);
    float a[5];
    float am = 0.0;
    for (int i = 0; i < 5; ++i) {
        a[i] = w[i] > 0.003 ? w[i] + hl[i] * 0.55 : -1.0;
        am = max(am, a[i]);
    }
    float bs = 0.0;
    float b[5];
    for (int i = 0; i < 5; ++i) { b[i] = max(a[i] - (am - 0.18), 0.0); bs += b[i]; }
    for (int i = 0; i < 5; ++i) b[i] /= max(bs, 1e-4);

    /* Bump: finite differences of the blended bump field. */
    vec2 amp = vec2(0.0);
    amp += b[0] * vec2(0.020, 0.010);
    amp += b[1] * vec2(0.030, 0.035);
    amp += b[2] * vec2(0.035, 0.120);
    amp += b[3] * vec2(0.012, 0.030);
    amp += b[4] * vec2(0.006, 0.040);
    float e = 0.03;
    float b0 = tBump(q, amp);
    float bx = (tBump(q + vec2(e, 0.0), amp) - b0) / e;
    float bz = (tBump(q - vec2(0.0, e), amp) - b0) / e;   /* tangent y runs along -z */
    vec3 pc[5]; float pr[5]; vec3 tip = vec3(0.0); float own = 1.0;
    for (int i = 0; i < 5; ++i) {
        pc[i] = vec3(-1.0); pr[i] = -1.0;
        float on = i < 4 ? materialParams.texOn[i] : materialParams.info.y;
        if (b[i] <= 0.0 || on < 0.5) continue;
        vec3 dn; float ro; bool rel = materialParams.relOn > 0.5 && on > 1.5;
        pc[i] = tTri(float(i), p, gn, pdx, pdy, rel, dn, ro);
        if (rel) { tip += dn * b[i]; pr[i] = ro; own -= b[i]; }
    }
    vec3 nT = normalize(vec3(-bx * own, -bz * own, 1.0));
#ifndef ES_VERTEX
    if (own < 0.999) nT = normalize(nT + vec3(tip * getWorldTangentFrame()) * vec3(1.35, 1.35, 0.6));
#endif
    material.normal = nT;
    prepareMaterial(material);

    vec3 col[5];
    float rough[5];
    col[0] = mix(vec3(0.040, 0.075, 0.020), vec3(0.095, 0.115, 0.032), smoothstep(0.25, 0.8, n1))
           * (0.8 + 0.35 * n3) * mix(vec3(1.0), vec3(1.1, 1.0, 0.75), smoothstep(0.55, 0.9, n2) * 0.6);
    rough[0] = 0.88;
    col[1] = mix(vec3(0.075, 0.050, 0.030), vec3(0.150, 0.105, 0.062), n2) * (0.8 + 0.3 * n3);
    rough[1] = 0.94;
    /* rock: broad tone, warped horizontal strata, grain, a few thin cracks */
    float tone = tNoise3(p * 0.22) * 0.6 + tNoise3(p * 0.61 + 4.0) * 0.4;
    float warp = tNoise3(p * 0.35 + 9.0) * 1.6;
    float strata = tNoise(vec2(p.y * 2.6 + warp, 0.5));
    strata = strata * 0.7 + 0.3 * tNoise(vec2(p.y * 9.0 + warp * 2.0, 1.5));
    float grain = tNoise3(p * 7.5) * 0.6 + tNoise3(p * 19.0) * 0.4;
    float crack = 1.0 - smoothstep(0.0, 0.06, abs(tNoise3(p * 0.9 + 2.0) - 0.5));
    crack *= smoothstep(0.45, 0.6, tNoise3(p * 0.4 + 7.0)) * 0.45;
    col[2] = mix(vec3(0.10, 0.095, 0.085), vec3(0.29, 0.27, 0.24), smoothstep(0.15, 0.9, tone * 0.55 + strata * 0.45))
           * (0.82 + 0.3 * grain) * (1.0 - 0.55 * crack);
    col[2] = mix(col[2], col[2] * vec3(1.1, 0.95, 0.8), smoothstep(0.5, 0.8, tNoise3(p * 0.15 + 1.0)) * 0.6);
    rough[2] = 0.8;
    col[3] = vec3(0.40, 0.34, 0.22) * (0.88 + 0.18 * n3) * (0.92 + 0.12 * tNoise(q * 0.9));
    rough[3] = 0.9;
    col[4] = vec3(0.80, 0.83, 0.88) * (0.94 + 0.06 * n3);
    rough[4] = 0.42;

    vec3 base = vec3(0.0);
    float r = 0.0;
    for (int i = 0; i < 5; ++i) {
        if (b[i] <= 0.0) continue;
        base += (pc[i].r >= 0.0 ? pc[i] : col[i]) * b[i];
        r += (pr[i] >= 0.0 ? pr[i] : rough[i]) * b[i];
    }
    if (materialParams.coverB.w > 0.0) {
        /* broad light and dark, shade under the grass, and from afar the grass itself */
        float broad = tNoise(cm * 0.11) * 0.6 + tNoise(cm * 0.031 + 3.0) * 0.4;
        base *= 0.78 + 0.44 * broad;
        float clump = tNoise(cm * 0.35) * 0.6 + tNoise(cm * 1.1 + 40.0) * 0.4;
        float full = cv.r * clamp(0.35 + 1.5 * clump, 0.0, 1.0) * smoothstep(0.1, -0.9, (cv.b - 0.5) * 16.0);
        float m = eyeD / materialParams.coverB.w;
        base *= 1.0 - 0.3 * full * (1.0 - smoothstep(20.0, 60.0, m));
        float dryN = tNoise(cm * 0.16 + 9.0) * 0.7 + tNoise(cm * 0.5 + vec2(0.0, 17.0)) * 0.3;
        vec3 g = mix(materialParams.coverC.rgb, materialParams.coverD.rgb, clamp((cv.g - dryN) * 2.5 + 0.5, 0.0, 1.0));
        g *= 0.72 + 0.5 * tNoise(cm * 1.9) * (1.0 - smoothstep(80.0, 300.0, m)) + 0.25 * broad;
        /* from afar blades shade each other, and heath grows in patches */
        float heath = smoothstep(0.50, 0.72, tNoise(cm * 0.085 + 21.0) * 0.55 + tNoise(cm * 0.33 + 5.0) * 0.45);
        g *= mix(1.0, mix(0.80, 0.42, heath), smoothstep(20.0, 80.0, m));
        /* rock walls: gullies, ledges and layers too large for the picture */
        float wall = b[2] * smoothstep(12.0, 70.0, m);
        if (wall > 0.01) {
            vec3 q3 = vec3(cm.x, wy * 1.9, cm.y);
            float bulk = tNoise3(q3 * 0.047);
            float g1 = abs(tNoise3(q3 * 0.12 + bulk * 2.5) - 0.5) * 2.0, g2 = abs(tNoise3(q3 * 0.37 + 11.0) - 0.5) * 2.0;
            float gully = smoothstep(0.0, 0.40, g1) * 0.6 + smoothstep(0.0, 0.35, g2) * 0.4;
            float ledge = tNoise(vec2(wy * 0.55 + bulk * 7.0, cm.x * 0.02 + cm.y * 0.02));
            base *= mix(1.0, (0.34 + 0.80 * gully) * (0.62 + 0.76 * ledge), wall);
        }
        /* needles and shade under trees, heath under bushes */
        float lb = clamp(dot(base, vec3(0.3, 0.6, 0.1)) / 0.07, 0.25, 2.2);
        float litter = smoothstep(0.12, 0.62, over.r + 0.35 * (clump - 0.5)) * (1.0 - b[3]) * (1.0 - b[4]);
        vec3 floorC = mix(vec3(0.088, 0.058, 0.036), vec3(0.058, 0.060, 0.030), smoothstep(0.45, 0.7, tNoise(cm * 0.42 + 13.0))) * lb;
        base = mix(base, floorC, litter * 0.85 * (1.0 - smoothstep(0.0, 1.0, (cv.b - 0.5) * 16.0)));
        g *= 1.0 - 0.55 * over.r * smoothstep(50.0, 110.0, m);
        g = mix(g, g * vec3(0.50, 0.55, 0.45), over.g * smoothstep(20.0, 80.0, m));
        float veg = smoothstep(14.0, 62.0, m) * clamp(full * 1.25, 0.0, 0.92) * clamp(1.6 * gn.y - 0.6, 0.0, 1.0);
        base = mix(base, g, veg); r = mix(r, 0.9, veg);
        float sn = cv.a * smoothstep(0.35, 0.8, cv.a + 0.5 * (tNoise(cm * 0.7) - 0.5) + 0.3 * (gn.y - 0.8));
        base = mix(base, vec3(0.62, 0.66, 0.72), sn * 0.85);
    }
    /* grass from afar (filament_scatter.inl): the lawn, over the ground */
    float lawnK = 0.0;
    if (materialParams.lawn.x > 0.0) {
        vec2 lr = vec2(p.x - 0.5 * materialParams.size.x, p.z + 0.5 * materialParams.size.y);
        float far = smoothstep(6.0, 50.0, eyeD);
        float m = texture(materialParams_lawnMask, uv).r;
        lawnK = clamp(m * materialParams.lawn.x * mix(2.2, 3.2, far), 0.0, 1.0) * mix(0.6, 1.0, far)
              * smoothstep(0.15, 0.7, b[0] + 0.5 * b[1]);   /* not over the rock and sand in between */
        vec3 lc = lawnColor(lr, materialParams.lawn.w, materialParams.lawn.z) * mix(0.45, 1.0, far) * lawnTufts(lr);
        base = mix(base, lc, lawnK);
        r = mix(r, 0.85, lawnK);
    }
    /* hollows are a little darker */
    material.baseColor = vec4(base, 1.0);
    material.roughness = r;
    material.metallic = 0.0;
#ifdef ES_VERTEX
    material.baseColor.rgb *= mix(0.75, 1.0, smoothstep(0.0, 0.25, b0 + 0.1));
    esWaterApply(material);
    esVertexApply(material);
#else
    material.reflectance = mix(0.3, 0.5, b[4]);
    material.ambientOcclusion = mix(0.75, 1.0, smoothstep(0.0, 0.25, b0 + 0.1));
    if (ES_GI) giApply(material);
    esWaterApply(material);
#endif
}
)GLSL";

const char* kTerrVert =
    "void materialVertex(inout MaterialVertexInputs material) {"
    "  material.tp = vec4(getPosition().xyz, mesh_uv0.x);"
    "  material.tn = vec4(material.worldNormal, 0.0);"
    "}";

Material* terr_make_mat(bool corners = false) {   /* corners: for vertex lighting */
    const std::string v = !corners ? std::string(kTerrVert) : std::string("#define ES_VROUGH 0.9\n") + kGiLight + kVertexLight +
        "void materialVertex(inout MaterialVertexInputs material) {"
        "  material.tp = vec4(getPosition().xyz, mesh_uv0.x);"
        "  esVertexLight(material.worldPosition.xyz, material.worldNormal, material.vl0, material.vl1, material.vl2, material.vl3);"
        "}";
    std::string f = (corners ? std::string("#define ES_VERTEX\n") : kGiShader) + kCloudShader + kContactShader + kLawnShader + kLawnDetail + kTerrFrag;
    filamat::MaterialBuilder b;
    using Var = filamat::MaterialBuilder::Variable;
    if (corners) {
        b.variable(Var::CUSTOM1, "vl0").variable(Var::CUSTOM2, "vl1").variable(Var::CUSTOM3, "vl2").variable(Var::CUSTOM4, "vl3");
        vtx_params(b);
    } else {
        b.variable(Var::CUSTOM1, "tn").reflectionMode(filamat::MaterialBuilder::ReflectionMode::SCREEN_SPACE);
    }
    b.name(corners ? "EyescireVertexTerrain" : "EyescireTerrain")
        .shading(Shading::LIT)
        .blending(BlendingMode::OPAQUE)
        .culling(backend::CullingMode::BACK)
        .doubleSided(false)
        .depthWrite(true)
        .depthCulling(true)
        .vertexDomain(VertexDomain::OBJECT)
        .platform(kMatPlatform)
        .shadowFarAttenuation(true)
        .targetApi(filamat::MaterialBuilder::TargetApi::OPENGL)
        .optimization(kMatOptimize)
        .specularAmbientOcclusion(filamat::MaterialBuilder::SpecularAmbientOcclusion::SIMPLE)
        .customSurfaceShading(true)
        .require(VertexAttribute::TANGENTS)
        .require(VertexAttribute::UV0)
        .variable(filamat::MaterialBuilder::Variable::CUSTOM0, "tp")
        .parameter("gi", backend::SamplerType::SAMPLER_3D)
        .parameter("giVol", 80, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("giCount", backend::UniformType::FLOAT)
        .parameter("contact", backend::UniformType::FLOAT4)
        .parameter("cloudA", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cloudB", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cloudN", backend::SamplerType::SAMPLER_2D)
        .parameter("water", 20, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("waterT", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("wthr", 4, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("rainOcc", backend::SamplerType::SAMPLER_2D)
        .parameter("splat", backend::SamplerType::SAMPLER_2D)
        .parameter("lawnMask", backend::SamplerType::SAMPLER_2D)
        .parameter("lawn", backend::UniformType::FLOAT4)
        .parameter("layers", backend::SamplerType::SAMPLER_2D_ARRAY)
        .parameter("relief", backend::SamplerType::SAMPLER_2D_ARRAY)
        .parameter("relOn", backend::UniformType::FLOAT)
        .parameter("cover", backend::SamplerType::SAMPLER_2D)
        .parameter("coverA", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("coverB", backend::UniformType::FLOAT4)
        .parameter("coverC", backend::UniformType::FLOAT4)
        .parameter("coverD", backend::UniformType::FLOAT4)
        .parameter("size", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("texOn", backend::UniformType::FLOAT4)
        .parameter("info", backend::UniformType::FLOAT4)
        .materialVertex(v.c_str())
        .material(f.c_str());
    part_param(b, "ES_GI", "bounce");
    part_param(b, "ES_CONTACT", "contactOn");
    cloud_parts(b);
    return build_package(b, corners ? "EyescireVertexTerrain" : "EyescireTerrain");
}

/* Shared index buffers: the chunk grid at each step, then the skirt. */
bool terr_build_ibs() {
    const int C = kTerrChunk, R = C + 1;
    const uint32_t skirt0 = (uint32_t)(R * R);
    for (int l = 0; l < kTerrLods; ++l) {
        int s = 1 << l;
        std::vector<uint32_t> ix;
        auto v = [&](int i, int j) { return (uint32_t)(j * R + i); };
        for (int j = 0; j < C; j += s)
            for (int i = 0; i < C; i += s) {
                uint32_t a = v(i, j), b = v(i + s, j), c = v(i, j + s), d = v(i + s, j + s);
                ix.insert(ix.end(), { a, b, c, b, d, c });
            }
        /* skirt: edges 0 j=0, 1 i=C, 2 j=C, 3 i=0, each a row of top copies
           then a row hung below; both windings */
        for (int ed = 0; ed < 4; ++ed)
            for (int k = 0; k < C; k += s) {
                uint32_t a = skirt0 + (uint32_t)(ed * 2 * R + k), b = a + (uint32_t)s;
                uint32_t a2 = a + (uint32_t)R, b2 = b + (uint32_t)R;
                ix.insert(ix.end(), { a, a2, b, b, a2, b2,   a, b, a2, b, b2, a2 });
            }
        auto* heap = new std::vector<unsigned char>((unsigned char*)ix.data(), (unsigned char*)ix.data() + ix.size() * 4);
        IndexBuffer* ib = IndexBuffer::Builder()
            .indexCount((uint32_t)ix.size())
            .bufferType(IndexBuffer::IndexType::UINT)
            .build(*A->engine);
        if (!ib) { delete heap; return false; }
        ib->setBuffer(*A->engine, IndexBuffer::BufferDescriptor(heap->data(), heap->size(), free_buf, heap));
        g_terr.ib[l] = ib;
        g_terr.count[l] = (uint32_t)ix.size();
    }
    return true;
}

bool terr_ready() {
    if (g_terr.tried) return g_terr.ok;
    g_terr.tried = true;
    g_terr.mat = terr_make_mat();
    g_terr.ok = g_terr.mat && terr_build_ibs();
    if (!g_terr.ok) note("terrain: material or buffers failed");
    return g_terr.ok;
}

void terr_free(TerrRec& r) {
    for (VertexBuffer* vb : r.vbs) if (vb) A->engine->destroy(vb);
    r.vbs.clear();
    if (r.splat) A->engine->destroy(r.splat);
    if (r.hmap) A->engine->destroy(r.hmap);
    r.splat = r.hmap = nullptr;
    r.layers = nullptr;
}

void terr_layers_free(TerrLayers& s) {
    if (s.color) A->engine->destroy(s.color);
    if (s.relief) A->engine->destroy(s.relief);
}

void terrain_shutdown() {
    for (auto& kv : g_terr.recs) terr_free(kv.second);
    g_terr.recs.clear();
    for (auto& s : g_terr.layerSets) terr_layers_free(*s);
    for (auto& ib : g_terr.ib) if (ib) { A->engine->destroy(ib); ib = nullptr; }
    if (g_terr.mat) A->engine->destroy(g_terr.mat);
    if (g_terr.blank) A->engine->destroy(g_terr.blank);
    if (g_terr.flat) A->engine->destroy(g_terr.flat);
    g_terr = TerrState();
}

void terrain_gc() {
    for (auto it = g_terr.recs.begin(); it != g_terr.recs.end();) {
        if (A->frameNo - it->second.lastFrame > 120) { terr_free(it->second); it = g_terr.recs.erase(it); }
        else ++it;
    }
    for (size_t i = g_terr.layerSets.size(); i-- > 0;)
        if (A->frameNo - g_terr.layerSets[i]->lastFrame > 300) {   /* after any terrain that used it */
            for (auto& kv : g_terr.recs) if (kv.second.layers == g_terr.layerSets[i].get()) kv.second.layers = nullptr;
            terr_layers_free(*g_terr.layerSets[i]);
            g_terr.layerSets.erase(g_terr.layerSets.begin() + (std::ptrdiff_t)i);
        }
}

/* Height (metres above the base) at u, v in 0..1, from the last upload. */
float terr_rec_h(const TerrRec& r, float u, float v) {
    if (r.N < 2 || r.h.size() != (size_t)r.N * r.N) return 0.f;
    float x = std::clamp(u, 0.f, 1.f) * (r.N - 1), y = std::clamp(v, 0.f, 1.f) * (r.N - 1);
    int i = std::min((int)x, r.N - 2), j = std::min((int)y, r.N - 2);
    float fx = x - i, fy = y - j;
    const float* h = r.h.data();
    float a = h[(size_t)j * r.N + i], b = h[(size_t)j * r.N + i + 1];
    float c = h[(size_t)(j + 1) * r.N + i], d = h[(size_t)(j + 1) * r.N + i + 1];
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy;
}

/* For bounce light: how far p is above the ground of a terrain drawn this
   frame (negative: inside it). False when it is over none. */
bool terr_above(const float3& p, float& up) {
    bool any = false;
    for (const auto& kv : g_terr.recs) {
        const TerrRec& r = kv.second;
        if (r.lastFrame != A->frameNo || r.N < 2) continue;
        float u = (p.x - r.org.x) / r.W, w = (r.org.z - p.z) / r.D;
        if (u < 0.f || u > 1.f || w < 0.f || w > 1.f || p.y < r.org.y) continue;
        float d = p.y - r.org.y - terr_rec_h(r, u, w);
        if (!any || d < up) up = d;
        any = true;
    }
    return any;
}
bool terr_near(const float3& p, float dist) { float d; return terr_above(p, d) && std::abs(d) < dist * 1.5f; }

/* For scatter: the terrain drawn under this id, if any (filament_scatter.inl). */
const TerrRec* terr_find(int id) {
    auto it = g_terr.recs.find(id);
    if (it == g_terr.recs.end() || it->second.N < 2 || A->frameNo - it->second.lastFrame > 2) return nullptr;
    return &it->second;
}

Texture* terr_hmap_of(const TerrRec& r) { return r.hmap; }
int terr_n_of(const TerrRec& r) { return r.N; }
float terr_top_of(const TerrRec& r) { return r.H; }
int terr_rev_of(const TerrRec& r) { return r.rev; }

/* One chunk's vertices: the grid, then the four skirt edges. */
void terr_fill_chunk(TerrRec& r, int ci, int cj) {
    const int C = kTerrChunk, R = C + 1, N = r.N;
    float cx = r.W / (N - 1), cz = r.D / (N - 1);
    float drop = std::max(cx, cz) * 6.f + r.H * 0.02f + 0.2f;
    struct V { float p[3]; float q[4]; float s[2]; };   /* s.x: 1 on the skirt */
    size_t nv = (size_t)R * R + 8 * R;
    auto* heap = new std::vector<unsigned char>(nv * sizeof(V));
    V* out = reinterpret_cast<V*>(heap->data());
    auto H = [&](int i, int j) {
        i = std::clamp(i, 0, N - 1); j = std::clamp(j, 0, N - 1);
        return r.h[(size_t)j * N + i];
    };
    float lo = 1e30f, hi = -1e30f;
    /* side: 0 the ground; 1..4 a skirt (edge 0 j=0, 1 i=max, 2 j=max, 3 i=0);
       low: the skirt's hanging row (else its top row, at the ground) */
    auto make = [&](int i, int j, int side, V& o, bool low = true) {
        float y = H(i, j);
        float dx = (H(i + 1, j) - H(i - 1, j)) / (2.f * cx);
        float dz = (H(i, j + 1) - H(i, j - 1)) / (2.f * cz);   /* along -z */
        float3 n = normalize(float3{ -dx, 1.f, dz });
        float yy = y;
        bool outer = false;
        if (side > 0) {
            outer = (side == 1 && j == 0) || (side == 2 && i == N - 1) ||
                    (side == 3 && j == N - 1) || (side == 4 && i == 0);
            if (outer) {
                /* the terrain's own side: a wall of earth down to its base */
                if (low) yy = -0.02f;
                const float3 out[4] = { { 0, 0, 1 }, { 1, 0, 0 }, { 0, 0, -1 }, { -1, 0, 0 } };
                n = out[side - 1];
            } else if (low) {
                /* hides cracks next to a coarser chunk: shaded as ground,
                   and never below the base, where it would show */
                yy = std::max(y - drop, -0.02f);
            }
        }
        float3 t = std::fabs(n.x) > 0.9f ? float3{ 0.f, 0.f, -n.x } : normalize(float3{ 1.f, dx, 0.f });
        t = normalize(t - n * dot(t, n));
        float3 b = cross(n, t);
        quatf q = mat3f::packTangentFrame(mat3f{ t, b, n });
        o.p[0] = i * cx; o.p[1] = yy; o.p[2] = -j * cz;
        o.q[0] = q.x; o.q[1] = q.y; o.q[2] = q.z; o.q[3] = q.w;
        o.s[0] = outer ? 1.f : 0.f; o.s[1] = 0.f;
        lo = std::min(lo, yy); hi = std::max(hi, y);
    };
    int i0 = ci * C, j0 = cj * C;
    for (int j = 0; j < R; ++j)
        for (int i = 0; i < R; ++i) make(i0 + i, j0 + j, 0, out[(size_t)j * R + i]);
    V* sk = out + (size_t)R * R;
    for (int k = 0; k < R; ++k)
        for (int low = 0; low < 2; ++low) {
            size_t o = (size_t)low * R + k;
            make(i0 + k, j0, 1, sk[0 * 2 * R + o], low != 0);
            make(i0 + C, j0 + k, 2, sk[1 * 2 * R + o], low != 0);
            make(i0 + k, j0 + C, 3, sk[2 * 2 * R + o], low != 0);
            make(i0, j0 + k, 4, sk[3 * 2 * R + o], low != 0);
        }
    size_t id = (size_t)cj * r.cx + ci;
    r.lo[id] = lo; r.hi[id] = hi;
    VertexBuffer*& vb = r.vbs[id];
    if (!vb) {
        vb = VertexBuffer::Builder()
            .vertexCount((uint32_t)nv)
            .bufferCount(1)
            .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, sizeof(V))
            .attribute(VertexAttribute::TANGENTS, 0, VertexBuffer::AttributeType::FLOAT4, 12, sizeof(V))
            .attribute(VertexAttribute::UV0, 0, VertexBuffer::AttributeType::FLOAT2, 28, sizeof(V))
            .build(*A->engine);
        if (!vb) { delete heap; return; }
    }
    vb->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(heap->data(), heap->size(), free_buf, heap));
}

/* Only the rows that changed are converted and sent (a brush touches a few). */
void terr_upload_splat(TerrRec& r, const unsigned char* splat) {
    int N = r.N;
    const size_t row = (size_t)N * 8;
    int j0 = 0, j1 = N - 1;
    if (r.splat && (int)r.splat->getWidth() != N) { A->engine->destroy(r.splat); r.splat = nullptr; }
    if (!r.splat) {
        r.splat = Texture::Builder().width((uint32_t)N).height((uint32_t)N).levels(1)
            .sampler(Texture::Sampler::SAMPLER_2D).format(Texture::InternalFormat::RGBA8).build(*A->engine);
        if (!r.splat) return;
    } else if (r.splatCopy.size() == row * N) {
        j0 = N; j1 = -1;
        for (int j = 0; j < N; ++j)
            if (std::memcmp(&r.splatCopy[j * row], splat + j * row, row) != 0) { j0 = std::min(j0, j); j1 = j; }
        if (j1 < j0) return;
    }
    r.splatCopy.assign(splat, splat + row * N);
    int rows = j1 - j0 + 1;
    auto* bytes = new std::vector<unsigned char>((size_t)N * rows * 4);
    for (size_t k = 0; k < (size_t)N * rows; ++k) {
        const unsigned char* s = splat + ((size_t)j0 * N + k) * 8;
        float sum = 0.f;
        for (int l = 0; l < 5; ++l) sum += s[l];
        float m = sum > 1.f ? 255.f / sum : 0.f;
        for (int l = 0; l < 4; ++l) (*bytes)[k * 4 + l] = (unsigned char)std::lround(std::min(s[l] * m, 255.f));
        if (sum <= 1.f) (*bytes)[k * 4] = 255;   /* nothing at all: grass */
    }
    r.splat->setImage(*A->engine, 0, 0, (uint32_t)j0, (uint32_t)N, (uint32_t)rows, Texture::PixelBufferDescriptor(
        bytes->data(), bytes->size(), Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, bytes));
}

/* Rows j0..j1 of the heights (all of them for a new texture). */
void terr_upload_hmap(TerrRec& r, int j0, int j1) {
    int N = r.N;
    if (r.hmap && (int)r.hmap->getWidth() != N) { A->engine->destroy(r.hmap); r.hmap = nullptr; }
    if (!r.hmap) {
        r.hmap = Texture::Builder().width((uint32_t)N).height((uint32_t)N).levels(1)
            .sampler(Texture::Sampler::SAMPLER_2D).format(Texture::InternalFormat::R32F).build(*A->engine);
        if (!r.hmap) return;
        j0 = 0; j1 = N - 1;
    }
    j0 = std::max(j0, 0); j1 = std::min(j1, N - 1);
    if (j1 < j0) return;
    const float* src = r.h.data() + (size_t)j0 * N;
    size_t n = (size_t)N * (j1 - j0 + 1);
    auto* bytes = new std::vector<unsigned char>((const unsigned char*)src, (const unsigned char*)(src + n));
    r.hmap->setImage(*A->engine, 0, 0, (uint32_t)j0, (uint32_t)N, (uint32_t)(j1 - j0 + 1), Texture::PixelBufferDescriptor(
        bytes->data(), bytes->size(), Texture::Format::R, Texture::Type::FLOAT, free_buf, bytes));
}

/* A picture scaled to S x S, its first row at the bottom. */
void terr_scale(const unsigned char* t, int w, int h, int S, unsigned char* d, int from, int count, int at) {
    auto row = [&](int y) {
        /* box-filter the source rows / columns that fall in this texel */
        const int sy0 = (int)((int64_t)y * h / S), sy1 = std::max(sy0 + 1, (int)((int64_t)(y + 1) * h / S));
        for (int x = 0; x < S; ++x) {
            const int sx0 = (int)((int64_t)x * w / S), sx1 = std::max(sx0 + 1, (int)((int64_t)(x + 1) * w / S));
            int acc[3] = {}, n = 0;
            for (int yy = sy0; yy < sy1; yy += std::max(1, (sy1 - sy0) / 4))
                for (int xx = sx0; xx < sx1; xx += std::max(1, (sx1 - sx0) / 4)) {
                    const unsigned char* s = t + ((size_t)(h - 1 - yy) * w + xx) * 3;
                    acc[0] += s[0]; acc[1] += s[1]; acc[2] += s[2]; ++n;
                }
            unsigned char* o = d + ((size_t)y * S + x) * 4;
            for (int c = 0; c < count; ++c) o[at + c] = (unsigned char)(acc[from + c] / n);
        }
    };
    const int T = std::clamp((int)job::cores() - 1, 1, 8);
    std::vector<std::future<void>> jobs;
    for (int k = 0; k < T; ++k) jobs.push_back(job::async(std::launch::async, [&, k] { for (int y = S * k / T; y < S * (k + 1) / T; ++y) row(y); }));
    for (auto& j : jobs) j.get();
}

/* The user's layer pictures as arrays, at 1024 x 1024 when any is that large
   (512 if not), for every terrain that has the same ones. */
TerrLayers* terr_layers_of(const unsigned char* const* tex, const int* wh) {
    TerrMaps k = g_terr.maps;
    g_terr.maps = TerrMaps();
    bool any = false, relief = false;
    int big = 0;
    for (int l = 0; l < 5; ++l) {
        k.px[l] = tex && wh && wh[l * 2] > 0 && wh[l * 2 + 1] > 0 ? tex[l] : nullptr;
        k.wh[l * 2] = k.px[l] ? wh[l * 2] : 0;
        k.wh[l * 2 + 1] = k.px[l] ? wh[l * 2 + 1] : 0;
        if (!k.px[l]) k.px[5 + l] = k.px[10 + l] = nullptr;
        any = any || k.px[l];
        relief = relief || k.px[5 + l];
    }
    for (int i = 0; i < 15; ++i) {
        if (!k.px[i] || k.wh[i * 2] < 1 || k.wh[i * 2 + 1] < 1) { k.px[i] = nullptr; k.wh[i * 2] = k.wh[i * 2 + 1] = 0; }
        big = std::max(big, std::min(k.wh[i * 2], k.wh[i * 2 + 1]));
    }
    if (!any) return nullptr;
    for (auto& s : g_terr.layerSets)
        if (std::memcmp(s->key.px, k.px, sizeof k.px) == 0 && std::memcmp(s->key.wh, k.wh, sizeof k.wh) == 0) { s->lastFrame = A->frameNo; return s.get(); }
    auto set = std::make_unique<TerrLayers>();
    set->key = k;
    set->lastFrame = A->frameNo;
    const int S = big >= 1000 ? 1024 : 512;
    const uint8_t levels = S == 1024 ? 11 : 10;
    for (int pass = 0; pass < (relief ? 2 : 1); ++pass) {
        Texture* t = Texture::Builder().width(S).height(S).depth(5).levels(levels)
            .sampler(Texture::Sampler::SAMPLER_2D_ARRAY)
            .format(pass ? Texture::InternalFormat::RGBA8 : Texture::InternalFormat::SRGB8_A8)
            .usage(Texture::Usage::DEFAULT | Texture::Usage::GEN_MIPMAPPABLE)
            .build(*A->engine);
        if (!t) break;
        (pass ? set->relief : set->color) = t;
        auto* bytes = new std::vector<unsigned char>((size_t)S * S * 4 * 5, 255);
        for (int l = 0; l < 5; ++l) {
            unsigned char* d = bytes->data() + (size_t)l * S * S * 4;
            if (!pass) { if (k.px[l]) terr_scale(k.px[l], k.wh[l * 2], k.wh[l * 2 + 1], S, d, 0, 3, 0); continue; }
            for (size_t i = 0; i < (size_t)S * S; ++i) { d[i * 4] = d[i * 4 + 1] = 128; d[i * 4 + 2] = 230; }
            if (k.px[5 + l]) terr_scale(k.px[5 + l], k.wh[10 + l * 2], k.wh[11 + l * 2], S, d, 0, 2, 0);
            if (k.px[10 + l]) terr_scale(k.px[10 + l], k.wh[20 + l * 2], k.wh[21 + l * 2], S, d, 0, 1, 2);
        }
        t->setImage(*A->engine, 0, 0, 0, 0, S, S, 5, Texture::PixelBufferDescriptor(
            bytes->data(), bytes->size(), Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, bytes));
        t->generateMipmaps(*A->engine);
    }
    if (!set->color) return nullptr;
    g_terr.layerSets.push_back(std::move(set));
    return g_terr.layerSets.back().get();
}

/* A 1 x 1 x 5 array of one color, for the samplers when there are no pictures. */
Texture* terr_plain(Texture*& t, std::initializer_list<unsigned char> c) {
    if (t) return t;
    t = Texture::Builder().width(1).height(1).depth(5).levels(1)
        .sampler(Texture::Sampler::SAMPLER_2D_ARRAY).format(Texture::InternalFormat::RGBA8).build(*A->engine);
    if (!t) return nullptr;
    auto* px = new std::vector<unsigned char>();
    for (int i = 0; i < 5; ++i) px->insert(px->end(), c);
    t->setImage(*A->engine, 0, 0, 0, 0, 1, 1, 5, Texture::PixelBufferDescriptor(
        px->data(), px->size(), Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, px));
    return t;
}

/* The ground as bounce light sees it: at most 96 squares a side, each in the
   color of the layers painted there. */
std::shared_ptr<BkMesh> terr_bounce_mesh(const TerrRec& r, const BkGrass* grass, const unsigned char* const* tex, const int* wh) {
    static const float3 own[5] = { { 0.065f, 0.095f, 0.026f }, { 0.11f, 0.078f, 0.046f }, { 0.195f, 0.18f, 0.16f },
                                   { 0.37f, 0.31f, 0.20f }, { 0.80f, 0.83f, 0.88f } };   /* about what kTerrFrag makes */
    float3 col[5];
    for (int l = 0; l < 5; ++l)
        col[l] = tex && wh && tex[l] ? bk_average(tex[l], wh[l * 2], wh[l * 2 + 1]) : own[l];
    auto m = std::make_shared<BkMesh>();
    const int S = std::min(96, r.N - 1);
    auto at = [&](int i, int j) {
        float u = (float)i / S, v = (float)j / S;
        return float3{ u * r.W, terr_rec_h(r, u, v), -v * r.D };
    };
    m->pos.reserve((size_t)S * S * 18);
    m->col.reserve((size_t)S * S * 2);
    auto tri = [&](const float3& a, const float3& b, const float3& c) {
        for (const float3* p : { &a, &b, &c }) { m->pos.push_back(p->x); m->pos.push_back(p->y); m->pos.push_back(p->z); }
    };
    for (int j = 0; j < S; ++j)
        for (int i = 0; i < S; ++i) {
            float3 a = at(i, j), b = at(i + 1, j), c = at(i, j + 1), d = at(i + 1, j + 1);
            tri(a, b, c);
            tri(b, d, c);
            float3 mix = col[0];
            if (r.splatCopy.size() == (size_t)r.N * r.N * 8) {
                int si = (2 * i + 1) * (r.N - 1) / (2 * S), sj = (2 * j + 1) * (r.N - 1) / (2 * S);
                const unsigned char* w = r.splatCopy.data() + ((size_t)sj * r.N + si) * 8;
                float sum = 0.f;
                mix = float3{ 0.f };
                for (int l = 0; l < 5; ++l) { mix += col[l] * (float)w[l]; sum += w[l]; }
                mix = sum > 0.f ? mix / sum : col[0];
            }
            if (grass && !grass->cover.empty())
                mix += (grass->color - mix) * grass->cover[(size_t)((2 * j + 1) * 16 / S) * 32 + (size_t)((2 * i + 1) * 16 / S)];
            m->col.push_back(mix);
            m->col.push_back(mix);
        }
    return m;
}

/* fb_terrain's body; the export is in filament_bridge.cpp. */
void terrain_submit(int id, const float* xform, const float* heights, int N, int rev,
                    const unsigned char* splat, int splatRev, const float* p,
                    const unsigned char* const* tex, const int* wh) {
    if (N < 3 || (N - 1) % kTerrChunk != 0 || !terr_ready()) return;
    TerrRec& r = g_terr.recs[id];
    r.lastFrame = A->frameNo;
    float W = std::max(p[0], 0.01f), D = std::max(p[1], 0.01f), H = std::max(p[2], 0.f);
    bool resized = r.N != N || r.W != W || r.D != D || r.H != H;
    if (resized) {
        for (VertexBuffer* vb : r.vbs) if (vb) A->engine->destroy(vb);
        r.N = N; r.W = W; r.D = D; r.H = H;
        r.cx = (N - 1) / kTerrChunk;
        r.vbs.assign((size_t)r.cx * r.cx, nullptr);
        r.lo.assign(r.vbs.size(), 0.f);
        r.hi.assign(r.vbs.size(), 0.f);
        r.h.clear();
        r.splatCopy.clear();
        r.rev = -1;
    }
    if (r.rev != rev) {
        bool all = r.h.size() != (size_t)N * N;
        std::vector<char> dirty((size_t)r.cx * r.cx, all ? 1 : 0);
        int hj0 = all ? 0 : N, hj1 = all ? N - 1 : -1;
        if (!all) {
            /* chunks whose cells (or the ring around them, for normals) changed */
            for (int j = 0; j < N; ++j)
                for (int i = 0; i < N; ++i) {
                    size_t k = (size_t)j * N + i;
                    if (r.h[k] == heights[k]) continue;
                    hj0 = std::min(hj0, j); hj1 = std::max(hj1, j);
                    int a0 = std::max(0, (i - 1) / kTerrChunk), a1 = std::min(r.cx - 1, (i + 1) / kTerrChunk);
                    int b0 = std::max(0, (j - 1) / kTerrChunk), b1 = std::min(r.cx - 1, (j + 1) / kTerrChunk);
                    for (int b = b0; b <= b1; ++b)
                        for (int a = a0; a <= a1; ++a) dirty[(size_t)b * r.cx + a] = 1;
                }
        }
        r.h.assign(heights, heights + (size_t)N * N);
        for (int cj = 0; cj < r.cx; ++cj)
            for (int ci = 0; ci < r.cx; ++ci)
                if (dirty[(size_t)cj * r.cx + ci]) terr_fill_chunk(r, ci, cj);
        terr_upload_hmap(r, hj0, hj1);
        r.rev = rev;
    }
    if (r.splatRev != splatRev || !r.splat || resized) {
        if (splat) terr_upload_splat(r, splat);
        r.splatRev = splatRev;
    }
    r.layers = terr_layers_of(tex, wh);

    mat4f X = mat_from(xform);
    r.org = X[3].xyz;
    if (g_gi.following) {
        auto gr = g_bk.grass.find(id);       /* from the frame before */
        const BkGrass* grass = gr != g_bk.grass.end() && g_gi.frame - gr->second.lastFrame < 3 ? &gr->second : nullptr;
        uint64_t gk = grass ? grass->key : 0;
        if (!r.bounce || r.bounceGrass != gk || r.bounceRev != r.rev || r.bounceSplat != r.splatRev || resized) {
            r.bounce = terr_bounce_mesh(r, grass, tex, wh);
            r.bounceGrass = gk;
            r.bounceRev = r.rev;
            r.bounceSplat = r.splatRev;
        }
        bk_note(5, xform, float3{ 0.f, 0.f, -D }, float3{ W, std::max(H, 0.1f), 0.f }, 255, 255, 255, 255, true, float3{ 1.f }, r.bounce);
    }
    if (g_vtx.on && !g_vtx.terrain) g_vtx.terrain = terr_make_mat(true);
    const bool corners = g_vtx.on && g_vtx.terrain;
    MaterialInstance* mi = part_mi(corners ? g_vtx.terrain : g_terr.mat);
    if (corners) vtx_add(mi);
    A->mats.push_back(mi);
    mi->setParameter("splat", r.splat ? r.splat : A->white, A->sampSprite);
    /* the grass on it, from the frame before (scatter_draw comes after) */
    auto sc = A->scatter.find(id);
    const bool grassy = sc != A->scatter.end() && A->frameNo - sc->second.lastFrame < 3 && sc->second.lawn[1] > 0.f;
    mi->setParameter("lawnMask", grassy && sc->second.mask ? sc->second.mask : A->white, A->sampSprite);
    mi->setParameter("lawn", grassy ? float4{ sc->second.lawn[0], sc->second.lawn[1], sc->second.lawn[2], sc->second.lawn[3] } : float4{ 0.f });
    float on[5];   /* 0 drawn by the shader, 1 a picture, 2 a picture with relief */
    for (int l = 0; l < 5; ++l) on[l] = r.layers && r.layers->key.px[l] ? (r.layers->relief && r.layers->key.px[5 + l] ? 2.f : 1.f) : 0.f;
    Texture* lay = r.layers ? r.layers->color : terr_plain(g_terr.blank, { 255, 255, 255, 255 });
    Texture* rel = r.layers && r.layers->relief ? r.layers->relief : terr_plain(g_terr.flat, { 128, 128, 230, 255 });
    if (!lay || !rel) return;
    mi->setParameter("layers", lay, A->sampGround);
    mi->setParameter("relief", rel, A->sampGround);
    mi->setParameter("relOn", r.layers && r.layers->relief ? 1.f : 0.f);
    const bool cov = g_cover.tex && A->frameNo - g_cover.frame < 3;
    mi->setParameter("cover", cov ? g_cover.tex : A->white, A->sampSprite);
    mi->setParameter("coverA", float4{ g_cover.x0, g_cover.z0, 1.f / g_cover.size, 0.f });
    mi->setParameter("coverB", float4{ cov ? 0.5f / std::max(1u, (uint32_t)g_cover.tex->getWidth()) : 0.f, 0.f, 0.f, cov ? g_cover.unit : 0.f });
    mi->setParameter("coverC", float4{ g_cover.green, 0.f });
    mi->setParameter("coverD", float4{ g_cover.dry, 0.f });
    mi->setParameter("size", float4{ W, D, H, std::max(p[3], 0.1f) });
    mi->setParameter("texOn", float4{ on[0], on[1], on[2], on[3] });
    mi->setParameter("info", float4{ (float)N, on[4], p[4], 0.f });
    gi_bind(mi);
    mi->setParameter("contact", A->contactParam);
    cloud_bind(mi);

    /* one renderable per chunk, its detail from the camera's distance */
    float3 eye{ (float)A->eye.x, (float)A->eye.y, (float)A->eye.z };
    float3 o = X[3].xyz;
    float csx = W / r.cx, csz = D / r.cx;
    auto& em = utils::EntityManager::get();
    /* Out of view and too far to throw a shadow into it: not worth making.
       Large worlds have thousands of chunks, and most are behind the camera. */
    float4 pl[6];
    const Frustum fr = A->camera->getFrustum();
    for (int i = 0; i < 6; ++i) pl[i] = fr.getNormalizedPlane((Frustum::Plane)i);
    const float keep = std::max(4.f * std::clamp(A->shDist, 10.f, A->camFar), 2.f * std::max(csx, csz));
    for (int cj = 0; cj < r.cx; ++cj)
        for (int ci = 0; ci < r.cx; ++ci) {
            size_t k = (size_t)cj * r.cx + ci;
            VertexBuffer* vb = r.vbs[k];
            if (!vb) continue;
            float3 lo{ ci * csx, r.lo[k], -(cj + 1) * csz }, hi{ (ci + 1) * csx, r.hi[k] + 0.01f, -cj * csz };
            float3 c = o + (lo + hi) * 0.5f;
            float3 d = max(abs(eye - c) - (hi - lo) * 0.5f, float3{ 0.f });
            if (length(d) > keep) {
                const float rad = 0.5f * length(hi - lo);
                bool seen = true;
                for (const float4& q : pl) if (dot(q.xyz, c) + q.w > rad) { seen = false; break; }
                if (!seen) continue;
            }
            float dist = length(d) / std::max(csx, csz);
            int lod = dist < 1.0f ? 0 : dist < 2.5f ? 1 : dist < 5.0f ? 2 : 3;
            utils::Entity e = em.create();
            A->engine->getTransformManager().create(e, {}, X);
            RenderableManager::Builder(1)
                .boundingBox(Box().set(lo, hi))
                .material(0, mi)
                .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, vb, g_terr.ib[lod], 0, g_terr.count[lod])
                .culling(true)
                .castShadows(true)
                .receiveShadows(true)
                .priority(4)
                .layerMask(0xFF, (uint8_t)A->drawLayer)
                .build(*A->engine, e);
            A->scene->addEntity(e);
            if (A->giActive && A->giScene && (A->drawLayer & 1)) A->giScene->addEntity(e);
            track_entity(e);
        }
}
