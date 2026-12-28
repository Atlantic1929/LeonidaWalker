#define NOMINMAX
#include "clouds.h"
#include "grade.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

#include "texdict.h"

bool CompileShader(const char* src, const char* entry, const char* target, ID3DBlob** out);      // world_view.cpp

namespace {
const char* kHlsl = R"(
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

)" R"(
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
        big = clamp(t * 0.018, 25, 320); float ds = fine > 0 ? big / 8 : big;
        float3 p = kCam.xyz + d * t; float h = High(p); float4 f = h > 0 && h < 1 ? FieldAt(p, h) : 0; float s = Density(p, h, f, 0);
        if (s > 0 && fine <= 0) { fine = 12; t = max(t - big * 0.875, t0); continue; }                      // it began somewhere on the last step
        if (s > 0) {
            s *= saturate((far - t) / 6000);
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
    outPic[id.xy] = March(r / l, end, frac(Noise(id.xy) + kSize.z * 0.61803399), 220, dist); outFar[id.xy] = float2(dist, min(end, 60000));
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
)" GRADE_HLSL R"(
struct PO { float4 c : SV_Target0; float4 d : SV_Target1; };
PO Ps(SO i) {
    GradeAt(i.p.y * grEye.w);
    float2 q = i.p.xy * 0.5 - 0.5, f = frac(q); int2 px = floor(q); float z = depth.Load(int2(i.p.xy), 0), end = z <= 0 ? 60000 : min(ViewW(z) * length(Dir(i.q)), 60000);
    float4 s = 0; float sum = 0;
    for (int k = 0; k < 4; k++) {
        int2 o = int2(k & 1, k >> 1), at = clamp(px + o, 0, int2(kSize.xy) - 1); float w = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y) + 1e-3;
        w /= 1e-3 + abs(farNow[at].y - end) / max(end, 1); s += now[at] * w; sum += w;
    }
    s /= sum; bool high = z <= 0 && kCirMore.z > 0.5; if (s.a > 0.9995 && !high) discard;
    float n = Noise(i.p.xy) - 0.5; PO o; float3 x = UnFinish(scene.Load(int3(i.p.xy, 0)).rgb); if (high) x = Cirrus(normalize(Dir(i.q)), x); x = x * s.a + s.rgb; o.c = float4(Over(x, Finish(x)) + n / 255, 1); o.d = float4(0, 0, 0, s.a); return o;
}
)";
struct Consts {
    float layers[4][28]; float shell[4], cam[4], fwd[4], right[4], up[4], pcam[4], pfwd[4], pright[4], pup[4], light[4], e[4], fog[4], ray[4], sun[4], amb[4], noise[4], bend[4], at01[4], at2b[4], drift[4], size[4], cir[4], cirL[4], cirAt[4], cirMore[4], city[4], cityShape[4], cityBox[4];
};
static_assert(sizeof(Clouds::Layer) == 112 && sizeof(Consts) % 16 == 0);
template <class T> void Drop(T*& p) { if (p) p->Release(); p = nullptr; }
const int kSlices = 32, kRows = 16;      // of the light inside; of the shadow (64 rows each)

std::string Text(rpf9::Archives& f, const char* path) { const auto d = f.Read(path); return std::string(d.begin(), d.end()); }
// the numbers of <name x= y= .../> or <name value=/> between two places
void Numbers(const std::string& t, size_t from, size_t to, const char* name, float* out, int n) {
    size_t p = t.find(std::string("<") + name + " ", from); if (p == std::string::npos || p >= to) throw std::runtime_error(std::string("clouds: no ") + name);
    const size_t end = t.find('>', p); for (int i = 0; i < n; i++) { p = t.find('"', p); if (p == std::string::npos || p > end) throw std::runtime_error(std::string("clouds: ") + name); out[i] = strtof(t.c_str() + p + 1, nullptr); p = t.find('"', p + 1) + 1; }
}
std::string Between(const std::string& t, const char* a, size_t from, size_t to) { const size_t p = t.find(a, from); if (p == std::string::npos || p >= to) return ""; const size_t b = p + strlen(a); return t.substr(b, t.find('<', b) - b); }
std::string Lower(std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }
std::string Plain(std::string s) { s = Lower(s); for (char& c : s) if (c == '_') c = ' '; return s; }      // as the weathers are shown
}  // namespace

std::shared_ptr<Clouds::Data> Clouds::Read(rpf9::Archives& files) {
    // the first start compiles the shaders: here, on this thread and some more, so that the window does not stand still (they are kept on the disk)
    std::vector<std::thread> crew; for (const char* s : {"FieldCs", "MultiCs", "ShadowCs", "MarchCs", "JoinCs", "PanoCs"}) crew.emplace_back([s] { ID3DBlob* b = nullptr; if (CompileShader(kHlsl, s, "cs_5_0", &b)) b->Release(); });
    for (const char* s : {"Vs", "Ps"}) { ID3DBlob* b = nullptr; if (CompileShader(kHlsl, s, s[0] == 'V' ? "vs_5_0" : "ps_5_0", &b)) b->Release(); }
    for (auto& x : crew) x.join();
    auto out = std::make_shared<Data>(); const std::string t = Text(files, "common/#62dea639e835bf6a");      // common:/data/sts_config.xml
    const char* const names[4] = {"Nimbus", "Cumulus", "Stratus", "Alto"};
    for (int k = 0; k < 4; k++) {
        const size_t a = t.find(std::string("<") + names[k] + ">"), b = t.find(std::string("</") + names[k] + ">"); if (a == std::string::npos || b == std::string::npos) throw std::runtime_error("clouds: settings"); Layer& l = out->layers[k];
        Numbers(t, a, b, "NoiseWeightsLow", l.low, 3); Numbers(t, a, b, "NoiseWeightsHigh", l.high, 3); Numbers(t, a, b, "ErosionArea", l.erosion, 2); Numbers(t, a, b, "Density", l.density, 2);
        Numbers(t, a, b, "NoiseBlend0", l.blend0, 3); Numbers(t, a, b, "NoiseBlend1", l.blend1, 3); Numbers(t, a, b, "AltitudeBlendMinMax", l.alt, 2); Numbers(t, a, b, "LightingDensityScale", &l.light, 1);
        Numbers(t, a, b, "MultiScatteringDensityScale", &l.multi, 1); Numbers(t, a, b, "ShapeFade", &l.fade, 1); Numbers(t, a, b, "DilationWeight", &l.dilation, 1); Numbers(t, a, b, "NoiseDisplacement", &l.shift, 1);
    }
    const size_t c = t.find("<Clouds>"), e = t.find("</Clouds>"), all = t.size(); if (c == std::string::npos) throw std::runtime_error("clouds: settings");
    Numbers(t, c, e, "Scattering", out->scatter, 3); Numbers(t, c, e, "Absorption", out->absorb, 3); Numbers(t, 0, all, "CloudNoiseScale", out->scale, 3); Numbers(t, 0, all, "CloudNoiseVelocityScale", out->speed, 3);
    Numbers(t, 0, all, "CloudNoiseDisplacementScale", &out->bend[0], 1); Numbers(t, 0, all, "CloudNoiseDisplacementDistanceMin", &out->bend[1], 1); Numbers(t, 0, all, "CloudNoiseDisplacementDistanceMax", &out->bend[2], 1);
    Numbers(t, 0, all, "CloudNoiseDisplacementVelocityScale", &out->bend[3], 1); Numbers(t, 0, all, "MultiScatterSkyRadianceScale", &out->skyShare, 1); Numbers(t, 0, all, "MultiScatterRadianceTransmittanceBias", &out->bias, 1);

    rpf9::Entry en; const auto d = files.Read("textures/textures/graphics/graphics", &en); const auto list = texdict::List(d, en.system);
    std::vector<std::pair<uint32_t, int>> have;
    auto picture = [&](uint32_t hash, bool deep = false) {
        for (auto& h : have) if (h.first == hash) return h.second;
        int at = -1; for (auto& x : list) if (x.hash == hash) {
            Picture p{x.width, x.height, x.kind == "3d" ? x.depth : 1, x.dxgi, {}}; const int n = x.kind == "3d" || deep ? std::max(1, x.levels - 2) : 1;      // (blocks of 4 x 4 have to fit)
            for (int l = 0; l < n; l++) p.levels.push_back(texdict::Read(d, x, 0, l)); at = (int)out->pictures.size(); out->pictures.push_back(std::move(p)); break;
        }
        have.push_back({hash, at}); return at;
    };
    out->profile = picture(0x0e5628eb); out->noise = picture(0x8c026145); if (out->profile < 0 || out->noise < 0) throw std::runtime_error("clouds: textures");
    out->cirrus = picture(0x9c2b9948, true); out->city = picture(0x3884dde1, true); out->dot = picture(0xb660425c); out->twinkle = picture(0xdfe89cd3, true); out->blink[0] = picture(0x9c2fad0e); out->blink[1] = picture(0x3a1fbda0);
    const std::string vs = Text(files, "common/data/visualsettings.dat"); auto set = [&](const char* k, float& to) { const size_t p = vs.find(k); if (p != std::string::npos && strchr(" \t", vs[p + strlen(k)])) to = strtof(vs.c_str() + p + strlen(k), nullptr); };
    set("misc.fog.cirrus_control_scale", out->cirrusTile[0]); set("misc.fog.cirrus_scale", out->cirrusTile[1]); const char* const box[4] = {"min_x", "min_y", "max_x", "max_y"};
    for (int k = 0; k < 4; k++) set((std::string("misc.fog.light_pollution.bounds_") + box[k]).c_str(), out->cityBox[k]);
    const std::string w = Text(files, "common/data/levels/americas/weather.xml");
    for (size_t p = 0; (p = w.find("<Name>", p)) != std::string::npos;) {
        size_t next = w.find("<Name>", p + 6); if (next == std::string::npos) next = w.size();
        const std::string a = Between(w, "<CloudMapA>", p, next), b = Between(w, "<CloudMapB>", p, next), name = Plain(Between(w, "<TimeCycleName>", p, next));
        if (!a.empty() && !name.empty()) {
            Map m; m.weather = name; m.a = picture(rpf9::Joaat(a)); m.b = picture(rpf9::Joaat(b)); float lo, hi, angle; Numbers(w, p, next, "WindMin", &lo, 1); Numbers(w, p, next, "WindMax", &hi, 1); Numbers(w, p, next, "WindAngle", &angle, 1);
            m.wind[0] = sinf(angle * 0.01745329f) * (lo + hi) / 2; m.wind[1] = cosf(angle * 0.01745329f) * (lo + hi) / 2; bool known = false; for (auto& x : out->maps) known |= x.weather == m.weather; if (!known) out->maps.push_back(m);
        }
        p = next;
    }
    return out;
}

bool Clouds::Has(const std::string& weather) const { const std::string n = Plain(weather); if (data_) for (auto& m : data_->maps) if (m.weather == n) return m.a >= 0 && m.b >= 0; return false; }

bool Clouds::Make(ID3D11Device* dev) {
    bool ok = true; ID3DBlob* b = nullptr;
    auto cs = [&](const char* entry, ID3D11ComputeShader** out) { if (!CompileShader(kHlsl, entry, "cs_5_0", &b)) { ok = false; return; } ok &= SUCCEEDED(dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, out)); b->Release(); };
    cs("FieldCs", &fieldCs_); cs("MultiCs", &multiCs_); cs("ShadowCs", &shadowCs_); cs("MarchCs", &marchCs_); cs("JoinCs", &joinCs_); cs("PanoCs", &panoCs_);
    if (CompileShader(kHlsl, "Vs", "vs_5_0", &b)) { dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &vs_); b->Release(); }
    if (CompileShader(kHlsl, "Ps", "ps_5_0", &b)) { dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &ps_); b->Release(); }
    D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = sizeof(Consts); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; dev->CreateBuffer(&bd, nullptr, &cb_);
    D3D11_SAMPLER_DESC sd = {}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; sd.MaxLOD = 99; dev->CreateSamplerState(&sd, &wrap_);
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; dev->CreateSamplerState(&sd, &clamp_);
    D3D11_BLEND_DESC bl = {}; bl.IndependentBlendEnable = TRUE; for (auto& r : bl.RenderTarget) r.RenderTargetWriteMask = 15;
    auto& r1 = bl.RenderTarget[1]; r1.BlendEnable = TRUE; r1.SrcBlend = r1.SrcBlendAlpha = D3D11_BLEND_ZERO; r1.DestBlend = r1.DestBlendAlpha = D3D11_BLEND_SRC_ALPHA; r1.BlendOp = r1.BlendOpAlpha = D3D11_BLEND_OP_ADD; dev->CreateBlendState(&bl, &blend_);
    D3D11_DEPTH_STENCIL_DESC ds = {}; dev->CreateDepthStencilState(&ds, &off_); D3D11_RASTERIZER_DESC rd = {}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE; dev->CreateRasterizerState(&rd, &raster_);
    for (auto& p : data_->pictures) {
        const int unit = p.dxgi >= 70 ? 4 : 1; std::vector<D3D11_SUBRESOURCE_DATA> init; ID3D11ShaderResourceView* v = nullptr;
        for (size_t l = 0; l < p.levels.size(); l++) { const int w = std::max(1, (std::max(1, p.width >> l) + unit - 1) / unit), h = std::max(1, (std::max(1, p.height >> l) + unit - 1) / unit), dd = std::max(1, p.depth >> l); const UINT slice = (UINT)(p.levels[l].size() / dd); init.push_back({p.levels[l].data(), slice / h, slice}); (void)w; }
        if (p.depth > 1) { D3D11_TEXTURE3D_DESC t = {(UINT)p.width, (UINT)p.height, (UINT)p.depth, (UINT)init.size(), (DXGI_FORMAT)p.dxgi, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0}; ID3D11Texture3D* x = nullptr; if (SUCCEEDED(dev->CreateTexture3D(&t, init.data(), &x))) { dev->CreateShaderResourceView(x, nullptr, &v); x->Release(); } }
        else { D3D11_TEXTURE2D_DESC t = {}; t.Width = p.width; t.Height = p.height; t.MipLevels = (UINT)init.size(); t.ArraySize = 1; t.Format = (DXGI_FORMAT)p.dxgi; t.SampleDesc.Count = 1; t.Usage = D3D11_USAGE_IMMUTABLE; t.BindFlags = D3D11_BIND_SHADER_RESOURCE; ID3D11Texture2D* x = nullptr; if (SUCCEEDED(dev->CreateTexture2D(&t, init.data(), &x))) { dev->CreateShaderResourceView(x, nullptr, &v); x->Release(); } }
        pic_.push_back(v); ok &= v != nullptr; p.levels.clear(); p.levels.shrink_to_fit();
    }
    auto volume = [&](int w, int d, DXGI_FORMAT f, ID3D11ShaderResourceView** s, ID3D11UnorderedAccessView** u) {
        D3D11_TEXTURE3D_DESC t = {(UINT)w, (UINT)w, (UINT)d, 1, f, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, 0}; ID3D11Texture3D* x = nullptr;
        ok &= SUCCEEDED(dev->CreateTexture3D(&t, nullptr, &x)); if (x) { dev->CreateShaderResourceView(x, nullptr, s); dev->CreateUnorderedAccessView(x, nullptr, u); x->Release(); }
    };
    volume(256, 64, DXGI_FORMAT_R8G8B8A8_UNORM, &fieldSrv_, &fieldUav_); volume(128, 32, DXGI_FORMAT_R16G16B16A16_FLOAT, &multiSrv_, &multiUav_);
    D3D11_TEXTURE2D_DESC t = {}; t.Width = t.Height = 1024; t.MipLevels = t.ArraySize = 1; t.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; t.SampleDesc.Count = 1; t.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* x = nullptr; ok &= SUCCEEDED(dev->CreateTexture2D(&t, nullptr, &x)); if (x) { dev->CreateShaderResourceView(x, nullptr, &shadowSrv_); dev->CreateUnorderedAccessView(x, nullptr, &shadowUav_); x->Release(); }
    t.Width = 256; t.Height = 108; t.Format = DXGI_FORMAT_R32G32B32A32_FLOAT; ok &= SUCCEEDED(dev->CreateTexture2D(&t, nullptr, &panoTex_)); if (panoTex_) { dev->CreateShaderResourceView(panoTex_, nullptr, &panoSrv_); dev->CreateUnorderedAccessView(panoTex_, nullptr, &panoUav_); }
    t.BindFlags = 0; t.Usage = D3D11_USAGE_STAGING; t.CPUAccessFlags = D3D11_CPU_ACCESS_READ; dev->CreateTexture2D(&t, nullptr, &panoRead_);
    return ok && vs_ && ps_ && cb_ && wrap_ && clamp_ && blend_ && off_ && raster_ && panoRead_;
}

void Clouds::Constants(ID3D11DeviceContext* ctx, const View& v, int slice) {
    Consts c = {}; const Data& d = *data_; memcpy(c.layers, d.layers, sizeof c.layers);
    auto put = [](float* o, const float* a, float w) { o[0] = a[0]; o[1] = a[1]; o[2] = a[2]; o[3] = w; };
    c.shell[0] = v.radius; c.shell[1] = v.base; c.shell[2] = v.top; c.shell[3] = d.skyShare;
    put(c.cam, v.cam, v.time); put(c.fwd, v.fwd, 0); put(c.right, v.right, 0); put(c.up, v.up, 0); put(c.pcam, pcam_, history_ ? 1.0f : 0.0f); put(c.pfwd, pf_, 0); put(c.pright, pr_, 0); put(c.pup, pu_, 0);
    put(c.light, v.light, d.bias); put(c.e, v.energy, v.multi); memcpy(c.fog, v.haze, 16); memcpy(c.ray, v.ray, 16); put(c.sun, v.sun, v.skyGain); put(c.amb, v.amb, 0);
    for (int k = 0; k < 3; k++) c.noise[k] = 1 / d.scale[k]; c.bend[0] = 1 / d.bend[0]; c.bend[1] = d.bend[1]; c.bend[2] = 1 / std::max(d.bend[2] - d.bend[1], 1.0f);
    memcpy(c.at01, noiseAt_[0], 16); memcpy(c.at2b, noiseAt_[2], 8); memcpy(c.at2b + 2, bendAt_, 8); memcpy(c.drift, drift_, 8);
    const float s = (d.scatter[0] + d.scatter[1] + d.scatter[2]) / 3, a = (d.absorb[0] + d.absorb[1] + d.absorb[2]) / 3; c.drift[2] = s + a; c.drift[3] = s / std::max(s + a, 1e-6f);
    c.size[0] = (float)w_; c.size[1] = (float)h_; c.size[2] = (float)(frame_ % 1024); c.size[3] = (float)slice;
    static const bool noCirrus = [] { const char* e = getenv("TTPF_CIRRUS"); return e && *e == '0'; }(), noCity = [] { const char* e = getenv("TTPF_CITY"); return e && *e == '0'; }();      // testing aids
    memcpy(c.cir, v.cirrus, 16); memcpy(c.cirL, v.cirrusLight, 16); c.cirAt[0] = cirrusAt_[0]; c.cirAt[1] = cirrusAt_[1]; c.cirAt[2] = d.cirrusTile[0] * 2e-5f; c.cirAt[3] = d.cirrusTile[1] * 2e-5f;
    c.cirMore[0] = v.cirrusHeight; c.cirMore[1] = v.cirrusLeast; c.cirMore[2] = !noCirrus && d.cirrus >= 0 && v.cirrus[0] + v.cirrus[1] + v.cirrus[2] > 0 ? 1.0f : 0.0f;
    const bool city = !noCity && d.city >= 0 && v.cityLight[0] + v.cityLight[1] + v.cityLight[2] > 0; put(c.city, v.cityLight, city ? 1.0f : 0.0f); const float tall = 1 / std::max(v.cityShape[1] - v.cityShape[0], 0.001f), *b = d.cityBox;
    c.cityShape[0] = tall; c.cityShape[1] = -v.cityShape[0] * tall; c.cityShape[2] = v.cityShape[2]; c.cityShape[3] = 1 / std::max(v.cityShape[3], 1.0f);
    c.cityBox[0] = 1 / (b[2] - b[0]); c.cityBox[1] = -1 / (b[3] - b[1]); c.cityBox[2] = -b[0] * c.cityBox[0]; c.cityBox[3] = b[3] / (b[3] - b[1]); c.bend[3] = v.cityGain;
    D3D11_MAPPED_SUBRESOURCE m; if (SUCCEEDED(ctx->Map(cb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { memcpy(m.pData, &c, sizeof c); ctx->Unmap(cb_, 0); }
}

void Clouds::Prepare(ID3D11Device* dev, ID3D11DeviceContext* ctx, const std::string& weather, const View& v) {
    if (!data_ || failed_) return;
    if (!fieldCs_ && !Make(dev)) { failed_ = true; Release(true); return; }
    if (w_ != (v.width + 1) / 2 || h_ != (v.height + 1) / 2) {
        Release(false); w_ = (v.width + 1) / 2; h_ = (v.height + 1) / 2;
        auto make = [&](DXGI_FORMAT f, ID3D11ShaderResourceView** s, ID3D11UnorderedAccessView** u) {
            D3D11_TEXTURE2D_DESC t = {}; t.Width = w_; t.Height = h_; t.MipLevels = t.ArraySize = 1; t.Format = f; t.SampleDesc.Count = 1; t.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            ID3D11Texture2D* x = nullptr; if (SUCCEEDED(dev->CreateTexture2D(&t, nullptr, &x))) { dev->CreateShaderResourceView(x, nullptr, s); dev->CreateUnorderedAccessView(x, nullptr, u); x->Release(); }
        };
        make(DXGI_FORMAT_R16G16B16A16_FLOAT, &nowSrv_[0], &nowUav_[0]); for (int k = 0; k < 2; k++) { make(DXGI_FORMAT_R16G16B16A16_FLOAT, &oldSrv_[k], &oldUav_[k]); make(DXGI_FORMAT_R32G32_FLOAT, &farSrv_[k], &farUav_[k]); }
    }
    const std::string n = Plain(weather); int at = -1; for (size_t i = 0; i < data_->maps.size(); i++) if (data_->maps[i].weather == n) at = (int)i; if (at < 0) return; const Map& map = data_->maps[at];
    // the wind: the clouds and each size of noise go at speeds of their own
    const float dt = v.still || last_ < 0 ? 0 : std::clamp(v.time - last_, 0.0f, 0.25f); last_ = v.time;
    for (int a = 0; a < 2; a++) {
        drift_[a] = fmodf(drift_[a] - map.wind[a] * dt, 32000); for (int k = 0; k < 3; k++) noiseAt_[k][a] = fmodf(noiseAt_[k][a] - map.wind[a] * data_->speed[k] * dt, data_->scale[k]); bendAt_[a] = fmodf(bendAt_[a] - map.wind[a] * data_->bend[3] * dt, data_->bend[0]);
    }
    for (int a = 0; a < 2; a++) cirrusAt_[a] = fmodf(cirrusAt_[a] - map.wind[a] * dt, 1 / (data_->cirrusTile[0] * 2e-5f));
    ID3D11SamplerState* smp[2] = {wrap_, clamp_}; ctx->CSSetSamplers(0, 2, smp); ctx->CSSetConstantBuffers(0, 1, &cb_); ID3D11ShaderResourceView *none2[2] = {}, *high[2] = {data_->cirrus < 0 ? nullptr : pic_[data_->cirrus], data_->city < 0 ? nullptr : pic_[data_->city]}; ctx->CSSetShaderResources(13, 2, high);
    ID3D11ShaderResourceView* in[7] = {pic_[map.a], pic_[map.b], pic_[data_->profile], pic_[data_->noise], nullptr, nullptr, v.sky}, *none[13] = {}; ID3D11UnorderedAccessView* no[2] = {};
    auto run = [&](ID3D11ComputeShader* cs, ID3D11UnorderedAccessView* out, int slice, int x, int y, int z) {
        Constants(ctx, v, slice); ctx->CSSetShader(cs, nullptr, 0); ctx->CSSetUnorderedAccessViews(0, 1, &out, nullptr); ctx->Dispatch(x, y, z); ctx->CSSetUnorderedAccessViews(0, 1, no, nullptr);
    };
    ctx->CSSetShaderResources(0, 7, in); bool all = false;
    if (at != map_) { map_ = at; run(fieldCs_, fieldUav_, 0, 32, 32, 16); all = true; history_ = false; }
    ctx->CSSetShaderResources(4, 1, &fieldSrv_);
    uint64_t h = 14695981039346656037ull; auto mix = [&](const float* f, int c) { for (int i = 0; i < c; i++) { uint32_t u; memcpy(&u, f + i, 4); h = (h ^ u) * 1099511628211ull; h ^= h >> 29; } }; mix(v.light, 3); mix(&v.base, 4); 
    if (h != light_) { light_ = h; all = true; passes_ = 0; }
    // light (or weather) changed: the shadow at once, the light inside over the next frames; the wind: a little each frame
    if (all) for (int k = 0; k < kRows; k++) run(shadowCs_, shadowUav_, k, 128, 8, 1); else run(shadowCs_, shadowUav_, frame_ % kRows, 128, 8, 1);
    for (int k = 0, c = all ? kSlices : passes_ < kSlices ? 4 : 1; k < c; k++, passes_++) { run(multiCs_, multiUav_, slice_, 16, 16, 1); slice_ = (slice_ + 1) % kSlices; }
    ctx->CSSetShaderResources(5, 1, &multiSrv_);
    // the sky with them in it, for what mirrors it and for its light
    if (asked_) {
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ctx->Map(panoRead_, 0, D3D11_MAP_READ, all ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) {
            double s[4][3] = {}, open = 0, full = 0; const float pi = 3.14159265f;
            for (int y = 0; y < 108; y++) {
                const float* p = (const float*)((const char*)m.pData + (size_t)y * m.RowPitch); float k = 1 - (y + 0.5f) / 108, el = k * k * pi / 2, k0 = 1 - y / 108.0f, k1 = 1 - (y + 1) / 108.0f, dw = (sinf(k0 * k0 * pi / 2) - sinf(k1 * k1 * pi / 2)) * 2 * pi / 256;
                for (int i = 0; i < 256; i++, p += 4) { const float az = (i + 0.5f) / 256 * 2 * pi, d[4] = {1, cosf(el) * cosf(az), cosf(el) * sinf(az), sinf(el)}; for (int a = 0; a < 4; a++) for (int q = 0; q < 3; q++) s[a][q] += p[q] * dw * d[a]; const float c = std::max(d[1] * v.light[0] + d[2] * v.light[1] + d[3] * v.light[2], 0.0f), w = dw * c * c * c * c; open += p[3] * w; full += w; }
            }
            ctx->Unmap(panoRead_, 0); asked_ = false; const float go = haveAmb_ && !all ? 0.1f : 1; auto to = [&](float& x, double y) { if (std::isfinite(y)) x += ((float)y - x) * go; };
            for (int a = 0; a < 4; a++) for (int q = 0; q < 3; q++) to(amb_[a][q], s[a][q]); to(through_, open / std::max(full, 1e-9)); haveAmb_ = true;
        }
    }
    if (all || (frame_ & 3) == 0) { run(panoCs_, panoUav_, 0, 32, 14, 1); if (!asked_) { ctx->CopyResource(panoRead_, panoTex_); asked_ = true; } }
    ctx->CSSetShaderResources(0, 13, none); ctx->CSSetShaderResources(13, 2, none2); frame_++;
}

bool Clouds::Ambient(float amb[4][4], float& through) const { if (!haveAmb_) return false; memcpy(amb, amb_, sizeof amb_); through = through_; return true; }

void Clouds::Draw(ID3D11DeviceContext* ctx, const View& v) {
    if (!data_ || failed_ || map_ < 0 || !nowUav_[0]) return; const Map& map = data_->maps[map_]; const int cur = frame_ & 1, prev = cur ^ 1; ID3D11UnorderedAccessView* no[2] = {}; ID3D11ShaderResourceView* none[13] = {};
    ID3D11SamplerState* smp[2] = {wrap_, clamp_}; ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->CSSetSamplers(0, 2, smp); ctx->CSSetConstantBuffers(0, 1, &cb_); Constants(ctx, v, 0);
    ID3D11ShaderResourceView* in[8] = {pic_[map.a], pic_[map.b], pic_[data_->profile], pic_[data_->noise], fieldSrv_, multiSrv_, v.sky, v.depth}; ctx->CSSetShaderResources(0, 8, in); ID3D11ShaderResourceView *none2[2] = {}, *high[2] = {data_->cirrus < 0 ? nullptr : pic_[data_->cirrus], data_->city < 0 ? nullptr : pic_[data_->city]}; ctx->CSSetShaderResources(13, 2, high);
    ID3D11UnorderedAccessView* out[2] = {nowUav_[0], farUav_[cur]}; ctx->CSSetShader(marchCs_, nullptr, 0); ctx->CSSetUnorderedAccessViews(0, 2, out, nullptr); ctx->Dispatch((w_ + 7) / 8, (h_ + 7) / 8, 1); ctx->CSSetUnorderedAccessViews(0, 2, no, nullptr);
    ID3D11ShaderResourceView* j[4] = {nowSrv_[0], oldSrv_[prev], farSrv_[cur], farSrv_[prev]}; ctx->CSSetShaderResources(8, 4, j); out[0] = oldUav_[cur]; out[1] = nullptr; ctx->CSSetShader(joinCs_, nullptr, 0); ctx->CSSetUnorderedAccessViews(0, 2, out, nullptr);
    ctx->Dispatch((w_ + 7) / 8, (h_ + 7) / 8, 1); ctx->CSSetUnorderedAccessViews(0, 2, no, nullptr); ctx->CSSetShaderResources(0, 13, none); ctx->CSSetShaderResources(13, 2, none2); ctx->CSSetShader(nullptr, nullptr, 0);
    history_ = true; memcpy(pcam_, v.cam, 12); memcpy(pf_, v.fwd, 12); memcpy(pr_, v.right, 12); memcpy(pu_, v.up, 12);
    ID3D11RenderTargetView* rt[2] = {v.target, v.direct}; ctx->OMSetRenderTargets(v.direct ? 2 : 1, rt, nullptr); const float bf[4] = {}; ctx->OMSetBlendState(blend_, bf, 0xffffffff); ctx->OMSetDepthStencilState(off_, 0); ctx->RSSetState(raster_);
    ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->VSSetShader(vs_, nullptr, 0); ctx->PSSetShader(ps_, nullptr, 0);
    ID3D11Buffer* was = nullptr; ctx->PSGetConstantBuffers(0, 1, &was); ctx->PSSetConstantBuffers(0, 1, &cb_);
    ID3D11ShaderResourceView *p7[2] = {v.depth, oldSrv_[cur]}, *p10 = farSrv_[cur], *p12 = v.scene; ctx->PSSetShaderResources(7, 2, p7); ctx->PSSetShaderResources(10, 1, &p10); ctx->PSSetShaderResources(12, 1, &p12);
    ID3D11SamplerState* had[2] = {}; ctx->PSGetSamplers(0, 2, had); ctx->PSSetSamplers(0, 2, smp); ID3D11ShaderResourceView* was13 = nullptr; ctx->PSGetShaderResources(13, 1, &was13); ctx->PSSetShaderResources(13, 1, high); ctx->Draw(3, 0);
    ctx->PSSetSamplers(0, 2, had); for (auto* x : had) if (x) x->Release(); ctx->PSSetShaderResources(13, 1, &was13); if (was13) was13->Release();
    ctx->PSSetShaderResources(7, 6, none); ctx->PSSetConstantBuffers(0, 1, &was); if (was) was->Release(); ctx->OMSetBlendState(nullptr, bf, 0xffffffff);
}

void Clouds::Release(bool all) {
    for (int k = 0; k < 2; k++) { Drop(nowSrv_[k]); Drop(nowUav_[k]); Drop(oldSrv_[k]); Drop(oldUav_[k]); Drop(farSrv_[k]); Drop(farUav_[k]); } w_ = h_ = 0; history_ = false; if (!all) return;
    for (auto& p : pic_) Drop(p); pic_.clear(); Drop(fieldCs_); Drop(multiCs_); Drop(shadowCs_); Drop(marchCs_); Drop(joinCs_); Drop(panoCs_); Drop(vs_); Drop(ps_); Drop(cb_); Drop(wrap_); Drop(clamp_); Drop(blend_); Drop(off_); Drop(raster_); Drop(panoTex_); Drop(panoRead_);
    Drop(fieldSrv_); Drop(multiSrv_); Drop(shadowSrv_); Drop(panoSrv_); Drop(fieldUav_); Drop(multiUav_); Drop(shadowUav_); Drop(panoUav_); map_ = -2;
}
