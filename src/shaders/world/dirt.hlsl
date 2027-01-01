// Dirt on a vehicle, by the game's rule (PS 8272, wheels PS 8592): light, medium and heavy dirt and mud, each where a corner's own value reaches its window,
// each by its channel of one picture; rain draws streaks into it. The numbers are garage::DirtRows, 26 rows from vk[2560]
#define DR(n) vk[2560 + (n)]
static float2 grain = 0, mudGrain = 0; static float dirtAll = 0;      // what it does to the normal map
float Kind(float x, float2 window, float2 how) { return pow(max(smoothstep(window.x, window.y, x), 1e-6), how.y) * how.x; }
Shine Dirty(VO i, Shine s) {
    const bool wheel = i.vt.b < 0.5; const float x = i.wt.r, up = wheel ? saturate((i.vt.b * 255 - 64) / 63.75) : saturate((i.vt.b * 255 - 128) / 127.5);
    const bool stuck = params.y < -2.5; const float size = wheel ? 1 : DR(23).w; const float2 uv = (stuck ? i.uv2 : i.uv1) * size;      // (a sticker has its own place in uv1: its streaks are left out)
    const float3 m = dirtMask.Sample(smp, uv * DR(8).z).rgb, r = stuck ? 0 : dirtRain.Sample(smp, i.uv2 * size * DR(8).w).rgb - 0.5;
    const float mud = wheel ? Kind(x, DR(5).xy, DR(8).xy) * m.b * DR(1).w : Kind(x, DR(4).zw, DR(7).zw) * m.b * DR(0).w;
    float all = max(max(Kind(x, DR(3).xy, DR(6).xy) * m.r * DR(0).x, DR(1).x * m.r), max(Kind(x, DR(3).zw, DR(6).zw) * m.g * DR(0).y, Kind(x, DR(4).xy, DR(7).xy) * m.b * DR(0).z));
    all = saturate(all + saturate(1 - 2 * up) * r.r * DR(2).x + saturate(4 * up - 3) * r.g * DR(2).y + saturate(2 * up - 1) * r.b * DR(2).z); all = max(all, mud);
    if (wheel) all = lerp(DR(22).w, DR(23).x, all) * saturate(1.85 * tex.Sample(smp, i.uv).g); else all = lerp(DR(23).y, DR(23).z, all);
    if (all <= 0) return s;
    const float3 g = fine.Sample(smp, float3(uv * (wheel ? DR(10).y : DR(10).x), wheel ? DR(10).w : DR(10).z)).rgb; const float v = (g.b - 0.5) * 2 * DR(11).x;
    const float wet = max(x >= DR(1).z ? DR(1).y : 0, mud * (wheel ? DR(5).w : DR(5).z));
    s.colour = lerp(s.colour, DR(9).rgb * (1 - DR(9).w * saturate(wet)), smoothstep(DR(18).z, DR(18).w, all));
    s.rough = saturate(lerp(s.rough, lerp(lerp(DR(16).x, DR(16).y, v), lerp(DR(16).z, DR(16).w, v), saturate(wet)), smoothstep(DR(18).x, DR(18).y, all)));
    s.metal = saturate(lerp(s.metal, lerp(DR(17).x, DR(17).y, v), smoothstep(DR(17).z, DR(17).w, all)));
    const float over = smoothstep(0, 1, all); s.coat = saturate(s.coat - DR(19).x * over); s.coatRough = saturate(s.coatRough + DR(19).y * over);
    const float2 w = wheel ? DR(12).xy : DR(11).zw; grain = (g.rg * 2 - 1) * DR(11).y * saturate((all - w.x) / (w.y - w.x)); dirtAll = all;
    [branch] if (mud > 0) {
        const float2 k = wheel ? DR(14).zw : DR(14).xy, n = fine.Sample(smp, float3(uv * (wheel ? DR(12).w : DR(12).z), wheel ? DR(13).y : DR(13).x)).rg * 2 - 1;
        mudGrain = n * (wheel ? DR(13).w : DR(13).z) * saturate((mud - k.x) / (k.y - k.x));
    }
    return s;
}
// On glass it lies thicker where there is much, and lets a part of the light through (PS 8949, lenses PS 8802). uv2: which the streaks lie on
struct Grime { float much, cover, rough; float3 colour; float2 grain; float metal; };
Grime Grimy(float2 uv, float2 uv2, float corner, float up, bool window) {
    uv *= DR(23).w; uv2 *= DR(23).w; Grime o = (Grime)0; const float x = corner * DR(19).z; const float3 m = dirtMask.Sample(smp, uv * DR(8).z).rgb, r = dirtRain.Sample(smp, uv2 * DR(8).w).rgb - 0.5;
    float all = max(max(Kind(x, DR(3).xy, DR(6).xy) * m.r * DR(0).x, x < 0.05 ? 0 : DR(1).x * m.r), max(Kind(x, DR(3).zw, DR(6).zw) * m.g * DR(0).y, Kind(x, DR(4).xy, DR(7).xy) * m.b * DR(0).z));
    all = saturate(all + saturate(1 - 2 * up) * r.r * DR(2).x + saturate(4 * up - 3) * r.g * DR(2).y + saturate(2 * up - 1) * r.b * DR(2).z);
    const float cut = window ? DR(21).w : DR(24).z, bend = all < cut ? window ? DR(22).y : DR(25).x : window ? DR(22).x : DR(24).w; all = all > 0 ? cut * pow(all / cut, bend) : 0;
    if (!window) all = max(all, Kind(corner * DR(25).w, DR(4).zw, DR(7).zw) * m.b * DR(0).w);
    if (all <= 0) return o;
    const float3 g = fine.Sample(smp, float3(uv * DR(10).x, DR(10).z)).rgb; const float v = (g.b - 0.5) * 2 * DR(11).x; const float2 w = window ? DR(20).xy : DR(25).yz;
    o.much = saturate(all); o.cover = all * (window ? DR(21).x : DR(24).x); o.colour = DR(9).rgb; o.grain = (g.rg * 2 - 1) * DR(11).y * DR(22).z * saturate((all - DR(20).z) / (DR(20).w - DR(20).z));
    o.rough = lerp(DR(16).x, DR(16).y, v); o.metal = smoothstep(w.x, w.y, all); return o;      // (metal: how far its gloss counts)
}
