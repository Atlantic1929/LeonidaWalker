// Corners the sky's light does not reach
#include "grade.hlsl"

cbuffer B : register(b0) { float4 kRight, kUp, kFwd, kAmb[4], kSize, kCone; };       // size: W, H, radius in pixels, thickness; cone: share, exponent near 0, near 1, height of 5 cm at 1 m
Texture2DMS<float> depth : register(t0); Texture2DMS<float4> light : register(t1); Texture2DMS<float4> normal : register(t2);
Texture2D scene : register(t3); Texture2D direct : register(t4); Texture2D<float> ahead : register(t5); Texture2D bent : register(t6);
struct VO { float4 p : SV_Position; };
VO vs(uint id : SV_VertexID) { VO o; o.p = float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1); return o; }
float far(VO i) : SV_Target { const float a = 0.4 / 39999.6; return 0.4 * 40000.0 / 39999.6 / max(depth.Load(int2(i.p.xy), 0) + a, 1e-9); }
float3 At(float2 px) {                                // x to the right, y down, z ahead
    px = clamp(px, 0.5, kSize.xy - 0.5); float z = ahead.Load(int3(px, 0));
    return float3((px / kSize.xy * 2 - 1) * float2(kRight.w, kUp.w) * z, z);
}
float ACos(float x) { return (-0.698131 * x * x - 0.872664) * x + 1.5707963; }
// the cosine to a sample's direction; one much nearer or farther than the pixel counts less (it is thin, or something else)
float Rise(float3 P, float3 V, float2 px, float low) {
    float3 d = At(px) - P; float w = d.z * kSize.w / P.z; return lerp(dot(d, V) * rsqrt(max(dot(d, d), 1e-12)), low, saturate(w * w));
}
float3 Slice(float3 P, float3 V, float3 N, float2 at, float angle, float u, float radius, inout float open) {
    float2 o; sincos(angle, o.y, o.x); float3 dir = float3(o, 0), side = dir - V * dot(dir, V), ax = cross(dir, V);
    float3 n = N - ax * dot(N, ax) / max(dot(ax, ax), 1e-6); float len = max(length(n), 1e-5), c = saturate(dot(n, V) / len);
    float g = sign(dot(side, n)) * acos(c), s = sin(g), lowA = cos(g + 1.5707963), lowB = cos(g - 1.5707963);
    float r0 = u * 0.5, r1 = u * 0.5 + 0.5; float2 a = round(o * (r0 * r0 * radius + 1.3)), b = round(o * (r1 * r1 * radius + 1.3));
    float h1 = min(ACos(max(max(Rise(P, V, at + a, lowA), Rise(P, V, at + b, lowA)), -1)) - g, 1.5707963);
    float h0 = max(-ACos(max(max(Rise(P, V, at - a, lowB), Rise(P, V, at - b, lowB)), -1)) - g, -1.5707963);
    float A = g + h0, B = g + h1, weight = lerp(len, 1, 0.15);
    open += weight * (2 * c - cos(2 * A - g) - cos(2 * B - g) + 2 * (A + B) * s);
    float t0 = (6 * (sin(h0) + sin(h1)) - sin(3 * A - g) - sin(3 * B - g) + 16 * s - 3 * (sin(A + g) + sin(B + g))) / 12;
    float t1 = (8 * c - cos(3 * A - g) - cos(3 * B - g) - 3 * (cos(A + g) + cos(B + g))) / 12;
    // from "towards the viewer = -z" to this pixel's direction
    float3 f = float3(0, 0, -1), v = cross(f, V), q = float3(o * t0, -t1); float e = dot(f, V);
    return weight * (e < -0.999 ? -q : q * e + cross(v, q) + v * dot(v, q) / (1 + e));
}
float4 cones(VO i) : SV_Target {
    float2 at = i.p.xy; float3 P = At(at); if (P.z > 20000) return float4(0, 0, 0, 1);
    float3 w = normal.Load(int2(at), 0).rgb * 2 - 1; if (dot(w, w) < 0.01) return float4(0, 0, 0, 1);
    w = normalize(w); float3 N = float3(dot(w, kRight.xyz), -dot(w, kUp.xyz), dot(w, kFwd.xyz)), V = -normalize(P);
    // the same part of the screen at any distance, at most 64 pixels; far away it may grow past that
    float r = clamp(kSize.z, 1, 64), t = tanh(min(0.02 * P.z, 10)); r += t * t * (kSize.z - r);
    // the game takes two lines a frame and lets the frames average out; here the lines of eight of its frames at once
    float n0 = frac(52.9829189 * frac(dot(at, float2(0.0671106, 0.00583715)))), n1 = frac(52.9829189 * frac(dot(at.yx + 47, float2(0.0671106, 0.00583715)))); float3 sum = 0;
    for (int k = 0; k < 8; k++) {
        float a = (k + n0) / 8 * 1.5707963, u = frac(n1 + k * 0.618034), open = 0;
        float3 b = Slice(P, V, N, at, a, u, r, open) + Slice(P, V, N, at, a + 1.5707963, u, r, open);
        sum += b * rsqrt(max(dot(b, b), 1e-12)) * max(open * 0.125, 0.01);
    }
    sum /= 8; return float4(kRight.xyz * sum.x - kUp.xyz * sum.y + kFwd.xyz * sum.z, 1);
}
struct TO { float4 c : SV_Target0; };
TO use(VO i) {
    TO o; o.c = 1; int3 at = int3(i.p.xy, 0);
    float3 A = 0; for (int s = 0; s < 4; s++) A += light.Load(at.xy, s).rgb * 0.25;
    if (max(A.r, max(A.g, A.b)) <= 0) return o;
    float3 N = normalize(normal.Load(at.xy, 0).rgb * 2 - 1), b = bent.Load(at).rgb, sum = b; if (dot(b, b) < 1e-6) return o;
    float len = length(b), all = 1; const int2 near[4] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1)};
    for (int k = 0; k < 4; k++) { float3 q = bent.Load(at + int3(near[k], 0)).rgb; float w = dot(N, q) > 0 ? 0.8 : 0; sum += q * w; len += length(q) * w; all += w; }
    len /= all; if (len >= 1) return o;
    float z = ahead.Load(at), e = lerp(kCone.y, kCone.z, saturate(kCone.w / z)), p = pow(max(len, 1e-3), e), open = 1 + kCone.x * (p - 1);
    float3 dir = normalize(sum) * len, n = normalize(lerp(dir / p, N, open)); float c = saturate(1 - open);
    float3 before = max(kAmb[0].rgb + kAmb[1].rgb * N.x + kAmb[2].rgb * N.y + kAmb[3].rgb * N.z, 1e-9);
    float3 after = max(kAmb[0].rgb * (1 - c * c) + (kAmb[1].rgb * n.x + kAmb[2].rgb * n.y + kAmb[3].rgb * n.z) * (1 - c * c * c), 0);
    if (kFwd.w > 0) before = 1, after = 1 - c * c;                                  // in a room
    float3 x = scene.Load(at).rgb; o.c.rgb = max(x - A * (1 - clamp(after / before, 0, 2)), 0) / max(x, 1e-6); o.c = min(o.c, 4);
    return o;
}
