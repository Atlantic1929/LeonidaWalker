// Depth in flat surfaces ("parallax"), after PS_*_PXM: the look is followed into the picture's heights until it meets them, and
// every picture of the layer is read where it does. The game starts at a point that changes from picture to picture and evens it
// out over them; here the march always starts at the top and takes three steps for each of the game's, so that nothing thin is stepped over
// h: heights (blue). to: how the picture moves towards the eye, per metre of height. deep, from: how deep (of a tile), where the surface lies in it
float2 March(Texture2D h, float2 uv, float2 to, float deep, float from, float steps) {
    steps *= 3;
    const float2 dx = ddx(uv), dy = ddy(uv), start = uv + to * from, go = -to * deep / steps;
    float2 at = start; float ray = 1, was = 1, high = h.SampleGrad(smp, at, dx, dy).b + 1e-6, before = high;
    [loop] for (int k = 0; k < 45 && high < ray; k++) { was = ray; before = high; at += go; ray -= 1 / steps; high = h.SampleGrad(smp, at, dx, dy).b; }
    const float a = was - before, b = ray - high; const float t = saturate(a - b > 0 ? (a * ray - was * b) / (a - b) : high);
    return to * (from - (1 - t) * deep);
}
struct Look { float3 v; float2x2 turn; float up, near, steps; };      // to the eye along t, b, n; uv0's own directions; how steep, how near, how many steps for that
Look Looking(VO i) {
    Look l = (Look)0; const float3 n = normalize(i.n), v = cam.xyz - i.w; const float d = length(v);
    if (dot(i.tg.xyz, i.tg.xyz) < 1e-4) return l;
    const float3 t = normalize(i.tg.xyz - n * dot(i.tg.xyz, n)); const float hand = i.tg.w < 0 ? -1 : 1;
    l.v = float3(dot(v, t), dot(v, cross(t, n) * hand), dot(v, n)) / max(d, 1e-4); l.v.z = abs(l.v.z); l.turn = float2x2(1, 0, 0, 1);
    if (i.vx.w > 0.25) { const float2 a = normalize(i.vx.yz * 2 - 1 + 1e-5); const float h = i.vx.w < 0.75 ? -1 : 1; l.turn = float2x2(a.x, a.y * hand, -a.y * h, a.x * h * hand); }
    const float far = saturate((d - 3) / 15); l.near = 1 - far; l.up = l.v.z; l.steps = saturate(0.8 * far + 0.2 * l.up);
    return l;
}
float2 Along(Look l, float set) { return set < 1.5 ? mul(l.turn, l.v.xy) : l.v.xy; }
// one picture; texcoord2 holds it back and says how flat it may be looked at
float2 DeepOne(VO i) {
    const Look l = Looking(i); const float much = l.near * (1 - saturate(i.uv2.x)) * saturate(4 * (1 - l.up));
    [branch] if (much <= 0) return 0;
    return March(heights, i.uv, Along(l, 1) / max(clamp(1 - i.uv2.y, 0.1, 1), l.up) * much, deep.x, deep.y, floor(15 - 14 * l.steps));
}
// the alpha of what is cut out, made steeper where the texture is magnified ("hardalphablend"); up: how much
float Hard(float a, float up) { const float w = max(1 - up, 1e-4), lo = saturate(0.5 - w), hi = saturate(0.5 + w); return lerp(a, saturate((a - lo) / (hi - lo)), up); }
// the same for what is cut out (grilles, nets): there one march leaves the edges frayed by every unevenness of the heights. The game's
// marches differ in the length of their steps from picture to picture and are evened out; this is that mean, out of eight at once.
// The alpha comes back as steep as it is to be
float2 DeepCut(VO i, out float4 t) {
    const float2 dx = ddx(i.uv), dy = ddy(i.uv); t = tex.SampleGrad(smp, i.uv, dx, dy);
    const float up = shineHow.z * saturate(1 - tex.CalculateLevelOfDetail(smp, i.uv)); t.a = Hard(t.a, up);
    const Look l = Looking(i); const float much = l.near * (1 - saturate(i.uv2.x)) * saturate(4 * (1 - l.up));
    [branch] if (much <= 0) return 0;
    const float2 to = Along(l, 1) / max(clamp(1 - i.uv2.y, 0.1, 1), l.up) * much, start = i.uv + to * deep.y; const float few = floor(15 - 14 * l.steps);
    float4 sum = 0; float2 moved = 0;
    [loop] for (int m = 0; m < 8; m++) {
        const float each = 1 / (few + (m + 0.5) / 8); const float2 go = -to * deep.x * each;
        float2 at = start; float ray = 1, was = 1, high = heights.SampleGrad(smp, at, dx, dy).b + 1e-6, before = high;
        [loop] for (int k = 0; k < 16 && high < ray; k++) { was = ray; before = high; at += go; ray -= each; high = heights.SampleGrad(smp, at, dx, dy).b; }
        const float a = was - before, b = ray - high; const float2 by = to * (deep.y - (1 - saturate(a - b > 0 ? (a * ray - was * b) / (a - b) : high)) * deep.x);
        float4 s = tex.SampleGrad(smp, i.uv + by, dx, dy); s.a = Hard(s.a, up); sum += float4(s.rgb * s.a, s.a); moved += by * s.a;
    }
    if (sum.a <= 1e-4) { t.a = 0; return 0; }
    t = float4(sum.rgb / sum.a, sum.a / 8); return moved / sum.a;
}
// two layers, each with its own
void DeepTwo(VO i, float2 uv0, float2 uv1, float2 set, float2 there, out float2 by0, out float2 by1) {
    by0 = by1 = 0; const Look l = Looking(i); const float steps = floor(15 - 14 * l.steps);
#if ROOM
    const float held = saturate((1 - abs(i.rt.w)) * 2.016);
#else
    const float held = saturate(i.uv2.x);
#endif
    const float much = l.near * (1 - held) * saturate(steps - 1) * saturate(4 * (1 - l.up));
    [branch] if (much > 0) {
        [branch] if (deep.x > 0 && there.x > 0) by0 = March(bnoise, uv0, Along(l, set.x) / max(l.up, 1e-3) * much, deep.x, deep.y, steps);
        [branch] if (deep.z > 0 && there.y > 0) by1 = March(ttex, uv1, Along(l, set.y) / max(l.up, 1e-3) * much, deep.z, deep.w, steps);
    }
}
// the ground's four layers: the one there is most of
float2 DeepGround(VO i, float4 tw) {
    const Look l = Looking(i); const float much = l.near * i.wt.a, most = max(max(tw.x, tw.y), max(tw.z, tw.w)), steps = floor(floor(8 - 7 * l.steps) * much);
    [branch] if (steps < 1) return 0;
    const float4 one = tw >= most ? 1 : 0; const float set = one.x ? uvSet.x : one.y ? uvSet.y : one.z ? uvSet.z : uvSet.w;
    const float by = one.x ? raiseBy.x : one.y ? raiseBy.y : one.z ? raiseBy.z : raiseBy.w, from = one.x ? raiseFrom.x : one.y ? raiseFrom.y : one.z ? raiseFrom.z : raiseFrom.w;
    const float d = 0.02 * most * by * much * saturate(most * most * most); const float2 uv = SetUV(i, set), to = Along(l, set) / max(l.up, 0.5);
    [branch] if (d <= 0) return 0;
    if (one.x) return March(mat0, uv, to, d, d * from, steps);
    if (one.y) return March(mat1, uv, to, d, d * from, steps);
    if (one.z) return March(mat2, uv, to, d, d * from, steps);
    return March(mat3, uv, to, d, d * from, steps);
}
