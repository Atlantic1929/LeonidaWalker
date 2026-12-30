// Ground raised by its height maps near the camera, after the game's MST_DS_TerrainTransform (the variant for "usetessellation"):
// triangles are split by their size on the screen, then each point moves along its normal by the heights of the four layers.
// Goes behind world.hlsl. The vertex shader has no constants: Direct3D 12 gives their places to the domain shader (d3d12_layer.cpp)
cbuffer H : register(b9) { float4 hsCam; float4 hsHow; row_major float4x4 hsView; };      // the camera, how many pieces a metre at 1 m gets; the way it goes out (x scale, y shift), z most pieces, w unused

VO raisedvs(VI i) {
    VO o; o.w = float3(dot(i.r0, float4(i.p, 1)), dot(i.r1, float4(i.p, 1)), dot(i.r2, float4(i.p, 1))); o.p = float4(o.w, 1);
    o.n = float3(dot(i.r0.xyz, i.n), dot(i.r1.xyz, i.n), dot(i.r2.xyz, i.n)); o.tg = float4(dot(i.r0.xyz, i.tg.xyz), dot(i.r1.xyz, i.tg.xyz), dot(i.r2.xyz, i.tg.xyz), i.tg.w);
    o.uv = i.uv; o.wt = i.wt; o.vt = i.vt; o.vx = i.vx; o.uv2 = i.uv2; o.uv1 = i.uv1; o.fd = i.fd; o.tn = i.tn; o.sc = length(float3(i.r0.x, i.r1.x, i.r2.x));
    return o;
}
struct Pieces { float edge[3] : SV_TessFactor; float inside : SV_InsideTessFactor; };
// both triangles at an edge must come to the same number: only what the edge's ends hold goes in
float Split(VO a, VO b) {
    const float d = max(length((a.w + b.w) * 0.5 - hsCam.xyz), 0.01), far = saturate(d * hsHow.x + hsHow.y);
    return lerp(lerp(clamp(length(a.w - b.w) / d * hsCam.w, 1, hsHow.z), 1, far), 1, 1 - (a.wt.a + b.wt.a) * 0.5);      // wt.a: how much the ground may move here
}
Pieces raisedcut(InputPatch<VO, 3> p) {
    Pieces o; float4 most = -1e9;                                  // beside the picture (a metre to spare, for what moves): not drawn at all
    for (uint k = 0; k < 3; k++) { const float4 q = mul(float4(p[k].w, 1), hsView); const float e = abs(q.w) * 0.02 + 2.5; most = max(most, float4(q.w + q.x, q.w - q.x, q.w + q.y, q.w - q.y) + e); }
    if (any(most < 0)) { o.edge[0] = o.edge[1] = o.edge[2] = o.inside = 0; return o; }
    o.edge[0] = Split(p[1], p[2]); o.edge[1] = Split(p[2], p[0]); o.edge[2] = Split(p[0], p[1]); o.inside = max(o.edge[0], max(o.edge[1], o.edge[2])); return o;
}
[domain("tri")] [partitioning("fractional_odd")] [outputtopology("triangle_cw")] [outputcontrolpoints(3)] [patchconstantfunc("raisedcut")] [maxtessfactor(15)]
VO raisedhs(InputPatch<VO, 3> p, uint k : SV_OutputControlPointID) { return p[k]; }

[domain("tri")] VO raisedds(Pieces c, float3 b : SV_DomainLocation, const OutputPatch<VO, 3> p) {
#define MIX(f) (p[0].f * b.x + p[1].f * b.y + p[2].f * b.z)
    precise VO o; o.w = MIX(w); o.n = MIX(n); o.uv = MIX(uv); o.wt = MIX(wt); o.vt = MIX(vt); o.vx = MIX(vx); o.uv2 = MIX(uv2); o.uv1 = MIX(uv1); o.tg = MIX(tg); o.fd = p[0].fd; o.tn = p[0].tn; o.sc = p[0].sc; o.p = 0;
    float gone = saturate(length(o.w - hsCam.xyz) * hsHow.x + hsHow.y), much = (1 - gone * gone) * o.wt.a; precise float up = 0;
    [branch] if (much > 0) {
        float4 w = float4(o.wt.rgb, saturate(1 - o.wt.r - o.wt.g - o.wt.b));
        [branch] if (raise.y > 0.5) { float2 lu = MapUV(o, lookupSet); float3 l = bnoise.SampleLevel(smp, lookupClamp == 1 ? saturate(lu) : lu, 0).rgb; w = lerp(float4(l, saturate(1 - l.r - l.g - l.b)), w, o.vt.a); }
        const float4 h = float4(mat0.SampleLevel(smp, SetUV(o, uvSet.x), 0).b, mat1.SampleLevel(smp, SetUV(o, uvSet.y), 0).b, mat2.SampleLevel(smp, SetUV(o, uvSet.z), 0).b, mat3.SampleLevel(smp, SetUV(o, uvSet.w), 0).b);
        float4 t = saturate(max((h - hOffset) * hScale, 0.01) * w);                      // the weights as they are seen (surface.hlsl) ...
        t = pow(max(t / max(max(max(t.x, t.y), max(t.z, t.w)), 1e-5), 1e-5), power) - 0.001; t = saturate(t / max(dot(t, 1), 1e-5)) * raiseOwn;
        w = t + saturate(1 - dot(t, 1)) * w;                                             // ... for the layers that ask for them, the plain ones for the rest
        up = dot(0.8 * raiseBy * w, h - 1 + raiseFrom) * much;
        [branch] if (aWet.y > 0.1) {                                                     // puddles fill the hollows and lie flat
            float2 m = float2((o.w.x + 13312) / 18432, (11264 - o.w.y) / 20992); float c0 = all(m > 0) && all(m < 1) ? puddleMap.SampleLevel(smp, m, 0).r : 0, k = saturate((aWet.y - 0.1) / 0.9);
            float pool = k * k * saturate((lerp(-0.5, 1, c0) + noiseB.SampleLevel(smp, o.w.xy * 0.06, 0).r * 2 - 1) * saturate(20 * c0));
            up *= 1 - saturate(4 * (pool * (1 - saturate(50 * up) * o.wt.a) - 0.2539));
        }
    }
    const float3 n = normalize(o.n); o.w += n * up;
    // the shadow ray meets the ground as it is in the models: where this one lies lower, it starts beyond it (rt_shadow.hlsl)
    o.tn.g = up < 0 ? min((0.03 - up) / max(dot(n, sun.xyz), 0.08), 2) : 0;
    o.p = mul(float4(o.w, 1), viewProj);
    return o;
}
