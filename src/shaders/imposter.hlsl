// Pictures of plants far away (added to world.hlsl)
// Plants far away, after the game's VS_Octa / PS_Octa. A plant is photographed from 8 x 8 sides, spread over the upper half of
// the directions (a hemisphere unfolded to a square). The card faces the camera; the three pictures nearest to its direction are
// mixed by their closeness (the corners of the triangle it falls in), each laid on the card as seen from its own side and
// shifted by the stored depth, so they agree on where a branch is. colour2: centre, nrmScale: radius, tdLow: up axis.
// Its numbers: visualsettings.dat, imposter.trees (weightScale*, gbuffDiffuseScale*, gbuffScale*). Left out: the plant's tint, the
// offset and gain of the coverage (set while running, not found), wind.
struct IO { float4 p : SV_POSITION; float3 w : TEXCOORD0; nointerpolation float3 c : TEXCOORD1; nointerpolation float4 eye : TEXCOORD2;
    nointerpolation float4 a0 : TEXCOORD3; nointerpolation float4 b0 : TEXCOORD4; nointerpolation float4 a1 : TEXCOORD5; nointerpolation float4 b1 : TEXCOORD6;
    nointerpolation float4 a2 : TEXCOORD7; nointerpolation float4 b2 : TEXCOORD8; nointerpolation float3 wt : TEXCOORD9;
    nointerpolation float3 X : TEXCOORD10; nointerpolation float3 Y : TEXCOORD11; nointerpolation float3 Z : TEXCOORD12; nointerpolation float fd : TEXCOORD13; };
void Side(float2 c, float3 X, float3 Y, float3 Z, float3 U, float2 size, out float4 a, out float4 b) {      // picture c: its axes on the card
    float2 d = float2(c.x - c.y, c.x + c.y) / 7 - float2(0, 1);
    float3 l = normalize(float3(d, (1 - abs(d.x) - abs(d.y)) * 8 / 7 - 1.0 / 7));
    float3 F = X * l.x + Y * l.y + Z * l.z, R = normalize(cross(U, F));
    a = float4(R / size.x, c.x); b = float4(cross(R, F) / size.y, c.y);
}
IO ivs(VI i) {
    IO o;
    float3 X = float3(i.r0.x, i.r1.x, i.r2.x), Y = float3(i.r0.y, i.r1.y, i.r2.y), Z = float3(i.r0.z, i.r1.z, i.r2.z);
    float2 grow = float2(length(X), length(Z));
    X = normalize(X); Y = normalize(Y); Z = normalize(Z);
    float3 U = tdLow < 0.5 ? X : tdLow < 1.5 ? Y : Z;
    float4 m = float4(colour2, 1);
    o.c = float3(dot(i.r0, m), dot(i.r1, m), dot(i.r2, m));
    float3 eye = cam.xyz;                              // there are no pictures from below: at most 1 : 7 up
    if (o.c.z > eye.z) eye.z = max(eye.z, o.c.z - length(o.c - eye) / 7);
    float3 V = normalize(eye - o.c), l = float3(dot(V, X), dot(V, Y), saturate((dot(V, Z) + 1.0 / 14) * 14 / 15));
    l = normalize(l); l.xy /= abs(l.x) + abs(l.y) + l.z;
    float2 g = saturate(float2(1 + l.x + l.y, 1 - l.x + l.y) / 2) * 7, c = min(floor(g), 6), f = g - c;
    bool low = f.x + f.y <= 1;
    float2 q = low ? f : 1 - f.yx;
    o.wt = float3(q, 1 - q.x - q.y);
    // the nearest picture gains weight towards the rim of the square, where neighbours differ most, and far away
    float dist = length(eye - o.c), top = max(o.wt.x, max(o.wt.y, o.wt.z)), least = min(o.wt.x, min(o.wt.y, o.wt.z)), mid = 1 - top - least;
    float gain = lerp(1, 10, saturate((dist - 300) / 1700)) * 2 / 7 * (top - 1.0 / 3) * max(abs(g.x - 3.5), abs(g.y - 3.5));
    float w1 = saturate(top + gain), w2 = saturate(mid - gain / 2), w3 = saturate(1 - w1 - w2);
    float3 was = o.wt;
    o.wt = was == top ? w1 : was == least ? w3 : w2;
    if (was.x == top && was.y == top) o.wt.y = w2;            // (a tie: one of them)
    uint tw, th; tex.GetDimensions(tw, th);
    float2 size = 2 * nrmScale * grow * float2((float)tw / th, 1);
    Side(c + float2(1, 0), X, Y, Z, U, size, o.a0, o.b0);
    Side(c + float2(0, 1), X, Y, Z, U, size, o.a1, o.b1);
    Side(low ? c : c + 1, X, Y, Z, U, size, o.a2, o.b2);
    float3 R = normalize(cross(U, V)), T = cross(V, R);
    o.w = o.c + R * (i.uv.x * size.x / 2) + T * (i.uv.y * size.y / 2);
    o.p = mul(float4(o.w, 1), viewProj);
    o.eye = float4(eye, nrmScale * grow.x);
    o.X = X; o.Y = Y; o.Z = Z; o.fd = i.fd;
    return o;
}
struct PI { float4 c : SV_Target0; float4 d : SV_Target1; float4 a : SV_Target2; float4 n : SV_Target3; float4 s : SV_Target4; uint m : SV_Coverage; float z : SV_Depth; };
float2 On(float3 p, float4 a, float4 b) { return float2(dot(p, a.xyz), dot(p, b.xyz)) + 0.5; }
float2 Cell(float2 uv, float4 a, float4 b) { return (saturate(uv) + float2(a.w, b.w)) / 8; }
// one picture in full: colour (linear light) and coverage, normal. Each is made into a colour before they are mixed: the weights may add
// up to more than 1, which would shift the zero of the two colour differences.
void Picture(float2 uv, float w, float3 up, inout float4 col, inout float3 nrm, inout float2 mat2) {      // mat2: gloss, what comes through
    float3 a = tex.Sample(smp, uv).rgb, n = nrm0.Sample(smp, uv).rgb * 2 - 1;
    const float4 c = tex1.Sample(smp, uv); float2 b = c.rg - 0.501961; mat2 += w * c.ba;
    col += w * float4(saturate(float3(a.b + 1.4 * b.g, a.b - 0.343 * b.r - 0.711 * b.g, a.b + 1.765 * b.r)), a.g);
    nrm += w * (dot(abs(n), 1) < 1e-4 ? up : normalize(n));
}
PI ips(IO i) {
    GradeAt(i.p.y * grEye.w);
    if (i.fd != 0) {
        uint2 q = uint2(i.p.xy) & 3;
        const float bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
        float d = (bayer[q.y * 4 + q.x] + 0.5) / 16;
        clip(i.fd > 0 ? (1 - i.fd) - d : d + i.fd);
    }
    leaf = true;
    float3 p = i.w - i.c, ray = normalize(i.w - i.eye.xyz) * i.eye.w;
    float2 u0 = On(p, i.a0, i.b0), u1 = On(p, i.a1, i.b1), u2 = On(p, i.a2, i.b2);
    float2 e0 = On(p - ray, i.a0, i.b0) - u0, e1 = On(p - ray, i.a1, i.b1) - u1, e2 = On(p - ray, i.a2, i.b2) - u2;
    // where along the ray the plant is: mean of the pictures' depths (0: a radius nearer, 1: farther than the card)
    float2 s0 = tex.SampleBias(smp, Cell(u0, i.a0, i.b0), 1 + 3 * (1 - i.wt.x)).rg;
    float2 s1 = tex.SampleBias(smp, Cell(u1, i.a1, i.b1), 1 + 3 * (1 - i.wt.y)).rg;
    float2 s2 = tex.SampleBias(smp, Cell(u2, i.a2, i.b2), 1 + 3 * (1 - i.wt.z)).rg;
    float3 cover = float3(s0.g, s1.g, s2.g) * i.wt;
    float all = cover.x + cover.y + cover.z;
    clip(all - 1e-4);
    float t = clamp(2 * dot(cover, 0.5 - float3(s0.r, s1.r, s2.r)) / (all + 1e-4), -1, 1);
    u0 = Cell(u0 + e0 * t, i.a0, i.b0); u1 = Cell(u1 + e1 * t, i.a1, i.b1); u2 = Cell(u2 + e2 * t, i.a2, i.b2);
    float4 a = 0; float3 n = 0; float2 g = 0;
    Picture(u0, i.wt.x, float3(0, 0, 1), a, n, g); Picture(u1, i.wt.y, float3(0, 0, 1), a, n, g); Picture(u2, i.wt.z, float3(0, 0, 1), a, n, g);
    const float far = saturate((length(i.eye.xyz - i.c) - 100) / 1000), thin = saturate(g.y + 0.7 * far), rough = saturate(1 - g.x);      // (gbuffTranslucencyOffset)
    float3 lin = lerp(1, float3(0.6, 0.8, 0.8), far) * a.rgb;
    n = dot(abs(n), 1) < 1e-4 ? i.Z : normalize(i.X * n.x + i.Y * n.y + i.Z * n.z);
    PI o; o.a = o.n = o.s = 0;
    float3 at = i.w - ray * t;
    float4 h = mul(float4(at, 1), viewProj);
    o.z = saturate(h.z / h.w);
    UnderClouds(at); const float3 S = SunDir(), v = normalize(cam.xyz - at), half0 = normalize(v + S);
    const float back = Through(thin, n, v, S), nl = saturate(dot(n, S)), nv = max(dot(n, v), 1e-3), vh = saturate(dot(v, half0));
    float3 amb = lin * Amb(n) + Around(reflect(-v, n), rough, 0) * Fresnel(0.04, rough, nv);
    float3 dir = SunL() * (lin * (nl * front * (1 - 0.5 * pow(1 - nl, 5)) + back) + (0.04 + 0.96 * pow(1 - vh, 5)) * Glint(rough, saturate(dot(n, half0)), nl, nv, vh) * nl);
    o.c = float4(Bright(Haze(amb + dir, at)), 1);
    o.d = float4(max(o.c.rgb - Bright(Haze(amb, at)), 0), 1); o.a = float4(Thinned(amb, at), 1); o.n = float4(n * 0.5 + 0.5, 1);
    float r = frac(52.9829189 * frac(dot(i.p.xy, float2(0.0671106, 0.00583715))));
    o.m = 0;
    for (uint k = 0; k < 4; k++) if (frac(r + k * 0.25) < a.a) o.m |= 1u << k;
    return o;
}
