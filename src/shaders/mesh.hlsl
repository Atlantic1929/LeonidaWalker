// The plain model preview
cbuffer C : register(b0) { row_major float4x4 viewProj; float4 color; float4 lightDir; float4 params; };
Texture2D tex : register(t0);
SamplerState smp : register(s0);
struct VI { float3 p : POSITION; float3 n : NORMAL; float2 uv : TEXCOORD; };
struct VO { float4 p : SV_POSITION; float3 n : NORMAL; float2 uv : TEXCOORD; };
VO vs(VI i) { VO o; o.p = mul(float4(i.p, 1), viewProj); o.n = i.n; o.uv = i.uv; return o; }
float4 ps(VO i, bool front : SV_IsFrontFace) : SV_TARGET {
    if (params.y > 0.5) return float4(0.05, 0.06, 0.07, 1) * (1 - params.z) + float4(1, 0.75, 0.2, 1) * params.z;
    float3 n = normalize(i.n);
    float3 base = color.rgb;
    int mode = (int)params.x;
    if (mode == 2) return float4(n * 0.5 + 0.5, 1);
    if (mode == 4 && params.w > 0.5) {
        float4 t = tex.Sample(smp, i.uv);
        if (color.a > 0.5) clip(t.a - 0.3);
        base = t.rgb;
    }
    if (mode == 3) {
        float2 c = floor(frac(i.uv) * 8);
        float k = fmod(c.x + c.y, 2);
        base = lerp(float3(0.25, 0.27, 0.3), float3(0.85, 0.87, 0.9), k);
        base *= float3(0.6 + 0.4 * frac(i.uv.x), 0.6 + 0.4 * frac(i.uv.y), 1);
    }
    float d = abs(dot(n, lightDir.xyz));
    float hemi = lerp(0.16, 0.30, n.z * 0.5 + 0.5);
    float3 c = base * (hemi + 0.75 * d) + pow(d, 24) * 0.12;
    c = lerp(c, float3(1, 0.7, 0.2), params.z * 0.45);
    return float4(c, 1);
}
