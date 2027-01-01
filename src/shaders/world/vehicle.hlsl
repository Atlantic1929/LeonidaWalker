// Vehicle props: paint, wear, grime
// Vehicle props, by the game's rule (standard_vehicle_2lyr_prop): the maps pick a place between the material's limits, the
// vertex colours and two tiling masks say where the top layer has worn off.
float3 Ramp(float at, float row, float layer) { return Lin(ramps.SampleLevel(smp, float3(clamp(at, 0.004, 0.996), row, layer), 0).rgb); }
// A sticker, by the game's rule: a picture with its own colours, or one whose red, green and blue say how much of three colours there is. Nothing beyond its edges
float4 StickerColour(float4 t, bool gamma, float how, float4 a, float4 b, float4 c) {
    if (how < 1.5) return float4(gamma ? Lin(t.rgb) : t.rgb, t.a);
    return float4(saturate(a.rgb * t.r * a.a + b.rgb * t.g * b.a + c.rgb * t.b * c.a), saturate(t.r * a.a + t.g * b.a + t.b * c.a));
}
// A number plate, by the game's rule: letters of a 16 x 4 sheet over its picture, pressed out of it
static float2 pressed = 0;                                // what the letters add to the normal map
float3 Lettering(float2 uv, float3 base) {
    const float2 size = ttAmount.zw - ttAmount.xy, at = (uv - ttAmount.xy) / size; if (uvSet.w < 0 || any(at < 0) || any(at >= 1)) return base;
    const float2 cells = float2(vtAmount.w, vtGain.w), cell = at * cells; const int n = (int)cell.x; if (n > 7) return base;
    const float code = n < 4 ? ttGain[n] : power[n - 4]; const float2 o = float2(fmod(code, 16) / 16, floor(code / 16) / 4), t = o + frac(cell) * float2(0.0625, 0.24);
    const float2 dx = ddx(uv) / 2, dy = ddy(uv) / 2; const float d = nrm2.SampleGrad(smp, t, dx, dy).r, w = max(max(abs(dx.x), abs(dx.y)), max(abs(dy.x), abs(dy.y)));
    float3 ink = vtAmount.rgb; if (uvSet.y > 0.5) { const float k = saturate((d - uvSet.w + 2 * w) / max(3 * w, 1e-6)); ink = lerp(vtGain.rgb, ink, k * k * (3 - 2 * k)); }
    const float there = saturate((d - (uvSet.y > 0.5 ? uvSet.z : 0.5)) / max(2 * w, 1e-4) + 0.5);      // (the game cuts hard here, and smooths over time)
    pressed = (wrap[0].SampleGrad(smp, t, dx, dy).rg - 0.5) * there; return lerp(base, ink, there);
}
struct Shine { float3 colour; float metal, rough, coat, coatRough, shade; };
struct Wear { float3 colour; float much; };             // what shows where the top layer is gone
Shine Coat(VO i, int k, out Wear worn) {
    Shine s; worn.colour = 0; worn.much = 0;
    float at = tex.Sample(smp, i.uv).g;
    float3 m = tex1.Sample(smp, i.uv).rgb;
    float4 a = vk[k], b = vk[k + 1], c = vk[k + 2], d = vk[k + 3];
    s.colour = a.r < 0 ? Ramp(at, c.x, c.y) : a.rgb;
    s.metal = lerp(b.x, b.y, m.r); s.rough = lerp(b.z, b.w, m.g); s.shade = m.b;
    s.coat = a.w; s.coatRough = d.x;
    float2 u = i.uv * d.z;
    float3 q = d.y > 0.5 ? tex2.Sample(smp, u).rgb : tex3.Sample(smp, u).rgb;
    if (d.w > 0 && k < 2560) {
        float4 gain = vk[k + 4], low = vk[k + 5], sharp = vk[k + 6], much = vk[k + 7], from = vk[k + 8], to = vk[k + 9];
        float age = lerp(much.w, from.w, mat.w);
        float3 f = saturate((age - from.rgb) / max(to.rgb - from.rgb, 1e-4)) * age * much.rgb;
        float3 v = i.wt.gba;
        v.r -= (v.g + v.b) * sharp.w;
        v = pow(saturate((low.rgb + gain.rgb * q) * f * saturate(v)) + 1e-6, 1 / max(sharp.rgb * sharp.rgb, 1e-3));
        float w = saturate(v.r + v.g + v.b); worn.much = saturate((w - gain.w) / low.w);
        worn.colour = Ramp((w - to.w) / d.w, c.z, c.w);       // its ramp runs from hardly to badly worn
    }
    return s;
}
// Liveries over it, by the game's rule: the red of a mask says how strongly, its blue which paint, its green where between that paint's three colours. Two liveries of two masks each.
// Constants in cbuffer T, four rows a livery, a bit a paint. Lower mask: laid, shows the picture, colours run, 1 everywhere / 2 by its texture; upper: the same, 1 there is one;
// upper: hides the lower paint, the lower picture, is laid only where high, a picture (1, 2 linear); scales
bool Bit(float bits, uint n) { return ((uint)bits >> n & 1) != 0; }
Shine Mix(Shine a, Shine b, float t) { a.colour = lerp(a.colour, b.colour, t); a.metal = lerp(a.metal, b.metal, t); a.rough = lerp(a.rough, b.rough, t); a.coat = lerp(a.coat, b.coat, t); a.coatRough = lerp(a.coatRough, b.coatRough, t); return a; }
Shine Laid(VO i, uint row, float at, bool runs, float3 picture, float shows) {
    const int k = 2586 + row * 12; Wear no; Shine s = Coat(i, k, no);
    [branch] if (runs) {
        const float3 w = saturate(float3(1 - 2 * at, 1 - 2 * abs(at - 0.5), 2 * at - 1)); const Shine b = Coat(i, k + 4, no), c = Coat(i, k + 8, no);
        s.colour = s.colour * w.x + b.colour * w.y + c.colour * w.z; s.metal = dot(w, float3(s.metal, b.metal, c.metal)); s.rough = dot(w, float3(s.rough, b.rough, c.rough)); s.coat = dot(w, float3(s.coat, b.coat, c.coat)); s.coatRough = dot(w, float3(s.coatRough, b.coatRough, c.coatRough));
    }
    s.colour = lerp(s.colour, picture, shows); return s;
}
Shine Livery(VO i, Shine s, float2 uv, uint rows, Texture2D<float4> low, Texture2D<float4> high, Texture2D<float4> art, float4 A, float4 B, float4 C, float4 D) {
    const float2 dx = ddx(uv), dy = ddy(uv); float3 picture = 0, up = 0; float cutPaint = 0, cutPicture = 0, over = 0, overArt = 0; uint top = 0;
    if (C.w > 0.5) { picture = art.SampleGrad(smp, uv * D.z, dx * D.z, dy * D.z).rgb; if (C.w > 1.5) picture = Lin(picture); }
    if (B.w > 0.5) {
        up = high.SampleGrad(smp, uv * D.y, dx * D.y, dy * D.y).rgb; top = min((uint)(up.b * 16), 15); const float most = saturate((up.r - 0.52) * 2.084), any = saturate((up.r - 0.1) * 2.5);
        overArt = C.w > 0.5 && Bit(B.y, top) ? most : 0; over = Bit(B.x, top) ? any : Bit(C.z, top) ? most : overArt; cutPaint = Bit(C.x, top) ? any : 0; cutPicture = Bit(C.y, top) ? any : 0;
    }
    if (A.w > 0.5) {
        const float3 m = A.w < 1.5 ? float3(1, 0, 0) : low.SampleGrad(smp, uv * D.x, dx * D.x, dy * D.x).rgb; const uint row = min((uint)(m.b * 16), 15);
        const float shows = C.w > 0.5 && Bit(A.y, row) ? saturate(saturate((m.r - 0.52) * 2.084) - cutPicture) : 0, lies = Bit(A.x, row) ? saturate(saturate((m.r - 0.1) * 2.5) - cutPaint) : shows;
        [branch] if (lies > 0) s = Mix(s, Laid(i, rows + row, m.g, Bit(A.z, row), picture, shows), lies);
    }
    [branch] if (over > 0) s = Mix(s, Laid(i, rows + 16 + top, up.g, Bit(B.z, top), picture, overArt), over);
    return s;
}
Shine Vehicle(VO i) {
    Wear worn; Shine s = Coat(i, 10 * (int)(i.vt.a * 255 + 0.5), worn);
    if (params.y < -2.15 && params.y > -2.5) {
        [branch] if (i.vt.r > 0.5) s = Livery(i, s, i.uv1, 0, wrap[0], wrap[1], wrap[2], vtAmount, vtGain, vtKeep, uvSet);
        [branch] if (i.vt.g > 0.5) s = Livery(i, s, i.uv2, 32, wrap[3], wrap[4], wrap[5], ttAmount, ttGain, power, float4(uv0Scale, lookupSet, tintSet));
    }
    s.colour = lerp(s.colour, worn.colour, worn.much); s.coat *= 1 - worn.much;
    return s;
}
