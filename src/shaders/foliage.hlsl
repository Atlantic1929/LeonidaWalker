// Leaves whose edges are dithered (added to world.hlsl)
// The game drops a leaf's pixel where its noise is above the alpha and lets the frames average out. The noise is shifted by
// the texture position, so leaves behind each other fill each other's gaps. Here: the same noise, spread over the samples
struct PF { float4 c : SV_Target0; float4 d : SV_Target1; float4 a : SV_Target2; float4 n : SV_Target3; float4 s : SV_Target4; uint m : SV_Coverage; };
PF psf(VO i, bool cw : SV_IsFrontFace) {
    GradeAt(i.p.y * grEye.w);
    leaf = true; leafAway = cw;                     // (the game's front is counter-clockwise)
    PO o = ps(i);
    float2 p = i.p.xy + 5.588238 * (float)((((int)(i.uv.y * 10) << 4) | 9) & 63);
    float n = frac(52.9829189 * frac(dot(p, float2(0.0671106, 0.00583715))));
    PF f; f.c = float4(o.c.rgb, 1); f.d = o.d; f.a = o.a; f.n = o.n; f.s = o.s; f.m = 0;
    for (uint k = 0; k < 4; k++) if (frac(n + k * 0.25) < o.c.a) f.m |= 1u << k;
    return f;
}
