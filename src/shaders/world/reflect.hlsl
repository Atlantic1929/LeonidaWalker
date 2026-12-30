// What shines: reflections, gloss, how far a layer covers the one below
// what a mirrored ray meets. A stand-in: the game looks into its reflection probes, here there is sky over grey ground
static float3 roomLight = 1;                        // a room's light / that of the studio
float3 Around(float3 r, float rough, float inside) {
    float w = 0.04 + rough;
    if (inside > 0.5) {                             // a room: light ceiling, walls, darker floor
        float3 c = lerp(float3(0.20, 0.195, 0.185), float3(0.52, 0.51, 0.49), smoothstep(0.35 - w, 0.35 + w, r.z));
        return roomLight * lerp(float3(0.09, 0.085, 0.08), c, smoothstep(-0.25 - w, -0.25 + w, r.z));
    }
    if (Studio()) {
        float3 up = lerp(float3(0.27, 0.39, 0.57), float3(0.22, 0.33, 0.50), smoothstep(-0.1, 1, r.z));
        return lerp(float3(0.10, 0.095, 0.085), up, smoothstep(-w, w, r.z));
    }
    float3 up = lerp(SkyAt(normalize(float3(r.xy, max(r.z, 0.02)))), Amb(float3(0, 0, 1)), saturate(rough * rough * 1.5));
    return lerp(max(aAmb[0].rgb - aAmb[3].rgb, 0), up, smoothstep(-w, w, r.z));
}
float3 Fresnel(float3 f0, float rough, float nv) {              // the light a surface sends on in all (Karis' fit)
    float4 r = rough * float4(-1, -0.0275, -0.572, 0.022) + float4(1, 0.0425, 1.04, -0.04);
    float a = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    return f0 * (-1.04 * a + r.z) + 1.04 * a + r.w;
}
float Glint(float rough, float nh, float nl, float nv, float vh) {      // GGX lobe x visibility, times pi
    float a = max(rough * rough, 0.006), a2 = a * a, d = nh * nh * (a2 - 1) + 1;
    float g = nl * sqrt(nv * nv * (1 - a2) + a2) + nv * sqrt(nl * nl * (1 - a2) + a2);
    return a2 / (d * d) * 0.5 / max(g, 1e-4);
}
// how far a layer has taken over from the one below: x by the vertices, m by the mask (y: softness squared)
float LayerWeight(float x, float4 mask, float4 channels, float invert, float soft, float a) {
    float m = dot(mask, channels);
    x = saturate(x * (1 + (invert != 0 ? 1 - m : m)));
    x = saturate(x / max(0.01, 1 / soft + (1 - 1 / soft) * x));
    return tlCut == 0 ? x * a : tlCut > 2.5 && a == 0 ? 0 : x;
}
