// Surfaces that give light: signs, screens, bulbs
// what a shining surface sends out (standard_emissive*, signs_emissive); a bulb takes its lamp's colour
float3 Glow(VO i, float nv) {
    const bool bulb = i.tn.a > 0 && i.tn.a < 0.012;
    const float set = gHow.x > 3.5 ? gHow.x - 4 : gHow.x;        // + 4: the map holds plain values, not colours
    float2 g = set > 0.5 && set < 1.5 ? i.uv1 : i.uv;
    float3 e = glowTex.Sample(smp, float2(g.x * gHow.y - g.y * gHow.z, g.y * gHow.y + g.x * gHow.z)).rgb; e = (gHow.x > 3.5 ? e : Lin(e)) * gCol.rgb * (bulb ? Lin(i.tn.rgb) : 1);
    if (gOver.w > 1.5) e *= i.vt.rgb;
    if (set > 1.5) {
        float3 what = Lin(screenTex.Sample(smp, i.uv1).rgb);
        [branch] if (gOver.w % 2 > 0.5) {
            float4 o = overTex.Sample(smp, i.uv2 + gOver.xy * aWet.z); o.rgb = Lin(o.rgb); float3 both = 1 - (1 - saturate(o.rgb)) * (1 - saturate(what));
            what = lerp(what, gOver.z < 0.5 ? o.rgb : gOver.z < 1.5 ? min(o.rgb, what) : gOver.z < 2.5 ? o.rgb * what : gOver.z < 3.5 ? both : gOver.z < 4.5 ? lerp(2 * what * o.rgb, 2 * both - 1, round(what)) : 1, o.a);
        }
        e *= what;
    }
    e = pow(max(e, 1e-6), gPow.rgb) * (gHow.w < 0 ? gCol.w : lerp(gCol.w, gHow.w, aMore.w));
    if (gPow.w > 0) e *= pow(max(nv, 1e-3), gPow.w);
    return e * aMore.z;
}
