#include "project_textures.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <fstream>

#include <xmmintrin.h>
#include "imgui.h"
#include "atlas.h"
#include "world_view.h"
#include <unordered_set>
#include "grade.h"
#include "perf.h"
#include "parallel.h"
#include "rt_shadow.h"
#include "world_index.h"
#include "collision_gpu.h"

template <class T> static void SafeRelease(void*& p) { if (p) { ((T*)p)->Release(); p = nullptr; } }
#define REL(T, p) SafeRelease<T>(*(void**)&(p))

namespace {
struct M4 { float m[4][4]; };
M4 Mul(const M4& a, const M4& b) {
    M4 r{};
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { float s = 0; for (int k = 0; k < 4; k++) s += a.m[i][k] * b.m[k][j]; r.m[i][j] = s; }
    return r;
}
void Cross(const float* a, const float* b, float* o) { o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0]; }
void Norm(float* v) { float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (l > 1e-20f) { v[0] /= l; v[1] /= l; v[2] /= l; } }
float Dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
M4 LookAtRH(const float* eye, const float* at, const float* up) {
    float z[3] = {eye[0] - at[0], eye[1] - at[1], eye[2] - at[2]}; Norm(z);
    float x[3]; Cross(up, z, x); Norm(x);
    float y[3]; Cross(z, x, y);
    return {{{x[0], y[0], z[0], 0}, {x[1], y[1], z[1], 0}, {x[2], y[2], z[2], 0}, {-Dot(x, eye), -Dot(y, eye), -Dot(z, eye), 1}}};
}
// reversed Z: near -> 1, far -> 0 (much better precision over kilometres with a 32-bit float depth buffer)
M4 PerspectiveRevRH(float fovY, float aspect, float zn, float zf) {
    float ys = 1.0f / tanf(fovY / 2), xs = ys / aspect;
    return {{{xs, 0, 0, 0}, {0, ys, 0, 0}, {0, 0, zn / (zf - zn), -1}, {0, 0, zf * zn / (zf - zn), 0}}};
}
// inverse of a 4x4 matrix (Gauss-Jordan, in double: the reversed-Z projection spans 0.4 m .. 40 km)
M4 Inverse(const M4& a) {
    double m[4][8];
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { m[i][j] = a.m[i][j]; m[i][j + 4] = i == j; }
    for (int c = 0; c < 4; c++) {
        int pv = c;
        for (int r = c + 1; r < 4; r++) if (fabs(m[r][c]) > fabs(m[pv][c])) pv = r;
        if (pv != c) for (int j = 0; j < 8; j++) std::swap(m[c][j], m[pv][j]);
        double d = m[c][c]; if (fabs(d) < 1e-300) return M4{};
        for (int j = 0; j < 8; j++) m[c][j] /= d;
        for (int r = 0; r < 4; r++) if (r != c) { double f = m[r][c]; for (int j = 0; j < 8; j++) m[r][j] -= f * m[c][j]; }
    }
    M4 r{};
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) r.m[i][j] = (float)m[i][j + 4];
    return r;
}
const float kFov = 1.0f, kNear = 0.4f, kFar = 40000.0f;
const size_t kModelBudget = (size_t)1536 << 20;

struct CB {
    M4 viewProj;
    float cam[4];       // xyz camera, w fog density
    float sun[4];
    float params[4];    // x textured, y alpha (1 cut-out, 2 blend, 3 blend x vertex alpha), z wire pass, w water
    float sky[4];
    float mat[4];       // x how far the mask's alpha holds the palette colour back (-1: no palette rule), y its sharpening
    float one[16];      // the material's constants: one0..one3 of the shader
};
struct LineVert { float p[3]; uint32_t c; };
struct Inst { float r[12]; float fade; uint32_t tint; };   // fade: 0 drawn, (0,1] fading in, [-1,0) fading out;
                                                         // tint: RGBA8 colour x albedo by its a (grass), 0 none

const char* kHlsl = R"(
cbuffer C : register(b0) { row_major float4x4 viewProj; float4 cam; float4 sun; float4 params; float4 sky; float4 mat;
    float3 colour2; float nrmScale;                 // one-texture material: second colour (linear), normal strength
    float tdLow; float tdHigh; float tdPower; float tdOn;           // terrain decal: height blend (2: x texture alpha)
    float tdAmount; float tdGain; float tdKeep; float tdByAlpha;    // ... and its palette paint
    float opacity; float cutout; float relief; float onePad;       // relief: how far a decal's normal map replaces the ground's
};
// The commonest kinds of part have a version of the shader of their own (WorldView::Kind), with what is fixed for them written in:
// the same sums, without the other kinds' branches. SOLID: nothing is cut out or fading, so hidden pixels need not be shaded
#ifndef KIND
#define KIND 0
#define SOLID 0
#endif
#ifndef ROOM
#define ROOM 0
#endif
#if KIND == 0
#define LAYW sky.w
#define TERRAIN (sky.w > 0.5 && sky.w < 1.5)
#define TWOLAYER (params.x > 0.5 && sky.w > 2.03 && sky.w < 2.5)
#define PAINT (params.x > 0.5 && sky.w > 1.5 && sky.w < 2.5)
#else
#define TERRAIN (KIND == 3)
#define TWOLAYER (KIND == 2)
#define PAINT (KIND == 2)
#if KIND == 1 || KIND == 4
#define LAYW 0.0
#else
#define LAYW sky.w
#endif
#if KIND == 4
#define params float4(1, -1, 0, 0)
#else
#define params float4(1, 1, 0, 0)
#endif
#endif
#if SOLID
#define cutout 0.0
#define tdOn 0.0
#endif
cbuffer T : register(b1) {                          // terrain material, one component per layer
    float4 vtAmount; float4 vtGain; float4 vtKeep;  // colour painted on the vertices
    float4 uvSet;                                   // 1: uv0 x uv0Scale, 2: uv1, 3: uv2
    float4 ttAmount; float4 ttGain;                 // tint texture
    float4 power;                                   // sharpness of the blend
    float2 uv0Scale; float lookupSet; float tintSet;
    float4 ttKeep; float4 hOffset; float4 hScale; float4 nStrength;
    float2 uv0Offset; float2 uv1Scale;
    float2 uv1Offset; float paintFirst; float paintByAlpha;
    float tintByAlpha; float lookupClamp; float tintInset; float pad0; float4 pad1;
};
cbuffer D : register(b2) { float4 dtShape[4]; float4 dtHow[4]; uint4 dtTable[4]; };   // close-up detail per colour layer: relief, tiles u, v,
                                                                  // brightness / mask, layer (-1: from the map), two samples, turn
Texture2D tex : register(t0);
Texture2D tex1 : register(t1);
Texture2D tex2 : register(t2);
Texture2D tex3 : register(t3);
Texture2D nrm0 : register(t4);
Texture2D nrm1 : register(t5);
Texture2D nrm2 : register(t6);
Texture2D nrm3 : register(t7);
Texture2D bnoise : register(t8);                    // terrain: lookup texture; signs: glyph atlas
Texture2D ttex : register(t9);                      // terrain: tint texture
Texture2D mat0 : register(t10);                     // terrain: material maps (blue: height, alpha: how far paints take)
Texture2D mat1 : register(t11);
Texture2D mat2 : register(t12);
Texture2D mat3 : register(t13);
Texture2DArray fine : register(t14);                // the game's 32 detail layers: relief in rg, brightness in b
Texture2D fineNoise : register(t15);
Texture2D matmap2 : register(t22);                  // material maps of a third and fourth layer
Texture2D matmap3 : register(t23);
Texture2DArray ramps : register(t26);               // the vehicles' colour ramps: a row each, eight layers
cbuffer V : register(b3) { float4 vk[2560]; };      // vehicle props: 10 rows a material (openvi_vehicles.py lays them out)
Texture2D gloss : register(t27);                     // r metalness, g roughness (there where onePad is 1)
Texture2D gloss1 : register(t33);                    // ... of a two-layer material's layer 1
Texture2D noiseA : register(t24);                    // the game's noise images: three independent channels ...
Texture2D noiseB : register(t25);                    // ... and "perlinnoise"
cbuffer G : register(b5) { float4 gCol; float4 gPow; float4 gHow; float4 gOver; };      // a surface that shines (WorldPart::glow)
Texture2D glowTex : register(t32);
Texture2D screenTex : register(t48);        // what a screen of bulbs shows ...
Texture2D overTex : register(t49);          // ... and what slides over it
SamplerState smp : register(s0);
// Sun, sky and haze (sky.h). Light is exposed; a room and the model viewer keep a plain studio light.
cbuffer A : register(b4) { float4 aSun; float4 aAmb[4]; float4 aFog; float4 aRay; float4 aFwd; float4 aRight; float4 aUp;
    float4 aSunDir; float4 aMoonDir; float4 aSunDisc; float4 aMoonDisc; float4 aLampGrid; float4 aMore; float4 aCloud; float4 aWet; float4 aRoof; float4 aWet2; row_major float4x4 aPast; };
Texture2D cloudShade : register(t34);           // clouds.cpp
Texture2D skyTex : register(t28);
Texture2D puddleMap : register(t35);             // rain: where puddles form ("puddle_control") ...
Texture2D<float> roofs : register(t36);          // ... the heights the drops land on ...
Texture2DMS<float> pastDepth : register(t37);    // ... and the last picture, which puddles mirror
Texture2D past : register(t38);
Buffer<float4> lampT : register(t29);                // lamps.cpp: 4 texels a lamp, then the planes that stop their light
Buffer<uint> lampAt : register(t30);                 // per cell of the view: first << 8 | how many of ...
Buffer<uint> lampList : register(t31);
static bool room = false;
static float cloudLight = 1;                          // what the clouds let through of the direct light, here
bool Studio() { return aSun.w > 0.5 || (room && aLampGrid.w < 0.5); }      // (a room without its lamps)
float3 SunDir() { return Studio() ? float3(0.45025, 0.30017, 0.84047) : sun.xyz; }
float3 SunL() { return Studio() ? 0.62 : room ? 0 : aSun.rgb * cloudLight; }
void UnderClouds(float3 w) {
    if (aCloud.z <= 0 || Studio()) return;
    float3 l = sun.xyz; l.z = max(l.z, 0.06); float3 c = cloudShade.SampleLevel(smp, (w.xy - l.xy / l.z * w.z) / 32000 + 0.5, 0).rgb;
    cloudLight = lerp(1, w.z >= c.x ? 1 : exp(-min(c.z, c.y * (c.x - w.z) / l.z)), aCloud.z);
}
float Hemi(float3 n) { return lerp(0.22, 0.42, n.z * 0.5 + 0.5); }
// daylight in a room: a stand-in, the same share of the light outside everywhere, from above rather than from below
float3 Amb(float3 n) { return Studio() ? pow(Hemi(n), 2.2) : room ? dot(aAmb[0].rgb + 0.3 * aSun.rgb, float3(0.2125, 0.7154, 0.0721)) * aMore.y * pow(Hemi(n), 2.2) * float3(12.8, 12.5, 12.1) : max(aAmb[0].rgb + aAmb[1].rgb * n.x + aAmb[2].rgb * n.y + aAmb[3].rgb * n.z, 0); }
)" GRADE_HLSL R"(
// The picture is light, exposed, until everything is in it; the gradient and the tone curve come last, once (bloom.cpp), as in the
// game: glass, haze, water and smoke are laid over light. The model viewer's picture is what the screen shows from the start
bool Shown() { return aSun.w > 0.5; }
float3 Paint(float3 c) { return Shown() ? c : UnFinish(saturate(c)); }                        // a colour as the screen shall show it
float3 Bright(float3 x) { x = min(max(x, 0), 60000); return Studio() ? Paint(pow(x, 1 / 2.2)) : x; }
float3 UnTone(float3 y) { return Shown() ? pow(saturate(y), 2.2) : y; }
float3 SkyAt(float3 d) {
    float v = 1 - sqrt(asin(saturate(d.z)) / 1.5707963);
    return skyTex.SampleLevel(smp, float2(atan2(d.y, d.x) / 6.2831853, clamp(v, 0.5 / 108, 1 - 0.5 / 108)), 0).rgb * aMore.x;
}
float Forward(float g, float c) { return (1 - g * g) / pow(max(1 + g * g - 2 * g * c, 1e-4), 1.5) * 0.0795775; }
// ground haze (thins with the height) and the blue of the air between the camera and a point
float HazeSum(float z) { return z < aFog.y ? z - aFog.y : aFog.z * (1 - exp((aFog.y - z) / aFog.z)); }
float3 HazeOver(float3 col, float3 d, float3 ray, float mist) {
    float c = dot(d, sun.xyz); float3 e = ray + mist, E = 3.14159265 * aSun.rgb * aCloud.w;
    float3 s = ray * (E * 0.0596831 * (1 + c * c) + aAmb[0].rgb) + mist * (E * Forward(aFog.w, c) + aAmb[0].rgb);
    return col * exp(-e) + s / max(e, 1e-6) * (1 - exp(-e));
}
float3 Haze(float3 col, float3 w) {
    if (Studio() || room || aRay.w < 0.5) return col;
    float3 d = w - cam.xyz; float l = max(length(d), 1e-3), dz = d.z;
    float mist = abs(dz) > 0.5 ? (HazeSum(w.z) - HazeSum(cam.z)) / dz : cam.z < aFog.y ? 1 : exp((aFog.y - cam.z) / aFog.z);
    return HazeOver(col, d / l, aRay.rgb * l, aFog.x * mist * l);
}
float3 Thinned(float3 a, float3 w) { return max(Haze(a, w) - Haze(0, w), 0); }      // what the haze leaves of it
float3 SkyHazed(float3 d) {
    float3 c = SkyAt(d); if (Studio() || aRay.w < 0.5) return c;
    float up = max(d.z, 0.002);
    return HazeOver(c, d, 0, aFog.x * min((aFog.z - HazeSum(cam.z)) / up, 40000));
}
struct VI { float3 p : POSITION; float3 n : NORMAL; float2 uv : TEXCOORD0; float4 wt : COLOR0; float4 vt : COLOR1; float vx : COLOR2; float2 uv2 : TEXCOORD7; float4 tg : TANGENT; float2 uv1 : TEXCOORD4; float4 r0 : TEXCOORD1; float4 r1 : TEXCOORD2; float4 r2 : TEXCOORD3; float fd : TEXCOORD5; float4 tn : TEXCOORD6;
#if ROOM
    float4 rt : TANGENT1; float4 rc : COLOR3; float2 ru : TEXCOORD9;
#endif
};
struct VO { float4 p : SV_POSITION; float3 n : NORMAL; float2 uv : TEXCOORD0; float3 w : TEXCOORD1; float4 wt : COLOR0; float4 vt : COLOR1; float vx : COLOR2; float2 uv2 : TEXCOORD7; float4 tg : TANGENT; float2 uv1 : TEXCOORD4; float fd : TEXCOORD5; float4 tn : TEXCOORD6; float sc : TEXCOORD8;
#if ROOM
    float4 rt : TANGENT1; nointerpolation float4 rc : COLOR3; nointerpolation float2 ru : TEXCOORD9;
#endif
};
VO vs(VI i) {
    VO o;
    float4 p = float4(i.p, 1);
    float3 w = float3(dot(i.r0, p), dot(i.r1, p), dot(i.r2, p));
    o.w = w;
#if ROOM
    o.rt = float4(dot(i.r0.xyz, i.rt.xyz), dot(i.r1.xyz, i.rt.xyz), dot(i.r2.xyz, i.rt.xyz), i.rt.w); o.rc = i.rc; o.ru = i.ru;
#endif
    o.p = mul(float4(w, 1), viewProj);
    o.n = float3(dot(i.r0.xyz, i.n), dot(i.r1.xyz, i.n), dot(i.r2.xyz, i.n));
    o.uv = i.uv;
    o.wt = i.wt;
    o.vt = i.vt;
    o.vx = i.vx;
    o.uv2 = i.uv2;
    o.uv1 = i.uv1;
    o.fd = i.fd;
    o.sc = length(float3(i.r0.x, i.r1.x, i.r2.x));   // the instance's scale: detail keeps its size on scaled objects
    o.tn = i.tn;
    o.tg = float4(dot(i.r0.xyz, i.tg.xyz), dot(i.r1.xyz, i.tg.xyz), dot(i.r2.xyz, i.tg.xyz), i.tg.w);
    return o;
}
)" R"(
// a, n: the part of the picture that is light from the sky and the ground (not brought into range), and the normal, for ao.cpp
struct PO { float4 c : SV_Target0; float4 d : SV_Target1; float4 a : SV_Target2; float4 n : SV_Target3; };
static bool leaf = false;
// (Target1: direct sunlight, which ray traced shadows remove)
// terrain: a layer's colour d (linear) as the game makes it: painted by the vertex colour v, then by the tint texture t,
// by amounts held by the material map's alpha a; back to the vertex paint by colour0.a (keepV)
float3 LayerPaint(float3 d, float3 v, float3 t, float a, float keepV, float va, float vk, float ta, float tk) {
    const float3 L = float3(0.2125, 0.7154, 0.0721);
    float am = paintByAlpha != 0 ? saturate((ta > 0 && tk == 0 ? 1 - a : a) * va) : va;
    float3 p = lerp(d, vk == 1 ? saturate(v * d) : v * dot(d, L), am);
    float3 b = paintFirst != 0 ? p : d;
    float tm = tintByAlpha != 0 ? saturate(a * ta) : ta;
    return lerp(lerp(b, tk == 1 ? saturate(t * b) : t * dot(b, L), tm), p, keepV);
}
// two-layer materials (the game's standard_2lyr family) lay their constants over the same cbuffer
#define tlSet0 vtAmount.x
// ... and a third and fourth layer (standard_3lyr, _4lyr): UV set, UV set of the mask, scale; channels; invert, softness, palette, colour
#define mlSet2 ttKeep
#define mlChannels2 hOffset
#define mlHow2 hScale
#define mlSet3 nStrength
#define mlChannels3 float4(uv0Offset, uv1Scale)
#define mlHow3 float4(uv1Offset, paintFirst, paintByAlpha)
#define mlFirst float2(tintByAlpha, lookupClamp)
#define mlCount tintInset
#define tlSet1 vtAmount.y
#define tlSetMask vtAmount.z
#define tlHasDirt vtAmount.w
#define tlScale1 vtGain.xy
#define tlDirtScale vtGain.zw
#define tlChannels vtKeep
#define tlInvert uvSet.x
#define tlSoft uvSet.y
#define tlGain uvSet.z
#define tlBias uvSet.w
#define tlPalette ttAmount.xy
#define tlHeld ttAmount.z
#define tlCut ttAmount.w
#define tlDirtOffset ttGain.xy
#define tlDirt ttGain.z
#define tlDirtMix ttGain.w
#define tlDirtMode power.x
#define tlDirtGain power.y
#define tlDirtOverlay power.z
// close-up detail of colour layer l: relief (xy) and brightness around 0 (z), times its mask (m: the material map)
float3 Detail(int l, float2 uv, float4 m, float sc, float2 dx, float2 dy) {
    float4 s = dtShape[l], h = dtHow[l];
    if (s.x == 0 && s.w == 0) return 0;
    float layer = h.y;
    if (layer < 0) {                               // the map's green in 16 steps, through the material's table
        uint q = 2 * ((uint)(m.g * 16) & 15); uint3 b = dtTable[l].xyz >> q & 3;
        layer = b.x | b.y << 2 | b.z << 4;
    }
    if (h.w != 0) {
        float a, c; sincos(h.w, a, c);
        uv = float2(c * uv.x - a * uv.y, a * uv.x + c * uv.y);
        dx = float2(c * dx.x - a * dx.y, a * dx.x + c * dx.y); dy = float2(c * dy.x - a * dy.y, a * dy.x + c * dy.y);
    }
    float2 k = s.yz * sc;
    uv *= k; dx *= k; dy *= k;
    float3 d;
    if (h.z != 0) {                                // two samples, shifted by a step of smooth noise, hide the tiling
        float n = fineNoise.SampleLevel(smp, uv * 0.02, 0).r * 8, f = floor(n);
        float3 a = fine.SampleGrad(smp, float3(uv + sin(3 * f), layer), dx, dy).rgb;
        float3 b = fine.SampleGrad(smp, float3(uv + sin(3 * (f + 1)), layer), dx, dy).rgb;
        d = lerp(a, b, saturate(n - f - 0.1 * dot(a - b, 1)));
    } else d = fine.SampleGrad(smp, float3(uv, layer), dx, dy).rgb;
    return float3((d.xy * 2 - 1) * s.x, d.z - 0.5) * (h.x < 0 ? m.r : h.x);
}
float DetailLight(int l, float3 d) { return max(1 + dtShape[l].w * 2 * clamp(d.z, -0.5, 0.5), 0); }      // colour factor (linear)
// a stored normal t with detail d on it, scaled by the material's strength
float3 Fine(float3 t, float3 d, float s) {
    float2 n = t.xy * 2 - 1;
    n = (n * (1 - dot(n, d.xy) * 0.5) + d.xy) * s;
    return float3(n, sqrt(max(1 - dot(n, n), 1e-4)));
}
float2 ScaledUV(float2 uv, float2 s) { return float2(uv.x * s.x, 1 - s.y * (1 - uv.y)); }
float3 Lin(float3 c) { return pow(max(c, 0), 2.2); }
float2 MapUV(VO i, float set) { return set < 1.5 ? i.uv : set < 2.5 ? i.uv1 : i.uv2; }              // lookup and tint maps
float2 SetUV(VO i, float set) { return set < 1.5 ? i.uv * uv0Scale + uv0Offset : i.uv1 * uv1Scale + uv1Offset; }               // the layers
float3 Bump(float3 t, float s) { float2 m = (t.xy * 2 - 1) * s; return float3(m, sqrt(max(1 - dot(m, m), 1e-4))); }   // z is not stored
)" R"(
)" R"(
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
// what a mirrored ray meets. A stand-in: the game looks into its reflection probes, here there is sky over grey ground
static float3 roomLight = 1;                        // a room's light / that of the studio
float3 Around(float3 r, float rough, float inside) {
    float w = 0.04 + rough;
    if (inside > 0.5) {                             // a room: light ceiling, walls, darker floor
        float3 c = lerp(float3(0.20, 0.195, 0.185), float3(0.52, 0.51, 0.49), smoothstep(0.35 - w, 0.35 + w, r.z));
        return roomLight * lerp(float3(0.09, 0.085, 0.08), c, smoothstep(-0.25 - w, -0.25 + w, r.z));
    }
    if (Studio()) {
        float3 up = lerp(float3(0.27, 0.39, 0.57), float3(0.22, 0.33, 0.50), smoothstep(-0.1, 1, r.z));
        return lerp(float3(0.10, 0.095, 0.085), up, smoothstep(-w, w, r.z));
    }
    float3 up = lerp(SkyAt(normalize(float3(r.xy, max(r.z, 0.02)))), Amb(float3(0, 0, 1)), saturate(rough * rough * 1.5));
    return lerp(max(aAmb[0].rgb - aAmb[3].rgb, 0), up, smoothstep(-w, w, r.z));
}
float3 Fresnel(float3 f0, float rough, float nv) {              // the light a surface sends on in all (Karis' fit)
    float4 r = rough * float4(-1, -0.0275, -0.572, 0.022) + float4(1, 0.0425, 1.04, -0.04);
    float a = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    return f0 * (-1.04 * a + r.z) + 1.04 * a + r.w;
}
float Glint(float rough, float nh, float nl, float nv, float vh) {      // GGX lobe x visibility, times pi
    float a = max(rough * rough, 0.006), a2 = a * a, d = nh * nh * (a2 - 1) + 1;
    float g = nl * sqrt(nv * nv * (1 - a2) + a2) + nv * sqrt(nl * nl * (1 - a2) + a2);
    return a2 / (d * d) * 0.5 / max(g, 1e-4);
}
// how far a layer has taken over from the one below: x by the vertices, m by the mask (y: softness squared)
float LayerWeight(float x, float4 mask, float4 channels, float invert, float soft, float a) {
    float m = dot(mask, channels);
    x = saturate(x * (1 + (invert != 0 ? 1 - m : m)));
    x = saturate(x / max(0.01, 1 / soft + (1 - 1 / soft) * x));
    return a == 0 ? 0 : tlCut != 0 ? x * a : x;
}
)" R"(
// The lamps that reach a point, after the game's lighting of local lights (CS_lightAtlas_Sprite): inverse square, eased to
// nothing at the falloff, a spot's edge by its own curve, a tube as the nearest point of its line. Lamps of a building light
// only what is inside it, and planes keep their light in their room. bounce: a stand-in for the light off a room's walls, which
// the game has from its probes
struct Lit { float3 diffuse, mirror, bounce; };
Lit LampLight(float3 w, float2 px, float3 n, float3 v, float3 f0, float rough, float shiny) {
    Lit o; o.diffuse = o.mirror = o.bounce = 0;
    if (aLampGrid.w < 0.5) return o;
    uint3 c = uint3(px * aLampGrid.xy, min(log2(max(dot(w - cam.xyz, aFwd.xyz), 1)) * aLampGrid.z, 23));
    uint h = lampAt[(c.z * 18 + c.y) * 32 + c.x], first = h >> 8, many = h & 255;
    [loop] for (uint k = 0; k < many; k++) {
        uint at = lampList[first + k] * 4;
        float4 a = lampT[at], d = lampT[at + 1], e = lampT[at + 2], f = lampT[at + 3];
        if ((f.y > 0.5) != room) continue;
        float3 q = w - a.xyz, l = d.xyz * clamp(dot(q, d.xyz), -f.x, f.x) - q;
        float d2 = dot(l, l), x = d2 * a.w; x = saturate(1 - x * x);
        if (x <= 0) continue;
        float3 light = e.rgb * (x * x);
        uint cut = (uint)f.z, cuts = cut & 15; cut >>= 4;
        for (uint j = 0; j < cuts; j++) { float4 p = lampT[cut + j]; light *= saturate(dot(p.xyz, q) + p.w); }
        o.bounce += light * (f.w / (d2 + 1));
        l *= rsqrt(max(d2, 1e-6));
        float t = saturate(dot(d.xyz, -l) * d.w + e.w), t2 = t * t;
        light *= t * (t - t2 + t2 * t2 * (3 - 2 * t2)) / max(d2, 0.01);
        float nl = dot(n, l);
        o.diffuse += light * (leaf ? saturate(nl * 0.6 + 0.4) : saturate(nl));
        if (shiny > 0 && nl > 0) {
            float3 hv = normalize(v + l); float vh = saturate(dot(v, hv));
            o.mirror += light * nl * (f0 + (1 - f0) * pow(1 - vh, 5)) * Glint(rough, saturate(dot(n, hv)), nl, max(dot(n, v), 1e-3), vh);
        }
    }
    if (room) o.bounce *= 0.6; else o.bounce = 0;
    return o;
}
)" R"(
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
)" R"(
#if ROOM
// A room behind the glass (standard_.._interior): a box as deep, wide and high as the vertices say, whose walls are two cubes, one of
// colours and one of light, with a sheet of furniture some way in. It shines through the glass by the lights of the window's group
cbuffer R : register(b10) { float4 rCell; float4 rMore; float4 rGlass; float4 rThick; float4 rHow; float4 rLast; };      // ROOM_CONSTANTS
TextureCube roomColour : register(t45);
TextureCube roomGlow : register(t46);
Texture2D roomThings : register(t47);
struct Win { float3 pos; uint e0, e1, e2, group, flags; };
struct WinG { float3 mid; uint seed; float reach[6]; int type; float pad; };
struct WinS { float now, before; int from; uint spread, rgb, rgbBefore; };
StructuredBuffer<Win> wins : register(t40);
StructuredBuffer<WinG> winGroups : register(t41);
StructuredBuffer<WinS> winStates : register(t42);
StructuredBuffer<uint> winHeads : register(t43);           // the windows by where they are: cells of 4 m
StructuredBuffer<uint> winItems : register(t44);
cbuffer QW : register(b9) { float4 wK; float4 wFade; uint4 wPalette[16]; };
float3 WindowLight(float3 p) {
    int3 c = (int3)floor(p / 4); uint h = (uint)(c.x * 73856093 ^ c.y * 19349663 ^ c.z * 83492791) & 0xfffff, a = winHeads[h], z = min(winHeads[h + 1], a + 96); float best = 1; int at = -1;
    [loop] for (uint j = a; j < z; j++) {
        Win w = wins[winItems[j]]; float3 x = float3(f16tof32(w.e0), f16tof32(w.e0 >> 16), f16tof32(w.e1)), y = float3(f16tof32(w.e1 >> 16), f16tof32(w.e2), f16tof32(w.e2 >> 16)), r = w.pos - p;
        float2 o = abs(float2(dot(r, x) / max(dot(x, x), 1e-6), dot(r, y) / max(dot(y, y), 1e-6)) - 0.5) - 0.5; float d = abs(dot(r, normalize(cross(x, y)))) + 4 * max(max(o.x, o.y), 0);
        if (d < best) { best = d; at = (int)winItems[j]; }
    }
    if (at < 0) return wFade.z;
    Win w = wins[at]; WinG g = winGroups[w.group]; WinS s = winStates[g.type];
    uint rnd = (w.flags >> 6 & 63) + g.seed; rnd ^= rnd >> 16; rnd *= 0x85ebca6bu; rnd ^= rnd >> 13; rnd *= 0xc2b2ae35u; rnd ^= rnd >> 16;
    bool now = (int)wK.x >= s.from + (int)(s.spread ? rnd % s.spread : 0); float light = w.flags & 0x20000000 ? 1 : now ? s.now : s.before; uint rgb = now ? s.rgb : s.rgbBefore;
    if (!(rgb & 0xffffff)) { if (w.flags & 0x10000000) return 0; uint q = w.flags & 63; rgb = w.flags >> 31 && s.rgb & 0xffffff ? s.rgb : wPalette[q >> 2][q & 3]; }
    return float3(rgb & 255, rgb >> 8 & 255, rgb >> 16 & 255) / 255 * light;
}
float RoomWrap(float x, float n) { return frac(x * n + (fmod(n, 2) < 0.5 ? 0 : 0.5)) * 2 - 1; }      // n rooms side by side
float3 RoomBehind(VO i, float a, inout float3 wall) {
    float3 N = normalize(i.n), T = normalize(i.rt.xyz - N * dot(i.rt.xyz, N)), U = cross(N, T) * (i.rt.w < 0 ? -1 : 1), D = i.w - cam.xyz; float dist = length(D); D /= max(dist, 1e-4);
    const uint4 c = (uint4)round(i.rc * 255); const bool own = round(rHow.x) == 1;
    const float w = max(own ? 1 - i.ru.y : rCell.w, 0.05), h = max(w * (own ? i.ru.x : rMore.x), 0.05), W = max(own ? 5 * i.rc.y : rCell.z, 0.01), nx = max(round(20 * i.rc.w), 1), ny = max(round(rCell.y), 1), cur = round(rCell.x);
    const float nz = own ? (c.x >> 2) + 1 : 1 + round(31.875 * i.rc.x), turn = own ? c.x & 3 : round(3 * i.rc.y), nc = cur < 1 ? max(1, nx + cur - 1) : nx * cur;
    float3 l = float3(dot(D, T) / (w * nx), dot(D, U) / (ny * h), min(dot(D, N), -1e-4) / (w * W * nz)), p = float3(i.uv2.x - 0.5, w * (0.5 - i.uv2.y) / (ny * h), 0.5);
    l = abs(l) < 1e-6 ? 1e-6 : l; const float3 hit = ((l > 0 ? 0.5 : -0.5) - p) / l; const float t = max(min(hit.x, min(hit.y, hit.z)), 0); const float3 q = p + l * t;
    float3 r = float3(RoomWrap(q.x, nc), RoomWrap(q.y, ny), RoomWrap(q.z, nz));
    if (hit.z <= hit.x && hit.z <= hit.y) r.z = -1; else if (hit.x <= hit.y) r.x = l.x > 0 ? 1 : -1; else r.y = l.y > 0 ? 1 : -1;
    float sn, cs; sincos(turn * 1.5707963, sn, cs); const float3 d = float3(cs * r.z - sn * r.x, cs * r.x + sn * r.z, r.y);
    uint side, high; roomColour.GetDimensions(side, high); const float pix = wK.z * 512 / w, far_ = log2(max((dist + t) * pix * side / 512, 1));
    float3 col = roomColour.SampleLevel(smp, d, far_).rgb, lit = roomGlow.SampleLevel(smp, d, far_).rgb;
    float4 th = 0; const float tf = rMore.y * w * W / max(-dot(D, N), 1e-4); const float2 f = p.xy + l.xy * tf;      // furniture: four pictures and their mirrors
    if (c.z != 255 && all(abs(f) < 0.5)) {
        float2 g = float2(frac(nc * (f.x + 0.5)), frac(ny * (0.5 - f.y))); const uint row = c.z < 151 ? c.z / 15 : 9, k = row >> 1; if (row & 1) g.x = 1 - g.x;
        roomThings.GetDimensions(side, high); g = clamp(g, 0.004, 0.996) * 0.5 + float2(k == 1 || k > 2 ? 0.5 : 0, k > 1 ? 0.5 : 0); th = roomThings.SampleLevel(smp, g, clamp(log2((dist + tf) * pix * side / 1024), 0, 6)); th.rgb = Lin(th.rgb);
    }
    float much = saturate(th.a / max(rMore.z, 1e-3)); const float shine = th.a > rMore.z ? exp2(22.9598 * th.a) * 1.15622e-5 + 0.966161 : 1;
    if (a > 0 && rHow.w == 1) { const float2 e = saturate(10 * (0.5 - abs(f))); much *= e.x * e.y; }
    const float2 day = 0.025 + (wFade.w - 0.025) * pow(saturate(1 - float2(rMore.y * w, t) / max(rMore.w, 0.01)), 2);       // daylight, the deeper the less
    const float3 seen = much * th.rgb * day.x + (1 - much) * col * day.y, there = (1 - much) * col + much * th.rgb; lit = (1 - much) * lit + rHow.z * much * shine;
    const float nv = max(abs(dot(D, N)), 1e-4), glass = 1 - a >= 0.02 ? 1 - a : 0; const float thick = max(lerp(rThick.x, min(rThick.y, rThick.x * (rThick.z > 0 ? 1 / nv : nv)), abs(rThick.z)), 0);
    const float3 through = exp(-rGlass.rgb * (1 - rGlass.w * wall) * thick);
    const float frost = rHow.w == 1 && a > 0.05 ? rLast.x * (a < 0.156863 ? 1 - 0.9 * saturate(6.375 * a) : 0.1 - 0.1 * saturate(1.18605 * (a - 0.156863))) : 1, own_ = saturate((a - 0.19607) * 1.24389) + (a > 0.0980392 && a < 0.176471 ? 0.4 : 0);
    const float3 light = rHow.y * through * pow(nv, rThick.w) * lit * lerp(there, wall, own_) * glass * frost;
    wall = lerp(wall, through * through * lerp(wall, seen, glass), glass);
    return dot(light, 1) > 0 && !Studio() ? light * WindowLight(i.w) * aMore.z : 0;
}
#endif
)" R"(
PO ps(VO i) {
    GradeAt(i.p.y * grEye.w);
    PO o; o.a = o.n = 0; o.d = 0; UnderClouds(i.w);
    if (!SOLID && i.fd != 0) {          // LOD cross-fade: a 4x4 ordered dither; the incoming and outgoing models use
        uint2 q = uint2(i.p.xy) & 3;                              // complementary pixels, so nothing shows through
        const float bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
        float d = (bayer[q.y * 4 + q.x] + 0.5) / 16;
        clip(i.fd > 0 ? (1 - i.fd) - d : d + i.fd);
    }
    if (params.z > 0.5) { o.c = float4(Paint(float3(0.9, 0.75, 0.3)), 1); return o; }
    if (params.w > 0.5) {                          // sea: flat colour, brighter towards the horizon
        float3 v = normalize(cam.xyz - i.w);
        float fr = pow(1 - saturate(v.z), 4);
        float3 c = lerp(float3(0.10, 0.30, 0.36), float3(0.42, 0.56, 0.64), fr);
        o.c = float4(Bright(Haze(Lin(c) * Amb(float3(0, 0, 1)) * 2, i.w)), 1); return o;
    }
    float3 base = float3(0.62, 0.63, 0.62);
    float alpha = 1;
    const bool vehicle = params.x > 0.5 && params.y < -1.5;
    Shine shine = (Shine)0;
    const float op = params.w < -0.5 ? 1 : opacity;       // params.w: -1 only what a decal's relief does to the light below it (-2: it has no colour map)
    float4 tw = 0;                                // terrain: weights of the four layers
    float4 ma = 1;                                // ... and the alpha of their material maps
    int tf = 0;                                   // sky.w: 1 + 1/16 with material maps, + 1/8 tint, + 1/4 lookup texture
    if (TERRAIN) {
        tf = (int)(frac(sky.w) * 16 + 0.5);
        tw = float4(i.wt.rgb, saturate(1 - i.wt.r - i.wt.g - i.wt.b));
        if (tf & 4) {
            float2 lu = MapUV(i, lookupSet);
            float3 l = bnoise.Sample(smp, lookupClamp == 1 ? saturate(lu) : lu).rgb;
            tw = saturate(lerp(float4(l, saturate(1 - l.r - l.g - l.b)), tw, i.vt.a));
        }
        float4 h = 1;
        if (tf & 1) {
            float2 a = mat0.Sample(smp, SetUV(i, uvSet.x)).ba, b = mat1.Sample(smp, SetUV(i, uvSet.y)).ba;
            float2 c = mat2.Sample(smp, SetUV(i, uvSet.z)).ba, e = mat3.Sample(smp, SetUV(i, uvSet.w)).ba;
            h = float4(a.x, b.x, c.x, e.x); ma = float4(a.y, b.y, c.y, e.y);
        }
        tw = saturate(max((h - hOffset) * hScale, 0.01) * tw);     // the higher layer wins
        tw = pow(tw / max(max(max(tw.x, tw.y), max(tw.z, tw.w)), 1e-5), power) - 0.001;
        tw = saturate(tw / dot(tw, 1));
    }
    float3 d0 = 0, d1 = 0, d2 = 0, d3 = 0;         // close-up detail of each colour layer
    float tdn = saturate(1 - 0.2 * (length(i.w - cam.xyz) - 10));     // terrain: only near the camera
    float2 tl2 = i.uv, tl3 = i.uv; bool more = false;    // ... of a third and fourth layer
    float dirty = 0;
    float2 tl0 = i.uv, tl1 = i.uv; float tlw = -1;      // two-layer material: UVs of its layers, weight of layer 1
    if (TWOLAYER) {  // sky.w: 2 + 1/16, + 1/8 and + 1/4 with a material map of layer 1 / 0
        int f16 = (int)(frac(sky.w) * 16 + 0.5);
        tl0 = tlSet0 < 1.5 ? i.uv : i.uv1;
        tl1 = ScaledUV(tlSet1 < 1.5 ? i.uv : i.uv1, tlScale1);
        float4 p0 = tex.Sample(smp, tl0), p1 = tex1.Sample(smp, tl1);
        float m = dot(tex2.Sample(smp, tlSetMask < 1.5 ? i.uv : i.uv1), tlChannels);
        if (tlInvert != 0) m = 1 - m;
        float x = saturate(i.wt.r * (1 + m));
        tlw = saturate(saturate(x / max(0.01, 1 / tlSoft + (1 - 1 / tlSoft) * x)) * tlGain + tlBias);
        if (tlCut != 0) tlw *= p1.a;
        if (p1.a == 0) tlw = 0;                    // layer 1 is only there where its texture is
        more = mlCount > 2.5;
        float4 p2 = 0, p3 = 0;
        if (more) {                                // colour1.r runs through the layers; tlw: 1.4 = 40 % of layer 2 over layer 1
            float4 k2 = tex2.Sample(smp, tlSetMask < 1.5 ? i.uv : i.uv1), k3 = mat1.Sample(smp, mlSet2.y < 1.5 ? i.uv : i.uv1);
            tl2 = ScaledUV(mlSet2.x < 1.5 ? i.uv : i.uv1, mlSet2.zw);
            p2 = mat0.Sample(smp, tl2);
            if (mlCount < 3.5) {
                if (i.wt.r < 0.5) tlw = LayerWeight(saturate(i.wt.r * 2), k2, tlChannels, tlInvert, tlSoft, p1.a);
                else tlw = 1 + LayerWeight(saturate((i.wt.r - 0.51) * 2.0408), k3, mlChannels2, mlHow2.x, mlHow2.y, p2.a);
            } else {
                float4 k4 = mat3.Sample(smp, mlSet3.y < 1.5 ? i.uv : i.uv1);
                tl3 = ScaledUV(mlSet3.x < 1.5 ? i.uv : i.uv1, mlSet3.zw);
                p3 = mat2.Sample(smp, tl3);
                float z = i.wt.r * 3;
                if (z < 1) tlw = LayerWeight(saturate(z), k2, tlChannels, tlInvert, tlSoft, p1.a);
                else if (z < 2) tlw = 1 + LayerWeight(saturate((i.wt.r - 0.34) * 3), k3, mlChannels2, mlHow2.x, mlHow2.y, p2.a);
                else tlw = 2 + LayerWeight(saturate((i.wt.r - 0.67333) * 3.0612), k4, mlChannels3, mlHow3.x, mlHow3.y, p3.a);
            }
        }
        if (mat.z > 0) {
            d0 = Detail(0, tl0, (f16 & 4) ? bnoise.Sample(smp, tl0) : 0, i.sc, ddx(tl0), ddy(tl0));
            d1 = Detail(1, tl1, (f16 & 2) ? ttex.Sample(smp, tl1) : 0, i.sc, ddx(tl1), ddy(tl1));
            if (more) {
                d2 = Detail(2, tl2, matmap2.Sample(smp, tl2), i.sc, ddx(tl2), ddy(tl2));
                if (mlCount > 3.5) d3 = Detail(3, tl3, matmap3.Sample(smp, tl3), i.sc, ddx(tl3), ddy(tl3));
            }
        }
        float h0 = (f16 & 4) ? 1 - tlHeld * (1 - bnoise.Sample(smp, tl0).a) : 1;     // the palette, held back by the
        float h1 = (f16 & 2) ? 1 - tlHeld * (1 - ttex.Sample(smp, tl1).a) : 1;       // material maps' alpha
        float3 t0 = Lin(i.wt.gba), t1 = Lin(i.vt.rgb);
        float3 c0 = Lin(p0.rgb) * max(1 + tlPalette.x * h0 * ((more && mlFirst.x == 0 ? t1 : t0) - 1), 0);
        float3 c1 = Lin(p1.rgb) * max(1 + tlPalette.y * h1 * ((more && mlFirst.y != 0 ? t0 : t1) - 1), 0);
        if (mat.z > 0) { c0 *= DetailLight(0, d0); c1 *= DetailLight(1, d1); }
        float3 c = lerp(c0, c1, saturate(tlw));
        if (more) {
            float h2 = 1 - tlHeld * (1 - matmap2.Sample(smp, tl2).a);
            float3 c2 = Lin(p2.rgb) * max(1 + mlHow2.z * h2 * ((mlHow2.w != 0 ? t0 : t1) - 1), 0);
            if (mat.z > 0) c2 *= DetailLight(2, d2);
            c = lerp(c, c2, saturate(tlw - 1));
            if (mlCount > 3.5) {
                float h3 = 1 - tlHeld * (1 - matmap3.Sample(smp, tl3).a);
                float3 c3 = Lin(p3.rgb) * max(1 + mlHow3.z * h3 * ((mlHow3.w != 0 ? t0 : t1) - 1), 0);
                if (mat.z > 0) c3 *= DetailLight(3, d3);
                c = lerp(c, c3, saturate(tlw - 2));
            }
        }
        if (tlHasDirt > 0.5) {
            float4 g = tex3.Sample(smp, ScaledUV(i.uv1, tlDirtScale) + tlDirtOffset);
            float a = g.a * i.vt.a;
            a = tlDirtMode != 0 ? saturate((a - 1 + tlDirt) * tlDirtGain) : a * tlDirt;
            float k = tlDirtMix * a; dirty = saturate(k);
            float3 d = Lin(g.rgb);
            if (tlDirtOverlay != 0) {              // "overlay" blend over the base, desaturated by the weight
                float3 s = lerp(c, dot(c, float3(0.2125, 0.7154, 0.0721)), k);
                d = d < 0.5 ? 2 * d * s : 1 - 2 * (1 - d) * (1 - s);
            }
            c = lerp(c, d, k);
        }
        base = pow(max(c, 0), 1 / 2.2);
        if (params.y > 3.5) { alpha = lerp(p0.a, p1.a, tlw) * op; clip(alpha - 0.01); }        // layered decal
        else if (params.y > 2.5) { alpha = i.vt.a * op; clip(alpha - 0.01); }                  // transition strip
)" R"(
    } else if (PAINT) {   // paint: clean -> weathered by the weathering mask
        float m = tex2.Sample(smp, i.uv1).r;                       // (uv1: the part's tiling layout, texcoord1
        float4 p0 = tex.Sample(smp, i.uv1), p1 = tex1.Sample(smp, i.uv1);                   //  or texcoord0)
        base = lerp(p0.rgb, p1.rgb, saturate(m));
        if (params.y > 3.5) { alpha = lerp(p0.a, p1.a, saturate(m)); clip(alpha - 0.01); }  // layered decal
        base *= i.wt.gba;                  // paint colour: the drawable's palette entry
        if (params.y > 3.5) { }                                      // layered decal: alpha from its layers
        else if (params.y > 2.5) { alpha = i.wt.r; clip(alpha - 0.01); }  // transition strip: r = its opacity
        else {                                                       // grime / base material, by colour1.r and
            float4 g = tex3.Sample(smp, i.uv1);                      // its alpha (the "no grime" stand-in is
            base = lerp(base, g.rgb, i.wt.r * g.a);                  // white with alpha 0)
        }
    } else if (params.x > 0.5 && TERRAIN) {   // terrain blend: layer 0, then layers 1..3 by weight
        float2 tu = MapUV(i, tintSet);
        if (tintInset > 0) tu = saturate(tintInset > 1 ? tu * 0.992188 + 0.00390625 : tu);
        float3 tt = (tf & 2) ? Lin(ttex.Sample(smp, tu).rgb) : 0, vc = Lin(i.vt.rgb);
        float4 ta = (tf & 2) ? ttAmount : 0;
        float3 l0 = tex.Sample(smp, SetUV(i, uvSet.x)).rgb, l1 = tex1.Sample(smp, SetUV(i, uvSet.y)).rgb;
        float3 l2 = tex2.Sample(smp, SetUV(i, uvSet.z)).rgb, l3 = tex3.Sample(smp, SetUV(i, uvSet.w)).rgb;
        l0 = LayerPaint(Lin(l0), vc * vtGain.x, tt * ttGain.x, ma.x, i.vx, vtAmount.x, vtKeep.x, ta.x, ttKeep.x);
        l1 = LayerPaint(Lin(l1), vc * vtGain.y, tt * ttGain.y, ma.y, i.vx, vtAmount.y, vtKeep.y, ta.y, ttKeep.y);
        l2 = LayerPaint(Lin(l2), vc * vtGain.z, tt * ttGain.z, ma.z, i.vx, vtAmount.z, vtKeep.z, ta.z, ttKeep.z);
        l3 = LayerPaint(Lin(l3), vc * vtGain.w, tt * ttGain.w, ma.w, i.vx, vtAmount.w, vtKeep.w, ta.w, ttKeep.w);
        if (mat.z > 0) {
            float2 u0 = SetUV(i, uvSet.x), u1 = SetUV(i, uvSet.y), u2 = SetUV(i, uvSet.z), u3 = SetUV(i, uvSet.w);
            float4 gx01 = float4(ddx(u0), ddx(u1)), gy01 = float4(ddy(u0), ddy(u1)), gx23 = float4(ddx(u2), ddx(u3)), gy23 = float4(ddy(u2), ddy(u3));
            [branch] if (tdn > 0) {
                float e = saturate(tdn * 5);       // its brightness goes over the last metre instead of at once
                d0 = Detail(0, u0, 1, i.sc, gx01.xy, gy01.xy) * tw.x; d1 = Detail(1, u1, 1, i.sc, gx01.zw, gy01.zw) * tw.y;
                d2 = Detail(2, u2, 1, i.sc, gx23.xy, gy23.xy) * tw.z; d3 = Detail(3, u3, 1, i.sc, gx23.zw, gy23.zw) * tw.w;
                l0 *= lerp(1, DetailLight(0, d0), e); l1 *= lerp(1, DetailLight(1, d1), e);
                l2 *= lerp(1, DetailLight(2, d2), e); l3 *= lerp(1, DetailLight(3, d3), e);
                // the relief's strength is capped at 1 after the distance fade
                float4 q = float4(dtShape[0].x, dtShape[1].x, dtShape[2].x, dtShape[3].x), r = saturate(q * tdn) / max(q, 1e-4);
                d0.xy *= r.x; d1.xy *= r.y; d2.xy *= r.z; d3.xy *= r.w;
            }
        }
        base = pow(max(l0 * tw.x + l1 * tw.y + l2 * tw.z + l3 * tw.w, 0), 1 / 2.2);
        if (params.y > 2.5) { alpha = i.wt.a; clip(alpha - 0.01); }  // patch over the ground: a = its opacity
    } else if (vehicle) {
        shine = Vehicle(i);
        base = pow(max(shine.colour * (1 - shine.metal), 0), 1 / 2.2);
    } else if (params.x > 0.5) {
        float4 t = tex.Sample(smp, i.uv), m1 = 0;
        if (params.y > 5.5 || params.y < -0.5 || params.w < -1.5) t = 1;   // a text placed by the map, a vehicle prop: plain colour
        if (params.y > 4.5) {                      // sign lettering: the glyph's distance field cuts it out
            float g = bnoise.Sample(smp, i.uv).r, w = max(fwidth(g), 1e-3);
            clip(dot(i.n, cam.xyz - i.w));         // seen from behind it would show through the thin sheet
            float cut = 0.5;
            if (params.y > 5.5) {                  // the game's "signs" shader: the cut-out threshold falls with the
                float far = length(i.w - cam.xyz), k = smoothstep(1, 15, far);      // distance, so far text gets fatter
                cut = max(0.02, 0.5 - min(0.95, far * k / 100));
            }
            alpha = saturate((g - cut) / w + 0.5);
            clip(alpha - 0.05);
        } else {
            if (tdOn > 0) {                        // terrain decal: vertex alpha against the material map's height
                m1 = mat.x > 0 ? tex1.Sample(smp, i.uv) : float4(0.5, 0.5, 0.5, 1);
                float h = clamp((m1.b - tdLow) / (abs(tdHigh - tdLow) < 1e-4 ? 1e-4 : tdHigh - tdLow), 1e-4, 0.9999);
                float2 ab = float2(i.wt.r * h, (1 - i.wt.r) * (1 - h));
                ab = pow(ab / max(max(ab.x, ab.y), 1e-6), tdPower);
                alpha = saturate(ab.x / (ab.x + ab.y)) * (tdOn > 1.5 ? t.a : 1) * op;
                clip(alpha - 0.01);
            } else if (params.y > 1.5) { clip(t.a - 0.02); alpha = t.a * op; }
            else if (cutout > 1.5 && params.y > 0.5) { // trees, grass: the alpha is the coverage (the game dithers by it); cards
                alpha = t.a;                           // seen edge on go. (tdLow, tdHigh, tdPower: see FOLIAGE_EDGE)
                if (tdLow != 0 || tdHigh != 0) {
                    float c = abs(dot(normalize(cross(ddx(i.w), ddy(i.w)) + 1e-12), normalize(cam.xyz - i.w)));
                    clip(alpha - min(tdLow + 1 - pow(max(c, 1e-4), tdHigh), tdPower));
                }
                alpha = saturate(alpha * tdGain);      // FOLIAGE_GAIN: the coarse models of a tree have fewer, fuller leaves
                clip(alpha - 0.05);
            } else if (cutout > 0 && params.y > 0.5) {   // the game dithers by the alpha, sharper up close: the same
                float up = saturate(1 - tex.CalculateLevelOfDetail(smp, i.uv)), w = max(1 - up, 1e-4);   // coverage
                float lo = saturate(0.5 - w), hi = saturate(0.5 + w);
                alpha = lerp(t.a, saturate((t.a - lo) / (hi - lo)), up);
                clip(alpha - 0.05);
            } else if (!SOLID && !ROOM && params.y > 0.5) clip(t.a - 0.3);
        }
        if (params.y > 2.5 && params.y < 3.5 && tdOn == 0) { alpha *= i.wt.r; clip(alpha - 0.01); }   // overlay faded by vertex alpha
        if (mat.z > 0) {
            d0 = Detail(0, i.uv, mat.z > 1.5 ? tex1.Sample(smp, i.uv) : 0, i.sc, ddx(i.uv), ddy(i.uv));
            t.rgb *= pow(DetailLight(0, d0), 1 / 2.2);
        }
        float3 pal = Lin(i.wt.gba);                // the drawable's palette colour (white if none), in linear colour
        if (tdOn > 0) {
            float3 c = Lin(t.rgb), v = pal * tdGain;
            v = tdKeep == 1 ? saturate(c * v) : v * dot(c, float3(0.2125, 0.7154, 0.0721));
            base = pow(max(lerp(c, v, tdAmount * (tdByAlpha != 0 ? m1.a : 1)), 0), 1 / 2.2);
        } else {                                   // held back by the mask; sharpened: white - palette - second colour
            float q = 1;
            if (mat.x > 0) q = 1 - (1 - tex1.Sample(smp, i.uv).a) * mat.x;
            float3 c = lerp(1, pal, q + mat.y * (smoothstep(0, 1, 2 * q) - q));
            c = lerp(c, colour2, mat.y * smoothstep(0, 1, 2 * q - 1));
            base = t.rgb * pow(max(c, 0), 1 / 2.2);
        }
        if (LAYW > 2.5) {                         // overlay layer on uv1 (grime, adverts): its alpha x colour0.a
            float4 g = tex3.Sample(smp, i.uv1);
            float a = saturate(i.wt.r * g.a);      // blended in linear colour, as the game does
            float3 b = pow(max(base, 0), 2.2), o1 = pow(max(g.rgb, 0), 2.2);
            if (LAYW > 3.5) {                     // "overlay" blend over the base, desaturated by the weight
                float3 s = lerp(b, dot(b, float3(0.2125, 0.7154, 0.0721)), a);
                o1 = o1 < 0.5 ? 2 * o1 * s : 1 - 2 * (1 - o1) * (1 - s);
            }
            base = pow(max(lerp(b, o1, a), 0), 1 / 2.2);
        }
    }
    const bool bulb = gCol.w > 0 && i.tn.a > 0 && i.tn.a < 0.012;
    if (i.tn.a > 0) base *= lerp(1, saturate(i.tn.rgb * 2), i.tn.a);   // grass: the batch record's colour
    float mirrors = vehicle ? 1 : 0;
    const float inside = (i.tn.a == 0 && i.tn.r > 0) || (bulb && i.tn.a > 0.006) ? 1 : 0;       // in a building's interior
#if ROOM
    float3 behind = Lin(base), roomShine = RoomBehind(i, saturate(tex.Sample(smp, tl0).a), behind); base = pow(max(behind, 0), 1 / 2.2);
#endif
    if (onePad > 0.5 && params.x > 0.5) {          // metal has no colour of its own, it tints what it mirrors; the rest mirrors 4 %
        float3 g = gloss.Sample(smp, tlw >= 0 ? tl0 : i.uv).rgb;
        if (tlw >= 0) {
            g = lerp(g, gloss1.Sample(smp, tl1).rgb, saturate(tlw));
            if (more) g = lerp(g, matmap2.Sample(smp, tl2).rgb, saturate(tlw - 1));
            if (more && mlCount > 3.5) g = lerp(g, matmap3.Sample(smp, tl3).rgb, saturate(tlw - 2));
            g.r *= 1 - dirty;
        }
        shine.colour = Lin(base); shine.metal = g.r; shine.rough = g.g; shine.shade = 1; shine.coatRough = 0.5;
        base = pow(max(shine.colour * (1 - g.r), 0), 1 / 2.2);
        mirrors = 1;
    }
)" R"(
    room = inside > 0.5;
    float3 n = normalize(i.n);
    if (params.x > 0.5 && sun.w > 0.5 && dot(i.tg.xyz, i.tg.xyz) > 1e-4) {   // normal map (tangent space)
        float3 m;
        if (tlw >= 0) {                            // two-layer material: blended like its colours, less colour1.g
            float k = max(0, tlw - i.vx);
            m = nrm0.Sample(smp, tl0).rgb;
            float3 dk = lerp(d0, d1, saturate(k));
            if (sun.w > 1.5) m = lerp(m, nrm1.Sample(smp, tl1).rgb, saturate(k));
            if (more && sun.w > 1.5) {
                m = lerp(m, nrm2.Sample(smp, tl2).rgb, saturate(k - 1)); dk = lerp(dk, d2, saturate(k - 1));
                if (mlCount > 3.5) { m = lerp(m, nrm3.Sample(smp, tl3).rgb, saturate(k - 2)); dk = lerp(dk, d3, saturate(k - 2)); }
            }
            m = Fine(m, dk, 1);
        } else if (sun.w > 1.5) {                  // terrain: one normal map per layer, same weights as the colours
            m = Bump(nrm0.Sample(smp, SetUV(i, uvSet.x)).rgb, nStrength.x) * tw.x + Bump(nrm1.Sample(smp, SetUV(i, uvSet.y)).rgb, nStrength.y) * tw.y +
                Bump(nrm2.Sample(smp, SetUV(i, uvSet.z)).rgb, nStrength.z) * tw.z + Bump(nrm3.Sample(smp, SetUV(i, uvSet.w)).rgb, nStrength.w) * tw.w;
            m.xy += d0.xy * tw.x + d1.xy * tw.y + d2.xy * tw.z + d3.xy * tw.w;
        } else m = Fine(nrm0.Sample(smp, LAYW > 1.5 && LAYW < 2.5 ? i.uv1 : i.uv).rgb, d0, nrmScale);   // paint: same layout as its colours
        float3 t = normalize(i.tg.xyz - n * dot(i.tg.xyz, n));
        float3 b = cross(n, t) * (i.tg.w < 0 ? -1 : 1);
        if (params.y > 1.5 && params.y < 4.5) {    // decal: laid over the ground's normal (taken as its own surface's)
            float k = saturate(alpha / max(op, 1e-3)) * relief;
            m = lerp(float3(0, 0, 1), m, k);
        }
        float3 n0 = n;
        n = normalize(t * m.x + b * m.y + n * m.z);
        if (params.w < -0.5) {                     // the light with and without it, halved: multiplied in as 2 x source x picture
            float3 S = SunDir(); if (!Studio() && dot(n0, cam.xyz - i.w) < 0) { n = -n; n0 = -n0; }
            float a = Studio() ? abs(dot(n, S)) : saturate(dot(n, S)), b0 = Studio() ? abs(dot(n0, S)) : saturate(dot(n0, S)), h = Hemi(n), h0 = Hemi(n0);
            float q = (h + 0.8 * a) / (h0 + 0.8 * b0);
            if (!Studio()) {
                const float3 lw = float3(0.2125, 0.7154, 0.0721);
                q = pow(dot(Amb(n) + SunL() * a, lw) / max(dot(Amb(n0) + SunL() * b0, lw), 1e-6), Shown() ? 1 / 2.2 : 1);
                if (room) q = 1;
            }
            float fg = Studio() ? 1 : exp(-length(i.w - cam.xyz) * aFog.x);
            o.c = float4(clamp(lerp(1, q, fg) * 0.5, 0, 2).xxx, 1);
            o.d = float4(saturate(a / max(b0, 0.05) * 0.5).xxx, 1); o.a = o.n = float4(0.5, 0.5, 0.5, 1);
            return o;
        }
    }
    if (params.w < -0.5) { o.c = o.d = o.a = o.n = 0.5; return o; }
    const float3 S = SunDir(), v = normalize(cam.xyz - i.w);
    float d, hemi = Hemi(n); float3 amb, dir;      // light of the sky and of the sun
    if (Studio()) { d = abs(dot(n, S)); amb = pow(hemi, 2.2); dir = pow(hemi + 0.8 * d, 2.2) - amb; }
    else {
        if (!leaf && dot(i.n, v) < 0) n = -n;      // seen from behind
        d = leaf ? saturate(dot(n, S) * 0.6 + 0.4) : saturate(dot(n, S));       // leaves let light through
        amb = Amb(n); dir = SunL() * d;
    }
    float3 lin = Lin(base);
    const bool own = mirrors > 0;
    if (own && dot(n, v) < 0) n = -n;
    if (own && !vehicle) shine.rough *= 1 - 0.3 * pow(1 - saturate(dot(n, v)), 5);      // smoother at a glance (8f296ec1: -0.3 nearly everywhere)
    Film film = (Film)0; const float2 wx = ddx(i.w.xy), wy = ddy(i.w.xy); const float3 nx = ddx(n), ny = ddy(n);
    [branch] if (aWet.x > 0 && inside < 0.5 && !Studio()) {
        const bool plant = leaf || i.tn.a > 0;
        film = Soak(i.w, normalize(i.n), n, own ? lerp(0.04, shine.colour, shine.metal) : 0.04, own ? shine.rough : 0.7, plant ? 0.5 : 1, wx, wy, lin);
        // relief finer than a pixel: the film mirrors as much rougher (the game evens it out over its frames)
        const float fine2 = min(0.5 * (dot(nx, nx) + dot(ny, ny)), 0.25) * (1 - film.pool); film.rough = pow(film.rough * film.rough * film.rough * film.rough + fine2, 0.25);
        if (plant) { film.much *= 0.35; film.rough = 0.3; film.pool = 0; film.n = n; }
    }
    float3 wide = 0;                               // the part of it that comes from all around
    Lit lamp = LampLight(i.w, i.p.xy, n, v, own ? lerp(0.04, shine.colour, shine.metal) : 0.04, own ? shine.rough : 1, mirrors);
    if (!Studio()) { if (room) { amb += lamp.bounce * pow(Hemi(n), 2.2) * 12.5; roomLight = amb * 10; } wide = amb; amb += lamp.diffuse; }
    if (mirrors > 0) {                             // light in linear colour: the base like everything else, then what it mirrors
        float3 h = normalize(v + S), r = reflect(-v, n);
        float nv = max(dot(n, v), 1e-3), nl = saturate(dot(n, S)), nh = saturate(dot(n, h)), vh = saturate(dot(v, h));
        float3 f0 = lerp(0.04, shine.colour, shine.metal), fr = f0 + (1 - f0) * pow(1 - vh, 5);
        float cf = 0.04 + 0.96 * pow(1 - vh, 5);
        float3 lit = fr * Glint(shine.rough, nh, nl, nv, vh) * nl, all = Around(r, shine.rough, inside) * Fresnel(f0, shine.rough, nv) * shine.shade;
        lit *= mirrors; all *= mirrors;
        float ce = Fresnel(0.04, shine.coatRough, nv).x * shine.coat;
        lit = lit * (1 - cf * shine.coat) + cf * shine.coat * Glint(shine.coatRough, nh, nl, nv, vh) * nl;
        all = all * (1 - ce) + ce * Around(r, shine.coatRough, inside) * shine.shade;
        amb = lin * amb * lerp(1, shine.shade, 0.6) * (1 - ce) + all + lamp.mirror * mirrors;
        dir = lin * dir * (1 - ce) + SunL() * lit; wide *= lin * lerp(1, shine.shade, 0.6) * (1 - ce);
    } else { amb *= lin; dir *= lin; wide *= lin; }
    [branch] if (film.much > 0.01) {               // the water on it, a second surface
        float3 fn = film.n, r = reflect(-v, fn), h = normalize(v + S); float nv = max(dot(fn, v), 1e-3), nl = saturate(dot(fn, S)), vh = saturate(dot(v, h));
        float e = Fresnel(0.02, film.rough, nv).x * film.much, f = (0.02 + 0.98 * pow(1 - vh, 5)) * film.much, dist = length(i.w - cam.xyz);
        if (film.pool > 0) r.z = max(r.z, 0.01); float3 m = Around(r, film.rough, 0);
        [branch] if (e > 0.02 && dist < 200) { float3 even = reflect(-v, normalize(lerp(normalize(i.n), fn, film.pool))); even.z = max(even.z, 0.01); float4 q = PastMirror(i.w, even, dist, film.pool > 0.3 ? 24 : 16, 0.03 * (1 - film.pool)); m = lerp(m, q.rgb, q.a * lerp(0.7, 1, film.pool)); }
        amb = amb * (1 - e) + m * e + LampLight(i.w, i.p.xy, fn, v, 0.02, max(film.rough, 0.1), 1).mirror * film.much;
        dir = dir * (1 - f) + SunL() * f * Glint(film.rough, saturate(dot(fn, h)), nl, nv, vh) * nl; wide *= 1 - e;
    }
    if (gCol.w > 0 && aMore.z > 0) amb += Glow(i, abs(dot(n, v)));
#if ROOM
    amb += roomShine;
#endif
    alpha = saturate(alpha);      // read outside a triangle's edge it passes 1, and in 16 bits the blend then gives less than nothing or a blaze for the bloom
    o.c = float4(Bright(Haze(amb + dir, i.w)), alpha);
    o.d = float4(room ? 0 : max(o.c.rgb - Bright(Haze(amb, i.w)), 0), alpha);
    o.a = float4(Thinned(wide, i.w), alpha); o.n = float4(n * 0.5 + 0.5, alpha);
    return o;
}
)";
const char* kProjectHlsl = R"(
cbuffer ProjectLight : register(b11) { float4 projectLightPosRadius; float4 projectLightColor; };
PO projectps(VO i) {
    GradeAt(i.p.y * grEye.w);
    int flags=(int)tdAmount;
    float4 base=float4(colour2,nrmScale);
    if(flags & 1) base*=tex.Sample(smp,i.uv);
    if(tdOn==1) clip(base.a-tdPower);
    float3 n=normalize(i.n);
    if(flags & 2) {
        float3 dp1=ddx(i.w), dp2=ddy(i.w);
        float2 du1=ddx(i.uv), du2=ddy(i.uv);
        float det=du1.x*du2.y-du1.y*du2.x;
        if(abs(det)>1e-8) {
            float3 t=normalize((dp1*du2.y-dp2*du1.y)/det);
            t=normalize(t-n*dot(n,t));
            float3 b=normalize(cross(n,t))*sign(det);
            float3 map=tex1.Sample(smp,i.uv).xyz*2-1;
            n=normalize(t*map.x+b*map.y+n*map.z);
        }
    }
    float rough=tdHigh, metal=tdLow;
    if(flags & 4) {float4 r=tex2.Sample(smp,i.uv); rough*=flags & 16 ? r.g : r.r;}
    if(flags & 8) {float4 m=tex3.Sample(smp,i.uv); metal*=flags & 16 ? m.b : m.r;}
    rough=clamp(rough,0.04,1); metal=saturate(metal);
    UnderClouds(i.w);
    float3 l=SunDir(), v=normalize(cam.xyz-i.w), h=normalize(l+v);
    float nl=saturate(dot(n,l)), nv=max(saturate(dot(n,v)),0.001);
    float nh=saturate(dot(n,h)), vh=saturate(dot(v,h));
    float a=rough*rough, a2=a*a, d=nh*nh*(a2-1)+1;
    float distribution=a2/max(3.14159265*d*d,0.00001);
    float k=(rough+1)*(rough+1)/8;
    float visibility=(nl/(nl*(1-k)+k))*(nv/(nv*(1-k)+k));
    float3 f0=lerp(float3(0.04,0.04,0.04),base.rgb,metal);
    float3 fresnel=f0+(1-f0)*pow(1-vh,5);
    float3 ambient=base.rgb*(1-metal)*Amb(n);
    float3 direct=((1-fresnel)*(1-metal)*base.rgb/3.14159265+
        distribution*visibility*fresnel/max(4*nl*nv,0.001))*SunL()*nl;
    float3 toLight=projectLightPosRadius.xyz-i.w;
    float distanceToLight=length(toLight);
    float attenuation=saturate(1-distanceToLight/max(projectLightPosRadius.w,0.001));
    direct+=base.rgb*(1-metal)*projectLightColor.rgb*projectLightColor.w*
        attenuation*attenuation*saturate(dot(n,toLight/max(distanceToLight,0.001)));
    PO o; o.c=float4(Bright(Haze(ambient+direct,i.w)),tdOn==2?saturate(base.a):1);
    o.d=float4(max(o.c.rgb-Bright(Haze(ambient,i.w)),0),o.c.a);
    o.a=float4(Thinned(ambient,i.w),o.c.a); o.n=float4(n*0.5+0.5,o.c.a);
    return o;
}
)";
const char* kFoliageHlsl = R"(
// The game drops a leaf's pixel where its noise is above the alpha and lets the frames average out. The noise is shifted by
// the texture position, so leaves behind each other fill each other's gaps. Here: the same noise, spread over the samples
struct PF { float4 c : SV_Target0; float4 d : SV_Target1; float4 a : SV_Target2; float4 n : SV_Target3; uint m : SV_Coverage; };
PF psf(VO i) {
    GradeAt(i.p.y * grEye.w);
    leaf = true;
    PO o = ps(i);
    float2 p = i.p.xy + 5.588238 * (float)((((int)(i.uv.y * 10) << 4) | 9) & 63);
    float n = frac(52.9829189 * frac(dot(p, float2(0.0671106, 0.00583715))));
    PF f; f.c = float4(o.c.rgb, 1); f.d = o.d; f.a = o.a; f.n = o.n; f.m = 0;
    for (uint k = 0; k < 4; k++) if (frac(n + k * 0.25) < o.c.a) f.m |= 1u << k;
    return f;
}
)";
// Power lines, after the game's MSNC_VS_Cable / PS_Cable: the line sags and sways by texcoord0.y (its slack in metres), and is
// widened across the view. Thinner than a pixel it keeps a pixel's width and turns transparent instead. one0: colour, radius;
// one1: second colour, wind; one2: least opacity near by, tiling, light of its own; one3.x: size of a pixel at 1 m.
// Stand-ins for values the game sets each frame: the strength and speed of the wind, how far the least opacity reaches.
const char* kCableHlsl = R"(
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
    PO o; o.a = o.n = 0; UnderClouds(i.w);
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
)";
// Plants far away, after the game's VS_Octa / PS_Octa. A plant is photographed from 8 x 8 sides, spread over the upper half of
// the directions (a hemisphere unfolded to a square). The card faces the camera; the three pictures nearest to its direction are
// mixed by their closeness (the corners of the triangle it falls in), each laid on the card as seen from its own side and
// shifted by the stored depth, so they agree on where a branch is. colour2: centre, nrmScale: radius, tdLow: up axis.
// Its numbers: visualsettings.dat, imposter.trees (weightScale*, gbuffDiffuseScale*, gbuffScale*). Left out: the plant's tint, the
// offset and gain of the coverage (set while running, not found), wind.
const char* kImposterHlsl = R"(
struct IO { float4 p : SV_POSITION; float3 w : TEXCOORD0; nointerpolation float3 c : TEXCOORD1; nointerpolation float4 eye : TEXCOORD2;
    nointerpolation float4 a0 : TEXCOORD3; nointerpolation float4 b0 : TEXCOORD4; nointerpolation float4 a1 : TEXCOORD5; nointerpolation float4 b1 : TEXCOORD6;
    nointerpolation float4 a2 : TEXCOORD7; nointerpolation float4 b2 : TEXCOORD8; nointerpolation float3 wt : TEXCOORD9;
    nointerpolation float3 X : TEXCOORD10; nointerpolation float3 Y : TEXCOORD11; nointerpolation float3 Z : TEXCOORD12; nointerpolation float fd : TEXCOORD13; };
void Side(float2 c, float3 X, float3 Y, float3 Z, float3 U, float2 size, out float4 a, out float4 b) {      // picture c: its axes on the card
    float2 d = float2(c.x - c.y, c.x + c.y) / 7 - float2(0, 1);
    float3 l = normalize(float3(d, (1 - abs(d.x) - abs(d.y)) * 8 / 7 - 1.0 / 7));
    float3 F = X * l.x + Y * l.y + Z * l.z, R = normalize(cross(U, F));
    a = float4(R / size.x, c.x); b = float4(cross(R, F) / size.y, c.y);
}
IO ivs(VI i) {
    IO o;
    float3 X = float3(i.r0.x, i.r1.x, i.r2.x), Y = float3(i.r0.y, i.r1.y, i.r2.y), Z = float3(i.r0.z, i.r1.z, i.r2.z);
    float2 grow = float2(length(X), length(Z));
    X = normalize(X); Y = normalize(Y); Z = normalize(Z);
    float3 U = tdLow < 0.5 ? X : tdLow < 1.5 ? Y : Z;
    float4 m = float4(colour2, 1);
    o.c = float3(dot(i.r0, m), dot(i.r1, m), dot(i.r2, m));
    float3 eye = cam.xyz;                              // there are no pictures from below: at most 1 : 7 up
    if (o.c.z > eye.z) eye.z = max(eye.z, o.c.z - length(o.c - eye) / 7);
    float3 V = normalize(eye - o.c), l = float3(dot(V, X), dot(V, Y), saturate((dot(V, Z) + 1.0 / 14) * 14 / 15));
    l = normalize(l); l.xy /= abs(l.x) + abs(l.y) + l.z;
    float2 g = saturate(float2(1 + l.x + l.y, 1 - l.x + l.y) / 2) * 7, c = min(floor(g), 6), f = g - c;
    bool low = f.x + f.y <= 1;
    float2 q = low ? f : 1 - f.yx;
    o.wt = float3(q, 1 - q.x - q.y);
    // the nearest picture gains weight towards the rim of the square, where neighbours differ most, and far away
    float dist = length(eye - o.c), top = max(o.wt.x, max(o.wt.y, o.wt.z)), least = min(o.wt.x, min(o.wt.y, o.wt.z)), mid = 1 - top - least;
    float gain = lerp(1, 10, saturate((dist - 300) / 1700)) * 2 / 7 * (top - 1.0 / 3) * max(abs(g.x - 3.5), abs(g.y - 3.5));
    float w1 = saturate(top + gain), w2 = saturate(mid - gain / 2), w3 = saturate(1 - w1 - w2);
    float3 was = o.wt;
    o.wt = was == top ? w1 : was == least ? w3 : w2;
    if (was.x == top && was.y == top) o.wt.y = w2;            // (a tie: one of them)
    uint tw, th; tex.GetDimensions(tw, th);
    float2 size = 2 * nrmScale * grow * float2((float)tw / th, 1);
    Side(c + float2(1, 0), X, Y, Z, U, size, o.a0, o.b0);
    Side(c + float2(0, 1), X, Y, Z, U, size, o.a1, o.b1);
    Side(low ? c : c + 1, X, Y, Z, U, size, o.a2, o.b2);
    float3 R = normalize(cross(U, V)), T = cross(V, R);
    o.w = o.c + R * (i.uv.x * size.x / 2) + T * (i.uv.y * size.y / 2);
    o.p = mul(float4(o.w, 1), viewProj);
    o.eye = float4(eye, nrmScale * grow.x);
    o.X = X; o.Y = Y; o.Z = Z; o.fd = i.fd;
    return o;
}
struct PI { float4 c : SV_Target0; float4 d : SV_Target1; float4 a : SV_Target2; float4 n : SV_Target3; uint m : SV_Coverage; float z : SV_Depth; };
float2 On(float3 p, float4 a, float4 b) { return float2(dot(p, a.xyz), dot(p, b.xyz)) + 0.5; }
float2 Cell(float2 uv, float4 a, float4 b) { return (saturate(uv) + float2(a.w, b.w)) / 8; }
// one picture in full: colour (linear light) and coverage, normal. Each is made into a colour before they are mixed: the weights may add
// up to more than 1, which would shift the zero of the two colour differences.
void Picture(float2 uv, float w, float3 up, inout float4 col, inout float3 nrm) {
    float3 a = tex.Sample(smp, uv).rgb, n = nrm0.Sample(smp, uv).rgb * 2 - 1;
    float2 b = tex1.Sample(smp, uv).rg - 0.501961;
    col += w * float4(saturate(float3(a.b + 1.4 * b.g, a.b - 0.343 * b.r - 0.711 * b.g, a.b + 1.765 * b.r)), a.g);
    nrm += w * (dot(abs(n), 1) < 1e-4 ? up : normalize(n));
}
PI ips(IO i) {
    GradeAt(i.p.y * grEye.w);
    if (i.fd != 0) {
        uint2 q = uint2(i.p.xy) & 3;
        const float bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
        float d = (bayer[q.y * 4 + q.x] + 0.5) / 16;
        clip(i.fd > 0 ? (1 - i.fd) - d : d + i.fd);
    }
    leaf = true;
    float3 p = i.w - i.c, ray = normalize(i.w - i.eye.xyz) * i.eye.w;
    float2 u0 = On(p, i.a0, i.b0), u1 = On(p, i.a1, i.b1), u2 = On(p, i.a2, i.b2);
    float2 e0 = On(p - ray, i.a0, i.b0) - u0, e1 = On(p - ray, i.a1, i.b1) - u1, e2 = On(p - ray, i.a2, i.b2) - u2;
    // where along the ray the plant is: mean of the pictures' depths (0: a radius nearer, 1: farther than the card)
    float2 s0 = tex.SampleBias(smp, Cell(u0, i.a0, i.b0), 1 + 3 * (1 - i.wt.x)).rg;
    float2 s1 = tex.SampleBias(smp, Cell(u1, i.a1, i.b1), 1 + 3 * (1 - i.wt.y)).rg;
    float2 s2 = tex.SampleBias(smp, Cell(u2, i.a2, i.b2), 1 + 3 * (1 - i.wt.z)).rg;
    float3 cover = float3(s0.g, s1.g, s2.g) * i.wt;
    float all = cover.x + cover.y + cover.z;
    clip(all - 1e-4);
    float t = clamp(2 * dot(cover, 0.5 - float3(s0.r, s1.r, s2.r)) / (all + 1e-4), -1, 1);
    u0 = Cell(u0 + e0 * t, i.a0, i.b0); u1 = Cell(u1 + e1 * t, i.a1, i.b1); u2 = Cell(u2 + e2 * t, i.a2, i.b2);
    float4 a = 0; float3 n = 0;
    Picture(u0, i.wt.x, float3(0, 0, 1), a, n); Picture(u1, i.wt.y, float3(0, 0, 1), a, n); Picture(u2, i.wt.z, float3(0, 0, 1), a, n);
    float3 lin = lerp(1, float3(0.6, 0.8, 0.8), saturate((length(i.eye.xyz - i.c) - 100) / 1000)) * a.rgb;
    n = dot(abs(n), 1) < 1e-4 ? i.Z : normalize(i.X * n.x + i.Y * n.y + i.Z * n.z);
    PI o; o.a = o.n = 0;
    float3 at = i.w - ray * t;
    float4 h = mul(float4(at, 1), viewProj);
    o.z = saturate(h.z / h.w);
    UnderClouds(at); float3 S = SunDir(), amb = lin * Amb(n), dir = lin * SunL() * saturate(dot(n, S) * 0.6 + 0.4);
    o.c = float4(Bright(Haze(amb + dir, at)), 1);
    o.d = float4(max(o.c.rgb - Bright(Haze(amb, at)), 0), 1); o.a = float4(Thinned(amb, at), 1); o.n = float4(n * 0.5 + 0.5, 1);
    float r = frac(52.9829189 * frac(dot(i.p.xy, float2(0.0671106, 0.00583715))));
    o.m = 0;
    for (uint k = 0; k < 4; k++) if (frac(r + k * 0.25) < a.a) o.m |= 1u << k;
    return o;
}
)";
const char* kWaterHlsl = R"(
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
    PO o; o.a = o.n = 0; o.d = 0; UnderClouds(i.w);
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
)";
const char* kFlowHlsl = R"(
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
    PO o; o.a = o.n = 0; UnderClouds(i.w);
    float3 toCam = cam.xyz - i.w; float dist = length(toCam); toCam /= dist;
    float T = mat.w; float2 uv = i.uv, raw = i.uv1;
    float3 n0 = normalize(i.n), tg = i.tg.xyz; if (dot(tg, tg) < 1e-6) tg = float3(1, 0, 0);
    tg = normalize(tg - n0 * dot(n0, tg)); float3 bt = cross(n0, tg) * (i.tg.w < 0 ? -1 : 1);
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
    float3 mir = foam < 1 ? Mirror(i.w, n, toCam, dist) : Amb(n);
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
)";
const char* kParticleHlsl = R"(
// Particles, after the game's ptfx shaders: a colour, lit, under an opacity map; drops of water shine
struct SP { float3 pos, right, up; float4 colour, uv; float soft, seed, time, depth; float2 distort; float pad; };
StructuredBuffer<SP> parts : register(t40);
cbuffer Q : register(b1) { uint first; float lies, hasNormal, bends; float4 move, tile; };
struct PV { float4 p : SV_POSITION; float2 q : TEXCOORD0; float3 w : TEXCOORD1; nointerpolation uint id : TEXCOORD2; };
PV pvs(uint v : SV_VertexID) {
    PV o; o.id = first + v / 6; SP s = parts[o.id]; uint k = v % 6;
    o.q = float2(k == 1 || k == 2 || k == 4 ? 1 : -1, k == 2 || k == 4 || k == 5 ? 1 : -1);
    if (lies > 0.5) {                                  // what lies on things: everything its flat box covers on the screen
        float r = sqrt(dot(s.right, s.right) + dot(s.up, s.up) + s.depth * s.depth); float3 z = normalize(cam.xyz - s.pos), x = normalize(cross(abs(z.z) > 0.99 ? float3(1, 0, 0) : float3(0, 0, 1), z));
        o.w = s.pos + z * r + (x * o.q.x + cross(z, x) * o.q.y) * r * 1.3;
    } else o.w = s.pos + s.right * o.q.x + s.up * o.q.y;
    o.p = mul(float4(o.w, 1), viewProj); return o;
}
PO pps(PV i) {
    GradeAt(i.p.y * grEye.w);
    PO o; o.a = o.n = 0; UnderClouds(i.w); SP s = parts[i.id]; float3 w = i.w; float2 q = i.q; int2 px = int2(i.p.xy);
    float here = mul(float4(i.w, 1), viewProj).w, back = ViewW(depth.Load(px, 0)); float a = s.colour.a;
    float3 R = normalize(s.right), U = normalize(s.up), N = normalize(cross(R, U));
    if (lies > 0.5) {
        w = cam.xyz + (i.w - cam.xyz) * back / here; float3 d = w - s.pos;
        q = float2(dot(d, R) / length(s.right), dot(d, U) / length(s.up)); float h = abs(dot(d, N)) / max(s.depth, 1e-4);
        if (h > 1 || any(abs(q) > 1)) discard;
        a *= saturate((1 - h) * 4);
    } else if (s.soft > 0) a *= saturate((back - here) / s.soft);
    float3 toCam = cam.xyz - w; float dist = length(toCam); toCam /= dist; if (dot(N, toCam) < 0) N = -N;
    float2 uv = float2(q.x, -q.y) * 0.5 + 0.5;
    if (bends > 0.5) {
        float edge = tex2.SampleLevel(smp, uv, 0).r; float2 at = uv + s.seed * float2(17.3, 9.1);
        float2 d = (tex3.SampleLevel(smp, at * tile.xy + move.xy * s.time, 0).rg * 2 - 1) * s.distort.x + (tex3.SampleLevel(smp, at * tile.zw + move.zw * s.time, 0).rg * 2 - 1) * s.distort.y;
        uv = saturate(uv + d * edge);
    }
    float2 m = s.uv.xy + s.uv.zw * uv, dx = ddx(i.q) * 0.5 * abs(s.uv.zw), dy = ddy(i.q) * 0.5 * abs(s.uv.zw);
    if (lies > 0.5) { dx = dy = abs(s.uv.zw) * dist * 0.0015 / length(s.right); }
    a *= tex.SampleGrad(smp, m, dx, dy).r;
    if (a <= 0.002) discard;
    float3 n = N;
    if (hasNormal > 0.5) { float2 t = (nrm0.SampleGrad(smp, m, dx, dy).rg * 2 - 1) * sign(s.uv.zw); n = normalize(R * t.x + U * t.y + N * sqrt(max(1 - dot(t, t), 0.0001))); }
    float3 col = s.colour.rgb * (Amb(n) + SunL() * saturate(dot(n, SunDir())));
    if (hasNormal > 0.5) {
        float3 r = reflect(-toCam, n); float F = 0.02 + 0.98 * pow(1 - saturate(dot(n, toCam)), 5);
        col += F * lerp(Amb(r), SkyHazed(normalize(float3(r.xy, max(r.z, 0.01)))), smoothstep(-0.05, 0.05, r.z));
        float3 hv = normalize(toCam + SunDir()); col += SunL() * Glint(0.3, saturate(dot(n, hv)), saturate(dot(n, SunDir())), max(saturate(dot(n, toCam)), 0.02), 0) * saturate(dot(n, SunDir())) * (0.02 + 0.98 * pow(1 - saturate(dot(toCam, hv)), 5));
    }
    // ptfx_CS_lightAtlas_Sprite: what falls on it, what shines, and what goes through (leaf: a stand-in, the rule's share is not known)
    leaf = hasNormal > 0.5; Lit l = LampLight(w, i.p.xy, n, toCam, 0.02, 0.3, hasNormal); col += s.colour.rgb * l.diffuse + l.mirror;
    o.c = float4(Bright(Haze(col, w)), saturate(a)); o.d = float4(0, 0, 0, saturate(a));
    return o;
}
)";
const char* kRainHlsl = R"(
// Rain (rain.cpp): a drop is a strip along its way, a splash a card on the ground. Thinner than a pixel a drop keeps a pixel's width
// and turns transparent instead
struct RI { float3 pos; float width; float3 axis; float len; uint frame; float alpha, mirror, flat; };
StructuredBuffer<RI> drops : register(t40);
cbuffer Q : register(b1) { uint first, splash, across, down; };
struct RV { float4 p : SV_POSITION; float2 uv : TEXCOORD0; float3 w : TEXCOORD1; nointerpolation float a : TEXCOORD2; };
RV rvs(uint v : SV_VertexID) {
    RV o; RI s = drops[first + v / 6]; uint k = v % 6; float2 q = float2(k == 1 || k == 2 || k == 4 ? 1 : -1, k == 2 || k == 4 || k == 5 ? 1 : -1);
    float3 to = cam.xyz - s.pos; float dist = max(length(to), 0.01), px = 2 * length(aUp.xyz) * grEye.w * dist; o.a = s.alpha;
    if (splash) {
        float3 z = to / dist, x = normalize(cross(float3(0, 0, 1), z) + float3(1e-5, 0, 0)), y = s.flat > 0.5 ? cross(z, x) : float3(0, 0, 1);
        o.w = s.pos + z * 0.02 + x * q.x * s.width * 0.5 + y * (s.flat > 0.5 ? q.y * 0.5 : q.y * 0.5 + 0.5) * s.len; o.a *= saturate(s.width / (px * 6)) * saturate(dist - 0.5);
    } else {
        float3 x = cross(s.axis, to / dist); x /= max(length(x), 1e-3); float wide = max(s.width, 1.2 * px); o.a *= s.width / wide * saturate((dist - 0.4) * 1.2);
        o.w = s.pos + x * q.x * wide * 0.5 - s.axis * q.y * s.len * 0.5;
    }
    float2 u = float2(q.x * (s.mirror > 0.5 ? -1 : 1), -q.y) * 0.5 + 0.5; o.uv = (float2(s.frame % across, s.frame / across) + clamp(u, 0.01, 0.99)) / float2(across, down);
    o.p = mul(float4(o.w, 1), viewProj); return o;
}
PO rps(RV i) {
    GradeAt(i.p.y * grEye.w); PO o; o.a = o.n = 0; UnderClouds(i.w); leaf = true;
    float a = tex.Sample(smp, i.uv).a * i.a; if (a <= 0.003) discard;
    // Water lets light through and sends it on around it: what is behind it, and some of all the light there is
    float3 v = normalize(cam.xyz - i.w); Lit l = LampLight(i.w, i.p.xy, v, v, 0.04, 1, 0);
    float3 col = 0.5 * (Amb(-v) + Amb(float3(0, 0, 1))) + SunL() * (0.25 + 2 * Forward(0.8, dot(SunDir(), -v))) + l.diffuse;
    a *= splash ? 0.6 : 0.85; o.c = float4(Bright(Haze(col, i.w)), saturate(a)); o.d = float4(0, 0, 0, saturate(a)); return o;
}
)";
const char* kFarHlsl = R"(
// The city's lamps from far (VS_DistantLights3d, PS_DistantLights): every lamp of the map is a dot of the same size, which takes over
// where the lamp itself is no longer told apart. Lit first into a picture of their own, then added to the scene
struct Far { float3 pos; uint rgb; float power; uint bits, pace, way; };
StructuredBuffer<Far> fars : register(t40);
Texture2DMS<float> depth : register(t16);
Texture2D scene : register(t17);
cbuffer Q : register(b1) { float4 fNear, fSlope, fMost; float4 fSize; float4 fTwinkle; uint fHour; float fTime; float2 fPad; };       // three classes: fades in from, 1 / over, seen up to; dot in clip space x, y, light, thinning; clock, share, from, 1 / over
struct FV { float4 p : SV_POSITION; float2 uv : TEXCOORD0; float2 at : TEXCOORD1; float far_ : TEXCOORD2; nointerpolation float3 col : TEXCOORD3; };
FV farvs(uint v : SV_VertexID) {
    FV o = (FV)0; Far s = fars[v / 6]; uint kind = s.bits >> 24; float3 to = cam.xyz - s.pos; float dist = length(to);
    float on = saturate(dist * fSlope[kind] - fNear[kind] * fSlope[kind]), most = fMost[kind];
    if (!(s.bits >> fHour & 1) || on <= 0 || dist > most) return o;
    to /= dist; uint n = s.rgb >> 24; float3 p = s.pos; float light = on * on * saturate((most - dist) / (most * 0.05));
    if (n != 255) {
        // the 255 directions: heights evenly from top to bottom, around by the bits of the number turned about
        float z = n == 254 ? -1 : 1 - 2 * n / 255.0, a = 3.14159265 * 2 * (reversebits(n) / 4294967296.0), r = sqrt(max(1 - z * z, 0)); float3 d = float3(r * cos(a), r * sin(a), z);
        float k = saturate((dist - 100) / 900), inner = 1, outer = lerp(0, -0.5, k); light *= saturate((dot(d, to) - outer) / (inner - outer)); p += d * 0.1;
    }
    if (light <= 0) return o;
    o.p = mul(float4(p, 1), viewProj); if (o.p.w <= 0.1) { o.p = 0; return o; }
    uint c = v % 6; o.uv = float2(c == 1 || c == 2 || c == 4, c == 2 || c == 4 || c == 5); o.p.xy += fSize.xy * (o.uv - 0.5) * o.p.w;
    // how it blinks: twelve rows a pattern, thirty columns a second. The first eight patterns only differ when lamps are switched on
    float speed = f16tof32(s.pace); float3 blink = 1;
    if (speed > 0 && s.way >> 16 < 42) { float2 u = float2(frac((fTime * speed - f16tof32(s.pace >> 16)) * 30 / 512), 1 - ((s.way >> 16) * 12 + 0.5 + f16tof32(s.way)) / 512); blink = tex1.SampleLevel(smp, u, 0).rgb * tex3.SampleLevel(smp, u, 0).r; }
    float3 rgb = blink * float3(s.rgb & 255, s.rgb >> 8 & 255, s.rgb >> 16 & 255) / 255; float w = o.p.w;
    light *= s.power * 20 * fSize.z / w * exp(-w * fSize.w); o.at = s.pos.xy; o.far_ = w;
    o.col = rgb * light * Thinned(1, s.pos) * aMore.z;
    return o;
}
float4 farps(FV i) : SV_Target {
    if (depth.Load(int2(i.p.xy), 0) > i.p.z) discard;
    float a = tex.SampleLevel(smp, i.uv + 0.0625, 0).r, t = (tex2.Sample(smp, i.at / 512 + fTwinkle.x).a - 0.5) * saturate((i.far_ - fTwinkle.z) * fTwinkle.w) * fTwinkle.y + 1;
    return float4(a * a * i.col * clamp(t, 0.15, 1.85), 1);
}
// The windows of far buildings (VS_DistantWindowEmissives, PS_DistantWindowEmissives): a flat picture of a room out of an atlas of
// 16 x 16, before the wall. A group's windows change over one by one when its lights do. Within some 1,000 m the game multiplies the
// light of the room behind the glass by the same colours instead (.._Deferred); here the flat picture stands in for that room
struct Win { float3 pos; uint e0, e1, e2, group, flags; };
struct WinG { float3 mid; uint seed; float reach[6]; int type; float pad; };
struct WinS { float now, before; int from; uint spread, rgb, rgbBefore; };
StructuredBuffer<Win> wins : register(t40);
StructuredBuffer<WinG> winGroups : register(t41);
StructuredBuffer<WinS> winStates : register(t42);
cbuffer QW : register(b9) { float4 wK; float4 wFade; uint4 wPalette[16]; };      // clock (s), light, pixel at 1 m, only far ones; fade over, seen up to
struct WV { float4 p : SV_POSITION; float2 uv : TEXCOORD0; nointerpolation float2 cell : TEXCOORD1; nointerpolation float3 col : TEXCOORD2; float far_ : TEXCOORD3; };
WV winvs(uint v : SV_VertexID) {
    static const uint kAt[6] = {0, 1, 2, 3, 2, 1};
    static const float kBump[6] = {0.004, 0.101, 0.201, 0.5, 1, 1}; static const float3 kGlass[8] = {float3(15, 12.5, 12.5), float3(30, 7.5, 10), float3(50, 15, 7.5), float3(45, 40, 40), float3(22.5, 12.5, 15), float3(200, 125, 125), float3(30, 40, 40), float3(350, 200, 150)};
    WV o = (WV)0; Win w = wins[v / 6]; WinG g = winGroups[w.group]; WinS s = winStates[g.type];
    uint rnd = (w.flags >> 6 & 63) + g.seed; rnd ^= rnd >> 16; rnd *= 0x85ebca6bu; rnd ^= rnd >> 13; rnd *= 0xc2b2ae35u; rnd ^= rnd >> 16;
    bool now = (int)wK.x >= s.from + (int)(s.spread ? rnd % s.spread : 0); float light = w.flags & 0x20000000 ? 1 : now ? s.now : s.before; if (light <= 0) return o;
    uint rgb = now ? s.rgb : s.rgbBefore;
    if (!(rgb & 0xffffff)) { if (w.flags & 0x10000000) return o; uint c = w.flags & 63; rgb = w.flags >> 31 && s.rgb & 0xffffff ? s.rgb : wPalette[c >> 2][c & 3]; }
    float dist = length(cam.xyz - g.mid), over = min(wFade.x, g.reach[2]), on = wK.w < 1 ? 1 : saturate((dist - g.reach[2] + over) / over); on *= saturate((wFade.y - dist) / (wFade.y * 0.05)); if (on <= 0) return o;
    float bump = kBump[5]; for (int k = 0; k < 6; k++) if (dist < g.reach[k]) { bump = kBump[k]; break; }
    float3 a = float3(f16tof32(w.e0), f16tof32(w.e0 >> 16), f16tof32(w.e1)), b = float3(f16tof32(w.e1 >> 16), f16tof32(w.e2), f16tof32(w.e2 >> 16)), n = normalize(cross(a, b));
    float away = max(dot(w.pos - 0.5 * (a + b) - cam.xyz, aFwd.xyz) / dot(aFwd.xyz, aFwd.xyz), 0), m = clamp(away * wK.z * 0.5, 1, 4);   // depth / (H cot(fov / 2)), as the game has it
    uint q = kAt[v % 6]; float3 p = w.pos + (m - 1) * 0.5 * (a + b) + n * bump * m - (q & 1 ? m * a : 0) - (q & 2 ? m * b : 0);
    float thick = min(0.02 / max(abs(dot(n, normalize(cam.xyz - w.pos))), 1e-4), 2); uint c = w.flags >> 16 & 255;
    o.col = float3(rgb & 255, rgb >> 8 & 255, rgb >> 16 & 255) / 255 * light * on * saturate(exp(-kGlass[w.flags >> 12 & 7] * thick)) * wK.y * Thinned(1, w.pos) * aMore.z;
    o.p = mul(float4(p, 1), viewProj); o.far_ = o.p.w; o.uv = float2(q & 1 ? 0 : 1, q >> 1); o.cell = float2(c & 15, c >> 4); return o;
}
float4 winps(WV i) : SV_Target {
    // glass lies 10 to 30 cm before the picture, and the wall's own flat level of detail may be off by more
    float z = depth.Load(int2(i.p.xy), 0), here = i.p.z; if (z > here * (1 + clamp(i.far_ * 0.003, 0.35, 2) / i.far_)) discard;
    float2 u = clamp(i.uv, 0.05, 0.95); float3 t = tex.SampleLevel(smp, (i.cell + u) / 16, min(max(tex.CalculateLevelOfDetail(smp, i.uv / 16), 0), 3)).rgb;
    return float4(pow(max(t, 1e-5), 1.3) * i.col, 1);
}
PO farjoin(float4 p : SV_POSITION) {
    GradeAt(p.y * grEye.w); PO o; o.a = o.n = 0; o.d = 0; float3 l = tex.Load(int3(p.xy, 0)).rgb; if (dot(l, 1) <= 1e-6) discard;
    o.c = float4(Bright(l), 0); return o;      // (added)
}
)";
const char* kRoofHlsl = R"(
cbuffer Roof : register(b2) { float4 rfK; float4 rfZ; };         // from x, y, 2 / size; lowest, 1 / height
float4 roofvs(VI i) : SV_Position {
    float4 q = float4(i.p, 1); float3 w = float3(dot(i.r0, q), dot(i.r1, q), dot(i.r2, q));
    return float4((w.xy - rfK.xy) * rfK.z - 1, min((w.z - rfZ.x) * rfZ.y, 1), 1) * float4(1, -1, 1, 1);      // row 0 is the south, as in memory
}
)";
const char* kSkyHlsl = R"(
// The dome, before everything else: the sky's picture, sun, moon, and stars. The game draws its stars from textures
// (textures.rpf skydome); here they are points strewn over a cube
struct SO { float4 p : SV_POSITION; float2 q : TEXCOORD0; };
SO skyvs(uint id : SV_VertexID) { SO o; o.q = float2(id == 1 ? 3 : -1, id == 2 ? 3 : -1); o.p = float4(o.q, 0, 1); return o; }
float3 Stars(float3 d) {
    float3 a = abs(d); float m = max(a.x, max(a.y, a.z)); float2 u = a.x == m ? d.yz / d.x : a.y == m ? d.xz / d.y : d.xy / d.z;
    float2 g = u * 90, c = floor(g); float s = a.x == m ? 1 : a.y == m ? 2 : 3;
    float3 r = frac(sin(float3(dot(float3(c, s), float3(127.1, 311.7, 74.7)), dot(float3(c, s), float3(269.5, 183.3, 246.1)), dot(float3(c, s), float3(113.5, 271.9, 124.6)))) * 43758.5453);
    float2 o = frac(g) - 0.2 - 0.6 * r.xy;
    float b = pow(r.z, 14) * exp(-dot(o, o) * 220);
    return b * lerp(float3(0.55, 0.63, 1), float3(1, 0.85, 0.7), r.x);
}
PO skyps(SO i) {
    GradeAt(i.p.y * grEye.w);
    PO o; o.a = o.n = 0; o.d = 0;
    float3 d = normalize(aFwd.xyz + aRight.xyz * i.q.x + aUp.xyz * i.q.y), c = SkyAt(d);
    float over = smoothstep(-0.004, 0.004, d.z);
    float s = dot(d, aSunDir.xyz), mo = dot(d, aMoonDir.xyz);
    float es = 0.12 * (1 - aSunDir.w), em = 0.05 * (1 - aMoonDir.w);
    float inMoon = smoothstep(aMoonDir.w - em, aMoonDir.w + em, mo);
    if (aSunDisc.w > 0) c += Stars(d) * aSunDisc.w * 0.6 * over * saturate(d.z * 4) * (1 - inMoon);
    c += aSunDisc.rgb * smoothstep(aSunDir.w - es, aSunDir.w + es, s) * over + aMoonDisc.rgb * inMoon * over;
    if (aRay.w > 0.5) c = HazeOver(c, d, 0, aFog.x * min((aFog.z - HazeSum(cam.z)) / max(d.z, 0.002), 40000));
    o.c = float4(Bright(c), 1);
    return o;
}
// the picture's luminance (lamps.cpp reads it back)
float mps(SO i) : SV_Target0 {
    float s = 0;
    for (uint k = 0; k < 16; k++) {
        float2 uv = (floor(i.p.xy) + (float2(k & 3, k >> 2) + 0.5) * 0.25) / float2(64, 36);
        s += dot(min(tex.SampleLevel(smp, uv, 0).rgb, 11.2), float3(0.2125, 0.7154, 0.0721));
    }
    return s / 16;
}
)";
const char* kLineHlsl = GRADE_HLSL R"(
cbuffer C : register(b0) { row_major float4x4 viewProj; float4 cam; float4 sun; float4 params; float4 sky; };
struct VI { float3 p : POSITION; float4 c : COLOR; };
struct VO { float4 p : SV_POSITION; float4 c : COLOR; };
VO vs(VI i) { VO o; o.p = mul(float4(i.p, 1), viewProj); o.c = i.c; return o; }
float4 ps(VO i) : SV_TARGET { GradeAt(i.p.y * grEye.w); return float4(params.x > 0.5 ? UnFinish(i.c.rgb) : i.c.rgb, i.c.a); }      // (grade.h)
)";
bool Compile(const char* src, const char* entry, const char* target, ID3DBlob** out) {
    ID3DBlob* err = nullptr;
    // compiled once (seconds in all) and kept next to the program, under a hash of the source
    uint64_t h = 1469598103934665603ull;
    for (const char* s : {src, entry, target}) { for (; *s; s++) h = (h ^ (uint8_t)*s) * 1099511628211ull; h = (h ^ 1) * 1099511628211ull; }
    wchar_t dir[MAX_PATH]; GetModuleFileNameW(nullptr, dir, MAX_PATH);
    if (wchar_t* e = wcsrchr(dir, L'\\')) *e = 0;
    wcscat_s(dir, L"\\shader_cache");
    wchar_t file[MAX_PATH]; swprintf_s(file, L"%s\\%016llx.cso", dir, (unsigned long long)h);
    if (GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES && SUCCEEDED(D3DReadFileToBlob(file, out))) return true;
    HRESULT hr = D3DCompile(src, strlen(src), nullptr, nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &err);
    if (SUCCEEDED(hr)) { CreateDirectoryW(dir, nullptr); D3DWriteBlobToFile(*out, file, TRUE); }
    if (FAILED(hr) && err) {                 // a shader that does not compile must not go unnoticed: %TEMP%\\ttpf_shader_errors.txt
        char p[MAX_PATH]; GetTempPathA(MAX_PATH, p); strcat_s(p, "ttpf_shader_errors.txt");
        if (FILE* f = nullptr; !fopen_s(&f, p, "a")) { fprintf(f, "%s (%s):\n%s\n", entry, target, (const char*)err->GetBufferPointer()); fclose(f); }
    }
    if (err) { OutputDebugStringA((const char*)err->GetBufferPointer()); err->Release(); }
    return SUCCEEDED(hr);
}
} // namespace
bool CompileShader(const char* src, const char* entry, const char* target, ID3DBlob** out) { return Compile(src, entry, target, out); }
namespace {
const int kLineCap = 65536;
const UINT kStride = 64;     // model vertex: position, normal, uv, RGBA8 blend weights, SNORM8 tangent, uv1, RGBA8 tint, uv2, tint off
const size_t kVF = kStride / 4;
} // namespace

void WorldView::Init(ID3D11Device* dev, ID3D11DeviceContext* ctx) {
    dev_ = dev; ctx_ = ctx;
    UINT q = 0;
    if (FAILED(dev_->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4, &q)) || q == 0) samples_ = 1;
    CreatePipeline();
    if(const char* report=getenv("LW_PROJECT_SHADER_TEST")) {
        std::ofstream f(report); f << "project_shader=" << (projectPs_?"ready":"failed") << "\n";
    }
}

bool WorldView::CreatePipeline() {
    ID3DBlob *vsb = nullptr, *psb = nullptr;
    if (!Compile(kHlsl, "vs", "vs_4_0", &vsb) || !Compile(kHlsl, "ps", "ps_4_1", &psb)) return false;
    dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&vs_);
    dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&ps_);
    { ID3DBlob* pb=nullptr; std::string source=std::string(kHlsl)+kProjectHlsl;
      if(Compile(source.c_str(),"projectps","ps_5_0",&pb)) {
          dev_->CreatePixelShader(pb->GetBufferPointer(),pb->GetBufferSize(),nullptr,(ID3D11PixelShader**)&projectPs_); pb->Release();
      }
    }
    D3D11_INPUT_ELEMENT_DESC il[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TANGENT", 0, DXGI_FORMAT_R8G8B8A8_SNORM, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 4, DXGI_FORMAT_R32G32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 1, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 7, DXGI_FORMAT_R32G32_FLOAT, 0, 52, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 2, DXGI_FORMAT_R32_FLOAT, 0, 60, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"TEXCOORD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"TEXCOORD", 5, DXGI_FORMAT_R32_FLOAT, 1, 48, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"TEXCOORD", 6, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 52, D3D11_INPUT_PER_INSTANCE_DATA, 1}};
    dev_->CreateInputLayout(il, (UINT)(sizeof il / sizeof il[0]), vsb->GetBufferPointer(), vsb->GetBufferSize(), (ID3D11InputLayout**)&layout_);
    vsb->Release(); psb->Release();
    {   // a version for each common kind of part: on threads, as the first start compiles them
        static const bool one = getenv("TTPF_ONE_SHADER") != nullptr;      // testing aid
        ID3DBlob* made[10] = {}; std::vector<std::thread> t;
        for (int k = 1; k <= 4 && !one; k++) for (int solid = 0; solid < 2; solid++) t.emplace_back([&, k, solid] {
            Compile((std::string("#define KIND ") + char('0' + k) + "\n#define SOLID " + char('0' + solid) + "\n" + kHlsl).c_str(), "ps", "ps_4_1", &made[k * 2 + solid]); });
        if (!one) t.emplace_back([&] { Compile((std::string("#define KIND 1\n#define SOLID 0\n") + kHlsl + kFoliageHlsl).c_str(), "psf", "ps_4_1", &made[0]); });
        for (auto& x : t) x.join();
        for (int k = 0; k < 10; k++) if (made[k]) {
            dev_->CreatePixelShader(made[k]->GetBufferPointer(), made[k]->GetBufferSize(), nullptr, (ID3D11PixelShader**)&kindPs_[k]);
            made[k]->Release();
        }
    }
    {   // the same with a room behind the glass
        ID3DBlob* made[4] = {}; std::vector<std::thread> t;
        for (int k = 0; k < 4; k++) t.emplace_back([&, k] { Compile((std::string("#define ROOM 1\n#define SOLID 0\n#define KIND ") + char(k < 3 ? '0' + k : '0') + "\n" + kHlsl).c_str(), k < 3 ? "ps" : "vs", k < 3 ? "ps_5_0" : "vs_5_0", &made[k]); });
        for (auto& x : t) x.join();
        for (int k = 0; k < 3; k++) if (made[k]) { dev_->CreatePixelShader(made[k]->GetBufferPointer(), made[k]->GetBufferSize(), nullptr, (ID3D11PixelShader**)&roomPs_[k]); made[k]->Release(); }
        if (made[3]) {
            std::vector<D3D11_INPUT_ELEMENT_DESC> rl(il, il + sizeof il / sizeof il[0]);
            rl.push_back({"TANGENT", 1, DXGI_FORMAT_R8G8B8A8_SNORM, 2, 0, D3D11_INPUT_PER_VERTEX_DATA, 0}); rl.push_back({"COLOR", 3, DXGI_FORMAT_R8G8B8A8_UNORM, 2, 4, D3D11_INPUT_PER_VERTEX_DATA, 0}); rl.push_back({"TEXCOORD", 9, DXGI_FORMAT_R32G32_FLOAT, 2, 8, D3D11_INPUT_PER_VERTEX_DATA, 0});
            dev_->CreateVertexShader(made[3]->GetBufferPointer(), made[3]->GetBufferSize(), nullptr, (ID3D11VertexShader**)&roomVs_); dev_->CreateInputLayout(rl.data(), (UINT)rl.size(), made[3]->GetBufferPointer(), made[3]->GetBufferSize(), (ID3D11InputLayout**)&roomLayout_); made[3]->Release();
        }
    }
    if (Compile((std::string(kHlsl) + kFoliageHlsl).c_str(), "psf", "ps_4_1", &psb)) {
        dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&foliagePs_);
        psb->Release();
    }
    if (Compile((std::string(kHlsl) + kSkyHlsl).c_str(), "skyvs", "vs_4_0", &vsb)) {
        dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&skyVs_);
        vsb->Release();
    }
    if (Compile((std::string(kHlsl) + kSkyHlsl).c_str(), "skyps", "ps_4_1", &psb)) {
        dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&skyPs_);
        psb->Release();
    }
    if (Compile("Texture2DMS<float> depth : register(t16); float main(float4 p : SV_Position) : SV_Target { return depth.Load(int2(p.xy), 0); }", "main", "ps_4_1", &psb)) {
        dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&rtDepthPs_);
        psb->Release();
    }
    if (Compile((std::string(kHlsl) + kSkyHlsl).c_str(), "mps", "ps_4_1", &psb)) {
        dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&meterPs_);
        psb->Release();
    }
    if (Compile((std::string(kHlsl) + kCableHlsl).c_str(), "cvs", "vs_4_0", &vsb)) {
        dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&cableVs_);
        vsb->Release();
    }
    if (Compile((std::string(kHlsl) + kCableHlsl).c_str(), "cps", "ps_4_1", &psb)) {
        dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&cablePs_);
        psb->Release();
    }
    if (Compile((std::string(kHlsl) + kImposterHlsl).c_str(), "ivs", "vs_4_1", &vsb)) {
        dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&imposterVs_);
        vsb->Release();
    }
    if (Compile((std::string(kHlsl) + kImposterHlsl).c_str(), "ips", "ps_4_1", &psb)) {
        dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&imposterPs_);
        psb->Release();
    }
    if (samples_ > 1) {
        std::string ws = std::string(kHlsl) + kWaterHlsl;
        if (Compile(ws.c_str(), "wps", "ps_4_1", &psb)) {
            dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&waterPs_);
            psb->Release();
        }
        if (Compile((ws + kFlowHlsl).c_str(), "fps", "ps_4_1", &psb)) {
            dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&flowPs_);
            psb->Release();
        }
        if (Compile((ws + kParticleHlsl).c_str(), "pps", "ps_5_0", &psb)) { dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&partPs_); psb->Release(); }
        if (Compile((ws + kParticleHlsl).c_str(), "pvs", "vs_5_0", &psb)) { dev_->CreateVertexShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&partVs_); psb->Release(); }
        if (Compile((std::string(kHlsl) + kRainHlsl).c_str(), "rps", "ps_5_0", &psb)) { dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&rainPs_); psb->Release(); }
        if (Compile((std::string(kHlsl) + kRainHlsl).c_str(), "rvs", "vs_5_0", &psb)) { dev_->CreateVertexShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&rainVs_); psb->Release(); }
        const std::string fs = std::string(kHlsl) + kFarHlsl;
        if (Compile(fs.c_str(), "farvs", "vs_5_0", &psb)) { dev_->CreateVertexShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&farVs_); psb->Release(); }
        if (Compile(fs.c_str(), "farps", "ps_5_0", &psb)) { dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&farPs_); psb->Release(); }
        if (Compile(fs.c_str(), "winvs", "vs_5_0", &psb)) { dev_->CreateVertexShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&winVs_); psb->Release(); }
        if (Compile(fs.c_str(), "winps", "ps_5_0", &psb)) { dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&winPs_); psb->Release(); }
        if (Compile(fs.c_str(), "farjoin", "ps_5_0", &psb)) { dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&farJoinPs_); psb->Release(); }
        if (Compile((std::string(kHlsl) + kRoofHlsl).c_str(), "roofvs", "vs_4_0", &psb)) { dev_->CreateVertexShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&roofVs_); psb->Release(); }
        if (Compile((ws + kFlowHlsl).c_str(), "fvs", "vs_4_0", &psb)) {
            dev_->CreateVertexShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&flowVs_);
            psb->Release();
        }
    }
    if (!Compile(kLineHlsl, "vs", "vs_4_0", &vsb) || !Compile(kLineHlsl, "ps", "ps_4_0", &psb)) return false;
    dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, (ID3D11VertexShader**)&lineVs_);
    dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, (ID3D11PixelShader**)&linePs_);
    D3D11_INPUT_ELEMENT_DESC ll[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    dev_->CreateInputLayout(ll, 2, vsb->GetBufferPointer(), vsb->GetBufferSize(), (ID3D11InputLayout**)&lineLayout_);
    vsb->Release(); psb->Release();
    {   // sea quad: 60 km square around the origin, moved under the camera by its instance row
        const float R = 30000.0f;
        float v[4][kVF] = {{-R, -R, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0}, {R, -R, 0, 0, 0, 1, 1, 0, 0, 0, 1, 0}, {R, R, 0, 0, 0, 1, 1, 1, 0, 0, 1, 1}, {-R, R, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1}};
        uint32_t ix[6] = {0, 1, 2, 0, 2, 3};
        D3D11_BUFFER_DESC bd = {}; D3D11_SUBRESOURCE_DATA sd = {};
        bd.ByteWidth = sizeof(v); bd.Usage = D3D11_USAGE_IMMUTABLE; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; sd.pSysMem = v;
        dev_->CreateBuffer(&bd, &sd, (ID3D11Buffer**)&waterVb_);
        bd.ByteWidth = sizeof(ix); bd.BindFlags = D3D11_BIND_INDEX_BUFFER; sd.pSysMem = ix;
        dev_->CreateBuffer(&bd, &sd, (ID3D11Buffer**)&waterIb_);
        bd = {}; bd.ByteWidth = sizeof(Inst); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&waterInst_);
    }

    D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = sizeof(CB); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&cb_);
    bd.ByteWidth=32;
    dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&projectLightCb_);
    bd.ByteWidth = sizeof(Sky::Consts);
    dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&skyCb_);
    bd.ByteWidth = sizeof(LineVert) * kLineCap; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&lineVb_);

    D3D11_RASTERIZER_DESC rd = {}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE; rd.MultisampleEnable = TRUE;
    dev_->CreateRasterizerState(&rd, (ID3D11RasterizerState**)&rsSolid_);
    rd.FillMode = D3D11_FILL_WIREFRAME; rd.AntialiasedLineEnable = TRUE;
    dev_->CreateRasterizerState(&rd, (ID3D11RasterizerState**)&rsWire_);
    D3D11_DEPTH_STENCIL_DESC dd = {}; dd.DepthEnable = TRUE; dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    dev_->CreateDepthStencilState(&dd, (ID3D11DepthStencilState**)&dsState_);
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dev_->CreateDepthStencilState(&dd, (ID3D11DepthStencilState**)&dsLine_);
    { D3D11_DEPTH_STENCIL_DESC no = dd; no.DepthEnable = FALSE; dev_->CreateDepthStencilState(&no, (ID3D11DepthStencilState**)&dsOff_); }
    rd.FillMode = D3D11_FILL_SOLID; rd.AntialiasedLineEnable = FALSE;
    rd.DepthBias = 64; rd.SlopeScaledDepthBias = 2.0f; rd.DepthBiasClamp = 0;      // reversed Z: + pulls toward the camera
    dev_->CreateRasterizerState(&rd, (ID3D11RasterizerState**)&rsDecal_);
    D3D11_BLEND_DESC bl = {};
    bl.RenderTarget[0].BlendEnable = TRUE;
    bl.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA; bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA; bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE; bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dev_->CreateBlendState(&bl, (ID3D11BlendState**)&blendAlpha_);
    {   // glass: what is behind it keeps its corners (ao.cpp), its own light has none
        D3D11_BLEND_DESC g = bl; g.IndependentBlendEnable = TRUE; g.RenderTarget[1] = g.RenderTarget[2] = g.RenderTarget[3] = bl.RenderTarget[0];
        g.RenderTarget[2].SrcBlend = D3D11_BLEND_ZERO; g.RenderTarget[3].RenderTargetWriteMask = 0; dev_->CreateBlendState(&g, (ID3D11BlendState**)&blendGlass_);
    }
    bl.RenderTarget[0].SrcBlend = D3D11_BLEND_DEST_COLOR; bl.RenderTarget[0].DestBlend = D3D11_BLEND_SRC_COLOR;       // 2 x source x picture
    bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    dev_->CreateBlendState(&bl, (ID3D11BlendState**)&blendRelief_);
    bl = {}; bl.AlphaToCoverageEnable = TRUE;             // sign lettering: smooth edges without sorting
    bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    dev_->CreateBlendState(&bl, (ID3D11BlendState**)&blendCover_);
    D3D11_SAMPLER_DESC sd = {}; sd.Filter = D3D11_FILTER_ANISOTROPIC; sd.MaxAnisotropy = 8;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; sd.MaxLOD = D3D11_FLOAT32_MAX;
    dev_->CreateSamplerState(&sd, (ID3D11SamplerState**)&sampler_);
    return true;
}

// 256 x 256 smooth noise that repeats: four octaves of value noise (the game makes its own at run time)
void WorldView::MakeDetailNoise() {
    const int N = 256;
    std::vector<uint8_t> px(N * N);
    auto h = [](int x, int y, int o) { uint32_t v = (uint32_t)(x * 374761393 + y * 668265263 + o * 974711); v = (v ^ (v >> 13)) * 1274126177u; return ((v ^ (v >> 16)) & 0xFFFF) / 65535.0f; };
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        float sum = 0, amp = 0.5f;
        for (int o = 0; o < 4; o++, amp *= 0.5f) {
            int c = 16 << o; float fx = x * c / (float)N, fy = y * c / (float)N;
            int ix = (int)fx, iy = (int)fy; fx -= ix; fy -= iy; fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
            float a = h(ix, iy, o), b = h((ix + 1) % c, iy, o), d = h(ix, (iy + 1) % c, o), e = h((ix + 1) % c, (iy + 1) % c, o);
            sum += amp * ((a + (b - a) * fx) * (1 - fy) + (d + (e - d) * fx) * fy);
        }
        px[y * N + x] = (uint8_t)std::clamp(sum / 0.9375f * 255, 0.0f, 255.0f);
    }
    std::vector<std::vector<uint8_t>> mips{px};             // smaller ones, so that it fades out instead of sparkling
    for (int n = N / 2; n; n /= 2) {
        auto& a = mips.back(); std::vector<uint8_t> b(n * n);
        for (int y = 0; y < n; y++) for (int x = 0; x < n; x++)
            b[y * n + x] = (uint8_t)((a[y * 2 * n * 2 + x * 2] + a[y * 2 * n * 2 + x * 2 + 1] + a[(y * 2 + 1) * n * 2 + x * 2] + a[(y * 2 + 1) * n * 2 + x * 2 + 1] + 2) / 4);
        mips.push_back(std::move(b));
    }
    D3D11_TEXTURE2D_DESC td = {}; td.Width = td.Height = N; td.MipLevels = (UINT)mips.size(); td.ArraySize = 1; td.Format = DXGI_FORMAT_R8_UNORM;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::vector<D3D11_SUBRESOURCE_DATA> sd;
    for (size_t k = 0; k < mips.size(); k++) sd.push_back({mips[k].data(), (UINT)(N >> k), 0});
    ID3D11Texture2D* t = nullptr;
    if (FAILED(dev_->CreateTexture2D(&td, sd.data(), &t))) return;
    dev_->CreateShaderResourceView(t, nullptr, (ID3D11ShaderResourceView**)&detailNoise_);
    t->Release();
}

static struct { std::vector<uint8_t> data; std::vector<uint32_t> levels; int w = 0, h = 0, dxgi = 0; } gNoise[3];

void WorldView::SetNoise(int which, const uint8_t* data, const std::vector<uint32_t>& levels, int width, int height, int dxgi) {
    if (which < 0 || which > 2 || gNoise[which].w) return;
    size_t len = 0; for (uint32_t l : levels) len += l;
    auto& n = gNoise[which]; n.data.assign(data, data + len); n.levels = levels; n.w = width; n.h = height; n.dxgi = dxgi;
}

// seconds the flowing water has run; TTPF_TIME holds it still (testing aid)
static float FlowTime() {
    static const char* fixed = getenv("TTPF_TIME");
    return fixed ? (float)atof(fixed) : (float)fmod(ImGui::GetTime(), 3600);
}

// the batches of `particles`: their buffer, textures and constants. Depth, picture and light are bound already
void WorldView::DrawParticles(int& draws) {
    ID3D11DeviceContext* ctx = ctx_; const size_t n = particles.sprites.size(); struct K { uint32_t first; float lies, normal, bends, move[4], tile[4]; };
    if (n > partCap_) {
        if (partSrv_) ((ID3D11ShaderResourceView*)partSrv_)->Release(); if (partBuf_) ((ID3D11Buffer*)partBuf_)->Release(); partSrv_ = partBuf_ = nullptr; partCap_ = 0; const size_t cap = std::max<size_t>(n * 3 / 2, 4096);
        D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = (UINT)(cap * sizeof(effects::Sprite)); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = sizeof(effects::Sprite);
        if (FAILED(dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&partBuf_)) || FAILED(dev_->CreateShaderResourceView((ID3D11Buffer*)partBuf_, nullptr, (ID3D11ShaderResourceView**)&partSrv_))) return;
        partCap_ = cap;
    }
    if (!partCb_) { D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = sizeof(K); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; if (FAILED(dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&partCb_))) return; }
    D3D11_MAPPED_SUBRESOURCE mp; if (FAILED(ctx->Map((ID3D11Buffer*)partBuf_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) return;
    memcpy(mp.pData, particles.sprites.data(), n * sizeof(effects::Sprite)); ctx->Unmap((ID3D11Buffer*)partBuf_, 0);
    ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); const float bf[4] = {};
    ctx->VSSetShader((ID3D11VertexShader*)partVs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)partPs_, nullptr, 0); ctx->OMSetBlendState((ID3D11BlendState*)blendAlpha_, bf, 0xffffffff);
    ctx->VSSetShaderResources(40, 1, (ID3D11ShaderResourceView**)&partSrv_); ctx->PSSetShaderResources(40, 1, (ID3D11ShaderResourceView**)&partSrv_);
    ctx->VSSetConstantBuffers(1, 1, (ID3D11Buffer**)&partCb_); ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&partCb_); ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
    for (auto& b : particles.batches) {
        const effects::Look& l = *b.look; atlas::SetPriority(5, 1024); ID3D11ShaderResourceView* mask = atlas::Get(l.mask); if (l.normal) atlas::AsNormal(l.normal); ID3D11ShaderResourceView* nm = l.normal ? atlas::Get(l.normal) : nullptr;
        ID3D11ShaderResourceView* bend[2] = {l.edge ? atlas::Get(l.edge) : nullptr, l.distortion ? atlas::Get(l.distortion) : nullptr}; if (!mask) continue;
        K k = {b.first, l.lies ? 1.0f : 0.0f, nm ? 1.0f : 0.0f, bend[0] && bend[1] ? 1.0f : 0.0f}; memcpy(k.move, l.move, 16); memcpy(k.tile, l.tile, 16);
        if (FAILED(ctx->Map((ID3D11Buffer*)partCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) break; memcpy(mp.pData, &k, sizeof k); ctx->Unmap((ID3D11Buffer*)partCb_, 0);
        ctx->PSSetShaderResources(0, 1, &mask); ctx->PSSetShaderResources(2, 2, bend); ctx->PSSetShaderResources(4, 1, &nm);
        ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)(l.lies ? dsOff_ : dsLine_), 0); ctx->Draw(b.count * 6, 0); draws++;
    }
    ID3D11ShaderResourceView* off = nullptr; ctx->VSSetShaderResources(40, 1, &off); ctx->PSSetShaderResources(40, 1, &off);
    ctx->OMSetBlendState(nullptr, bf, 0xffffffff); ctx->IASetInputLayout((ID3D11InputLayout*)layout_); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
}

// what is over the ground near the camera, seen from above: every part that lets no rain through
void WorldView::DrawRoofs(const std::vector<int>& above) {
    ID3D11DeviceContext* ctx = ctx_; struct K { float from[4], z[4]; }; const UINT N = kRoof;
    if (!roofRead_) {
        for (int k = 0; k < 2; k++) {
            D3D11_TEXTURE2D_DESC d = {}; d.Width = d.Height = N; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R32_TYPELESS; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_DEPTH_STENCIL; if (FAILED(dev_->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&roofTex_[k]))) return;
            D3D11_DEPTH_STENCIL_VIEW_DESC v = {}; v.Format = DXGI_FORMAT_D32_FLOAT; v.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D; if (!k) dev_->CreateDepthStencilView((ID3D11Texture2D*)roofTex_[0], &v, (ID3D11DepthStencilView**)&roofDsv_[0]);
            if (!k) { REL(ID3D11Texture2D, roofTex_[1]); D3D11_TEXTURE2D_DESC h = d; h.Format = DXGI_FORMAT_R32_FLOAT; h.BindFlags = D3D11_BIND_SHADER_RESOURCE; if (FAILED(dev_->CreateTexture2D(&h, nullptr, (ID3D11Texture2D**)&roofTex_[1])) || FAILED(dev_->CreateShaderResourceView((ID3D11Texture2D*)roofTex_[1], nullptr, (ID3D11ShaderResourceView**)&roofSrv_[1]))) return; break; }
        }
        D3D11_TEXTURE2D_DESC d = {}; d.Width = d.Height = N; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R32_TYPELESS; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; if (FAILED(dev_->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&roofRead_))) return;
        D3D11_BUFFER_DESC b = {}; b.ByteWidth = sizeof(K); b.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev_->CreateBuffer(&b, nullptr, (ID3D11Buffer**)&roofCb_);
    }
    if (!roofDsv_[0] || !roofCb_ || !roofVs_) return;
    static std::vector<std::pair<int, int>> list; list.clear(); for (int i : above) { const int m = ModelOf(i); if (models_[m].state == WorldModel::Loaded) list.push_back({m, i}); } if (list.empty()) return; std::sort(list.begin(), list.end());
    if ((int)list.size() > roofInstCap_) { REL(ID3D11Buffer, roofInst_); roofInstCap_ = (int)list.size() * 3 / 2; D3D11_BUFFER_DESC b = {}; b.ByteWidth = (UINT)(roofInstCap_ * sizeof(Inst)); b.Usage = D3D11_USAGE_DYNAMIC; b.BindFlags = D3D11_BIND_VERTEX_BUFFER; b.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; if (FAILED(dev_->CreateBuffer(&b, nullptr, (ID3D11Buffer**)&roofInst_))) { roofInstCap_ = 0; return; } }
    D3D11_MAPPED_SUBRESOURCE mp; if (FAILED(ctx->Map((ID3D11Buffer*)roofInst_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) return; { Inst* o = (Inst*)mp.pData; for (auto [m, i] : list) { float t[12]; MatrixOf(i, t); memcpy(o->r, t, 48); o->fade = 0; o->tint = 0; o++; } } ctx->Unmap((ID3D11Buffer*)roofInst_, 0);
    const float step = kRoofSize / 16; roofNew_[0] = floorf(cam[0] / step + 0.5f) * step - kRoofSize / 2; roofNew_[1] = floorf(cam[1] / step + 0.5f) * step - kRoofSize / 2; roofLowNew_ = cam[2] - 150;
    K c = {{roofNew_[0], roofNew_[1], 2 / kRoofSize, 0}, {roofLowNew_, 1.0f / 400, 0, 0}}; ctx->UpdateSubresource((ID3D11Buffer*)roofCb_, 0, nullptr, &c, 0, 0);
    D3D11_VIEWPORT v = {0, 0, (float)N, (float)N, 0, 1}; ctx->RSSetViewports(1, &v); ctx->ClearDepthStencilView((ID3D11DepthStencilView*)roofDsv_[0], D3D11_CLEAR_DEPTH, 0, 0); ctx->OMSetRenderTargets(0, nullptr, (ID3D11DepthStencilView*)roofDsv_[0]);
    ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0); ctx->RSSetState((ID3D11RasterizerState*)rsSolid_); ctx->IASetInputLayout((ID3D11InputLayout*)layout_); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader((ID3D11VertexShader*)roofVs_, nullptr, 0); ctx->PSSetShader(nullptr, nullptr, 0); ctx->VSSetConstantBuffers(2, 1, (ID3D11Buffer**)&roofCb_);
    for (size_t k = 0, e; k < list.size(); k = e) {
        for (e = k; e < list.size() && list[e].first == list[k].first; e++) {} WorldModel& m = models_[list[k].first]; if (!m.vb || !m.ib) continue;
        ID3D11Buffer* bufs[2] = {(ID3D11Buffer*)m.vb, (ID3D11Buffer*)roofInst_}; UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {0, 0}; ctx->IASetVertexBuffers(0, 2, bufs, strides, offs); ctx->IASetIndexBuffer((ID3D11Buffer*)m.ib, DXGI_FORMAT_R32_UINT, 0);
        for (auto& s : m.subs) if (!s.level && !s.cable && !s.water && !s.flow && !s.imposter && !s.fade && !s.adecal && !s.valpha && !s.sdf && !s.hidden && !s.glowMap && s.one[13] == 0) ctx->DrawIndexedInstanced(s.count, (UINT)(e - k), s.first, 0, (UINT)k);
    }
    ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->CopyResource((ID3D11Texture2D*)roofRead_, (ID3D11Texture2D*)roofTex_[0]); roofAsked_ = true;
}

// the picture of heights, a frame or two later: for the drops here, and for the shader
void WorldView::ReadRoofs() {
    if (!roofAsked_) return; D3D11_MAPPED_SUBRESOURCE mp; if (ctx_->Map((ID3D11Texture2D*)roofRead_, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mp) != S_OK) return;
    roofZ_.resize((size_t)kRoof * kRoof); for (int y = 0; y < kRoof; y++) { const float* s = (const float*)((const char*)mp.pData + (size_t)y * mp.RowPitch); float* o = &roofZ_[(size_t)y * kRoof]; for (int x = 0; x < kRoof; x++) o[x] = s[x] > 0 ? roofLowNew_ + s[x] * 400 : -1e6f; }
    ctx_->Unmap((ID3D11Texture2D*)roofRead_, 0); roofAsked_ = false; roofAt_[0] = roofNew_[0]; roofAt_[1] = roofNew_[1]; ctx_->UpdateSubresource((ID3D11Texture2D*)roofTex_[1], 0, nullptr, roofZ_.data(), kRoof * 4, 0);
}

void WorldView::DrawRain(int& draws) {
    ID3D11DeviceContext* ctx = ctx_; size_t n = 0; for (auto& i : rain.items) n += i.size(); if (!n || !rainVs_ || !rainPs_) return;
    if (n > rainCap_) {
        REL(ID3D11ShaderResourceView, rainSrv_); REL(ID3D11Buffer, rainBuf_); rainCap_ = 0; const size_t cap = std::max<size_t>(n * 3 / 2, 24576);
        D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = (UINT)(cap * sizeof(Rain::Item)); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = sizeof(Rain::Item);
        if (FAILED(dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&rainBuf_)) || FAILED(dev_->CreateShaderResourceView((ID3D11Buffer*)rainBuf_, nullptr, (ID3D11ShaderResourceView**)&rainSrv_))) return; rainCap_ = cap;
    }
    if (!rainCb_) { D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = 16; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; if (FAILED(dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&rainCb_))) return; }
    D3D11_MAPPED_SUBRESOURCE mp; if (FAILED(ctx->Map((ID3D11Buffer*)rainBuf_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) return; { char* o = (char*)mp.pData; for (auto& i : rain.items) { memcpy(o, i.data(), i.size() * sizeof(Rain::Item)); o += i.size() * sizeof(Rain::Item); } } ctx->Unmap((ID3D11Buffer*)rainBuf_, 0);
    ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); const float bf[4] = {};
    ctx->VSSetShader((ID3D11VertexShader*)rainVs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)rainPs_, nullptr, 0); ctx->OMSetBlendState((ID3D11BlendState*)blendAlpha_, bf, 0xffffffff); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0); ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
    ctx->VSSetShaderResources(40, 1, (ID3D11ShaderResourceView**)&rainSrv_); ctx->VSSetConstantBuffers(1, 1, (ID3D11Buffer**)&rainCb_); ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&rainCb_); ctx->VSSetConstantBuffers(4, 1, (ID3D11Buffer**)&skyCb_); ctx->VSSetConstantBuffers(6, 1, (ID3D11Buffer**)&gradeCb_);
    uint32_t first = 0;
    for (int k = 0; k < Rain::kKinds; k++) {
        const uint32_t many = (uint32_t)rain.items[k].size(); atlas::SetPriority(5, 1024); ID3D11ShaderResourceView* t = atlas::Get(Rain::kTexture[k]);
        if (many && t) { const uint32_t c[4] = {first, k > 0, 4, k ? 4u : 2u}; ctx->UpdateSubresource((ID3D11Buffer*)rainCb_, 0, nullptr, c, 0, 0); ctx->PSSetShaderResources(0, 1, &t); ctx->Draw(many * 6, 0); draws++; }
        first += many;
    }
    ID3D11ShaderResourceView* off = nullptr; ctx->VSSetShaderResources(40, 1, &off);
    ctx->OMSetBlendState(nullptr, bf, 0xffffffff); ctx->IASetInputLayout((ID3D11InputLayout*)layout_); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
}

void WorldView::DropFarLamps() {
    if (farSrv_) ((ID3D11ShaderResourceView*)farSrv_)->Release(); if (farBuf_) ((ID3D11Buffer*)farBuf_)->Release(); farSrv_ = farBuf_ = nullptr; farCount_ = farStart_ = farLate_ = 0;
}
void WorldView::SetFarLamps(const void* data, size_t n, size_t stride, size_t start, size_t late) {
    if (!n || !dev_ || farSrv_) return;
    D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = (UINT)(n * stride); bd.Usage = D3D11_USAGE_IMMUTABLE; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE; bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = (UINT)stride; D3D11_SUBRESOURCE_DATA sd = {data};
    if (SUCCEEDED(dev_->CreateBuffer(&bd, &sd, (ID3D11Buffer**)&farBuf_)) && SUCCEEDED(dev_->CreateShaderResourceView((ID3D11Buffer*)farBuf_, nullptr, (ID3D11ShaderResourceView**)&farSrv_))) { farCount_ = n; farStart_ = start; farLate_ = late; }
}

static float HalfOf(uint16_t h) { const int e = h >> 10 & 31, m = h & 1023; const float v = e ? ldexpf(1 + m / 1024.0f, e - 15) : ldexpf((float)m, -24); return h >> 15 ? -v : v; }
void WorldView::SetWindows(world_index::Windows&& w) {
    if (w.list.empty() || w.groups.empty() || !dev_ || !winGroups_.empty()) return; struct G { float mid[3]; uint32_t seed; float reach[6]; int32_t type; float pad; }; std::vector<G> gs; static_assert(sizeof(world_index::Window) == 32);
    const int types = std::max((int)w.types.size() - 1, 0);         // one more: always on
    for (auto& g : w.groups) {
        G r = {}; memcpy(r.mid, g.mid, 12); memcpy(r.reach, g.reach, 24); r.seed = g.seed; r.type = g.type >= 0 && g.type < types && w.types[g.type + 1] > w.types[g.type] ? g.type : types; gs.push_back(r);
        WinGroup c = {}; float d = 0; for (int a = 0; a < 3; a++) { c.at[a] = (g.lo[a] + g.hi[a]) / 2; const float h = (g.hi[a] - g.lo[a]) / 2; d += h * h; c.mid[a] = g.mid[a]; } c.r = sqrtf(d) + 5; c.reach = g.reach[2]; c.first = g.first; c.count = g.count; winGroups_.push_back(c);
    }
    auto make = [&](int k, const void* data, size_t n, UINT stride, bool still) {
        D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = (UINT)(n * stride); bd.Usage = still ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE; bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = stride; D3D11_SUBRESOURCE_DATA sd = {data, 0, 0};
        if (SUCCEEDED(dev_->CreateBuffer(&bd, data ? &sd : nullptr, (ID3D11Buffer**)&winBuf_[k]))) dev_->CreateShaderResourceView((ID3D11Buffer*)winBuf_[k], nullptr, (ID3D11ShaderResourceView**)&winSrv_[k]);
    };
    make(0, w.list.data(), w.list.size(), sizeof(world_index::Window), true); make(1, gs.data(), gs.size(), sizeof(G), true); make(2, nullptr, types + 1, sizeof(WinState), false);
    // which windows are near a point, for the rooms: cells of 4 m, by a number made of their place
    const uint32_t kMask = 0xfffff; std::vector<uint32_t> heads(kMask + 2), items; std::vector<std::pair<uint32_t, uint32_t>> in; in.reserve(w.list.size() * 3);
    for (uint32_t i = 0; i < w.list.size(); i++) {
        const auto& q = w.list[i]; int lo[3], hi[3]; for (int a = 0; a < 3; a++) { const float x = HalfOf(q.edge[a]), y = HalfOf(q.edge[3 + a]), l = q.pos[a] - std::max(x, 0.0f) - std::max(y, 0.0f) - 0.5f, h = q.pos[a] - std::min(x, 0.0f) - std::min(y, 0.0f) + 0.5f; lo[a] = (int)floorf(l / 4); hi[a] = std::min((int)floorf(h / 4), lo[a] + 12); }
        for (int x = lo[0]; x <= hi[0]; x++) for (int y = lo[1]; y <= hi[1]; y++) for (int z = lo[2]; z <= hi[2]; z++) { const uint32_t h = ((uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u) & kMask; in.push_back({h, i}); heads[h + 1]++; }
    }
    for (uint32_t h = 0; h <= kMask; h++) heads[h + 1] += heads[h];
    items.resize(in.size()); { std::vector<uint32_t> at(heads.begin(), heads.end() - 1); for (auto& [h, i] : in) items[at[h]++] = i; }
    make(3, heads.data(), heads.size(), 4, true); make(4, items.data(), items.size(), 4, true);
    winTypes_ = std::move(w.types); if (winTypes_.empty()) winTypes_.push_back(0); for (auto& s : w.states) { winStates_.push_back({s.light, 0, (int32_t)s.minute * 60, s.spread * 60, s.rgb, 0}); }
}

// What the windows show at this hour, for the rooms behind them and for those seen from far; false: no windows are known
bool WorldView::PrepareWindows(int H) {
    ID3D11DeviceContext* ctx = ctx_; for (void* p : winSrv_) if (!p) return false;
    // what each kind of light does now, and did before
    const int32_t clock = (int32_t)(fmodf(hour + 24, 24.0f) * 3600); std::vector<WinState> now;
    for (size_t t = 0; t + 1 < winTypes_.size(); t++) {
        const int a = (int)winTypes_[t], n = (int)winTypes_[t + 1] - a; WinState r = {1, 1, 0, 0, 0, 0};
        if (n > 0) { int k = -1; for (int i = 0; i < n; i++) if (winStates_[a + i].from <= clock) k = i; const bool wrap = k < 0; if (wrap) k = n - 1; r = winStates_[a + k]; const WinState& p = winStates_[a + (k + n - 1) % n]; r.before = p.now; r.rgbBefore = p.rgb; if (wrap) r.from -= 86400; }
        now.push_back(r);
    }
    now.push_back({1, 1, 0, 0, 0, 0}); if (now.size() != winNow_.size() || memcmp(now.data(), winNow_.data(), now.size() * sizeof(WinState))) { winNow_ = std::move(now); ctx->UpdateSubresource((ID3D11Buffer*)winBuf_[2], 0, nullptr, winNow_.data(), 0, 0); }
    // the 64 colours a window may have, out of the program; visualsettings.dat: windowemissives.additiveQuadIntensityMultiplier, crossfadeLength, streamingExtents
    static const uint8_t kColours[64][3] = {{93, 127, 254}, {93, 127, 254}, {202, 219, 252}, {232, 240, 255}, {255, 249, 232}, {255, 220, 183}, {255, 180, 99}, {255, 151, 39}, {255, 102, 9}, {246, 251, 173}, {239, 249, 86}, {219, 255, 189}, {172, 255, 105}, {154, 255, 218}, {39, 255, 176}, {39, 255, 125}, {50, 68, 135}, {80, 98, 135}, {108, 117, 134}, {124, 128, 136}, {136, 133, 124}, {136, 117, 98}, {136, 96, 53}, {136, 81, 21}, {136, 54, 5}, {131, 134, 92}, {127, 133, 46}, {117, 136, 101}, {92, 136, 56}, {82, 136, 116}, {21, 136, 94}, {21, 136, 67}, {26, 35, 70}, {42, 51, 70}, {56, 61, 70}, {65, 67, 71}, {71, 69, 65}, {71, 61, 51}, {71, 50, 28}, {71, 42, 11}, {71, 28, 3}, {68, 70, 48}, {66, 69, 24}, {61, 71, 53}, {48, 71, 29}, {43, 71, 61}, {11, 71, 49}, {11, 71, 35}, {11, 71, 35}, {24, 29, 39}, {31, 34, 39}, {36, 38, 40}, {40, 39, 36}, {40, 34, 29}, {40, 28, 16}, {40, 24, 6}, {40, 16, 2}, {38, 39, 27}, {37, 39, 13}, {34, 40, 30}, {27, 40, 16}, {24, 40, 34}, {6, 40, 27}, {6, 40, 20}};
    static const bool only = [] { const char* v = getenv("TTPF_WINDOWS"); return !v || *v != '1'; }();      // nearer than that the rooms are drawn (1: testing aid, everywhere)
    static const float kLoose = getenv("TTPF_LOOSE") ? (float)atof(getenv("TTPF_LOOSE")) : 1;      // the light of a room no window is known for
    struct K { float k[4], fade[4]; uint32_t pal[64]; } k = {{(float)clock, 5, 2 * tanf(kFov / 2) / H, only ? 1.f : 0.f}, {100, 8000, kLoose, 0.25f}, {}}; for (int i = 0; i < 64; i++) k.pal[i] = kColours[i][0] | kColours[i][1] << 8 | kColours[i][2] << 16;
    if (!winCb_) { D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = sizeof k; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; if (FAILED(dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&winCb_))) return false; }
    ctx->UpdateSubresource((ID3D11Buffer*)winCb_, 0, nullptr, &k, 0, 0);
    ctx->PSSetConstantBuffers(9, 1, (ID3D11Buffer**)&winCb_); ctx->PSSetShaderResources(40, 5, (ID3D11ShaderResourceView**)winSrv_); return true;
}

// The lit windows of far buildings, into the picture of the far lamps
int WorldView::DrawWindows(int H, const float planes[6][4], const float eye[3]) {
    ID3D11DeviceContext* ctx = ctx_; ID3D11ShaderResourceView* rooms = clouds.farPicture(4); if (winGroups_.empty() || !winVs_ || !winPs_ || !rooms || !PrepareWindows(H)) return 0;
    static const bool only = [] { const char* v = getenv("TTPF_WINDOWS"); return !v || *v != '1'; }();      // nearer than that the rooms are drawn (1: testing aid, everywhere)
    ctx->VSSetShader((ID3D11VertexShader*)winVs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)winPs_, nullptr, 0); ctx->VSSetShaderResources(40, 3, (ID3D11ShaderResourceView**)winSrv_); ctx->VSSetConstantBuffers(9, 1, (ID3D11Buffer**)&winCb_); ctx->PSSetShaderResources(0, 1, &rooms);
    uint32_t from = 0, to = 0; int draws = 0; auto flush = [&] { if (to > from) { ctx->Draw((to - from) * 6, from * 6); draws++; } from = to = 0; };
    for (auto& g : winGroups_) {
        if (Gone(g.script)) { flush(); continue; }
        const float d = sqrtf((g.mid[0] - eye[0]) * (g.mid[0] - eye[0]) + (g.mid[1] - eye[1]) * (g.mid[1] - eye[1]) + (g.mid[2] - eye[2]) * (g.mid[2] - eye[2])); if (d > 8000 || (only && d < g.reach - 100)) continue;
        bool in = true; for (int i = 0; i < 6 && in; i++) in = planes[i][0] * g.at[0] + planes[i][1] * g.at[1] + planes[i][2] * g.at[2] + planes[i][3] > -g.r; if (!in) continue;
        if (to > from && g.first >= to && g.first - to < 256) to = g.first + g.count; else { flush(); from = g.first; to = g.first + g.count; }       // a few unseen ones between cost less than one more call
    }
    flush(); ID3D11ShaderResourceView* off[3] = {}; ctx->VSSetShaderResources(40, 3, off); return draws;
}

// The lamps seen from far, over the finished scene and under the clouds. scene (t resolved copy) and depthSrv_ have to be up to date
void WorldView::DrawFarLamps(int W, int H, int hour, void* target, const float planes[6][4], const float eye[3]) {
    ID3D11DeviceContext* ctx = ctx_; ID3D11ShaderResourceView* pic[4]; for (int k = 0; k < 4; k++) if (!(pic[k] = clouds.farPicture(k))) return;
    if (!farSrv_ || !farVs_ || !farPs_ || !farJoinPs_) return;
    if (!farTex_ || farW_ != W || farH_ != H) {
        REL(ID3D11ShaderResourceView, farTexSrv_); REL(ID3D11RenderTargetView, farRtv_); REL(ID3D11Texture2D, farTex_); farW_ = W; farH_ = H;
        D3D11_TEXTURE2D_DESC t = {}; t.Width = W; t.Height = H; t.MipLevels = t.ArraySize = 1; t.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; t.SampleDesc.Count = 1; t.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev_->CreateTexture2D(&t, nullptr, (ID3D11Texture2D**)&farTex_))) return;
        dev_->CreateRenderTargetView((ID3D11Texture2D*)farTex_, nullptr, (ID3D11RenderTargetView**)&farRtv_); dev_->CreateShaderResourceView((ID3D11Texture2D*)farTex_, nullptr, (ID3D11ShaderResourceView**)&farTexSrv_);
    }
    if (!farAdd_) { D3D11_BLEND_DESC b = {}; auto& r = b.RenderTarget[0]; r.BlendEnable = TRUE; r.SrcBlend = r.DestBlend = r.SrcBlendAlpha = r.DestBlendAlpha = D3D11_BLEND_ONE; r.BlendOp = r.BlendOpAlpha = D3D11_BLEND_OP_ADD; r.RenderTargetWriteMask = 15; dev_->CreateBlendState(&b, (ID3D11BlendState**)&farAdd_); }
    // visualsettings.dat: lodlight.distant.*.fadeNear, fadeFar, range; distantlights.lightScreenCoverage, lightWorldArea, transmittanceScale, twinkle*
    struct K { float from[4], slope[4], most[4], size[4], twinkle[4]; uint32_t hour; float time, pad[2]; } k = {{30, 37, 70, 0}, {1 / 7.0f, 1 / 63.0f, 1 / 80.0f, 0}, {3000, 6500, 10000, 0},
        {0.011111f * H / W, 0.011111f, H * 0.05f / tanf(kFov / 2), 0.0007f}, {fmodf(FlowTime() * 0.01953125f, 1.0f), 100, 100, 1 / 4900.0f}, (uint32_t)hour % 24, FlowTime(), {}};
    if (!farCb_) { D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = sizeof k; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; if (FAILED(dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&farCb_))) return; }
    ctx->UpdateSubresource((ID3D11Buffer*)farCb_, 0, nullptr, &k, 0, 0);
    const float black[4] = {}; ctx->ClearRenderTargetView((ID3D11RenderTargetView*)farRtv_, black); ctx->OMSetRenderTargets(1, (ID3D11RenderTargetView**)&farRtv_, nullptr);
    ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->RSSetState((ID3D11RasterizerState*)rsSolid_); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsOff_, 0); ctx->OMSetBlendState((ID3D11BlendState*)farAdd_, black, 0xffffffff);
    ctx->VSSetShader((ID3D11VertexShader*)farVs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)farPs_, nullptr, 0); ctx->VSSetShaderResources(40, 1, (ID3D11ShaderResourceView**)&farSrv_);
    ctx->VSSetConstantBuffers(1, 1, (ID3D11Buffer**)&farCb_); ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&farCb_); ctx->VSSetConstantBuffers(4, 1, (ID3D11Buffer**)&skyCb_); ctx->VSSetConstantBuffers(6, 1, (ID3D11Buffer**)&gradeCb_);
    ctx->PSSetShaderResources(0, 1, &pic[0]); ctx->PSSetShaderResources(2, 1, &pic[1]); ctx->VSSetShaderResources(1, 1, &pic[2]); ctx->VSSetShaderResources(3, 1, &pic[3]); ctx->VSSetSamplers(0, 1, (ID3D11SamplerState**)&sampler_); ctx->PSSetShaderResources(16, 1, (ID3D11ShaderResourceView**)&depthSrv_); ctx->Draw((UINT)(farCount_ - (scripts < 2 ? farLate_ : 0) - (scripts < 1 ? farStart_ : 0)) * 6, 0);
    static const bool kDark = [] { const char* v = getenv("TTPF_WINDOWS"); return v && *v == '0'; }();       // testing aid
    if (!kDark) DrawWindows(H, planes, eye);
    ID3D11ShaderResourceView* off[1] = {}; ctx->VSSetShaderResources(40, 1, off); ctx->VSSetShaderResources(1, 1, off); ctx->VSSetShaderResources(3, 1, off); ctx->PSSetShaderResources(16, 1, off); ctx->OMSetRenderTargets(1, (ID3D11RenderTargetView**)&target, nullptr);
    ctx->VSSetShader((ID3D11VertexShader*)skyVs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)farJoinPs_, nullptr, 0);
    ctx->PSSetShaderResources(0, 1, (ID3D11ShaderResourceView**)&farTexSrv_); ctx->Draw(3, 0);
    ctx->PSSetShaderResources(0, 1, off); ctx->IASetInputLayout((ID3D11InputLayout*)layout_); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
}

void WorldView::MakeNoise() {
    for (int k = 0; k < 3; k++) {
        auto& n = gNoise[k];
        if (noise_[k] || !n.w || n.levels.empty()) continue;
        D3D11_TEXTURE2D_DESC td = {}; td.Width = n.w; td.Height = n.h; td.MipLevels = (UINT)n.levels.size(); td.ArraySize = 1; td.Format = (DXGI_FORMAT)n.dxgi;
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const UINT block = n.dxgi == 71 || n.dxgi == 80 ? 8 : 16;       // BC1, BC4: 8 bytes per 4 x 4 pixels
        std::vector<D3D11_SUBRESOURCE_DATA> sd; const uint8_t* p = n.data.data();
        for (size_t l = 0; l < n.levels.size(); l++) { sd.push_back({p, (std::max(n.w >> l, 1) + 3) / 4 * block, 0}); p += n.levels[l]; }
        ID3D11Texture2D* t = nullptr;
        if (FAILED(dev_->CreateTexture2D(&td, sd.data(), &t))) continue;
        dev_->CreateShaderResourceView(t, nullptr, (ID3D11ShaderResourceView**)&noise_[k]);
        t->Release();
    }
}

void WorldView::SetWaterMap(const uint8_t* data, size_t size, int width, int height) {
    if (!dev_ || width <= 0 || height <= 0 || size < (size_t)width * height * 2 + 2 * 512 * 1056) return;
    for (int k = 0; k < 4; k++) {
        REL(ID3D11ShaderResourceView, waterMap_[k]);
        D3D11_TEXTURE2D_DESC d = {}; d.Width = k < 2 ? width : 512; d.Height = k < 2 ? height : 1056; d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_BC6H_UF16; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_IMMUTABLE; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd = {data, d.Width * 4, 0};
        data += (size_t)d.Width * d.Height;
        ID3D11Texture2D* t = nullptr;
        if (FAILED(dev_->CreateTexture2D(&d, &sd, &t))) return;
        dev_->CreateShaderResourceView(t, nullptr, (ID3D11ShaderResourceView**)&waterMap_[k]);
        t->Release();
    }
}

void WorldView::Release() {
    REL(ID3D11Texture2D, depthCopy_); REL(ID3D11ShaderResourceView, depthSrv_);
    REL(ID3D11ShaderResourceView, sceneSrv_); REL(ID3D11RenderTargetView, sceneRtv_); REL(ID3D11RenderTargetView, directResRtv_); REL(ID3D11ShaderResourceView, msaaSrv_); REL(ID3D11ShaderResourceView, directMsaaSrv_);
    REL(ID3D11Texture2D, msaaTex_); REL(ID3D11RenderTargetView, msaaRtv_); REL(ID3D11DepthStencilView, dsv_);
    REL(ID3D11Texture2D, directMsaa_); REL(ID3D11RenderTargetView, directRtv_);
    bloom.Release(); ao.Release(); REL(ID3D11RenderTargetView, outRtv_);
    for (int k = 0; k < 2; k++) { REL(ID3D11Texture2D, wideTex_[k]); REL(ID3D11RenderTargetView, wideRtv_[k]); REL(ID3D11ShaderResourceView, wideSrv_[k]); }
    if (srv_) { srv_->Release(); srv_ = nullptr; }
    REL(ID3D11RenderTargetView, rtDepthRtv_); REL(ID3D11ShaderResourceView, rtDepthSrv_);
    if (rtTargets_) { sceneTex_ = directRes_ = nullptr; rt::ReleaseTargets(); rtTargets_ = false; }   // owned by rt_shadow
    REL(ID3D11Texture2D, depthTex_); REL(ID3D11Texture2D, resolveTex_); REL(ID3D11Texture2D, sceneTex_);
    if (srv_) { srv_->Release(); srv_ = nullptr; }
    tw_ = th_ = 0;
}

void WorldView::Shutdown() {
    TickProjectUploads(true);
    Clear(); Release(); clouds.Release(true); rain.Clear();
    for (int k = 0; k < 2; k++) { REL(ID3D11DepthStencilView, roofDsv_[k]); REL(ID3D11ShaderResourceView, roofSrv_[k]); REL(ID3D11Texture2D, roofTex_[k]); }
    REL(ID3D11Texture2D, roofRead_); REL(ID3D11VertexShader, roofVs_); REL(ID3D11Buffer, roofCb_); REL(ID3D11Buffer, roofInst_); roofInstCap_ = 0; REL(ID3D11VertexShader, farVs_); REL(ID3D11PixelShader, farPs_); REL(ID3D11PixelShader, farJoinPs_); REL(ID3D11ShaderResourceView, farSrv_); REL(ID3D11Buffer, farBuf_); REL(ID3D11Buffer, farCb_); REL(ID3D11ShaderResourceView, farTexSrv_); REL(ID3D11RenderTargetView, farRtv_); REL(ID3D11Texture2D, farTex_); REL(ID3D11BlendState, farAdd_); farCount_ = 0;
    for (void*& p : roomPs_) REL(ID3D11PixelShader, p); REL(ID3D11VertexShader, roomVs_); REL(ID3D11InputLayout, roomLayout_);
    for (int k = 0; k < 5; k++) { REL(ID3D11ShaderResourceView, winSrv_[k]); REL(ID3D11Buffer, winBuf_[k]); } REL(ID3D11VertexShader, winVs_); REL(ID3D11PixelShader, winPs_); REL(ID3D11Buffer, winCb_); winGroups_.clear(); winTypes_.clear(); winStates_.clear(); winNow_.clear(); farW_ = farH_ = 0; REL(ID3D11VertexShader, rainVs_); REL(ID3D11PixelShader, rainPs_); REL(ID3D11ShaderResourceView, rainSrv_); REL(ID3D11Buffer, rainBuf_); rainCap_ = 0; REL(ID3D11Buffer, rainCb_);
    bloom.Shutdown(); ao.Shutdown(); lamps.Release(); REL(ID3D11PixelShader, meterPs_); REL(ID3D11PixelShader, rtDepthPs_);
    REL(ID3D11PixelShader, imposterPs_); REL(ID3D11VertexShader, imposterVs_);
    REL(ID3D11PixelShader, waterPs_); REL(ID3D11PixelShader, flowPs_); REL(ID3D11PixelShader, partPs_); REL(ID3D11VertexShader, partVs_); REL(ID3D11Buffer, partCb_); REL(ID3D11ShaderResourceView, partSrv_); REL(ID3D11Buffer, partBuf_); partCap_ = 0; REL(ID3D11VertexShader, flowVs_); REL(ID3D11PixelShader, cablePs_); REL(ID3D11VertexShader, cableVs_); REL(ID3D11VertexShader, skyVs_); REL(ID3D11PixelShader, skyPs_); REL(ID3D11Buffer, skyCb_); REL(ID3D11Buffer, gradeCb_); REL(ID3D11ShaderResourceView, skySrv_); REL(ID3D11Texture2D, skyTex_); for (auto& n : noise_) REL(ID3D11ShaderResourceView, n); REL(ID3D11PixelShader, foliagePs_); for (auto& k : kindPs_) REL(ID3D11PixelShader, k); for (auto& w : waterMap_) REL(ID3D11ShaderResourceView, w);
    REL(ID3D11PixelShader, projectPs_); REL(ID3D11Buffer, projectLightCb_);
    REL(ID3D11VertexShader, vs_); REL(ID3D11PixelShader, ps_); REL(ID3D11InputLayout, layout_); REL(ID3D11Buffer, cb_); REL(ID3D11Buffer, instVb_);
    REL(ID3D11Buffer, waterVb_); REL(ID3D11Buffer, waterIb_); REL(ID3D11Buffer, waterInst_);
    REL(ID3D11VertexShader, lineVs_); REL(ID3D11PixelShader, linePs_); REL(ID3D11InputLayout, lineLayout_); REL(ID3D11Buffer, lineVb_);
    REL(ID3D11SamplerState, sampler_); REL(ID3D11RasterizerState, rsSolid_); REL(ID3D11RasterizerState, rsWire_);
    REL(ID3D11DepthStencilState, dsState_); REL(ID3D11DepthStencilState, dsLine_); REL(ID3D11DepthStencilState, dsOff_);
    REL(ID3D11BlendState, blendAlpha_); REL(ID3D11BlendState, blendGlass_); REL(ID3D11BlendState, blendCover_); REL(ID3D11BlendState, blendRelief_); REL(ID3D11RasterizerState, rsDecal_);
    for (auto& c : cbs_) REL(ID3D11Buffer, c.buf);
    cbs_.clear(); cbAt_.clear();
    for (auto& t : detailCbs_) REL(ID3D11Buffer, t.second);
    detailCbs_.clear(); REL(ID3D11Buffer, noDetailCb_); REL(ID3D11ShaderResourceView, detailNoise_);
    for (auto& t : terrainCbs_) REL(ID3D11Buffer, t.second);
    terrainCbs_.clear();
    for (auto& t : vehicleCbs_) REL(ID3D11Buffer, t.second);
    vehicleCbs_.clear(); REL(ID3D11ShaderResourceView, neutral_);
}

void WorldView::Clear() {
    ++projectSession;
    projectCacheRevision_=0; projectEntityCache_.clear(); projectCacheModels_.clear();
    projectCacheInputs_.clear(); projectCacheLod_.clear(); projectSuppressed_.clear();
    ClearSelection(); pickNew = false; groundPending=groundReady=false;
    for (auto& m : models_) { for(auto id:m.projectTextureRefs) project_tex::Release(id); REL(ID3D11Buffer, m.vb); REL(ID3D11Buffer, m.ib); REL(ID3D11Buffer, m.roomVb); if (m.rt) rt::RemoveModel(m.rt); }
    rtPending_.clear();
    for(auto& entry:retiredProjectRt_) rt::RemoveModel(entry.first);
    retiredProjectRt_.clear();
    models_.clear(); want_.clear();
    // swapped out, not cleared: a whole-map world holds a few GB here, and clear() keeps the capacity
    bulbs.clear(); std::vector<WorldEntity>().swap(ents_); std::vector<WorldEntitySrc>().swap(src_); std::vector<WorldInstance>().swap(insts_); file_ = {};
    std::vector<int>().swap(kids_); std::vector<int>().swap(kidStart_); std::vector<int>().swap(roots_);
    cellStart_.clear(); cellRoots_.clear(); cellMaxLod_.clear(); gridW_ = gridH_ = 0;
    gpuBytes = 0; instCap_ = 0; REL(ID3D11Buffer, instVb_);
    decltype(fades_)().swap(fades_); fadeList_.clear();
    CloseGrass(); std::vector<uint8_t>().swap(instScript_);
}

void WorldView::PruneProjectAssets() {
    std::unordered_set<std::string> active;
    for(const auto& a:project.assets) active.insert("project://"+a->id);
    for(const auto& state:project.undo) for(const auto& a:state.assets) active.insert("project://"+a->id);
    for(const auto& state:project.redo) for(const auto& a:state.assets) active.insert("project://"+a->id);
    // Keep model indices stable for world entities and project history.
    for(size_t index=0;index<models_.size();++index) {
        auto& m=models_[index];
        if(!m.projectAsset || m.path.empty() || active.count(m.path)) continue;
        for(auto id:m.projectTextureRefs) project_tex::Release(id);
        REL(ID3D11Buffer,m.vb); REL(ID3D11Buffer,m.ib); REL(ID3D11Buffer,m.roomVb);
        if(m.rt) retiredProjectRt_.push_back({m.rt,frame_+120});
        rtPending_.erase(std::remove(rtPending_.begin(),rtPending_.end(),(int)index),rtPending_.end());
        gpuBytes-=std::min(gpuBytes,m.bytes); m=WorldModel{}; m.projectAsset=true;
    }
}

void WorldView::SetGroups(std::shared_ptr<const world_index::Groups> g) {
    groups = std::move(g); instScript_.clear(); grassScript_.assign(grass_.size(), 0); if (!groups) return;
    using world_index::Span; size_t last = 0; for (auto& s : groups->spans) if (s.of == Span::Instance) last = std::max(last, (size_t)s.first + s.count);
    instScript_.assign(last / 4 + 1, 0);
    for (auto& s : groups->spans) {
        const size_t a = s.first, b = a + s.count; const uint8_t mark = groups->Mark(s);
        if (s.of == Span::Instance) for (size_t i = a; i < b; i++) instScript_[i >> 2] |= mark << (i & 3) * 2;
        else if (s.of == Span::Grass) for (size_t i = a; i < std::min(b, grassScript_.size()); i++) grassScript_[i] = mark;
        else if (s.of == Span::Windows) for (size_t i = a; i < std::min(b, winGroups_.size()); i++) winGroups_[i].script = mark;
        else if (s.of == Span::Room) { if (roomScript.size() < b) roomScript.resize(b); for (size_t i = a; i < b; i++) roomScript[i] = mark; }
    }
}

void WorldView::SetStates(std::shared_ptr<const world_index::Groups> g) {
    if (!g) return; const auto& on = g->start;
    for (auto& e : ents_) if (e.script) e.script = e.group && e.group <= on.size() && on[e.group - 1] ? 2 : 1;
    SetGroups(std::move(g)); roofDue_ = 0;
}

int WorldView::InstanceGroup(size_t i) const {
    if (!groups) return -1; const size_t r = file_.which.empty() ? i : file_.which[i]; if (r >> 2 >= instScript_.size() || !(instScript_[r >> 2] >> (r & 3) * 2 & 3)) return -1;
    for (auto& s : groups->spans) if (s.of == world_index::Span::Instance && r - s.first < s.count) return (int)s.group;
    return -1;
}

void WorldView::CloseGrass() {
    if (grassView_) UnmapViewOfFile(grassView_);
    if (grassMap_) CloseHandle((HANDLE)grassMap_);
    if (grassFile_) CloseHandle((HANDLE)grassFile_);
    grassView_ = grassMap_ = grassFile_ = nullptr; grassRec_ = nullptr;
    decltype(grass_)().swap(grass_); decltype(grassCache_)().swap(grassCache_); grassCached_ = 0;
}

// <index>.grass: head (magic 'GRS1', version, batches, 0, records u64, table offset u64, pad to 64), the 16-byte
// records, then the batch table (GrassBatch, 64 bytes each). The file stays mapped: records are read when a batch
// first comes near the camera.
bool WorldView::SetGrassFile(const std::wstring& path) {
    CloseGrass();
    HANDLE fh = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (fh == INVALID_HANDLE_VALUE) return false;
    grassFile_ = fh;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(fh, &sz) || sz.QuadPart < 64) { CloseGrass(); return false; }
    grassMap_ = CreateFileMappingW(fh, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (grassMap_) grassView_ = MapViewOfFile((HANDLE)grassMap_, FILE_MAP_READ, 0, 0, 0);
    if (!grassView_) { CloseGrass(); return false; }
    const uint8_t* b = (const uint8_t*)grassView_;
    uint32_t h[4]; uint64_t recs, at;
    memcpy(h, b, 16); memcpy(&recs, b + 16, 8); memcpy(&at, b + 24, 8);
    static_assert(sizeof(GrassBatch) == 64, "grass batch record");
    if (h[0] != 0x31535247u || h[1] != 1 || at + (uint64_t)h[2] * 64 > (uint64_t)sz.QuadPart || 64 + recs * 16 > at) { CloseGrass(); return false; }
    grass_.resize(h[2]);
    memcpy(grass_.data(), b + at, (size_t)h[2] * 64);
    grassRec_ = b + 64;
    for (auto& g : grass_)
        if (g.first + g.count > recs || g.model >= (int)models_.size()) g.model = -1;
        else if (g.model >= 0) models_[g.model].foliage = true;
    grassCache_.resize(grass_.size());
    return true;
}

void WorldView::KeepGrass(const std::vector<float>& boxes) {
    if (!boxes.empty()) for (auto& g : grass_) { bool in = false; const float x = (g.lo[0] + g.hi[0]) / 2, y = (g.lo[1] + g.hi[1]) / 2; for (size_t i = 0; i < boxes.size(); i += 4) in |= x >= boxes[i] && y >= boxes[i + 1] && x < boxes[i + 2] && y < boxes[i + 3]; if (!in) g.model = -1; }
}

void WorldView::SetWorld(std::vector<WorldEntity>&& ents, std::vector<WorldEntitySrc>&& src, std::vector<WorldModel>&& models,
                         const float* mn, const float* mx, std::vector<WorldInstance>&& insts, InstanceFile&& file) {
    Clear();
    insts_ = std::move(insts); file_ = std::move(file);
    ents_ = std::move(ents); src_ = std::move(src); models_ = std::move(models);
    memcpy(min_, mn, 12); memcpy(max_, mx, 12);
    Derive();
    // children lists from the parent links
    int n = (int)ents_.size();
    std::vector<int> count(n + 1, 0);
    roots_.clear();
    for (int i = 0; i < n; i++) {
        int p = ents_[i].parent;
        if (p >= 0 && p < n && p != i) count[p + 1]++; else { ents_[i].parent = -1; roots_.push_back(i); }
    }
    kidStart_.assign(n + 1, 0);
    for (int i = 0; i < n; i++) kidStart_[i + 1] = kidStart_[i] + count[i + 1];
    kids_.assign(kidStart_[n], 0);
    std::vector<int> fill(kidStart_.begin(), kidStart_.end() - 1);
    for (int i = 0; i < n; i++) if (ents_[i].parent >= 0) kids_[fill[ents_[i].parent]++] = i;
    BoundParents();
    BuildGrid();
    std::vector<int>().swap(roots_);
    BindProject();
    Home();
}

void InstanceFile::Read(size_t i, float m[12], float box[6]) const {
    float f[19]; memcpy(f, rec + (which.empty() ? i : which[i]) * kRecord, sizeof f);
    // the 3x3 is stored transposed (inverted, like the entities' rotations): batch LODs of fences showed it
    for (int r = 0; r < 3; r++) { for (int c = 0; c < 3; c++) m[r * 4 + c] = f[c * 4 + r]; m[r * 4 + 3] = f[r * 4 + 3]; }
    if (box) memcpy(box, f + 13, 24);
}

WorldEntity WorldView::Entity(int i) const {
    if (int p=ProjectIndex(i); p>=0) {
        if(projectCacheRevision_==project.revision && (size_t)p<projectEntityCache_.size())
            return projectEntityCache_[p];
        const auto& q=project.items[p]; WorldEntity e{};
        if(q.source>=0 && (size_t)q.source<entityCount()) e=Entity(q.source);
        else { e.lodDist=1500; e.parent=-1; e.lodLevel=0; e.radius=q.model>=0 ? models_[q.model].radius : 1; }
        memcpy(e.m,q.matrix.data(),48); e.model=q.model; e.parent=-1; e.children=0;
        if(!q.archetype.empty()) for(const auto& a:project.archetypes) if(a.id==q.archetype) { e.lodDist=a.lodDistance; break; }
        auto b=BoundsFor(i);
        for(int r=0;r<3;r++) e.center[r]=e.m[r*4+3];
        float mid[3],half[3]; for(int a=0;a<3;a++) { mid[a]=(b.bmin[a]+b.bmax[a])*.5f; half[a]=(b.bmax[a]-b.bmin[a])*.5f; }
        for(int r=0;r<3;r++) e.center[r]+=e.m[r*4]*mid[0]+e.m[r*4+1]*mid[1]+e.m[r*4+2]*mid[2];
        float rr=0;
        for(int c=0;c<8;c++) { float d[3]={}; for(int r=0;r<3;r++) for(int a=0;a<3;a++) d[r]+=e.m[r*4+a]*((c>>a)&1 ? half[a] : -half[a]); rr=std::max(rr,d[0]*d[0]+d[1]*d[1]+d[2]*d[2]); }
        e.radius=sqrtf(rr);
        return e;
    }
    if ((size_t)i < ents_.size()) return ents_[i];
    const WorldInstance& q = insts_[i - ents_.size()]; WorldEntity e; float box[6];
    file_.Read(i - ents_.size(), e.m, box); WorldInstanceBounds(e, box, box + 3);
    e.lodDist = q.lodDist; e.childLod = 0; e.nearDist = q.nearDist; e.model = q.model; e.parent = -1; e.children = 0; e.lodLevel = 6; e.hasM = true;
    if (const int g = InstanceGroup(i - ents_.size()); g >= 0) { e.script = g < (int)groups->start.size() && groups->start[g] ? 2 : 1; e.group = (uint16_t)(g + 1); }
    return e;
}

void WorldView::Adopt(WorldView& b) {
    Clear();
    ents_ = std::move(b.ents_); insts_ = std::move(b.insts_); file_ = std::move(b.file_); src_ = std::move(b.src_); models_ = std::move(b.models_);
    kidStart_ = std::move(b.kidStart_); kids_ = std::move(b.kids_); roots_ = std::move(b.roots_);
    cellStart_ = std::move(b.cellStart_); cellRoots_ = std::move(b.cellRoots_); cellMaxLod_ = std::move(b.cellMaxLod_);
    memcpy(bandMax_, b.bandMax_, sizeof bandMax_); memcpy(gridMin_, b.gridMin_, sizeof gridMin_);
    cellSize_ = b.cellSize_; gridW_ = b.gridW_; gridH_ = b.gridH_;
    memcpy(min_, b.min_, 12); memcpy(max_, b.max_, 12);
    bulbFirst = b.bulbFirst; bulbs = std::move(b.bulbs);
    if (groups) SetGroups(groups);
    BindProject();
    Home();
}

// Merged LODs (whole blocks, terrain, beaches) carry a stand-in box, -1..1 on every axis, whatever their size: with it
// one just off screen counted as out of view, was never loaded and left a hole. Their children do have boxes: the sphere
// around all of them is the parent's.
void WorldView::BoundParents() {
    std::vector<int> todo;
    for (int i = 0; i < (int)ents_.size() && i < (int)src_.size(); i++) {
        const WorldEntitySrc& q = src_[i];
        bool standIn = !ents_[i].hasM && kidStart_[i + 1] > kidStart_[i];
        for (int a = 0; a < 3 && standIn; a++) standIn = fabsf(q.bmin[a] + 1) < 1e-3f && fabsf(q.bmax[a] - 1) < 1e-3f;
        if (standIn) todo.push_back(i);
    }
    std::stable_sort(todo.begin(), todo.end(), [&](int a, int b) { return ents_[a].lodLevel < ents_[b].lodLevel; });   // finest first
    for (int i : todo) {
        WorldEntity& e = ents_[i];
        float p[3] = {e.px(), e.py(), e.pz()}, r = e.radius;
        for (int k = kidStart_[i]; k < kidStart_[i + 1]; k++) {
            const WorldEntity& c = ents_[kids_[k]];
            float x = c.center[0] - p[0], y = c.center[1] - p[1], z = c.center[2] - p[2];
            r = std::max(r, sqrtf(x * x + y * y + z * z) + c.radius);
        }
        memcpy(e.center, p, 12); e.radius = r;
    }
}

std::string WorldView::Memory() const {
    auto mb = [](size_t b) { return std::to_string(b >> 20); }; size_t sub = 0, rtw = 0, gc = 0;
    for (auto& m : models_) { sub += sizeof m + m.path.capacity() + m.name.capacity() + m.subs.capacity() * sizeof(WorldSubmesh); rtw += m.rtPos.capacity() * 4 + m.rtIdx.capacity() * 4; }
    for (auto& g : grassCache_) gc += g.m.capacity() * 4;
    return "entities " + mb(ents_.capacity() * sizeof(WorldEntity)) + " instances " + mb(insts_.capacity() * sizeof(WorldInstance)) + " sources " + mb(src_.capacity() * sizeof(WorldEntitySrc)) + " lists " + mb((kidStart_.capacity() + kids_.capacity() + roots_.capacity() + cellRoots_.capacity() + cellStart_.capacity()) * 4) +
        " fades " + mb([&] { size_t n = 0; for (auto& b : fades_) n += b ? sizeof(FadeBlock) : 0; return n; }()) + " models " + mb(sub) + " for rays " + mb(rtw) + " + " + mb(rt::Waiting()) + " grass " + mb(gc + grass_.capacity() * sizeof(GrassBatch));
}

void WorldView::BuildGrid() {
    cellStart_.clear(); cellRoots_.clear(); cellMaxLod_.clear(); gridW_ = gridH_ = 0;
    for (float& b : bandMax_) b = 0;
    const size_t own = roots_.size(), all = own + insts_.size(); if (!all) return;       // every instance is a root
    auto root = [&](size_t k) { return k < own ? roots_[k] : (int)(ents_.size() + (k - own)); };
    struct At { float x, y, lodDist; };
    auto at = [&](size_t k) { if (k < own) { const WorldEntity& e = ents_[roots_[k]]; return At{e.px(), e.py(), e.lodDist}; } const WorldInstance& q = insts_[k - own]; return At{q.pos[0], q.pos[1], q.lodDist}; };
    float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
    for (size_t k = 0; k < all; k++) { const At e = at(k); lo[0] = std::min(lo[0], e.x); hi[0] = std::max(hi[0], e.x); lo[1] = std::min(lo[1], e.y); hi[1] = std::max(hi[1], e.y); }
    cellSize_ = std::max(128.0f, std::max(hi[0] - lo[0], hi[1] - lo[1]) / 512.0f);
    gridMin_[0] = lo[0]; gridMin_[1] = lo[1];
    gridW_ = (int)((hi[0] - lo[0]) / cellSize_) + 1; gridH_ = (int)((hi[1] - lo[1]) / cellSize_) + 1;
    int cells = gridW_ * gridH_, total = cells * kBands;
    auto slotOf = [&](const At& e) {
        int cx = std::clamp((int)((e.x - gridMin_[0]) / cellSize_), 0, gridW_ - 1);
        int cy = std::clamp((int)((e.y - gridMin_[1]) / cellSize_), 0, gridH_ - 1);
        float l = e.lodDist;
        int b = l < 300 ? 0 : l < 1000 ? 1 : l < 3000 ? 2 : 3;
        return b * cells + cy * gridW_ + cx;
    };
    std::vector<int> count(total + 1, 0);
    cellMaxLod_.assign(total, 0.0f);
    for (size_t k = 0; k < all; k++) {
        const At e = at(k); int c = slotOf(e);
        count[c + 1]++;
        cellMaxLod_[c] = std::max(cellMaxLod_[c], e.lodDist);
        bandMax_[c / cells] = std::max(bandMax_[c / cells], e.lodDist);
    }
    cellStart_.assign(total + 1, 0);
    for (int c = 0; c < total; c++) cellStart_[c + 1] = cellStart_[c] + count[c + 1];
    cellRoots_.assign(all, 0);
    std::vector<int> fill(cellStart_.begin(), cellStart_.end() - 1);
    for (size_t k = 0; k < all; k++) cellRoots_[fill[slotOf(at(k))]++] = root(k);
}

void WorldInstanceBounds(WorldEntity& e, const float* bmin, const float* bmax) {
    float bc[3], ext = 0, sc = 0;
    for (int a = 0; a < 3; a++) { bc[a] = (bmin[a] + bmax[a]) * 0.5f; float d = bmax[a] - bmin[a]; ext += d * d; }
    for (int c = 0; c < 3; c++) sc = std::max(sc, sqrtf(e.m[c] * e.m[c] + e.m[4 + c] * e.m[4 + c] + e.m[8 + c] * e.m[8 + c]));
    for (int r = 0; r < 3; r++) e.center[r] = e.m[r * 4] * bc[0] + e.m[r * 4 + 1] * bc[1] + e.m[r * 4 + 2] * bc[2] + e.m[r * 4 + 3];
    e.radius = std::max(0.5f, 0.5f * sqrtf(ext) * std::max(sc, 0.01f));
}

void WorldView::Derive() {
    ParallelRanges(std::min(src_.size(), ents_.size()), [&](size_t from, size_t to) { for (size_t i = from; i < to; i++) {
        WorldEntity& e = ents_[i]; const WorldEntitySrc& q = src_[i];
        if (e.hasM) continue;
        float x = q.rot[0], y = q.rot[1], z = q.rot[2], w = q.rot[3];
        float l = sqrtf(x * x + y * y + z * z + w * w); if (l < 1e-6f) { x = y = z = 0; w = 1; l = 1; }
        x /= l; y /= l; z /= l; w /= l;
        if (invertRot) { x = -x; y = -y; z = -z; }
        float R[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
                         {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
                         {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
        float s[3] = {q.sxy > 0 ? q.sxy : 1, q.sxy > 0 ? q.sxy : 1, q.sz > 0 ? q.sz : 1};
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) e.m[r * 4 + c] = R[r][c] * s[c];
            e.m[r * 4 + 3] = q.pos[r];
        }
        float bc[3], ext = 0;
        for (int a = 0; a < 3; a++) { bc[a] = (q.bmin[a] + q.bmax[a]) * 0.5f; float d = q.bmax[a] - q.bmin[a]; ext += d * d; }
        for (int r = 0; r < 3; r++) e.center[r] = e.m[r * 4] * bc[0] + e.m[r * 4 + 1] * bc[1] + e.m[r * 4 + 2] * bc[2] + e.m[r * 4 + 3];
        e.radius = std::max(0.5f, 0.5f * sqrtf(ext) * std::max(s[0], s[2]));
    } });
    if (kidStart_.size() == ents_.size() + 1) BoundParents();      // (not yet linked while a world loads)
}

void WorldView::SetCamera(float x, float y, float z, float yawDeg, float pitchDeg) {
    cam[0] = x; cam[1] = y; cam[2] = z; yaw = yawDeg * 3.14159265f / 180; pitch = pitchDeg * 3.14159265f / 180;
}

void WorldView::Home() {
    float c[3] = {(min_[0] + max_[0]) / 2, (min_[1] + max_[1]) / 2, std::max(0.0f, min_[2])};
    float ext = std::max(max_[0] - min_[0], max_[1] - min_[1]);
    yaw = 0.8f; pitch = -0.55f;
    float f[3] = {cosf(pitch) * cosf(yaw), cosf(pitch) * sinf(yaw), sinf(pitch)};
    float d = std::max(50.0f, ext * 0.45f);
    for (int a = 0; a < 3; a++) cam[a] = c[a] - f[a] * d;
    speed = std::clamp(ext * 0.05f, 20.0f, 400.0f);
}

void WorldView::Frame(const float* mn, const float* mx, float yawDeg, float pitchDeg) {
    float r = 0;
    for (int a = 0; a < 3; a++) { target[a] = (mn[a] + mx[a]) / 2; r += (mx[a] - mn[a]) * (mx[a] - mn[a]); }
    orbitDist = std::max(0.05f, sqrtf(r) / 2 / sinf(kFov / 2) * 0.85f);
    yaw = yawDeg * 3.14159265f / 180; pitch = pitchDeg * 3.14159265f / 180;
}

void WorldView::EnsureTarget(int w, int h) {
    if (w == tw_ && h == th_ && srv_) return;
    Release();
    D3D11_TEXTURE2D_DESC d = {}; d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;       // lights keep how bright they are (bloom.cpp)
    d.SampleDesc.Count = samples_; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_RENDER_TARGET | (samples_ > 1 ? D3D11_BIND_SHADER_RESOURCE : 0);
    dev_->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&msaaTex_); if (msaaTex_ && samples_ > 1) dev_->CreateShaderResourceView((ID3D11Texture2D*)msaaTex_, nullptr, (ID3D11ShaderResourceView**)&msaaSrv_);
    dev_->CreateRenderTargetView((ID3D11Texture2D*)msaaTex_, nullptr, (ID3D11RenderTargetView**)&msaaRtv_);
    rt::Targets t;
    if (allowRt && rt::Available() && samples_ > 1 && rtDepthPs_ && rt::CreateTargets(w, h, t)) {
        // ray tracing changes the picture, one sample a pixel, before the tone curve; it reads the first sample's depth and the direct sunlight
        rtTargets_ = true;
        sceneTex_ = t.color; directRes_ = t.direct; dev_->CreateRenderTargetView(t.direct, nullptr, (ID3D11RenderTargetView**)&directResRtv_);
        dev_->CreateRenderTargetView(t.depth, nullptr, (ID3D11RenderTargetView**)&rtDepthRtv_);
        dev_->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&directMsaa_); if (directMsaa_) dev_->CreateShaderResourceView((ID3D11Texture2D*)directMsaa_, nullptr, (ID3D11ShaderResourceView**)&directMsaaSrv_);
        dev_->CreateRenderTargetView((ID3D11Texture2D*)directMsaa_, nullptr, (ID3D11RenderTargetView**)&directRtv_);
    }
    d.Format = DXGI_FORMAT_R32_TYPELESS; d.BindFlags = D3D11_BIND_DEPTH_STENCIL | (samples_ > 1 ? D3D11_BIND_SHADER_RESOURCE : 0);
    dev_->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&depthTex_);
    D3D11_DEPTH_STENCIL_VIEW_DESC dv = {}; dv.Format = DXGI_FORMAT_D32_FLOAT;
    dv.ViewDimension = samples_ > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
    dev_->CreateDepthStencilView((ID3D11Texture2D*)depthTex_, &dv, (ID3D11DepthStencilView**)&dsv_);
    if (rtTargets_) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sv = {}; sv.Format = DXGI_FORMAT_R32_FLOAT; sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
        dev_->CreateShaderResourceView((ID3D11Texture2D*)depthTex_, &sv, (ID3D11ShaderResourceView**)&rtDepthSrv_);
    }
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    dev_->CreateTexture2D(&d, nullptr, (ID3D11Texture2D**)&resolveTex_);
    dev_->CreateShaderResourceView((ID3D11Texture2D*)resolveTex_, nullptr, &srv_);
    dev_->CreateRenderTargetView((ID3D11Texture2D*)resolveTex_, nullptr, (ID3D11RenderTargetView**)&outRtv_);
    if (waterPs_ && depthTex_ && samples_ > 1) {      // the water pass reads copies of depth and picture as they were without water
        D3D11_TEXTURE2D_DESC z = {}; z.Width = w; z.Height = h; z.MipLevels = z.ArraySize = 1; z.Format = DXGI_FORMAT_R32_TYPELESS;
        z.SampleDesc.Count = samples_; z.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        dev_->CreateTexture2D(&z, nullptr, (ID3D11Texture2D**)&depthCopy_);
        D3D11_SHADER_RESOURCE_VIEW_DESC sv = {}; sv.Format = DXGI_FORMAT_R32_FLOAT; sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
        if (depthCopy_) dev_->CreateShaderResourceView((ID3D11Texture2D*)depthCopy_, &sv, (ID3D11ShaderResourceView**)&depthSrv_);
        for (int k = 0; k < 2; k++) {                 // the sky's light in the picture, normals (ao.cpp)
            z.Format = k ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R11G11B10_FLOAT; z.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(dev_->CreateTexture2D(&z, nullptr, (ID3D11Texture2D**)&wideTex_[k]))) break;
            dev_->CreateRenderTargetView((ID3D11Texture2D*)wideTex_[k], nullptr, (ID3D11RenderTargetView**)&wideRtv_[k]); dev_->CreateShaderResourceView((ID3D11Texture2D*)wideTex_[k], nullptr, (ID3D11ShaderResourceView**)&wideSrv_[k]);
        }
    }
    D3D11_TEXTURE2D_DESC c = {}; c.Width = w; c.Height = h; c.MipLevels = c.ArraySize = 1; c.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    c.SampleDesc.Count = 1; c.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    if (!sceneTex_) dev_->CreateTexture2D(&c, nullptr, (ID3D11Texture2D**)&sceneTex_);
    if (sceneTex_) dev_->CreateRenderTargetView((ID3D11Texture2D*)sceneTex_, nullptr, (ID3D11RenderTargetView**)&sceneRtv_);
    if (sceneTex_) dev_->CreateShaderResourceView((ID3D11Texture2D*)sceneTex_, nullptr, (ID3D11ShaderResourceView**)&sceneSrv_);
    tw_ = w; th_ = h;
}

int WorldView::NextRequest() {
    while (!want_.empty()) {
        int m = want_.front(); want_.erase(want_.begin());
        float pr = wantPrio_.empty() ? -1 : wantPrio_.front();
        if (!wantPrio_.empty()) wantPrio_.erase(wantPrio_.begin());
        if (m >= 0 && m < (int)models_.size() && models_[m].state == WorldModel::None) {
            models_[m].state = WorldModel::Requested;
            static FILE* log = [] { const char* v = getenv("TTPF_LOAD_LOG"); return v ? fopen(v, "w") : nullptr; }();
            if (log) { fprintf(log, "%llu %.1f\n", (unsigned long long)frame_, pr); fflush(log); }   // testing aid: request order
            return m;
        }
    }
    return -1;
}

void WorldView::Unrequest(int model) {
    if (model >= 0 && model < (int)models_.size() && models_[model].state == WorldModel::Requested) models_[model].state = WorldModel::None;
}

void WorldView::OnFailed(int model) {
    if (model >= 0 && model < (int)models_.size()) models_[model].state = WorldModel::Failed;
}

// A model's vertices, indices and their buffers: apart from OnMesh, as the threads that read the models do this too
PackedMesh::~PackedMesh() { REL(ID3D11Buffer, gvb); REL(ID3D11Buffer, gib); REL(ID3D11Buffer, groom); }
std::unique_ptr<PackedMesh> PackMesh(ID3D11Device* dev, std::vector<WorldPart>& parts, const float* until, bool rays) {
    auto made = std::make_unique<PackedMesh>(); PackedMesh& q = *made;
    // levels without a part, and what follows them, are left out: the one before goes on
    q.levels = 1; if (until) { bool there[4] = {}; for (auto& p : parts) if (p.level >= 0 && p.level < 4 && !p.idx.empty()) there[p.level] = true; while (q.levels < 4 && there[0] && there[q.levels] && until[q.levels - 1] > 0) q.levels++; }
    if (until) { int least = 99; for (auto& p : parts) least = std::min(least, p.level); if (least > 0) for (auto& p : parts) p.level = p.level == least ? 0 : 99; }
    parts.erase(std::remove_if(parts.begin(), parts.end(), [&](const WorldPart& p) { return until && p.level >= q.levels; }), parts.end());
    size_t allV = 0, allI = 0, rtV = 0, rtI = 0;            // rt: of the first level, what casts shadows
    for (auto& p : parts) { allV += p.pos.size() / 3; allI += p.idx.size(); }
    q.vb.reserve(allV * kVF); q.ib.reserve(allI); std::vector<uint8_t> rooms;
    for (auto& p : parts) {
        size_t n = p.pos.size() / 3;
        if (!n || p.idx.empty()) continue;
        uint32_t base = (uint32_t)(q.vb.size() / kVF);
        bool has1 = p.hasUV && p.uv1.size() >= n * 2;
        bool tan = p.hasUV && p.normals[0] && p.tangents.size() >= n * 4;
        int mode = !p.hasUV || !p.layers[0] ? 0 : p.paint ? 2 : p.weights.size() >= n * 4 ? 1 : 0;
        bool blend = p.weights.size() >= n * 4;   // terrain: layer weights; paint: grime + palette colour; else palette colour
        const size_t start = q.vb.size(); q.vb.resize(start + n * kVF);
        if (p.room.size() == n * 16) { rooms.resize(allV * 16); memcpy(&rooms[start / kVF * 16], p.room.data(), n * 16); }
        const bool has2 = p.uv2.size() >= n * 2, tinted = p.tint.size() >= n * 4;
        float* o = q.vb.data() + start;
        for (size_t v = 0; v < n; v++, o += kVF) {
            for (int a = 0; a < 3; a++) { float x = p.pos[v * 3 + a]; o[a] = std::isfinite(x) ? x : 0; }
            for (int a = 0; a < 3; a++) o[3 + a] = v * 3 + a < p.nrm.size() ? p.nrm[v * 3 + a] : 0;
            o[6] = p.hasUV ? p.uv[v * 2] : 0; o[7] = p.hasUV ? p.uv[v * 2 + 1] : 0;
            uint32_t w = 0, tg = 0, tc = 0xFFFFFFFFu;           // (bit patterns: copied, never kept as floats)
            if (blend) memcpy(&w, &p.weights[v * 4], 4);
            else if (mode == 0) w = 0xFFFFFF00u;                // no palette: white (untinted)
            memcpy(o + 8, &w, 4);
            if (tan) memcpy(&tg, &p.tangents[v * 4], 4);
            memcpy(o + 9, &tg, 4);
            o[10] = has1 ? p.uv1[v * 2] : o[6]; o[11] = has1 ? p.uv1[v * 2 + 1] : o[7];
            if (tinted) memcpy(&tc, &p.tint[v * 4], 4);
            memcpy(o + 12, &tc, 4);
            o[13] = has2 ? p.uv2[v * 2] : 0; o[14] = has2 ? p.uv2[v * 2 + 1] : 0;
            o[15] = v < p.tintOff.size() ? p.tintOff[v] / 255.0f : 0;
        }
        for (size_t v = 0; v < n; v++) {
            float x = p.pos[v * 3], y = p.pos[v * 3 + 1], z = p.pos[v * 3 + 2];
            if (std::isfinite(x) && std::isfinite(y) && std::isfinite(z)) {
                q.radius=std::max(q.radius,sqrtf(x*x+y*y+z*z)); float v[3]={x,y,z};
                for(int a=0;a<3;a++) { q.boundsMin[a]=q.boundsValid ? std::min(q.boundsMin[a],v[a]) : v[a]; q.boundsMax[a]=q.boundsValid ? std::max(q.boundsMax[a],v[a]) : v[a]; }
                q.boundsValid=true;
            }
        }
        q.first.push_back((uint32_t)q.ib.size());
        for (uint32_t i : p.idx) q.ib.push_back(i + base);
        if (!until || !p.level) { rtV = q.vb.size() / kVF; rtI = q.ib.size(); }
    }
    if (q.vb.empty() || q.ib.empty()) return made;
    D3D11_BUFFER_DESC bd = {}; bd.Usage = D3D11_USAGE_IMMUTABLE; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.ByteWidth = (UINT)(q.vb.size() * 4);
    D3D11_SUBRESOURCE_DATA sd = {q.vb.data()}; dev->CreateBuffer(&bd, &sd, (ID3D11Buffer**)&q.gvb);
    bd.BindFlags = D3D11_BIND_INDEX_BUFFER; bd.ByteWidth = (UINT)(q.ib.size() * 4); sd.pSysMem = q.ib.data(); dev->CreateBuffer(&bd, &sd, (ID3D11Buffer**)&q.gib);
    if (!rooms.empty()) { bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.ByteWidth = (UINT)rooms.size(); sd.pSysMem = rooms.data(); dev->CreateBuffer(&bd, &sd, (ID3D11Buffer**)&q.groom); }
    q.bytes = q.vb.size() * 4 + q.ib.size() * 4 + rooms.size();
    if (rays) { q.ib.resize(rtI); q.ib.shrink_to_fit(); q.rtPos.resize(rtV * 3); for (size_t v = 0; v < rtV; v++) memcpy(&q.rtPos[v * 3], &q.vb[v * kVF], 12); } else std::vector<uint32_t>().swap(q.ib);
    std::vector<float>().swap(q.vb);
    return made;
}

void WorldView::OnMesh(int model, std::vector<WorldPart>&& parts, int lod, const float* until, std::unique_ptr<PackedMesh> made) {
    if (model < 0 || model >= (int)models_.size()) return;
    if(projectCacheModels_.count(model)) {projectCacheRevision_=0; projectCacheInputs_.clear();}
    WorldModel& m = models_[model];
    if (!made) made = PackMesh(dev_, parts, orbit ? nullptr : until, rt::Available() && rtShadows && !m.rt);
    m.subs.clear();
m.levels = made->levels; if (until) memcpy(m.until, until, 16);
    size_t part = 0;
    for (auto& p : parts) {
        size_t n = p.pos.size() / 3;
        if (!n || p.idx.empty()) continue;
        bool has1 = p.hasUV && p.uv1.size() >= n * 2;
        bool tan = p.hasUV && p.normals[0] && p.tangents.size() >= n * 4;
        int mode = !p.hasUV || !p.layers[0] ? 0 : p.paint ? 2 : p.weights.size() >= n * 4 ? 1 : 0;
        bool blend = p.weights.size() >= n * 4;   // terrain: layer weights; paint: grime + palette colour; else palette colour
        WorldSubmesh s{made->first[part++], (uint32_t)p.idx.size(), p.hasUV ? p.diffuse : 0, {}, mode};
        if (mode) memcpy(s.layers, p.layers, sizeof s.layers);
        if (tan) memcpy(s.normals, p.normals, sizeof s.normals);
        if (tan && !p.imposter && !p.water && !p.flow) for (uint64_t v : s.normals) if (v) atlas::AsNormal(v);
        s.valpha = p.valpha && blend;
        s.fade = p.fade && s.valpha;
        s.adecal = p.adecal && mode == 2;
        s.imposter = p.imposter; m.imposter |= p.imposter; s.noShadow = p.noShadow;
        if (s.imposter) { memcpy(s.mats, p.mats, sizeof s.mats); memcpy(s.normals, p.normals, sizeof s.normals); for (uint64_t v : {s.diffuse, s.normals[0], s.mats[0]}) atlas::KeepMips(v); }
        s.cable = p.cable; s.water = p.water; s.flow = p.flow; s.plain = p.plain && blend && p.hasUV;
        if (s.water && !s.flow && p.hasUV) s.maskTex = p.maskTex;           // plants on it
        if (s.plain && !p.vehicle.empty() && p.vehicle.size() % 40 == 0 && p.tint.size() >= n * 4) {
            void*& buf = vehicleCbs_[p.vehicle];
            if (!buf) {
                D3D11_BUFFER_DESC td = {}; td.ByteWidth = (UINT)(p.vehicle.size() * 4); td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA ts = {p.vehicle.data()};
                dev_->CreateBuffer(&td, &ts, (ID3D11Buffer**)&buf);
            }
            s.vehicleCb = buf; memcpy(s.vehicleMaps, p.vehicleMaps, sizeof s.vehicleMaps);
        }
        memcpy(s.one, p.one, sizeof s.one);
        s.projectMaterial=p.projectMaterial; memcpy(s.projectMaps,p.projectMaps,sizeof s.projectMaps);
        if (p.glowMap && p.hasUV) {
            if (p.glow[8] < 3 && atlas::Has(p.glowMap) && !atlas::Srgb(p.glowMap)) p.glow[8] += 4;
            void*& buf = vehicleCbs_[std::vector<float>(p.glow, p.glow + 16)];
            if (!buf) {
                D3D11_BUFFER_DESC td = {}; td.ByteWidth = sizeof p.glow; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA ts = {p.glow};
                dev_->CreateBuffer(&td, &ts, (ID3D11Buffer**)&buf);
            }
            s.glowCb = buf; s.glowMap = p.glowMap; s.glowScreen = p.glowScreen; s.glowOver = p.glowOver;
        }
        if (mode == 0 && p.hasUV && !s.water && !s.vehicleCb && !s.fade) s.metalMap = p.metalMap;
        if (mode == 0 && blend && has1) { s.overlay = p.overlay; s.overlayMode = p.overlayMode; }
        if (mode == 0 && blend) { s.tintMasked = p.tintMasked; s.tintSharpen = p.tintSharpen; s.maskTex = p.maskTex; }
        if (p.detail && p.hasUV) {
            TerrainKey key = {}; memcpy(key.v, p.detailK, sizeof p.detailK); memcpy(key.v + 32, p.detailTable, sizeof p.detailTable);
            void*& buf = detailCbs_[key];
            if (!buf) {
                D3D11_BUFFER_DESC td = {}; td.ByteWidth = sizeof p.detailK + sizeof p.detailTable; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA ts = {key.v};
                dev_->CreateBuffer(&td, &ts, (ID3D11Buffer**)&buf);
            }
            s.detailCb = buf;
            if (mode == 0) s.maskTex = p.maskTex;
        }
        if (mode == 0 && p.hasUV) s.sdf = p.sdf;
        s.twoLayer = mode == 2 && p.twoLayer && blend;
        if (s.twoLayer && !s.fade && !s.adecal && p.metalMap1) { s.metalMap = p.metalMap; s.metalMap1 = p.metalMap1; }
        if (mode == 1 || s.twoLayer || s.flow) {
            s.noise = p.noise;
            s.tintTex = p.tintTex;
            memcpy(s.mats, p.mats, sizeof s.mats); memcpy(s.matMaps, p.matMaps, sizeof s.matMaps);
            TerrainKey key; memcpy(key.v, p.terrain, sizeof key.v);
            void*& buf = terrainCbs_[key];
            if (!buf) {
                D3D11_BUFFER_DESC td = {}; td.ByteWidth = sizeof key.v; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA ts = {key.v};
                dev_->CreateBuffer(&td, &ts, (ID3D11Buffer**)&buf);
            }
            s.terrainCb = buf;
        }
        if (p.room.size() == n * 16 && p.roomMaps[0]) {
            void*& buf = vehicleCbs_[std::vector<float>(p.roomK, p.roomK + 24)];
            if (!buf) { D3D11_BUFFER_DESC td = {}; td.ByteWidth = sizeof p.roomK; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_CONSTANT_BUFFER; D3D11_SUBRESOURCE_DATA ts = {p.roomK}; dev_->CreateBuffer(&td, &ts, (ID3D11Buffer**)&buf); }
            s.roomCb = buf; memcpy(s.roomMaps, p.roomMaps, sizeof s.roomMaps);
        }
        s.level = until ? p.level : 0;
        m.subs.push_back(s);
    }
    m.radius = std::max(m.radius, made->radius);
    if(made->boundsValid) { memcpy(m.boundsMin,made->boundsMin,12); memcpy(m.boundsMax,made->boundsMax,12); m.boundsValid=true; }
    if (m.subs.empty()) { m.state = WorldModel::Failed; m.empty = true; return; }
    if (!made->gvb || !made->gib) { m.subs.clear(); m.state = WorldModel::Failed; return; }
    m.vb = std::exchange(made->gvb, nullptr); m.ib = std::exchange(made->gib, nullptr); m.roomVb = std::exchange(made->groom, nullptr);
    m.bytes = made->bytes; gpuBytes += m.bytes;
    g_made.models++; g_made.modelBytes += m.bytes;
    m.state = WorldModel::Loaded; m.lod = lod; m.lastUse = frame_;
    m.texReady = false; m.loadTime = ImGui::GetTime();
    if (rt::Available() && rtShadows && !m.rt && !made->rtPos.empty()) {          // kept only while ray traced shadows are on
        m.rtPos = std::move(made->rtPos); m.rtIdx = std::move(made->ib);
        m.rtPending = true; m.loadFrame = frame_;
        rtPending_.push_back(model);
    }
    evictDue_ = true;
}

void WorldView::Evict() {
    g_card.models = gpuBytes;
    // ray tracing structures count against the model budget too (with 768 MB more for them)
    size_t budget = kModelBudget + std::min(rt::Bytes(), (size_t)768 << 20);
    auto drop = [&](WorldModel& m) {
        REL(ID3D11Buffer, m.vb); REL(ID3D11Buffer, m.ib); REL(ID3D11Buffer, m.roomVb);
        if (m.rt && m.castUse + 120 < frame_) { rt::RemoveModel(m.rt); m.rt = 0; }
        m.rtPending = false; m.rtPos.clear(); m.rtPos.shrink_to_fit(); m.rtIdx.clear(); m.rtIdx.shrink_to_fit();
        gpuBytes -= m.bytes; m.bytes = 0; g_made.freed++; m.subs.clear(); m.state = WorldModel::None;
    };
    // batch LODs only stand in at a distance: once the camera is close enough for the real props they go at once
    if ((frame_ & 31) == 0)
        for (auto& m : models_) if (m.batch && m.state == WorldModel::Loaded && m.LastNeed() + 300 < frame_) drop(m);
    // the card is short of room for the textures in view: what has not been drawn for two seconds goes, longest first
    for (auto& m : models_) if (m.rt && m.state != WorldModel::Loaded && m.castUse + 120 < frame_) { rt::RemoveModel(m.rt); m.rt = 0; }
    size_t goal = budget * 3 / 4;
    const size_t held = gpuBytes + rt::Bytes(), lack = atlas::Short();
    if (held <= budget) {
        if (!lack) return;
        goal = held - std::min(held, lack + ((size_t)64 << 20));
    } else if (lack) goal = std::min(goal, held - std::min(held, lack + ((size_t)64 << 20)));
    const int rest = lack > ((size_t)512 << 20) ? 30 : 120;       // far past what the card holds every frame waits for memory to be moved: worse than loading again
    std::vector<int> order;
    for (int i = 0; i < (int)models_.size(); i++) if (!models_[i].projectAsset && models_[i].state == WorldModel::Loaded && models_[i].LastNeed() + rest < frame_) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return models_[a].LastNeed() < models_[b].LastNeed(); });
    for (int i : order) {
        if (gpuBytes + rt::Bytes() <= goal) break;
        drop(models_[i]);
    }
}

static void AddBox(std::vector<LineVert>& v, const WorldEntity& e, const WorldEntitySrc* q, uint32_t c) {
    float p[8][3];
    float h = e.radius * 0.577f;     // instances keep no box: a cube inside their bounds sphere
    for (int i = 0; i < 8; i++) {
        if (q) {
            float l[3] = {(i & 1) ? q->bmax[0] : q->bmin[0], (i & 2) ? q->bmax[1] : q->bmin[1], (i & 4) ? q->bmax[2] : q->bmin[2]};
            for (int r = 0; r < 3; r++) p[i][r] = e.m[r * 4] * l[0] + e.m[r * 4 + 1] * l[1] + e.m[r * 4 + 2] * l[2] + e.m[r * 4 + 3];
        } else for (int r = 0; r < 3; r++) p[i][r] = e.center[r] + ((i >> r) & 1 ? h : -h);
    }
    const int ed[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (auto& k : ed) for (int j = 0; j < 2; j++) { LineVert lv; memcpy(lv.p, p[k[j]], 12); lv.c = c; v.push_back(lv); }
}

// Models waiting for their structure: once their diffuse textures are decoded (or after ~4 s), parts that are
// opaque, layered or untextured go into it; cut-out, decal and placeholder parts cast no shadow.
void WorldView::PrepareRt() {
    size_t k = 0;
    int checked = 0;
    for (size_t i = 0; i < rtPending_.size(); i++) {
        int mi = rtPending_[i];
        WorldModel& m = models_[mi];
        if (!m.rtPending || m.state != WorldModel::Loaded) continue;           // evicted meanwhile
        if (checked++ > 64) { rtPending_[k++] = mi; continue; }
        bool waiting = false;
        std::vector<uint32_t> idx;
        for (auto& s : m.subs) {
            bool use = true; if (s.level) continue;
            if (s.sdf || s.water || s.cable || s.imposter || s.noShadow || s.fade || s.adecal) use = false;         // lettering: a sheet with cut-out glyphs; strips and decals: see-through
            else if (!s.blend && s.diffuse) {
                bool failed = false; int alpha = 0;
                ID3D11ShaderResourceView* t = atlas::Get(s.diffuse, &failed, &alpha);
                if (t) use = alpha == 0;
                else if (!failed) { waiting = true; break; }
            }
            if (use) idx.insert(idx.end(), m.rtIdx.begin() + s.first, m.rtIdx.begin() + s.first + s.count);
        }
        if (waiting && frame_ < m.loadFrame + 240) { rtPending_[k++] = mi; continue; }
        if (waiting) {          // textures never came: every part
            idx.clear();
            for (auto& s : m.subs) if (!s.level) idx.insert(idx.end(), m.rtIdx.begin() + s.first, m.rtIdx.begin() + s.first + s.count);
        }
        if (!idx.empty()) m.rt = rt::AddModel(m.rtPos.data(), (uint32_t)(m.rtPos.size() / 3), idx.data(), (uint32_t)idx.size());
        m.rtPending = false; m.rtPos.clear(); m.rtPos.shrink_to_fit(); m.rtIdx.clear(); m.rtIdx.shrink_to_fit();
    }
    rtPending_.resize(k);
}

// Everything drawn this frame that the ray cam + t * dir meets, triangle by triangle. The meshes live on the GPU only,
// so those whose bounds the ray crosses are read back, nearest first, until nothing nearer can follow.
void WorldView::Pick(const float* dir, const std::vector<std::pair<int, int>>& inst, const float* grassM, size_t grassStride, const float* origin) {
    const float* rayOrigin=origin ? origin : cam;
    hits.clear(); hitSel = -1; pickNew = true; picks++;
    struct Cand { float t; int model, entity; float m[12]; };
    std::vector<Cand> cand;
    for (auto [mi, i] : inst) {
        if (i >= 0 && ProjectIndex(i)<0 && FadeOf(i).seen != ((uint32_t)frame_ & 0x7FFFFFFF)) continue;          // fading out: its replacement counts
        Cand c{0, mi, i}; float* m = c.m; if (i >= 0) MatrixOf(i, m); else memcpy(m, (const char*)grassM + (size_t)(-1 - i) * grassStride, 48);
        float sc = 0;
        for (int c = 0; c < 3; c++) sc += m[c] * m[c] + m[4 + c] * m[4 + c] + m[8 + c] * m[8 + c];
        float r = models_[mi].radius * sqrtf(sc), d[3] = {m[3] - rayOrigin[0], m[7] - rayOrigin[1], m[11] - rayOrigin[2]};
        float b = d[0] * dir[0] + d[1] * dir[1] + d[2] * dir[2], c2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] - b * b;
        if (c2 > r * r || b + r < 0) continue;
        c.t = std::max(0.0f, b - sqrtf(r * r - c2)); cand.push_back(c);
    }
    std::sort(cand.begin(), cand.end(), [](const Cand& a, const Cand& b) { return a.t < b.t; });
    struct Mesh { std::vector<float> pos; std::vector<uint32_t> idx; float mn[3], mx[3]; };
    std::map<int, Mesh> meshes;
    auto readBack = [&](size_t from, size_t to) {                          // copies first, then maps: one wait for all
        struct Copy { int model; ID3D11Buffer *vb, *ib; UINT vn, in; };
        std::vector<Copy> cs;
        for (size_t k = from; k < to; k++) {
            int mi = cand[k].model;
            if (!meshes.emplace(mi, Mesh{}).second) continue;
            Copy c{mi, nullptr, nullptr, 0, 0};
            auto stage = [&](void* src, UINT& n) {
                ID3D11Buffer* out = nullptr;
                D3D11_BUFFER_DESC bd; ((ID3D11Buffer*)src)->GetDesc(&bd);
                n = bd.ByteWidth;
                bd.Usage = D3D11_USAGE_STAGING; bd.BindFlags = 0; bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ; bd.MiscFlags = 0;
                if (SUCCEEDED(dev_->CreateBuffer(&bd, nullptr, &out))) ctx_->CopyResource(out, (ID3D11Buffer*)src);
                return out;
            };
            c.vb = stage(models_[mi].vb, c.vn); c.ib = stage(models_[mi].ib, c.in);
            cs.push_back(c);
        }
        for (auto& c : cs) {
            Mesh& q = meshes[c.model];
            D3D11_MAPPED_SUBRESOURCE mp;
            if (c.vb && c.ib && SUCCEEDED(ctx_->Map(c.vb, 0, D3D11_MAP_READ, 0, &mp))) {
                size_t n = c.vn / kStride;
                q.pos.resize(n * 3);
                for (int a = 0; a < 3; a++) { q.mn[a] = 1e30f; q.mx[a] = -1e30f; }
                for (size_t v = 0; v < n; v++) {
                    float* p = &q.pos[v * 3];
                    memcpy(p, (const char*)mp.pData + v * kStride, 12);
                    for (int a = 0; a < 3; a++) { q.mn[a] = std::min(q.mn[a], p[a]); q.mx[a] = std::max(q.mx[a], p[a]); }
                }
                ctx_->Unmap(c.vb, 0);
                if (SUCCEEDED(ctx_->Map(c.ib, 0, D3D11_MAP_READ, 0, &mp))) {
                    q.idx.assign((const uint32_t*)mp.pData, (const uint32_t*)mp.pData + c.in / 4);
                    ctx_->Unmap(c.ib, 0);
                }
            }
            if (c.vb) c.vb->Release();
            if (c.ib) c.ib->Release();
        }
    };
    const float kBehind = 1.0f;            // copies standing in the same place are listed too
    float best = 1e30f;
    size_t have = 0;
    for (size_t k = 0; k < cand.size() && cand[k].t <= best + kBehind; k++) {
        if (k >= have) { have = std::min(cand.size(), k + 16); readBack(k, have); }
        const Cand& c = cand[k];
        const Mesh& q = meshes[c.model];
        const WorldModel& mo = models_[c.model];
        if (q.idx.empty()) continue;
        const float* m = c.m;              // the ray in the model's space: t stays the distance in metres
        float a00 = m[0], a01 = m[1], a02 = m[2], a10 = m[4], a11 = m[5], a12 = m[6], a20 = m[8], a21 = m[9], a22 = m[10];
        float inv[9] = {a11 * a22 - a12 * a21, a02 * a21 - a01 * a22, a01 * a12 - a02 * a11, a12 * a20 - a10 * a22, a00 * a22 - a02 * a20,
                        a02 * a10 - a00 * a12, a10 * a21 - a11 * a20, a01 * a20 - a00 * a21, a00 * a11 - a01 * a10};
        float det = a00 * inv[0] + a01 * inv[3] + a02 * inv[6];
        if (fabsf(det) < 1e-20f) continue;
        float o[3], d[3], w[3] = {rayOrigin[0] - m[3], rayOrigin[1] - m[7], rayOrigin[2] - m[11]};
        for (int a = 0; a < 3; a++) {
            o[a] = (inv[a * 3] * w[0] + inv[a * 3 + 1] * w[1] + inv[a * 3 + 2] * w[2]) / det;
            d[a] = (inv[a * 3] * dir[0] + inv[a * 3 + 1] * dir[1] + inv[a * 3 + 2] * dir[2]) / det;
        }
        float t[2] = {1e30f, 1e30f}; int part[2] = {-1, -1};               // solid, see-through
        for (size_t si = 0; si < mo.subs.size(); si++) {
            const WorldSubmesh& s = mo.subs[si]; if (s.level) continue;
            if (s.sdf || (size_t)s.first + s.count > q.idx.size()) continue;
            bool soft = c.entity < 0 || s.fade || s.adecal;
            if (!soft && !s.blend && s.diffuse) { int alpha = 0; bool bad = false; if (atlas::Get(s.diffuse, &bad, &alpha)) soft = alpha == 2; }
            if (soft && c.entity >= 0 && !decals) continue;
            for (uint32_t j = s.first; j + 2 < s.first + s.count; j += 3) {
                const float *A = &q.pos[(size_t)q.idx[j] * 3], *B = &q.pos[(size_t)q.idx[j + 1] * 3], *C = &q.pos[(size_t)q.idx[j + 2] * 3];
                float e1[3] = {B[0] - A[0], B[1] - A[1], B[2] - A[2]}, e2[3] = {C[0] - A[0], C[1] - A[1], C[2] - A[2]};
                float p[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
                float dt = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
                if (dt == 0) continue;
                float s0[3] = {o[0] - A[0], o[1] - A[1], o[2] - A[2]}, u = (s0[0] * p[0] + s0[1] * p[1] + s0[2] * p[2]) / dt;
                if (!(u >= 0 && u <= 1)) continue;
                float r[3] = {s0[1] * e1[2] - s0[2] * e1[1], s0[2] * e1[0] - s0[0] * e1[2], s0[0] * e1[1] - s0[1] * e1[0]};
                float v = (d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) / dt;
                if (!(v >= 0 && u + v <= 1)) continue;
                float tt = (e2[0] * r[0] + e2[1] * r[1] + e2[2] * r[2]) / dt;
                if (tt > 0 && tt < t[soft]) { t[soft] = tt; part[soft] = (int)si; }
            }
        }
        int z = part[0] >= 0 ? 0 : 1;
        if (part[z] < 0) continue;
        WorldHit hit;
        hit.model = c.model; hit.entity = c.entity < 0 ? -1 : c.entity;
        memcpy(hit.m, m, 48); memcpy(hit.mn, q.mn, 12); memcpy(hit.mx, q.mx, 12);
        hit.dist = t[z]; hit.soft = z == 1;
        for (int a = 0; a < 3; a++) hit.pos[a] = rayOrigin[a] + dir[a] * t[z];
        const WorldSubmesh& s = mo.subs[part[z]];
        hit.sub = part[z]; hit.subs = (int)mo.subs.size(); hit.tris = (int)(q.idx.size() / 3); hit.verts = (int)(q.pos.size() / 3);
        hit.lod = mo.lod; hit.blend = s.blend; hit.bytes = mo.bytes; hit.tex = s.blend ? s.layers[0] : s.diffuse;
        hits.push_back(hit);
        if (!hit.soft) best = std::min(best, hit.dist);
    }
    hits.erase(std::remove_if(hits.begin(), hits.end(), [&](const WorldHit& q) { return q.dist > best + kBehind; }), hits.end());
    std::sort(hits.begin(), hits.end(), [](const WorldHit& a, const WorldHit& b) { return a.dist < b.dist; });
    for (size_t i = 0; i < hits.size() && hitSel < 0; i++) if (!hits[i].soft) hitSel = (int)i;
    if (hitSel < 0 && !hits.empty()) hitSel = 0;
    if (hits.size() > 12) hits.resize(std::max(12, hitSel + 1));
}

// the smallest room around the point: rooms overlap where one opens into another
int WorldView::RoomAt(const float p[3]) const {
    int best = -1; float least = FLT_MAX;
    for (size_t i = 0; i < rooms.size(); i++) {
        if (i < roomScript.size() && Gone(roomScript[i])) continue;
        const Room& r = rooms[i]; float vol = 1; bool in = true;
        for (int a = 0; a < 3 && in; a++) {
            const float* m = r.m + a * 4; float x = m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3];
            in = x >= r.box[a] && x <= r.box[a + 3]; vol *= r.box[a + 3] - r.box[a];
        }
        if (in && vol < least) { least = vol; best = (int)i; }
    }
    return best;
}

void WorldView::Draw(float w, float h) {
    TickProjectUploads();
    if(projectCacheRevision_!=project.revision || projectEntityCache_.size()!=project.items.size()) {
        projectCacheRevision_=0; projectCacheModels_.clear(); projectSuppressed_.clear();
        projectEntityCache_.resize(project.items.size());
        std::unordered_map<std::string,float> lods;
        for(const auto& a:project.archetypes) lods[a.id]=a.lodDistance;
        size_t old=projectCacheInputs_.size();
        projectCacheInputs_.resize(project.items.size()); projectCacheLod_.resize(project.items.size());
        for(size_t p=0;p<project.items.size();++p) {
            const auto& q=project.items[p]; const auto& prev=projectCacheInputs_[p];
            auto it=lods.find(q.archetype); float lod=it==lods.end()?0:it->second;
            if(p>=old || prev.model!=q.model || prev.source!=q.source || prev.matrix!=q.matrix ||
               prev.archetype!=q.archetype || projectCacheLod_[p]!=lod) {
                projectEntityCache_[p]=Entity((int)(entityCount()+p));
                projectCacheInputs_[p]=q; projectCacheLod_[p]=lod;
            }
            if(q.model>=0) {
                projectCacheModels_.insert(q.model);
                if(q.source>=0) projectSuppressed_.insert(q.source);
            }
        }
        projectCacheRevision_=project.revision;
    }
    project_tex::Poll(dev_,ctx_);
    for(size_t i=0;i<retiredProjectRt_.size();) {
        if(retiredProjectRt_[i].second<=frame_) {
            rt::RemoveModel(retiredProjectRt_[i].first);
            retiredProjectRt_.erase(retiredProjectRt_.begin()+i);
        } else ++i;
    }
    LARGE_INTEGER qf, q0, q1, q2; QueryPerformanceFrequency(&qf); QueryPerformanceCounter(&q0);
    int W = std::max(16, (int)w), H = std::max(16, (int)h);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##world3d", ImVec2((float)W, (float)H), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    ImGuiIO& io = ImGui::GetIO();
    bool hovered = !cameraLocked && ImGui::IsItemHovered(), active = !cameraLocked && ImGui::IsItemActive();
    collisionClick = collisionPicking && !orbit && !editorDragging && hovered &&
        ((ImGui::IsMouseReleased(ImGuiMouseButton_Right) && io.MouseDragMaxDistanceSqr[1] < 16) ||
         (ImGui::IsMouseReleased(ImGuiMouseButton_Left) && io.MouseDragMaxDistanceSqr[0] < 16));
    // a right click that did not turn the camera
    bool pick = !orbit && !editorDragging && !collisionPicking && !interiorTool && hovered && ((ImGui::IsMouseReleased(ImGuiMouseButton_Right) && io.MouseDragMaxDistanceSqr[1] < 16) || (ImGui::IsMouseReleased(ImGuiMouseButton_Left) && io.MouseDragMaxDistanceSqr[0] < 16));
    float pickX = (io.MousePos.x - p0.x) / W, pickY = (io.MousePos.y - p0.y) / H;
    if (orbit) {
        if (active && (ImGui::IsMouseDown(ImGuiMouseButton_Right) || io.KeyShift)) {
            float px = orbitDist * 2 * tanf(kFov / 2) / H;             // metres per pixel at the target
            float r[3] = {sinf(yaw), -cosf(yaw), 0}, u[3] = {-sinf(pitch) * cosf(yaw), -sinf(pitch) * sinf(yaw), cosf(pitch)};
            for (int a = 0; a < 3; a++) target[a] += (u[a] * io.MouseDelta.y - r[a] * io.MouseDelta.x) * px;
        } else if (active) {
            yaw -= io.MouseDelta.x * 0.008f;
            pitch = std::clamp(pitch - io.MouseDelta.y * 0.008f, -1.55f, 1.55f);
        }
        if (hovered && io.MouseWheel != 0) orbitDist = std::clamp(orbitDist * powf(0.85f, io.MouseWheel), 0.02f, 5000.0f);
        float d[3] = {cosf(pitch) * cosf(yaw), cosf(pitch) * sinf(yaw), sinf(pitch)};
        for (int a = 0; a < 3; a++) cam[a] = target[a] - d[a] * orbitDist;
    } else if (active && ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        yaw -= io.MouseDelta.x * 0.004f;
        pitch = std::clamp(pitch - io.MouseDelta.y * 0.004f, -1.55f, 1.55f);
    }
    float f[3] = {cosf(pitch) * cosf(yaw), cosf(pitch) * sinf(yaw), sinf(pitch)};
    float rgt[3] = {sinf(yaw), -cosf(yaw), 0};
    if (!orbit && (hovered || active)) {
        if (io.MouseWheel != 0) speed = std::clamp(speed * powf(1.25f, io.MouseWheel), 1.0f, 5000.0f);
        float mul = io.KeyShift ? 4.0f : io.KeyCtrl ? 0.25f : 1.0f, step = speed * mul * io.DeltaTime;
        auto key = [](ImGuiKey k) { return ImGui::IsKeyDown(k); };
        for (int a = 0; a < 3; a++) {
            if (key(ImGuiKey_W) || key(ImGuiKey_UpArrow)) cam[a] += f[a] * step;
            if (key(ImGuiKey_S) || key(ImGuiKey_DownArrow)) cam[a] -= f[a] * step;
            if (key(ImGuiKey_D) || key(ImGuiKey_RightArrow)) cam[a] += rgt[a] * step;
            if (key(ImGuiKey_A) || key(ImGuiKey_LeftArrow)) cam[a] -= rgt[a] * step;
        }
        if (key(ImGuiKey_E) || key(ImGuiKey_Space)) cam[2] += step;
        if (key(ImGuiKey_Q)) cam[2] -= step;
        if (ImGui::IsKeyPressed(ImGuiKey_H)) Home();
    }
    frame_++;

    // view
    float at[3] = {cam[0] + f[0], cam[1] + f[1], cam[2] + f[2]}, up[3] = {0, 0, 1};
    M4 vp = Mul(LookAtRH(cam, at, up), PerspectiveRevRH(kFov, (float)W / H, orbit ? std::clamp(orbitDist * 0.01f, 0.001f, kNear) : kNear, kFar));
    float planes[6][4];
    for (int i = 0; i < 6; i++) {
        int col = i / 2; float sgn = (i & 1) ? -1.0f : 1.0f;
        for (int r = 0; r < 4; r++) {
            float c3 = vp.m[r][3];
            planes[i][r] = i < 4 ? c3 + sgn * vp.m[r][col] : (i == 4 ? c3 - vp.m[r][2] : vp.m[r][2]);
        }
        float l = sqrtf(planes[i][0] * planes[i][0] + planes[i][1] * planes[i][1] + planes[i][2] * planes[i][2]);
        for (int r = 0; r < 4; r++) planes[i][r] /= l;
    }

    PERF("ui");
    // visibility (GTA's rule) and requests
    visible = drawn = waiting = grey = holes = holesTex = 0;
    memset(levelCount, 0, sizeof levelCount);
    std::vector<std::pair<int, int>> inst;           // (model, entity)
    std::vector<std::pair<float, int>> want;
    std::vector<LineVert> lines;
    // what choosing needs of an entity or an instance
    struct Seen { int i; const WorldEntity* e; const WorldInstance* q; float x, y, z, radius, lodDist, nearDist; int model, lodLevel; };
    const size_t placed = ents_.size();
    auto look = [&](int i) {
        if ((size_t)i < placed) { const WorldEntity& e = ents_[i]; return Seen{i, &e, nullptr, e.px(), e.py(), e.pz(), e.radius, e.lodDist, e.nearDist, e.model, e.lodLevel}; }
        const WorldInstance& q = insts_[i - placed]; return Seen{i, nullptr, &q, q.pos[0], q.pos[1], q.pos[2], q.radius, q.lodDist, q.nearDist, q.model, 6};
    };
    auto dist = [&](const Seen& e) {
        float dx = e.x - cam[0], dy = e.y - cam[1], dz = e.z - cam[2];
        return sqrtf(dx * dx + dy * dy + dz * dz);
    };
    // load order: rings out from the camera. The near side of the bounds counts, but at most 15 m of the radius,
    // so a large LOD or terrain tile far off does not jump ahead of what is next to the camera.
    auto prio = [&](float d, float radius) { return std::max(0.0f, d - std::min(radius, 15.0f)); };
    auto inFrustum = [&](const Seen& e) {
        float r = e.radius;
        if (e.model >= 0 && models_[e.model].radius > 0) {       // archetype boxes can be missing (merged LODs)
            r = std::max(r, models_[e.model].radius * (e.q ? e.q->reach : MatrixReach(e.e->m)));
            for (auto& p : planes) if (p[0] * e.x + p[1] * e.y + p[2] * e.z + p[3] < -r) return false;
            return true;
        }
        float center[3]; if (e.e) memcpy(center, e.e->center, 12); else memcpy(center, Entity(e.i).center, 12);
        for (auto& p : planes) if (p[0] * center[0] + p[1] * center[1] + p[2] * center[2] + p[3] < -r) return false;
        return true;
    };
    // a loaded model is shown only once its colour textures are on the GPU (or failed / not in the index), so
    // nothing pops in grey: small versions of them all come first (atlas.h). After kTexWait seconds it is shown anyway
    // (fail-safe for a texture that never comes). Models out of view for a moment are looked up again: theirs may be gone
    const double kTexWait = 30.0, now = ImGui::GetTime();
    const float perPixel = 2 * tanf(kFov / 2) / H;                  // metres a pixel covers at 1 m
    auto ask = [&](const Seen& e, float d, float at) {       // what the entity's textures are asked for with
        float px = orbit ? 1e9f : 2 * e.radius / (std::max(d - e.radius, 1.0f) * perPixel);
        WorldModel& m = models_[e.model];
        if (m.imposter) px *= 2;            // one of 8 x 8 pictures, close to its size on the screen: 8 = 2 x what atlas adds
        atlas::SetPriority(at, px);
        if (m.nearFrame != frame_) { m.nearFrame = frame_; m.nearAt = at; m.pixels = px; }
        else { m.nearAt = std::min(m.nearAt, at); m.pixels = std::max(m.pixels, px); }
    };
    const bool texGate = textured && !wire && atlas::state() != atlas::Off && atlas::state() != atlas::Failed;
    auto texOk = [&](WorldModel& m) {
        if (m.texFrame == frame_ || (m.texReady && m.lastUse + 2 >= frame_)) return m.texReady;
        m.texFrame = frame_;
        if (!texGate || now - m.loadTime > kTexWait) return m.texReady = true;
        bool all = true;
        for (auto& s : m.subs) {
            bool bad = false;
            if (!s.blend && s.diffuse && !atlas::Get(s.diffuse, &bad) && !bad) all = false;    // Get also queues it
            if (s.blend) for (uint64_t v : s.layers) { bad = false; if (v && !atlas::Get(v, &bad) && !bad) all = false; }
            if (s.imposter) for (uint64_t v : {s.normals[0], s.mats[0]}) { bad = false; if (v && !atlas::Get(v, &bad) && !bad) all = false; }
            bad = false;
            if (s.maskTex && !atlas::Get(s.maskTex, &bad) && !bad) all = false;
            for (uint64_t v : {s.metalMap, s.metalMap1}) if (bool none; v && !atlas::Metal(v, &bad, &none) && !bad && !none) all = false;
            if (s.vehicleCb) for (uint64_t v : s.vehicleMaps) { bad = false; if (v && !atlas::Get(v, &bad) && !bad) all = false; }
        }
        return m.texReady = all;
    };
    auto ready = [&](int i) {         // a model that will not change any more: shown, failed or none
        const Seen e = look(i); int m = e.model;
        if (m >= 0) { float d = dist(e); ask(e, d, prio(d, e.radius)); models_[m].keep = frame_; }
        return m < 0 || models_[m].state == WorldModel::Failed || (models_[m].state == WorldModel::Loaded && texOk(models_[m]));
    };
    // a child counts for the hand-over only if the camera may see it; a child without an archetype box (radius 0.5 stand-in)
    // has no bounds until its model has been loaded once, so till then it counts. (Not "while it is unloaded": out of view it
    // is never drawn, so it was unloaded, counted again, and the whole group fell back to its coarse model till it was back)
    auto kidSeen = [&](int i) {
        const Seen c = look(i);
        if (c.model >= 0 && models_[c.model].radius <= 0 && models_[c.model].state != WorldModel::Loaded && models_[c.model].state != WorldModel::Failed && c.radius <= 0.5f) return true;
        return inFrustum(c);
    };
    auto touch = [&](const WorldModel& m) {
        for (auto& s : m.subs) {
            if (s.diffuse && !s.blend) atlas::Get(s.diffuse);
            if (s.blend) for (uint64_t v : s.layers) if (v) atlas::Get(v);
            if (s.maskTex) atlas::Get(s.maskTex);
            if (s.glowMap) atlas::Get(s.glowMap); for (uint64_t v : {s.glowScreen, s.glowOver}) if (v) atlas::Get(v);
            if (s.imposter) atlas::Get(s.mats[0]);
            for (uint64_t v : {s.metalMap, s.metalMap1}) if (bool bad, none; v) atlas::Metal(v, &bad, &none);
            for (uint64_t v : s.normals) if (v) atlas::Get(v);
        }
    };
    // GTA's LOD tree: a root is drawn within its lodDist; a parent hands over to its children within its
    // childLodDist, but only once every child's model is ready, so the parent never leaves a hole.
    struct Pick1 { int i; float d; int model; float radius; int16_t lodLevel; bool seen; };
    std::vector<std::pair<int, float>> stack; std::vector<Pick1> draw; std::vector<int> instead;      // instead: parents back for a child that is missing, whole at once
    struct Cells { int from, to; };
    std::vector<Cells> spans;                         // the cells near enough, cut into pieces for the threads
    std::vector<int> casters;                         // entities that may cast ray traced shadows (near, not tiny)
    bool wantCasters = rtTargets_ && rtShadows && textured && !wire;
    for (int b = 0; b < kBands && gridW_ > 0 && isolatedInterior.empty(); b++) {
        float R = bandMax_[b] * lodScale;
        if (R <= 0) continue;
        int base = b * gridW_ * gridH_;
        int x0 = std::max(0, (int)floorf((cam[0] - R - gridMin_[0]) / cellSize_)), x1 = std::min(gridW_ - 1, (int)floorf((cam[0] + R - gridMin_[0]) / cellSize_));
        int y0 = std::max(0, (int)floorf((cam[1] - R - gridMin_[1]) / cellSize_)), y1 = std::min(gridH_ - 1, (int)floorf((cam[1] + R - gridMin_[1]) / cellSize_));
        for (int cy = y0; cy <= y1; cy++) {
            float cy0 = gridMin_[1] + cy * cellSize_, dy = std::max({0.0f, cy0 - cam[1], cam[1] - (cy0 + cellSize_)});
            for (int cx = x0; cx <= x1; cx++) {
                int c = base + cy * gridW_ + cx;
                if (cellStart_[c] == cellStart_[c + 1]) continue;
                float cx0 = gridMin_[0] + cx * cellSize_, dx = std::max({0.0f, cx0 - cam[0], cam[0] - (cx0 + cellSize_)});
                float reach = cellMaxLod_[c] * lodScale;
                if (dx * dx + dy * dy >= reach * reach) continue;     // nothing in this cell is near enough
                for (int k = cellStart_[c]; k < cellStart_[c + 1]; k += 1024) spans.push_back({k, std::min(k + 1024, cellStart_[c + 1])});
            }
        }
    }
    auto casts = [&](const Seen& e, float d) { return wantCasters && e.model >= 0 && d <= rtDistance + e.radius && !(e.radius > 0 && e.radius < d * 0.004f); };
    auto ofScript = [&](size_t i) { const size_t r = file_.which.empty() ? i : file_.which[i]; return r >> 2 < instScript_.size() ? instScript_[r >> 2] >> (r & 3) * 2 & 3 : 0; };
    {   // Most entities have no children: whether they are drawn is settled here. The others go through the tree below
        struct Found { std::vector<std::pair<int, float>> up; std::vector<Pick1> draw; std::vector<int> cast; };
        const size_t per = 8, n = (spans.size() + per - 1) / per;
        static std::vector<Found> found; if (found.size() < n) found.resize(n);
        FramePool::Get().Run(n, [&](size_t job) {
            Found& o = found[job]; o.up.clear(); o.draw.clear(); o.cast.clear();
            for (size_t s = job * per; s < std::min(spans.size(), (job + 1) * per); s++) for (int k = spans[s].from; k < spans[s].to; k++) {
                if (k + 8 < spans[s].to) { const size_t z = (size_t)cellRoots_[k + 8]; _mm_prefetch(z < placed ? (const char*)&ents_[z] : (const char*)&insts_[z - placed], _MM_HINT_T0); }
                int r = cellRoots_[k];
                const Seen e = look(r);
                if ((e.q || e.e->hasM) && (!instances || finestLevel > 0)) continue;
                if (e.e && e.e->inside && (!interiors || finestLevel > 0)) continue;
                if (e.e && Gone(e.e->script)) continue;
                float d = dist(e);
                if (!(d < e.lodDist * lodScale && d >= e.nearDist * lodScale)) continue;
                if (e.q && scripts < 2 && Gone(ofScript((size_t)r - placed))) continue;
                if (e.e && kidStart_[r + 1] > kidStart_[r]) { o.up.push_back({r, d}); continue; }
                if (e.e && e.e->children > 0 && e.lodLevel > finestLevel && d < e.e->childLod * lodScale) continue;      // (see below)
                o.draw.push_back({r, d, e.model, e.radius, (int16_t)e.lodLevel, inFrustum(e)});
                if (casts(e, d)) o.cast.push_back(r);
            }
        });
        for (size_t j = 0; j < n; j++) {
            stack.insert(stack.end(), found[j].up.begin(), found[j].up.end());
            draw.insert(draw.end(), found[j].draw.begin(), found[j].draw.end());
            casters.insert(casters.end(), found[j].cast.begin(), found[j].cast.end());
        }
    }
    PERF("scan");
    while (!stack.empty()) {
        auto [i, d] = stack.back(); stack.pop_back();
        const Seen e = look(i);              // (always a placed one: instances have no children and are nobody's)
        int k0 = kidStart_[i], k1 = kidStart_[i + 1];
        bool split = k1 > k0 && e.lodLevel > finestLevel && d < e.e->childLod * lodScale;
        // without what scripts load: a parent whose children all are of that kind stays in their place, as in the game until they come
        auto gone = [&](int c) { return Gone(ents_[c].script); };
        if (split && scripts < 2) { bool any = false; for (int k = k0; k < k1 && !any; k++) any = !gone(kids_[k]); split = any; }
        // In the game the coarse maps reach further than the detailed ones (their streaming boxes: 355 m and more past their
        // contents against 75), so what stands in is there all the time. So here: a parent that handed over stays loaded, its
        // textures small, for when a child comes into view that is not
        if (split && e.model >= 0 && d < e.radius + 600.0f && models_[e.model].state == WorldModel::Loaded) {
            WorldModel& m = models_[e.model];
            m.lastUse = frame_;
            if ((frame_ + (uint64_t)e.model) % 8 == 0) { atlas::SetPriority(prio(d, e.radius), 0); touch(m); }
        }
        if (split && inFrustum(e)) {
            bool all = true, any = false;
            for (int k = k0; k < k1; k++) {
                int c = kids_[k];
                if (gone(c) || !kidSeen(c)) continue;          // out of view: not loaded for the hand-over
                if (!fades_.empty()) if (auto& b = fades_[c / kFadeBlock]; b && b->f[c % kFadeBlock].in) any = true;       // (its own place was covered a moment ago)
                if (ready(c)) any = true;
                else {
                    all = false;
                    if (const Seen q = look(c); models_[q.model].state == WorldModel::None) want.push_back({prio(dist(q), q.radius), q.model});
                }
            }
            if (!all && any) { FadeBlock* b = fades_.empty() ? nullptr : fades_[i / kFadeBlock].get(); if (!b || b->f[i % kFadeBlock].a <= 0) instead.push_back(i); }
            if (all) { for (int k = k0; k < k1; k++) if (!gone(kids_[k])) stack.push_back({kids_[k], dist(look(kids_[k]))}); continue; }
        } else if (split) {
            for (int k = k0; k < k1; k++) if (!gone(kids_[k])) stack.push_back({kids_[k], dist(look(kids_[k]))});
            continue;
        }
        // children not linked (parent unknown): plain distance band, the children draw themselves as roots
        if (k1 == k0 && e.e->children > 0 && e.lodLevel > finestLevel && d < e.e->childLod * lodScale) continue;
        draw.push_back({i, d, e.model, e.radius, (int16_t)e.lodLevel, inFrustum(e)});
        if (casts(e, d)) casters.push_back(i);
    }
    PERF("tree");
    static const bool kNoRain = [] { const char* v = getenv("TTPF_RAIN"); return v && atof(v) == 0; }();      // testing aid
    static const float kHeavy = [] { const char* v = getenv("TTPF_RAIN"); return v ? (float)atof(v) : -1.0f; }();
    wet_ = rainOn && !kNoRain && !orbit && textured && !wire && rainVs_ && (kHeavy > 0 || timecycle.Var(weather, "rain.on", 0) > 0); const bool added = timecycle.Var(weather, "rain.added", -1) > 0;
    heavy_ = !wet_ ? 0 : kHeavy > 0 ? kHeavy : added ? timecycle.Var(weather, "rain.added", 0) : timecycle.Get("gpu_fx_heaviness", 0);
    std::vector<int> above; const bool look4roofs = wet_ && !roofAsked_ && (roofDue_-- <= 0 || roofZ_.empty() || fabsf(cam[0] - roofAt_[0] - kRoofSize / 2) > 6 || fabsf(cam[1] - roofAt_[1] - kRoofSize / 2) > 6);
    if (look4roofs) {
        roofDue_ = 30; const float R = kRoofSize * 0.75f;
        for (auto& p : draw) {
            if (p.model < 0) continue; const Seen e = look(p.i); if (fabsf(e.x - cam[0]) > R + e.radius || fabsf(e.y - cam[1]) > R + e.radius) continue;
            WorldModel& m = models_[p.model]; m.lastUse = frame_; above.push_back(p.i); if (m.state == WorldModel::None && !p.seen) want.push_back({prio(p.d, p.radius) + 20, p.model});
        }
    }
    // cross-fade: an entity chosen to draw (and ready) fades in over kFade seconds, one no longer chosen fades out
    // over the same time while still drawn; out-of-view entities fade too, so turning the camera shows no fades.
    // What goes stays whole until what comes has had the time to be whole: fading both at once, any change of mind halfway
    // (a child coming into view that is not loaded: up to 8 in a row) left buildings one could see through
    if (const size_t n = (entityCount() + kFadeBlock - 1) / kFadeBlock; fades_.size() != n) { fades_.clear(); fades_.resize(n); fadeList_.clear(); }
    static const float kFade = [] { const char* v = getenv("TTPF_FADE_SECONDS"); float f = v ? (float)atof(v) : 0;
                                    return f > 0 ? f : 0.5f; }();         // testing aid: a slower fade
    const float fstep = orbit ? 1.0f : std::clamp(io.DeltaTime / kFade, 0.0f, 1.0f);   // a lone model has nothing to fade from
    const uint32_t fr = (uint32_t)frame_ & 0x7FFFFFFF;
    auto markOn = [&](int i) {
        Fade& x = FadeOf(i);
        if (x.seen == fr) return;
        x.seen = fr;
        if (!x.in) { x.in = 1; fades_[i / kFadeBlock]->used++; fadeList_.push_back(i); }
        x.a = std::min(1.0f, x.a + fstep); x.hold = kFade;
    };
    {   // those out of view, three in four, only go on being there: on the threads. New ones are entered here, one after another
        static std::vector<std::vector<int>> fresh; const size_t per = 4096, jobs = (draw.size() + per - 1) / per; if (fresh.size() < jobs) fresh.resize(jobs);
        FramePool::Get().Run(jobs, [&](size_t j) {
            fresh[j].clear();
            for (size_t k = j * per, end = std::min(draw.size(), k + per); k < end; k++) {
                if (k + 16 < end && draw[k + 16].model >= 0) _mm_prefetch((const char*)&models_[draw[k + 16].model].state, _MM_HINT_T0);
                if (k + 8 < end) if (auto& b = fades_[draw[k + 8].i / kFadeBlock]) _mm_prefetch((const char*)&b->f[draw[k + 8].i % kFadeBlock], _MM_HINT_T0);
                const Pick1& p = draw[k]; if (p.seen || p.model < 0) continue; const WorldModel& m = models_[p.model]; auto& b = fades_[p.i / kFadeBlock]; Fade* x = b ? &b->f[p.i % kFadeBlock] : nullptr;
                if (m.state != WorldModel::Loaded || !m.texReady) { if (x && x->in) x->a = x->hold = 0; continue; }
                if (!x || !x->in) { fresh[j].push_back(p.i); continue; }
                if (x->seen != fr) { x->seen = fr; x->a = std::min(1.0f, x->a + fstep); x->hold = kFade; }
            }
        });
        for (size_t j = 0; j < jobs; j++) for (int i : fresh[j]) markOn(i);
    }
    for (size_t pk = 0; pk < draw.size(); pk++) {
        if (!draw[pk].seen) continue;
        // (models and fades lie all over the memory: fetched ahead)
        if (pk + 24 < draw.size()) { const Pick1& a = draw[pk + 24]; if (a.model >= 0) { const char* p = (const char*)&models_[a.model]; for (size_t o = offsetof(WorldModel, state) & ~63ull; o < offsetof(WorldModel, castUse); o += 64) _mm_prefetch(p + o, _MM_HINT_T0); } }
        if (pk + 12 < draw.size()) { const int a = draw[pk + 12].i; if (auto& b = fades_[a / kFadeBlock]) _mm_prefetch((const char*)&b->f[a % kFadeBlock], _MM_HINT_T0); }
        const int i = draw[pk].i; const float d = draw[pk].d; Seen e{}; e.i = i; e.model = draw[pk].model; e.radius = draw[pk].radius; e.lodLevel = draw[pk].lodLevel;
        if (e.model >= 0) {
            WorldModel& m = models_[e.model];
            ask(e, d, prio(d, e.radius));
            if (m.state == WorldModel::Loaded && texOk(m)) markOn(i);
            else if (auto& b = fades_[i / kFadeBlock]; b && b->f[i % kFadeBlock].in) { Fade& x = b->f[i % kFadeBlock]; x.a = x.hold = 0; }       // back in view without its textures: comes in again with them
        }
        visible++;
        levelCount[std::clamp((int)e.lodLevel, 0, 7)]++;
        if (e.model < 0) { if (showMissing && lines.size() + 24 < kLineCap) AddBox(lines, Entity(i), (size_t)i < src_.size() ? &src_[i] : nullptr, 0xA04060FFu); continue; }
        WorldModel& m = models_[e.model];
        m.lastUse = frame_;
        // As the game's map files, the far picture comes first: a LOD model that is all there is to draw goes before details,
        // which take its place once they are complete
        const float at = e.lodLevel > 0 && e.lodLevel < 6 ? prio(d, e.radius) - 1e5f : prio(d, e.radius);
        ask(e, d, at);
        if (m.state == WorldModel::Loaded && texOk(m)) inst.push_back({e.model, i});
        else if (m.state == WorldModel::Loaded) { waiting++; holesTex += e.lodLevel > 0 && e.lodLevel < 6; }   // textures on the way
        else {
            holes += e.lodLevel > 0 && e.lodLevel < 6 && m.state != WorldModel::Failed;
            if (m.state != WorldModel::Failed) waiting++;
            if (m.state == WorldModel::None) want.push_back({at, e.model});
            if (showMissing && lines.size() + 24 < kLineCap) AddBox(lines, Entity(i), (size_t)i < src_.size() ? &src_[i] : nullptr, m.state == WorldModel::Failed ? 0xA04060FFu : 0x80C0C0C0u);
        }
    }
    PERF("chosen");
    static const bool kSizes = getenv("TTPF_COUNT") != nullptr; if (kSizes && frame_ % 240 == 0) { static FILE* f = fopen((std::string(getenv("TTPF_COUNT")) + ".sizes").c_str(), "w"); if (f) { size_t s = 0; for (auto& p : draw) s += p.seen; fprintf(f, "near enough %zu, of them in view %zu, fading list %zu, casters %zu, spans %zu, wanted %zu\n", draw.size(), s, fadeList_.size(), casters.size(), spans.size(), want.size()); fflush(f); } }
    for (int i : instead) if (Fade& x = FadeOf(i); x.seen == fr) x.a = 1;
    {   // fading out: drawn until transparent. The threads find them, few of many
        static std::vector<std::vector<int>> going; const size_t per = 8192, jobs = isolatedInterior.empty() ? (fadeList_.size() + per - 1) / per : 0; if (going.size() < jobs) going.resize(jobs);
        FramePool::Get().Run(jobs, [&](size_t j) {
            going[j].clear();
            for (size_t k = j * per, end = std::min(fadeList_.size(), k + per); k < end; k++) {
                if (k + 12 < end) { const int n = fadeList_[k + 12]; _mm_prefetch((const char*)&fades_[n / kFadeBlock]->f[n % kFadeBlock], _MM_HINT_T0); }
                if (const int i = fadeList_[k]; fades_[i / kFadeBlock]->f[i % kFadeBlock].seen != fr) going[j].push_back((int)k);
            }
        });
        for (size_t j = jobs; j-- > 0;) for (size_t q = going[j].size(); q-- > 0;) {       // from the end: the last takes the place of one that is gone
            const int k = going[j][q], i = fadeList_[k]; Fade& x = FadeOf(i);
            if (x.hold > 0) x.hold -= std::max(io.DeltaTime, 1e-4f); else x.a -= fstep;
            if (x.a <= 0) { x.a = 0; x.in = 0; if (auto& b = fades_[i / kFadeBlock]; !--b->used) b.reset(); fadeList_[k] = fadeList_.back(); fadeList_.pop_back(); continue; }
            const Seen e = look(i);
            if (e.model >= 0 && models_[e.model].state == WorldModel::Loaded && inFrustum(e)) {
                models_[e.model].lastUse = frame_;
                inst.push_back({e.model, i});
            }
        }
    }
    static FILE* fadeLog = [] { const char* v = getenv("TTPF_FADE_LOG"); return v ? fopen(v, "w") : nullptr; }();
    // testing aid: SEEN-THROUGH, a second at a time: places covered within the last second that are not now, by the finest model there and what
    // stands in for it; how many in a frame, and how much is open of them together
    if (fadeLog) {
        static std::vector<double> full; full.resize(ents_.size()); static double told = now, open = 0; static int cases = 0, frames = 0;
        auto stateOf = [&](int i, float& lo, float& hi) { auto& b = fades_[i / kFadeBlock]; if (!b) return false; const Fade& x = b->f[i % kFadeBlock]; if (!x.in || x.a <= 0) return false; if (x.seen == fr) lo = std::max(lo, x.a); else hi = std::max(hi, x.a); return true; };
        for (int i : fadeList_) if ((size_t)i < ents_.size() && FadeOf(i).a >= 1) full[i] = now;
        for (int i : fadeList_) {
            if ((size_t)i >= ents_.size() || FadeOf(i).a >= 1) continue; const Seen e = look(i); if (e.model < 0 || !(e.e->parent >= 0 || kidStart_[i + 1] > kidStart_[i]) || !inFrustum(e)) continue;
            bool finer = false; float t1 = 0, t2 = 0; for (int k = kidStart_[i]; k < kidStart_[i + 1] && !finer; k++) finer = stateOf(kids_[k], t1, t2); if (finer) continue;
            float lo = 0, hi = 0; bool was = false; for (int p = i; p >= 0; p = ents_[p].parent) { stateOf(p, lo, hi); was |= now - full[p] < 1; }
            if (const float o = 1 - lo - hi; was && o > 0.03f) { cases++; open += o; }
        }
        frames++; if (now - told > 1) { fprintf(fadeLog, "%.1f SEEN-THROUGH %.2f %.2f\n", now, (double)cases / frames, open / frames); fflush(fadeLog); cases = frames = 0; open = 0; told = now; }
    }
    PERF("choose");
    // grass batches: every record of a batch near enough is placed (decoded once into matrices, kept while used);
    // each fades out by dithering between the batch's fade start and end distances (x grassScale)
    std::vector<Inst> gInst;
    struct Field { int b; float d2; }; std::vector<Field> fields;
    grassDrawn = 0;
    if (isolatedInterior.empty() && grass && instances && !wire && !grass_.empty()) {
        const float gs = std::max(0.05f, grassScale);
        // (the whole map's batches are looked through: in pieces, on the threads)
        const size_t per = 8192, pieces = (grass_.size() + per - 1) / per;
        static std::vector<std::vector<Field>> close; if (close.size() < pieces) close.resize(pieces);
        FramePool::Get().Run(pieces, [&](size_t job) {
        close[job].clear();
        for (size_t b = job * per; b < std::min(grass_.size(), (job + 1) * per); b++) {
            const GrassBatch& g = grass_[b];
            if (g.model < 0 || (b < grassScript_.size() && Gone(grassScript_[b]))) continue;
            float end = g.fadeEnd * gs;
            float dx = std::max({0.0f, g.lo[0] - cam[0], cam[0] - g.hi[0]}), dy = std::max({0.0f, g.lo[1] - cam[1], cam[1] - g.hi[1]}),
                  dz = std::max({0.0f, g.lo[2] - cam[2], cam[2] - g.hi[2]});
            float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 >= end * end) continue;
            bool out = false;
            for (auto& p : planes) {
                float c = 0, r = 0;
                for (int a = 0; a < 3; a++) { c += p[a] * (g.lo[a] + g.hi[a]) * 0.5f; r += fabsf(p[a]) * (g.hi[a] - g.lo[a]) * 0.5f; }
                if (c + p[3] + r + 2.0f < 0) { out = true; break; }
            }
            if (!out) close[job].push_back({(int)b, d2});
        } });
        for (size_t p = 0; p < pieces; p++) for (auto [b, d2] : close[p]) {
            const GrassBatch& g = grass_[b];
            WorldModel& m = models_[g.model];
            if (m.state == WorldModel::None) { m.lastUse = frame_; want.push_back({sqrtf(d2), g.model}); continue; }
            atlas::SetPriority(sqrtf(d2));
            if (m.nearFrame != frame_ || m.nearAt > sqrtf(d2)) { m.nearFrame = frame_; m.nearAt = sqrtf(d2); m.pixels = 1e9f; }
            const bool shown = m.state == WorldModel::Loaded && texOk(m);
            m.lastUse = frame_;
            if (shown) fields.push_back({b, d2});
        }
        static std::vector<std::vector<Inst>> placed; if (placed.size() < fields.size()) placed.resize(fields.size());
        std::atomic<long long> decoded{0};
        FramePool::Get().Run(fields.size(), [&](size_t job) {
            std::vector<Inst>& out = placed[job]; out.clear();
            const size_t b = fields[job].b; const GrassBatch& g = grass_[b]; const WorldModel& m = models_[g.model];
            const float end = g.fadeEnd * gs;
            GrassCache& gc = grassCache_[b];
            gc.lastUse = frame_;
            if (gc.m.empty()) {
                gc.m.resize((size_t)g.count * 13);
                const uint8_t* r = grassRec_ + g.first * 16;
                for (uint32_t j = 0; j < g.count; j++, r += 16) {
                    uint16_t u[3]; memcpy(u, r, 6);
                    float* o = &gc.m[(size_t)j * 13];
                    float p[3];
                    for (int a = 0; a < 3; a++) p[a] = g.lo[a] + (g.hi[a] - g.lo[a]) * (u[a] / 65535.0f);
                    float nx = r[6] / 127.5f - 1, ny = r[7] / 127.5f - 1, nz = sqrtf(std::max(0.0f, 1 - nx * nx - ny * ny));
                    float t = std::clamp(g.orient, 0.0f, 1.0f);           // orient to the ground normal
                    float z[3] = {nx * t, ny * t, nz * t + (1 - t)}; Norm(z);
                    uint32_t hsh = (uint32_t)(b * 2654435761u) ^ (j * 2246822519u) ^ (uint32_t)u[0] * 3266489917u;
                    hsh ^= hsh >> 15; hsh *= 2246822519u; hsh ^= hsh >> 13;
                    float ang = (hsh & 0xFFFF) * (6.2831853f / 65536.0f);   // random turn about the normal
                    float x[3] = {cosf(ang), sinf(ang), 0};
                    float dd = x[0] * z[0] + x[1] * z[1];
                    for (int a = 0; a < 3; a++) x[a] -= z[a] * dd;
                    Norm(x);
                    float y[3] = {z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]};
                    float sc = g.s0 + (g.s1 - g.s0) * (r[11] / 255.0f);
                    for (int a = 0; a < 3; a++) { o[a * 4] = x[a] * sc; o[a * 4 + 1] = y[a] * sc; o[a * 4 + 2] = z[a] * sc; o[a * 4 + 3] = p[a]; }
                    uint32_t tint = r[8] | (uint32_t)r[9] << 8 | (uint32_t)r[10] << 16 | 180u << 24;
                    memcpy(&o[12], &tint, 4);
                }
                decoded += g.count;
            }
            float start = std::min(g.fadeStart * gs, end - 0.01f), span = end - start;
            float rad = std::max(0.5f, m.radius * std::max(g.s0, g.s1));
            for (uint32_t j = 0; j < g.count; j++) {
                const float* o = &gc.m[(size_t)j * 13];
                float ex = o[3] - cam[0], ey = o[7] - cam[1], ez = o[11] - cam[2];
                float d = sqrtf(ex * ex + ey * ey + ez * ez);
                if (d >= end) continue;
                bool vis = true;
                for (auto& p : planes) if (p[0] * o[3] + p[1] * o[7] + p[2] * o[11] + p[3] < -rad) { vis = false; break; }
                if (!vis) continue;
                Inst q; memcpy(q.r, o, 48); memcpy(&q.tint, &o[12], 4);
                q.fade = d > start ? std::min(1.0f, (d - start) / span) : 0.0f;
                if (q.fade >= 0.999f) continue;
                out.push_back(q);
            }
        });
        grassCached_ += decoded;
        for (size_t f = 0; f < fields.size(); f++) {
            for (size_t j = 0; j < placed[f].size(); j++) inst.push_back({grass_[fields[f].b].model, -1 - (int)(gInst.size() + j)});
            gInst.insert(gInst.end(), placed[f].begin(), placed[f].end());
        }
        grassDrawn = (int)gInst.size();
        if (grassCached_ > 6000000) {          // ~310 MB of matrices: drop batches not used for a while
            for (auto& gc : grassCache_)
                if (!gc.m.empty() && gc.lastUse + 120 < frame_) { grassCached_ -= gc.m.size() / 13; std::vector<float>().swap(gc.m); }
        }
    }
    PERF("grass");
    if (pickAt[0] >= 0 && (pickCalm_ = waiting == 0 && drawn + visible > 0 ? pickCalm_ + 1 : 0) > 40) {
        pick = true; pickX = pickAt[0]; pickY = pickAt[1]; pickAt[0] = -1;
    }
    // Project replacements retain their source LOD relationships when explicitly linked.
    if(!project.items.empty()) {
        const auto& suppressed=projectSuppressed_;
        inst.erase(std::remove_if(inst.begin(),inst.end(),[&](const auto& v){ return suppressed.count(v.second)!=0; }),inst.end());
        casters.erase(std::remove_if(casters.begin(),casters.end(),[&](int i){ return suppressed.count(i)!=0; }),casters.end());
        struct Preview { WorldEntity e{}; float d=0; bool visible=false, ready=false, eligible=false, split=false; };
        std::vector<Preview> preview(project.items.size());
        for(size_t p=0;p<preview.size();p++) {
            auto& q=project.items[p]; if(q.model<0 || q.hidden || q.removed || !ProjectVisible(q)) continue;
            auto& v=preview[p]; v.e=Entity((int)(entityCount()+p));
            float dx=v.e.px()-cam[0],dy=v.e.py()-cam[1],dz=v.e.pz()-cam[2];
            v.d=sqrtf(dx*dx+dy*dy+dz*dz);
            v.visible=v.d<=(q.archetype.empty()?std::max(1500.0f,v.e.lodDist):v.e.lodDist)*lodScale;
            for(auto& plane:planes) if(plane[0]*v.e.center[0]+plane[1]*v.e.center[1]+plane[2]*v.e.center[2]+plane[3]<-v.e.radius) v.visible=false;
        }
        for(size_t p=0;p<preview.size();p++) {
            auto& q=project.items[p]; auto& v=preview[p];
            if(q.model<0 || q.hidden || q.removed || !ProjectVisible(q)) continue;
            v.eligible=true;
            for(int parent=q.lodChild ? q.parent : -1;parent>=0;) {
                auto& pv=preview[parent]; auto& pq=project.items[parent];
                if(pq.model<0 || pq.hidden || pq.removed || pv.d>=pv.e.childLod*lodScale) { v.eligible=false; break; }
                parent=pq.lodChild ? pq.parent : -1;
            }
            if(!v.eligible || !v.visible) continue;
            auto& m=models_[q.model]; Seen se{(int)(entityCount()+p),nullptr,nullptr,v.e.px(),v.e.py(),v.e.pz(),v.e.radius,v.e.lodDist,0,q.model,0};
            ask(se,v.d,prio(v.d,v.e.radius)); m.lastUse=frame_;
            v.ready=m.state==WorldModel::Loaded && texOk(m);
            if(m.state==WorldModel::None) want.push_back({prio(v.d,v.e.radius),q.model});
        }
        // A coarse model stays visible until its visible linked children are ready.
        std::vector<bool> any(preview.size(),false),all(preview.size(),true);
        for(size_t p=0;p<preview.size();p++) {
            const auto& q=project.items[p]; const auto& v=preview[p];
            if(q.lodChild && q.parent>=0 && v.eligible && v.visible) { any[q.parent]=true; all[q.parent]=all[q.parent] && v.ready; }
        }
        for(size_t p=0;p<preview.size();p++) {
            auto& v=preview[p]; auto& q=project.items[p];
            if(!v.eligible || !v.visible || !v.ready || (any[p] && all[p])) continue;
            bool blocked=false;
            if(q.lodChild && q.parent>=0 && !all[q.parent]) blocked=true;
            if(blocked) continue;
            int i=(int)(entityCount()+p); inst.push_back({q.model,i});
            if(wantCasters && v.d<rtDistance+v.e.radius) casters.push_back(i);
        }
    }
    collisionCandidates.clear();
    if(collectCollisionCandidates) {
        std::vector<std::pair<float,int>> collisionNear;
        for(auto [model,id]:inst) if(id>=0 && model>=0 && (size_t)model<models_.size()) {
            auto e=Entity(id); float d=0;
            for(int a=0;a<3;a++) { float x=e.center[a]-cam[a]; d+=x*x; }
            collisionNear.push_back({d,id});
        }
        std::sort(collisionNear.begin(),collisionNear.end());
        for(size_t i=0;i<std::min<size_t>(256,collisionNear.size());i++) collisionCandidates.push_back(collisionNear[i].second);
    }
    if(groundPending) {
        groundPending=false; groundReady=false;
        if(editSelected>=0) {
            auto e=Entity(editSelected); float origin[3]={e.px(),e.py(),e.pz()+1000}, down[3]={0,0,-1};
            std::unordered_set<int> excluded;
            for(int id:editSelection) { excluded.insert(id); if(int p=ProjectIndex(id);p>=0) excluded.insert(project.items[p].source); }
            std::vector<std::pair<int,int>> candidates;
            for(auto v:inst) if(!excluded.count(v.second)) candidates.push_back(v);
            auto oldHits=std::move(hits); int oldSel=hitSel,oldPicks=picks; bool oldNew=pickNew;
            Pick(down,candidates,gInst.empty()?nullptr:gInst[0].r,sizeof(Inst),origin);
            if(hitSel>=0 && !hits[hitSel].soft) { groundZ=hits[hitSel].pos[2]; groundReady=true; }
            hits=std::move(oldHits); hitSel=oldSel; picks=oldPicks; pickNew=oldNew;
            if(!groundReady) projectError="No loaded solid surface beneath the selection.";
        }
    }
    if (pick) {
        float ty = tanf(kFov / 2), x = (pickX * 2 - 1) * ty * W / H, y = (1 - pickY * 2) * ty;
        float u[3] = {-sinf(pitch) * cosf(yaw), -sinf(pitch) * sinf(yaw), cosf(pitch)}, dir[3];
        for (int a = 0; a < 3; a++) dir[a] = f[a] + rgt[a] * x + u[a] * y;
        Norm(dir);
        Pick(dir, inst, gInst.empty() ? nullptr : gInst[0].r, sizeof(Inst));
        SelectEntity(hitSel>=0 ? hits[hitSel].entity : -1, ImGui::GetIO().KeyCtrl);
    }
    if(showMapExtents) {
        for(const auto& map:project.maps) {
            editor::Vec lo={1e30f,1e30f,1e30f},hi={-1e30f,-1e30f,-1e30f}; bool any=false;
            for(int i:map.entities) {
                if(i<0 || (size_t)i>=project.items.size() || project.items[i].removed) continue;
                const auto& item=project.items[i];
                auto b=BoundsFor((int)entityCount()+i);
                for(int n=0;n<8;++n) {
                    editor::Vec v{}; for(int k=0;k<3;++k) v[k]=(n&(1<<k))?b.bmax[k]:b.bmin[k];
                    v=editor::TransformPoint(item.matrix,v);
                    for(int k=0;k<3;++k) {lo[k]=std::min(lo[k],v[k]); hi[k]=std::max(hi[k],v[k]);}
                    any=true;
                }
            }
            if(!any || lines.size()+48>=kLineCap) continue;
            WorldEntity e{}; WorldEntitySrc b{};
            for(int k=0;k<3;++k) {e.m[k*4+k]=1; b.bmin[k]=lo[k]; b.bmax[k]=hi[k];}
            AddBox(lines,e,&b,0xFF60D0FFu);
            for(int k=0;k<3;++k) {b.bmin[k]-=map.streamingDistance; b.bmax[k]+=map.streamingDistance;}
            AddBox(lines,e,&b,0xFF90A060u);
        }
    }
    if(showInteriorGuides || showPortalNormals) for(const auto& interior:project.interiors) {
        if(!isolatedInterior.empty() && isolatedInterior!=interior.id) continue;
        if(showInteriorGuides) for(const auto& room:interior.rooms) {
            if(!isolatedRoom.empty() && isolatedInterior==interior.id && isolatedRoom!=room.id) continue;
            auto m=editor::RoomWorld(interior,room);
            WorldEntity e{}; memcpy(e.m,m.data(),48);
            WorldEntitySrc b{};
            for(int a=0;a<3;++a) {b.bmin[a]=-room.half[a]; b.bmax[a]=room.half[a];}
            if(lines.size()+24<kLineCap) AddBox(lines,e,&b,0xFF70D0FFu);
        }
        if(showInteriorGuides) for(const auto& portal:interior.portals) for(int i=0;i<4;++i) {
            if(lines.size()+2>=kLineCap) break;
            auto a=editor::TransformPoint(interior.world,portal.vertices[i]);
            auto b=editor::TransformPoint(interior.world,portal.vertices[(i+1)%4]);
            lines.push_back({{a[0],a[1],a[2]},0xFF80FF80u});
            lines.push_back({{b[0],b[1],b[2]},0xFF80FF80u});
        }
        if(showPortalNormals) for(const auto& portal:interior.portals) {
            if(lines.size()+2>=kLineCap) break;
            editor::Vec center{},u{},v{};
            for(auto p:portal.vertices) {p=editor::TransformPoint(interior.world,p); for(int k=0;k<3;++k) center[k]+=p[k]*.25f;}
            auto a=editor::TransformPoint(interior.world,portal.vertices[0]);
            auto b=editor::TransformPoint(interior.world,portal.vertices[1]);
            auto c=editor::TransformPoint(interior.world,portal.vertices[2]);
            for(int k=0;k<3;++k) {u[k]=b[k]-a[k]; v[k]=c[k]-a[k];}
            auto normal=editor::Unit({u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]});
            LineVert from{},to{}; from.c=to.c=0xFF40A0FFu;
            for(int k=0;k<3;++k) {from.p[k]=center[k]; to.p[k]=center[k]+normal[k]*2;}
            lines.push_back(from); lines.push_back(to);
        }
    }
    if(!editSelection.empty()) {
        for(int id:editSelection) {
            if(lines.size()+24>=kLineCap) break;
            auto e=Entity(id); auto b=BoundsFor(id); AddBox(lines,e,&b,id==editSelected ? 0xFF00E0FFu : 0xFF60A0FFu);
        }
    } else if (hitSel >= 0 && hitSel < (int)hits.size()) {
        const WorldHit& q = hits[hitSel];
        WorldEntity e; memcpy(e.m, q.m, 48); e.radius = 0;
        WorldEntitySrc b; memcpy(b.bmin, q.mn, 12); memcpy(b.bmax, q.mx, 12);
        if (lines.size() + 24 >= kLineCap) lines.resize(kLineCap - 24);
        AddBox(lines, e, &b, 0xFF00E0FFu);
    }
    // the draw pass below asks again, for what was set here
    auto askAs = [&](const WorldModel& m) { if (m.nearFrame == frame_) atlas::SetPriority(m.nearAt, m.pixels); else atlas::SetPriority(FLT_MAX); };
    std::sort(want.begin(), want.end());
    want_.clear();
    wantPrio_.clear();
    for (auto& [d, m] : want) if (std::find(want_.begin(), want_.end(), m) == want_.end()) { want_.push_back(m); wantPrio_.push_back(d); if (want_.size() >= 64) break; }
    if (evictDue_ && ((frame_ & 7) == 0 && gpuBytes + rt::Bytes() > kModelBudget || (frame_ & 31) == 0) || (frame_ % 32 == 0 && atlas::Short())) { Evict(); evictDue_ = false; }      // (looks through every model)
    for (int i : casters) models_[ModelOf(i)].castUse = frame_;
    if (frame_ % 16 == 0) loaded = failed = 0;
    if (frame_ % 16 == 0) for (auto& m : models_) { loaded += m.state == WorldModel::Loaded; failed += m.state == WorldModel::Failed && !m.empty; }
    if (gpuBytes + rt::Bytes() > kModelBudget + std::min(rt::Bytes(), (size_t)768 << 20)) Evict();

    PERF("count");
    EnsureTarget(W, H);
    if (!srv_) return;
    struct Lod { uint8_t level; uint16_t change; }; static std::vector<Lod> lods;      // of each of inst
    {   // by model, then by entity: a radix sort, as the pairs' own order
        // key: model 20 bits, level of detail 2, entity 32, how far the change from one level to the next is 10 (0: none; to 511 coming, from 512 going)
        static std::vector<uint64_t> a, b; a.clear();
        uint64_t any = 0, all = ~0ull;
        for (auto [mi, i] : inst) {
            const uint64_t key = (uint64_t)mi << 44 | (uint64_t)((uint32_t)i ^ 0x80000000u) << 10; const WorldModel& m = models_[mi];
            if (m.levels < 2 || !modelLevels) { a.push_back(key); continue; }
            float x, y, z; if (i < 0) { const float* g = gInst[-1 - i].r; x = g[3]; y = g[7]; z = g[11]; } else { const Seen e = look(i); x = e.x; y = e.y; z = e.z; }
            const float d = sqrtf((x - cam[0]) * (x - cam[0]) + (y - cam[1]) * (y - cam[1]) + (z - cam[2]) * (z - cam[2])) / lodScale;
            int l = 0; while (l + 1 < m.levels && d >= m.until[l]) l++;
            // The last tenth of a level's reach: the next one comes in over it, then it goes. (Something fading by itself changes at once)
            const float end = l + 1 < m.levels ? m.until[l] : 0, band = end * 0.1f, t = end > 0 && d > end - band ? (d - (end - band)) / band : 0;
            if (t <= 0 || (i < 0 ? gInst[-1 - i].fade != 0 : ProjectIndex(i)<0 && FadeOf(i).a < 1)) { a.push_back(key | (uint64_t)l << 42); continue; }
            const int come = std::clamp((int)(t * 2 * 511), 1, 511), go = std::clamp((int)((t * 2 - 1) * 511), 0, 511);
            a.push_back(key | (uint64_t)l << 42 | (go ? 512 + go : 0)); a.push_back(key | (uint64_t)(l + 1) << 42 | (come < 511 ? come : 0));
        }
        b.resize(a.size()); for (uint64_t x : a) { any |= x; all &= x; }
        for (int sh = 0; sh < 66; sh += 11) {
            if (!(((any ^ all) >> sh) & 2047)) continue;             // the same everywhere
            uint32_t at[2049] = {};
            for (uint64_t x : a) at[((x >> sh) & 2047) + 1]++;
            for (int q = 0; q < 2048; q++) at[q + 1] += at[q];
            for (uint64_t x : a) b[at[(x >> sh) & 2047]++] = x;
            a.swap(b);
        }
        inst.resize(a.size()); lods.resize(a.size());
        for (size_t k = 0; k < a.size(); k++) { inst[k] = {(int)(a[k] >> 44), (int)((uint32_t)(a[k] >> 10) ^ 0x80000000u)}; lods[k] = {(uint8_t)(a[k] >> 42 & 3), (uint16_t)(a[k] & 1023)}; }
    }
    drawn = (int)inst.size();
    if ((int)inst.size() > instCap_) {
        REL(ID3D11Buffer, instVb_);
        instCap_ = std::max(4096, (int)inst.size() * 3 / 2);
        D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = (UINT)(instCap_ * sizeof(Inst)); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&instVb_);
    }

    PERF("sort");
    auto* ctx = ctx_;
    ID3D11RenderTargetView* oldRtv = nullptr; ID3D11DepthStencilView* oldDsv = nullptr;
    ctx->OMGetRenderTargets(1, &oldRtv, &oldDsv);
    UINT nvp = 1; D3D11_VIEWPORT oldVp; ctx->RSGetViewports(&nvp, &oldVp);
    const float skyWorld[4] = {0.55f, 0.66f, 0.78f, 1}, skyModel[4] = {0.27f, 0.29f, 0.32f, 1};
    const float* sky = orbit ? skyModel : skyWorld;
    rtActive = rtTargets_ && rtShadows && textured && !wire && !(collisionPass && collision_gpu::Only());
    const UINT nRt = rtActive ? 2 : 1;               // the direct sunlight on its own is only for the shadow rays
    if (wet_) { ReadRoofs(); if (!above.empty()) DrawRoofs(above); }
    ctx->ClearRenderTargetView((ID3D11RenderTargetView*)msaaRtv_, sky);
    ctx->ClearDepthStencilView((ID3D11DepthStencilView*)dsv_, D3D11_CLEAR_DEPTH, 0, 0);
    ID3D11RenderTargetView* rtvs[2] = {(ID3D11RenderTargetView*)msaaRtv_, (ID3D11RenderTargetView*)directRtv_};
    if (rtActive) {
        const float zero[4] = {0, 0, 0, 0};
        ctx->ClearRenderTargetView(rtvs[1], zero);
    }
    ctx->OMSetRenderTargets(nRt, rtvs, (ID3D11DepthStencilView*)dsv_);
    D3D11_VIEWPORT v = {0, 0, (float)W, (float)H, 0, 1};
    ctx->RSSetViewports(1, &v);
    float blend[4] = {0, 0, 0, 0};
    ctx->OMSetBlendState(nullptr, blend, 0xffffffff);

    float sun[3] = {0.45f, 0.3f, 0.84f}; Norm(sun);
    bool meter = false; float bloomShare = 0, aroundGain = 1, aroundLeast = -11; Occlusion::View ov = {};
    {   // the light of this hour, and the dome behind everything
        Sky::Consts sc;
        if (orbit) Sky::Studio(sc);
        else {
            room = interiors ? RoomAt(cam) : -1;
            const int m0 = room >= 0 ? (int)rooms[room].mod[0] : -1, m1 = room >= 0 ? (int)rooms[room].mod[1] : -1;
            if (timecycle.Update(hour, weather, m0, m1, cam) || !skySrv_) {
                if (!skyTex_) {
                    D3D11_TEXTURE2D_DESC td = {}; td.Width = Sky::kW; td.Height = Sky::kH; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
                    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                    dev_->CreateTexture2D(&td, nullptr, (ID3D11Texture2D**)&skyTex_);
                    if (skyTex_) dev_->CreateShaderResourceView((ID3D11Texture2D*)skyTex_, nullptr, (ID3D11ShaderResourceView**)&skySrv_);
                }
                if (skyTex_) ctx->UpdateSubresource((ID3D11Texture2D*)skyTex_, 0, nullptr, timecycle.picture().data(), Sky::kW * 16, 0);
            }
            sc = timecycle.consts(); sc.ray[3] = fog ? 1.0f : 0.0f; sc.wet[2] = FlowTime();
            if (wet_) {        // It has been raining for as long as it takes to soak the ground. Rings: puddle_ripple_* of the game's drizzle, rain and heavy rain
                const float wind = timecycle.Var(weather, "rain.wind", 0), a = timecycle.Var(weather, "rain.angle", 0) * 0.01745329f; const bool known = !roofZ_.empty();
                sc.wet[0] = std::clamp(1.0f, timecycle.Get("minimum_wetness", 0), std::max(timecycle.Get("maximum_wetness", 1), 0.0f)); sc.wet[1] = 1; sc.wet[2] = FlowTime(); sc.wet[3] = 0.02f + 0.04f * heavy_;
                sc.roof[0] = roofAt_[0]; sc.roof[1] = roofAt_[1]; sc.roof[2] = 1 / kRoofSize; sc.roof[3] = known; sc.wet2[0] = 1 - 0.2f * heavy_; sc.wet2[1] = past_ && depthSrv_ && sceneSrv_; sc.wet2[2] = sinf(a) * wind; sc.wet2[3] = cosf(a) * wind; memcpy(sc.past, pastVp_, 64);
                MakeNoise(); if (!detailNoise_) MakeDetailNoise();
                ID3D11ShaderResourceView* t[4] = {(ID3D11ShaderResourceView*)noise_[2], (ID3D11ShaderResourceView*)roofSrv_[1], (ID3D11ShaderResourceView*)depthSrv_, (ID3D11ShaderResourceView*)sceneSrv_}; ctx->PSSetShaderResources(35, 4, t);
                ctx->PSSetShaderResources(25, 1, (ID3D11ShaderResourceView**)&noise_[1]); ctx->PSSetShaderResources(15, 1, (ID3D11ShaderResourceView**)&detailNoise_);
                if (!noise_[2] || !noise_[1]) sc.wet[1] = 0;
            }
            memcpy(sun, timecycle.lightDir(), 12);
            // By day the sun sets the exposure (sky.cpp); after sunset and in rooms the picture itself does, as in the game
            static const bool kNoLamps = [] { const char* v = getenv("TTPF_LAMPS"); return v && *v == '0'; }();      // testing aid
            const bool lit = lampsOn && !kNoLamps && !lamps.empty() && textured && !wire;
            sunUp_ = sc.sunDir[2]; float dark = std::clamp((0.12f - sc.sunDir[2]) / 0.14f, 0.0f, 1.0f); dark = dark * dark * (3 - 2 * dark);
            if (room >= 0) dark = 1;
            meter = textured && !wire; if (!lit) dark = 0;
            exposureNow = timecycle.exposure; sc.cloud[3] = 1;
            const std::string kind = weather >= 0 && weather < (int)timecycle.names().size() ? timecycle.names()[weather] : "";
            static const bool kNoClouds = [] { const char* v = getenv("TTPF_CLOUDS"); return v && *v == '0'; }();      // testing aid
            cloudy_ = cloudsOn && !kNoClouds && textured && !wire && depthSrv_ && sceneSrv_ && clouds.Ready() && clouds.Has(kind);
            if (float sky[4][4], open; cloudy_ && clouds.Ambient(sky, open)) {         // the light of the sky with its clouds, and the sun's behind them
                auto lum = [](const float* c) { return 0.2125f * c[0] + 0.7154f * c[1] + 0.0721f * c[2]; };
                const float pi = 3.14159265f, up0 = std::max(timecycle.lightDir()[2], 0.0f); float ground[3], clear[3], direct[3];
                for (int a = 0; a < 3; a++) { direct[a] = sc.sun[a] * pi; clear[a] = timecycle.skyUp()[a]; ground[a] = (direct[a] * open * up0 + sky[3][a]) * (0.2f / pi); }
                for (int a = 0; a < 3; a++) {
                    sc.amb[0][a] = (sky[0][a] + ground[a] * 2 * pi) / (4 * pi); sc.amb[1][a] = sky[1][a] / (2 * pi); sc.amb[2][a] = sky[2][a] / (2 * pi); sc.amb[3][a] = (sky[3][a] - ground[a] * pi) / (2 * pi);
                }
                exposureNow *= powf(std::clamp((lum(direct) * 0.5f * open + lum(sky[3])) / std::max(lum(direct) * 0.5f + lum(clear), 1e-9f), 0.02f, 4.0f), -1.15f * 0.693147f);
                sc.cloud[2] = timecycle.Get("local_atmosphere_cloud_shadow_alpha", 0.8f); sc.cloud[3] = open;
            }
            const float dayExposure = exposureNow;
            if (meter) {
                static const bool kFilm = getenv("TTPF_FILM") != nullptr;      // (a day in seconds: the eye has to keep up)
                float e = lamps.Exposure(ctx, std::min(dayExposure, 200.0f), timecycle.Setting("postfx_exposure_min", -11), io.DeltaTime * (kFilm ? 60 : 1));
                exposureNow = expf(logf(dayExposure) * (1 - dark) + logf(e) * dark);
                if (dark <= 0) lamps.Reset();
                // By day our sunlight is not in the game's unit: there the surroundings are measured against the picture's mean, so that the whole stays as bright as it was
                if (lamps.luminance > 0) aroundGain = expf(((-3.1f - log2f(std::max(exposureNow * 1e-3f, 1e-9f))) / 1.15f - logf(std::max(lamps.luminance, 1e-4f))) * (1 - dark)); aroundLeast = timecycle.Setting("postfx_exposure_min", -11); aroundLeast += (-32 - aroundLeast) * (1 - dark);
            } else lamps.Reset();
            sc.more[0] = exposureNow / timecycle.exposure; for (int a = 0; a < 3; a++) sc.sunDisc[a] = std::min(sc.sunDisc[a] * sc.more[0], 60000.0f);
            sc.more[1] = 0.008f;
            sc.more[2] = lampsOn && !kNoLamps ? exposureNow * 1e-3f : 0; sc.more[3] = std::clamp((sc.sunDir[2] + 0.02f) / 0.14f, 0.0f, 1.0f);
            for (int a = 0; a < 3; a++) { sc.sun[a] *= sc.more[0]; for (auto& m : sc.amb) m[a] *= sc.more[0]; }
            if (lit) {
                Lamps::View lv = {}; const float t = tanf(kFov / 2), up3[3] = {-sinf(pitch) * cosf(yaw), -sinf(pitch) * sinf(yaw), cosf(pitch)};
                memcpy(lv.cam, cam, 12); memcpy(lv.fwd, f, 12); memcpy(lv.right, rgt, 12); memcpy(lv.up, up3, 12);
                lv.tanX = t * W / H; lv.tanY = t; lv.W = W; lv.H = H; lv.hour = (int)hour % 24;
                lv.outside = sc.sunDir[2] < 0.15f; lv.inside = interiors; lv.scripts = scripts; lv.scale = exposureNow * 1e-3f / 3.14159265f * timecycle.Setting("light_intensity_mult", 1);
                lv.tint[0] = timecycle.Setting("light_interior_tint_r", 1); lv.tint[1] = timecycle.Setting("light_interior_tint_g", 1); lv.tint[2] = timecycle.Setting("light_interior_tint_b", 1);
                lamps.Bind(dev_, ctx, lv, sc.lampGrid);
            } else lamps.lit = 0;
        }
        float ty = tanf(kFov / 2), u[3] = {-sinf(pitch) * cosf(yaw), -sinf(pitch) * sinf(yaw), cosf(pitch)};
        for (int a = 0; a < 3; a++) { sc.fwd[a] = f[a]; sc.right[a] = rgt[a] * ty * W / H; sc.up[a] = u[a] * ty; }
        cloudy_ = cloudy_ && !orbit; memcpy(ov.right, sc.right, 16); memcpy(ov.up, sc.up, 16); memcpy(ov.fwd, sc.fwd, 16); memcpy(ov.amb, sc.amb, 64);
        if (cloudy_) {
            Clouds::View& q = cloudView_; q = {}; static const bool still = getenv("TTPF_TIME") != nullptr;
            q.depth = (ID3D11ShaderResourceView*)depthSrv_; q.scene = (ID3D11ShaderResourceView*)sceneSrv_; q.sky = (ID3D11ShaderResourceView*)skySrv_; q.target = rtvs[0]; q.direct = nRt > 1 ? rtvs[1] : nullptr; q.width = W; q.height = H;
            for (int a = 0; a < 3; a++) { q.cam[a] = cam[a]; q.fwd[a] = f[a]; q.right[a] = sc.right[a]; q.up[a] = sc.up[a]; q.light[a] = timecycle.lightDir()[a]; q.energy[a] = timecycle.highLight()[a] * sc.more[0]; q.sun[a] = sc.sun[a] * sc.cloud[3]; q.amb[a] = sc.amb[0][a]; }
            memcpy(q.haze, sc.fog, 16); memcpy(q.ray, sc.ray, 16); q.base = timecycle.Get("local_atmosphere_cloud_height", 200); q.top = std::max(timecycle.Get("local_atmosphere_cloud_height_top", 1500), q.base + 100);
            q.radius = timecycle.Get("sky_new_planet_radius", 6360) * 1000 * std::max(timecycle.Get("local_atmosphere_cloud_sphere_radius_scale", 0.05f), 0.01f); q.multi = timecycle.Get("local_atmosphere_cloud_multi_scatter_radiance_scale", 1);
            q.skyGain = sc.more[0]; q.time = FlowTime(); q.still = still;
            const std::string cir = "local_atmosphere_cloud_cirr", lp = "local_atmosphere_light_pollution_"; auto get = [&](const std::string& k, float d) { return timecycle.Get(k.c_str(), d); };
            q.cirrus[0] = get(cir + "us_density_x", 0); q.cirrus[1] = get(cir + "us_density_y", 0); q.cirrus[2] = std::max(get(cir + "ostratus_density", 0), 0.0f); q.cirrus[3] = std::max(get(cir + "ostratus_falloff", 4), 0.01f);
            for (int a = 0; a < 3; a++) q.cirrusLight[a] = timecycle.iceLight()[a] * sc.more[0]; q.cirrusLight[3] = std::clamp(get("local_atmosphere_anisotropy_cirrus", 0.8f), -0.95f, 0.95f);
            q.cirrusHeight = get(cir + "us_height", 8000); q.cirrusLeast = get("local_atmosphere_phase_min_cirrus", 0.05f);
            const char* const rgb[3] = {"color_r", "color_g", "color_b"}; const float gain = exposureNow * 1e-3f, I = get(lp + "intensity", 0) * 0.0795775f * gain; q.cityGain = gain; for (int a = 0; a < 3; a++) q.cityLight[a] = I * get(lp + rgb[a], 1);
            q.cityShape[0] = get(lp + "height_bottom", 0); q.cityShape[1] = get(lp + "height_top", 1000); q.cityShape[2] = std::max(get(lp + "falloff", 1), 0.01f); q.cityShape[3] = get(lp + "cone", 50);
            clouds.Prepare(dev_, ctx, timecycle.names()[weather], q);
            ID3D11ShaderResourceView* sh = clouds.shadow(); ctx->PSSetShaderResources(34, 1, &sh);
        }
        D3D11_MAPPED_SUBRESOURCE mp;
        if (SUCCEEDED(ctx->Map((ID3D11Buffer*)skyCb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) { memcpy(mp.pData, &sc, sizeof sc); ctx->Unmap((ID3D11Buffer*)skyCb_, 0); }
        ctx->PSSetConstantBuffers(4, 1, (ID3D11Buffer**)&skyCb_);
        static const bool kNoGrade = [] { const char* v = getenv("TTPF_GRADE"); return v && *v == '0'; }();      // testing aid
        Grade g = {{1, 1, 1, 0.01f}, {1, 1, 1, 0.5f}, {1, 1, 1, 0}, {0, 0, 0, 0}, {0, 0, 1000 / std::max(exposureNow, 1e-6f), 1.0f / H}};
        static const bool kNoBloom = [] { const char* v = getenv("TTPF_BLOOM"); return v && *v == '0'; }();      // testing aid
        if (!orbit) bloomShare = kNoBloom ? 1e-6f : std::max(timecycle.Get("postfx_intensity_bloom", 0.15f), 1e-6f);
        if (!orbit && !kNoGrade) {
            auto colour = [&](float* o, const std::string& n) { const float m = timecycle.Get((n + "_col_mult").c_str(), 1); const char* c[3] = {"_col_r", "_col_g", "_col_b"}; for (int a = 0; a < 3; a++) o[a] = timecycle.Get((n + c[a]).c_str(), 1) * m; };
            colour(g.top, "postfx_grad_top"); colour(g.mid, "postfx_grad_middle"); colour(g.low, "postfx_grad_bottom"); g.mid[3] = timecycle.Get("postfx_grad_midpoint", 0.5f);
            g.top[3] = 0.01f * (1 - std::clamp((exposureNow * 1e-3f - 0.03125f) / (0.176777f - 0.03125f), 0.0f, 1.0f));      // 2^-5 .. 2^-2.5 (Tonemapping.bright, .dark)
            g.night[0] = timecycle.Get("postfx_scotopic_col_r", 0.368f); g.night[1] = timecycle.Get("postfx_scotopic_col_g", 0.535f); g.night[2] = timecycle.Get("postfx_scotopic_col_b", 1); g.night[3] = timecycle.Get("postfx_scotopic_blue_shift_intensity", 0.7f);
            g.eye[0] = timecycle.Get("postfx_scotopic_weight_scale", 0.3f); g.eye[1] = timecycle.Get("postfx_scotopic_weight_bias", -0.15f);
        }
        if (!gradeCb_) { D3D11_BUFFER_DESC d = {}; d.ByteWidth = sizeof g; d.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev_->CreateBuffer(&d, nullptr, (ID3D11Buffer**)&gradeCb_); }
        if (gradeCb_) { ctx->UpdateSubresource((ID3D11Buffer*)gradeCb_, 0, nullptr, &g, 0, 0); ctx->PSSetConstantBuffers(6, 1, (ID3D11Buffer**)&gradeCb_); }
        ctx->PSSetShaderResources(28, 1, (ID3D11ShaderResourceView**)&skySrv_);
    }
    void* boundCb = nullptr;
    if(projectLightCb_) {
        float light[8]={0,0,0,1,0,0,0,0};
        if(previewInteriorLight) for(const auto& a:project.interiors) if(a.id==previewLightInterior)
            for(const auto& r:a.rooms) if(r.id==previewLightRoom) {
                auto pos=editor::Position(editor::RoomWorld(a,r));
                for(int k=0;k<3;++k) {light[k]=pos[k]; light[4+k]=r.lightColor[k];}
                light[3]=r.lightRadius; light[7]=r.lightIntensity;
            }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if(SUCCEEDED(ctx->Map((ID3D11Buffer*)projectLightCb_,0,D3D11_MAP_WRITE_DISCARD,0,&mapped))) {
            memcpy(mapped.pData,light,sizeof light);
            ctx->Unmap((ID3D11Buffer*)projectLightCb_,0);
        }
        ctx->PSSetConstantBuffers(11,1,(ID3D11Buffer**)&projectLightCb_);
    }
    static const WorldSubmesh kPlain{};
    const float* one = kPlain.one;           // the material constants setCB passes on
    float fine = 0;                          // ... close-up detail: 0 none, 1 on, 2 on with the material map bound
    auto setCB = [&](float textured, float wirePass, float waterPass = 0, float alphaMode = 1, float layered = 0, float normalMode = 0, float masked = -1, float sharpen = 0) {
        float key[25] = {textured, wirePass, waterPass, alphaMode, layered, normalMode, masked, sharpen};
        memcpy(key + 8, one, 64); key[24] = fine;
        CbSlot* slot = nullptr;
        uint64_t hash = 14695981039346656037ull;
        for (int a = 0; a < 25; a++) { uint32_t u; memcpy(&u, key + a, 4); hash = (hash ^ u) * 1099511628211ull; hash ^= hash >> 29; }
        for (auto [at, to] = cbAt_.equal_range(hash); at != to; ++at) if (!memcmp(cbs_[at->second].key, key, sizeof key)) { slot = &cbs_[at->second]; break; }
        if (!slot) {
            D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = sizeof(CB); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            CbSlot c = {}; memcpy(c.key, key, sizeof key);
            if (FAILED(dev_->CreateBuffer(&bd, nullptr, (ID3D11Buffer**)&c.buf))) return;
            cbAt_.emplace(hash, (int)cbs_.size()); cbs_.push_back(c); slot = &cbs_.back();
        }
        if (slot->frame != frame_) {
            slot->frame = frame_;
            D3D11_MAPPED_SUBRESOURCE mp;
            if (FAILED(ctx->Map((ID3D11Buffer*)slot->buf, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) return;
            CB* c = (CB*)mp.pData; c->viewProj = vp;
        c->cam[0] = cam[0]; c->cam[1] = cam[1]; c->cam[2] = cam[2]; c->cam[3] = fog ? 0.00022f : 0.0f;
        c->sun[0] = sun[0]; c->sun[1] = sun[1]; c->sun[2] = sun[2]; c->sun[3] = normalMode;
        c->params[0] = textured; c->params[1] = alphaMode; c->params[2] = wirePass; c->params[3] = waterPass;
            memcpy(c->sky, sky, 16); c->sky[3] = layered;
            c->mat[0] = masked; c->mat[1] = sharpen; c->mat[2] = fine; c->mat[3] = waterPass > 1.5f ? FlowTime() : wear; memcpy(c->one, one, sizeof c->one);
            ctx->Unmap((ID3D11Buffer*)slot->buf, 0);
        }
        if (slot->buf != boundCb) {
            boundCb = slot->buf;
            ctx->VSSetConstantBuffers(0, 1, (ID3D11Buffer**)&slot->buf);
            ctx->PSSetConstantBuffers(0, 1, (ID3D11Buffer**)&slot->buf);
        }
    };
    ctx->PSSetSamplers(0, 1, (ID3D11SamplerState**)&sampler_);
    if (!orbit && skyVs_ && skyPs_) {
        setCB(0, 0);
        ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader((ID3D11VertexShader*)skyVs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)skyPs_, nullptr, 0);
        ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0); ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
        ctx->Draw(3, 0);
    }
    if (cloudy_) if (ID3D11ShaderResourceView* s = clouds.sky()) ctx->PSSetShaderResources(28, 1, &s);        // what mirrors the sky mirrors its clouds

    static const bool kNoAo = [] { const char* v = getenv("TTPF_AO"); return v && *v == '0'; }();      // testing aid
    const bool shaded = aoOn && !kNoAo && !orbit && textured && !wire && depthSrv_ && sceneSrv_ && wideSrv_[0] && wideSrv_[1];
    if (shaded) {
        ID3D11RenderTargetView* t[4] = {rtvs[0], nRt > 1 ? rtvs[1] : nullptr, (ID3D11RenderTargetView*)wideRtv_[0], (ID3D11RenderTargetView*)wideRtv_[1]}; const float zero[4] = {};
        ctx->ClearRenderTargetView(t[2], zero); ctx->ClearRenderTargetView(t[3], zero); ctx->OMSetRenderTargets(4, t, (ID3D11DepthStencilView*)dsv_);
    }
    PERF("light");
    static const char* kWear = getenv("TTPF_WEAR");      // testing aid
    if (kWear) wear = (float)atof(kWear);
    draws = 0;
    const bool waterPass = textured && !wire && waterPs_ && depthSrv_ && sceneSrv_ && (waterMap_[3] || orbit);      // (the model viewer has no water map)
    struct Wet { size_t k, e; int model, sub; };
    std::vector<Wet> cables;                  // power lines
    std::vector<Wet> wet;                     // water surfaces, drawn last: they show what is under them
    static std::vector<int> fading;           // how many of the instances before k do
    fading.assign(inst.size() + 1, 0);
    if (!inst.empty() && instVb_) {
        D3D11_MAPPED_SUBRESOURCE mp;
        if (SUCCEEDED(ctx->Map((ID3D11Buffer*)instVb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) {
            Inst* d = (Inst*)mp.pData;
            const size_t per = 2048;
            FramePool::Get().Run((inst.size() + per - 1) / per, [&](size_t job) { for (size_t k = job * per; k < std::min(inst.size(), (job + 1) * per); k++) {
                int i = inst[k].second;
                const int ch = lods[k].change; const float turn = !ch ? 0.0f : ch < 512 ? 1 - ch / 511.0f : -(ch - 512) / 511.0f;       // from one level of detail to the next
                if (i < 0) { Inst g = gInst[-1 - i]; if (ch) g.fade = turn; d[k] = g; fading[k + 1] = g.fade != 0; continue; }       // grass
                if (size_t b = (size_t)i - bulbFirst; (size_t)i >= bulbFirst && b < bulbs.size()) d[k].tint = bulbs[b];
                else d[k].tint = (size_t)i < ents_.size() && ents_[i].inside ? 1 : 0;                 // no colour, only the mark for the shader
                float mat[12]; MatrixOf(i, mat); memcpy(d[k].r, mat, sizeof d[k].r);
                if(ProjectIndex(i)>=0) { d[k].fade=turn; fading[k+1]=ch!=0; continue; }
                const Fade& x = FadeOf(i); float a = x.a;
                fading[k + 1] = a < 1 || ch;
                d[k].fade = a >= 1 ? turn : x.seen == fr ? 1 - a : -(1 - a);
            } });
            for (size_t k = 0; k < inst.size(); k++) fading[k + 1] += fading[k];
            ctx->Unmap((ID3D11Buffer*)instVb_, 0);
        }
        PERF("upload");
        static const bool kCount = getenv("TTPF_COUNT") != nullptr; static ID3D11Query* count = nullptr; static bool counting = false;      // testing aid: what the solid pass draws
        if (kCount && !count) { D3D11_QUERY_DESC cq = {D3D11_QUERY_PIPELINE_STATISTICS, 0}; dev_->CreateQuery(&cq, &count); }
        if (count && counting) { D3D11_QUERY_DATA_PIPELINE_STATISTICS c; if (ctx->GetData(count, &c, sizeof c, 0) == S_OK) { counting = false; static FILE* f = fopen(getenv("TTPF_COUNT"), "w"); if (f) { fprintf(f, "triangles %.2f M, vertices %.2f M, on screen %.2f M, pixels shaded %.2f M of %.2f M, draws %d, instances %zu\n", c.IAPrimitives / 1e6, c.VSInvocations / 1e6, c.CPrimitives / 1e6, c.PSInvocations / 1e6, W * H / 1e6, draws, inst.size()); fflush(f); } } }
        const bool countNow = count && !counting && frame_ % 60 == 0; if (countNow) ctx->Begin(count);
        ctx->IASetInputLayout((ID3D11InputLayout*)layout_);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0);
        ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
        ctx->GSSetShader(nullptr, nullptr, 0); ctx->HSSetShader(nullptr, nullptr, 0); ctx->DSSetShader(nullptr, nullptr, 0);
        ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0);
        ctx->RSSetState((ID3D11RasterizerState*)(wire ? rsWire_ : rsSolid_));
        int lastTex = -1;
        struct Soft { size_t k, e; int model, sub; };
        // binds the mask that holds a part's palette colour back; returns how far it does (0: none loaded)
        auto bindMask = [&](const WorldSubmesh& s) {
            if (s.tintMasked <= 0 && !s.detailCb) return s.tintMasked;
            ID3D11ShaderResourceView* mk = s.maskTex ? atlas::Get(s.maskTex) : nullptr;
            if (!mk) return std::min(s.tintMasked, 0.0f);
            ctx->PSSetShaderResources(1, 1, &mk);
            if (fine > 0) fine = 2;
            return s.tintMasked;
        };
        static const bool kNoDetail = getenv("TTPF_NO_DETAIL") != nullptr;      // testing aid
        ID3D11ShaderResourceView* fineArray = textured && !wire && detail && !kNoDetail ? atlas::Detail() : nullptr;
        if (fineArray) {
            if (!detailNoise_) MakeDetailNoise();
            ID3D11ShaderResourceView* F[2] = {fineArray, (ID3D11ShaderResourceView*)detailNoise_};
            ctx->PSSetShaderResources(14, 2, F);
        }
        void* boundFine = nullptr;
        void* boundGlow = nullptr; ID3D11Buffer* noGlow = nullptr; ctx->PSSetConstantBuffers(5, 1, &noGlow);
        auto bindDetail = [&](const WorldSubmesh& s) {      // call before setCB
            ID3D11ShaderResourceView* gl = s.glowCb && textured && !wire && !orbit ? atlas::Get(s.glowMap) : nullptr;
            if (gl && s.glowScreen) { ID3D11ShaderResourceView* what[2] = {atlas::Get(s.glowScreen), s.glowOver ? atlas::Get(s.glowOver) : nullptr}; if (what[0] && (what[1] || !s.glowOver)) ctx->PSSetShaderResources(48, 2, what); else gl = nullptr; }      // not here yet: dark
            if (gl) ctx->PSSetShaderResources(32, 1, &gl);
            if (void* cb = gl ? s.glowCb : nullptr; cb != boundGlow) { boundGlow = cb; ctx->PSSetConstantBuffers(5, 1, (ID3D11Buffer**)&cb); }
            fine = fineArray && s.detailCb ? 1.0f : 0.0f;
            if (fine > 0 && boundFine != s.detailCb) { boundFine = s.detailCb; ctx->PSSetConstantBuffers(2, 1, (ID3D11Buffer**)&s.detailCb); }
        };
        // binds a layered part's four colour layers (missing ones replaced); false while none is loaded
        auto bindLayers = [&](const WorldSubmesh& s) {
            ID3D11ShaderResourceView* L[4];
            ID3D11ShaderResourceView* any = nullptr;
            for (int l = 0; l < 4; l++) { L[l] = s.layers[l] ? atlas::Get(s.layers[l]) : nullptr; if (L[l] && !any) any = L[l]; }
            if (!any) return false;
            bool noMask = s.blend == 2 && !L[2];
            bool noGrime = s.blend == 2 && !L[3];
            if (s.twoLayer) {                    // a missing mask or dirt map reads as 0: neither shows
                if (!L[0]) L[0] = L[1] ? L[1] : any;
                if (!L[1]) L[1] = L[0];
                ctx->PSSetShaderResources(0, 4, L);
                ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&s.terrainCb);
                return true;
            }
            for (int l = 0; l < 4; l++) if (!L[l]) L[l] = l ? L[0] ? L[0] : any : any;
            if (noMask) L[1] = L[0];             // no mask (yet): clean paint only
            if (noGrime) L[3] = L[1];            // no grime (yet): stays paint
            ctx->PSSetShaderResources(0, 4, L);
            if (s.blend == 1) ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&s.terrainCb);
            return true;
        };
        // binds a terrain part's lookup and tint textures: the fraction setCB's layered value carries for them
        auto bindBlend = [&](const WorldSubmesh& s) {
            ID3D11ShaderResourceView* nz = (s.blend == 1 || s.twoLayer) && s.noise ? atlas::Get(s.noise) : nullptr;
            ID3D11ShaderResourceView* tt = (s.blend == 1 || s.twoLayer) && s.tintTex ? atlas::GetWhole(s.tintTex) : nullptr;
            if (nz) ctx->PSSetShaderResources(8, 1, &nz);
            if (tt) ctx->PSSetShaderResources(9, 1, &tt);
            bool maps = s.blend == 1 && s.mats[0] && s.mats[1] && s.mats[2] && s.mats[3];
            if (maps) {
                ID3D11ShaderResourceView* M[4];
                for (int l = 0; l < 4; l++) if (!(M[l] = atlas::Get(s.mats[l]))) maps = false;
                if (maps) ctx->PSSetShaderResources(10, 4, M);
            }
            if (s.twoLayer && s.mats[0]) {       // a third and fourth layer (one still missing: the layers below stand in)
                ID3D11ShaderResourceView* M[4], *H[2];
                for (int l = 0; l < 4; l++) M[l] = s.mats[l] ? atlas::Get(s.mats[l]) : nullptr;
                for (int l = 0; l < 2; l++) H[l] = s.matMaps[l] ? atlas::Get(s.matMaps[l]) : nullptr;
                ctx->PSSetShaderResources(10, 4, M); ctx->PSSetShaderResources(22, 2, H);
            }
            return (nz ? 0.25f : 0.0f) + (tt ? 0.125f : 0.0f) + (s.twoLayer || maps ? 0.0625f : 0.0f);
        };
        float shiny[16];
        auto bindMetal = [&](const WorldSubmesh& s) {       // call before setCB, after one = s.one
            bool bad, none;
            ID3D11ShaderResourceView* g = s.metalMap ? atlas::Metal(s.metalMap, &bad, &none) : nullptr;
            ID3D11ShaderResourceView* g1 = g && s.metalMap1 ? atlas::Metal(s.metalMap1, &bad, &none) : nullptr;
            if (!g || (s.metalMap1 && !g1)) return;
            ctx->PSSetShaderResources(27, 1, &g);
            if (g1) ctx->PSSetShaderResources(33, 1, &g1);
            memcpy(shiny, s.one, sizeof shiny); shiny[15] = 1; one = shiny;
        };
        // binds the normal maps of a part: 0 none, 1 one map, 2 one per layer (missing ones: the first)
        auto bindNormals = [&](const WorldSubmesh& s) {
            if (!textured || wire || !normalMaps || !s.normals[0]) return 0.0f;
            ID3D11ShaderResourceView* N[4] = {};
            for (int l = 0; l < 4; l++) N[l] = s.normals[l] ? atlas::Get(s.normals[l]) : nullptr;
            if (!N[0]) return 0.0f;
            for (int l = 1; l < 4; l++) if (!N[l]) N[l] = N[0];
            ctx->PSSetShaderResources(4, 4, N);
            return s.normals[1] ? 2.0f : 1.0f;
        };
        std::vector<Soft> lit;                // bulbs, for their light through the glass
        std::vector<Soft> soft;               // soft-alpha parts, drawn after everything opaque
        // near models first (in coarse steps of distance): what they cover need not be shaded
        struct Group { int step; size_t k, e; };
        std::vector<Group> groups;
        static const bool byModel = getenv("TTPF_MODEL_ORDER") != nullptr;      // testing aid
        for (size_t k = 0, e; k < inst.size(); k = e) {
            for (e = k; e < inst.size() && inst[e].first == inst[k].first && lods[e].level == lods[k].level;) e++;
            const WorldModel& m = models_[inst[k].first];
            const float at = m.nearFrame != frame_ ? 1e6f : m.nearAt < -5e4f ? m.nearAt + 1e5f : m.nearAt;
            groups.push_back({byModel ? 0 : (int)(log2f(std::max(at, 0.0f) + 4) * 4), k, e});
        }
        std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) { return a.step < b.step; });
        void* boundPs = ps_;
        auto usePs = [&](void* p) { if (!p) p = ps_; if (p != boundPs) { boundPs = p; ctx->PSSetShader((ID3D11PixelShader*)p, nullptr, 0); } };
        auto projectShader = [&](const WorldSubmesh& s, float* factors) {
            memcpy(factors,s.one,64);
            ID3D11ShaderResourceView* maps[4]={}; int flags=0;
            for(int j=0;j<4;++j) { maps[j]=project_tex::Get(s.projectMaps[j]); if(maps[j]) flags|=1<<j; }
            if(s.projectMaps[2] && s.projectMaps[2]==s.projectMaps[3]) flags|=16;
            factors[8]=textured?(float)flags:0.f;
            ctx->PSSetShaderResources(0,4,maps);
            one=factors; setCB(1,0); lastTex=-1; usePs(projectPs_);
        };
        // glass with a room behind it: its own vertices and pictures (false: not all there yet, or not wanted: drawn as the wall it is in)
        static const bool kNoRooms = [] { const char* v = getenv("TTPF_WINDOWS"); return v && (*v == '0' || *v == '1'); }();      // testing aid
        const bool roomy = textured && !wire && roomVs_ && roomLayout_ && !kNoRooms && (orbit || PrepareWindows(H));
        auto roomOn = [&](const WorldModel& m, const WorldSubmesh& s) {
            if (!roomy || !s.roomCb || !m.roomVb) return false; atlas::SetPriority(m.nearAt < 0 ? 0 : m.nearAt, m.pixels);
            ID3D11ShaderResourceView* t[3] = {atlas::Cube(s.roomMaps[0]), atlas::Cube(s.roomMaps[1]), s.roomMaps[2] ? atlas::Get(s.roomMaps[2]) : nullptr}; if (!t[0] || !t[1]) return false;
            ctx->PSSetShaderResources(45, 3, t); ctx->PSSetConstantBuffers(10, 1, (ID3D11Buffer**)&s.roomCb); const UINT st = 16, of = 0; ctx->IASetVertexBuffers(2, 1, (ID3D11Buffer**)&m.roomVb, &st, &of);
            ctx->IASetInputLayout((ID3D11InputLayout*)roomLayout_); ctx->VSSetShader((ID3D11VertexShader*)roomVs_, nullptr, 0); return true;
        };
        auto roomOff = [&] { ctx->IASetInputLayout((ID3D11InputLayout*)layout_); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); };
        for (auto [step, k, e] : groups) {
            int mi = inst[k].first;
            const bool still = fading[e] == fading[k];
            WorldModel& m = models_[mi]; askAs(m);
            ID3D11Buffer* bufs[2] = {(ID3D11Buffer*)m.vb, (ID3D11Buffer*)instVb_};
            UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {0, 0};
            ctx->IASetVertexBuffers(0, 2, bufs, strides, offs);
            ctx->IASetIndexBuffer((ID3D11Buffer*)m.ib, DXGI_FORMAT_R32_UINT, 0);
            for (size_t si = 0; si < m.subs.size(); si++) {
                auto& s = m.subs[si];
                if (s.hidden || s.level != lods[k].level) continue;
                if (s.cable) { cables.push_back({k, e, mi, (int)si}); continue; }
                if (s.water && textured && !wire) { if (waterPass && (water || orbit)) wet.push_back({k, e, mi, (int)si}); continue; }
                if (s.imposter && textured && !wire && imposterVs_ && imposterPs_) {
                    ID3D11ShaderResourceView *t = atlas::Get(s.diffuse), *n = atlas::Get(s.normals[0]), *c = atlas::Get(s.mats[0]);
                    if (!t || !n || !c) continue;
                    ID3D11ShaderResourceView* both[2] = {t, c};
                    ctx->PSSetShaderResources(0, 2, both); ctx->PSSetShaderResources(4, 1, &n); ctx->VSSetShaderResources(0, 1, &t);
                    one = s.one; setCB(1, 0); lastTex = -1;
                    ctx->VSSetShader((ID3D11VertexShader*)imposterVs_, nullptr, 0);
                    usePs(imposterPs_);
                    ctx->DrawIndexedInstanced(s.count, (UINT)(e - k), s.first, 0, (UINT)k);
                    ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0);
                    draws++;
                    continue;
                }
                if(s.projectMaterial && projectPs_ && !wire) {
                    if(s.one[7]==2) { soft.push_back({k,e,mi,(int)si}); continue; }
                    float factors[16]; projectShader(s,factors);
                    ctx->DrawIndexedInstanced(s.count,(UINT)(e-k),s.first,0,(UINT)k);
                    one=s.one; ++draws; continue;
                }
                one = s.one;
                bindDetail(s);
                float nmode = bindNormals(s);
                if (s.glowCb && lampsOn && inst[k].second >= 0 && (size_t)inst[k].second >= bulbFirst && (size_t)inst[k].second - bulbFirst < bulbs.size()) lit.push_back({k, e, mi, (int)si});
                if (textured && !wire && s.blend) {            // layered: terrain (1) or paint (2)
                    if ((s.fade || s.adecal) && decals) { soft.push_back({k, e, mi, (int)si}); continue; }   // strip, decal
                    if (bindLayers(s)) {
                        if (s.twoLayer) bindMetal(s);
                        const float layered = (float)s.blend + bindBlend(s);
                        setCB(1, 0, 0, 1, layered, nmode);
                        usePs(layered > 2.03f && layered < 2.5f ? kindPs_[4 + still] : layered < 1.5f ? kindPs_[6 + still] : ps_);
                        lastTex = -1; const bool behind = s.twoLayer && roomPs_[2] && roomOn(m, s); if (behind) usePs(roomPs_[2]);
                        ctx->DrawIndexedInstanced(s.count, (UINT)(e - k), s.first, 0, (UINT)k); if (behind) roomOff();
                        draws++;
                        continue;
                    }
                    grey++;
                }
                int alpha = 0; bool bad = false;
                ID3D11ShaderResourceView* t = textured && !wire && s.diffuse ? atlas::Get(s.diffuse, &bad, &alpha) : nullptr;
                grey += textured && !wire && s.diffuse && !t && !bad;
                if (textured && !wire && s.sdf && (t || !s.diffuse)) {                       // sign lettering, cut out of the sheet by its glyph atlas
                    ID3D11ShaderResourceView* g = atlas::GetWhole(s.sdf);
                    if (!g) continue;                   // not here yet: no blank rectangles meanwhile
                    ID3D11ShaderResourceView* ov = s.overlay ? atlas::GetWhole(s.overlay) : nullptr;
                    ctx->PSSetShaderResources(0, 1, &t); ctx->PSSetShaderResources(8, 1, &g);
                    if (ov) ctx->PSSetShaderResources(3, 1, &ov);
                    setCB(1, 0, 0, t ? 5.0f : 6.0f, !ov ? 0.0f : s.overlayMode ? 4.0f : 3.0f, 0, t ? bindMask(s) : 0.0f, s.tintSharpen); lastTex = -1;
                    float bf[4] = {0, 0, 0, 0}; usePs(ps_);
                    if (samples_ > 1) ctx->OMSetBlendState((ID3D11BlendState*)blendCover_, bf, 0xffffffff);
                    ctx->RSSetState((ID3D11RasterizerState*)rsDecal_);
                    ctx->DrawIndexedInstanced(s.count, (UINT)(e - k), s.first, 0, (UINT)k);
                    ctx->OMSetBlendState(nullptr, bf, 0xffffffff);
                    ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
                    draws++;
                    continue;
                }
                if (t && alpha == 3) continue;          // black placeholder: drawing it gives black squares
                if (s.fade && !s.diffuse && textured && !wire) {     // a decal without colours: its relief
                    if (decals && normalMaps && s.normals[0] && atlas::Get(s.normals[0])) soft.push_back({k, e, mi, (int)si});
                    continue;
                }
                if (s.fade && !t && textured && !wire) continue;     // a decal without its texture is a grey sheet
                const bool behind = t && alpha != 3 && roomPs_[0] && roomPs_[1] && roomOn(m, s);
                if (!behind && t && (alpha == 2 || s.fade) && decals && !m.foliage && s.one[13] < 1.5f) { soft.push_back({k, e, mi, (int)si}); continue; }
                ID3D11ShaderResourceView* ramps = s.vehicleCb && textured && !wire ? atlas::Ramps() : nullptr;
                if (ramps) {                                         // a vehicle prop: its materials and maps
                    if (!neutral_) {
                        const uint8_t px[4] = {128, 128, 255, 255};
                        D3D11_TEXTURE2D_DESC td = {}; td.Width = td.Height = td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                        D3D11_SUBRESOURCE_DATA sd = {px, 4}; ID3D11Texture2D* g = nullptr;
                        if (SUCCEEDED(dev_->CreateTexture2D(&td, &sd, &g))) { dev_->CreateShaderResourceView(g, nullptr, (ID3D11ShaderResourceView**)&neutral_); g->Release(); }
                    }
                    ID3D11ShaderResourceView* M[4];
                    for (int l = 0; l < 4; l++) if (!(M[l] = s.vehicleMaps[l] ? atlas::Get(s.vehicleMaps[l]) : nullptr)) M[l] = (ID3D11ShaderResourceView*)neutral_;
                    ctx->PSSetShaderResources(0, 4, M); ctx->PSSetShaderResources(26, 1, &ramps);
                    ctx->PSSetConstantBuffers(3, 1, (ID3D11Buffer**)&s.vehicleCb);
                    setCB(1, 0, 0, -2, 0, nmode); lastTex = -1; usePs(ps_);
                    ctx->DrawIndexedInstanced(s.count, (UINT)(e - k), s.first, 0, (UINT)k);
                    draws++;
                    continue;
                }
                if (s.plain && !s.vehicleCb && textured && !wire) {
                    bindMetal(s);
                    setCB(1, 0, 0, -1, 0, nmode, bindMask(s), s.tintSharpen); lastTex = -1; usePs(kindPs_[8 + (still && !(s.one[7] > 0))]);
                    ctx->DrawIndexedInstanced(s.count, (UINT)(e - k), s.first, 0, (UINT)k);
                    draws++;
                    continue;
                }
                if (t) bindMetal(s);
                int want = t ? 1 : 0;
                ID3D11ShaderResourceView* ov = t && s.overlay ? atlas::GetWhole(s.overlay) : nullptr;
                if (ov) {
                    ctx->PSSetShaderResources(0, 1, &t); ctx->PSSetShaderResources(3, 1, &ov);
                    setCB(1, 0, 0, 1, s.overlayMode ? 4.0f : 3.0f, nmode, bindMask(s), s.tintSharpen); lastTex = -1;
                } else if (want != lastTex || t) { ctx->PSSetShaderResources(0, 1, &t); setCB((float)want, wire ? 1.0f : 0.0f, 0, 1, 0, t ? nmode : 0, t ? bindMask(s) : -1.0f, s.tintSharpen); lastTex = want; }
                one = s.one;
                bool cover = t && s.one[13] > 0 && samples_ > 1;     // cut-outs: the alpha is their coverage
                float bf[4] = {0, 0, 0, 0};
                const bool leaves = t && s.one[13] > 1.5f && foliagePs_;
                usePs(ov || !t || wire ? leaves ? foliagePs_ : ps_ : leaves ? kindPs_[0] ? kindPs_[0] : foliagePs_ : kindPs_[2 + (still && alpha == 0 && s.one[13] == 0 && !(s.one[7] > 0))]);
                if (behind) { usePs(roomPs_[ov ? 0 : 1]); cover = false; }
                if (leaves) {}
                else if (cover) ctx->OMSetBlendState((ID3D11BlendState*)blendCover_, bf, 0xffffffff);
                ctx->DrawIndexedInstanced(s.count, (UINT)(e - k), s.first, 0, (UINT)k);
                if (!leaves && cover) ctx->OMSetBlendState(nullptr, bf, 0xffffffff);
                if (behind) roomOff();
                draws++;
            }
        }
        usePs(ps_);
        // what is blended goes on in the models' own order, as before: it must not depend on where the camera is
        std::stable_sort(soft.begin(), soft.end(), [](const Soft& a, const Soft& b) { return a.k < b.k; });
        std::stable_sort(wet.begin(), wet.end(), [](const Wet& a, const Wet& b) { return a.k < b.k; });
        std::stable_sort(cables.begin(), cables.end(), [](const Wet& a, const Wet& b) { return a.k < b.k; });
        if (countNow) { ctx->End(count); counting = true; }
        PERF("solid");
        if (!soft.empty()) {                  // decals: blended over what is there, no depth writes, pulled forward
            float bf[4] = {0, 0, 0, 0};
            ctx->OMSetBlendState((ID3D11BlendState*)blendAlpha_, bf, 0xffffffff);
            ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0);
            ctx->RSSetState((ID3D11RasterizerState*)rsDecal_);
            setCB(1, 0, 0, 2);
            int lastModel = -1, lastFade = 0;
            for (auto& d : soft) {
                WorldModel& m = models_[d.model]; askAs(m);
                if (d.model != lastModel) {
                    ID3D11Buffer* bufs[2] = {(ID3D11Buffer*)m.vb, (ID3D11Buffer*)instVb_};
                    UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {0, 0};
                    ctx->IASetVertexBuffers(0, 2, bufs, strides, offs);
                    ctx->IASetIndexBuffer((ID3D11Buffer*)m.ib, DXGI_FORMAT_R32_UINT, 0);
                    lastModel = d.model;
                }
                auto& s = m.subs[d.sub];
                if(s.projectMaterial && projectPs_) {
                    float factors[16]; projectShader(s,factors);
                    ctx->DrawIndexedInstanced(s.count,(UINT)(d.e-d.k),s.first,0,(UINT)d.k);
                    one=s.one; ++draws; continue;
                }
                one = s.one;
                bindDetail(s);
                // the normal map first: what it does to the light on the ground, then the colours on top
                static const bool kNoRelief = getenv("TTPF_NO_RELIEF") != nullptr;      // testing aid
                const float relief = !kNoRelief && s.one[14] > 0 && (!s.blend || s.twoLayer) ? bindNormals(s) : 0.0f;
                const bool glass = !s.fade && !s.adecal && !s.blend && blendGlass_;
                auto lay = [&](bool blended) {
                    if (!blended && glass) ctx->OMSetBlendState((ID3D11BlendState*)blendGlass_, bf, 0xffffffff);
                    if (blended) ctx->OMSetBlendState((ID3D11BlendState*)blendRelief_, bf, 0xffffffff);
                    ctx->DrawIndexedInstanced(s.count, (UINT)(d.e - d.k), s.first, 0, (UINT)d.k);
                    if (blended || glass) ctx->OMSetBlendState((ID3D11BlendState*)blendAlpha_, bf, 0xffffffff);
                    draws++;
                };
                if (s.blend) {                // layered transition strip: its layers, faded by vertex alpha
                    if (!bindLayers(s)) continue;
                    const float how = s.fade ? 3.0f : 4.0f, layered = (float)s.blend + bindBlend(s);
                    if (relief > 0) { setCB(1, 0, -1, how, layered, relief); lay(true); }
                    if (s.one[12] <= 0) continue;
                    setCB(1, 0, 0, how, layered, relief); lastFade = -1;
                } else {
                    int want = s.valpha ? 1 : 0;
                    const float how = s.valpha ? 3.0f : 2.0f, held = bindMask(s);
                    ID3D11ShaderResourceView* t = s.diffuse ? atlas::Get(s.diffuse) : nullptr;
                    ctx->PSSetShaderResources(0, 1, &t);
                    if (relief > 0) { setCB(1, 0, s.diffuse ? -1.0f : -2.0f, how, 0, relief, held, s.tintSharpen); lay(true); }
                    if (s.one[12] <= 0 || !t) continue;
                    setCB(1, 0, 0, how, 0, relief, held, s.tintSharpen); lastFade = want;
                }
                lay(false);
            }
            ctx->OMSetBlendState(nullptr, bf, 0xffffffff);
            ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0);
            ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
        }
        one = kPlain.one; fine = 0;
        ID3D11ShaderResourceView* none = nullptr;
        ctx->PSSetShaderResources(0, 1, &none);
    }
    PERF("decals");
    if (shaded) {                             // the corners the sky's light does not reach
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ctx->CopyResource((ID3D11Texture2D*)depthCopy_, (ID3D11Texture2D*)depthTex_); ctx->ResolveSubresource((ID3D11Texture2D*)sceneTex_, 0, (ID3D11Texture2D*)msaaTex_, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
        ov.depth = (ID3D11ShaderResourceView*)depthSrv_; ov.light = (ID3D11ShaderResourceView*)wideSrv_[0]; ov.normal = (ID3D11ShaderResourceView*)wideSrv_[1]; ov.scene = (ID3D11ShaderResourceView*)sceneSrv_;
        ov.target = rtvs[0]; ov.W = W; ov.H = H; ov.room = room >= 0;
        ctx->RSSetState((ID3D11RasterizerState*)rsSolid_); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0);
        ao.Draw(dev_, ctx, ov);
        ctx->OMSetRenderTargets(nRt, rtvs, (ID3D11DepthStencilView*)dsv_); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0);
        ctx->IASetInputLayout((ID3D11InputLayout*)layout_); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
    }
    PERF("corners");
    {   // before the water: it mirrors them
        static const bool kNone = [] { const char* v = getenv("TTPF_FAR"); return v && *v == '0'; }();      // testing aid
        if (farSrv_ && !kNone && lampsOn && !orbit && textured && !wire && depthSrv_ && sceneSrv_ && samples_ > 1 && sunUp_ < 0.15f) {
            ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->CopyResource((ID3D11Texture2D*)depthCopy_, (ID3D11Texture2D*)depthTex_);
            DrawFarLamps(W, H, (int)hour, rtvs[0], planes, cam); ctx->OMSetRenderTargets(nRt, rtvs, (ID3D11DepthStencilView*)dsv_); boundCb = nullptr; draws++;
            const float bf[4] = {}; ctx->OMSetBlendState(nullptr, bf, 0xffffffff); ctx->RSSetState((ID3D11RasterizerState*)rsSolid_); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->IASetInputLayout((ID3D11InputLayout*)layout_); ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
        }
        PERF("far lamps");
    }
    if (waterPass && (water || !wet.empty())) {
        ctx->ResolveSubresource((ID3D11Texture2D*)sceneTex_, 0, (ID3D11Texture2D*)msaaTex_, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
        // water writes its depth: where two surfaces lie over each other (a river 1.2 m above the marsh) the upper one is seen
        ID3D11DepthStencilView* zv = (ID3D11DepthStencilView*)dsv_;
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ctx->CopyResource((ID3D11Texture2D*)depthCopy_, (ID3D11Texture2D*)depthTex_);
        ctx->OMSetRenderTargets(nRt, rtvs, zv);
        ID3D11ShaderResourceView* v6[6] = {(ID3D11ShaderResourceView*)depthSrv_, (ID3D11ShaderResourceView*)sceneSrv_, (ID3D11ShaderResourceView*)waterMap_[0],
            (ID3D11ShaderResourceView*)waterMap_[1], (ID3D11ShaderResourceView*)waterMap_[2], (ID3D11ShaderResourceView*)waterMap_[3]};
        ctx->PSSetShaderResources(16, 6, v6);
        if (!detailNoise_) MakeDetailNoise();
        ctx->PSSetShaderResources(15, 1, (ID3D11ShaderResourceView**)&detailNoise_);
    }
    if (water && !wire && waterVb_ && waterInst_ && (room < 0 || timecycle.Setting("water_rendering_disabled", 0) < 0.5f)) {
        D3D11_MAPPED_SUBRESOURCE mp;
        if (SUCCEEDED(ctx->Map((ID3D11Buffer*)waterInst_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) {
            Inst w = {{1, 0, 0, floorf(cam[0] / 1000) * 1000, 0, 1, 0, floorf(cam[1] / 1000) * 1000, 0, 0, 1, waterLevel}};
            memcpy(mp.pData, &w, sizeof w);
            ctx->Unmap((ID3D11Buffer*)waterInst_, 0);
            ctx->IASetInputLayout((ID3D11InputLayout*)layout_);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0);
            ctx->PSSetShader((ID3D11PixelShader*)(waterPass ? waterPs_ : ps_), nullptr, 0);
            ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0);
            ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
            ID3D11Buffer* bufs[2] = {(ID3D11Buffer*)waterVb_, (ID3D11Buffer*)waterInst_};
            UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {0, 0};
            ctx->IASetVertexBuffers(0, 2, bufs, strides, offs);
            ctx->IASetIndexBuffer((ID3D11Buffer*)waterIb_, DXGI_FORMAT_R32_UINT, 0);
            static const float zero[16] = {};
            if (waterPass) one = zero;
            setCB(0, 0, 1); one = kPlain.one;
            ctx->DrawIndexedInstanced(6, 1, 0, 0, 0);
            draws++;
        }
    }
    if (waterPass && (water || !wet.empty())) {
        ctx->PSSetShader((ID3D11PixelShader*)waterPs_, nullptr, 0);
        ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsState_, 0);
        ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
        // still water first, then the sheets that run over things
        std::stable_sort(wet.begin(), wet.end(), [&](const Wet& a, const Wet& b) { return !models_[a.model].subs[a.sub].flow && models_[b.model].subs[b.sub].flow; });
        bool flowing = false;
        for (auto& d : wet) {
            WorldModel& m = models_[d.model]; auto& s = m.subs[d.sub]; askAs(m);
            if (s.flow && !flowPs_) continue;
            if (s.flow && !flowing) {
                flowing = true;
                ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0);
                ctx->PSSetShader((ID3D11PixelShader*)flowPs_, nullptr, 0);
                MakeNoise();
                ctx->PSSetShaderResources(24, 2, (ID3D11ShaderResourceView**)noise_);
                static const bool still = getenv("TTPF_NO_SWAY") != nullptr;      // testing aid
                if (flowVs_ && noise_[1] && !still) {
                    ctx->VSSetShader((ID3D11VertexShader*)flowVs_, nullptr, 0);
                    ctx->VSSetShaderResources(25, 1, (ID3D11ShaderResourceView**)&noise_[1]);
                    ctx->VSSetSamplers(0, 1, (ID3D11SamplerState**)&sampler_);
                }
                const float bf[4] = {};
                ctx->OMSetBlendState((ID3D11BlendState*)blendAlpha_, bf, 0xffffffff);
            }
            ID3D11Buffer* bufs[2] = {(ID3D11Buffer*)m.vb, (ID3D11Buffer*)instVb_};
            UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {0, 0};
            ctx->IASetVertexBuffers(0, 2, bufs, strides, offs);
            ctx->IASetIndexBuffer((ID3D11Buffer*)m.ib, DXGI_FORMAT_R32_UINT, 0);
            one = s.one;
            if (s.flow) {
                ID3D11ShaderResourceView* t[2] = {s.diffuse ? atlas::Get(s.diffuse) : nullptr, s.overlay ? atlas::Get(s.overlay) : nullptr};
                ID3D11ShaderResourceView* nm[2] = {s.normals[0] ? atlas::Get(s.normals[0]) : nullptr, s.normals[1] ? atlas::Get(s.normals[1]) : nullptr};
                if (!nm[1]) nm[1] = nm[0];
                ctx->PSSetShaderResources(0, 2, t); ctx->PSSetShaderResources(4, 2, nm);
                ctx->PSSetConstantBuffers(1, 1, (ID3D11Buffer**)&s.terrainCb); ctx->VSSetConstantBuffers(1, 1, (ID3D11Buffer**)&s.terrainCb);
                setCB(1, 0, (float)s.flow, 1, 0, nm[0] && normalMaps ? 1.0f : 0.0f);
            } else {
                static const bool bare = getenv("TTPF_NO_PLANTS") != nullptr;      // testing aid
                ID3D11ShaderResourceView* c = s.maskTex && !bare ? atlas::Get(s.diffuse) : nullptr, *k = c ? atlas::Get(s.maskTex) : nullptr;
                if (k) { ctx->PSSetShaderResources(0, 1, &c); ctx->PSSetShaderResources(2, 1, &k); }
                setCB(1, 0, 0, k ? 7.0f : 1.0f);
            }
            ctx->DrawIndexedInstanced(s.count, (UINT)(d.e - d.k), s.first, 0, (UINT)d.k);
            draws++;
        }
        if (flowing) ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0);
        if (flowing) { const float bf[4] = {}; ctx->OMSetBlendState(nullptr, bf, 0xffffffff); }
        one = kPlain.one;
        ID3D11ShaderResourceView* off[6] = {};
        ctx->PSSetShaderResources(16, 6, off);
        ctx->OMSetRenderTargets(nRt, rtvs, (ID3D11DepthStencilView*)dsv_);
        ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
    }
    PERF("water");
    if (particlesOn && !orbit && textured && !wire && partVs_ && partPs_ && depthSrv_) {
        static const bool still = getenv("TTPF_TIME") != nullptr; static const bool none = getenv("TTPF_NO_PARTICLES") != nullptr; const float fwd[3] = {cosf(pitch) * cosf(yaw), cosf(pitch) * sinf(yaw), sinf(pitch)};
        particles.scripts = scripts; particles.Move(cam, fwd, ImGui::GetIO().DeltaTime, still);
        if (!particles.sprites.empty() && !none) {
            ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->CopyResource((ID3D11Texture2D*)depthCopy_, (ID3D11Texture2D*)depthTex_); ctx->OMSetRenderTargets(nRt, rtvs, (ID3D11DepthStencilView*)dsv_);
            ctx->PSSetShaderResources(16, 1, (ID3D11ShaderResourceView**)&depthSrv_); setCB(1, 0); DrawParticles(draws);
            ID3D11ShaderResourceView* off = nullptr; ctx->PSSetShaderResources(16, 1, &off);
        }
    }
    PERF("particles");
    if (heavy_ > 0 || !rain.items[0].empty()) {
        const float t = tanf(kFov / 2); const Rain::Weather w = {heavy_, added ? 1.0f : timecycle.Get("gpu_fx_density", 1), timecycle.Var(weather, "rain.wind", 0), timecycle.Var(weather, "rain.angle", 0), timecycle.Var(weather, "wind_strength", 0)};
        const Rain::Ground g = {roofZ_.empty() ? nullptr : roofZ_.data(), kRoof, roofAt_[0], roofAt_[1], kRoofSize, waterLevel};
        rain.Move(cam, f, rgt, t * W / H, t, io.DeltaTime, w, g); setCB(1, 0); DrawRain(draws); boundCb = nullptr;
    }
    PERF("rain");
    if (!cables.empty() && cableVs_ && cablePs_) {
        ctx->IASetInputLayout((ID3D11InputLayout*)layout_);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader((ID3D11VertexShader*)cableVs_, nullptr, 0);
        ctx->PSSetShader((ID3D11PixelShader*)cablePs_, nullptr, 0);
        ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0);
        ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
        const float bf[4] = {};
        ctx->OMSetBlendState((ID3D11BlendState*)blendAlpha_, bf, 0xffffffff);
        for (auto& d : cables) {
            WorldModel& m = models_[d.model]; auto& s = m.subs[d.sub]; askAs(m);
            ID3D11Buffer* bufs[2] = {(ID3D11Buffer*)m.vb, (ID3D11Buffer*)instVb_};
            UINT strides[2] = {kStride, sizeof(Inst)}, offs[2] = {0, 0};
            ctx->IASetVertexBuffers(0, 2, bufs, strides, offs);
            ctx->IASetIndexBuffer((ID3D11Buffer*)m.ib, DXGI_FORMAT_R32_UINT, 0);
            ID3D11ShaderResourceView* t = textured && s.diffuse ? atlas::Get(s.diffuse) : nullptr;
            ctx->PSSetShaderResources(0, 1, &t);
            // one: colour, radius | second colour, wind | least opacity, tiling, light | pixel size at 1 m
            const float k[16] = {s.one[0], s.one[1], s.one[2], s.one[3], s.one[4], s.one[7], s.one[5], s.one[6],
                                 s.one[8], s.one[10], s.one[9], 0, 2 * tanf(kFov / 2) / H, 0, 0, 0};
            one = k;
            setCB(t ? 1.0f : 0.0f, 0, 2);          // 2: the shader's clock
            ctx->DrawIndexedInstanced(s.count, (UINT)(d.e - d.k), s.first, 0, (UINT)d.k);
            draws++;
        }
        one = kPlain.one;
        ctx->OMSetBlendState(nullptr, bf, 0xffffffff);
        ctx->VSSetShader((ID3D11VertexShader*)vs_, nullptr, 0);
        ctx->PSSetShader((ID3D11PixelShader*)ps_, nullptr, 0);
    }
    if (orbit && floorGrid) {                 // under the model: 1, 10, 100 m or 10 cm squares by its size
        float ext = std::max({max_[0] - min_[0], max_[1] - min_[1], 0.2f}), step = powf(10.0f, floorf(log10f(ext))), z = min_[2];
        float x0 = (floorf(min_[0] / step) - 1) * step, y0 = (floorf(min_[1] / step) - 1) * step;
        float x1 = (ceilf(max_[0] / step) + 1) * step, y1 = (ceilf(max_[1] / step) + 1) * step;
        for (float x = x0; x <= x1 + step / 2; x += step) { lines.push_back({{x, y0, z}, 0xFF6A6460u}); lines.push_back({{x, y1, z}, 0xFF6A6460u}); }
        for (float y = y0; y <= y1 + step / 2; y += step) { lines.push_back({{x0, y, z}, 0xFF6A6460u}); lines.push_back({{x1, y, z}, 0xFF6A6460u}); }
    }
    // area outline + boxes
    if (!orbit) {
        float z = std::max(0.0f, min_[2]);
        float c[4][3] = {{min_[0], min_[1], z}, {max_[0], min_[1], z}, {max_[0], max_[1], z}, {min_[0], max_[1], z}};
        for (int i = 0; i < 4; i++) { LineVert a{{c[i][0], c[i][1], c[i][2]}, 0xFF30A0FFu}, b{{c[(i + 1) % 4][0], c[(i + 1) % 4][1], c[(i + 1) % 4][2]}, 0xFF30A0FFu}; lines.push_back(a); lines.push_back(b); }
    }
    if (!lines.empty()) {
        if ((int)lines.size() > kLineCap) lines.resize(kLineCap);
        D3D11_MAPPED_SUBRESOURCE mp;
        if (SUCCEEDED(ctx->Map((ID3D11Buffer*)lineVb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) {
            memcpy(mp.pData, lines.data(), lines.size() * sizeof(LineVert));
            ctx->Unmap((ID3D11Buffer*)lineVb_, 0);
            setCB(orbit ? 0.0f : 1.0f, 0);
            ctx->RSSetState((ID3D11RasterizerState*)rsSolid_);
            ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0);
            ctx->IASetInputLayout((ID3D11InputLayout*)lineLayout_);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
            ctx->VSSetShader((ID3D11VertexShader*)lineVs_, nullptr, 0);
            ctx->PSSetShader((ID3D11PixelShader*)linePs_, nullptr, 0);
            UINT stride = sizeof(LineVert), off = 0;
            ctx->IASetVertexBuffers(0, 1, (ID3D11Buffer**)&lineVb_, &stride, &off);
            ctx->Draw((UINT)lines.size(), 0);
        }
    }
    if (cloudy_) {
        ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->CopyResource((ID3D11Texture2D*)depthCopy_, (ID3D11Texture2D*)depthTex_); ctx->ResolveSubresource((ID3D11Texture2D*)sceneTex_, 0, (ID3D11Texture2D*)msaaTex_, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
        clouds.Draw(ctx, cloudView_); ctx->OMSetRenderTargets(nRt, rtvs, (ID3D11DepthStencilView*)dsv_); boundCb = nullptr;
    }
    else if (wet_ && depthSrv_) { ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->CopyResource((ID3D11Texture2D*)depthCopy_, (ID3D11Texture2D*)depthTex_); }
    past_ = wet_ && depthSrv_; memcpy(pastVp_, &vp.m[0][0], 64);
    if(collisionPass && collision_gpu::Active()) collision_gpu::Draw(msaaTex_,depthTex_,&vp.m[0][0],W,H);
    PERF("clouds");
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    ctx->RSSetState((ID3D11RasterizerState*)rsSolid_); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0);
    if (samples_ == 1) ctx->CopyResource((ID3D11Texture2D*)sceneTex_, (ID3D11Texture2D*)msaaTex_);
    else if (!bloomShare || !bloom.Join(dev_, ctx, (ID3D11ShaderResourceView*)msaaSrv_, rtActive ? (ID3D11ShaderResourceView*)directMsaaSrv_ : nullptr, (ID3D11RenderTargetView*)sceneRtv_, rtActive ? (ID3D11RenderTargetView*)directResRtv_ : nullptr, W, H))
        ctx->ResolveSubresource((ID3D11Texture2D*)sceneTex_, 0, (ID3D11Texture2D*)msaaTex_, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
    ctx->OMSetRenderTargets(1, &oldRtv, oldDsv);
    // ray traced sun shadows: every entity chosen by the LOD rule near enough casts (also those off screen)
    if (rtActive) { PERF("plants"); PrepareRt(); Perf::Get().Mark("rt-prepare", false); }
    else if (!rtPending_.empty()) {               // shadows off: let go of the positions kept for them
        for (int mi : rtPending_) {
            WorldModel& m = models_[mi];
            m.rtPending = false; m.rtPos.clear(); m.rtPos.shrink_to_fit(); m.rtIdx.clear(); m.rtIdx.shrink_to_fit();
        }
        rtPending_.clear();
    }
    if (rtActive) {
        {   // the depth each ray starts from
            ID3D11RenderTargetView* z = (ID3D11RenderTargetView*)rtDepthRtv_; ctx->OMSetRenderTargets(1, &z, nullptr);
            ctx->RSSetViewports(1, &v); ctx->RSSetState((ID3D11RasterizerState*)rsSolid_); ctx->OMSetBlendState(nullptr, blend, 0xffffffff);
            ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader((ID3D11VertexShader*)skyVs_, nullptr, 0); ctx->PSSetShader((ID3D11PixelShader*)rtDepthPs_, nullptr, 0);
            ctx->PSSetShaderResources(16, 1, (ID3D11ShaderResourceView**)&rtDepthSrv_);
            ctx->Draw(3, 0);
            ID3D11ShaderResourceView* off = nullptr; ctx->PSSetShaderResources(16, 1, &off);
            ctx->OMSetRenderTargets(1, &oldRtv, oldDsv);
        }
        std::vector<rt::Instance> ri;
        {   // small and far ones were left out: their shadow is a pixel or two
            const size_t per = 2048, jobs = (casters.size() + per - 1) / per; static std::vector<std::vector<rt::Instance>> some; if (some.size() < jobs) some.resize(jobs);
            FramePool::Get().Run(jobs, [&](size_t j) {
                some[j].clear();
                for (size_t k = j * per; k < std::min(casters.size(), (j + 1) * per); k++) {
                    const WorldModel& m = models_[ModelOf(casters[k])]; if (!m.rt) continue;
                    rt::Instance x; MatrixOf(casters[k], (float*)x.m); x.model = m.rt; some[j].push_back(x);
                }
            });
            ri.reserve(casters.size()); for (size_t j = 0; j < jobs; j++) ri.insert(ri.end(), some[j].begin(), some[j].end());
        }
        static const char* who = getenv("TTPF_RT_WHO");      // testing aid: a file that gets the numbers' models
        if (who && frame_ % 50 == 0) {
            std::ofstream f(who); size_t n = 0;
            for (int i : casters) { const WorldEntity e = Entity(i); WorldModel& m = models_[e.model]; if (m.rt) f << n++ << ' ' << m.path << " lod " << (int)e.lodLevel << " z " << e.m[11] << '\n'; }
        }
        M4 ivp = Inverse(vp);
        QueryPerformanceCounter(&q1);
        rt::Trace(ri, &ivp.m[0][0], sun, cam, rtDistance, W, H);
        QueryPerformanceCounter(&q2);
        rtMs = rtMs * 0.9f + 0.1f * (float)((q2.QuadPart - q1.QuadPart) * 1000.0 / qf.QuadPart);
        rtInstances = rt::LastInstances();
    } else rtInstances = 0;
    // everything is in it now: the bloom, the gradient and the tone curve
    ctx->RSSetState((ID3D11RasterizerState*)rsSolid_); ctx->OMSetDepthStencilState((ID3D11DepthStencilState*)dsLine_, 0); ctx->RSSetViewports(1, &v);
    static const bool kNoLocal = [] { const char* v = getenv("TTPF_LOCAL"); return v && *v == '0'; }();      // testing aid
    bloom.Draw(dev_, ctx, (ID3D11ShaderResourceView*)sceneSrv_, (ID3D11RenderTargetView*)outRtv_, W, H, bloomShare, log2f(std::max(exposureNow * 1e-3f, 1e-9f)), aroundLeast, kNoLocal ? 0 : timecycle.Get("postfx_exposure_perpixel_amount", 0.2f), aroundGain);
    if (meter && bloomShare > 0) lamps.Meter(dev_, ctx, skyVs_, meterPs_, sceneSrv_, exposureNow);
    PERF("bloom");
    ctx->OMSetRenderTargets(1, &oldRtv, oldDsv);
    if (nvp) ctx->RSSetViewports(1, &oldVp);
    if (oldRtv) oldRtv->Release(); if (oldDsv) oldDsv->Release();
    ImGui::GetWindowDrawList()->AddImage(ImTextureRef((ImTextureID)(intptr_t)srv_), p0, ImVec2(p0.x + W, p0.y + H));
    QueryPerformanceCounter(&q2);
    PERF("rest");
    lastMs = (float)((q2.QuadPart - q0.QuadPart) * 1000.0 / qf.QuadPart);
    cpuMs = cpuMs * 0.9f + 0.1f * (float)((q2.QuadPart - q0.QuadPart) * 1000.0 / qf.QuadPart);
}
