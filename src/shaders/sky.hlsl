// Sky, sun, moon, stars (added to world.hlsl)
// The dome, before everything else: the sky's picture, sun, moon, and stars. The game draws its stars from textures
// (textures.rpf skydome); here they are points strewn over a cube
struct SO { float4 p : SV_POSITION; float2 q : TEXCOORD0; };
SO skyvs(uint id : SV_VertexID) { SO o; o.q = float2(id == 1 ? 3 : -1, id == 2 ? 3 : -1); o.p = float4(o.q, 0, 1); return o; }
float3 Stars(float3 d) {
    float3 a = abs(d); float m = max(a.x, max(a.y, a.z)); float2 u = a.x == m ? d.yz / d.x : a.y == m ? d.xz / d.y : d.xy / d.z;
    float2 g = u * 90, c = floor(g); float s = a.x == m ? 1 : a.y == m ? 2 : 3;
    float3 r = frac(sin(float3(dot(float3(c, s), float3(127.1, 311.7, 74.7)), dot(float3(c, s), float3(269.5, 183.3, 246.1)), dot(float3(c, s), float3(113.5, 271.9, 124.6)))) * 43758.5453);
    float2 o = frac(g) - 0.2 - 0.6 * r.xy;
    float b = pow(r.z, 14) * exp(-dot(o, o) * 220);
    return b * lerp(float3(0.55, 0.63, 1), float3(1, 0.85, 0.7), r.x);
}
PO skyps(SO i) {
    GradeAt(i.p.y * grEye.w);
    PO o; o.a = o.n = o.s = 0; o.d = 0;
    float3 d = normalize(aFwd.xyz + aRight.xyz * i.q.x + aUp.xyz * i.q.y), c = SkyAt(d);
    float over = smoothstep(-0.004, 0.004, d.z);
    float s = dot(d, aSunDir.xyz), mo = dot(d, aMoonDir.xyz);
    float es = 0.12 * (1 - aSunDir.w), em = 0.05 * (1 - aMoonDir.w);
    float inMoon = smoothstep(aMoonDir.w - em, aMoonDir.w + em, mo);
    if (aSunDisc.w > 0) c += Stars(d) * aSunDisc.w * 0.6 * over * saturate(d.z * 4) * (1 - inMoon);
    c += aSunDisc.rgb * smoothstep(aSunDir.w - es, aSunDir.w + es, s) * over + aMoonDisc.rgb * inMoon * over;
    if (aRay.w > 0.5) c = HazeOver(c, d, 0, aFog.x * min((aFog.z - HazeSum(cam.z)) / max(d.z, 0.002), 40000));
    o.c = float4(Bright(c), 1);
    return o;
}
// the picture's luminance (lamps.cpp reads it back)
float mps(SO i) : SV_Target0 {
    float s = 0;
    for (uint k = 0; k < 16; k++) {
        float2 uv = (floor(i.p.xy) + (float2(k & 3, k >> 2) + 0.5) * 0.25) / float2(64, 36);
        s += dot(min(tex.SampleLevel(smp, uv, 0).rgb, 11.2), float3(0.2125, 0.7154, 0.0721));
    }
    return s / 16;
}
