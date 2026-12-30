// Bloom, and the last pass: everything is brought into the range of the screen
#include "grade.hlsl"

cbuffer B : register(b0) { float4 k, k2; };         // 1 / size of the source, strength; last: the exposure in stops, its least, strength, how much of the surroundings'
Texture2D t0 : register(t0); Texture2D t1 : register(t1); Texture2D t2 : register(t2); SamplerState smp : register(s0);
struct VO { float4 p : SV_Position; float2 uv : TEXCOORD0; };
VO vs(uint id : SV_VertexID) { VO o; o.uv = float2(id == 1 ? 2 : 0, id == 2 ? 2 : 0); o.p = float4(o.uv.x * 2 - 1, 1 - o.uv.y * 2, 0, 1); return o; }
Texture2DMS<float4> many : register(t0); Texture2DMS<float4> manyDirect : register(t1);
// The samples of a pixel become one. A sample counts less the brighter it is: else one lamp in a corner of it is the whole pixel
// (the game's frames average out here, how is not known). The direct sunlight goes by the same shares
struct JO { float4 c : SV_Target0; float4 d : SV_Target1; };
JO join(VO i) {
    uint W, H, n; many.GetDimensions(W, H, n); JO o; o.c = o.d = 0; float sum = 0; int2 at = int2(i.p.xy);
    for (uint s = 0; s < n; s++) { float3 c = min(max(many.Load(at, s).rgb, 0), 60000); float w = 1 / (1 + max(c.r, max(c.g, c.b))); o.c.rgb += c * w; o.d.rgb += manyDirect.Load(at, s).rgb * w; sum += w; }
    o.c.rgb /= sum; o.d.rgb /= sum; o.c.a = 1; o.d.a = manyDirect.Load(at, 0).a; return o;      // (d.a: where the shadow ray starts, rt_shadow.hlsl; of the sample whose depth it takes)
}
float3 T(float2 uv, float x, float y) { return t0.SampleLevel(smp, uv + float2(x, y) * k.xy, 0).rgb; }
float4 down(VO i) : SV_Target {
    float2 u = i.uv; float3 c = T(u, 0, 0) * 0.125;
    c += (T(u, -1, -1) + T(u, 1, -1) + T(u, -1, 1) + T(u, 1, 1)) * 0.125;
    c += (T(u, 0, -2) + T(u, -2, 0) + T(u, 2, 0) + T(u, 0, 2)) * 0.0625;
    c += (T(u, -2, -2) + T(u, 2, -2) + T(u, -2, 2) + T(u, 2, 2)) * 0.03125;
    return float4(c, 1);
}
float4 up(VO i) : SV_Target {
    float2 u = i.uv;
    float3 c = T(u, 0, 0) * 0.25 + (T(u, 1, 0) + T(u, -1, 0) + T(u, 0, 1) + T(u, 0, -1)) * 0.125 + (T(u, 1, 1) + T(u, -1, 1) + T(u, 1, -1) + T(u, -1, -1)) * 0.0625;
    return float4(c, k.z);
}
float4 last(VO i) : SV_Target {      // PS_Composite: gradient, bloom, tone curve; and a noise of one step of the screen's 256
    GradeAt(i.uv.y); float3 x = max(t0.Load(int3(i.p.xy, 0)).rgb, 0) * grade; float n = frac(52.9829189 * frac(dot(i.p.xy, float2(0.0671106, 0.00583715)))) - 0.5;
    // The exposure moves a part of the way to the one the surroundings would get by themselves (Exposure.curve.perPixel.*:
    // 6.9 - 10 - 1.15 ln(cd/m2) stops), so what glows is held back and what is in the dark comes up
    float L = dot(t1.SampleLevel(smp, i.uv, 0).rgb, float3(0.2125, 0.7154, 0.0721)) * exp2(-k.x) * k2.x, own = clamp(-3.1 - 1.15 * log(clamp(L, 1e-6, 1e5)), k.y, 32);
    x = (x + t2.SampleLevel(smp, i.uv, 0).rgb * k.z) * exp2((own - k.x) * k.w);
    return float4(saturate(FinishLit(x) + n / 255), 1);
}
float4 copy(VO i) : SV_Target { return float4(saturate(t0.Load(int3(i.p.xy, 0)).rgb), 1); }
