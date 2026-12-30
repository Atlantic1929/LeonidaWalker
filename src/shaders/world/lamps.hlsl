// Light of the lamps near a point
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
        o.diffuse += light * (thinLit >= 0 ? saturate(nl) * front * (1 - 0.5 * pow(1 - saturate(nl), 5)) + Through(thinLit, n, v, l) : leaf ? saturate(nl * 0.6 + 0.4) : saturate(nl) * front);
        if (shiny > 0 && nl > 0) {
            float3 hv = normalize(v + l); float vh = saturate(dot(v, hv));
            o.mirror += light * nl * (f0 + (1 - f0) * pow(1 - vh, 5)) * Glint(rough, saturate(dot(n, hv)), nl, max(dot(n, v), 1e-3), vh);
        }
    }
    if (room) o.bounce *= 0.6; else o.bounce = 0;
    return o;
}
