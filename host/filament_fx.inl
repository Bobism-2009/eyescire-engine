/* Particles moved by the graphics card (Filament).

   A particle is never stored. The vertex shader is given its number and works
   out, from the time, which birth of that number this is, then moves it from
   there in a fixed number of steps: push, air, turbulence, swirl, bouncing.
   So a hundred thousand cost the processor what one does, a paused game
   stands still, and nothing has to be read back.

   What changes over a particle's life is one small picture of floats a
   layer (kFxW wide):
     row 0        color (linear) and opacity, birth to end
     row 1        size, speed, brightness
     row 2        where the emitter was, from now back to a whole life ago
     rows 4..11   heights of the ground around it, 32 x 32 */

const int kFxW = 128, kFxRows = 12, kFxGrid = 32;
const int kFxParams = 22;
const int kFxSizes[3] = { 4096, 32768, 262144 };

struct FxTex { Texture* tex = nullptr; int rev = -1; uint64_t used = 0; };
struct FxState {
    bool tried = false, ok = false;
    Material* mat = nullptr;
    Texture* atlas = nullptr;
    VertexBuffer* vb[3] = {};
    IndexBuffer* ib[3] = {};
    std::unordered_map<unsigned long long, FxTex> tex;
};
FxState g_fx;

const char* kFxVert =
    "uint fxHash(uint v) {"
    "  uint s = v * 747796405u + 2891336453u;"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;"
    "  return (w >> 22u) ^ w;"
    "}"
    "float fxRnd(inout uint h) { h = fxHash(h); return float(h >> 8u) * (1.0 / 16777216.0); }"
    "vec4 fxCurve(int row, float u) {"
    "  float x = clamp(u, 0.0, 1.0) * 127.0;"
    "  int i = int(x);"
    "  return mix(texelFetch(materialParams_data, ivec2(i, row), 0),"
    "             texelFetch(materialParams_data, ivec2(min(i + 1, 127), row), 0), x - float(i));"
    "}"
    "float fxCell(ivec2 c) {"
    "  c = clamp(c, ivec2(0), ivec2(31));"
    "  int k = c.y * 32 + c.x;"
    "  return texelFetch(materialParams_data, ivec2(k % 128, 4 + k / 128), 0).r;"
    "}"
    /* height of the ground at x, z (from the emitter's middle) */
    "float fxGround(vec2 p) {"
    "  vec4 g = materialParams.fxData[12];"
    "  vec2 q = (p - g.xy) / g.z;"
    "  vec2 f = floor(q);"
    "  ivec2 c = ivec2(f);"
    "  f = clamp(q - f, 0.0, 1.0);"
    "  return mix(mix(fxCell(c), fxCell(c + ivec2(1, 0)), f.x),"
    "             mix(fxCell(c + ivec2(0, 1)), fxCell(c + ivec2(1, 1)), f.x), f.y);"
    "}"
    /* each part only looks at the other two directions, so it stirs without
       bunching anything up */
    "vec3 fxStir(vec3 p, float t) {"
    "  return vec3(sin(p.y * 1.7 + t * 1.3) + 0.6 * sin(p.z * 3.1 - t * 1.9 + 1.0),"
    "              sin(p.z * 1.9 - t * 1.1 + 2.0) + 0.6 * sin(p.x * 2.9 + t * 1.7),"
    "              sin(p.x * 1.6 + t * 1.2 + 4.0) + 0.6 * sin(p.y * 3.3 - t * 2.1 + 5.0)) * 0.625;"
    "}"
    "vec3 fxHue(vec3 c, float a) {"
    "  vec3 k = vec3(0.57735);"
    "  float cs = cos(a);"
    "  return max(c * cs + cross(k, c) * sin(a) + k * dot(k, c) * (1.0 - cs), 0.0);"
    "}"
    "void fxNone(inout MaterialVertexInputs material) {"
    "  material.worldPosition = getWorldFromModelMatrix() * vec4(0.0, 0.0, 0.0, 1.0);"
    "  material.tv0 = vec4(0.0); material.tv1 = vec4(0.0); material.tv2 = vec4(0.0);"
    "}"
    "void materialVertex(inout MaterialVertexInputs material) {"
    "  vec3 at = getPosition().xyz;"
    "  vec4 P0 = materialParams.fxData[0]; vec4 P1 = materialParams.fxData[1]; vec4 P2 = materialParams.fxData[2];"
    "  vec4 P4 = materialParams.fxData[4]; vec4 P5 = materialParams.fxData[5]; vec4 P6 = materialParams.fxData[6];"
    "  vec4 P7 = materialParams.fxData[7]; vec4 P8 = materialParams.fxData[8]; vec4 P9 = materialParams.fxData[9];"
    "  vec4 P11 = materialParams.fxData[11]; vec4 P16 = materialParams.fxData[16];"
    /* which birth, and how long ago */
    "  float u = at.z / P0.z;"
    "  float born = u * P0.y;"
    "  float cyc = P1.x;"
    "  float age;"
    "  if (P1.w > 0.5) {"
    "    age = P0.w * P0.x - born;"
    "    if (age < 0.0) { age += P0.x; cyc = cyc - 1.0; }"
    "    if (age > P1.y) { fxNone(material); return; }"
    "  } else age = P1.y - born;"
    "  uint h = fxHash(uint(at.z) + uint(int(cyc) + 2) * 1973u + uint(P1.z) * 26699u);"
    "  float life = mix(P2.x, P2.y, fxRnd(h));"
    "  if (age < 0.0 || age >= life || (P2.w >= 0.0 && age < P2.w)) { fxNone(material); return; }"
    "  float life01 = age / life;"
    /* where it starts and which way it goes */
    "  mat3 R = mat3(materialParams.fxData[17].xyz, materialParams.fxData[18].xyz, materialParams.fxData[19].xyz);"
    "  float r1 = fxRnd(h), r2 = fxRnd(h), r3 = fxRnd(h), r4 = fxRnd(h), r5 = fxRnd(h);"
    "  vec3 ext = materialParams.fxData[3].xyz; float shell = materialParams.fxData[3].w;"
    "  float az = r1 * 6.2831853;"
    "  float cz = r2 * 2.0 - 1.0; float sz = sqrt(max(1.0 - cz * cz, 0.0));"
    "  vec3 ball = vec3(sz * cos(az), cz, sz * sin(az));"
    "  vec3 q = vec3(0.0); vec3 outw = ball;"
    "  if (P2.z > 0.5 && P2.z < 1.5) q = ball * ext * mix(pow(r3, 0.3333), 1.0, shell);"
    "  else if (P2.z > 1.5 && P2.z < 2.5) q = (vec3(r1, r2, r3) - 0.5) * 2.0 * ext;"
    "  else if (P2.z > 2.5) {"
    "    float rr = P2.z > 3.5 ? 1.0 - 0.12 * r3 : sqrt(r3);"
    "    q = vec3(cos(az) * ext.x * rr, (r2 - 0.5) * 2.0 * ext.y, sin(az) * ext.z * rr);"
    "    outw = vec3(cos(az), 0.0, sin(az));"
    "  }"
    "  float sp = r4 * P5.z; float sa = r5 * 6.2831853;"
    "  vec3 dir = vec3(sin(sp) * cos(sa), cos(sp), sin(sp) * sin(sa));"
    "  if (P4.w > 0.5) {"
    "    vec3 o = P4.w > 2.5 ? ball : outw * (P4.w > 1.5 ? -1.0 : 1.0);"
    "    vec3 s1 = normalize(cross(o, abs(o.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));"
    "    dir = o * cos(sp) + (s1 * cos(sa) + cross(o, s1) * sin(sa)) * sin(sp);"
    "  }"
    "  q = R * (q + materialParams.fxData[20].xyz + P4.xyz * u);"
    "  vec3 v = R * dir * mix(P5.x, P5.y, fxRnd(h));"
    "  vec3 axis = R[1];"
    "  vec3 base = vec3(0.0);"
    "  if (P11.w > 0.5) base = fxCurve(2, age / P2.y).xyz;"
    /* move it: the same steps for its whole life, so its path does not depend
       on when it is looked at */
    "  const int STEPS = 24;"
    "  float dt = life / float(STEPS);"
    "  float t0 = materialParams.fxData[10].w - age;"
    "  vec3 air = materialParams.fxData[10].xyz;"
    "  vec3 off = vec3(fxRnd(h), fxRnd(h), fxRnd(h)) * 0.6;"
    "  bool still = false;"
    "  float rest = 1e9;"
    "  float phase = materialParams.fxData[16].x;"
    "  for (int i = 0; i < STEPS; ++i) {"
    "    float t = float(i) * dt;"
    "    if (t >= age || still) break;"
    "    float k = min(dt, age - t);"
    "    float go = P16.y > 0.5 ? fxCurve(1, (t + 0.5 * k) / life).y : 1.0;"
    "    vec3 a = vec3(0.0, P5.w, 0.0);"
    "    vec3 flow = air;"
    "    if (P6.y > 0.0) flow += fxStir((base + q) * P6.z + off, (t0 + t) * phase) * P6.y;"
    "    if (P7.x != 0.0) { float d = length(q); a -= q / max(d, 0.05) * P7.x; }"
    "    float keep = exp(-P6.x * k);"
    /* with drag it is carried by the air; without, the stirring still shows */
    "    v = flow + (v - flow) * keep;"
    "    if (P6.x < 0.01) q += flow * k;"
    "    q += (v * k + 0.5 * a * k * k) * go;"
    "    v += a * k;"
    "    if (P6.w != 0.0) {"
    "      float w = P6.w * k; float c = cos(w); float s = sin(w);"
    "      q = q * c + cross(axis, q) * s + axis * dot(axis, q) * (1.0 - c);"
    "      v = v * c + cross(axis, v) * s + axis * dot(axis, v) * (1.0 - c);"
    "    }"
    "    if (P7.y > 0.5) {"
    "      vec3 w = base + q;"
    "      float g = fxGround(w.xz) + 0.5 * P8.x;"
    "      if (w.y < g && w.y > g - 1.5) {"
    "        q.y += g - w.y;"
    "        if (P7.y > 2.5) { fxNone(material); return; }"
    "        if (P7.y > 1.5) { still = true; v = vec3(0.0); }"
    "        else { if (v.y < 0.0) v.y = -v.y * P7.z; v.xz *= 0.55 + 0.4 * P7.z; if (abs(v.y) < 0.25) v.y = 0.0; }"
    "      }"
    "    }"
    "  }"
    "  vec3 pos = base + q;"
    /* its look now */
    "  vec4 col = fxCurve(0, life01);"
    "  vec4 cv = fxCurve(1, life01);"
    "  float size = mix(P8.x, P8.y, fxRnd(h)) * cv.x;"
    "  float turn = P8.w * (fxRnd(h) * 6.2831853) + P8.z * (fxRnd(h) * 2.0 - 1.0) * age;"
    "  float hue = P11.x * (fxRnd(h) * 2.0 - 1.0);"
    "  if (P11.y != 0.0) { uint hc = fxHash(uint(int(cyc) + 7) * 7919u + (uint(P1.z) >> 4u)); hue += P11.y * (fxRnd(hc) * 2.0 - 1.0); }"
    "  if (hue != 0.0) col.rgb = fxHue(col.rgb, hue * 3.1415927);"
    "  float bright = cv.z * P9.z;"
    "  if (P16.w > 0.0) bright *= 1.0 - P16.w * (0.5 + 0.5 * sin(age * (3.0 + 9.0 * r3) + r4 * 40.0));"
    /* smaller than a dot on the screen: keep the dot and dim it */
    "  mat4 V = getViewFromWorldMatrix();"
    "  vec3 wp = (getWorldFromModelMatrix() * vec4(pos, 1.0)).xyz;"
    "  float dist = max(-(V * vec4(wp, 1.0)).z, 0.02);"
    "  float dots = size * P16.z / dist;"
    "  if (dots < 1.2) { float s = max(dots / 1.2, 1e-3); size /= s; col.a *= s * s; }"
    /* right in front of the eye it would fill the view */
    "  col.a *= smoothstep(0.0, 1.0, dist / max(size * 0.7, 0.05));"
    "  if (size <= 0.0 || col.a * max(bright, 1.0) < 0.002) { fxNone(material); return; }"
    "  vec3 rt = vec3(V[0][0], V[1][0], V[2][0]);"
    "  vec3 up = vec3(V[0][1], V[1][1], V[2][1]);"
    "  vec3 fw = vec3(V[0][2], V[1][2], V[2][2]);"
    "  vec2 c = at.xy; float wide = size; float tall = size;"
    "  if (P7.w > 0.0) {"
    "    vec3 al = v - fw * dot(v, fw);"
    "    float vl = length(al);"
    "    if (vl > 1e-3) {"
    "      up = al / vl; rt = cross(up, fw); turn = 0.0;"
    "      tall = max(size, min(vl * P7.w, size * 40.0));"
    "    }"
    "  } else if (P11.z > 0.5) {"
    "    rt = P11.z > 1.5 ? R[0] : vec3(1.0, 0.0, 0.0);"
    "    up = P11.z > 1.5 ? R[1] : vec3(0.0, 0.0, -1.0);"
    "    fw = cross(rt, up);"
    "  }"
    "  if (P9.x > 5.5 && P9.x < 9.5) c.y += 0.3;"   /* a flame stands on its point */
    "  float cs = cos(turn), sn = sin(turn);"
    "  vec3 x = rt * cs + up * sn; vec3 y = up * cs - rt * sn;"
    /* leaves and paper flutter: they turn their edge to you */
    "  if (P9.x > 12.5 && P9.x < 13.5 || P9.x > 14.5 && P9.x < 15.5) wide *= 0.15 + 0.85 * abs(cos(age * (2.0 + 3.0 * r3) + r5 * 6.28));"
    "  pos += x * (c.x * wide) + y * (c.y * tall);"
    "  material.worldPosition = getWorldFromModelMatrix() * vec4(pos, 1.0);"
    "  float cell = P9.x;"
    "  if (cell > 1.5 && cell < 9.5) cell += floor(r2 * 3.999);"
    "  material.tv0 = vec4(at.x + 0.5, 0.5 - at.y, cell, bright);"
    "  material.tv1 = col;"
    "  vec3 L = materialParams.fxData[14].xyz;"
    "  float gap = 1.0;"
    "  if (materialParams.fxData[12].w > 0.5 && P7.y < 0.5) gap = (pos.y - fxGround(pos.xz)) / max((P9.x > 1.5 && P9.x < 5.5 ? 0.35 : 0.14) * size, 0.02);"
    "  material.tv2 = vec4(dot(L, x), dot(L, y), dot(L, fw), gap);"
    "}";

const char* kFxFrag =
    "void material(inout MaterialInputs material) {"
    "  prepareMaterial(material);"
    "  vec4 c = variable_tv1;"
    "  vec4 P9 = materialParams.fxData[9];"
    "  vec2 uv = variable_tv0.xy;"
    "  float a; vec3 n = vec3(0.0, 0.0, 1.0);"
    "  if (P9.x < -0.5) {"
    "    vec4 s = texture(materialParams_image, uv);"
    "    c.rgb *= s.rgb; a = s.a;"
    "  } else {"
    "    float k = floor(variable_tv0.z + 0.5);"
    "    vec2 cell = vec2(mod(k, 8.0), floor(k / 8.0));"
    "    vec4 s = texture(materialParams_atlas, (cell + clamp(uv, 0.004, 0.996)) / vec2(8.0, 4.0));"
    "    a = s.r;"
    /* a large glow would show the steps of a picture */
    "    if (k < 0.5) { vec2 g = uv * 2.0 - 1.0; float r2 = dot(g, g); float e = max(1.0 - r2, 0.0); a = exp(-3.0 * r2) * e * e; }"
    "    n.xy = s.ba * 2.0 - 1.0;"
    "    n.z = sqrt(max(1.0 - dot(n.xy, n.xy), 0.0));"
    /* flames and bubbles have a second tone: the hot middle, the shine */
    "    c.rgb += c.rgb * s.g + vec3(s.g * s.g * 0.35) * dot(c.rgb, vec3(0.33));"
    "  }"
    "  a *= c.a * smoothstep(0.0, 1.0, variable_tv2.w);"
    "  if (P9.w > 0.0) {"
    "    float d = max((dot(n, variable_tv2.xyz) + 0.45) / 1.45, 0.0);"
    "    vec3 l = materialParams.fxData[15].rgb * (0.8 + 0.2 * n.y) + materialParams.fxData[13].rgb * d;"
    "    c.rgb *= mix(vec3(1.0), l, P9.w);"
    "  }"
    /* premultiplied: the less it covers, the more it only adds light */
    "  material.baseColor = vec4(c.rgb * a * variable_tv0.w, a * (1.0 - P9.y));"
    "}";

float fx_noise(float x, float y, unsigned seed) {
    int xi = (int)std::floor(x), yi = (int)std::floor(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3.f - 2.f * fx); fy = fy * fy * (3.f - 2.f * fy);
    auto h = [&](int a, int b) {
        unsigned v = (unsigned)a * 374761393u + (unsigned)b * 668265263u + seed * 2246822519u;
        v = (v ^ (v >> 13)) * 1274126177u;
        return (float)((v ^ (v >> 16)) & 0xffffff) / 16777215.f;
    };
    float a = h(xi, yi), b = h(xi + 1, yi), c = h(xi, yi + 1), d = h(xi + 1, yi + 1);
    return (a + (b - a) * fx) * (1.f - fy) + (c + (d - c) * fx) * fy;
}
float fx_fbm(float x, float y, unsigned seed) {
    float v = 0.f, k = 0.5f;
    for (int i = 0; i < 5; ++i) { v += fx_noise(x, y, seed + i) * k; x = x * 2.03f + 7.1f; y = y * 2.03f + 3.7f; k *= 0.5f; }
    return v;
}
float fx_smooth(float a, float b, float x) {
    x = std::clamp((x - a) / (b - a), 0.f, 1.f);
    return x * x * (3.f - 2.f * x);
}

/* cover and second tone of picture cell at x, y in -1..1 (y up) */
void fx_shape(int cell, float x, float y, float& a, float& tone) {
    const float r = std::sqrt(x * x + y * y);
    const float edge = 1.f - fx_smooth(0.86f, 0.98f, r);
    a = tone = 0.f;
    if (cell == 0) { float k = std::max(0.f, 1.f - r * r); a = std::exp(-r * r * 3.f) * k * k; }
    else if (cell == 1) { a = 1.f - fx_smooth(0.62f, 0.86f, r); }
    else if (cell >= 2 && cell <= 5) {   /* smoke */
        unsigned s = 11u + (unsigned)cell * 17u;
        float wx = fx_fbm(x * 1.6f + 3.f, y * 1.6f, s) - 0.5f, wy = fx_fbm(x * 1.6f, y * 1.6f + 9.f, s + 5) - 0.5f;
        float d = fx_fbm((x + wx * 1.1f) * 2.1f + 4.f, (y + wy * 1.1f) * 2.1f + 4.f, s + 9);
        float body = 1.f - fx_smooth(0.15f, 0.92f, r + (d - 0.5f) * 0.75f);
        a = body * (0.45f + 0.75f * d);
        a = std::min(a, 1.f) * edge;
    } else if (cell >= 6 && cell <= 9) {   /* a lick of flame, wide below */
        unsigned s = 101u + (unsigned)cell * 13u;
        float up = (y + 1.f) * 0.5f;
        float bend = (fx_noise(up * 2.4f, 0.5f, s) - 0.5f) * 0.75f * up;
        float half = 0.62f * std::pow(std::max(0.f, 1.f - up), 0.62f) * fx_smooth(0.0f, 0.24f, up) + 0.01f;
        float d = std::fabs(x - bend) / half;
        float n = fx_fbm(x * 3.2f + 5.f, y * 1.7f, s + 3);
        float f = 1.f - fx_smooth(0.25f, 1.05f, d + (n - 0.5f) * 1.1f);
        a = f * fx_smooth(0.02f, 0.16f, up) * (1.f - fx_smooth(0.62f, 0.97f, up)) * edge;
        tone = std::pow(std::max(0.f, f), 2.f) * (1.f - up) * 1.1f;
    } else if (cell == 10) {   /* a spark: long, bright in the middle */
        float sx = std::exp(-x * x * 60.f), sy = 1.f - fx_smooth(0.35f, 0.98f, std::fabs(y));
        a = sx * sy;
        tone = std::exp(-x * x * 260.f) * sy;
    } else if (cell == 11) {   /* a star of four rays */
        float ax = std::fabs(x), ay = std::fabs(y);
        float ray = std::exp(-ax * 26.f) * std::pow(std::max(0.f, 1.f - ay), 2.f) + std::exp(-ay * 26.f) * std::pow(std::max(0.f, 1.f - ax), 2.f);
        a = std::min(1.f, ray + std::exp(-r * r * 40.f)) * edge;
        tone = std::exp(-r * r * 60.f);
    } else if (cell == 12) {   /* a ring */
        float d = r - 0.78f;
        a = std::exp(-d * d * 420.f) + 0.28f * std::exp(-d * d * 40.f);
        a *= 1.f - fx_smooth(0.9f, 0.99f, r);
        a = std::min(a, 1.f);
    } else if (cell == 13) {   /* a leaf */
        float t = (y + 0.9f) / 1.8f;
        if (t > 0.f && t < 1.f) {
            float half = 0.52f * std::pow(std::sin(3.14159f * std::pow(t, 0.8f)), 0.85f);
            a = 1.f - fx_smooth(half - 0.05f, half, std::fabs(x));
            float vein = std::fabs(std::fmod(std::fabs(t * 7.f - std::fabs(x) * 3.f), 1.f) - 0.5f);
            tone = 0.18f * (1.f - fx_smooth(0.f, 0.05f, std::fabs(x))) + 0.10f * (1.f - fx_smooth(0.f, 0.12f, vein));
        }
        if (std::fabs(x) < 0.03f && y < -0.6f && y > -0.96f) a = 1.f;
    } else if (cell == 14) {   /* a bubble: thin rim and a shine */
        float rim = std::pow(std::clamp(r / 0.86f, 0.f, 1.f), 7.f) * (1.f - fx_smooth(0.84f, 0.9f, r));
        float dx = x + 0.34f, dy = y - 0.38f;
        float shine = std::exp(-(dx * dx + dy * dy) * 48.f);
        a = std::min(1.f, 0.07f * (1.f - fx_smooth(0.84f, 0.9f, r)) + rim * 0.75f + shine * 0.9f);
        tone = shine;
    } else if (cell == 15) {   /* paper */
        a = (1.f - fx_smooth(0.74f, 0.8f, std::fabs(x))) * (1.f - fx_smooth(0.74f, 0.8f, std::fabs(y)));
    } else if (cell == 16) {   /* a heart */
        float X = x * 1.25f, Y = y * 1.25f + 0.12f;
        float f = X * X + Y * Y - 0.62f;
        float v = f * f * f - X * X * Y * Y * Y;
        a = 1.f - fx_smooth(-0.004f, 0.012f, v);
    }
}

Texture* fx_make_atlas() {
    const int C = 128, W = C * 8, H = C * 4;
    auto* px = new std::vector<unsigned char>((size_t)W * H * 4, 0);
    std::vector<float> A0((size_t)C * C), T0((size_t)C * C), S0((size_t)C * C);
    for (int cell = 0; cell < 17; ++cell) {
        for (int j = 0; j < C; ++j)
            for (int i = 0; i < C; ++i)
                fx_shape(cell, (i + 0.5f) / C * 2.f - 1.f, 1.f - (j + 0.5f) / C * 2.f, A0[(size_t)j * C + i], T0[(size_t)j * C + i]);
        /* which way it faces: the slope of the cover, smoothed, on a ball */
        for (int j = 0; j < C; ++j)
            for (int i = 0; i < C; ++i) {
                float s = 0.f; int n = 0;
                for (int dj = -6; dj <= 6; dj += 2)
                    for (int di = -6; di <= 6; di += 2) {
                        int a = i + di, b = j + dj;
                        if (a >= 0 && b >= 0 && a < C && b < C) s += A0[(size_t)b * C + a];
                        ++n;
                    }
                S0[(size_t)j * C + i] = s / n;
            }
        for (int j = 0; j < C; ++j)
            for (int i = 0; i < C; ++i) {
                auto at = [&](int a, int b) { return S0[(size_t)std::clamp(b, 0, C - 1) * C + std::clamp(a, 0, C - 1)]; };
                float x = (i + 0.5f) / C * 2.f - 1.f, y = 1.f - (j + 0.5f) / C * 2.f;
                float nx = (at(i - 2, j) - at(i + 2, j)) * 5.f + x * 0.45f;
                float ny = (at(i, j + 2) - at(i, j - 2)) * 5.f + y * 0.45f;
                float l = std::sqrt(nx * nx + ny * ny);
                if (l > 0.95f) { nx *= 0.95f / l; ny *= 0.95f / l; }
                size_t p = ((size_t)((cell / 8) * C + j) * W + (cell % 8) * C + i) * 4;
                (*px)[p] = (unsigned char)(std::clamp(A0[(size_t)j * C + i], 0.f, 1.f) * 255.f + 0.5f);
                (*px)[p + 1] = (unsigned char)(std::clamp(T0[(size_t)j * C + i], 0.f, 1.f) * 255.f + 0.5f);
                (*px)[p + 2] = (unsigned char)((nx * 0.5f + 0.5f) * 255.f + 0.5f);
                (*px)[p + 3] = (unsigned char)((ny * 0.5f + 0.5f) * 255.f + 0.5f);
            }
    }
    Texture* t = Texture::Builder().width(W).height(H).levels(5)
        .sampler(Texture::Sampler::SAMPLER_2D).format(Texture::InternalFormat::RGBA8)
        .usage(Texture::Usage::DEFAULT | Texture::Usage::GEN_MIPMAPPABLE).build(*A->engine);
    if (!t) { delete px; return nullptr; }
    t->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(px->data(), px->size(),
        Texture::Format::RGBA, Texture::Type::UBYTE, free_buf, px));
    t->generateMipmaps(*A->engine);
    return t;
}

bool fx_ready() {
    if (g_fx.tried) return g_fx.ok;
    g_fx.tried = true;
    filamat::MaterialBuilder b;
    b.name("EyescireFx")
        .shading(Shading::UNLIT)
        .blending(BlendingMode::TRANSPARENT)
        .culling(backend::CullingMode::NONE)
        .doubleSided(true)
        .depthWrite(false)
        .depthCulling(true)
        .vertexDomain(VertexDomain::OBJECT)
        .platform(kMatPlatform)
        .targetApi(filamat::MaterialBuilder::TargetApi::OPENGL)
        .optimization(kMatOptimize)
        .variable(filamat::MaterialBuilder::Variable::CUSTOM0, "tv0")
        .variable(filamat::MaterialBuilder::Variable::CUSTOM1, "tv1")
        .variable(filamat::MaterialBuilder::Variable::CUSTOM2, "tv2")
        .parameter("fxData", kFxParams, backend::UniformType::FLOAT4, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("data", backend::SamplerType::SAMPLER_2D, backend::SamplerFormat::FLOAT, filamat::MaterialBuilder::ParameterPrecision::HIGH)
        .parameter("atlas", backend::SamplerType::SAMPLER_2D)
        .parameter("image", backend::SamplerType::SAMPLER_2D)
        .materialVertex(kFxVert)
        .material(kFxFrag);
    g_fx.mat = build_package(b, "EyescireFx");
    if (g_fx.mat) g_fx.atlas = fx_make_atlas();
    g_fx.ok = g_fx.mat && g_fx.atlas;
    if (!g_fx.ok) note("particles: material failed");
    return g_fx.ok;
}

/* corners of the first kFxSizes[k] particles: x, y, number */
bool fx_mesh(int k) {
    if (g_fx.vb[k]) return true;
    const uint32_t n = (uint32_t)kFxSizes[k];
    auto* v = new std::vector<float>((size_t)n * 12);
    auto* ix = new std::vector<uint32_t>((size_t)n * 6);
    static const float cx[4] = { -0.5f, 0.5f, 0.5f, -0.5f }, cy[4] = { -0.5f, -0.5f, 0.5f, 0.5f };
    static const uint32_t o[6] = { 0, 1, 2, 0, 2, 3 };
    for (uint32_t i = 0; i < n; ++i) {
        for (int c = 0; c < 4; ++c) {
            float* p = v->data() + ((size_t)i * 4 + c) * 3;
            p[0] = cx[c]; p[1] = cy[c]; p[2] = (float)i;
        }
        for (int c = 0; c < 6; ++c) (*ix)[(size_t)i * 6 + c] = i * 4 + o[c];
    }
    VertexBuffer* vb = VertexBuffer::Builder().vertexCount(n * 4).bufferCount(1)
        .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, 12).build(*A->engine);
    IndexBuffer* ib = IndexBuffer::Builder().indexCount(n * 6).bufferType(IndexBuffer::IndexType::UINT).build(*A->engine);
    if (!vb || !ib) {
        delete v; delete ix;
        if (vb) A->engine->destroy(vb);
        if (ib) A->engine->destroy(ib);
        return false;
    }
    vb->setBufferAt(*A->engine, 0, VertexBuffer::BufferDescriptor(v->data(), v->size() * 4,
        [](void*, size_t, void* u) { delete static_cast<std::vector<float>*>(u); }, v));
    ib->setBuffer(*A->engine, IndexBuffer::BufferDescriptor(ix->data(), ix->size() * 4,
        [](void*, size_t, void* u) { delete static_cast<std::vector<uint32_t>*>(u); }, ix));
    g_fx.vb[k] = vb;
    g_fx.ib[k] = ib;
    return true;
}

/* after destroy_frame: nothing drawn holds a texture any more */
void fx_gc() {
    for (auto it = g_fx.tex.begin(); it != g_fx.tex.end();) {
        if ((uint64_t)A->frameNo - it->second.used > 240) {
            if (it->second.tex) A->engine->destroy(it->second.tex);
            it = g_fx.tex.erase(it);
        } else ++it;
    }
}

void fx_shutdown() {
    for (auto& t : g_fx.tex) if (t.second.tex) A->engine->destroy(t.second.tex);
    for (int k = 0; k < 3; ++k) {
        if (g_fx.vb[k]) A->engine->destroy(g_fx.vb[k]);
        if (g_fx.ib[k]) A->engine->destroy(g_fx.ib[k]);
    }
    if (g_fx.atlas) A->engine->destroy(g_fx.atlas);
    if (g_fx.mat) A->engine->destroy(g_fx.mat);
    g_fx = FxState();
}

/* fb_particles' body; see filament_bridge.h */
void fx_submit(unsigned long long id, int count, const float* p, int np, const float* data, int rev, Texture* image) {
    if (!A || !A->engine || !p || !data || np < kFxParams * 4 || count < 1 || !fx_ready()) return;
    count = std::min(count, kFxSizes[2]);
    int k = count <= kFxSizes[0] ? 0 : (count <= kFxSizes[1] ? 1 : 2);
    if (!fx_mesh(k)) return;
    FxTex& t = g_fx.tex[id];
    t.used = (uint64_t)A->frameNo;
    if (!t.tex) {
        t.tex = Texture::Builder().width(kFxW).height(kFxRows).levels(1)
            .sampler(Texture::Sampler::SAMPLER_2D).format(Texture::InternalFormat::RGBA32F).build(*A->engine);
        t.rev = rev - 1;
        if (!t.tex) return;
    }
    if (t.rev != rev) {
        auto* f = new std::vector<float>(data, data + (size_t)kFxW * kFxRows * 4);
        t.tex->setImage(*A->engine, 0, Texture::PixelBufferDescriptor(f->data(), f->size() * 4,
            Texture::Format::RGBA, Texture::Type::FLOAT,
            [](void*, size_t, void* u) { delete static_cast<std::vector<float>*>(u); }, f));
        t.rev = rev;
    }
    float4 P[kFxParams];
    for (int i = 0; i < kFxParams; ++i) P[i] = float4{ p[i * 4], p[i * 4 + 1], p[i * 4 + 2], p[i * 4 + 3] };
    /* the light on what is lit: the sun and the sky, on the scale where a
       white wall facing the sun is 1 */
    P[13] = float4{ A->sunCol[0], A->sunCol[1], A->sunCol[2], 0.f };
    P[14] = float4{ -A->sunDir[0], -A->sunDir[1], -A->sunDir[2], 0.f };
    P[15] = float4{ g_fog.amb[0], g_fog.amb[1], g_fog.amb[2], 0.f };
    P[16].z = (float)A->height * 0.5f / std::tan((float)A->fov * 0.00872664626f);
    MaterialInstance* mi = g_fx.mat->createInstance();
    mi->setParameter("fxData", P, kFxParams);
    TextureSampler nst(TextureSampler::MinFilter::NEAREST, TextureSampler::MagFilter::NEAREST, TextureSampler::WrapMode::CLAMP_TO_EDGE);
    TextureSampler lin(TextureSampler::MinFilter::LINEAR, TextureSampler::MagFilter::LINEAR, TextureSampler::WrapMode::CLAMP_TO_EDGE);
    TextureSampler mip(TextureSampler::MinFilter::LINEAR_MIPMAP_LINEAR, TextureSampler::MagFilter::LINEAR, TextureSampler::WrapMode::CLAMP_TO_EDGE);
    mi->setParameter("data", t.tex, nst);
    mi->setParameter("atlas", g_fx.atlas, mip);
    mi->setParameter("image", image ? image : g_fx.atlas, lin);
    /* P[21]: the emitter's middle, and how far its particles can get. Layers
       are sorted by their middles, so each is a hair nearer than the last. */
    const float3 c{ p[84], p[85], p[86] };
    const float reach = std::max(p[87], 0.05f);
    float3 eye{ (float)A->eye.x, (float)A->eye.y, (float)A->eye.z };
    float3 to = eye - c;
    float gap = length(to);
    to = gap > 1e-3f ? to / gap : float3{ 0, 1, 0 };
    Box box{ to * ((float)(id & 15) * 0.002f), float3{ reach, reach, reach } };
    g_meshBox = &box;
    g_noReceive = true;
    add_mesh(g_fx.vb[k], g_fx.ib[k], (uint32_t)count * 6, mat4f::translation(c), mi, 0, 5, true, A->drawLayer);
}
