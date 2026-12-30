// Power lines and other cables (added to world.hlsl)
// Power lines, after the game's MSNC_VS_Cable / PS_Cable: the line sags and sways by texcoord0.y (its slack in metres), and is
// widened across the view. Thinner than a pixel it keeps a pixel's width and turns transparent instead. one0: colour, radius;
// one1: second colour, wind; one2: least opacity near by, tiling, light of its own; one3.x: size of a pixel at 1 m.
// Stand-ins for values the game sets each frame: the strength and speed of the wind, how far the least opacity reaches.
VO cvs(VI i) {
    float side = sign(i.uv.x), radius = nrmScale, slack = i.uv.y;
    VO o = vs(i);
    float2 q = sin(tdHigh * 0.04 * sin(6.2831853 * frac(mat.w * float2(0.23, 0.17) + i.vt.rg)));
    o.w += float3(q, dot(q, q)) * slack;
    float px = max(mul(float4(o.w, 1), viewProj).w, 0.01) * opacity, dist = length(o.w - cam.xyz);
    float wide = max(radius, 0.6 * px);
    float3 along = normalize(o.n), across = cross(cam.xyz - o.w, along);
    across *= rsqrt(max(dot(across, across), 1e-8));
    o.w += across * (side * wide);
    o.p = mul(float4(o.w, 1), viewProj);
    o.n = across; o.tg = float4(along, 1);
    o.uv = float2(side, i.uv1.y * tdKeep);
    o.vt = float4(lerp(colour2, float3(tdLow, tdPower, tdOn), i.vt.a), 1);
    o.fd = max(saturate(radius / wide), tdAmount * (1 - smoothstep(0.1, 260, dist)));
    return o;
}
PO cps(VO i) {
    GradeAt(i.p.y * grEye.w);
    PO o; o.a = o.n = o.s = 0; UnderClouds(i.w);
    float3 v = normalize(cam.xyz - i.w), side = normalize(i.n), up = normalize(cross(i.tg.xyz, side));
    if (dot(up, v) < 0) up = -up;
    float x = clamp(i.uv.x, -0.98, 0.98);
    float3 n = side * x + up * sqrt(1 - x * x);                      // round
    float3 base = i.vt.rgb * (params.x > 0.5 ? Lin(tex.Sample(smp, float2(i.uv.x * 0.5 + 0.5, i.uv.y)).rgb) : 1);
    float3 amb = base * (Amb(n) + tdGain), dir = base * SunL() * saturate(dot(n, SunDir()));
    o.c = float4(Bright(Haze(amb + dir, i.w)), saturate(i.fd));
    o.d = float4(max(o.c.rgb - Bright(Haze(amb, i.w)), 0), saturate(i.fd));
    return o;
}
