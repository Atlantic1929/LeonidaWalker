// Strands of hair
cbuffer A : register(b0) { row_major float4x4 m; float4 eye, key; float height, lit; uint first, points; float4 colour[64]; float4 shine[64]; };
struct P { float3 p; uint what; uint light; uint up; };
StructuredBuffer<P> strands : register(t0);
Texture3D<float4> Along : register(t1); Texture3D<float4> Around : register(t2); Texture2D<float4> Through : register(t3); Texture3D<float> Seen : register(t4); SamplerState Edge : register(s0);
struct VO { float4 p : SV_POSITION; float3 w : WORLD; float3 t : TANGENT; float cover : COVER; float along : ALONG; float side : SIDE; nointerpolation uint what : WHAT; nointerpolation float3 up : UP; float4 light : LIGHT; };
VO vs(uint v : SV_VertexID, uint i : SV_InstanceID) {
    static const uint2 corner[6] = {uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(0, 1), uint2(1, 0), uint2(1, 1)};
    const uint at = first + i * points, j = v / 6 + corner[v % 6].y; const float side = corner[v % 6].x - 0.5; const P a = strands[at + j];
    const float3 t = normalize(strands[at + min(j + 1, points - 1)].p - strands[at + (j ? j - 1 : 0)].p + 1e-9);
    const float3 to = eye.xyz - a.p; const float3 across = normalize(cross(t, to) + 1e-9); float wide = (a.what & 0xFFFF) * 2e-8; const float least = length(to) * height;
    VO o; o.cover = saturate(wide / least); wide = max(wide, least); o.w = a.p + across * side * wide; o.p = mul(float4(o.w, 1), m); o.t = t; o.along = (a.what >> 16 & 255) / 255.0; o.side = side * 2; o.what = strands[at].what; o.up = normalize((float3(a.up & 255, a.up >> 8 & 255, a.up >> 16 & 255) - 128) / 127);
    o.light = float4(a.light & 255, a.light >> 8 & 255, a.light >> 16 & 255, a.light >> 24) / 255.0; return o;
}
// The game's light on hair (TL_PS_PBR_MATERIAL_HAIR): Chiang's model. Light goes four ways: off the strand, through it, through it with one turn
// inside, and with more. Its tables have how each spreads along the strand (Along) and around it (Around). s: roughness, how clear.
// Returns the light sent to the eye for light of 1 a square metre.
float3 Strand(float3 c, float2 s, float3 n, float3 t, float3 up, float3 v, float3 l) {
    const float r = s.x, k = 0.5 + 0.0266667 * floor(7.5 * s.y + 0.5), tl = dot(t, l), tv = dot(t, v), cl = sqrt(saturate(1 - tl * tl)); const float3 b = normalize(cross(t, n) + 1e-6);
    const float2 vp = float2(dot(n, v), dot(b, v)), lp = float2(dot(n, l), dot(b, l)); const float around = clamp(dot(lp, vp) * rsqrt(max(dot(lp, lp) * dot(vp, vp), 1.2e-7)), -1, 1);
    const float4 f = Through.SampleLevel(Edge, float2(tv * tv, 0.5), 0); const float off = f.x; const float3 g = log2(max(c, 1e-7)), into = exp2(-0.0478501 * f.w * g * g);
    const float3 a1 = (1 - off) * (1 - off) * into, a2 = off * into * a1, a3 = off * into * a2 / max(1e-4, 1 - off * into), ka = k * a1;
    const float r1 = 0.25 + 0.5 * r, r2 = 0.25 + 0.5 * r1; const float2 at = float2(tl, tv) * 0.5 + 0.5;       // wider for light that met other strands before
    const float4 m0 = Along.SampleLevel(Edge, float3(at, r), 0), m1 = Along.SampleLevel(Edge, float3(at, r1), 0), m2 = Along.SampleLevel(Edge, float3(at, r2), 0);
    const float x = saturate(tv * tv * abs(tv)), y = 0.484127 * (around * 0.5 + 0.5), z = clamp(vp.y * rsqrt(max(1 - tv * tv, 1.2e-7)), -1, 1) * 0.5 + 0.5, q = 0.15915494;
    float3 w = Around.SampleLevel(Edge, float3(x, y + 0.515873, z), 0).xyz, e = Around.SampleLevel(Edge, float3(x, y, z), 0).xyz;
    w.x += 0.333 * (0.31831 * cl - w.x); w.z += 0.25 * (cl - w.z); e = lerp(e, w, float3(0.333, 0.333, 0.25));
    const float3 once = a1 * m0.y * e.y + a2 * m0.z * e.z + a3 * m0.w * q, twice = off * m1.x * w.x + a1 * m1.y * w.y + a2 * m1.z * w.z + a3 * m1.w * q, more = q * (off * m2.x + a1 * m2.y + a2 * m2.z + a3 * m2.w + ka * ka * cl);
    const float3 seen = float3(Seen.SampleLevel(Edge, float3(c.r, k, r), 0), Seen.SampleLevel(Edge, float3(c.g, k, r), 0), Seen.SampleLevel(Edge, float3(c.b, k, r), 0));
    const float side = saturate(dot(up, l)) * saturate(around + 1); return ((once + ka * twice + ka * ka * more) * seen + off * m0.x * e.x) * side * (1.5 - 0.5 * side);
}
float3 Sky(float up) { return lerp(float3(0.16, 0.15, 0.15), float3(0.42, 0.46, 0.54), 0.5 + 0.5 * up); }
struct PO { float4 c : SV_TARGET0; uint cover : SV_Coverage; };
PO ps(VO i) {
    const uint2 px = uint2(i.p.xy); const uint h = (px.x * 1973 + px.y * 9277 + (i.what >> 26) * 26699) * 2654435761u; const float chance = (h >> 8 & 1023) / 1024.0;
    const uint n = min(4, (uint)(i.cover * 4 + chance)); if (!n) discard; const uint turn = h >> 20 & 3; uint bits = (1u << n) - 1; bits = (bits << turn | bits >> (4 - turn)) & 15;
    const uint kind = i.what >> 24 & 3; const float x = i.along * 15; const uint k = min(14, (uint)x) + kind * 16; const float3 c = lerp(colour[k].rgb, colour[k + 1].rgb, saturate(x - (k & 15))); const float2 s = lerp(shine[k].xy, shine[k + 1].xy, saturate(x - (k & 15)));
    const float3 t = normalize(i.t), v = normalize(eye.xyz - i.w), l = key.xyz, front = normalize(v - t * dot(t, v) + 1e-6), across = normalize(cross(t, v) + 1e-6), nn = normalize(across * i.side + front * sqrt(saturate(1 - i.side * i.side)));
    const float3 open = i.light.yzw * 2 - 1; const float sky = i.light.x, sun = saturate(sky + dot(open, l) * 0.9), shadow = sun * sun * (3 - 2 * sun);
    float3 r = Strand(c, s, nn, t, normalize(i.up), v, l) * float3(1.0, 0.97, 0.92) * (1.25 * 3.14159265) * shadow;
    // light from all around, as the game takes it, with this studio's sky
    const float tv = dot(t, v), off = Through.SampleLevel(Edge, float2(tv * tv, 0.5), 0).x, a = s.x * s.x, near = sqrt(0.5333 * sky), nv = saturate(dot(nn, v)); const float4 e = s.x * float4(-1, -0.0275, -0.572, 0.022) + float4(1, 0.0425, 1.04, -0.04); const float2 ab = float2(-1.04, 1.04) * (min(e.x * e.x, exp2(-9.28 * nv)) * e.x + e.y) + e.zw;
    const float shiny = (0.046461 * ab.x + ab.y) * saturate(lerp(0.55 + 0.65 * a, 1.4 + 0.16 * a, a) * (0.3 + 1.4 * near)), much = (0.31831 + 0.68169 * exp2(-7.21348 * (1 - s.x) * (1 - 0.5 * (1 - off + sqrt(saturate(1 - tv * tv)))))) * (0.195 + 0.91 * near);
    r += c * Sky(normalize(open + i.up * 0.5 + 1e-4).z) * much * (1 - shiny) + Sky(reflect(-v, nn).z) * shiny * sky;
    r = lerp(r, float3(1, 0.6, 0.15), lit * 0.25); r = r * 1.15 / (1 + 0.3 * max(r.r, max(r.g, r.b)));
    PO o; o.c = float4(r <= 0.0031308 ? r * 12.92 : 1.055 * pow(max(r, 1e-6), 1 / 2.4) - 0.055, 1); o.cover = bits; return o;
}
