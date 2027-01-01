// Layers of paint and ground, close-up detail, relief
// a, n: the part of the picture that is light from the sky and the ground (not brought into range), and the normal, for ao.cpp
// s: what it mirrors (reflectance, as a square root) and how rough it is (0: we give it no gloss), for the decals on it
struct PO { float4 c : SV_Target0; float4 d : SV_Target1; float4 a : SV_Target2; float4 n : SV_Target3; float4 s : SV_Target4; };
static bool leaf = false;
// a plant's material map: 1 - red comes through, green is its roughness. leafAway: the side of the leaf one sees is its back; thinLit: what lamps shine through (below 0: nothing said)
static float leafThin = 0.5, thinLit = -1;
static bool leafAway = false;
// Thin surfaces (grass on the ground, cloth, nets), after PS_*_PBR_MATERIAL_TRANSLUCENCY: t how much comes through (the material's
// "translucency"). front: what is left of the light on the side one sees. Through: what the light behind gives, seen from here;
// above 0.5 it gathers around the sun
static float front = 1;
float Through(float t, float3 n, float3 v, float3 s) {
    const float much = saturate(2 * t), ahead = saturate(2 * t - 1), g = 0.9 * ahead;
    const float e = exp2((0.0913707 * much * much - 0.0961797) / max(0.2 * t, 1e-4)), edge = 1 - 0.5 * pow(1 - saturate(abs(dot(n, v))), 5);
    front = (1 - 0.6 * much) * edge;
    return 0.25 * e * (e * e + 3) * (1 - 0.82838 * ahead) * ((1 - g * g) * pow(max(1 + g * g + 2 * g * dot(v, s), 1e-4), -1.5) + 2) * 0.5 * edge * saturate(-dot(n, s));
}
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
    if (s.x == 0 && s.w == 0 && dtTable[l].w == 0) return 0;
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
// roughness it adds: one share where it is dark, half another where it is bright
float DetailDull(int l, float3 d) { const float2 k = float2(int2(dtTable[l].w, dtTable[l].w << 16) >> 16) / 16384; return k.x * saturate(-2 * d.z) + 0.5 * k.y * saturate(2 * d.z); }
// a stored normal t with detail d on it, scaled by the material's strength
float3 Fine(float3 t, float3 d, float s) {
    float2 n = t.xy * 2 - 1;
    n = (n * (1 - dot(n, d.xy) * 0.5) + d.xy) * s;
    return float3(n, sqrt(max(1 - dot(n, n), 1e-4)));
}
float2 ScaledUV(float2 uv, float2 s) { return float2(uv.x * s.x, 1 - s.y * (1 - uv.y)); }
float3 Lin(float3 c) { return pow(max(c, 0), 2.2); }
float2 MapUV(VO i, float set) { return set < 1.5 ? i.uv : set < 2.5 ? i.uv1 : i.uv2; }              // lookup and tint maps
static float2 deepBy = 0;       // deep.hlsl: how far the layers' pictures are moved
float2 SetUV(VO i, float set) { return (set < 1.5 ? i.uv * uv0Scale + uv0Offset : i.uv1 * uv1Scale + uv1Offset) + deepBy; }               // the layers
float3 Bump(float3 t, float s) { float2 m = (t.xy * 2 - 1) * s; return float3(m, sqrt(max(1 - dot(m, m), 1e-4))); }   // z is not stored
// relief of a layer lying by uv0 (set 1), turned to the vertices' tangents: a normal as stored, and one around 0
float3 LyingDetail(float3 d, float set, float2x2 turn) { return set < 1.5 ? float3(mul(d.xy, turn), d.z) : d; }
float3 Lying(float3 t, float set, float2x2 turn) { return set < 1.5 ? float3(mul(t.xy * 2 - 1, turn) * 0.5 + 0.5, t.z) : t; }
