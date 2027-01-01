// Lamp lenses and windows of vehicles (added to world.hlsl and water.hlsl), after the game's standard_vehicle_alpha / standard_vehicle_glass: a thin
// sheet of coloured glass. It takes its part of each colour of the light behind it and adds what it mirrors; the picture is blended by two colours
cbuffer G : register(b1) { float4 gk[16]; };
struct Sheet2 { float4 add : SV_Target0; float4 keep : SV_Target1; };
Sheet2 gps(VO i) {
    GradeAt(i.p.y * grEye.w);
    Sheet2 o; UnderClouds(i.w);
    float3 v = cam.xyz - i.w; const float dist = length(v); v /= dist;
    const float3 n0 = normalize(i.n);
    float3 flat_ = cross(ddx(i.w), ddy(i.w)); if (dot(flat_, v) < 0) flat_ = -flat_;
    if (dot(flat_, n0) < 0) discard;                                // its back: a window has a sheet for the other side
    float4 paint = tex.Sample(smp, i.uv); float3 al = Lin(paint.rgb), map = tex3.Sample(smp, i.uv).rgb;
    [branch] if (gk[15].z > 0.5) {                                  // a sticker on it
        clip(min(min(i.uv1.x, i.uv1.y), min(1 - i.uv1.x, 1 - i.uv1.y)));
        paint = StickerColour(nrm1.Sample(smp, i.uv1), fmod(mat.y, 2) > 0.5, gk[15].z, gk[5], gk[6], gk[7]); clip(paint.a - 0.004); al = paint.rgb; if (gk[4].w > 0.5) map.rg = nrm2.Sample(smp, i.uv1).rg;
    }
    float3 n = n0;
    [branch] if (mat.x > 0.5 && dot(i.tg.xyz, i.tg.xyz) > 1e-6) {
        const float3 tg = normalize(i.tg.xyz - n0 * dot(n0, i.tg.xyz)), bt = cross(tg, n0) * (i.tg.w < 0 ? -1 : 1);
        float2 nm = nrm0.Sample(smp, i.uv).rg * 2 - 1; const float up = sqrt(max(1 - dot(nm, nm), 1e-4)); nm *= gk[4].x;
        n = normalize(n0 * up + tg * nm.x + bt * nm.y);
    }
    Grime film = (Grime)0; [branch] if (mat.y > 1.5) { film = Grimy(i.uv1, i.uv2, i.vt.r, i.vt.g, i.vt.b > 0.5); if (dot(i.tg.xyz, i.tg.xyz) > 1e-6) { const float3 tg = normalize(i.tg.xyz - n0 * dot(n0, i.tg.xyz)), bt = cross(tg, n0) * (i.tg.w < 0 ? -1 : 1); n = normalize(n + (tg * film.grain.x + bt * film.grain.y) * film.much); } }
    // which glass it is: a place in a small picture of colours, the upper half what scatters light, the lower what swallows it
    const float2 at = float2(i.wt.g, i.wt.b * 0.25);
    float3 sc = tex1.SampleLevel(smp, at + float2(0, 0.125), 0).rgb, ta = tex1.SampleLevel(smp, at + float2(0, 0.625), 0).rgb;
    const uint area = min(uint(i.wt.a * 255 + 0.5), 14); const float2 dye = area & 1 ? gk[8 + area / 2].zw : gk[8 + area / 2].xy;      // what this vehicle has its glass tinted with
    if (i.wt.a * 255 < 14.5 && dot(dye, 1) > 0) { const uint c = uint(dye.x + 0.5); ta = float3(c & 255, c >> 8 & 255, c >> 16) / 255; sc = dye.y / 255; }
    const float3 sg = sc * gk[0].xyz * (1 + (al - 1) * gk[0].w), ext = max(ta * gk[1].xyz * (1 - al * gk[1].w) + sg, 1e-6);
    // how thick, straight through and as one looks
    const float nv = max(abs(dot(n0, v)), 1e-4), part = min(saturate(1 - gk[4].y - tex2.Sample(smp, i.uv).a), (1 - film.much) * (1 - film.much));
    float t = max(gk[2].y * part + gk[2].x, 0); t = max(lerp(t, min((gk[2].w > 0 ? 1 / nv : nv) * t, gk[2].z), abs(gk[2].w)), 0);
    const float3 tr = exp(-ext * t);
    // what lies on it, and how much of it there is at all
    float a = saturate(paint.a) * i.wt.r;
    if (film.much > 0) {
        const bool window = i.vt.b > 0.5; const float thick = saturate((window ? DR(21).z : DR(24).y) * film.much / max(a, 1e-3)); al = lerp(al, film.colour, thick * thick);
        map.g = lerp(map.g, film.rough, film.metal); a = max(a, saturate(film.cover));
    }
    const float cov = gk[3].y < 1 ? saturate((a - gk[3].y) / (1 - gk[3].y)) : 0, is = saturate(a / max(gk[3].x, 1e-4));
    const float metal = map.r, rough = clamp(map.g * gk[4].z, 0.03, 1), nvn = max(dot(n, v), 1e-3);
    const float3 f0 = lerp(0.04, al, metal), F = f0 + (max(1 - rough, f0) - f0) * pow(1 - nvn, 5), L = SunDir(), h = normalize(v + L);
    const float nl = saturate(dot(n, L)), vh = saturate(dot(v, h));
    const Lit lamp = LampLight(i.w, i.p.xy, n, v, f0, max(rough, 0.1), 1);
    const float3 light = Amb(n) + SunL() * nl + lamp.diffuse, around = Amb(-n) + SunL() * 0.25 + lamp.around;
    const float3 mirror = Mirror(i.w, n, v, dist, rough) * F + lamp.mirror + SunL() * nl * (f0 + (1 - f0) * pow(1 - vh, 5)) * Glint(max(rough, 0.05), saturate(dot(n, h)), nl, nvn, vh);
    const float much = (1 - cov) * is;
    const float3 add = al * (1 - metal) * lerp(light, around, (1 - gk[3].w) * (1 - cov)) * cov + much * around * sg / ext * (1 - tr) + mirror * is;
    const float3 keep = (1 - cov) * (1 + is * (tr * (1 - F * is) - 1));
    if (Studio()) {             // (this picture is kept as the eye sees it: what is added goes by what is there)
        const float3 seen = scene.Load(int3(i.p.xy, 0)).rgb, k = pow(max(keep, 0), 1 / 2.2);
        o.add = float4(max(Bright(add + keep * UnTone(seen)) - k * seen, 0), 0); o.keep = float4(k, 1); return o;
    }
    o.add = float4(Haze(add, i.w) - Haze(0, i.w) * dot(keep, 1.0 / 3), 0); o.add = max(o.add, 0); o.keep = float4(saturate(keep), 1);
    return o;
}
