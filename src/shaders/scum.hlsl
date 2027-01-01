// What floats on the water: algae, foam of dirt, chalk (added to world.hlsl and water.hlsl). After the game's water_shading_surface_detail (how much there is) and
// PS_ResolveDeferred_3 (its colour): three layers, each with its own scale and turn in metres, the first on top; the mask's alpha says how much, its colour tints them
cbuffer F : register(b1) { float4 fk[16]; };        // opacity of the layers, w: how far the mask tints; colour, w: opacity; scale, cos and sin of each layer; fades from, to
void Layer(Texture2D colour, Texture2D normal, float4 place, float much, float2 p, inout float4 sum, inout float3 bump, inout float left) {
    const float2 cs = place.zw, uv = float2(p.x * cs.x + p.y * cs.y, p.y * cs.x - p.x * cs.y) * place.xy; const float4 c = colour.Sample(smp, uv), n = normal.Sample(smp, uv); const float2 t = n.rg * 2 - 1;
    const float a = much * c.a * left; sum += float4(Lin3(c.rgb), 1) * a; bump += float3(cs.x * t.x - cs.y * t.y, cs.y * t.x + cs.x * t.y, n.a) * a; left -= a;
}
PO sps(VO i) {
    GradeAt(i.p.y * grEye.w);
    PO o; o.a = o.n = o.s = 0; UnderClouds(i.w);
    float3 toCam = cam.xyz - i.w; const float dist = length(toCam); toCam /= dist;
    // the game lays it on the water itself; its plane may lie a little below ours, so only what stands in front of it without the water hides it
    uint W, H, N; depth.GetDimensions(W, H, N); const float ahead = mul(float4(i.w, 1), viewProj).w; float free = 0;
    for (uint k = 0; k < N; k++) free += ViewW(depth.Load(int2(i.p.xy), k)) > ahead;
    free /= max(N, 1u);
    const float4 mask = tex.Sample(smp, i.uv); const float there = mask.a * fk[1].w * saturate((fk[5].y - dist) / max(fk[5].y - fk[5].x, 1e-3));
    float4 sum = 0; float3 bump = 0; float left = 1;
    Layer(tex1, nrm0, fk[2], saturate(fk[0].x * there), i.w.xy, sum, bump, left);
    Layer(tex2, nrm1, fk[3], saturate(fk[0].y * there), i.w.xy, sum, bump, left);
    Layer(tex3, nrm2, fk[4], saturate(fk[0].z * there), i.w.xy, sum, bump, left);
    if (sum.a * free < 0.002) discard;
    const float3 col = sum.rgb / sum.a * lerp(1, mask.rgb, fk[0].w) * fk[1].rgb;
    const float3 n = normalize(float3(bump.xy / sqrt(max(1 - dot(bump.xy, bump.xy), 1e-4)), 1)); const float gloss = clamp(bump.z / sum.a, 0.05, 1);
    const float nv = saturate(dot(n, toCam)), nl = saturate(dot(n, SunDir())); const float3 hv = normalize(toCam + SunDir());
    const float3 F = Fresnel(0.04, gloss, nv);
    const float3 lit = col * (1 - F) * (Amb(n) + SunL() * nl) + F * lerp(SkyHazed(reflect(-toCam, n)), Amb(n), gloss) + SunL() * Glint(gloss, saturate(dot(n, hv)), nl, max(nv, 0.02), 0) * nl * 0.04;
    o.c = float4(Bright(Haze(lit, i.w)), sum.a * free); o.d = float4(0, 0, 0, sum.a * free); return o;
}
