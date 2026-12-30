// Rooms behind the glass of windows, and which windows are lit
#if ROOM
// A room behind the glass (standard_.._interior): a box as deep, wide and high as the vertices say, whose walls are two cubes, one of
// colours and one of light, with a sheet of furniture some way in. It shines through the glass by the lights of the window's group
cbuffer R : register(b10) { float4 rCell; float4 rMore; float4 rGlass; float4 rThick; float4 rHow; float4 rLast; };      // ROOM_CONSTANTS
TextureCube roomColour : register(t45);
TextureCube roomGlow : register(t46);
Texture2D roomThings : register(t47);
struct Win { float3 pos; uint e0, e1, e2, group, flags; };
struct WinG { float3 mid; uint seed; float reach[6]; int type; float pad; };
struct WinS { float now, before; int from; uint spread, rgb, rgbBefore; };
StructuredBuffer<Win> wins : register(t40);
StructuredBuffer<WinG> winGroups : register(t41);
StructuredBuffer<WinS> winStates : register(t42);
StructuredBuffer<uint> winHeads : register(t43);           // the windows by where they are: cells of 4 m
StructuredBuffer<uint> winItems : register(t44);
cbuffer QW : register(b9) { float4 wK; float4 wFade; uint4 wPalette[16]; };
float3 WindowLight(float3 p) {
    int3 c = (int3)floor(p / 4); uint h = (uint)(c.x * 73856093 ^ c.y * 19349663 ^ c.z * 83492791) & 0xfffff, a = winHeads[h], z = min(winHeads[h + 1], a + 96); float best = 1; int at = -1;
    [loop] for (uint j = a; j < z; j++) {
        Win w = wins[winItems[j]]; float3 x = float3(f16tof32(w.e0), f16tof32(w.e0 >> 16), f16tof32(w.e1)), y = float3(f16tof32(w.e1 >> 16), f16tof32(w.e2), f16tof32(w.e2 >> 16)), r = w.pos - p;
        float2 o = abs(float2(dot(r, x) / max(dot(x, x), 1e-6), dot(r, y) / max(dot(y, y), 1e-6)) - 0.5) - 0.5; float d = abs(dot(r, normalize(cross(x, y)))) + 4 * max(max(o.x, o.y), 0);
        if (d < best) { best = d; at = (int)winItems[j]; }
    }
    if (at < 0) return wFade.z;
    Win w = wins[at]; WinG g = winGroups[w.group]; WinS s = winStates[g.type];
    uint rnd = (w.flags >> 6 & 63) + g.seed; rnd ^= rnd >> 16; rnd *= 0x85ebca6bu; rnd ^= rnd >> 13; rnd *= 0xc2b2ae35u; rnd ^= rnd >> 16;
    bool now = (int)wK.x >= s.from + (int)(s.spread ? rnd % s.spread : 0); float light = w.flags & 0x20000000 ? 1 : now ? s.now : s.before; uint rgb = now ? s.rgb : s.rgbBefore;
    if (!(rgb & 0xffffff)) { if (w.flags & 0x10000000) return 0; uint q = w.flags & 63; rgb = w.flags >> 31 && s.rgb & 0xffffff ? s.rgb : wPalette[q >> 2][q & 3]; }
    return float3(rgb & 255, rgb >> 8 & 255, rgb >> 16 & 255) / 255 * light;
}
float RoomWrap(float x, float n) { return frac(x * n + (fmod(n, 2) < 0.5 ? 0 : 0.5)) * 2 - 1; }      // n rooms side by side
float3 RoomBehind(VO i, float a, inout float3 wall) {
    float3 N = normalize(i.n), T = normalize(i.rt.xyz - N * dot(i.rt.xyz, N)), U = cross(N, T) * (i.rt.w < 0 ? -1 : 1), D = i.w - cam.xyz; float dist = length(D); D /= max(dist, 1e-4);
    const uint4 c = (uint4)round(i.rc * 255); const bool own = round(rHow.x) == 1;
    const float w = max(own ? 1 - i.ru.y : rCell.w, 0.05), h = max(w * (own ? i.ru.x : rMore.x), 0.05), W = max(own ? 5 * i.rc.y : rCell.z, 0.01), nx = max(round(20 * i.rc.w), 1), ny = max(round(rCell.y), 1), cur = round(rCell.x);
    const float nz = own ? (c.x >> 2) + 1 : 1 + round(31.875 * i.rc.x), turn = own ? c.x & 3 : round(3 * i.rc.y), nc = cur < 1 ? max(1, nx + cur - 1) : nx * cur;
    float3 l = float3(dot(D, T) / (w * nx), dot(D, U) / (ny * h), min(dot(D, N), -1e-4) / (w * W * nz)), p = float3(i.uv2.x - 0.5, w * (0.5 - i.uv2.y) / (ny * h), 0.5);
    l = abs(l) < 1e-6 ? 1e-6 : l; const float3 hit = ((l > 0 ? 0.5 : -0.5) - p) / l; const float t = max(min(hit.x, min(hit.y, hit.z)), 0); const float3 q = p + l * t;
    float3 r = float3(RoomWrap(q.x, nc), RoomWrap(q.y, ny), RoomWrap(q.z, nz));
    if (hit.z <= hit.x && hit.z <= hit.y) r.z = -1; else if (hit.x <= hit.y) r.x = l.x > 0 ? 1 : -1; else r.y = l.y > 0 ? 1 : -1;
    float sn, cs; sincos(turn * 1.5707963, sn, cs); const float3 d = float3(cs * r.z - sn * r.x, cs * r.x + sn * r.z, r.y);
    uint side, high; roomColour.GetDimensions(side, high); const float pix = wK.z * 512 / w, far_ = log2(max((dist + t) * pix * side / 512, 1));
    float3 col = roomColour.SampleLevel(smp, d, far_).rgb, lit = roomGlow.SampleLevel(smp, d, far_).rgb;
    float4 th = 0; const float tf = rMore.y * w * W / max(-dot(D, N), 1e-4); const float2 f = p.xy + l.xy * tf;      // furniture: four pictures and their mirrors
    if (c.z != 255 && all(abs(f) < 0.5)) {
        float2 g = float2(frac(nc * (f.x + 0.5)), frac(ny * (0.5 - f.y))); const uint row = c.z < 151 ? c.z / 15 : 9, k = row >> 1; if (row & 1) g.x = 1 - g.x;
        roomThings.GetDimensions(side, high); g = clamp(g, 0.004, 0.996) * 0.5 + float2(k == 1 || k > 2 ? 0.5 : 0, k > 1 ? 0.5 : 0); th = roomThings.SampleLevel(smp, g, clamp(log2((dist + tf) * pix * side / 1024), 0, 6)); th.rgb = Lin(th.rgb);
    }
    float much = saturate(th.a / max(rMore.z, 1e-3)); const float shine = th.a > rMore.z ? exp2(22.9598 * th.a) * 1.15622e-5 + 0.966161 : 1;
    if (a > 0 && rHow.w == 1) { const float2 e = saturate(10 * (0.5 - abs(f))); much *= e.x * e.y; }
    const float2 day = 0.025 + (wFade.w - 0.025) * pow(saturate(1 - float2(rMore.y * w, t) / max(rMore.w, 0.01)), 2);       // daylight, the deeper the less
    const float3 seen = much * th.rgb * day.x + (1 - much) * col * day.y, there = (1 - much) * col + much * th.rgb; lit = (1 - much) * lit + rHow.z * much * shine;
    const float nv = max(abs(dot(D, N)), 1e-4), glass = 1 - a >= 0.02 ? 1 - a : 0; const float thick = max(lerp(rThick.x, min(rThick.y, rThick.x * (rThick.z > 0 ? 1 / nv : nv)), abs(rThick.z)), 0);
    const float3 through = exp(-rGlass.rgb * (1 - rGlass.w * wall) * thick);
    const float frost = rHow.w == 1 && a > 0.05 ? rLast.x * (a < 0.156863 ? 1 - 0.9 * saturate(6.375 * a) : 0.1 - 0.1 * saturate(1.18605 * (a - 0.156863))) : 1, own_ = saturate((a - 0.19607) * 1.24389) + (a > 0.0980392 && a < 0.176471 ? 0.4 : 0);
    const float3 light = rHow.y * through * pow(nv, rThick.w) * lit * lerp(there, wall, own_) * glass * frost;
    wall = lerp(wall, through * through * lerp(wall, seen, glass), glass);
    return dot(light, 1) > 0 && !Studio() ? light * WindowLight(i.w) * aMore.z : 0;
}
#endif
