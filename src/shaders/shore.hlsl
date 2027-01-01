// Waves that break on the shore (added between world.hlsl and water.hlsl). After the game's CS_CompositeSimDataIntoOutputTexture (height) and PS_ResolveWaterSurface
// (slope, foam). A map says of each place: r where along the shore, g and a which way the sea is, b kind of shore and metres to the shoreline
cbuffer Sh : register(b8) {
    float4 shNear; float4 shGrid;                       // north-west corner of the near map, 1 / its size, 1: there are waves; the raised water: its middle, half its size, sea level
    float4 shScale, shKinds, shBreak, shCrash, shWash, shStay;      // of 4 kinds of shore: squeeze, which waves; of 4 waves: when it breaks, crashes, washes; of the shores: foam that stays
    float4 shNow; float4 shHave[3];                     // waves since the start, how much further out waves without wash end, height; which of the 3 x 3 tiles there are
};
Texture2D shoreNear : register(t62); Texture2D shoreFar : register(t63);
Texture2DArray shoreWave : register(t10);               // of 4 waves, u: its way to the shore, v: across it. 0 to 3: b height, a how much of it is water; 4 to 7: r, g slope, b foam, a its reach
Texture2D shoreDice : register(t11);
struct Breakers { float high, angle, foam; float2 out_; bool any; float wash, covers, D; };        // metres; radians, uphill towards out_ (to the sea); how much it washes over sand, how much of a wave is there, how far out
float4 Smooth(Texture2D t, float2 uv, float2 size) {    // cubic B-spline in four samples
    const float2 p = uv * size - 0.5, f = frac(p), c = floor(p), f2 = f * f, f3 = f2 * f, g = 1 - f;
    const float2 w0 = g * g * g / 6, w1 = (4 - 6 * f2 + 3 * f3) / 6, w3 = f3 / 6, a = w0 + w1, b = 1 - a, l = (c - 0.5 + w1 / a) / size, h = (c + 1.5 + w3 / b) / size;
    return (t.SampleLevel(smp, l, 0) * a.x + t.SampleLevel(smp, float2(h.x, l.y), 0) * b.x) * a.y + (t.SampleLevel(smp, float2(l.x, h.y), 0) * a.x + t.SampleLevel(smp, h, 0) * b.x) * b.y;
}
float Dice(float n) { float f = frac(n * 3.14159274); f *= f + 37.44; return frac(2 * f * f); }
float Along(float x) { const float c = floor(x), f = x - c; return lerp(Dice(c), Dice(c + 1), f * f * (3 - 2 * f)); }
float Stretch(float x) { return x < 1 ? x : (pow(x, 1.5) - 1) * 2 / 3 + 1; }       // further out the waves are wider apart
struct Wave { float high, angle, foam, gone, reach, covers; };
// one of the two rows of waves that follow each other
Wave OneWave(uint row, float D, float F, float along, uint kind, bool wash, float scale, float size) {
    Wave o = (Wave)0; const float whole = floor(F), ph = F - whole, d = D * 0.1, wide = d < 1 ? d : pow(0.15 * D - 0.5, 2.0 / 3); const int odd = ((uint)whole & 1) + row;
    const int j = (((int)floor(wide + ph) + odd) & ~1) - odd; const int id = (int)whole + j;
    const float chance = Dice((float)(id & 0x7ff)); const uint kinds = (uint)shKinds[kind]; uint w = min((uint)(chance * 4), 3); if (!(kinds >> w & 1)) w = firstbitlow(kinds);
    // the line of the wave is not straight, nor is it everywhere as high
    const float line_ = w == 2 ? 6.5 : kind == 3 ? 0.5 : wash ? 2.5 : 4.5; const float4 q = shoreDice.SampleLevel(smp, float2(chance + 2 * along, 1 - 0.125 * (line_ + (chance > 0.5))), 0);
    const float x = j - ph, bend = (q.r + 0.05 * Along(along * 512)) * (0.5 * saturate(x) + 0.5), y = x + bend;
    float from = max(y, 0), to = Stretch(from + 1); from = Stretch(from); if (wash) from += 0.3 * (1 - q.a) * (1 - q.a) * saturate(1 - from);
    float late = saturate(-y) / (1 - bend); late = 1 - late * late;
    const float s = (d - from) / (to - from), age = 3.16498 - id + F - late * bend, u = age * 0.240097;
    if (u < 0 || u > 1 || s < 0 || s > 1) return o;
    const float crash = shCrash[w], washes = shWash[w] + 0.015, after = (u - washes) / (0.985 - shWash[w]);
    float much = lerp(q.a, 1, saturate((u - crash) * 33.3333)) * size * saturate(2 * age); if (!wash) much *= saturate(1 - after);
    const float t = wash ? u : min(u, washes); const float2 uv = float2(max(0.2 * t, 1.2 * t - 0.2), (1 - (1 - s) * (1 - s)) * 0.984375 + 0.0117188);
    const float4 a = shoreWave.SampleLevel(smp, float3(uv, w), 0), b = shoreWave.SampleLevel(smp, float3(uv, w + 4), 0);
    const float back = (0.1 * saturate(after) + 0.2) * scale, edge = lerp(back, 0.8 - 0.5 * saturate((u - shBreak[w]) / (crash - shBreak[w])), saturate(1 - (u - crash) / (washes - crash))), reach = saturate(1 - (1 - a.a) / max(edge, 1e-3));
    const float lift = wash * (kind == 3 ? 0.15 : 0.05) * much * reach * saturate(1 - s);
    o.high = (shNow.z * much * a.b - lift) / scale + lift; o.angle = (lerp(b.g * b.g, b.r * b.r, much) * 6.28319 - 1.5708) * much;
    o.foam = b.b * much * (wash ? 1 : reach); o.gone = u > shWash[w]; o.reach = b.a * much; o.covers = reach; return o;
}
Breakers ShoreAt(float2 p) {
    Breakers o = (Breakers)0; if (shNear.w < 0.5) return o;
    const float2 n = float2(p.x - shNear.x, shNear.y - p.y) * shNear.z, f = float2((p.x + 13312) / 16384, (24576 - p.y) / 33792), e = abs(n * 2 - 1); if (any(f < 0.001) || any(f > 0.999)) return o;
    float far = saturate(5 * (max(e.x, e.y) - 0.8)); far = far * far * (3 - 2 * far); if (far < 1) { const uint2 c = (uint2)clamp(n * 3, 0, 2.99); if (shHave[c.y][c.x] < 0.5) far = 1; }
    float4 quick = 0; if (far < 1) quick = shoreNear.SampleLevel(smp, n, 0) * (1 - far); if (far > 0) quick += shoreFar.SampleLevel(smp, f, 0) * far;
    if (length(quick.ga * 2 - 1) < 0.03) return o;
    float4 m = 0; if (far < 1) m = Smooth(shoreNear, n, 768) * (1 - far); if (far > 0) m += Smooth(shoreFar, f, float2(1024, 2112)) * far;
    const float2 way = m.ga * 2 - 1; const float l = length(way), size = saturate((l - 0.156863) * 1.18605); if (size <= 0) return o;
    const uint b = (uint)(m.b * 255), kind = b >> 6; const bool wash = kind == 3 ? (b >> 5 & 1) : kind == 0; const float scale = shScale[kind];
    const float D = (frac(m.b * (kind == 3 ? 7.96875 : 3.98438)) * 60 - 5 + (wash ? 0 : shNow.y)) * scale; if (D > 51.6498) return o;
    o.any = true; o.out_ = float2(way.x, -way.y) / l;
    const float F = shNow.x - 2 * Along(m.r * 5.12) - 0.05 * Along(m.r * 458.752); const float near = max(D, 0);
    const Wave a = OneWave(0, D, F, m.r, kind, wash, scale, size), c = OneWave(1, D, F, m.r, kind, wash, scale, size);
    const float ka = a.gone ? 1 - c.reach : 1, kc = c.gone ? 1 - a.reach : 1;          // the next wave runs over the one that washes back
    float stay = 1 - saturate(0.02 * D); stay *= stay * shStay[kind] * size; if (!wash) { const float k = min(5 * saturate(0.02 * D), 1) - 1; stay *= 1 - k * k; }
    o.high = a.high * ka + c.high * kc; o.angle = a.angle * ka + c.angle * kc; o.foam = saturate(max(a.foam * ka + c.foam * kc, stay));
    o.wash = wash ? size : 0; o.covers = max(max(a.covers, c.covers), D > 10); o.D = D; return o;
}
// where a wave has washed back the sea sinks a little into the sand; deep: water over the sand here, metres
float Sinks(Breakers b, float deep) {
    const float still = deep - b.high, k = saturate(1 - (b.D - 5) / 7), out_ = saturate(b.D - 9); return min(0, still - 0.1 + 0.13 * out_ + (0.13 - 0.13 * out_ - (1 - k * k) * (still + 0.03)) * b.covers) * b.wash;
}
// the raised water: rings of squares around the camera; towards its rim each ring takes the shape of the next, coarser one. r2.xy: the middle of the ring inside
VO shvs(VI i) {
    const float s = i.r0.x, rim = saturate((max(abs(i.p.x), abs(i.p.y)) / 64 - 0.75) * 5); const float2 g = i.p.xy, q = g - 2 * frac(g * 0.5) * rim; const float2 at = q * s + float2(i.r0.w, i.r1.w), d = abs(at - shGrid.xy) / shGrid.z;
    VO o = (VO)0; o.w = float3(at, i.r2.w); const Breakers b = ShoreAt(at); if (b.any) o.w.z += b.high * saturate(8 * (1 - max(d.x, d.y)));
    o.p = mul(float4(o.w, 1), viewProj); o.n = float3(0, 0, 1); o.uv = (at - i.r2.xy) / (32 * s); o.sc = 1; o.wt = o.vt = o.vx = o.tn = 1; o.tg = float4(1, 0, 0, 1); o.fd = i.fd; return o;
}
