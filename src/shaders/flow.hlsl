// Running and falling water (added to world.hlsl and water.hlsl)
// Flowing water, after the game's standard_alpha_water / standard_alpha_waterfall
cbuffer F : register(b1) { float4 fk[16]; };
// noise without visible repeats, as the game samples it: every cell of a triangle grid shows its own turned and shifted piece
float3 Cells(float2 p) {
    float2 g = float2(3.4641016 * p.x - 2 * p.y, 4 * p.y), f = frac(g); int2 c = (int2)floor(g);
    float w = 1 - f.x - f.y; int s = w <= 0 ? 1 : 0; float k = 1 - 2 * s;
    float3 b = float3(w * k, s + k * f.y, s + k * f.x);
    c += b.x >= max(b.y, b.z) ? int2(s, s) : b.y >= b.z ? int2(s, 1 - s) : int2(1 - s, s);
    const uint M = 0xC083C5, A = 0x3C6EF35F;
    uint x = (asuint(c.x) & 0xFFFFFF) * M + A, y = (asuint(c.y) & 0xFFFFFF) * M + A;
    x += (y & 0xFFFFFF) * M; y += (x & 0xFFFFFF) * M; x ^= x >> 12; y ^= y >> 12; x += (y & 0xFFFFFF) * M;
    float r = ((x & 0xFFFFFF) ^ (x >> 12)) / 16777216.0;
    float2 o = float2(0.288675 * c.x + 0.144338 * c.y, 0.25 * c.y), d = p - o;
    float an = abs(c.x * c.y) + abs(c.x + c.y) + 3.14159265, sn = sin(an), cs = cos(an);
    return noiseA.SampleGrad(smp, o + float2(cs * d.x - sn * d.y, sn * d.x + cs * d.y) + r, ddx(p), ddy(p)).rgb;
}
float3 MapN(Texture2D t, float2 p) { return float3(t.Sample(smp, p).rg * 2 - 1, 0); }
// raises the contrast of a mask by k; its core (m >= 0.8) stays as it is
float Contrast(float v, float k, float m) { float c = saturate(v * (1 + 2 * k) - k); return lerp(c, v, saturate((m - 0.8) * 5)); }
// the sheet sways: noise runs along the flow and moves its points along the normal and the tangent
VO fvs(VI i) {
    float2 n = noiseB.SampleLevel(smp, float2(i.uv.x * fk[14].w, (i.uv.y - mat.w * fk[15].y) * fk[15].x), 0).rg * 2 - 1;
    i.p += i.n * (fk[15].z * i.vt.g * n.r) + i.tg.xyz * (fk[13].w * i.vt.b * n.g);
    return vs(i);
}
PO fps(VO i) {
    GradeAt(i.p.y * grEye.w);
    PO o; o.a = o.n = o.s = 0; UnderClouds(i.w);
    float3 toCam = cam.xyz - i.w; float dist = length(toCam); toCam /= dist;
    float T = mat.w; float2 uv = i.uv, raw = i.uv1;
    float3 n0 = normalize(i.n), tg = i.tg.xyz; if (dot(tg, tg) < 1e-6) tg = float3(1, 0, 0);
    tg = normalize(tg - n0 * dot(n0, tg)); float3 bt = cross(tg, n0) * (i.tg.w < 0 ? -1 : 1);
    float a, foam, cov = 1, thick = 0, ior = 1.2, f0 = 0.04; float2 nm; float3 col, sg = 0, ab = 0;
    if (params.w < 2.5) {
        // speeds: a negative one falls back to the first pair
        float2 v0 = fk[4].xy, v1 = fk[4].zw, v2 = fk[5].xy, v3 = fk[5].zw;
        v1 = v1 >= 0 ? v1 : v0; v2 = v2 >= 0 ? v2 : v0; v3 = v3 >= 0 ? v3 : v0;
        float ts = T;
        float2 main = uv - v0 * ts;
        // two scrolling layers of waves
        nm = (MapN(nrm0, (uv - v1 * ts) * fk[6].xy).xy + MapN(nrm0, (uv - v2 * ts) * fk[6].zw).xy) * 0.5;
        nm *= fk[10].w * sun.w / sqrt(1 + dot(nm, nm));
        // it starts and ends raggedly along the flow
        a = 1 - saturate((fk[1].x - uv.y + fk[1].z * (2 * Cells(main * fk[0].xy).g - 1)) / max(fk[1].y, 1e-4));
        a *= 1 - saturate((uv.y - fk[1].w + fk[2].y * (2 * Cells(main * fk[0].zw).r - 1)) / max(fk[2].x, 1e-4));
        if (fk[9].x > 0) {                                      // streaks, stronger towards the sides
            float s = saturate((raw.x - fk[9].z) / max(fk[9].w, 1e-4)) * saturate((1 - raw.x - fk[9].z) / max(fk[9].w, 1e-4));
            float2 p = main * fk[10].xy;
            float g = noiseA.Sample(smp, p).r * noiseA.Sample(smp, p - float2(0, T * fk[9].y)).r * fk[9].x + 1 - s;
            a = saturate(a - g + g * s);
        }
        a *= 1 - saturate((raw.y - fk[2].z + fk[3].x * (2 * noiseA.Sample(smp, main * fk[0].zw).b - 1)) / max(fk[2].w, 1e-4));
        float near = fk[10].z > 0 ? saturate((dist - fk[10].z) / fk[10].z) : 1;
        if (min(a, near) <= 0) discard;
        // a rim: thicker and more opaque where the opacity passes the threshold
        float t = max(fk[3].z, 1e-4), hi = saturate((a - t) / t), k = a < t ? a / t : 1 - hi;
        float c0 = max(abs(dot(n0, toCam)), 1e-4), view = min(fk[13].x * (fk[14].x > 0 ? 1 / c0 : c0), fk[14].y);
        thick = max(lerp(fk[13].x, view, abs(fk[14].x)), 0) * lerp(1, fk[3].y, k);
        // the opacity only says how much of the water is there; foam and the fade near the camera do not pass through it
        cov = saturate(a + fk[3].w * k) * i.wt.r;
        cov = fk[13].z > 0 ? saturate(cov / fk[13].z) : 1;
        a = near;
        float2 uf = uv - v3 * ts;
        float2 fn = noiseA.Sample(smp, uf * fk[8].zw).rg;
        float ff = noiseB.Sample(smp, uf * fk[8].xy).r * (fk[7].w - 2 + 2 * (fn.x + fn.y));
        foam = saturate(pow(max(ff, 1e-4), 15)) * i.vt.r;
        float3 al = i.wt.gba;
        col = lerp(al, Lin3(fk[7].xyz), foam); ior = max(fk[13].y, 1.001);
        foam *= foam;
        sg = lerp(1, al, fk[11].w) * fk[11].xyz; ab = (1 - al * fk[12].w) * fk[12].xyz;
    } else {
        // two layers of streaks: the first near the lip, the second takes over down the fall
        float2 pa = uv * fk[0].xy + fk[0].zw - float2(0, T * fk[2].y), pb = uv * fk[1].xy + fk[1].zw - float2(0, T * fk[3].z);
        float4 A = tex.Sample(smp, pa), B = tex1.Sample(smp, pb);
        float a1 = (A.a + tex.Sample(smp, pa - float2(0, T * fk[2].z)).a) * 0.5;
        float a2 = (B.a + tex1.Sample(smp, pb - float2(0, T * fk[3].w)).a) * 0.5;
        a1 = saturate((a1 - fk[2].w) / max(1 - fk[2].w, 1e-4)); a1 = fk[2].x * saturate(a1 * (1 + 2 * fk[3].x) - fk[3].x);
        a2 = saturate((a2 - fk[4].x) / max(1 - fk[4].x, 1e-4)); a2 = fk[3].y * saturate(a2 * (1 + 2 * fk[4].y) - fk[4].y);
        float w = uv.y - fk[4].w * (2 * Cells(uv * fk[9].xy).g - 1) - fk[4].z;
        w = fk[5].x > 0 ? saturate(w / fk[5].x) : w > 0;
        a = saturate(lerp(a1, a2, w));
        float s = saturate((raw.x - fk[5].y) / max(fk[5].z, 1e-4)) * saturate((1 - raw.x - fk[5].y) / max(fk[5].z, 1e-4));
        a = Contrast(a * s, fk[5].w, s);
        s = saturate((raw.y - fk[6].x) / max(fk[6].y, 1e-4)); a = Contrast(a * s, fk[6].z, s);
        s = saturate((fk[6].w - raw.y) / max(fk[7].x, 1e-4)); a = Contrast(a * s, fk[7].y, s);
        a *= i.wt.r * (fk[7].z > 0 ? saturate((dist - fk[7].z) / fk[7].z) : 1);
        if (a <= 0.002) discard;
        nm = lerp(MapN(nrm0, pa).xy, MapN(nrm1, pb).xy, w) * sun.w;
        col = Lin3(lerp(A.rgb, B.rgb, w)) * fk[8].xyz * Lin3(i.wt.gba);
        foam = 1; a = saturate((a - fk[7].w) / max(1 - fk[7].w, 1e-4)); f0 = 0.02;
    }
    float3 n = normalize(n0 * sqrt(max(1 - dot(nm, nm), 0.0001)) + tg * nm.x + bt * nm.y);
    if (dot(n0, toCam) < 0) n = -n;
    float nv = saturate(dot(n, toCam)), F = f0 + (1 - f0) * pow(1 - nv, 5);
    float3 lit = Amb(n) + SunL() * abs(dot(n, SunDir()));
    // light through the sheet: its medium, and what lies behind it, seen bent
    float3 ext = max(sg + ab, 1e-6), Tr = exp(-ext * thick);
    float3 body = lerp(sg / ext * (1 - Tr) * lit, col * lit, foam);
    float3 mir = foam < 1 ? Mirror(i.w, n, toCam, dist, 0) : Amb(n);
    float3 gl = SunL() * pow(saturate(dot(n, normalize(toCam + SunDir()))), 220) * 9 * (1 - foam);
    float3 S = body * (1 - F) + (mir + gl) * F, th = Tr * (1 - foam) * (1 - F);
    if (params.w < 2.5) {
        S = (1 - foam) * cov * sg / ext * (1 - Tr) * lit + foam * col * lit + cov * F * (mir + gl);
        th = lerp(1, Tr * (1 - F * cov), cov) * (1 - foam);
    }
    float3 r = refract(-toCam, n, 1 / ior);
    float4 q = mul(float4(i.w + r * (thick + 0.05), 1), viewProj);
    uint W, H, N; depth.GetDimensions(W, H, N);
    int2 px = int2(i.p.xy), p2 = int2(clamp((q.xy / q.w * float2(0.5, -0.5) + 0.5) * float2(W, H), 0, float2(W, H) - 1));
    if (ViewW(depth.Load(p2, 0)) < mul(float4(i.w, 1), viewProj).w) p2 = px;      // something in front of the sheet
    float3 behind = UnTone(scene.Load(int3(p2, 0)).rgb);
    // sheets lie over each other: only part of what is behind comes from the picture, the rest shows through the blend
    float cover = max(1 - min(th.x, min(th.y, th.z)), 0.6);
    o.c = float4(Bright(Haze((S + max(cover - 1 + th, 0) * behind) / cover, i.w)), saturate(a * cover));
    o.d = float4(0, 0, 0, saturate(a * cover));
    return o;
}
