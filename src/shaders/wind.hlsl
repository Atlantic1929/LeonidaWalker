// Plants in the wind (after world.hlsl): the vertex shader of parts whose colour0 says which branch a vertex is on. After VS_TexturedDeferred of the game's trees and trunks:
// every branch bends as a whole and carries what grows on it; two reads of a noise picture, a slow and a fast one, are its swaying, and more of the fast one the harder it blows
struct Bone {
    uint what, chain0, chain1; float t;         // how many it hangs on | its curve << 8; which, from the trunk on, a byte each; where on the last of them it grows (0 .. 1)
    float gives, len, along, count;             // how much it gives; metres; how far it leans with the wind; how many branches the plant has
    float4 range; float4 amount;                // the wind at which it begins and has all, how often slow and fast; how far slow and fast
    float4 a1, a2, dir;                         // across it, in the frame of what it hangs on; along it (dot(p, xyz) + w: metres from where it grows)
};
StructuredBuffer<Bone> bones : register(t57);   // the whole plant, then its branches
Texture2D windNoise : register(t58);
Texture2D windCurve : register(t59);            // by the wind: branches, leaves; by the distance: b
SamplerState windWrap : register(s1);
cbuffer Wd : register(b7) { float4 wdWind; float4 wdHow; };                 // metres a second, w: speed; time / 2 pi, how far away branches move, 1: it blows
cbuffer Lf : register(b8) { float4 lfRange; float4 lfAmount; float4 lfMore; };   // leaves: wind from, to, how often slow, fast; along the tangent slow, fast, the bitangent; the normal, 1: leaves, time by strength

// how a bent branch lies, by its kind: displacement a u^2 + b u^4 of its length, and the slope of that
static const float kA[8] = {0.22187, 0.3326, 0.37457, 0.36482, 0.3, 0.22, 0.12, 0}, kB[8] = {0.75403, 0.39892, 0.12943, 0.02458, 0, -0.01, -0.02, 0};
static const float kA2[8] = {0.44375, 0.6652, 0.74914, 0.72963, 0.6, 0.44, 0.24, 0}, kB2[8] = {3.01612, 1.5957, 0.51771, 0.09831, 0, -0.04, 0.08, 0};

uint3 Pcg(uint3 v) { v = v * 1664525u + 1013904223u; v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y; v ^= v >> 16; v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y; return v; }
void Where(uint seed, uint which, float2 often, out float2 slow, out float2 fast) {       // two places in the noise that wander in a direction of their own
    const uint3 h = Pcg(uint3(seed, which, 77)), g = Pcg(h); const float2 from = (h.xy >> 8) / 16777216.0; float2 d = (g.xy >> 8) / 8388608.0 - 1; d /= max(length(d), 1e-4);
    slow = from + d * often.x * 0.01 * wdHow.x; fast = from + d * often.y * 0.01 * wdHow.x;
}
float3 Curve(float x) { return windCurve.SampleLevel(windWrap, float2((saturate(x) * 127 + 0.5) / 128, 0.5), 0).rgb; }

// how far a point at u (0 .. 1) of a branch goes; slope: what turns whatever grows there
float3 Bend(Bone b, float3 a1, float3 a2, float u, float share, uint seed, uint which, float3 w, float speed, out float2 slope) {
    const float g = b.gives * share * Curve((speed - b.range.x) / max(b.range.y - b.range.x, 1e-4)).x;
    float2 at0, at1; Where(seed, which, b.range.zw, at0, at1);
    const float2 n = lerp(windNoise.SampleLevel(windWrap, at0, 0).rg, windNoise.SampleLevel(windWrap, at1, 0).rg, g) * 2 - 1;
    const float2 to = n * lerp(b.amount.x, b.amount.y, g) + float2(dot(w, a1), dot(w, a2)) * g * b.along;
    const uint k = b.what >> 8 & 7; const float u2 = u * u; const float2 disp = (kA[k] * u2 + kB[k] * u2 * u2) * to;
    slope = (kA2[k] + kB2[k] * u2) * u / max(b.len, 1e-4) * to;
    // it keeps its length: what bends to the side comes down
    const float2 l = sqrt(1 + slope * slope), e = float2(abs(slope.x) > 0.001 ? disp.x / slope.x : 0, abs(slope.y) > 0.001 ? disp.y / slope.y : 0) * (l - 1); const float3 c = cross(a1, a2);
    return (disp.x * a1 - e.x * c) / l.x + (disp.y * a2 - e.y * c) / l.y;
}

VO windvs(VI i) {
    const float3 colour = i.vx.yzw; i.vx.yzw = 0;           // which branch, which leaf, how freely it flutters
    const Bone whole = bones[0]; const uint own = (uint)(colour.x * 255 + 0.5);
    [branch] if (wdHow.z > 0 && own < (uint)whole.count) {
        const float3 root = float3(i.r0.w, i.r1.w, i.r2.w); const uint3 cell = asuint(int3(root * 10)); const uint seed = Pcg(cell).x;
        // the wind along the plant's own axes
        const float3 ax = float3(i.r0.x, i.r1.x, i.r2.x), ay = float3(i.r0.y, i.r1.y, i.r2.y), az = float3(i.r0.z, i.r1.z, i.r2.z);
        const float speed = wdWind.w; float3 w = float3(dot(ax, wdWind.xyz) / max(length(ax), 1e-6), dot(ay, wdWind.xyz) / max(length(ay), 1e-6), dot(az, wdWind.xyz) / max(length(az), 1e-6)); w = speed > 1e-4 ? w / max(length(w), 1e-6) : 0;
        const float near = 1 - Curve(1 + (distance(cam.xyz, root) - wdHow.y) / 20).z; float3 off = 0; float2 s;
        [branch] if (near < 1) off = Bend(whole, whole.a1.xyz, whole.a2.xyz, saturate((dot(i.p, whole.dir.xyz) + whole.dir.w) / max(whole.len, 1e-4)), 1, seed, 0, w, speed, s) * (1 - near);
        [branch] if (near > 0) {
            const Bone last = bones[1 + own]; const uint n = last.what & 255; float3x3 frame = float3x3(1, 0, 0, 0, 1, 0, 0, 0, 1);
            [loop] for (uint k = 0; k <= n; k++) {
                const uint at = k == n ? own : (k < 4 ? last.chain0 >> (8 * k) : last.chain1 >> (8 * (k - 4))) & 255; const Bone b = bones[1 + at];
                float u;                                      // on a branch it hangs on: where the next one grows
                if (k == n) u = saturate((dot(i.p, last.dir.xyz) + last.dir.w) / max(last.len, 1e-4));
                else if (k + 1 == n) u = last.t;
                else u = bones[1 + ((k + 1 < 4 ? last.chain0 >> (8 * (k + 1)) : last.chain1 >> (8 * (k - 3))) & 255)].t;
                const float3 a1 = mul(b.a1.xyz, frame), a2 = mul(b.a2.xyz, frame), c = cross(a1, a2);
                off += Bend(b, a1, a2, u, near, seed, 1 + at, w, speed, s) * near;
                frame = float3x3(normalize(a1 - s.x * c), normalize(a2 - s.y * c), normalize(c + s.x * a1 + s.y * a2));
            }
            [branch] if (lfMore.z > 0 && colour.z > 0) {      // a leaf flutters
                const float g = saturate(Curve((speed - lfRange.x) / max(lfRange.y - lfRange.x, 1e-4)).y * near), late = lfMore.w * colour.z;
                float2 at0, at1; Where(seed ^ 0x9E3779B9u, (uint)(colour.y * 255 + 0.5) + 1000 * (own + 1), lfRange.zw, at0, at1);
                const float2 go = normalize(at1 - at0 + 1e-6) * 0.01 * late; at0 += go * lfRange.z; at1 += go * lfRange.w;
                const float3 m = lerp(windNoise.SampleLevel(windWrap, at0, 0).rgb, windNoise.SampleLevel(windWrap, at1, 0).rgb, g) * 2 - 1;
                const float3 t = i.tg.xyz, across = cross(t, i.n) * (i.tg.w < 0 ? -1 : 1);
                off += 0.01 * colour.z * (t * m.r * lerp(lfAmount.x, lfAmount.y, g) + across * m.g * lerp(lfAmount.z, lfAmount.w, g) + i.n * m.b * lerp(lfMore.x, lfMore.y, g));
            }
        }
        i.p += off;
    }
    return vs(i);
}
