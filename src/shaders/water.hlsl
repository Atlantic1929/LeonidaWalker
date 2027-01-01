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
// The sea's waves (render/ocean.cpp): three sizes, the shortest drawn first where the water is too shallow for all of them. After the game's PS_ResolveWaterSurface
Texture2D seaWaves : register(t55);                 // r: height of the longest, g: preset, b: where they run; 16 m texels
Texture2D seaCalm : register(t56);                  // a: how calm (behind piers, in harbours)
Texture2DArray sea : register(t57);                 // of each size: slope x, y, its square, how the surface is squeezed
cbuffer Oc : register(b7) { float4 ocTile; float4 ocHigh; float4 ocNow; float4 ocPreset[10]; };       // 1 / tile, w: there is a sea; highest wave, metres; seconds, 1: the pictures of rivers are there; at this wind: middle, short
struct Waves { float2 slope; float rough, squeeze; };       // rough: variance of the slopes too small to see
void AddWaves(inout Waves o, float4 s, float2 slope, float w) { o.slope += slope * w; o.rough += max(s.z - dot(slope, slope), 0) * w * w; o.squeeze += s.w * w; }
float2 Hash2(float2 c) { return frac(sin(float2(dot(c, float2(127.1, 311.7)), dot(c, float2(269.5, 183.3)))) * 43758.5453); }
Waves Sea(float2 p, float2 dx, float2 dy, float deep) {
    Waves o; o.slope = 0; o.rough = 0; o.squeeze = 1;
    const float2 at = saturate(float2((p.x + 13312) / 16384, (24576 - p.y) / 33792)), px = clamp(at * float2(1024, 2112) - 0.5, 0, float2(1022.99, 2110.99)), f = frac(px); const int3 i = int3(px, 0);
    const float3 a = seaWaves.Load(i).rgb, b = seaWaves.Load(i + int3(1, 0, 0)).rgb, c = seaWaves.Load(i + int3(0, 1, 0)).rgb, d = seaWaves.Load(i + int3(1, 1, 0)).rgb;
    const float2 how = lerp(lerp(a.rg, b.rg, f.x), lerp(c.rg, d.rg, f.x), f.y);
    const float3 way = a.b + frac(float3(b.b, c.b, d.b) - a.b + 0.5) - 0.5;                    // an angle: the short way round
    const float turn = lerp(lerp(a.b, way.x, f.x), lerp(way.y, way.z, f.x), f.y), calm = seaCalm.SampleLevel(smp, clamp(at, 0.001, 0.999), 0).a;
    const float q = saturate(how.g) * 9; const float2 kind = lerp(ocPreset[(uint)min(q, 8)].xy, ocPreset[(uint)min(q, 8) + 1].xy, q - min(floor(q), 8));
    float3 w = float3(how.r, kind.x * (1 - 0.5 * calm), kind.y * (1 - calm)) * ocHigh.xyz;
    w.z = min(w.z, deep); deep -= w.z; w.y = min(w.y, deep); deep -= w.y; w.x = min(w.x, deep); w /= ocHigh.xyz;
    [branch] if (w.x > 0.002) {                     // the longest, turned to where they run: two of eight directions
        const float e = frac(turn) * -8, e0 = floor(e), k = saturate(5 * (e - e0 - 0.5) + 0.5);
        [loop] for (int n = 0; n < 2; n++) {
            float cs, sn; sincos((e0 + n) * 0.78539816, sn, cs); const float2x2 r = float2x2(cs, sn, -sn, cs); const float share = n ? k : 1 - k;
            if (share > 0) { const float4 s = sea.SampleGrad(smp, float3(mul(r, p) * ocTile.x, 0), mul(r, dx) * ocTile.x, mul(r, dy) * ocTile.x); AddWaves(o, s, mul(s.xy, r), w.x * share); }
        }
    }
    [branch] if (w.y > 0.002) { const float4 s = sea.SampleGrad(smp, float3(p * ocTile.y, 1), dx * ocTile.y, dy * ocTile.y); AddWaves(o, s, s.xy, w.y); }
    [branch] if (w.z > 0.002) {                     // the shortest in triangles of 8.7 m, each from another place of the tile, so that nothing repeats
        const float2 g = float2(p.x * 0.11547 - p.y / 15, p.y / 7.5), c0 = floor(g), t = g - c0; const float up = t.x + t.y > 1; const float s1 = 1 - 2 * up;
        float3 k = float3((1 - t.x - t.y) * s1, s1 * t.y + up, s1 * t.x + up); k *= pow(max(k, 1e-4), 37.5); k /= k.x + k.y + k.z;
        const float2 corner[3] = {c0 + up, c0 + float2(up, 1 - up), c0 + float2(1 - up, up)};
        [loop] for (int n = 0; n < 3; n++) if (k[n] > 0.01) { const float4 s = sea.SampleGrad(smp, float3(p * ocTile.z + Hash2(corner[n]), 2), dx * ocTile.z, dy * ocTile.z); AddWaves(o, s, s.xy, w.z * k[n]); }
    }
    return o;
}
// Water that flows: a tile of a river or canal has a picture of where to (r, g; b, a: its slopes) and one of how rough (r) and foamy (b) it is. After the game's
// PS_ResolveWaterSurface: no waves of the sea there; ripples and foam go with the flow, each drawn twice, half a turn apart, and faded over before they stretch
Texture2D riverFoam : register(t58);                // r: height, g, b: slopes
Texture2D riverBump : register(t59);                // slopes: a, g
Texture2D riverFlow : register(t60);
Texture2D riverSurface : register(t61);
float Cell(float2 p) {                              // the game's noise of 5 m, so that not all foam fades at once
    const float2 q = p * 0.2, c = floor(q), f = q - c; const float2 a = frac(c * 3.14159274), b = frac((c + 1) * 3.14159274);
    return lerp(lerp(frac(a.x * 2500 * a.y), frac(b.x * 2500 * a.y), f.x), lerp(frac(a.x * 2500 * b.y), frac(b.x * 2500 * b.y), f.x), f.y);
}
float2 Bump(float2 uv, float2 dx, float2 dy) { return (riverBump.SampleGrad(smp, uv, dx, dy).ag - float2(0.471, 0.625)) * -0.42; }      // about its mean; as steep as the short waves of the sea on a usual day (0.14)
// foam, 10 m in 4 s and 5 m in 2 s: how much of it covers the water where "much" is asked for; adds its slopes
float Foam(float much, float2 v, float2 p, float2 dx, float2 dy, float now, float rough, inout float2 sl) {
    const float c = 0.1, ph = Cell(p) + now, e = frac(ph), g = frac(ph * 2); const float2 m = v * 4 * c, o = frac(floor(ph) * 3.14159274), o1 = frac((floor(ph) + 1) * 3.14159274);
    const float3 h0 = lerp(riverFoam.SampleGrad(smp, p * c + o - m * e, dx * c, dy * c).rgb, riverFoam.SampleGrad(smp, p * c + o1 - m * (e - 1), dx * c, dy * c).rgb, e);
    const float3 h1 = lerp(riverFoam.SampleGrad(smp, p * c * 2 - m * g, dx * c * 2, dy * c * 2).rgb, riverFoam.SampleGrad(smp, p * c * 2 - m * (g - 1), dx * c * 2, dy * c * 2).rgb, g);
    const float h = max((h0.r + 0.5 * h1.r) / 1.5, 0.01), cover = saturate((h - 1 + much) / h);
    sl += (800 - 800 * (h0.gb + h1.gb)) * c / 1.5 * 0.25 * cover * (1 + rough * rough); return cover;
}
float2 River(float2 uv, float2 p, float2 dx, float2 dy, out float cover) {
    const float4 f = riverFlow.Sample(smp, uv) * 2 - 1, s = riverSurface.Sample(smp, uv); const float2 v = f.rg * 1.665;        // water.flowVelocity.scale; metres a second
    const float turn = 4, now = ocNow.x / turn; float2 sl = float2(-f.b, f.a) / sqrt(max(1 - f.b * f.b - f.a * f.a, 0.1)) * (f.a < 0.99);
    // ripples: ripplescale 0.04, water.bump.low 2.3
    const float a = frac(now), b = frac(now + 0.5), w = 1 - abs(2 * a - 1); const float2 p0 = p - v * (a - 0.5) * turn, p1 = p - v * (b - 0.5) * turn;
    { const float c = 0.04 * 2.3; sl += (Bump(p0 * c, dx * c, dy * c) * w + Bump(p1 * c + 0.5, dx * c, dy * c) * (1 - w)) * s.r; }
    cover = 0;
    [branch] if (s.b > 0.004) cover = Foam(s.b, v, p, dx, dy, now, s.r, sl);
    return sl;
}
// what a mirrored ray meets: the picture on screen, else the sky; spread: slope of the waves too small to see
float3 Mirror(float3 w, float3 n, float3 toCam, float dist, float spread) {
    float3 r = reflect(-toCam, n); if (params.w < 1.5) r.z = max(r.z, 0.01); r = normalize(r);
    float3 mir = Studio() ? 0.3 * Dim() : SkyHazed(normalize(float3(r.xy, max(r.z, 0.01))));
    if (spread > 0) mir = lerp(mir, Amb(float3(0, 0, 1)), saturate(spread * 1.1));                // rough water, as Around() of the other materials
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
                const float b = min(max(0.05, spread) * t / (dist + t), max(0.03, 0.3 * spread)); float4 sum = 0;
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
    const float2 wdx = ddx(i.w.xy), wdy = ddy(i.w.xy);
    // near the shore the flat water makes room for the raised one
    const bool raised = mat.x > 1.5; Breakers br = (Breakers)0;
    [branch] if (raised || (params.w < 0.5 && tdOn <= 0 && mat.x < 0.5 && abs(i.w.z - shGrid.w) < 0.6)) { br = ShoreAt(i.w.xy); if (raised ? !br.any || all(abs(i.uv) < 1) : br.any && all(abs(i.w.xy - shGrid.xy) < shGrid.z)) discard; }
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
    [branch] if (raised && br.wash > 0 && h + Sinks(br, h) <= 0) discard;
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
    float gloss = 0.16 + 0.1 * saturate(dist / 1500), spread = 0, foam = 0;
    const bool river = mat.x > 0.5 && !raised && ocNow.y > 0.5 && params.w < 0.5, waves = ocTile.w > 0.5 && tdOn <= 0 && params.w < 1.5 && !river; float cover = 0;
    [branch] if (river) sl = River(i.uv, i.w.xy, ddx(i.w.xy), ddy(i.w.xy), cover);
    [branch] if (waves) {
        const Waves s = Sea(i.w.xy, ddx(i.w.xy), ddy(i.w.xy), h); sl = s.slope; spread = sqrt(2 * 0.75 * s.rough); gloss = sqrt(0.75 * spread);        // (0.75: the share along the wind, the only one the game counts)
        foam = saturate(3 * (0.6 - s.squeeze));
    }
    [branch] if (br.any) {
        if (br.foam > 0.004 && ocNow.y > 0.5) { float2 fs = 0; cover = Foam(br.foam, 0, i.w.xy, wdx, wdy, ocNow.x / 4, 0, fs); sl += fs; }
        sl += br.out_ * tan(clamp(br.angle, -1.2, 1.2));
    }
    float3 n = normalize(float3(-sl, 1));
    if (waves || river) n = normalize(n + toCam * max(0.02 - dot(n, toCam), 0));                          // the back of a wave is hidden by the next
    float nv = saturate(dot(n, toCam)); float3 F = waves || river ? Fresnel(0.02, gloss, nv) : 0.02 + 0.98 * pow(1 - nv, 5);
    float3 mir = Mirror(i.w, n, toCam, dist, spread);
    col = lerp(col, mir, F);
    float3 hv = normalize(toCam + SunDir());         // the sun's glitter
    float nh = saturate(dot(n, hv)), nl = saturate(dot(n, SunDir()));
    col += SunL() * Glint(gloss, nh, nl, max(nv, 0.02), 0) * nl * (0.02 + 0.98 * pow(1 - saturate(dot(toCam, hv)), 5));
    [branch] if (foam > 0) { const float t = max(fineNoise.Sample(smp, i.w.xy / 2.3).r, 0.05); col = lerp(col, 0.5 * (Amb(float3(0, 0, 1)) + SunL() * saturate(sun.z)), saturate((t + foam - 1) / t)); }
    if (river || br.any) col = lerp(col, 0.5 * (Amb(n) + SunL() * nl), cover);
    if (params.y > 6.5) {                            // plants floating on it, in the tile's baked colour
        float3 p = Lin3(tex.Sample(smp, i.uv).rgb);
        col = lerp(col, p * (Amb(float3(0, 0, 1)) + SunL() * saturate(sun.z)), saturate(tex2.Sample(smp, i.uv).r));
    }
    o.c = float4(Bright(Haze(col, i.w)), 1);
    return o;
}
