/* Trees, bushes and ferns (fb_tree, fb_forest, fb_season). Included by
   filament_bridge.cpp inside its anonymous namespace, after
   filament_scatter.inl (SRand, kScatterNoise, build_package, add_instanced).

   Each species has kTreeVariants generated looks. A look is grown once from
   a seed as a skeleton of branches and leaf cards, then emitted twice: a
   full mesh (near) and a lighter one (middle distance). Far away it is a
   billboard: the full mesh drawn once on the CPU into two small textures.
   Bark and the leaves on each card are drawn by the fragment shader, so no
   image files are needed.

   One material draws all three, plus falling leaves. Instances come from a
   float texture of transforms (as rocks do); near / middle / far lists are
   rebuilt when the camera moves, and a tree crossing from one to the next
   dissolves between them. Wind uses the grass's gusts, so a gust crosses
   grass and trees together. The season (scene-wide) turns leaves, drops
   them and grows them back. */

constexpr int kTreeSpecies = 5;            /* oak, pine, birch, bush, fern */
constexpr int kTreeVariants = 4;
constexpr int kTreeFall = 10;              /* falling leaves per near tree */
constexpr int kImpW = 256, kImpH = 256;    /* billboard texture size */
constexpr int kTreeRow = 256;              /* instances per row of the data texture */

/* Species table: bark look, leaf card type, sway, sizes and LOD distances. */
struct TreeSpec {
    float barkType;    /* 0 oak, 1 pine, 2 birch, 3 shrub, 4 fern */
    float leafType;    /* card pattern: 0 oak, 1 needles, 2 fern, 3 birch, 5 bush */
    float stiff;       /* wind sway multiplier */
    float deciduous;   /* 1 drops its leaves in winter */
    float lod0, mid, lod1, lod2, fade;   /* near / middle / rough / billboard end, crossfade width */
};
const TreeSpec kTreeSpec[kTreeSpecies] = {
    { 0.f, 0.f, 0.8f, 1.f, 24.f, 90.f, 160.f, 1500.f, 6.f },
    { 1.f, 1.f, 1.0f, 0.f, 24.f, 90.f, 160.f, 1500.f, 6.f },
    { 2.f, 3.f, 1.3f, 1.f, 24.f, 90.f, 160.f, 1500.f, 6.f },
    { 3.f, 5.f, 0.7f, 1.f, 14.f, 50.f, 80.f, 260.f, 4.f },
    { 4.f, 2.f, 0.6f, 0.f, 14.f, 28.f, 55.f, 130.f, 4.f },
};

/* ---- shader ---------------------------------------------------------------- */

/* Needles (type 1) and fern fronds (type 2) are too fine for the leaf atlas
   and cheap to work out, so the shader draws them itself (cpu_leaf below is
   the same for the billboards). Returns how much of the pixel they cover:
   smooth at the edges, and the average once a needle is less than a pixel.
   stem: how much of that is stem. */
const char* kTreeThinGlsl =
    "float tH(float x) { return fract(sin(x * 12.9898) * 43758.5453); }"
    "float tAA(float d, float w) { return clamp(d / w + 0.5, 0.0, 1.0); }"
    "float tThin(vec2 uv, float type, float r, out float rnd, out float vein, out float stem) {"
    "  rnd = 0.5; vein = 0.5;"
    "  float px = max(2.0 * fwidth(uv.x), 1e-4); float py = max(fwidth(uv.y), 1e-4);"
    "  float x = uv.x * 2.0 - 1.0; float y = uv.y; float s = abs(x);"
    "  float c = 0.0;"
    "  if (type < 1.5) {"
    "    stem = tAA(0.035 - s, px) * tAA(min(y - 0.02, 0.98 - y), py);"
    "    float reach = 0.92 * (0.55 + 0.45 * sin(3.14159 * clamp(y, 0.0, 1.0)));"
    "    float w = 30.0 * (py + 0.45 * px); float far = smoothstep(0.5, 1.4, w);"
    "    float best = 0.0;"
    "    for (int k = 0; k < 2; ++k) {"
    "      float fk = float(k);"
    "      float yy = y - s * (0.45 - 0.22 * fk) + fk * 0.017;"
    "      float j = floor(yy * 30.0); float f = fract(yy * 30.0);"
    /* needles too fine to see still stand in tufts */
    "      float tuft = mix(tAA(0.3 - abs(fract(yy * 11.0 + fk * 0.5) - 0.5), w * 0.37), 0.6, smoothstep(0.7, 1.6, w * 0.37));"
    "      float rk = reach * (1.0 - 0.18 * fk) * (1.0 - 0.4 * far * tH(j * 2.3 + sign(x) * 9.0 + r * 5.0 + fk));"
    "      float ck = tAA(0.17 - abs(f - 0.5), w) * step(0.1, tH(j * 1.7 + sign(x) * 50.0 + r * 9.0 + fk * 13.0));"
    "      ck = mix(ck, (0.8 - 0.35 * (s / rk) * (s / rk)) * mix(1.0, tuft, smoothstep(0.1, 0.4, s / rk)), far) * tAA(rk - s, px);"
    "      if (ck > best) { best = ck; rnd = tH(j * 3.3 + r * 5.0 + fk * 7.0); vein = min(s / rk, 1.0); }"
    "      c = 1.0 - (1.0 - c) * (1.0 - ck);"
    "    }"
    "    return max(c, stem);"
    "  }"
    "  stem = tAA(0.03 * (1.0 - 0.7 * y) - s, px) * tAA(0.97 - y, py);"
    "  float env = pow(sin(3.14159 * clamp(y * 1.05, 0.0, 1.0)), 0.7);"
    "  float sx = s / max(env, 1e-3);"
    "  if (sx < 1.0 && y > 0.06) {"
    "    float yy = y * 18.0 - sx * 1.2;"
    "    float hw = 0.40 * pow(1.0 - sx, 0.5);"
    "    float w = 18.0 * py + 1.2 * px / max(env, 0.1); float far = smoothstep(0.5, 1.2, w);"
    "    c = mix(tAA(hw - abs(fract(yy) - 0.5), w), min(2.4 * hw, 1.0), far);"
    "    rnd = tH(floor(yy) * 2.1 + r * 7.0); vein = sx;"
    "  }"
    "  return max(c, stem);"
    "}";

/* Season: s 0 spring, 0.25 summer, 0.5 autumn, 0.75 winter (wraps). */
const char* kTreeColorGlsl =
    "float tAutumn(float s) { return smoothstep(0.38, 0.52, s) * (1.0 - smoothstep(0.85, 0.95, s)); }"
    "float tDrop(float s) { return smoothstep(0.52, 0.72, s) * (1.0 - smoothstep(0.88, 1.0, s)); }"
    "float tSpring(float s) { return max(1.0 - smoothstep(0.06, 0.2, s), smoothstep(0.9, 1.0, s)); }"
    /* far: 1 when leaves are smaller than a pixel and share one average color */
    "vec3 tLeafColor(float pal, float s, float rnd, float vein, float irand, float far) {"
    "  vec3 a = vec3(0.045, 0.10, 0.025); vec3 b = vec3(0.12, 0.20, 0.05);"
    "  if (pal > 0.5 && pal < 1.5) { a = vec3(0.022, 0.055, 0.03); b = vec3(0.05, 0.10, 0.045); }"
    "  else if (pal > 1.5 && pal < 2.5) { a = vec3(0.07, 0.15, 0.03); b = vec3(0.17, 0.27, 0.06); }"
    "  else if (pal > 2.5 && pal < 3.5) { a = vec3(0.09, 0.15, 0.04); b = vec3(0.20, 0.27, 0.07); }"
    "  else if (pal > 4.5) { a = vec3(0.04, 0.09, 0.025); b = vec3(0.10, 0.18, 0.045); }"
    "  float v = mix(fract(rnd * 7.31 + irand * 3.7), 0.35 + 0.3 * irand, far);"
    "  vec3 c = mix(a, b, v);"
    "  if (pal > 0.5 && pal < 1.5) {"
    /* evergreen needles: a little duller in winter */
    "    float w = smoothstep(0.6, 0.75, s) * (1.0 - smoothstep(0.92, 1.0, s));"
    "    return mix(c, c * vec3(0.85, 0.8, 0.75), w) * (0.75 + 0.25 * vein);"
    "  }"
    "  c = mix(c, c * vec3(1.35, 1.35, 0.8) + vec3(0.03, 0.04, 0.0), tSpring(s) * 0.8);"
    "  float turn = clamp(tAutumn(s) * 1.6 - mix(fract(rnd * 3.17 + irand * 0.9), 0.5, far) * 0.6, 0.0, 1.0);"
    "  float pick = mix(fract(rnd * 5.71 + irand * 2.3), fract(irand * 2.3 + 0.4), far);"
    "  vec3 au = pick < 0.3 ? vec3(0.55, 0.36, 0.04) : (pick < 0.6 ? vec3(0.62, 0.20, 0.03)"
    "          : (pick < 0.82 ? vec3(0.42, 0.06, 0.025) : vec3(0.24, 0.13, 0.05)));"
    "  if (pal > 1.5 && pal < 2.5) au = pick < 0.75 ? vec3(0.36, 0.22, 0.06) : vec3(0.20, 0.12, 0.05);"
    "  if (pal > 2.5 && pal < 3.5) au = pick < 0.8 ? vec3(0.62, 0.45, 0.05) : vec3(0.5, 0.28, 0.04);"
    "  c = mix(c, au, turn);"
    "  return c * (0.82 + 0.18 * vein);"
    "}"
    /* Bark: colour, a height for the bump, and roughness. u goes round, v
       along, both in about bark-sized steps. */
    "vec3 tBark(float type, vec2 uv, float hy, out float hgt, out float rough) {"
    "  rough = 0.9;"
    "  if (type < 0.5 || type > 2.5) {"
    "    float n = sNoise2(vec2(uv.x * 0.7, uv.y * 0.35));"
    "    float r = abs(fract(uv.x + n * 0.8 + sNoise2(uv * vec2(0.35, 1.2)) * 0.3) - 0.5) * 2.0;"
    "    float plates = smoothstep(0.3, 0.7, sNoise2(uv * vec2(1.6, 2.4)));"
    "    float bands = smoothstep(0.55, 0.75, sNoise2(vec2(uv.x * 2.5, uv.y * 5.0)));"
    "    hgt = (1.0 - pow(r, 0.45)) * (0.55 + 0.45 * plates) * (1.0 - 0.6 * bands * (1.0 - r));"
    "    hgt += 0.12 * (sNoise2(uv * vec2(9.0, 7.0)) - 0.5) * hgt;"
    "    hgt = clamp(hgt, 0.0, 1.0);"
    "    float tint = sNoise2(uv * 0.4 + 5.0);"
    "    vec3 hi = mix(vec3(0.17, 0.145, 0.12), vec3(0.23, 0.21, 0.18), tint);"
    "    vec3 c = mix(vec3(0.03, 0.025, 0.02), hi, smoothstep(-0.05, 0.5, hgt));"
    "    float lich = smoothstep(0.6, 0.78, sNoise2(uv * 0.9 + 11.0));"
    "    c = mix(c, vec3(0.20, 0.21, 0.16), lich * 0.55 * smoothstep(0.3, 0.8, hgt));"
    "    float moss = (1.0 - smoothstep(0.02, 0.22, hy)) * smoothstep(0.35, 0.65, sNoise2(uv * 0.6 + 2.0));"
    "    c = mix(c, vec3(0.05, 0.08, 0.02), moss * 0.8);"
    "    if (type > 2.5) { c = mix(vec3(0.05, 0.045, 0.035), vec3(0.13, 0.11, 0.085), hgt); hgt *= 0.4; }"
    "    if (type > 3.5) { c = vec3(0.06, 0.09, 0.03); hgt = 0.0; }"
    "    return c;"
    "  }"
    "  if (type < 1.5) {"
    /* pine: plates split by dark cracks, smoother and more orange high up */
    "    vec2 g = vec2(uv.x * 0.8, uv.y * 1.4);"
    "    vec2 ci = floor(g); vec2 cf = fract(g);"
    "    float dmin = 2.0;"
    "    for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {"
    "      vec2 o = vec2(float(i), float(j));"
    "      vec2 pt = o + vec2(sHash2(ci + o), sHash2(ci + o + 7.3)) * 0.8 + 0.1;"
    "      dmin = min(dmin, length(pt - cf));"
    "    }"
    "    float crack = smoothstep(0.06, 0.32, 0.55 - dmin * 0.5 + sNoise2(g * 3.0) * 0.12);"
    "    float flake = 0.15 * sNoise2(g * 7.0);"
    "    hgt = clamp(crack * (0.85 + flake), 0.0, 1.0);"
    "    vec3 plate = mix(vec3(0.12, 0.085, 0.065), vec3(0.19, 0.14, 0.105), sNoise2(g * 1.3));"
    "    plate = mix(plate, vec3(0.16, 0.16, 0.15), smoothstep(0.55, 0.8, sNoise2(g * 0.7 + 4.0)) * 0.5);"
    "    vec3 c = mix(vec3(0.016, 0.011, 0.008), plate, crack);"
    "    c = mix(c, vec3(0.30, 0.14, 0.07) * mix(0.6, 1.0, crack), smoothstep(0.55, 0.85, hy) * 0.75);"
    "    return c;"
    "  }"
    /* birch: white with dark dashes, darker and fissured near the ground */
    "  float dash = smoothstep(0.72, 0.8, sNoise2(vec2(uv.x * 1.6, uv.y * 16.0)))"
    "             * smoothstep(0.3, 0.6, sNoise2(vec2(uv.x * 4.0, uv.y * 2.0)));"
    "  float blot = smoothstep(0.66, 0.78, sNoise2(uv * vec2(1.2, 0.8) + 3.0));"
    "  float base = 1.0 - smoothstep(0.02, 0.16, hy);"
    "  float fis = abs(fract(uv.x * 1.5 + sNoise2(uv * vec2(0.5, 1.5)) * 0.5) - 0.5) * 2.0;"
    "  vec3 c = vec3(0.52, 0.50, 0.46) * (0.9 + 0.1 * sNoise2(uv * 3.0));"
    "  c = mix(c, vec3(0.03, 0.03, 0.028), max(dash, blot * 0.85));"
    "  c = mix(c, mix(vec3(0.02), vec3(0.15, 0.14, 0.12), fis), base * 0.85);"
    "  hgt = 0.5 - dash * 0.4 - base * (1.0 - fis) * 0.5;"
    "  rough = 0.75;"
    "  return c;"
    "}";

/* pre: writes depth and nothing else, with the same shapes. Leaves lie many
   layers deep and each costs a soft shadow lookup, so near trees are drawn
   this way first and then only what is in front gets lit. */
Material* make_tree_mat(bool pre) {
    std::string v = std::string(kScatterNoise) +
        "void materialVertex(inout MaterialVertexInputs material) {"
        "  vec3 P = getPosition().xyz;"
        "  vec4 c0 = getCustom0(); vec4 c1 = getCustom1();"
        "  vec2 uv = mesh_uv0.xy;"
        /* inst.z: 1 draws for the eye alone, 2 for everything but the eye
           (shadow maps, reflections), told apart by where the view stands and
           looks: the sun's maps say they stand where the eye does */
        "  if (materialParams.inst.z > 0.5) {"
        "    highp vec3 eyeW = (getWorldFromModelMatrix() * vec4(materialParams.cam.xyz, 1.0)).xyz;"
        "    bool eye = distance(eyeW, getWorldCameraPosition()) < 0.002 + 1e-5 * length(eyeW)"
        "            && distance(getWorldFromViewMatrix()[2].xyz, vec3(materialParams.fade.zw, materialParams.inst.w)) < 0.0005;"
        "    if (eye == (materialParams.inst.z > 1.5)) {"
        "      material.worldPosition = vec4(0.0, 0.0, 0.0, 1.0);"
        "      material.tv0 = vec4(0.0); material.tv1 = vec4(0.0); material.tv2 = vec4(0.0);"
        "      return;"
        "    }"
        "  }"
        + std::string(pre ? "" :
        /* near trees for the eye: make_tree_mat(true) drew their depth */
        "\n#if defined(VARIANT_DEPTH)\n"
        "  if (materialParams.inst.z > 0.5 && materialParams.inst.z < 1.5) {"
        "    material.worldPosition = vec4(0.0, 0.0, 0.0, 1.0);"
        "    material.tv0 = vec4(0.0); material.tv1 = vec4(0.0); material.tv2 = vec4(0.0);"
        "    return;"
        "  }"
        "\n#endif\n") +
        "  int ii = getInstanceIndex() + int(materialParams.inst.x);"
        "  ivec2 ib = ivec2((ii % " + std::to_string(kTreeRow) + ") * 4, ii / " + std::to_string(kTreeRow) + ");"
        "  vec4 ra = texelFetch(materialParams_data, ib, 0);"
        "  vec4 rb = texelFetch(materialParams_data, ib + ivec2(1, 0), 0);"
        "  vec4 rc = texelFetch(materialParams_data, ib + ivec2(2, 0), 0);"
        "  vec4 rd = texelFetch(materialParams_data, ib + ivec2(3, 0), 0);"
        "  mat3 M = mat3(ra.x, rb.x, rc.x, ra.y, rb.y, rc.y, ra.z, rb.z, rc.z);"
        "  vec3 o = vec3(ra.w, rb.w, rc.w);"
        "  float irand = rd.x; float sc = rd.y;"
        "  float H = materialParams.shape.x * sc;"
        "  vec3 cam = materialParams.cam.xyz; float tm = materialParams.cam.w;"
        "  float mode = materialParams.inst.y;"
        /* Fade between near / middle / far: a band, crossfaded by coverage. */
        "  float wv = 1.0;"
        "  if (materialParams.band.w > 0.5) wv = materialParams.fade.x;"
        "  else {"
        "    float d = length(cam - (o + vec3(0.0, 0.5 * H, 0.0)));"
        "    float fw = materialParams.band.z; float lo = materialParams.band.x;"
        "    float up = clamp((materialParams.band.y + 0.5 * fw - d) / fw, 0.0, 1.0);"
        "    float dn = lo > 0.0 ? clamp((d - (lo - 0.5 * fw)) / fw, 0.0, 1.0) : 1.0;"
        "    wv = min(up, dn);"
        "  }"
        /* the new one comes in first and then the old one goes, so nothing
           shows through halfway */
        "  wv = min(2.0 * wv, 1.0);"
        /* Wind: the grass's gusts, rolling across the ground. */
        "  vec2 wd = materialParams.wind.xy; float ws = materialParams.wind.z;"
        "  vec3 wdir = vec3(wd.x, 0.0, wd.y);"
        "  float ph = dot(o.xz, wd) * 0.3 - materialParams.wind.w;"
        "  float gust = 0.5 + 0.5 * sin(ph) * (0.6 + 0.4 * sin(ph * 0.43 + 2.1));"
        "  float stiff = materialParams.treeKind.z;"
        "  mat3 NM = getWorldFromModelNormalMatrix();"
        "  mat3 iNM = inverse(NM);"
        "  vec3 lp; vec3 nl;"
        "  float kindV = c0.w; float lr = c1.x; float ao = c1.y; float ltype = c1.z; float barkK = c1.w;"
        "  vec2 tuv = uv;"
        "  if (mode < 0.5) {"
        "    lp = M * P + o;"
        "    nl = normalize(M * (iNM * material.worldNormal));"
        "    float h2 = c0.x; float bw = c0.y; float bph = c0.z;"
        "    vec3 side = vec3(-wd.y, 0.0, wd.x);"
        "    float sway = ws * (0.25 + 0.75 * gust) + 0.02;"
        "    vec3 disp = wdir * (sway * h2 * H * 0.05 * stiff);"
        "    disp += side * (sin(tm * 1.1 + irand * 6.28) * ws * h2 * H * 0.008 * stiff);"
        "    float bwob = sin(tm * (1.6 + bph * 1.3) + bph * 6.2832 + irand * 3.0);"
        "    disp += (wdir * (0.18 * gust + 0.1 * bwob) + vec3(0.0, 0.08 * bwob, 0.0)) * bw * sc * (ws * 1.2 + 0.05);"
        "    if (kindV > 0.5) {"
        "      float fl = sin(tm * (6.0 + 4.0 * fract(bph * 7.3)) + bph * 40.0 + lr * 25.0 + irand * 9.0);"
        "      disp += nl * fl * (0.01 + 0.05 * ws) * sc * (0.5 + gust);"
        "    }"
        "    lp += disp;"
        "\n#if defined(HAS_ATTRIBUTE_TANGENTS) && defined(MATERIAL_NEEDS_TBN)\n"
        "    vertex_worldTangent.xyz = NM * (M * (iNM * vertex_worldTangent.xyz));\n"
        "#endif\n"
        "  } else if (mode < 1.5) {"
        /* billboard: turns about its up axis to face the camera */
        "    vec3 f = cam - o; f.y = 0.0;"
        "    f = length(f) > 1e-4 ? normalize(f) : vec3(0.0, 0.0, 1.0);"
        "    vec3 rt = vec3(f.z, 0.0, -f.x);"
        "    float W = 2.0 * materialParams.shape.y * sc;"
        "    lp = o + rt * ((P.x - 0.5) * W) + vec3(0.0, P.y * H, 0.0);"
        "    lp += wdir * (ws * (0.3 + 0.7 * gust) * P.y * P.y * H * 0.035 * stiff);"
        "    nl = f;"
        "\n#if defined(HAS_ATTRIBUTE_TANGENTS) && defined(MATERIAL_NEEDS_TBN)\n"
        "    vertex_worldTangent.xyz = NM * rt;\n"
        "#endif\n"
        "    tuv = vec2(P.x, 1.0 - P.y);"   /* row 0 of the picture is the treetop */
        "  } else {"
        /* a falling leaf: let go from the crown, drifts down with the wind */
        "    float k = c0.x;"
        "    float hs = fract(sin(k * 12.9898 + irand * 78.233) * 43758.5453);"
        "    float hs2 = fract(hs * 7.13 + 0.37); float hs3 = fract(hs * 13.7 + irand * 3.1);"
        "    float T = 6.0 + 6.0 * hs;"
        "    float life = fract(tm / T + hs2);"
        "    float on = step(hs3, materialParams.season.z);"
        "    float cy = materialParams.shape.z * sc; float cr = materialParams.shape.w * sc;"
        "    vec3 rdir = normalize(vec3(fract(hs * 31.1) - 0.5, fract(hs * 17.3) - 0.5, fract(hs * 23.9) - 0.5) + 1e-3);"
        "    vec3 st = o + vec3(0.0, cy, 0.0) + rdir * cr * 0.85 * sqrt(fract(hs * 5.7));"
        "    float fallY = max(st.y - o.y, 0.1);"
        "    float th = life * T;"
        "    vec3 pos = st - vec3(0.0, fallY * life, 0.0) + wdir * ((ws * 1.5 + 0.1) * fallY * life * 0.7)"
        "             + vec3(cos(th * 2.0 + hs * 6.3), 0.0, sin(th * 2.0 + hs * 6.3)) * 0.25 * sc;"
        "    float sz = 0.16 * sc * on * smoothstep(0.0, 0.04, life) * (1.0 - smoothstep(0.9, 1.0, life));"
        "    float an = tm * (2.0 + 3.0 * hs) + hs * 6.28;"
        "    vec3 a1 = normalize(vec3(cos(an), 0.5 * sin(an * 1.3), sin(an)));"
        "    vec3 a2 = normalize(cross(a1, vec3(sin(an * 0.7), 1.0, cos(an * 0.9))));"
        "    lp = pos + a1 * (c0.y * sz) + a2 * (c0.z * sz);"
        "    nl = normalize(cross(a1, a2)); if (nl.y < 0.0) nl = -nl;"
        "    kindV = 1.0; lr = hs; ltype = 4.0; ao = 1.0;"
        "    tuv = vec2(c0.y, c0.z) * 0.5 + 0.5;"
        "  }"
        "  material.worldNormal = normalize(NM * nl);"
        "  material.worldPosition = getWorldFromModelMatrix() * vec4(lp, 1.0);"
        "  material.tv0 = vec4(tuv, kindV, lr);"
        "  material.tv1 = vec4(ao, ltype, wv, 0.0);"
        "  material.tv2 = vec4(barkK, irand, P.y / max(materialParams.shape.x, 0.01), mode);"
        "}";
    std::string f = std::string(kScatterNoise) + (pre ? "" : kCloudShader) + kTreeThinGlsl + kTreeColorGlsl +
        "void material(inout MaterialInputs material) {"
        "  float mode = variable_tv2.w;"
        /* cov: how much of the pixel this covers. It goes out as alpha, which
           MSAA turns into samples, so cut-out leaves get smooth edges. */
        "  float cov = variable_tv1.z;"
        "  if (cov <= 0.0) discard;"
        "  vec2 fuv = fwidth(variable_tv0.xy);"
        "  float s = materialParams.season.x;"
        "  float decid = materialParams.treeKind.w;"
        "  float drop = max(tDrop(s) * decid, 1.0 - materialParams.season.w);"
        "  float pal = materialParams.treeKind.y;"
        "  float irand = variable_tv2.y;"
        "  vec3 col; float ao = variable_tv1.x; float rough = 0.6; float leafy = 1.0;"
        "  if (mode > 0.5 && mode < 1.5) {"
        /* billboard texel: kind, leaf number, shade, cover; normal; bark behind */
        "    vec4 a = texture(materialParams_imp0, variable_tv0.xy);"
        "    vec4 b = texture(materialParams_imp1, variable_tv0.xy);"
        "    float tx = max(fuv.x, fuv.y) * 256.0;"
        "    float c0 = mix(clamp((a.a - 0.5) / max(fwidth(a.a), 0.02) + 0.5, 0.0, 1.0), min(a.a * 1.15, 1.0), smoothstep(0.7, 1.6, tx));"
        "    cov *= c0;"
        "    if (cov < 0.1) discard;"
        /* the picture's up is the other way here, as above */
        "    vec3 n = vec3(b.x * 2.0 - 1.0, 1.0 - b.y * 2.0, 0.0);"
        "    n.z = sqrt(max(1.0 - dot(n.xy, n.xy), 0.05));"
        "    bool leaf = a.b > 0.5;"
        "    if (leaf && a.r < drop) {"
        "      if (b.z < 0.5) discard;"
        "      leaf = false; n = vec3(0.0, 0.0, 1.0);"
        "    }"
        "    material.normal = normalize(n);"
        "    prepareMaterial(material);"
        "    ao = a.g;"
        "    if (leaf) col = tLeafColor(pal, s, a.r, 0.7, irand, smoothstep(0.3, 1.5, tx));"
        "    else { float hg; float rr; col = tBark(materialParams.treeKind.x, vec2(irand * 9.0, 0.0), 0.5, hg, rr) * 0.9; leafy = 0.0; rough = 0.9; }"
        "  } else if (variable_tv0.z < 0.5) {"
        /* bark, with a bump from its pattern */
        "    vec2 buv = vec2(variable_tv0.x * variable_tv2.x, variable_tv0.y * 2.2);"
        "    float h0; float h1; float h2; float rr;"
        "    vec3 c = tBark(materialParams.treeKind.x, buv, variable_tv2.z, h0, rr);"
        "    float px = max(length(fwidth(buv)), 1e-4);"
        "    float bk = 14.0 * (1.0 - smoothstep(0.25, 1.2, px));"
        "    if (bk > 0.0) {"
        "      float r2;"
        "      tBark(materialParams.treeKind.x, buv + vec2(0.03, 0.0), variable_tv2.z, h1, r2);"
        "      tBark(materialParams.treeKind.x, buv + vec2(0.0, 0.03), variable_tv2.z, h2, r2);"
        "      material.normal = normalize(vec3((h0 - h2) * bk, (h0 - h1) * bk, 1.0));"
        "    } else material.normal = vec3(0.0, 0.0, 1.0);"
        "    prepareMaterial(material);"
        "    col = c; rough = rr; leafy = 0.0;"
        "    ao *= mix(0.35, 1.0, smoothstep(0.0, 0.5, h0));"
        "  } else {"
        /* the leaf shapes come from the atlas: type is the row, the card's
           number picks one of 16 columns */
        "    float rnd; float vein; float twig; float cv;"
        "    float ty = variable_tv1.y;"
        /* how small a leaf (about a fifth of its card) is on the screen */
        "    float far = smoothstep(0.05, 0.25, max(fuv.x, fuv.y));"
        /* the filter mixes the numbers of leaves side by side, and a number in
           between is some third leaf's shade: speckles, long before the
           leaves are a pixel small */
        "    float farC = smoothstep(0.012, 0.055, max(fuv.x, fuv.y));"
        "    if (ty > 0.5 && ty < 2.5) {"
        "      far = smoothstep(0.012, 0.05, max(fuv.x, fuv.y));"
        "      cv = tThin(variable_tv0.xy, ty, variable_tv0.w, rnd, vein, twig);"
        "    } else {"
        "      float lv = floor(clamp(variable_tv0.w, 0.0, 0.999) * 16.0);"
        "      vec2 luv = (vec2(lv, ty) + clamp(variable_tv0.xy, 0.004, 0.996)) / vec2(16.0, 6.0);"
        "      vec4 lt = texture(materialParams_leaf, luv);"
        "      rnd = lt.g; vein = lt.b;"
        "      twig = lt.a - lt.r;"
        "      if (mode < 1.5 && rnd < drop) lt.a = twig;"
        "      cv = mix(clamp((lt.a - 0.5) / max(fwidth(lt.a), 0.02) + 0.5, 0.0, 1.0), min(lt.a * 1.1, 1.0), far);"
        "    }"
        "    twig = clamp(twig / max(cv, 1e-3), 0.0, 1.0);"
        "    if (mode < 1.5 && ty > 0.5 && ty < 2.5 && rnd < drop) { cv *= twig; twig = 1.0; }"
        "    cov *= cv;"
        "    if (cov < 0.1) discard;"
        "    prepareMaterial(material);"
        "    vec3 tc = ty > 1.5 && ty < 2.5 ? vec3(0.05, 0.08, 0.025) : vec3(0.06, 0.04, 0.025);"
        "    if (ty < 1.5 && ty > 0.5) tc = mix(tc, vec3(0.035, 0.06, 0.035), far * 0.8);"
        "    col = mix(tLeafColor(mode > 1.5 ? 0.0 : pal, mode > 1.5 ? max(s, 0.5) : s, rnd, mix(smoothstep(0.0, 0.25, vein), 0.8, farC), irand, farC), tc, twig * (1.0 - 0.5 * farC));"
        "    leafy = 1.0 - 0.7 * twig;"
        "  }"
        /* snow settles on whatever faces up */
        "  float snow = materialParams.season.y * smoothstep(0.35, 0.85, shading_normal.y);"
        "  col = mix(col, vec3(0.8, 0.82, 0.85), snow);"
        "  col = esWeatherFlat(col, shading_normal);"
        "  float cs = 1.0; if (ES_CLOUDS) cs = esCloudShadow();"
        "  vec3 wt = esWaterFlat(shading_normal);"
        /* Filament sharpens alpha by its slope: this scale around the mask
           threshold keeps cov as it is */
        "  material.baseColor = vec4(col * (0.5 + 0.5 * cs) * wt, 0.1 + (cov - 0.5) * 0.0015);"
        "  material.roughness = mix(rough, 0.8, snow);"
        "  material.ambientOcclusion = ao;"
        "  material.thickness = mix(1.0, 0.4, leafy);"
        "  material.subsurfacePower = 5.0;"
        "  material.subsurfaceColor = col * vec3(0.9, 1.1, 0.45) * leafy * (1.0 - snow) * cs * wt;"
        "}";
    if (pre) {
        /* the same code up to where the cover is known */
        auto swap = [&](const std::string& a, const std::string& to) {
            for (size_t i = 0; (i = f.find(a, i)) != std::string::npos; i += to.size()) f.replace(i, a.size(), to);
        };
        f = f.substr(0, f.find("  float snow = materialParams")) + "}";
        swap("material.normal = ", "vec3 unused = ");
        swap("prepareMaterial(material);", "prepareMaterial(material); material.baseColor = vec4(0.0, 0.0, 0.0, 0.1 + (cov - 0.5) * 0.0015); return;");
    }
    filamat::MaterialBuilder b;
    b.name(pre ? "EyescireTreeDepth" : "EyescireTree")
        .shading(pre ? Shading::UNLIT : Shading::SUBSURFACE)
        /* no colorWrite(false): with it NVIDIA drops the smooth edges, and the
           lit trees cover the black */
        .blending(BlendingMode::MASKED)
        .maskThreshold(0.1f)
        .culling(backend::CullingMode::NONE)
        .doubleSided(false)   /* leaves keep their outward normal on both faces */
        .depthWrite(true)
        .depthCulling(true)
        .vertexDomain(VertexDomain::OBJECT)
        .instanced(true)
        .platform(kMatPlatform)
        .shadowFarAttenuation(true)   /* shadows fade out before the shadow distance */
        .targetApi(filamat::MaterialBuilder::TargetApi::OPENGL)
        .optimization(kMatOptimize)
        .require(VertexAttribute::TANGENTS)
        .require(VertexAttribute::UV0)
        .require(VertexAttribute::CUSTOM0)
        .require(VertexAttribute::CUSTOM1)
        .variable(filamat::MaterialBuilder::Variable::CUSTOM0, "tv0")
        .variable(filamat::MaterialBuilder::Variable::CUSTOM1, "tv1")
        .variable(filamat::MaterialBuilder::Variable::CUSTOM2, "tv2")
        .parameter("data", backend::SamplerType::SAMPLER_2D, backend::SamplerFormat::FLOAT,
                   filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("imp0", backend::SamplerType::SAMPLER_2D)
        .parameter("imp1", backend::SamplerType::SAMPLER_2D)
        .parameter("leaf", backend::SamplerType::SAMPLER_2D)
        .parameter("inst", backend::UniformType::FLOAT4)
        .parameter("cam", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("wind", backend::UniformType::FLOAT4)
        .parameter("band", backend::UniformType::FLOAT4)
        .parameter("fade", backend::UniformType::FLOAT4)
        .parameter("season", backend::UniformType::FLOAT4)
        .parameter("shape", backend::UniformType::FLOAT4)
        .parameter("treeKind", backend::UniformType::FLOAT4);
    if (!pre) b.parameter("cloudA", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cloudB", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("cloudN", backend::SamplerType::SAMPLER_2D)
        .parameter("water", 20, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("waterT", backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("wthr", 4, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("rainOcc", backend::SamplerType::SAMPLER_2D);
    b.materialVertex(v.c_str()).material(f.c_str());
    if (!pre) cloud_parts(b);
    return build_package(b, pre ? "EyescireTreeDepth" : "EyescireTree");
}

/* ---- CPU side of the leaf shapes (for the billboards) ---------------------- */

float th1(float x) { float v = std::sin(x * 12.9898f) * 43758.5453f; return v - std::floor(v); }
float fractf(float x) { return x - std::floor(x); }

/* The leaf shapes on a card (drop 0). The shader reads them from the leaf
   atlas this draws. vein: 0 at the midrib .. 1 at the edge. */
float cpu_leaf(float u, float v, float type, float r, float& rnd, float* vein = nullptr) {
    rnd = 0.f;
    if (vein) *vein = 1.f;
    if (type > 4.5f || type < 0.5f || (type > 2.5f && type < 3.5f)) {
        float px = u * 2.f - 1.f, py = v * 2.f - 1.f;
        float nL = 11.f, len = 0.62f, wid = 0.42f, lobe = 0.35f;
        if (type > 2.5f && type < 3.5f) { nL = 12.f; len = 0.46f; wid = 0.55f; lobe = 0.f; }
        if (type > 4.5f) { nL = 11.f; len = 0.52f; wid = 0.46f; lobe = 0.f; }
        float hit = 0.f;
        for (int k = 0; k < (int)nL; ++k) {
            float fk = (float)k;
            float lr = th1(r * 31.f + fk * 7.7f);
            float hk = th1(r * 17.f + fk * 3.1f);
            float a = fk * 2.39996f + r * 6.2832f;
            float dx = std::cos(a), dy = std::sin(a);
            float L = len * (0.75f + 0.35f * hk);
            float off = 0.04f + 0.12f * th1(r * 5.3f + fk * 1.9f); float qx0 = px - dx * off, qy0 = py - dy * off;
            float qx = qx0 * dx + qy0 * dy, qy = -qx0 * dy + qy0 * dx;
            float t = qx / L;
            if (t <= 0.f || t >= 1.f) continue;
            float hw = wid * L * std::pow(std::sin(3.14159f * std::pow(t, 0.85f)), 0.9f);
            hw *= 1.f + lobe * (std::abs(std::sin(t * 14.137f)) - 0.5f);
            if (type > 2.5f && type < 3.5f) hw *= 1.f + 0.08f * std::sin(t * 40.f);
            if (std::abs(qy) < hw) { hit = 1.f; rnd = lr; if (vein) *vein = std::abs(qy) / std::max(hw, 1e-4f); }
        }
        return hit;
    }
    if (type < 1.5f) {
        float x = u * 2.f - 1.f, y = v, s = std::abs(x);
        if (s < 0.035f && y > 0.02f && y < 0.98f) { rnd = 0.5f; return 2.f; }
        float reach = 0.92f * (0.55f + 0.45f * std::sin(3.14159f * std::clamp(y, 0.f, 1.f)));
        float sg = x > 0.f ? 1.f : (x < 0.f ? -1.f : 0.f);
        if (s < 0.03f || s > reach) return 0.f;
        for (int k = 0; k < 2; ++k) {
            float fk = (float)k;
            float yy = y - s * (0.45f - 0.22f * fk) + fk * 0.017f;
            float j = std::floor(yy * 30.f), f = fractf(yy * 30.f);
            float rk = reach * (1.f - 0.18f * fk);
            if (s < rk && std::abs(f - 0.5f) < 0.17f && th1(j * 1.7f + sg * 50.f + r * 9.f + fk * 13.f) > 0.1f) {
                rnd = th1(j * 3.3f + r * 5.f + fk * 7.f);
                if (vein) *vein = s / rk;
                return 1.f;
            }
        }
        return 0.f;
    }
    if (type < 2.5f) {
        float x = u * 2.f - 1.f, y = v, s = std::abs(x);
        if (s < 0.03f * (1.f - 0.7f * y) && y < 0.97f) { rnd = 0.5f; return 2.f; }
        if (y < 0.06f) return 0.f;
        float env = std::pow(std::sin(3.14159f * std::clamp(y * 1.05f, 0.f, 1.f)), 0.7f);
        float sx = s / std::max(env, 1e-3f);
        if (sx >= 1.f) return 0.f;
        float yy = y * 18.f - sx * 1.2f;
        float f = fractf(yy);
        float hw = 0.40f * std::sqrt(1.f - sx);
        if (std::abs(f - 0.5f) < hw) { rnd = th1(std::floor(yy) * 2.1f + r * 7.f); if (vein) *vein = sx; return 1.f; }
        return 0.f;
    }
    /* type 4: one loose leaf */
    float px = u * 2.f - 1.f, py = v * 2.f - 1.f;
    float t = (py + 1.f) * 0.5f;
    float hw = 0.45f * std::sin(3.14159f * std::pow(std::clamp(t, 0.f, 1.f), 0.85f));
    if (std::abs(px) < hw) { rnd = r; if (vein) *vein = std::abs(px) / std::max(hw, 1e-4f); return 1.f; }
    return 0.f;
}

/* ---- growing a tree --------------------------------------------------------- */

struct TreeBranch {
    std::vector<float3> pts;
    std::vector<float> rad;
    int level = 0;
    float phase = 0.f;
    float bw0 = 0.f, bw1 = 0.f;   /* branch sway weight at its base and tip */
    float barkK = 6.f;            /* bark ridges around it */
};
struct TreeCard {
    float3 c, along, nrm;          /* centre, leaf direction (card's v), face */
    float w = 1.f, h = 1.f;
    float type = 0.f, rnd = 0.f;
    float bw = 0.f, phase = 0.f;
    bool fromBase = false;         /* card starts at c (needles), not centred */
    std::vector<float3> ribbon;    /* fern frond: points along it (overrides the quad) */
    std::vector<float3> ribSide;
};
struct TreeSkel {
    std::vector<TreeBranch> br;
    std::vector<TreeCard> cards;
    float H = 1.f;
};

struct TreeVtx { float p[3]; float q[4]; float uv[2]; float c0[4]; float c1[4]; };
struct TreeCpuMesh {
    std::vector<TreeVtx> v;
    std::vector<float3> n;          /* plain normals, for the billboard drawer */
    std::vector<uint32_t> ix;
};

float3 any_perp(float3 d) {
    float3 a = std::abs(d.y) < 0.9f ? float3{ 0, 1, 0 } : float3{ 1, 0, 0 };
    return normalize(cross(d, a));
}

/* Turns d away from itself by `ang` radians, around `azi` round it. */
float3 tilt(float3 d, float ang, float azi) {
    float3 p = any_perp(d);
    float3 q = cross(d, p);
    float3 side = p * std::cos(azi) + q * std::sin(azi);
    return normalize(d * std::cos(ang) + side * std::sin(ang));
}

struct Grow {
    SRand& rng;
    TreeSkel& sk;
    float rf(float a, float b) { return a + (b - a) * rng.f(); }

    /* A bending polyline from p along d. */
    TreeBranch& branch(float3 p, float3 d, float len, float r0, float r1, int steps, float curv, float trop,
                       int level, float phase, float bw0, float bw1) {
        TreeBranch b;
        b.level = level;
        b.phase = phase;
        b.bw0 = bw0;
        b.bw1 = bw1;
        b.barkK = std::max(3.f, std::round(6.2832f * r0 / 0.11f));
        b.pts.push_back(p);
        b.rad.push_back(r0);
        for (int i = 1; i <= steps; ++i) {
            float3 j{ rf(-1, 1), rf(-1, 1), rf(-1, 1) };
            d = normalize(d + j * curv + float3{ 0, trop, 0 });
            p = p + d * (len / steps);
            b.pts.push_back(p);
            float t = (float)i / steps;
            b.rad.push_back(r0 + (r1 - r0) * t);
        }
        sk.br.push_back(b);
        return sk.br.back();
    }
    static float3 at(const TreeBranch& b, float t, float* r = nullptr, float3* dir = nullptr) {
        float x = std::clamp(t, 0.f, 1.f) * (b.pts.size() - 1);
        int i = std::min((int)x, (int)b.pts.size() - 2);
        float f = x - i;
        if (r) *r = b.rad[i] + (b.rad[i + 1] - b.rad[i]) * f;
        if (dir) *dir = normalize(b.pts[i + 1] - b.pts[i]);
        return b.pts[i] + (b.pts[i + 1] - b.pts[i]) * f;
    }
    /* Broadleaf cards along the end of a twig. */
    void leaves(const TreeBranch& b, int n, float size, float type, float t0, float upBias) {
        for (int k = 0; k < n; ++k) {
            float t = t0 + (1.f - t0) * (n > 1 ? (float)k / (n - 1) : 1.f);
            float3 dir;
            float3 p = at(b, t, nullptr, &dir);
            TreeCard c;
            c.along = tilt(dir, rf(0.3f, 1.1f), rf(0, 6.2832f));
            float3 nr{ rf(-1, 1), rf(-0.2f, 1) + upBias, rf(-1, 1) };
            nr = nr - c.along * dot(nr, c.along);
            if (length(nr) < 1e-3f) nr = any_perp(c.along);
            c.nrm = normalize(nr);
            c.c = p + c.along * (size * 0.25f);
            c.w = c.h = size * rf(0.8f, 1.2f);
            c.type = type;
            c.rnd = rng.f();
            c.bw = b.bw1;
            c.phase = b.phase;
            sk.cards.push_back(c);
        }
    }
};

void grow_oak(Grow& g, TreeSkel& sk) {
    sk.H = 9.f;
    float3 lean{ g.rf(-0.08f, 0.08f), 1.f, g.rf(-0.08f, 0.08f) };
    TreeBranch trunk = g.branch({ 0, 0, 0 }, normalize(lean), g.rf(5.2f, 6.0f), 0.52f, 0.24f, 9, 0.07f, 0.02f, 0, 0.f, 0.f, 0.f);
    int limbs = 8 + (int)(g.rng.f() * 3);
    float azi = g.rf(0, 6.2832f);
    for (int i = 0; i < limbs; ++i) {
        float t = 0.36f + 0.6f * (i + g.rf(0.f, 0.6f)) / limbs;
        azi += 2.39996f + g.rf(-0.3f, 0.3f);
        float r; float3 d;
        float3 p = Grow::at(trunk, t, &r, &d);
        float3 dir = tilt(d, g.rf(0.7f, 1.2f), azi);
        float len = g.rf(3.6f, 4.6f) * (1.f - 0.5f * (t - 0.36f));
        float ph = g.rng.f();
        TreeBranch limb = g.branch(p, dir, len, r * 0.7f, 0.06f, 7, 0.17f, 0.06f, 1, ph, 0.f, 0.4f);
        int subs = 5 + (int)(g.rng.f() * 3);
        float az2 = g.rf(0, 6.2832f);
        for (int k = 0; k < subs; ++k) {
            float t2 = 0.25f + 0.75f * (k + g.rf(0.f, 0.7f)) / subs;
            az2 += 2.39996f;
            float r2; float3 d2;
            float3 p2 = Grow::at(limb, t2, &r2, &d2);
            float3 dir2 = tilt(d2, g.rf(0.5f, 0.95f), az2);
            float bwb = 0.4f * t2;
            TreeBranch sub = g.branch(p2, dir2, len * g.rf(0.42f, 0.55f), r2 * 0.66f, 0.025f, 5, 0.24f, 0.04f, 2,
                                      ph + g.rf(0.f, 0.15f), bwb, bwb + 0.35f);
            int tw = 4 + (int)(g.rng.f() * 2);
            for (int m = 0; m < tw; ++m) {
                float t3 = 0.3f + 0.7f * (m + g.rng.f() * 0.6f) / tw;
                float r3; float3 d3;
                float3 p3 = Grow::at(sub, t3, &r3, &d3);
                float3 dir3 = tilt(d3, g.rf(0.45f, 0.9f), g.rf(0, 6.2832f));
                float b3 = sub.bw0 + (sub.bw1 - sub.bw0) * t3;
                TreeBranch tw3 = g.branch(p3, dir3, g.rf(0.5f, 0.8f), std::max(r3 * 0.6f, 0.016f), 0.009f, 2, 0.3f, 0.05f, 3,
                                          sub.phase, b3, std::min(b3 + 0.3f, 1.f));
                g.leaves(tw3, 9, 0.85f, 0.f, 0.05f, 0.4f);
            }
            g.leaves(sub, 6, 0.8f, 0.f, 0.45f, 0.4f);
        }
    }
    /* the top of the trunk carries leaves too */
    TreeBranch top = sk.br[0];
    g.leaves(top, 8, 0.85f, 0.f, 0.75f, 0.6f);
}

void grow_pine(Grow& g, TreeSkel& sk) {
    sk.H = 13.f;
    float len = g.rf(12.2f, 13.2f);
    TreeBranch trunk = g.branch({ 0, 0, 0 }, normalize(float3{ g.rf(-0.03f, 0.03f), 1.f, g.rf(-0.03f, 0.03f) }),
                                len, 0.4f, 0.05f, 14, 0.015f, 0.01f, 0, 0.f, 0.f, 0.f);
    float y0 = g.rf(2.0f, 2.6f);
    float azi = g.rf(0, 6.2832f);
    auto needles = [&](const TreeBranch& b, float t0, float size) {
        float bl = 0.f;
        for (size_t i = 1; i < b.pts.size(); ++i) bl += length(b.pts[i] - b.pts[i - 1]);
        int n = std::max(1, (int)std::round(bl * (1.f - t0) / (size * 0.28f)));
        for (int k = 0; k < n; ++k) {
            float t = t0 + (1.f - t0) * (k + 0.5f) / n;
            float3 d;
            float3 p = Grow::at(b, t, nullptr, &d);
            for (int c2 = 0; c2 < 2; ++c2) {
                TreeCard c;
                c.along = normalize(d + float3{ g.rf(-0.15f, 0.15f), g.rf(-0.05f, 0.2f), g.rf(-0.15f, 0.15f) });
                float3 up{ 0, 1, 0 };
                float3 side = normalize(cross(c.along, up) + float3{ 1e-4f, 0, 0 });
                float rot = (c2 == 0 ? 0.f : 1.15f) + g.rf(-0.3f, 0.3f);
                float3 nr = normalize(up * std::cos(rot) + side * std::sin(rot));
                nr = normalize(nr - c.along * dot(nr, c.along));
                c.nrm = nr;
                c.c = p - c.along * (size * 0.1f);
                c.w = size * 0.75f;
                c.h = size;
                c.fromBase = true;
                c.type = 1.f;
                c.rnd = g.rng.f();
                c.bw = b.bw0 + (b.bw1 - b.bw0) * t;
                c.phase = b.phase;
                sk.cards.push_back(c);
            }
        }
    };
    for (float y = y0; y < len - 0.5f; y += g.rf(0.5f, 0.75f)) {
        float t = y / len;
        int n = 4 + (int)(g.rng.f() * 2);
        azi += 2.39996f;
        for (int i = 0; i < n; ++i) {
            float a = azi + 6.2832f * i / n + g.rf(-0.3f, 0.3f);
            float r; float3 d;
            float3 p = Grow::at(trunk, t, &r, &d);
            float up = 0.25f + 0.55f * t;   /* low branches go out, high ones up */
            float3 dir = normalize(float3{ std::cos(a), up * g.rf(0.8f, 1.2f), std::sin(a) });
            float bl = 3.2f * std::pow(1.f - t, 0.85f) + 0.35f;
            float ph = g.rng.f();
            TreeBranch b = g.branch(p, dir, bl, std::max(r * 0.36f, 0.035f), 0.012f, 5, 0.08f, -0.06f - 0.06f * (1.f - t), 1,
                                    ph, 0.f, 0.6f);
            int tw = std::max(2, (int)(bl * 2.8f));
            for (int k = 0; k < tw; ++k) {
                float t2 = 0.2f + 0.8f * (k + 0.5f) / tw;
                float r2; float3 d2;
                float3 p2 = Grow::at(b, t2, &r2, &d2);
                float3 side = normalize(cross(d2, float3{ 0, 1, 0 }) + float3{ 1e-4f, 0, 0 });
                float s = (k & 1) ? 1.f : -1.f;
                float3 dir2 = normalize(d2 * 0.8f + side * s * 0.75f + float3{ 0, -0.05f, 0 });
                float b2 = 0.6f * t2;
                TreeBranch sub = g.branch(p2, dir2, std::min(bl * 0.38f, 1.0f) * g.rf(0.7f, 1.1f), std::max(r2 * 0.5f, 0.01f), 0.006f,
                                          2, 0.08f, -0.08f, 2, ph, b2, std::min(b2 + 0.35f, 1.f));
                needles(sub, 0.f, 0.78f);
            }
            needles(b, 0.3f, 0.8f);
        }
    }
    /* a tuft at the top */
    TreeBranch topB = sk.br[0];
    needles(topB, 0.9f, 0.7f);
}

void grow_birch(Grow& g, TreeSkel& sk) {
    sk.H = 11.f;
    float len = g.rf(10.f, 11.f);
    TreeBranch trunk = g.branch({ 0, 0, 0 }, normalize(float3{ g.rf(-0.06f, 0.06f), 1.f, g.rf(-0.06f, 0.06f) }),
                                len, 0.28f, 0.06f, 12, 0.05f, 0.01f, 0, 0.f, 0.f, 0.f);
    int n = 18 + (int)(g.rng.f() * 6);
    float azi = g.rf(0, 6.2832f);
    for (int i = 0; i < n; ++i) {
        float t = 0.3f + 0.66f * (i + g.rf(0.f, 0.7f)) / n;
        azi += 2.39996f + g.rf(-0.3f, 0.3f);
        float r; float3 d;
        float3 p = Grow::at(trunk, t, &r, &d);
        float3 dir = tilt(d, g.rf(0.5f, 0.8f), azi);
        float bl = 2.7f * (1.f - 0.6f * (t - 0.3f)) + 0.3f;
        float ph = g.rng.f();
        TreeBranch b = g.branch(p, dir, bl, r * 0.45f, 0.02f, 6, 0.14f, 0.0f, 1, ph, 0.f, 0.5f);
        int subs = 5 + (int)(g.rng.f() * 3);
        for (int k = 0; k < subs; ++k) {
            float t2 = 0.25f + 0.75f * (k + g.rf(0.f, 0.7f)) / subs;
            float r2; float3 d2;
            float3 p2 = Grow::at(b, t2, &r2, &d2);
            float3 dir2 = tilt(d2, g.rf(0.35f, 0.75f), g.rf(0, 6.2832f));
            float b2 = 0.5f * t2;
            /* thin twigs that hang */
            TreeBranch sub = g.branch(p2, dir2, bl * g.rf(0.45f, 0.65f), std::max(r2 * 0.5f, 0.01f), 0.006f, 4, 0.12f, -0.22f, 2,
                                      ph, b2, std::min(b2 + 0.45f, 1.f));
            g.leaves(sub, 15, 0.68f, 3.f, 0.08f, 0.2f);
        }
        g.leaves(b, 6, 0.6f, 3.f, 0.55f, 0.2f);
    }
    TreeBranch topB = sk.br[0];
    g.leaves(topB, 7, 0.65f, 3.f, 0.75f, 0.4f);
}

void grow_bush(Grow& g, TreeSkel& sk) {
    sk.H = 1.5f;
    int stems = 9 + (int)(g.rng.f() * 4);
    for (int i = 0; i < stems; ++i) {
        float a = 6.2832f * i / stems + g.rf(-0.4f, 0.4f);
        float3 base{ std::cos(a) * g.rf(0.f, 0.15f), 0, std::sin(a) * g.rf(0.f, 0.15f) };
        float3 dir = normalize(float3{ std::cos(a) * g.rf(0.35f, 0.9f), 1.f, std::sin(a) * g.rf(0.35f, 0.9f) });
        float ph = g.rng.f();
        TreeBranch s = g.branch(base, dir, g.rf(1.1f, 1.6f), 0.05f, 0.01f, 4, 0.25f, 0.f, 1, ph, 0.f, 0.6f);
        int tw = 5 + (int)(g.rng.f() * 2);
        for (int k = 0; k < tw; ++k) {
            float t = 0.25f + 0.75f * (k + 0.5f) / tw;
            float r; float3 d;
            float3 p = Grow::at(s, t, &r, &d);
            float3 dir2 = tilt(d, g.rf(0.5f, 1.0f), g.rf(0, 6.2832f));
            float b2 = 0.6f * t;
            TreeBranch twg = g.branch(p, dir2, g.rf(0.4f, 0.6f), std::max(r * 0.6f, 0.008f), 0.005f, 2, 0.3f, 0.02f, 2,
                                      ph, b2, std::min(b2 + 0.4f, 1.f));
            g.leaves(twg, 7, 0.42f, 5.f, 0.05f, 0.5f);
        }
        g.leaves(s, 4, 0.45f, 5.f, 0.7f, 0.6f);
    }
}

void grow_fern(Grow& g, TreeSkel& sk) {
    sk.H = 0.8f;
    int n = 10 + (int)(g.rng.f() * 5);
    for (int i = 0; i < n; ++i) {
        float a = 6.2832f * i / n + g.rf(-0.25f, 0.25f);
        float pitch = g.rf(0.9f, 1.25f);   /* from flat, radians */
        float L = g.rf(0.85f, 1.15f);
        float w = g.rf(0.26f, 0.34f);
        float3 out{ std::cos(a), 0, std::sin(a) };
        float3 side{ -std::sin(a), 0, std::cos(a) };
        TreeCard c;
        c.type = 2.f;
        c.rnd = g.rng.f();
        c.bw = 0.9f;
        c.phase = g.rng.f();
        float3 p{ out.x * 0.04f, 0.02f, out.z * 0.04f };
        float twist = g.rf(-0.3f, 0.3f);
        for (int k = 0; k <= 8; ++k) {
            float s = (float)k / 8;
            float pt = pitch - s * g.rf(1.4f, 1.8f);
            float3 d = normalize(out * std::cos(pt) + float3{ 0, std::sin(pt), 0 });
            float3 sd = normalize(side * std::cos(twist * s) + float3{ 0, std::sin(twist * s), 0 });
            c.ribbon.push_back(p);
            c.ribSide.push_back(sd * (w * 0.5f));
            p = p + d * (L / 8);
        }
        c.c = c.ribbon[0];
        c.along = out;
        c.nrm = { 0, 1, 0 };
        sk.cards.push_back(c);
    }
}

/* The generator works at a small size; trees are then scaled up to their
   natural height next to a 2-unit character (see kTreeNatH in engine.cpp). */
const float kTreeGrowScale[kTreeSpecies] = { 1.8f, 1.8f, 1.8f, 1.6f, 1.75f };

void scale_skel(TreeSkel& sk, float f) {
    for (TreeBranch& b : sk.br) {
        for (float3& p : b.pts) p = p * f;
        for (float& r : b.rad) r *= f;
    }
    for (TreeCard& c : sk.cards) {
        c.c = c.c * f;
        c.w *= f;
        c.h *= f;
        for (float3& p : c.ribbon) p = p * f;
        for (float3& p : c.ribSide) p = p * f;
    }
    sk.H *= f;
}

TreeSkel grow_tree(int sp, int variant) {
    SRand rng(9001u + (uint32_t)sp * 131u + (uint32_t)variant * 7919u);
    TreeSkel sk;
    Grow g{ rng, sk };
    switch (sp) {
    case 0: grow_oak(g, sk); break;
    case 1: grow_pine(g, sk); break;
    case 2: grow_birch(g, sk); break;
    case 3: grow_bush(g, sk); break;
    default: grow_fern(g, sk); break;
    }
    scale_skel(sk, kTreeGrowScale[std::clamp(sp, 0, kTreeSpecies - 1)]);
    return sk;
}

/* Turns a skeleton into a mesh. lod 1: fewer sides, no thin twigs, half the
   leaf cards drawn bigger. */
TreeCpuMesh emit_tree(const TreeSkel& sk, int lod, float3& crownC, float& crownR) {
    TreeCpuMesh m;
    /* crown: the middle of the leaves and how far most of them reach */
    float3 cs{ 0, 0, 0 };
    int cn = 0;
    for (const TreeCard& c : sk.cards) { cs = cs + c.c; ++cn; }
    crownC = cn ? cs / (float)cn : float3{ 0, sk.H * 0.6f, 0 };
    std::vector<float> ds;
    for (const TreeCard& c : sk.cards) ds.push_back(length(c.c - crownC));
    std::sort(ds.begin(), ds.end());
    crownR = ds.empty() ? sk.H * 0.3f : std::max(ds[(size_t)(ds.size() * 0.85f)], 0.2f);
    auto aoAt = [&](float3 p, bool leaf) {
        float d = length(p - crownC) / crownR;
        float a = leaf ? 0.3f + 0.7f * std::pow(std::clamp((d - 0.1f) / 0.95f, 0.f, 1.f), 0.8f)
                       : 0.6f + 0.4f * std::clamp((d - 0.3f) / 0.8f, 0.f, 1.f);
        a *= 0.82f + 0.18f * std::clamp(p.y / sk.H, 0.f, 1.f);
        return a;
    };
    auto put = [&](float3 p, float3 n, float3 t, float u, float v, float bw, float ph, float kind,
                   float lr, float ao, float type, float barkK) {
        TreeVtx x;
        x.p[0] = p.x; x.p[1] = p.y; x.p[2] = p.z;
        float3 b = cross(n, t);
        quatf q = mat3f::packTangentFrame(mat3f{ t, b, n });
        x.q[0] = q.x; x.q[1] = q.y; x.q[2] = q.z; x.q[3] = q.w;
        x.uv[0] = u; x.uv[1] = v;
        float h = std::clamp(p.y / sk.H, 0.f, 1.f);
        x.c0[0] = h * h; x.c0[1] = bw; x.c0[2] = ph; x.c0[3] = kind;
        x.c1[0] = lr; x.c1[1] = ao; x.c1[2] = type; x.c1[3] = barkK;
        m.v.push_back(x);
        m.n.push_back(n);
        return (uint32_t)(m.v.size() - 1);
    };
    for (const TreeBranch& b : sk.br) {
        if (lod == 1 && b.level >= 3) continue;
        if (lod == 2 && b.level >= 2) continue;
        int sides = b.level == 0 ? 20 : (b.level == 1 ? 11 : (b.level == 2 ? 6 : 4));
        if (lod == 1) sides = std::max(3, sides / 2 + 1);
        if (lod == 2) sides = b.level == 0 ? 6 : 3;
        if (b.rad[0] < 0.03f) sides = std::min(sides, 4);
        /* the trunk and limbs get rings between the skeleton's points (a
           smooth curve through them), so their lumps and bends read */
        int sub = lod == 0 ? (b.level == 0 ? 4 : (b.level == 1 ? 2 : 1)) : 1;
        std::vector<float3> P;
        std::vector<float> RR;
        size_t n0 = b.pts.size();
        for (size_t i = 0; i + 1 < n0; ++i) {
            float3 p0 = b.pts[i > 0 ? i - 1 : 0], p1 = b.pts[i], p2 = b.pts[i + 1], p3 = b.pts[std::min(i + 2, n0 - 1)];
            for (int k = 0; k < sub; ++k) {
                float t = (float)k / sub, t2 = t * t, t3 = t2 * t;
                P.push_back((p1 * 2.f + (p2 - p0) * t + (p0 * 2.f - p1 * 5.f + p2 * 4.f - p3) * t2 +
                             (p1 * 3.f - p0 - p2 * 3.f + p3) * t3) * 0.5f);
                RR.push_back(b.rad[i] + (b.rad[i + 1] - b.rad[i]) * t);
            }
        }
        P.push_back(b.pts.back());
        RR.push_back(b.rad.back());
        size_t np = P.size();
        float r0 = b.rad[0];
        /* this branch's own lumps: a few waves round and along it */
        float ph1 = b.phase * 6.2832f, ph2 = b.phase * 17.3f, ph3 = b.phase * 31.7f;
        float lumpy = b.level == 0 ? 1.f : (b.level == 1 ? 0.7f : 0.f);
        float3 T0 = normalize(P[1] - P[0]);
        float3 N = any_perp(T0);
        float vlen = 0.f;
        std::vector<uint32_t> rings;
        for (size_t i = 0; i < np; ++i) {
            float3 T = i + 1 < np ? normalize(P[i + 1] - P[i]) : normalize(P[i] - P[i - 1]);
            if (i > 0) {
                vlen += length(P[i] - P[i - 1]);
                N = normalize(N - T * dot(N, T));   /* parallel transport */
            }
            float3 B = cross(T, N);
            float t = (float)i / (np - 1);
            float bw = b.bw0 + (b.bw1 - b.bw0) * t;
            rings.push_back((uint32_t)m.v.size());
            float hv = vlen / std::max(r0, 0.05f);   /* along, in radii */
            for (int s = 0; s <= sides; ++s) {
                float a = 6.2832f * s / sides;
                float3 n = N * std::cos(a) + B * std::sin(a);
                float r = RR[i];
                if (lumpy > 0.f) {
                    float w = 0.045f * std::sin(a * 3.f + hv * 0.35f + ph1)
                            + 0.03f * std::sin(a * 5.f - hv * 0.6f + ph2)
                            + 0.02f * std::sin(a * 8.f + hv * 1.1f + ph3);
                    r *= 1.f + w * lumpy;
                }
                if (b.level == 0 && P[i].y < r0 * 5.f) {
                    /* roots flare out at the ground, as buttresses */
                    float fl = std::exp(-P[i].y / (r0 * 1.1f));
                    float but = std::pow(std::max(0.f, std::sin(a * 2.5f + ph1)), 3.f);
                    r *= 1.f + fl * (0.45f + 0.9f * but);
                }
                if (b.level >= 1) {
                    /* a collar where it leaves its parent */
                    r *= 1.f + 0.45f * std::exp(-vlen / (r0 * 1.6f));
                }
                put(P[i] + n * r, n, T, (float)s / sides, vlen, bw, b.phase, 0.f, 0.f, aoAt(P[i], false), 0.f, b.barkK);
            }
        }
        for (size_t i = 0; i + 1 < np; ++i)
            for (int s = 0; s < sides; ++s) {
                uint32_t a = rings[i] + s, c = rings[i + 1] + s;
                m.ix.insert(m.ix.end(), { a, a + 1, c, a + 1, c + 1, c });
            }
    }
    /* outer leaves first: the ones behind them are then skipped by the depth
       test, and there are many layers of them */
    std::vector<int> order(sk.cards.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = (int)i;
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return length(sk.cards[(size_t)a].c - crownC) > length(sk.cards[(size_t)b].c - crownC); });
    int idx = 0;
    for (int ci : order) {
        const TreeCard& c = sk.cards[(size_t)ci];
        bool keep = lod == 0 || idx % (lod == 1 ? 2 : 5) == 0;
        ++idx;
        if (!keep) continue;
        float grow = lod == 1 ? 1.35f : (lod == 2 ? (c.fromBase ? 1.4f : 2.f) : 1.f);
        float growW = lod == 2 ? (c.fromBase ? 2.8f : 2.1f) : grow;
        if (!c.ribbon.empty()) {
            size_t n = c.ribbon.size();
            uint32_t first = (uint32_t)m.v.size();
            for (size_t k = 0; k < n; ++k) {
                float3 p = c.ribbon[k];
                float3 sd = c.ribSide[k];
                float3 d = k + 1 < n ? c.ribbon[k + 1] - p : p - c.ribbon[k - 1];
                float3 nr = normalize(cross(sd, d));
                if (nr.y < 0.f) nr = -nr;
                float3 nl = normalize(nr + float3{ 0, 0.6f, 0 });
                float3 t = normalize(sd);
                float v = (float)k / (n - 1);
                float bw = c.bw * v;
                put(p - sd, nl, t, 0.f, v, bw, c.phase, 1.f, c.rnd, 0.7f + 0.3f * v, c.type, 0.f);
                put(p + sd, nl, t, 1.f, v, bw, c.phase, 1.f, c.rnd, 0.7f + 0.3f * v, c.type, 0.f);
            }
            for (size_t k = 0; k + 1 < n; ++k) {
                uint32_t a = first + (uint32_t)(k * 2);
                m.ix.insert(m.ix.end(), { a, a + 1, a + 2, a + 1, a + 3, a + 2 });
            }
            continue;
        }
        float3 side = normalize(cross(c.nrm, c.along));
        float w = c.w * growW * 0.5f, h = c.h * grow;
        float3 base = c.fromBase ? c.c : c.c - c.along * (h * 0.5f);
        /* lighting normal: mostly away from the middle of the crown */
        float3 outw = c.c - crownC + float3{ 0, crownR * 0.3f, 0 };
        float3 fn = c.nrm.y < 0.f ? -c.nrm : c.nrm;
        float3 nl = normalize(fn * 0.4f + normalize(outw + float3{ 0, 1e-4f, 0 }) * 0.6f);
        float ao = aoAt(c.c, true);
        uint32_t a0 = put(base - side * w, nl, side, 0.f, 0.f, c.bw, c.phase, 1.f, c.rnd, ao, c.type, 0.f);
        put(base + side * w, nl, side, 1.f, 0.f, c.bw, c.phase, 1.f, c.rnd, ao, c.type, 0.f);
        put(base + side * w + c.along * h, nl, side, 1.f, 1.f, c.bw, c.phase, 1.f, c.rnd, ao, c.type, 0.f);
        put(base - side * w + c.along * h, nl, side, 0.f, 1.f, c.bw, c.phase, 1.f, c.rnd, ao, c.type, 0.f);
        m.ix.insert(m.ix.end(), { a0, a0 + 1, a0 + 2, a0, a0 + 2, a0 + 3 });
    }
    return m;
}

bool upload_tree_mesh(GpuMesh& g, const std::vector<TreeVtx>& vs, const std::vector<uint32_t>& ix) {
    if (vs.empty() || ix.empty()) return false;
    auto* vheap = new std::vector<unsigned char>((const unsigned char*)vs.data(),
                                                 (const unsigned char*)vs.data() + vs.size() * sizeof(TreeVtx));
    VertexBuffer* vb = VertexBuffer::Builder()
        .vertexCount((uint32_t)vs.size())
        .bufferCount(1)
        .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, sizeof(TreeVtx))
        .attribute(VertexAttribute::TANGENTS, 0, VertexBuffer::AttributeType::FLOAT4, 12, sizeof(TreeVtx))
        .attribute(VertexAttribute::UV0, 0, VertexBuffer::AttributeType::FLOAT2, 28, sizeof(TreeVtx))
        .attribute(VertexAttribute::CUSTOM0, 0, VertexBuffer::AttributeType::FLOAT4, 36, sizeof(TreeVtx))
        .attribute(VertexAttribute::CUSTOM1, 0, VertexBuffer::AttributeType::FLOAT4, 52, sizeof(TreeVtx))
        .build(*A->engine);
    if (!vb) { delete vheap; return false; }
    vb->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(vheap->data(), vheap->size(), free_buf, vheap));
    auto* iheap = new std::vector<unsigned char>((const unsigned char*)ix.data(), (const unsigned char*)ix.data() + ix.size() * 4);
    IndexBuffer* ib = IndexBuffer::Builder().indexCount((uint32_t)ix.size()).bufferType(IndexBuffer::IndexType::UINT).build(*A->engine);
    if (!ib) { delete iheap; A->engine->destroy(vb); return false; }
    ib->setBuffer(*A->engine, IndexBuffer::BufferDescriptor(iheap->data(), iheap->size(), free_buf, iheap));
    g.vb = vb;
    g.ib = ib;
    g.count = (uint32_t)ix.size();
    return true;
}

/* ---- billboards ------------------------------------------------------------- */

/* Draws the mesh as seen from +z (orthographic) into two RGBA8 images with
   mip levels: (leaf number, shade, is leaf, cover) and (normal x, normal y,
   bark behind, -). Each texel takes four samples. */
void draw_impostor(const TreeCpuMesh& m, float R, float H, std::vector<std::vector<uint8_t>>& lv0,
                   std::vector<std::vector<uint8_t>>& lv1) {
    const int W = kImpW, Hh = kImpH, S = 2;
    const int SW = W * S, SH = Hh * S;
    struct Smp { float z = -1e9f, zb = -1e9f; float lr = 0, ao = 1, leaf = 0, nx = 0, ny = 0; };
    std::vector<Smp> sm((size_t)SW * SH);
    auto toX = [&](float x) { return (x + R) / (2.f * R) * SW; };
    auto toY = [&](float y) { return (1.f - y / H) * SH; };
    for (size_t t = 0; t + 2 < m.ix.size(); t += 3) {
        const TreeVtx* V[3] = { &m.v[m.ix[t]], &m.v[m.ix[t + 1]], &m.v[m.ix[t + 2]] };
        const float3* N[3] = { &m.n[m.ix[t]], &m.n[m.ix[t + 1]], &m.n[m.ix[t + 2]] };
        float sx[3], sy[3];
        for (int k = 0; k < 3; ++k) { sx[k] = toX(V[k]->p[0]); sy[k] = toY(V[k]->p[1]); }
        float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
        if (std::abs(area) < 1e-6f) continue;
        int x0 = std::max(0, (int)std::floor(std::min({ sx[0], sx[1], sx[2] })));
        int x1 = std::min(SW - 1, (int)std::ceil(std::max({ sx[0], sx[1], sx[2] })));
        int y0 = std::max(0, (int)std::floor(std::min({ sy[0], sy[1], sy[2] })));
        int y1 = std::min(SH - 1, (int)std::ceil(std::max({ sy[0], sy[1], sy[2] })));
        const bool triLeaf = V[0]->c0[3] > 0.5f;
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                float px = x + 0.5f, py = y + 0.5f;
                float w0 = ((sx[1] - px) * (sy[2] - py) - (sx[2] - px) * (sy[1] - py)) / area;
                float w1 = ((sx[2] - px) * (sy[0] - py) - (sx[0] - px) * (sy[2] - py)) / area;
                float w2 = 1.f - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                float z = w0 * V[0]->p[2] + w1 * V[1]->p[2] + w2 * V[2]->p[2];
                Smp& s = sm[(size_t)y * SW + x];
                /* behind both what is drawn and the nearest bark: nothing here
                   can change, so skip the costly leaf shape */
                if (z <= s.z && z <= s.zb) continue;
                float lr = 0.f;
                bool leaf = triLeaf;
                if (leaf) {
                    float u = w0 * V[0]->uv[0] + w1 * V[1]->uv[0] + w2 * V[2]->uv[0];
                    float v = w0 * V[0]->uv[1] + w1 * V[1]->uv[1] + w2 * V[2]->uv[1];
                    float hit = cpu_leaf(u, v, V[0]->c1[2], V[0]->c1[0], lr);
                    if (hit < 0.5f) continue;
                    if (hit > 1.5f) { leaf = false; lr = 0.f; }   /* a stem in the card counts as bark */
                }
                if (!leaf && z > s.zb) s.zb = z;
                if (z <= s.z) continue;
                s.z = z;
                s.leaf = leaf ? 1.f : 0.f;
                s.lr = lr;
                s.ao = w0 * V[0]->c1[1] + w1 * V[1]->c1[1] + w2 * V[2]->c1[1];
                float3 n = normalize(*N[0] * w0 + *N[1] * w1 + *N[2] * w2);
                s.nx = n.x; s.ny = n.y;
            }
    }
    /* level 0 from the samples */
    std::vector<float> L0((size_t)W * Hh * 8, 0.f);   /* lr ao leaf cover nx ny bark - */
    for (int y = 0; y < Hh; ++y)
        for (int x = 0; x < W; ++x) {
            float acc[8] = {};
            int cov = 0, bark = 0;
            for (int j = 0; j < S; ++j)
                for (int i = 0; i < S; ++i) {
                    const Smp& s = sm[(size_t)(y * S + j) * SW + (x * S + i)];
                    if (s.zb > -1e8f) ++bark;
                    if (s.z < -1e8f) continue;
                    ++cov;
                    acc[0] += s.lr; acc[1] += s.ao; acc[2] += s.leaf; acc[4] += s.nx; acc[5] += s.ny;
                }
            float* o = &L0[((size_t)y * W + x) * 8];
            if (cov) { o[0] = acc[0] / cov; o[1] = acc[1] / cov; o[2] = acc[2] / cov; o[4] = acc[4] / cov; o[5] = acc[5] / cov; }
            o[3] = (float)cov / (S * S);
            o[6] = (float)bark / (S * S);
        }
    /* spread colour into empty texels so filtering does not pull in black */
    for (int pass = 0; pass < 3; ++pass) {
        std::vector<float> next = L0;
        for (int y = 0; y < Hh; ++y)
            for (int x = 0; x < W; ++x) {
                float* o = &next[((size_t)y * W + x) * 8];
                if (L0[((size_t)y * W + x) * 8 + 3] > 0.f) continue;
                float acc[8] = {}; int k = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        int X = x + dx, Y = y + dy;
                        if (X < 0 || Y < 0 || X >= W || Y >= Hh) continue;
                        const float* q = &L0[((size_t)Y * W + X) * 8];
                        if (q[3] <= 0.f && q[7] <= 0.f) continue;
                        for (int c = 0; c < 6; ++c) if (c != 3) acc[c] += q[c];
                        ++k;
                    }
                if (k) { for (int c = 0; c < 6; ++c) if (c != 3) o[c] = acc[c] / k; o[7] = 1.f; }
            }
        L0.swap(next);
    }
    /* mips: average what is covered; cover grows a little each level so a
       far tree does not thin out under the alpha test */
    std::vector<std::vector<float>> lv{ L0 };
    int w = W, h = Hh;
    while (w > 1 || h > 1) {
        int nw = std::max(1, w / 2), nh = std::max(1, h / 2);
        const std::vector<float>& src = lv.back();
        std::vector<float> dst((size_t)nw * nh * 8, 0.f);
        for (int y = 0; y < nh; ++y)
            for (int x = 0; x < nw; ++x) {
                float acc[8] = {}; float wsum = 0; float cov = 0, bark = 0;
                for (int j = 0; j < 2; ++j)
                    for (int i = 0; i < 2; ++i) {
                        int X = std::min(x * 2 + i, w - 1), Y = std::min(y * 2 + j, h - 1);
                        const float* q = &src[((size_t)Y * w + X) * 8];
                        float wt = q[3] + 0.01f;
                        for (int c = 0; c < 6; ++c) if (c != 3) acc[c] += q[c] * wt;
                        wsum += wt; cov += q[3]; bark += q[6];
                    }
                float* o = &dst[((size_t)y * nw + x) * 8];
                for (int c = 0; c < 6; ++c) if (c != 3) o[c] = acc[c] / wsum;
                o[3] = std::min(1.f, cov / 4.f * 1.3f);
                o[6] = std::min(1.f, bark / 4.f * 1.3f);
            }
        lv.push_back(std::move(dst));
        w = nw; h = nh;
    }
    lv0.clear(); lv1.clear();
    w = W; h = Hh;
    for (const std::vector<float>& L : lv) {
        std::vector<uint8_t> a((size_t)w * h * 4), b((size_t)w * h * 4);
        auto u8 = [](float x) { return (uint8_t)std::lround(std::clamp(x, 0.f, 1.f) * 255.f); };
        for (size_t i = 0; i < (size_t)w * h; ++i) {
            const float* q = &L[i * 8];
            a[i * 4 + 0] = u8(q[0]); a[i * 4 + 1] = u8(q[1]); a[i * 4 + 2] = u8(q[2]); a[i * 4 + 3] = u8(q[3]);
            b[i * 4 + 0] = u8(q[4] * 0.5f + 0.5f); b[i * 4 + 1] = u8(q[5] * 0.5f + 0.5f); b[i * 4 + 2] = u8(q[6]); b[i * 4 + 3] = 255;
        }
        lv0.push_back(std::move(a));
        lv1.push_back(std::move(b));
        w = std::max(1, w / 2); h = std::max(1, h / 2);
    }
}

Texture* make_mip_tex(const std::vector<std::vector<uint8_t>>& lv) {
    Texture* t = Texture::Builder()
        .width(kImpW).height(kImpH).levels((uint8_t)lv.size())
        .sampler(Texture::Sampler::SAMPLER_2D)
        .format(Texture::InternalFormat::RGBA8)
        .build(*A->engine);
    if (!t) return nullptr;
    int w = kImpW, h = kImpH;
    for (size_t l = 0; l < lv.size(); ++l) {
        auto* bytes = new std::vector<uint8_t>(lv[l]);
        t->setImage(*A->engine, l, Texture::PixelBufferDescriptor(bytes->data(), bytes->size(),
            Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, bytes));
        w = std::max(1, w / 2); h = std::max(1, h / 2);
    }
    return t;
}

/* ---- leaf atlas ------------------------------------------------------------- */

/* Every leaf card shape, drawn once: 6 types (rows, as tLeaf numbers them) x
   16 variants (columns). Texel: leaf cover, leaf number, vein, any cover. */
constexpr int kLeafTile = 128, kLeafVar = 16, kLeafTypes = 6;

/* Painting leaves takes a browser half a minute, so web games have these
   pictures ready made: fb_bake writes them, every channel apart and as steps
   from one pixel to the next (that packs best), and build.py packs them. */
using TreeLevels = std::vector<std::vector<uint8_t>>;

void tree_pack(const TreeLevels& lv, int w, std::ofstream& out) {
    for (const auto& px : lv) {
        std::vector<char> b(px.size());
        const size_t n = px.size() / 4;
        for (size_t c = 0; c < 4; ++c)
            for (size_t i = 0; i < n; ++i) b[c * n + i] = (char)(px[i * 4 + c] - (i >= (size_t)w ? px[(i - w) * 4 + c] : i ? px[(i - 1) * 4 + c] : 0));
        out.write(b.data(), (std::streamsize)b.size());
        w = std::max(1, w / 2);
    }
}

#ifdef __EMSCRIPTEN__
/* Two pictures or one, w x h and levels deep. Empty when there is no file. */
std::vector<TreeLevels> tree_baked(const std::string& name, int pictures, int w, int h, int levels) {
    std::ifstream in("/shaders/" + name, std::ios::binary);
    std::string z((std::istreambuf_iterator<char>(in)), {});
    int have = 0;
    uint8_t* d = z.empty() ? nullptr : (uint8_t*)stbi_zlib_decode_malloc(z.data(), (int)z.size(), &have);
    std::vector<TreeLevels> out;
    size_t at = 0;
    for (int p = 0; d && p < pictures; ++p) {
        TreeLevels lv;
        for (int l = 0, lw = w, lh = h; l < levels; ++l, lw = std::max(1, lw / 2), lh = std::max(1, lh / 2)) {
            const size_t n = (size_t)lw * lh;
            if (at + n * 4 > (size_t)have) { stbi_image_free(d); return {}; }
            std::vector<uint8_t> px(n * 4);
            for (size_t c = 0; c < 4; ++c)
                for (size_t i = 0; i < n; ++i) px[i * 4 + c] = (uint8_t)(d[at + c * n + i] + (i >= (size_t)lw ? px[(i - lw) * 4 + c] : i ? px[(i - 1) * 4 + c] : 0));
            at += n * 4;
            lv.push_back(std::move(px));
        }
        out.push_back(std::move(lv));
    }
    stbi_image_free(d);
    return out;
}
#endif

constexpr int kLeafLevels = 6;   /* 128 .. 4 a tile */

/* The atlas as bytes, level by level (CPU only; runs on a worker thread). */
TreeLevels leaf_atlas_levels() {
#ifdef __EMSCRIPTEN__
    auto made = tree_baked("leaves.z", 1, kLeafTile * kLeafVar, kLeafTile * kLeafTypes, kLeafLevels);
    if (!made.empty()) return made[0];
#endif
    const int W = kLeafTile * kLeafVar, H = kLeafTile * kLeafTypes, S = 3;
    std::vector<float> base((size_t)W * H * 4, 0.f);
    auto rowsFrom = [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < W; ++x) {
                float cov = 0.f, lr = 0.f, vn = 0.f, any = 0.f;
                for (int sy = 0; sy < S; ++sy)
                    for (int sx = 0; sx < S; ++sx) {
                        /* row 0 is the top: v counts up from the bottom */
                        float ax = (x + (sx + 0.5f) / S) / kLeafTile;
                        float ay = (H - (y + (sy + 0.5f) / S)) / kLeafTile;
                        int var = std::min((int)ax, kLeafVar - 1), type = std::min((int)ay, kLeafTypes - 1);
                        float r = (var + 0.5f) / kLeafVar;
                        float rnd, vein;
                        float hit = cpu_leaf(ax - var, ay - type, (float)type, r, rnd, &vein);
                        if (hit > 0.5f) any += 1.f;
                        if (hit > 0.5f && hit < 1.5f) { cov += 1.f; lr += rnd; vn += vein; }
                    }
                float* o = &base[((size_t)y * W + x) * 4];
                o[0] = cov / (S * S);
                o[1] = cov > 0.f ? lr / cov : 0.5f;
                o[2] = cov > 0.f ? vn / cov : 1.f;
                o[3] = any / (S * S);
            }
    };
    int nt = std::clamp((int)job::cores(), 1, 16);
    std::vector<job::Thread> th;
    for (int i = 0; i < nt; ++i) th.emplace_back(rowsFrom, H * i / nt, H * (i + 1) / nt);
    for (auto& t : th) t.join();
    const int levels = kLeafLevels;
    std::vector<std::vector<uint8_t>> out;
    std::vector<float> cur = base;
    int w = W, h = H;
    for (int l = 0; l < levels; ++l) {
        std::vector<uint8_t> bytes((size_t)w * h * 4);
        for (size_t i = 0; i < cur.size(); ++i) bytes[i] = (uint8_t)std::lround(std::clamp(cur[i], 0.f, 1.f) * 255.f);
        out.push_back(std::move(bytes));
        if (l + 1 == levels) break;
        int nw = w / 2, nh = h / 2;
        std::vector<float> nx((size_t)nw * nh * 4);
        for (int y = 0; y < nh; ++y)
            for (int x = 0; x < nw; ++x) {
                float sum[4] = {}, cw = 0.f;
                float lrw = 0.f, vnw = 0.f;
                for (int k = 0; k < 4; ++k) {
                    const float* q = &cur[((size_t)(y * 2 + k / 2) * w + (x * 2 + k % 2)) * 4];
                    sum[0] += q[0]; sum[3] += q[3];
                    lrw += q[1] * q[0]; vnw += q[2] * q[0]; cw += q[0];
                }
                float* o = &nx[((size_t)y * nw + x) * 4];
                /* cover is kept a little fuller as leaves get small, so far
                   crowns do not thin out */
                o[0] = std::min(1.f, sum[0] * 0.25f * 1.15f);
                o[1] = cw > 0.f ? lrw / cw : 0.5f;
                o[2] = cw > 0.f ? vnw / cw : 1.f;
                o[3] = std::min(1.f, sum[3] * 0.25f * 1.15f);
            }
        cur.swap(nx);
        w = nw; h = nh;
    }
    return out;
}

Texture* make_leaf_atlas(const std::vector<std::vector<uint8_t>>& lv) {
    const int W = kLeafTile * kLeafVar, H = kLeafTile * kLeafTypes;
    if (lv.empty()) return nullptr;
    Texture* t = Texture::Builder().width(W).height(H).levels((uint8_t)lv.size())
        .sampler(Texture::Sampler::SAMPLER_2D).format(Texture::InternalFormat::RGBA8).build(*A->engine);
    if (!t) return nullptr;
    for (size_t l = 0; l < lv.size(); ++l) {
        auto* bytes = new std::vector<uint8_t>(lv[l]);
        t->setImage(*A->engine, l, Texture::PixelBufferDescriptor(bytes->data(), bytes->size(),
            Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, bytes));
    }
    return t;
}

/* ---- per-look data ---------------------------------------------------------- */

/* Everything a look needs that the CPU makes: built on a worker thread so
   opening a scene with trees does not stall the editor. */
struct CpuLook {
    TreeCpuMesh m0, m1, m2;
    float H = 1.f, R = 1.f, Rx = 1.f, Rz = 1.f, crownY = 0.5f, crownR = 0.5f;
    std::vector<std::vector<uint8_t>> i0, i1;
};

struct TreeLook {
    bool tried = false, ok = false;
    std::future<CpuLook> job;   /* pending CPU build */
    GpuMesh lod[3];             /* near, middle, and a rough one for shadows and reflections */
    Texture* imp0 = nullptr;
    Texture* imp1 = nullptr;
    float H = 1.f, R = 1.f, Rx = 1.f, Rz = 1.f;   /* bounds: 0..H tall, R half width */
    float crownY = 0.5f, crownR = 0.5f;
};

struct TreeState {
    bool tried = false, ok = false;
    Material* mat = nullptr;
    Material* depthMat = nullptr;   /* depth only, see make_tree_mat */
    TreeLook look[kTreeSpecies][kTreeVariants];
    GpuMesh quad;            /* billboard */
    GpuMesh fall;            /* kTreeFall loose leaves */
    Texture* ident = nullptr;   /* one instance: identity */
    Texture* leaf = nullptr;    /* the leaf atlas */
    float season = 0.3f, snow = 0.f;
    struct Forest {
        uint64_t key = 0;
        std::vector<float> inst;          /* a, b, scale, yaw, species, variant per tree */
        Texture* data = nullptr;
        int dataRows = 0;
        float3 lastCam{ 1e9f, 1e9f, 1e9f };
        /* per look and band: first instance and count in data */
        int start[kTreeSpecies][kTreeVariants][3] = {};
        int count[kTreeSpecies][kTreeVariants][3] = {};
        bool wait[kTreeSpecies][kTreeVariants] = {};   /* looks still growing */
        int lastFrame = 0;
        int gen = -1;
        /* near and middle trees in view: their rows, and where each list starts */
        std::vector<float> nearRows[kTreeSpecies][kTreeVariants][2];
        std::vector<float> eyeRows;
        Texture* eye[12] = {};         /* three for each part of a split screen */
        int eyeH[12] = {}, eyeAt = 0;
    };
    std::unordered_map<int, Forest> forests;
    std::future<std::vector<std::vector<uint8_t>>> atlasJob;
    bool atlasDone = false;
    int readyGen = 0;   /* bumped when a look finishes: forests re-list their trees */
};
TreeState g_tree;

/* Worker slots for look builds: leave one core for the editor. */
std::counting_semaphore<64>& tree_slots() {
    static std::counting_semaphore<64> s(std::clamp((int)job::cores() - 1, 1, 64));
    return s;
}

bool tree_shared_meshes() {
    /* billboard quad: corners in position xy */
    std::vector<TreeVtx> q;
    quatf qf = mat3f::packTangentFrame(mat3f{ float3{ 1, 0, 0 }, float3{ 0, 1, 0 }, float3{ 0, 0, 1 } });
    const float cs[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    for (auto& c : cs) {
        TreeVtx v{};
        v.p[0] = c[0]; v.p[1] = c[1]; v.p[2] = 0;
        v.q[0] = qf.x; v.q[1] = qf.y; v.q[2] = qf.z; v.q[3] = qf.w;
        v.uv[0] = c[0]; v.uv[1] = c[1];
        v.c0[3] = 1.f;
        v.c1[1] = 1.f;
        q.push_back(v);
    }
    if (!upload_tree_mesh(g_tree.quad, q, { 0, 1, 2, 0, 2, 3 })) return false;
    std::vector<TreeVtx> f;
    std::vector<uint32_t> fi;
    for (int k = 0; k < kTreeFall; ++k) {
        for (auto& c : cs) {
            TreeVtx v{};
            v.q[0] = qf.x; v.q[1] = qf.y; v.q[2] = qf.z; v.q[3] = qf.w;
            v.c0[0] = (float)k; v.c0[1] = c[0] * 2.f - 1.f; v.c0[2] = c[1] * 2.f - 1.f;
            f.push_back(v);
        }
        uint32_t a = (uint32_t)k * 4;
        fi.insert(fi.end(), { a, a + 1, a + 2, a, a + 2, a + 3 });
    }
    if (!upload_tree_mesh(g_tree.fall, f, fi)) return false;
    /* identity instance: rows of the 3x4 matrix, then (rand, scale) */
    auto* bytes = new std::vector<float>{ 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0.37f, 1, 0, 0 };
    g_tree.ident = Texture::Builder().width(4).height(1).levels(1)
        .sampler(Texture::Sampler::SAMPLER_2D).format(Texture::InternalFormat::RGBA32F).build(*A->engine);
    if (!g_tree.ident) { delete bytes; return false; }
    g_tree.ident->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(bytes->data(), bytes->size() * 4,
        Texture::Format::RGBA, Texture::Type::FLOAT,
        [](void*, size_t, void* u) { delete static_cast<std::vector<float>*>(u); }, bytes));
    return true;
}

/* The leaf atlas is drawn on a worker thread; trees show once it is in. */
bool tree_ready() {
    if (!g_tree.tried) {
        g_tree.tried = true;
        g_tree.mat = make_tree_mat(false);
        g_tree.depthMat = make_tree_mat(true);
        g_tree.atlasJob = job::async(std::launch::async, leaf_atlas_levels);
    }
    if (g_tree.atlasDone) return g_tree.ok;
    if (!g_tree.atlasJob.valid() ||
        g_tree.atlasJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    g_tree.atlasDone = true;
    g_tree.leaf = make_leaf_atlas(g_tree.atlasJob.get());
    g_tree.ok = g_tree.mat && g_tree.depthMat && g_tree.leaf && tree_shared_meshes();
    if (!g_tree.ok) note("trees: material or meshes failed");
    return g_tree.ok;
}

CpuLook build_cpu_look(int sp, int var) {
    tree_slots().acquire();
    CpuLook c;
    TreeSkel sk = grow_tree(sp, var);
    float3 cc; float cr;
    c.m0 = emit_tree(sk, 0, cc, cr);
    c.m1 = emit_tree(sk, 1, cc, cr);
    c.m2 = emit_tree(sk, 2, cc, cr);
    float mxX = 0.01f, mxZ = 0.01f, mxY = 0.01f;
    for (const TreeVtx& v : c.m0.v) {
        mxX = std::max(mxX, std::abs(v.p[0]));
        mxZ = std::max(mxZ, std::abs(v.p[2]));
        mxY = std::max(mxY, v.p[1]);
    }
    c.H = mxY;
    c.Rx = mxX;
    c.Rz = mxZ;
    c.R = std::max(mxX, mxZ);
    c.crownY = cc.y;
    c.crownR = cr;
#ifdef __EMSCRIPTEN__
    auto made = tree_baked("tree_" + std::to_string(sp) + "_" + std::to_string(var) + ".z", 2, kImpW, kImpH, 9);
    if (made.size() == 2) { c.i0 = std::move(made[0]); c.i1 = std::move(made[1]); }
    else
#endif
    draw_impostor(c.m0, c.R, c.H, c.i0, c.i1);
    tree_slots().release();
    return c;
}

void tree_bake() {
    const std::string dir = std::string(g_bakeDir) + "/";
    std::future<CpuLook> job[kTreeSpecies][kTreeVariants];
    for (int s = 0; s < kTreeSpecies; ++s)
        for (int v = 0; v < kTreeVariants; ++v) job[s][v] = job::async(std::launch::async, build_cpu_look, s, v);
    { std::ofstream out(dir + "leaves", std::ios::binary); tree_pack(leaf_atlas_levels(), kLeafTile * kLeafVar, out); }
    for (int s = 0; s < kTreeSpecies; ++s)
        for (int v = 0; v < kTreeVariants; ++v) {
            CpuLook c = job[s][v].get();
            std::ofstream out(dir + "tree_" + std::to_string(s) + "_" + std::to_string(v), std::ios::binary);
            tree_pack(c.i0, kImpW, out);
            tree_pack(c.i1, kImpW, out);
        }
}

/* Grown on a worker thread the first time it is asked for; nullptr (not
   drawn yet) until the build is in and uploaded. */
TreeLook* tree_look(int sp, int var) {
    sp = std::clamp(sp, 0, kTreeSpecies - 1);
    var = std::clamp(var, 0, kTreeVariants - 1);
    TreeLook& L = g_tree.look[sp][var];
    if (L.ok) return &L;
    if (!L.tried) {
        L.tried = true;
        L.job = job::async(std::launch::async, build_cpu_look, sp, var);
        return nullptr;
    }
    if (!L.job.valid() || L.job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return nullptr;
    CpuLook c = L.job.get();
    L.H = c.H; L.Rx = c.Rx; L.Rz = c.Rz; L.R = c.R;
    L.crownY = c.crownY;
    L.crownR = c.crownR;
    L.imp0 = make_mip_tex(c.i0);
    L.imp1 = make_mip_tex(c.i1);
    L.ok = upload_tree_mesh(L.lod[0], c.m0.v, c.m0.ix) && upload_tree_mesh(L.lod[1], c.m1.v, c.m1.ix) &&
           upload_tree_mesh(L.lod[2], c.m2.v, c.m2.ix) && L.imp0 && L.imp1;
    if (!L.ok) note("trees: a look failed");
    else ++g_tree.readyGen;
    return L.ok ? &L : nullptr;
}

/* Fall rate of loose leaves for the season: a few all year, many in autumn. */
float tree_fall_rate(float s) {
    auto ss = [](float a, float b, float x) { float t = std::clamp((x - a) / (b - a), 0.f, 1.f); return t * t * (3.f - 2.f * t); };
    return 0.04f + 0.9f * ss(0.42f, 0.55f, s) * (1.f - ss(0.68f, 0.74f, s));
}

/* One draw: a look in one band (0 near, 1 middle, 2 billboard, 3 falling
   leaves, 4 rough: the far part of the middle, for the eye). fixed >= 0
   gives a set crossfade instead of one per instance.
   who: 0 every view, 1 the eye alone (no shadow), 2 a rougher stand-in for
   shadow maps and reflections, 3 the depth of what 1 draws. The stand-ins
   are drawn many times a frame, where the finest leaves cannot be made out. */
void tree_draw_for(int who, TreeLook& L, int sp, int band, Texture* data, int start, int count, const mat4f& model,
               float3 camLocal, float2 windLocal, float leaves, float fixedW, float fixedLower, const Box& box) {
    if (count <= 0) return;
    const TreeSpec& S = kTreeSpec[sp];
    const GpuMesh& mesh = band <= 1 ? L.lod[who == 2 ? band + 1 : band]
                        : (band == 2 ? g_tree.quad : band == 3 ? g_tree.fall : L.lod[2]);
    if (!mesh.vb) return;
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - A->t0).count();
    float tm = (float)std::fmod(secs, 3600.0);
    float lo = band == 0 || band == 3 ? 0.f : (band == 1 ? S.lod0 : (band == 4 ? S.mid : S.lod1));
    float hi = band == 0 || band == 3 ? S.lod0 : (band == 1 ? (who == 2 ? S.lod1 : S.mid) : (band == 4 ? S.lod1 : S.lod2));
    float fw = band == 2 ? S.fade * 2.5f : S.fade;
    MaterialInstance* mi = who == 3 ? g_tree.depthMat->createInstance() : part_mi(g_tree.mat);
    if (who == 1) {
        /* its depth is there already; a hair nearer, so it meets it */
        mi->setDepthWrite(false);
        mi->setPolygonOffset(-2.f, -2.f);
    }
    const double3 back = A->camera->getModelMatrix()[2].xyz;
    mi->setParameter("data", data, A->sampEdge);
    mi->setParameter("imp0", L.imp0 ? L.imp0 : A->white, A->samp);
    mi->setParameter("imp1", L.imp1 ? L.imp1 : A->white, A->samp);
    mi->setParameter("leaf", g_tree.leaf, A->samp);
    mi->setParameter("inst", float4{ (float)start, band == 2 ? 1.f : (band == 3 ? 2.f : 0.f), (float)(who == 3 ? 1 : who), (float)back.z });
    mi->setParameter("cam", float4{ camLocal.x, camLocal.y, camLocal.z, tm });
    mi->setParameter("wind", float4{ windLocal.x, windLocal.y, A->windStr, (float)A->windRoll });
    mi->setParameter("band", float4{ lo, hi, fw, fixedW >= 0.f ? 1.f : 0.f });
    mi->setParameter("fade", float4{ std::max(fixedW, 0.f), fixedLower, (float)back.x, (float)back.y });
    mi->setParameter("season", float4{ g_tree.season, g_tree.snow, tree_fall_rate(g_tree.season) * S.deciduous, leaves });
    mi->setParameter("shape", float4{ L.H, L.R, L.crownY, L.crownR });
    mi->setParameter("treeKind", float4{ S.barkType, S.leafType, S.stiff, S.deciduous });
    if (who != 3) cloud_bind(mi);
    const bool eye = who == 1 || who == 3;
    add_instanced(mesh, model, mi, count, band != 3 && !eye && A->shadows != 0, eye ? kLayerEye : 1, box,
                  who == 3 ? 3 : 4, who != 3);
}

struct EyeList { int start = 0, count = 0; };

/* A look in one band, for every view. eye: the trees the eye can see of it,
   near (or middle) and rough. */
void tree_draw(TreeLook& L, int sp, int band, Texture* data, int start, int count, const mat4f& model,
               float3 camLocal, float2 windLocal, float leaves, float fixedW, float fixedLower, const Box& box,
               Texture* eyeData = nullptr, const EyeList* eye = nullptr) {
    auto draw = [&](int who, int b, Texture* d, int st, int n) {
        tree_draw_for(who, L, sp, b, d, st, n, model, camLocal, windLocal, leaves, fixedW, fixedLower, box);
    };
    if (band > 1) { draw(0, band, data, start, count); return; }
    if (eye) {
        for (int k = 0; k < 2; ++k)
            for (int who : { 3, 1 }) draw(who, k ? 4 : band, eyeData, eye[k].start, eye[k].count);
    } else {
        for (int who : { 3, 1 }) draw(who, band, data, start, count);
    }
    draw(2, band, data, start, count);
}

/* The data texture: 4 texels a tree, kTreeRow trees a row. */
Texture* tree_data_tex(const std::vector<float>& rows, int n) {
    int h = std::max(1, (n + kTreeRow - 1) / kTreeRow);
    auto* bytes = new std::vector<float>((size_t)kTreeRow * 4 * h * 4, 0.f);
    std::copy(rows.begin(), rows.end(), bytes->begin());
    Texture* t = Texture::Builder().width(kTreeRow * 4).height((uint32_t)h).levels(1)
        .sampler(Texture::Sampler::SAMPLER_2D).format(Texture::InternalFormat::RGBA32F).build(*A->engine);
    if (!t) { delete bytes; return nullptr; }
    t->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(bytes->data(), bytes->size() * 4,
        Texture::Format::RGBA, Texture::Type::FLOAT,
        [](void*, size_t, void* u) { delete static_cast<std::vector<float>*>(u); }, bytes));
    return t;
}

void forest_free(TreeState::Forest& f) {
    if (f.data) A->engine->destroy(f.data);
    f.data = nullptr;
    for (Texture*& t : f.eye) { if (t) A->engine->destroy(t); t = nullptr; }
}

void tree_gc() {
    for (auto it = g_tree.forests.begin(); it != g_tree.forests.end();) {
        if (A->frameNo - it->second.lastFrame > 120) { forest_free(it->second); it = g_tree.forests.erase(it); }
        else ++it;
    }
}

void tree_shutdown() {
    for (auto& kv : g_tree.forests) forest_free(kv.second);
    g_tree.forests.clear();
    for (auto& row : g_tree.look)
        for (TreeLook& L : row) {
            destroy_mesh(L.lod[0]);
            destroy_mesh(L.lod[1]);
            destroy_mesh(L.lod[2]);
            if (L.imp0) A->engine->destroy(L.imp0);
            if (L.imp1) A->engine->destroy(L.imp1);
            L = TreeLook();
        }
    destroy_mesh(g_tree.quad);
    destroy_mesh(g_tree.fall);
    if (g_tree.ident) A->engine->destroy(g_tree.ident);
    if (g_tree.leaf) A->engine->destroy(g_tree.leaf);
    if (g_tree.mat) A->engine->destroy(g_tree.mat);
    if (g_tree.depthMat) A->engine->destroy(g_tree.depthMat);
    g_tree = TreeState();
}

/* One tree. xform maps the box x -0.5..0.5, y 0..1 (ground to top),
   z -0.5..0.5 to world. p: species, look, leaves 0..1. The tree keeps its
   natural shape within reason: width follows the box only up to 60% or
   160% of the height's scale. */
void tree_one(int id, const float* xform, const float* p) {
    (void)id;
    if (!tree_ready()) return;
    int sp = std::clamp((int)std::lround(p[0]), 0, kTreeSpecies - 1);
    TreeLook* L = tree_look(sp, (int)std::lround(p[1]));
    if (!L) return;
    mat4f X = mat_from(xform);
    float3 ax = X[0].xyz, ay = X[1].xyz, az = X[2].xyz;
    float lx = length(ax), ly = length(ay), lz = length(az);
    if (lx < 1e-4f || ly < 1e-4f || lz < 1e-4f) return;
    float sy = ly / L->H;
    float sx = std::clamp(lx / (2.f * L->Rx), sy * 0.6f, sy * 1.6f);
    float sz = std::clamp(lz / (2.f * L->Rz), sy * 0.6f, sy * 1.6f);
    mat4f F(mat4f::NO_INIT);
    F[0] = float4{ ax / lx * sx, 0 };
    F[1] = float4{ ay / ly * sy, 0 };
    F[2] = float4{ az / lz * sz, 0 };
    F[3] = X[3];
    float3 eye{ (float)A->eye.x, (float)A->eye.y, (float)A->eye.z };
    mat4f iF = inverse(F);
    float3 cam = (iF * float4{ eye, 1.f }).xyz;
    float3 wl = (iF * float4{ A->windDir[0], 0.f, A->windDir[1], 0.f }).xyz;
    float wlen = std::sqrt(wl.x * wl.x + wl.z * wl.z);
    float2 wind2 = wlen > 1e-5f ? float2{ wl.x / wlen, wl.z / wlen } : float2{ 1, 0 };
    float3 mid = (F * float4{ 0, L->H * 0.5f, 0, 1 }).xyz;
    float d = length(mid - eye) / std::max(sy, 0.2f);   /* as if the tree were its natural size */
    const TreeSpec& S = kTreeSpec[sp];
    float leaves = std::clamp(p[2], 0.f, 1.f);
    Box box = Box().set(float3{ -L->R, 0, -L->R }, float3{ L->R, L->H, L->R });
    const float edges[3] = { S.lod0, S.lod1, S.lod2 };
    for (int band = 0; band < 3; ++band) {
        float lo = band == 0 ? 0.f : edges[band - 1], hi = edges[band];
        float fw = band == 2 ? S.fade * 2.5f : S.fade;
        float up = std::clamp((hi + 0.5f * fw - d) / fw, 0.f, 1.f);
        float dn = lo > 0.f ? std::clamp((d - (lo - 0.5f * fw)) / fw, 0.f, 1.f) : 1.f;
        float w = std::min(up, dn);
        if (w <= 0.f) continue;
        tree_draw(*L, sp, band, g_tree.ident, 0, 1, F, cam, wind2, leaves, w, dn < up ? 1.f : 0.f, box);
        if (band == 0 && S.deciduous > 0.5f)
            tree_draw(*L, sp, 3, g_tree.ident, 0, 1, F, cam, wind2, leaves, 1.f, 0.f, box);
    }
}

/* A forest over a surface. xform as for fb_scatter (the -1..1 square of the
   top, local +z up). inst: n trees of (a, b, scale, yaw, species, look),
   a and b in world units from the centre along local x and y. */
void tree_forest(int id, const float* xform, const float* inst, int n, int rev, int stride) {
    if (!tree_ready()) return;
    mat4f X = mat_from(xform);
    float3 ax = X[0].xyz, ay = X[1].xyz;
    float hx = length(ax), hy = length(ay);
    if (hx < 1e-3f || hy < 1e-3f) return;
    float3 ex = ax / hx, ey = ay / hy;
    float3 en = normalize(cross(ex, ey));
    float3 o = X[3].xyz;
    mat4f F(mat4f::NO_INIT);
    F[0] = float4{ ex, 0 };
    F[1] = float4{ en, 0 };
    F[2] = float4{ -ey, 0 };
    F[3] = float4{ o, 1 };
    auto toLocal = [&](float3 w) { float3 d = w - o; return float3{ dot(d, ex), dot(d, en), -dot(d, ey) }; };
    auto dirLocal = [&](float3 d) { return float3{ dot(d, ex), dot(d, en), -dot(d, ey) }; };

    TreeState::Forest& f = g_tree.forests[id];
    f.lastFrame = A->frameNo;
    uint64_t key = 1469598103934665603ull;
    auto mix = [&](const void* d, size_t nb) {
        const unsigned char* c = (const unsigned char*)d;
        for (size_t i = 0; i < nb; ++i) { key ^= c[i]; key *= 1099511628211ull; }
    };
    mix(&rev, 4); mix(&n, 4); mix(&hx, 4); mix(&hy, 4); mix(&stride, 4);
    bool changed = key != f.key;
    if (changed) {
        /* kept as 7 floats: the 7th is the ground height (0 on a flat top) */
        f.key = key;
        f.inst.assign((size_t)std::max(n, 0) * 7, 0.f);
        for (int i = 0; i < n; ++i)
            for (int k = 0; k < stride && k < 7; ++k) f.inst[(size_t)i * 7 + k] = inst[(size_t)i * stride + k];
    }
    int count = (int)f.inst.size() / 7;
    if (count == 0) return;
    float3 cam = toLocal(float3{ (float)A->eye.x, (float)A->eye.y, (float)A->eye.z });
    /* ask after the looks still growing: one that is in moves readyGen */
    for (int sp = 0; sp < kTreeSpecies; ++sp)
        for (int var = 0; var < kTreeVariants; ++var)
            if (f.wait[sp][var] && (tree_look(sp, var) || !g_tree.look[sp][var].job.valid())) f.wait[sp][var] = false;
    /* bands are rebuilt when the camera has moved a little */
    /* also when a look finished building: its trees join the lists */
    if (changed || !f.data || length(cam - f.lastCam) > 1.5f || f.gen != g_tree.readyGen) {
        f.lastCam = cam;
        f.gen = g_tree.readyGen;
        std::vector<float> rows;
        struct Row { float d, r[16]; };
        std::vector<Row> list;
        int total = 0;
        for (int sp = 0; sp < kTreeSpecies; ++sp) {
            const TreeSpec& S = kTreeSpec[sp];
            const float edges[3] = { S.lod0, S.lod1, S.lod2 };
            for (int var = 0; var < kTreeVariants; ++var)
                for (int band = 0; band < 3; ++band) {
                    f.start[sp][var][band] = total;
                    f.count[sp][var][band] = 0;
                    float lo = band == 0 ? 0.f : edges[band - 1], hi = edges[band];
                    float fw = band == 2 ? S.fade * 2.5f : S.fade;
                    list.clear();
                    for (int i = 0; i < count; ++i) {
                        const float* t = &f.inst[(size_t)i * 7];
                        if ((int)t[4] != sp || (int)t[5] != var) continue;
                        float s = t[2];
                        TreeLook* L = tree_look(sp, var);
                        if (!L) { f.wait[sp][var] = true; continue; }
                        float3 base{ t[0], t[6], -t[1] };
                        float d = length(cam - (base + float3{ 0, L->H * s * 0.5f, 0 }));
                        if (d > hi + 0.5f * fw || (lo > 0.f && d < lo - 0.5f * fw)) continue;
                        float c = std::cos(t[3]) * s, sn = std::sin(t[3]) * s;
                        /* rows of [R*s | base]: yaw about local y */
                        list.push_back(Row{ d, { c, 0, sn, base.x,   0, s, 0, base.y,   -sn, 0, c, base.z,
                                                 th1(t[0] * 1.37f + t[1] * 2.91f), s, 0, 0 } });
                    }
                    /* nearest first, so it hides the ones behind before they are shaded */
                    std::sort(list.begin(), list.end(), [](const Row& a, const Row& b) { return a.d < b.d; });
                    for (const Row& q : list) rows.insert(rows.end(), q.r, q.r + 16);
                    if (band < 2) {
                        auto& nr = f.nearRows[sp][var][band];
                        nr.clear();
                        for (const Row& q : list) nr.insert(nr.end(), q.r, q.r + 16);
                    }
                    f.count[sp][var][band] = (int)list.size();
                    total += (int)list.size();
                }
        }
        if (f.data) A->engine->destroy(f.data);
        f.data = total > 0 ? tree_data_tex(rows, total) : nullptr;
    }
    if (!f.data) return;
    float3 wd = dirLocal(float3{ A->windDir[0], 0.f, A->windDir[1] });
    float wl = std::sqrt(wd.x * wd.x + wd.z * wd.z);
    float2 wind2 = wl > 1e-4f ? float2{ wd.x / wl, wd.z / wl } : float2{ 1, 0 };
    const Box box = Box().set(float3{ -hx - 10, -1, -hy - 10 }, float3{ hx + 10, 40, hy + 10 });
    /* Near and middle trees the eye can see. The rest still cast shadows and
       show in reflections. */
    EyeList eyeList[kTreeSpecies][kTreeVariants][2][2];
    {
        float4 pl[6];
        const Frustum fr = A->camera->getFrustum();
        for (int i = 0; i < 6; ++i) {
            float4 w = fr.getNormalizedPlane((Frustum::Plane)i);
            pl[i] = float4{ dirLocal(w.xyz), w.w + dot(w.xyz, o) };
        }
        static std::vector<float> eye;
        eye.clear();
        for (int sp = 0; sp < kTreeSpecies; ++sp)
            for (int var = 0; var < kTreeVariants; ++var)
                for (int band = 0; band < 2; ++band) {
                    if (f.count[sp][var][band] <= 0) continue;
                    const TreeLook& L = g_tree.look[sp][var];
                    const TreeSpec& S = kTreeSpec[sp];
                    const std::vector<float>& nr = f.nearRows[sp][var][band];
                    for (int k = 0; k < (band ? 2 : 1); ++k) {
                        EyeList& el = eyeList[sp][var][band][k];
                        el.start = (int)eye.size() / 16;
                        for (size_t i = 0; i + 16 <= nr.size(); i += 16) {
                            const float* q = &nr[i];
                            const float s = q[13];
                            const float3 c{ q[3], q[7] + 0.5f * L.H * s, q[11] };
                            if (band) {
                                const float past = length(cam - c) - S.mid;
                                if (k ? past < -0.5f * S.fade : past > 0.5f * S.fade) continue;
                            }
                            const float rad = (std::sqrt(L.R * L.R + 0.25f * L.H * L.H) + 0.12f * L.H) * s;   /* and its sway */
                            bool in = true;
                            for (const float4& e : pl) if (dot(e.xyz, c) + e.w > rad) { in = false; break; }
                            if (in) eye.insert(eye.end(), q, q + 16);
                        }
                        el.count = (int)eye.size() / 16 - el.start;
                    }
                }
        if (!eye.empty() && (eye != f.eyeRows || !f.eye[f.eyeAt])) {   /* the same trees: nothing to send */
            f.eyeRows = eye;
            f.eyeAt = (f.eyeAt + 1) % (3 * A->part.n);                               /* the last ones may still be drawn from */
            const int need = ((int)eye.size() / 16 + kTreeRow - 1) / kTreeRow;
            Texture*& t = f.eye[f.eyeAt];
            if (t && f.eyeH[f.eyeAt] < need) { A->engine->destroy(t); t = nullptr; }
            if (!t) {
                f.eyeH[f.eyeAt] = need + 1;
                t = Texture::Builder().width(kTreeRow * 4).height((uint32_t)need + 1).levels(1)
                    .sampler(Texture::Sampler::SAMPLER_2D).format(Texture::InternalFormat::RGBA32F).build(*A->engine);
            }
            if (!t) return;
            auto* bytes = new std::vector<unsigned char>((size_t)need * kTreeRow * 64, 0);
            std::memcpy(bytes->data(), eye.data(), eye.size() * 4);
            t->setImage(*A->engine, 0, 0, 0, kTreeRow * 4, (uint32_t)need, Texture::PixelBufferDescriptor(
                bytes->data(), bytes->size(), Texture::Format::RGBA, Texture::Type::FLOAT, free_buf, bytes));
        }
    }
    for (int sp = 0; sp < kTreeSpecies; ++sp)
        for (int var = 0; var < kTreeVariants; ++var) {
            TreeLook* L = nullptr;
            for (int band = 0; band < 3; ++band) {
                int c = f.count[sp][var][band];
                if (c <= 0) continue;
                if (!L) L = tree_look(sp, var);
                if (!L) break;
                if (band < 2) tree_draw(*L, sp, band, f.data, f.start[sp][var][band], c, F, cam, wind2, 1.f, -1.f, 0.f, box,
                                        f.eye[f.eyeAt], eyeList[sp][var][band]);
                else tree_draw(*L, sp, band, f.data, f.start[sp][var][band], c, F, cam, wind2, 1.f, -1.f, 0.f, box);
                if (band == 0 && kTreeSpec[sp].deciduous > 0.5f)
                    tree_draw(*L, sp, 3, f.data, f.start[sp][var][band], c, F, cam, wind2, 1.f, -1.f, 0.f, box);
            }
        }
}
