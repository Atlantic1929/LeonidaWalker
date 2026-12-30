// Lamps and lit windows seen from far (added to world.hlsl)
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
    GradeAt(p.y * grEye.w); PO o; o.a = o.n = o.s = 0; o.d = 0; float3 l = tex.Load(int3(p.xy, 0)).rgb; if (dot(l, 1) <= 1e-6) discard;
    o.c = float4(Bright(l), 0); return o;      // (added)
}
