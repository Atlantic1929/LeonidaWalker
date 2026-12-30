// Sea, rivers, pools, basins (added to world.hlsl)
Texture2DMS<float> depth : register(t16);
Texture2D scene : register(t17);                    // what is drawn so far
Texture2D fogA : register(t18);                     // the world's water map: scattering, extinction per metre; 4 m texels ...
Texture2D fogB : register(t19);
Texture2D fogC : register(t20);                     // ... and 32 m
Texture2D fogD : register(t21);
float3 Lin3(float3 c) { return pow(max(c, 0), 2.2); }
float ViewW(float d) { const float a = 0.4 / 39999.6; return 0.4 * 40000.0 / 39999.6 / max(d + a, 1e-9); }    // reversed depth -> metres ahead
float Hg(float g, float c) { return (1 - g * g) / pow(max(1 + g * g - 2 * g * c, 1e-4), 1.5) * 0.0795775; }
float3 Hg3(float3 g, float c) { return float3(Hg(g.x, c), Hg(g.y, c), Hg(g.z, c)); }
// ripples: two layers of the smooth noise; far away its smaller mips flatten them
float2 Slope(float2 p, float2 dx, float2 dy) {
    const float e = 1.0 / 256;
    float a = fineNoise.SampleGrad(smp, p, dx, dy).r;
    return float2(fineNoise.SampleGrad(smp, p + float2(e, 0), dx, dy).r - a, fineNoise.SampleGrad(smp, p + float2(0, e), dx, dy).r - a);
}
// what a mirrored ray meets: the picture on screen, else the sky
float3 Mirror(float3 w, float3 n, float3 toCam, float dist) {
    float3 r = reflect(-toCam, n); if (params.w < 1.5) r.z = max(r.z, 0.01); r = normalize(r);
    float3 mir = Studio() ? 0.3 : SkyHazed(normalize(float3(r.xy, max(r.z, 0.01))));
    if (r.z < 0.05 && !Studio()) mir = lerp(Amb(r), mir, smoothstep(-0.05, 0.05, r.z));       // a falling sheet also mirrors what is below: the light from there
    uint W, H, S; depth.GetDimensions(W, H, S);
    float t = 0.15 + dist * 0.01, step = t;
    for (int k = 0; k < 28; k++) {
        float4 q = mul(float4(w + r * t, 1), viewProj);
        float2 u = q.xy / q.w * float2(0.5, -0.5) + 0.5;
        if (q.w < 0.4 || any(u < 0) || any(u > 1)) break;
        float zb = ViewW(depth.Load(int2(u * float2(W, H)), 0));
        if (zb < q.w) {
            if (q.w - zb < step * 1.5 + 0.3) {
                float2 ed = saturate(min(u, 1 - u) * 12);
                // ripples too small for a pixel smear what is mirrored up and down; one bright point among the five must not flash
                const float b = min(0.05 * t / (dist + t), 0.03); float4 sum = 0;
                [loop] for (int j = -2; j <= 2; j++) { float3 c = UnTone(scene.Load(int3(float2(u.x, clamp(u.y + j * b, 0.002, 0.998)) * float2(W, H), 0)).rgb); sum += float4(c, 1) / (1 + 0.25 * max(c.r, max(c.g, c.b))); }
                mir = lerp(mir, sum.rgb / sum.a, ed.x * ed.y);
                break;
            }
        }
        step *= 1.22; t += step;
    }
    return mir;
}
PO wps(VO i) {
    GradeAt(i.p.y * grEye.w);
    PO o; o.a = o.n = o.s = 0; o.d = 0; UnderClouds(i.w);
    float3 toCam = cam.xyz - i.w; float dist = length(toCam); toCam /= dist;
    // the medium: the material's own, else the world's map (as the game: fine tiles near, one coarse map beyond)
    float3 ss = colour2, st = float3(nrmScale, tdLow, tdHigh);
    if (max(st.x, max(st.y, st.z)) <= 0) {
        float2 uc = float2((i.w.x + 13312) / 16384, (24576 - i.w.y) / 33792), uf = float2(uc.x, (11776 - i.w.y) / 20992);
        float2 uk = clamp(uc, 0.001, 0.999);
        float3 a = fogC.SampleLevel(smp, uk, 0).rgb, b = fogD.SampleLevel(smp, uk, 0).rgb;
        if (all(uf > 0.0002) && all(uf < 0.9998)) {
            float3 fa = fogA.SampleLevel(smp, uf, 0).rgb, fb = fogB.SampleLevel(smp, uf, 0).rgb;
            float k = saturate(3 - dist / 1000) * (max(fb.x, max(fb.y, fb.z)) > 1e-6);
            a = lerp(a, fa, k); b = lerp(b, fb, k);
        }
        ss = a; st = b;
    }
    st = max(max(st, ss), 1e-6);
    // what lies behind the surface, and how far the ray runs through the water
    int2 px = int2(i.p.xy);
    float wS = mul(float4(i.w, 1), viewProj).w, wB = ViewW(depth.Load(px, 0));
    float path = max(dist * (wB / wS - 1), 0), down = max(toCam.z, 0.02), h = path * down;
    float3 bed = UnTone(scene.Load(int3(px, 0)).rgb);
    // light through the surface, down to the bed and back up
    float sz = max(sun.z, 1e-4), ts = 0.98 * (1 - pow(1 - sz, 5));
    float3 T = exp(-st * path) * exp(-st * h / sz) * ts;
    // light the water itself sends up: the game's three octave phase, evened out in cloudy water, along the ray
    float c = -dot(sun.xyz, toCam);
    const float3 g = float3(0.72, 0.82, 0.92);
    float3 ph = Hg3(g, c) + 0.5 * Hg3(g * 0.5, c) + 0.25 * Hg3(g * 0.25, c);
    float cloudy = saturate(max(ss.x, max(ss.y, ss.z)) * 10);
    ph = lerp(ph, 0.0795775 * 1.75, cloudy * cloudy);
    float3 ks = st * (1 + down / sz), ka = st * (1 + 1.2 * down);
    float3 up = ss * (3.14159 * SunL() * ts * ph * (1 - exp(-ks * path)) / ks + Amb(float3(0, 0, 1)) * (1 - exp(-ka * path)) / ka);
    float3 col = bed * T + up;
    // mirror: sky, or what the ray meets on screen
    float2 dx = ddx(i.w.xy), dy = ddy(i.w.xy);
    float rk = tdOn > 0 ? tdOn / 0.04 : 1;           // ripplescale: how close together (open water 0.04); ripplebumpiness: how high
    float2 rp = i.w.xy * rk; dx *= rk; dy *= rk;
    float2 sl = (Slope(rp / 23, dx / 23, dy / 23) + Slope(rp.yx / 9.1 + 0.37, dx.yx / 9.1, dy.yx / 9.1)) * (params.w > 0.5 ? 2.2 : 0.5) * (tdOn > 0 ? tdPower : 1);
    float3 n = normalize(float3(-sl, 1));
    float nv = saturate(dot(n, toCam)), F = 0.02 + 0.98 * pow(1 - nv, 5);
    float3 mir = Mirror(i.w, n, toCam, dist);
    col = lerp(col, mir, F);
    float3 hv = normalize(toCam + SunDir());         // the sun's glitter
    float nh = saturate(dot(n, hv)), nl = saturate(dot(n, SunDir()));
    col += SunL() * Glint(0.16 + 0.1 * saturate(dist / 1500), nh, nl, max(nv, 0.02), 0) * nl * (0.02 + 0.98 * pow(1 - saturate(dot(toCam, hv)), 5));
    if (params.y > 6.5) {                            // plants floating on it, in the tile's baked colour
        float3 p = Lin3(tex.Sample(smp, i.uv).rgb);
        col = lerp(col, p * (Amb(float3(0, 0, 1)) + SunL() * saturate(sun.z)), saturate(tex2.Sample(smp, i.uv).r));
    }
    o.c = float4(Bright(Haze(col, i.w)), 1);
    return o;
}
