// Rain on things: puddles, rings, water on surfaces
// Rain on things, after the game's PS_PuddleDetect (where puddles are) and PS_TiledWeathering WET (what water does to a surface).
// Rings of drops: PS_Ripple. Where and when a ring starts is made up here, the game keeps a list of them
float3 Hash3(float3 p) { p = frac(p * float3(0.1031, 0.1030, 0.0973)); p += dot(p, p.yxz + 33.33); return frac((p.xxy + p.yxx) * p.zyx); }
float2 Rings(float2 p) {
    float2 sum = 0;
    for (int k = 0; k < 3; k++) {
        float2 q = p * (4 + k) + k * 7.31, id = floor(q), f = frac(q) - 0.5; float3 h = Hash3(float3(id, k)); float T = aWet.z * (1.6 + h.x) + h.y * 9, t = frac(T);
        float2 d = f - (Hash3(float3(id, floor(T) + 13 * k)).xy - 0.5) * 0.4; float r = length(d) + 1e-4;
        float x = clamp(aWet2.x * (r - t * 0.3) * 14, -1, 1.5), a = saturate(abs(x) * 0.6666667); a *= a; a = 1 - a * a;
        sum += d / r * cos(6.2831853 * (x - trunc(x))) * a * (1 - t);
    }
    return sum * aWet.w;
}
// what is behind the mirrored ray in the last picture; a: how sure
float4 PastMirror(float3 w, float3 r, float dist, int steps, float blur) {      // blur: how far it is smeared, up and down, x the way to it
    if (aWet2.y < 0.5) return 0;
    uint W, H, C; pastDepth.GetDimensions(W, H, C); float t = 0.1 + dist * 0.01, st = t;
    [loop] for (int k = 0; k < steps; k++) {
        float4 q = mul(float4(w + r * t, 1), aPast); float2 u = q.xy / q.w * float2(0.5, -0.5) + 0.5; if (q.w < 0.4 || any(u < 0) || any(u > 1)) return 0;
        const float a = 0.4 / 39999.6; float zb = 0.4 * 40000.0 / 39999.6 / max(pastDepth.Load(int2(u * float2(W, H)), 0) + a, 1e-9);
        if (zb < q.w && q.w - zb < st * 1.5 + 0.3) {
            float2 e = saturate(min(u, 1 - u) * 12); float3 c = 0; float b = min(blur * t / (dist + t), 0.05);
            [loop] for (int j = -2; j <= 2; j++) c += UnTone(past.SampleLevel(smp, float2(u.x, clamp(u.y + j * b, 0.002, 0.998)), 0).rgb);
            return float4(c / 5, e.x * e.y);
        }
        st *= 1.26; t += st;
    }
    return 0;
}
struct Film { float much, pool, rough; float3 n; };
// g: the surface itself, n: with its relief. Darkens lin and says what lies on it
Film Soak(float3 w, float3 g, float3 n, float3 f0, float rough, float gain, float2 dx, float2 dy, inout float3 lin) {
    Film o; o.n = n; o.rough = 0.1;
    float wet = aWet.x * saturate((g.z - 0.375) * 1.53846) * 0.2539, pool = 0;
    [branch] if (aWet.y > 0.1 && g.z > 0.95) {
        float2 m = float2((w.x + 13312) / 18432, (11264 - w.y) / 20992); float c = all(m > 0) && all(m < 1) ? puddleMap.SampleLevel(smp, m, 0).r : 0, k = saturate((aWet.y - 0.1) / 0.9);
        float e = lerp(-0.5, 1, c) + noiseB.SampleGrad(smp, w.xy * 0.06, dx * 0.06, dy * 0.06).r * 2 - 1;
        pool = k * k * saturate(e * saturate(20 * c)) * max(saturate((g.z - 0.95) * 20), saturate((g.z - 0.997) * 333));
    }
    wet = max(wet, pool); float a = saturate((wet - 0.02) / 0.2339), full = saturate((wet - 0.2539) / 0.7461);
    float por = (1 - saturate((max(f0.r, max(f0.g, f0.b)) - 0.04) / 0.04)) * saturate((rough - 0.3) / 0.7) * gain;
    lin *= 1 + saturate(a * 2) * por * (0.35 + 0.3 * saturate(dot(lin, float3(0.2125, 0.7154, 0.0721))) - 1);
    o.much = 0.7461 * saturate(saturate((a - 0.15) / 0.85) * lerp(0.8, 1.5, por)); o.pool = 0;
    [branch] if (full > 0.02) {
        const float hs = 0.02; float h = hs * 0.7 * (fineNoise.SampleGrad(smp, w.xy * 1.3, dx * 1.3, dy * 1.3).r - 0.5), lvl = hs * (saturate((full + 0.5) / 1.38) - 0.5);
        o.pool = saturate(10 * full) * saturate((lvl - h + 0.005) / 0.005) * saturate(5 * (g.z - 0.4)); o.much = lerp(o.much, 1, o.pool); o.rough = lerp(0.1, 0.03, o.pool);
        lin *= lerp(1, exp(-1.4427 * (1 - saturate(lin)) * 20 * max(lvl - h, 0)), o.pool);
        float2 s = 0; float px = max(length(dx), length(dy));
        [branch] if (aRoof.w > 0.5 && px < 0.06) {
            float2 r = (w.xy - aRoof.xy) * aRoof.z; float open = all(r > 0) && all(r < 1) ? (roofs.SampleLevel(smp, r, 0) < w.z + 0.3) : 0;
            s = Rings(w.xy) * open * saturate(1 - px / 0.06);
        }
        float2 b = w.xy * 0.9 - aWet2.zw * aWet.z * 0.05; s += (float2(fineNoise.SampleGrad(smp, b, dx * 0.9, dy * 0.9).r, fineNoise.SampleGrad(smp, b.yx + 0.37, dx.yx * 0.9, dy.yx * 0.9).r) - 0.5) * 0.012;
        o.n = normalize(lerp(n, float3(s, 1), o.pool));
    }
    return o;
}
