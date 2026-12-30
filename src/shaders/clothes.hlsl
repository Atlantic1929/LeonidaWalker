// People and clothes (Clothes tab)
struct Tones { float4 low, mid, high; };
struct Pattern { float4 u, v; Tones face, back; };
struct Slot { float4 weaveU, weaveV; Tones face, back; Pattern pattern[4]; float4 shade; };
cbuffer Frame : register(b0) { row_major float4x4 viewProj; float4 eye, key, bake; };
cbuffer Material : register(b1) { Slot slots[8]; float4 all; float4 mode; float4 what; float4 back; float4 tint; };
Texture2D colourTex : register(t0); Texture2D normalTex : register(t1); Texture2D maskTex : register(t2); Texture2D idTex : register(t3);
Texture2D weaveTex[8] : register(t4); Texture2D patternTex[32] : register(t12); Texture2D tintTex : register(t44);
SamplerState wrap : register(s0); SamplerState points : register(s1); SamplerState border : register(s2); SamplerState mirrored : register(s3);
struct VI { float3 p : POSITION; float3 n : NORMAL; float2 uv : TEXCOORD0; float2 uv1 : TEXCOORD1; };
struct VO { float4 p : SV_POSITION; float3 w : WORLD; float3 n : NORMAL; float2 uv : TEXCOORD0; float2 uv1 : TEXCOORD1; };
VO vs(VI i) {
    VO o; o.p = mul(float4(i.p, 1), viewProj); o.w = i.p;
    if (back.x > 0) { const float4 q = mul(float4(i.p + normalize(i.p - eye.xyz) * back.x, 1), viewProj); o.p.z = q.z / q.w * o.p.w; } o.n = i.n; o.uv = i.uv; o.uv1 = i.uv1;
    if (bake.x > 0.5) { const float2 at = i.uv - bake.yz; o.p = float4(at.x * 2 - 1, 1 - at.y * 2, 0.5, 1); }
    return o;
}
float3 ToLinear(float3 c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
float3 ToSrgb(float3 c) { c = saturate(c); return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - 0.055; }
float3 Ramp(Tones t, float h) { return h < 0.5 ? lerp(t.low.rgb, t.mid.rgb, 2 * h) : lerp(t.mid.rgb, t.high.rgb, 2 * h - 1); }
float4 PatternAt(int slot, int i, float2 uv, float2 dx, float2 dy, int flags) {
    float4 c = 0; const int at = slot * 4 + i;
    [unroll] for (int k = 0; k < 32; k++) { [branch] if (k == at) {
        if (flags & 0xB0) c = patternTex[k].SampleGrad(border, uv, dx, dy); else if (flags & 0x40) c = patternTex[k].SampleGrad(mirrored, uv, dx, dy); else c = patternTex[k].SampleGrad(wrap, uv, dx, dy); } }
    return c;
}
// One face of the cloth (docs/TECHNICAL.md, "Clothes"): the yarn's colour by the height of the weave, then four patterns or one print
float3 Face(Slot s, bool back, float h, float4 p[4]) {
    Tones yarn = s.face; if (back) yarn = s.back;
    float3 c = lerp(h.xxx, Ramp(yarn, h), yarn.mid.a);
    Tones t[4]; [unroll] for (int k = 0; k < 4; k++) { t[k] = s.pattern[k].face; if (back) t[k] = s.pattern[k].back; }
    if (all.y > 0.5) {
        const float3 r = p[0].rgb; float3 q;
        if (t[0].mid.a > 0) {
            const float g = h < 0.5 ? 2 * h * r.g : 1 - 2 * (1 - h) * (1 - r.g);
            q = lerp(r, Ramp(t[0], g), t[0].mid.a); q = lerp(q, Ramp(t[1], g), t[1].mid.a * r.r); q = lerp(q, Ramp(t[2], g), t[2].mid.a * r.b);
        } else { const float3 l = ToLinear(r); q = h < 0.5 ? 2 * h * l : 1 - 2 * (1 - h) * (1 - l); }
        return lerp(c, q, saturate(p[0].a * s.pattern[0].v.w));
    }
    [unroll] for (int i = 0; i < 4; i++) c = lerp(c, Ramp(t[i], h), saturate(p[i].r * s.pattern[i].v.w * t[i].mid.a));
    return c;
}
float3 Cloth(float2 uv, float2 uv1, float2 dx, float2 dy) {
    const int id = what.x > 0.5 ? min(7, (int)(idTex.Sample(points, uv).r * 63)) : 0; const Slot s = slots[id];
    float h = 0.5;
    if (s.weaveU.w > 0.5) {
        const float2 at = float2(dot(s.weaveU.xyz, float3(uv1, 1)), dot(s.weaveV.xyz, float3(uv1, 1))), gx = float2(dot(s.weaveU.xy, dx), dot(s.weaveV.xy, dx)), gy = float2(dot(s.weaveU.xy, dy), dot(s.weaveV.xy, dy));
        [unroll] for (int k = 0; k < 8; k++) { [branch] if (k == id) h = weaveTex[k].SampleGrad(wrap, at, gx, gy).g; }
    }
    float4 p[4];
    [unroll] for (int i = 0; i < 4; i++) {
        const Pattern q = s.pattern[i]; const int flags = (int)q.u.w; p[i] = 0;
        const float2 at = float2(dot(q.u.xyz, float3(uv1, 1)), dot(q.v.xyz, float3(uv1, 1))), gx = float2(dot(q.u.xy, dx), dot(q.v.xy, dx)), gy = float2(dot(q.u.xy, dy), dot(q.v.xy, dy));
        [branch] if (q.v.w > 0) p[i] = PatternAt(id, i, at, gx, gy, flags);
        if ((flags & 4) && all.y < 0.5) p[i].r = 1 - p[i].r;
    }
    float3 c = Face(s, false, h, p);
    const float3 m = what.y > 0.5 ? maskTex.Sample(wrap, uv).rgb : float3(0, 0.5, 0.5);
    if (s.back.mid.a > 0 && all.x > 0) c = lerp(c, Face(s, true, h, p), saturate(m.r * all.x));
    if (what.y > 0.5) {
        if (s.shade.y > 0) {
            float g = m.g < 0.5 ? 0.5 * pow(max(2 * m.g, 1e-5), s.shade.x) : 1 - 0.5 * pow(max(2 - 2 * m.g, 1e-5), s.shade.x); g = ToLinear(g.xxx).x;
            const float3 q = c < all.z ? c * g / max(all.z, 1e-4) : 1 - (1 - g) * (1 - c) / max(1 - all.z, 1e-4); c = lerp(c, q, s.shade.y);
        }
        c = lerp(c, saturate(c + 2 * m.b - 2 * all.w), s.shade.z);
    }
    return c;
}
struct PO { float4 colour : SV_TARGET0; float4 normal : SV_TARGET1; };
PO ps(VO i, bool front : SV_IsFrontFace) {
    float3 c = 0.55; float alpha = 1;
    const float2 dx = ddx(i.uv1), dy = ddy(i.uv1);
    if (mode.x > 0.5) c = Cloth(i.uv, i.uv1, dx, dy);
    else if (what.z > 0.5) { const float4 t = colourTex.Sample(wrap, i.uv); c = ToLinear(t.rgb); alpha = t.a;
        // coded for a table of tints (PS_DeferredPedTextured_*_Tint): green is the place in it, red and blue how much of the second and third tint
        if (back.z > 2.5) {
            c = t.rgb; if (tint.x > 0) c = tintTex.SampleLevel(mirrored, float2(t.g, tint.x), 0).rgb;
            if (tint.y > 0 && tint.y != tint.x) c = lerp(c, tintTex.SampleLevel(mirrored, float2(t.g, tint.y), 0).rgb, t.r);
            if (tint.z > 0) c = lerp(c, tintTex.SampleLevel(mirrored, float2(t.g, tint.z), 0).rgb, t.b);
        } else if (back.z > 1.5 || (back.z > 0.5 && min(abs(t.r - 0.5), abs(t.b - 0.5)) > 0.47)) c = ToLinear(t.ggg);
    }
    // the body always has plain underwear on, whatever is worn over it
    const bool plain = back.y > 0.5 && abs(i.w.x) < 0.19 && ((i.w.z > (back.y > 1.5 ? -0.2 : -0.25) && i.w.z < 0.0) || (back.y > 1.5 && i.w.z > 0.12 && i.w.z < 0.285)); if (plain) c = 0.09;
    if (mode.y > 0.5) clip(alpha - 0.35);
    float3 t = float3(0, 0, 1);
    if (mode.z > 0.5) { t.xy = normalTex.Sample(wrap, i.uv).rg * 2 - 1; t.z = sqrt(saturate(1 - dot(t.xy, t.xy))); if (plain) t = float3(0, 0, 1); }
    PO o; o.normal = float4(t * 0.5 + 0.5, 1);
    if (bake.x > 0.5) { o.colour = float4(ToSrgb(c), mode.y > 0.5 ? alpha : 1); return o; }
    float3 n = normalize(i.n); const float3 v = normalize(eye.xyz - i.w); if (dot(n, v) < 0) n = -n;
    const float3 px = ddx(i.w), py = ddy(i.w); const float2 ux = ddx(i.uv), uy = ddy(i.uv);
    const float3 a = cross(py, n), b = cross(n, px); const float3 T = a * ux.x + b * uy.x, B = a * ux.y + b * uy.y; const float inv = rsqrt(max(max(dot(T, T), dot(B, B)), 1e-20));
    if (mode.z > 0.5) n = normalize(T * inv * t.x + B * inv * t.y * bake.w + n * t.z);
    const float3 l = key.xyz, hv = normalize(l + v); const float skin = what.w;
    const float wrapped = saturate((dot(n, l) + 0.25) / 1.25), sky = 0.5 + 0.5 * n.z, rim = pow(1 - saturate(dot(n, v)), 3);
    float3 light = float3(1.0, 0.97, 0.92) * wrapped * 1.25 + lerp(float3(0.16, 0.15, 0.15), float3(0.42, 0.46, 0.54), sky);
    float3 r = c * light + pow(saturate(dot(n, hv)), lerp(18, 34, skin)) * 0.06 * wrapped + rim * 0.05 * sky;
    r = lerp(r, float3(1, 0.6, 0.15), mode.w * 0.25);
    r = r * 1.15 / (1 + 0.3 * max(r.r, max(r.g, r.b)));
    o.colour = float4(ToSrgb(r), 1); return o;
}
