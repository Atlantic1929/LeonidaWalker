// Clouds: field, light inside, shadow, march, join, panorama
struct Layer { float4 low, high, area, blend0, blend1, alt, more; };      // area: erosion, density; alt: heights, light, multiple; more: fade, dilation, bend
cbuffer K : register(b0) {
    Layer kl[4];
    float4 kShell;                       // planet's radius, bottom, top of the clouds, share of the sky's light
    float4 kCam, kFwd, kRight, kUp;      // kCam.w: seconds
    float4 pCam, pFwd, pRight, pUp;      // the picture before; pCam.w: there is one
    float4 kLight, kE;                   // towards the light, w bias; its light up there, w raise of the light scattered often
    float4 kFog, kRay, kSunL, kAmbL;     // haze (Sky::Consts); kSunL.w: exposure now / the sky picture's
    float4 kNoise, kBend;                // 1 / metres of the three sizes; bend: 1 / metres, from, 1 / (to - from)
    float4 kAt01, kAt2b;                 // how far the wind has carried them
    float4 kDrift;                       // ... the map; z, w: extinction, scattering / extinction
    float4 kSize;                        // picture of the clouds, frame, slice
    float4 kCir, kCirL, kCirAt, kCirMore;    // View::cirrus; its light, w scattered forward; carried by the wind (metres), 1 / metres of what is where and of the shapes; height, least share, there is any
    float4 kCity, kCityShape, kCityBox;  // the city's light, w there is any; 1 / (top - bottom), -bottom / (top - bottom), falloff, 1 / cone; where on the map its picture lies
};
SamplerState wrap : register(s0);
SamplerState edge : register(s1);
Texture2D mapA : register(t0);
Texture2D mapB : register(t1);
Texture2D profile : register(t2);
Texture3D noise : register(t3);
Texture3D field : register(t4);
Texture3D multi : register(t5);
Texture2D skyPic : register(t6);
Texture2DMS<float> depth : register(t7);
Texture2D cirrusPic : register(t13);     // two kinds of shapes, and which of them is where
Texture2D cityPic : register(t14);       // the lamps of the map from above
RWTexture3D<unorm float4> outField : register(u0);
RWTexture3D<float4> outMulti : register(u0);
RWTexture2D<float4> outPic : register(u0);
RWTexture2D<float2> outFar : register(u1);

float4 Raise(float2 uv, float h) {
    float4 a = saturate(mapA.SampleLevel(wrap, uv, 0)); float2 b = saturate(mapB.SampleLevel(wrap, uv, 0).rg);
    float4 o = 0;
    if (a.r > 0 || a.g > 0) o.x = max(profile.SampleLevel(edge, float2(a.r, h), 0).r, profile.SampleLevel(edge, float2(a.g, h), 0).g);
    if (a.b > 0) o.y = profile.SampleLevel(edge, float2(a.b, h), 0).b;
    if (h < 0.5) { if (b.r > 0) o.z = profile.SampleLevel(edge, float2(b.r, h), 0).a; }
    else if (b.g > 0) o.w = profile.SampleLevel(edge, float2(b.g, h), 0).a;
    return o;
}
[numthreads(8, 8, 4)] void FieldCs(uint3 id : SV_DispatchThreadID) {
    float2 uv = (id.xy + 0.5) / 256; float h = (id.z + 0.5) / 64;
    float4 c = Raise(uv, h), o = c; const float2 at[4] = {float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1)};
    for (int k = 0; k < 4; k++) if (kl[k].more.y > 0) {
        float s = c[k]; for (int i = 0; i < 4; i++) s += Raise(uv + at[i] * kl[k].more.y / 256, h)[k];
        o[k] = s * 0.2;
    }
    outField[id] = o;
}

float HeightOf(float3 p) { float2 d = p.xy - kCam.xy; return p.z + dot(d, d) / (2 * kShell.x); }
float High(float3 p) { return (HeightOf(p) - kShell.y) / (kShell.z - kShell.y); }
float4 FieldAt(float3 p, float h) { return field.SampleLevel(wrap, float3((p.xy + kDrift.xy) / 32000 + 0.5, clamp(h, 0.5 / 64, 1 - 0.5 / 64)), 0) * saturate(32 * h) * (h < 1); }
// kind 0: seen, 1: on the light's way, 2: ... for light scattered often
float Density(float3 p, float h, float4 d, int kind) {
    if (!any(d > 0)) return 0;
    float dist = length(p - kCam.xyz), mip = kind ? 2 : 0;
    float bend = saturate((dist - kBend.y) * kBend.z);
    if (bend > 0) p.xy += (noise.SampleLevel(wrap, float3(p.xy + kAt2b.zw, p.z) * kBend.x, mip).rg - 0.5) * bend * dot(d, float4(kl[0].more.z, kl[1].more.z, kl[2].more.z, kl[3].more.z)) / dot(d, 1);
    float2 a = noise.SampleLevel(wrap, float3(p.xy + kAt01.xy, p.z) * kNoise.x, mip).rg * 2 - 1, b = noise.SampleLevel(wrap, float3(p.xy + kAt01.zw, p.z) * kNoise.y, mip).rg * 2 - 1, c = 0;
    if (!kind && dist < 10000) c = noise.SampleLevel(wrap, float3(p.xy + kAt2b.xy, p.z) * kNoise.z, 0).rg * 2 - 1;
    float o = 0;
    for (int k = 0; k < 4; k++) if (d[k] > 0) {
        const Layer l = kl[k]; float t = saturate((h - l.alt.x) / (l.alt.y - l.alt.x));
        float3 n = float3(a.x, b.x, c.x) * l.blend0.xyz + float3(a.y, b.y, c.y) * l.blend1.xyz;
        float v = lerp(l.area.x, l.area.y, d[k]) + dot(n, lerp(l.low.xyz, l.high.xyz, t));
        v = max(0, lerp(l.area.z, l.area.w, t) * saturate(d[k] / l.more.x) * v);
        float s = v * (kind == 0 ? 1 : kind == 1 ? l.alt.z : l.alt.w);
        o = max(o, s * lerp(0.15, 1, saturate(abs(d[k] - v) * 1.25 - 0.25)));
    }
    return saturate(o);
}
float Through(float3 p, int n, int kind) {      // light that gets to p
    float sum = 0, last = 0;
    [loop] for (int i = 0; i < n; i++) {
        float t = (i + 0.5) / n, e = (i + 1.0) / n; t = 500 * t * t; e = 500 * e * e;
        float3 q = p + kLight.xyz * t; float h = High(q); if (h >= 1) break;
        if (h > 0) sum += Density(q, h, FieldAt(q, h), kind) * (e - last);
        last = e; if (sum * kDrift.z > 5) break;
    }
    return saturate((exp(-sum * kDrift.z) - 0.01) * 1.0101);
}
// what droplets of 5 micrometres do with light (J. Jendersie, E. d'Eon, "An Approximate Mie Scattering Function for Fog and Cloud Rendering", 2023)
float Phase(float u) {
    const float gh = 0.97068, gd = 0.50838, a = 17.061, w = 0.44780;
    float hg = (1 - gh * gh) / pow(max(1 + gh * gh - 2 * gh * u, 1e-5), 1.5), dr = (1 - gd * gd) / pow(1 + gd * gd - 2 * gd * u, 1.5) * (1 + a * u * u) / (1 + a * (1 + 2 * gd * gd) / 3);
    return lerp(hg, dr, w) * 0.0795775;
}
float3 SkyOf(float3 d) {
    float v = 1 - sqrt(asin(saturate(d.z)) / 1.5707963);
    return skyPic.SampleLevel(wrap, float2(atan2(d.y, d.x) / 6.2831853, clamp(v, 0.5 / 108, 1 - 0.5 / 108)), 0).rgb * kSunL.w;
}
// Light of the city's lamps at a place above it (CS_Gather, local_atmosphere_light_pollution_*): from a circle on the ground as wide as it is high
float3 CityAt(float2 at, float mip) { return cityPic.SampleLevel(edge, float2(at.x * kCityBox.x + kCityBox.z, at.y * kCityBox.y + kCityBox.w), mip).rgb; }
float3 City(float3 p, float h) { return CityAt(p.xy, max(log2(max(h, 1) * kCityShape.w) + 1, 0)) * kCity.rgb * pow(saturate(1 - h * kCityShape.x - kCityShape.y), kCityShape.z); }
// Cirrus and the thin veil of ice on the sky behind everything (ps_sky_paraboloid_reflection)
float HG(float g, float u) { return (1 - g * g) / pow(max(1 + g * g - 2 * g * u, 1e-5), 1.5); }
void HazeTo(float3 d, float l, out float3 keep, out float3 add);
float3 Cirrus(float3 d, float3 sky) {
    if (d.z <= 0.0005 || kCirMore.z < 0.5) return sky;
    float up = kCirMore.x - kCam.z; if (up <= 0) return sky;
    float b = (kShell.x + kCam.z) * d.z, t = up * (2 * kShell.x + kCam.z + kCirMore.x) / (b + sqrt(b * b + up * (2 * kShell.x + kCam.z + kCirMore.x)));
    float2 p = kCam.xy + d.xy * t + kCirAt.xy; float mip = 4 * saturate((0.2 - d.z) * 5);
    float which = cirrusPic.SampleLevel(wrap, p * kCirAt.z, mip).b; float2 s = cirrusPic.SampleLevel(wrap, p * kCirAt.w * 2, mip).rg;
    float c = saturate(s.x * which * kCir.x + s.y * (1 - which) * kCir.y), veil = kCir.z * pow(1 - d.z, kCir.w); c *= c;
    float u = dot(d, kLight.xyz), g = kCirL.w, one = HG(g, u);
    float Tv = exp(-veil), Tc = exp(-2.1 * c);                                                   // CloudsHaze, CloudsCirrus in sts_config.xml
    float3 on = kCirL.rgb * (max(0.0795775 * one, 0.1) * (1 - Tv) + Tv * max(0.0795775 * (one + HG(g * 0.6666667, u) * c), kCirMore.y) * (2 / 2.1) * (1 - Tc)), keep, add;
    HazeTo(d, min(t, 60000), keep, add);
    return sky * (1 - keep * (1 - Tv * Tc)) + on * keep;
}
float3 SunShare(float s, float phase) { return saturate((s + 0.25) / 0.3) * phase + saturate((s + 0.02) / 0.12) * 0.3183099; }

[numthreads(8, 8, 1)] void MultiCs(uint3 id : SV_DispatchThreadID) {
    uint z = (uint)kSize.w; float h = (z + 0.5) / 32; float3 p = float3(((id.xy + 0.5) / 128 - 0.5) * 32000 - kDrift.xy, 0);
    p.xy = kCam.xy + (frac((p.xy - kCam.xy) / 32000 + 0.5) - 0.5) * 32000;            // the copy of the place near the camera
    float2 e = p.xy - kCam.xy; p.z = lerp(kShell.y, kShell.z, h) - dot(e, e) / (2 * kShell.x);
    float near = 0; [unroll] for (int k = 0; k < 9; k++) near += dot(FieldAt(p + float3(k % 3 - 1, k / 3 - 1, 0) * 250, h), 1);
    float3 sum = 0;
    if (near > 0) [loop] for (int i = 0; i < 8; i++) {
        float cz = 1 - (2 * i + 1) / 8.0, sz = sqrt(1 - cz * cz), ph = 6.2831853 * frac(i * 0.61803399);
        float3 d = float3(cos(ph) * sz, sin(ph) * sz, cz);
        float len = min(2000, cz > 0 ? (kShell.z - lerp(kShell.y, kShell.z, h)) / cz : (lerp(kShell.y, kShell.z, h) - kShell.y) / -cz);
        int n = max(1, (int)round(len * 0.004)); float ds = len / n, T = 1; float3 L = 0;
        [loop] for (int j = 0; j < n && T > 0.01; j++) {
            float3 q = p + d * (j + 0.5) * ds; float hh = High(q), s = hh > 0 && hh < 1 ? Density(q, hh, FieldAt(q, hh), 2) : 0;
            if (s <= 0) continue;
            float st = exp(-s * kDrift.z * ds);
            L += T * (1 - st) * kDrift.w * kE.rgb * lerp(0.75, 1, Through(q, 4, 2)) * SunShare(s, 0.0795775); T *= st;
        }
        if (d.z > 0) L += SkyOf(d) * max((T - 0.01) / 0.99 - kLight.w, 0) / (1 - kLight.w) * kShell.w;
        else if (kCity.w > 0.5) L += CityAt(p.xy + d.xy * (lerp(kShell.y, kShell.z, h) / -d.z), 5) * kCity.w * kDrift.w * max((T - 0.01) / 0.99 - kLight.w, 0) / (1 - kLight.w) * kBend.w;
        sum += L / 8;
    }
    outMulti[uint3(id.xy, z)] = float4(sum * kE.w / max(kSunL.w, 1e-20), 1);      // (as the sky picture is exposed)
}

// where the light's way down meets the clouds
[numthreads(8, 8, 1)] void ShadowCs(uint3 id : SV_DispatchThreadID) {
    uint2 px = id.xy + uint2(0, (uint)kSize.w * 64); float3 l = kLight.xyz; l.z = max(l.z, 0.06);
    float2 g = ((px + 0.5) / 1024 - 0.5) * 32000;
    float first = 0, od = 0, sum = 0, n = 0; const int N = 48; float dz = (kShell.z - kShell.y) / N, ds = dz / l.z;
    [loop] for (int i = 0; i < N; i++) {
        float z = kShell.z - (i + 0.5) * dz, h = (z - kShell.y) / (kShell.z - kShell.y); float3 q = float3(g + l.xy / l.z * z, z);
        float4 d = field.SampleLevel(wrap, float3((q.xy + kDrift.xy) / 32000 + 0.5, h), 0) * saturate(32 * h);
        q.xy = kCam.xy + (frac((q.xy - kCam.xy) / 32000 + 0.5) - 0.5) * 32000;
        float s = Density(q, h, d, 1) * kDrift.z;
        if (s > 0 && n == 0) first = z + dz * 0.5;
        if (n > 0 || s > 0) { sum += s; n++; } od += s * ds; if (od > 5) break;
    }
    outPic[px] = float4(first, n > 0 ? sum / n : 0, od, 1);
}


float HazeSum(float z) { return z < kFog.y ? z - kFog.y : kFog.z * (1 - exp((kFog.y - z) / kFog.z)); }
void HazeTo(float3 d, float l, out float3 keep, out float3 add) {
    float dz = d.z * l, mist = abs(dz) > 0.5 ? (HazeSum(kCam.z + dz) - HazeSum(kCam.z)) / dz : kCam.z < kFog.y ? 1 : exp((kFog.y - kCam.z) / kFog.z);
    float3 ray = kRay.rgb * l * (kRay.w > 0.5), e, E = 3.14159265 * kSunL.rgb; mist *= kFog.x * l * (kRay.w > 0.5); e = ray + mist; float c = dot(d, kLight.xyz), gg = kFog.w;
    float3 s = ray * (E * 0.0596831 * (1 + c * c) + kAmbL.rgb) + mist * (E * (1 - gg * gg) / pow(max(1 + gg * gg - 2 * gg * c, 1e-4), 1.5) * 0.0795775 + kAmbL.rgb);
    keep = exp(-e); add = s / max(e, 1e-6) * (1 - keep);
}
// light of the clouds towards the camera, and what they let through of the light behind; dist: how far off they are
float4 March(float3 d, float end, float jitter, int most, out float dist) {
    float a = dot(d.xy, d.xy) / (2 * kShell.x), b = d.z, c1 = kCam.z - kShell.z, c0 = kCam.z - kShell.y; dist = 40000;
    float q1 = b * b - 4 * a * c1, q0 = b * b - 4 * a * c0, t0 = 0, t1 = 0, i0 = 1e9, i1 = 1e9; a = max(a, 1e-9);
    // a t^2 + b t + c < 0: under the height
    if (c1 < 0) t1 = 2 * -c1 / (b + sqrt(max(q1, 0))) ; else { if (q1 <= 0 || b >= 0) return float4(0, 0, 0, 1); t0 = 2 * c1 / (-b + sqrt(q1)); t1 = (-b + sqrt(q1)) / (2 * a); }
    if (c0 < 0) { i0 = -1; i1 = 2 * -c0 / (b + sqrt(max(q0, 0))); } else if (q0 > 0 && b < 0) { i0 = 2 * c0 / (-b + sqrt(q0)); i1 = (-b + sqrt(q0)) / (2 * a); }
    if (i0 < t0) t0 = max(t0, i1);
    const float far = 35000; t1 = min(min(t1, end), far); if (t0 >= t1) return float4(0, 0, 0, 1);
    float ph = Phase(dot(d, kLight.xyz)), T = 1, w = 0, wd = 0; float3 L = 0; int fine = 0;
    float big = clamp(t0 * 0.018, 25, 320), t = t0 + big * jitter;
    [loop] for (int i = 0; i < most && t < t1; i++) {
        if (t > i0 && t < i1) { t = i1 + big * jitter; continue; }
        // A ray must not run out of steps: in a thin veil they are longer (as long as it lets 0.94 through), and all of them grow after the first 160.
        // Otherwise what lies behind the veil would be missing
        big = clamp(t * 0.018, 25, 320) * (1 + max(i - most * 0.4, 0) * 0.02); float ds = fine > 0 ? big / 8 : big;
        float3 p = kCam.xyz + d * t; float h = High(p); float4 f = h > 0 && h < 1 ? FieldAt(p, h) : 0; float s = Density(p, h, f, 0);
        if (s > 0 && fine <= 0) { fine = 12; t = max(t - big * 0.875, t0); continue; }                      // it began somewhere on the last step
        if (s > 0) {
            s *= saturate((far - t) / 6000);
            ds = clamp(0.06 / max(s * kDrift.z, 1e-6), ds, big * 0.5);
            float st = exp(-s * kDrift.z * ds), v = T * (1 - st); int n = max(4, (int)(8 * sqrt(T) * saturate(1 - 0.0002 * t)));
            float lit = Through(p, n, 1);
            float3 m = multi.SampleLevel(wrap, float3((p.xy + kDrift.xy) / 32000 + 0.5, clamp(h, 1 / 64.0, 1 - 1 / 64.0)), 0).rgb * kSunL.w;
            L += v * kDrift.w * (kE.rgb * lit * SunShare(s, ph) + saturate((s + 0.2) / 0.3) * m * lerp(0.75, 1, lit));
            if (kCity.w > 0.5) L += v * kDrift.w * City(p, HeightOf(p));
            w += v; wd += v * t; T *= st; fine = 12; if (T < 0.01) { T = 0; break; }
        } else fine--;
        t += ds;
    }
    if (w > 0) { dist = wd / w; float3 keep, add; HazeTo(d, dist, keep, add); L = L * keep + add * (1 - T); }
    return float4(L, T);
}
float ViewW(float z) { return 0.4 * 40000 / (0.4 + z * (40000 - 0.4)); }
float3 Dir(float2 q) { return kFwd.xyz + kRight.xyz * q.x + kUp.xyz * q.y; }
float Noise(float2 p) { return frac(52.9829189 * frac(dot(p, float2(0.0671106, 0.00583715)))); }
[numthreads(8, 8, 1)] void MarchCs(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= (uint2)kSize.xy)) return;
    float2 q = (id.xy + 0.5) / kSize.xy * float2(2, -2) + float2(-1, 1); float3 r = Dir(q); float l = length(r);
    uint W, H, S; depth.GetDimensions(W, H, S); int2 px = min(int2(id.xy) * 2, int2(W, H) - 2);
    float z = min(min(depth.Load(px, 0), depth.Load(px + int2(1, 1), 0)), min(depth.Load(px + int2(1, 0), 0), depth.Load(px + int2(0, 1), 0)));
    float end = z <= 0 ? 1e6 : ViewW(z) * l, dist;
    outPic[id.xy] = March(r / l, end, frac(Noise(id.xy) + kSize.z * 0.61803399), 400, dist); outFar[id.xy] = float2(dist, min(end, 60000));
}
Texture2D<float4> now : register(t8); Texture2D<float4> old : register(t9); Texture2D<float2> farNow : register(t10); Texture2D<float2> farOld : register(t11);
[numthreads(8, 8, 1)] void JoinCs(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= (uint2)kSize.xy)) return; int2 px = id.xy; float4 c = now[px], lo = c, hi = c; float2 f = farNow[px]; float dist = f.x;
    for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) { int2 at = clamp(px + int2(x, y), 0, int2(kSize.xy) - 1); float4 s = now[at]; lo = min(lo, s); hi = max(hi, s); dist = min(dist, farNow[at].x); }
    if (pCam.w > 0.5) {
        float2 q = (px + 0.5) / kSize.xy * float2(2, -2) + float2(-1, 1); float3 v = kCam.xyz + normalize(Dir(q)) * dist - pCam.xyz; float w = dot(v, pFwd.xyz);
        if (w > 1) {
            float2 uv = float2(dot(v, pRight.xyz) / dot(pRight.xyz, pRight.xyz), dot(v, pUp.xyz) / dot(pUp.xyz, pUp.xyz)) / w * float2(0.5, -0.5) + 0.5;
            if (all(uv > 0) && all(uv < 1)) {
                float4 o = old.SampleLevel(edge, uv, 0); float was = farOld.SampleLevel(edge, uv, 0).y;
                bool same = abs(was - f.y) < 0.2 * max(f.y, 1) || (min(was, f.y) > dist);
                float4 pad = (hi - lo) * 0.25; if (same) c = lerp(clamp(o, lo - pad, hi + pad), c, 0.07);
            }
        }
    }
    outPic[px] = c;
}
[numthreads(8, 8, 1)] void PanoCs(uint3 id : SV_DispatchThreadID) {
    float k = 1 - (id.y + 0.5) / 108, el = k * k * 1.5707963, az = (id.x + 0.5) / 256 * 6.2831853, dist;
    float3 d = float3(cos(el) * cos(az), cos(el) * sin(az), sin(el)); float4 c = March(d, 1e6, Noise(id.xy), 110, dist);
    outPic[id.xy] = float4((Cirrus(d, SkyOf(d)) * c.a + c.rgb) / max(kSunL.w, 1e-20), c.a);
}
struct SO { float4 p : SV_POSITION; float2 q : TEXCOORD0; };
SO Vs(uint id : SV_VertexID) { SO o; o.q = float2(id == 1 ? 3 : -1, id == 2 ? 3 : -1); o.p = float4(o.q, 0, 1); return o; }
Texture2D scene : register(t12);

#include "grade.hlsl"

struct PO { float4 c : SV_Target0; float4 d : SV_Target1; };
float EndOf(SO i, uint n) { float z = depth.Load(int2(i.p.xy), n); return z <= 0 ? 60000 : min(ViewW(z) * length(Dir(i.q)), 60000); }
bool Mixed(SO i, float end) { [unroll] for (uint n = 1; n < 4; n++) if (abs(EndOf(i, n) - end) > 0.1 * end) return true; return false; }      // thin wires, edges: the samples do not lie equally far off
// What the half picture has for a place so far off, as CS_ApplyCombinedDeferred: of its four neighbours those not more than a quarter off; if there
// is none, the middle of up to four of nine places around; else the air in front of it alone (the game's volume of haze: no cloud when it lies behind)
bool Fits(float far, float end) { return abs(far - end) < 0.25 * max(far, 1e-5); }
static const int2 kAround[9] = {int2(-1, 1), int2(1, 1), int2(1, -1), int2(-1, -1), int2(-1, 0), int2(0, 1), int2(1, 0), int2(0, -1), int2(0, 0)};
float4 CloudAt(SO i, float end) {
    const float2 q = i.p.xy * 0.5 - 0.5, f = frac(q); const int2 px = floor(q), most = int2(kSize.xy) - 1; float4 s = 0; float sum = 0;
    [unroll] for (int k = 0; k < 4; k++) {
        const int2 o = int2(k & 1, k >> 1), at = clamp(px + o, 0, most); const float w = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y) + 1e-3;
        if (Fits(farNow[at].y, end)) { s += now[at] * w; sum += w; }
    }
    if (sum > 0) return s / sum;
    const int2 mid = int2(i.p.xy) / 2;
    [loop] for (int n = 0; n < 9 && sum < 4; n++) { const int2 at = clamp(mid + kAround[n], 0, most); if (Fits(farNow[at].y, end)) { s += now[at]; sum++; } }
    if (sum > 0) return s / sum;
    const int2 at = clamp(mid, 0, most); return farNow[at].x > end ? float4(0, 0, 0, 1) : now[at];
}
PO Ps(SO i) {
    GradeAt(i.p.y * grEye.w); uint W, H, S; depth.GetDimensions(W, H, S); const float end = EndOf(i, 0); if (S == 4 && Mixed(i, end)) discard;
    float4 s = CloudAt(i, end); bool high = end >= 60000 && kCirMore.z > 0.5; if (s.a > 0.9995 && !high) discard;
    PO o; float3 x = scene.Load(int3(i.p.xy, 0)).rgb; if (high) x = Cirrus(normalize(Dir(i.q)), x); x = x * s.a + s.rgb; o.c = float4(min(x, 60000), 1); o.d = float4(0, 0, 0, s.a); return o;
}
// ... and where they do not: each sample for itself, laid over what it shows (first answer x 1 + what is there x alpha). With one answer for all four, a
// wire that missed the first sample vanished in front of a cloud
PO PsEdge(SO i, uint n : SV_SampleIndex) {
    GradeAt(i.p.y * grEye.w); if (!Mixed(i, EndOf(i, 0))) discard;
    const float end = EndOf(i, n); float4 s = CloudAt(i, end); float3 add = 0; float keep = 1;
    if (end >= 60000 && kCirMore.z > 0.5) { const float3 d = normalize(Dir(i.q)); add = Cirrus(d, 0); keep = dot(Cirrus(d, 1) - add, 1 / 3.0); }
    PO o; o.c = float4(min(add * s.a + s.rgb, 60000), keep * s.a); o.d = float4(0, 0, 0, s.a); return o;
}
