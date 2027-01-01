// Light of the lamps near a point
// The lamps that reach a point, after the game's lighting of local lights (CS_lightAtlas_Sprite): inverse square, eased to
// nothing at the falloff, a spot's edge by its own curve, a tube as the nearest point of its line. Lamps of a building light
// only what is inside it, and planes keep their light in their room. bounce: a stand-in for the light off a room's walls, which
// the game has from its probes
struct Lit { float3 diffuse, mirror, bounce, back, around; };       // around: for what scatters light inside, from every side alike (1 / 4 pi)
Lit LampLight(float3 w, float2 px, float3 n, float3 v, float3 f0, float rough, float shiny) {
    Lit o; o.diffuse = o.mirror = o.bounce = o.back = o.around = 0;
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
        const bool more = cuts == 15; float4 s = 0, g = 0; if (more) { s = lampT[cut]; g = lampT[cut + 1]; cut += 2; cuts = (uint)g.z; }
        for (uint j = 0; j < cuts; j++) { float4 p = lampT[cut + j]; const float c1 = saturate(dot(p.xyz, q) + p.w); light *= c1 * c1; }
        o.bounce += light * (f.w / (d2 + 1));
        l *= rsqrt(max(d2, 1e-6));
        float t = saturate(dot(d.xyz, -l) * d.w + e.w), t2 = t * t;
        light *= t * (t - t2 + t2 * t2 * (3 - 2 * t2));
        [branch] if (g.y > 0.5) {       // the picture it throws, laid over its cone
            const float go = dot(d.xyz, -l); if (go <= 1e-3) continue;
            light *= beams.SampleLevel(smp, float3(clamp(0.5 + 0.5 * g.w / go * float2(dot(cross(d.xyz, s.xyz), -l), dot(s.xyz, l)), 0.002, 0.998), g.y - 1), 0).rgb;
        }
        [branch] if (more) { if (s.w > 0) { l = d.xyz * s.w - q; d2 = dot(l, l); l *= rsqrt(max(d2, 1e-8)); } light /= max(d2, 1e-4); } else light /= max(d2, 0.01);      // the cone is that of its place, the light comes from the disc before it
        float nl = dot(n, l); o.around += light * 0.25;
        o.diffuse += light * (thinLit >= 0 ? saturate(nl) * front * (1 - 0.5 * pow(1 - saturate(nl), 5)) + Through(thinLit, n, v, l) : leaf ? saturate(nl * 0.6 + 0.4) : saturate(nl) * front);
        [branch] if (backMuch > 0 && nl > 0) o.back += light * Back(nl, max(dot(n, v), 1e-3), saturate(dot(l, v)), saturate(dot(v, normalize(v + l))), f0, 0);
        float gleam = nl, size = 0;
        [branch] if (g.x > 0 && shiny > 0) {    // a disc is mirrored from the point of it that the mirrored look comes closest to
            const float3 c = l * sqrt(d2), r = reflect(-v, n), flat_ = r - d.xyz * (saturate(dot(d.xyz, r)) + 0.001); const float3 off = flat_ * (dot(d.xyz, c) / dot(d.xyz, flat_)) - c;
            const float3 to = c + off * saturate(g.x * rsqrt(max(dot(off, off), 1e-12))); const float e2 = max(dot(to, to), 1e-6);
            light *= max(d2, 1e-4) / e2; l = to * rsqrt(e2); gleam = dot(n, l); size = g.x * rsqrt(e2);
        }
        if (shiny > 0 && gleam > 0) {
            float3 hv = normalize(v + l); float vh = saturate(dot(v, hv));
            const float wide = max(rough * rough, 0.006), sharp = wide * wide * (vh + 0.001);      // a larger lamp is not a brighter one (the game's rule)
            o.mirror += light * (sharp / (sharp + 0.25 * size * (3 * wide + size))) * gleam * (f0 + (1 - f0) * pow(1 - vh, 5)) * Glint(rough, saturate(dot(n, hv)), gleam, max(dot(n, v), 1e-3), vh);
        }
    }
    if (room) o.bounce *= 0.6; else o.bounce = 0;
    return o;
}
