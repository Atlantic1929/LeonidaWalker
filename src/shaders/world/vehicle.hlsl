// Vehicle props: paint, wear, grime
// Vehicle props, by the game's rule (standard_vehicle_2lyr_prop): the maps pick a place between the material's limits, the
// vertex colours and two tiling masks say where the top layer has worn off.
float3 Ramp(float at, float row, float layer) { return Lin(ramps.SampleLevel(smp, float3(clamp(at, 0.004, 0.996), row, layer), 0).rgb); }
struct Shine { float3 colour; float metal, rough, coat, coatRough, shade; };
Shine Vehicle(VO i) {
    Shine s;
    int k = 10 * (int)(i.vt.a * 255 + 0.5);
    float at = tex.Sample(smp, i.uv).g;
    float3 m = tex1.Sample(smp, i.uv).rgb;
    float4 a = vk[k], b = vk[k + 1], c = vk[k + 2], d = vk[k + 3];
    s.colour = a.r < 0 ? Ramp(at, c.x, c.y) : a.rgb;
    s.metal = lerp(b.x, b.y, m.r); s.rough = lerp(b.z, b.w, m.g); s.shade = m.b;
    s.coat = a.w; s.coatRough = d.x;
    float2 u = i.uv * d.z;
    float3 q = d.y > 0.5 ? tex2.Sample(smp, u).rgb : tex3.Sample(smp, u).rgb;
    if (d.w > 0) {
        float4 gain = vk[k + 4], low = vk[k + 5], sharp = vk[k + 6], much = vk[k + 7], from = vk[k + 8], to = vk[k + 9];
        float age = lerp(much.w, from.w, mat.w);
        float3 f = saturate((age - from.rgb) / max(to.rgb - from.rgb, 1e-4)) * age * much.rgb;
        float3 v = i.wt.gba;
        v.r -= (v.g + v.b) * sharp.w;
        v = pow(saturate((low.rgb + gain.rgb * q) * f * saturate(v)) + 1e-6, 1 / max(sharp.rgb * sharp.rgb, 1e-3));
        float worn = saturate(v.r + v.g + v.b), w = saturate((worn - gain.w) / low.w);
        s.colour = lerp(s.colour, Ramp((worn - to.w) / d.w, c.z, c.w), w);       // its ramp runs from hardly to badly worn
        s.coat *= 1 - w;
    }
    return s;
}
