// Cloth (after world.hlsl): a corner hangs on three points of a sheet, which world/cloth.cpp moves
struct Tied { uint a, b, c; };                       // point << 8 | weight; 0: it does not move
StructuredBuffer<Tied> tied : register(t57);         // by corner of the model
StructuredBuffer<float4> sheet : register(t60);      // where the points rest (w: how many), then where they are

float3x3 Frame(float3 a, float3 b, float3 c, out float size) {
    const float3 x = b - a, n = cross(x, c - a); size = length(n); const float3 t = x / max(length(x), 1e-6), m = n / max(size, 1e-9); return float3x3(t, cross(m, t), m);
}
VO clothvs(VI i, uint id : SV_VertexID) {
    const Tied q = tied[id];
    [branch] if (q.a | q.b | q.c) {
        const uint n = (uint)sheet[0].w; const uint3 p = uint3(q.a, q.b, q.c) >> 8; const float3 w = float3(uint3(q.a, q.b, q.c) & 255) / 255;
        const float3 r0 = sheet[p.x].xyz, r1 = sheet[p.y].xyz, r2 = sheet[p.z].xyz, c0 = sheet[n + p.x].xyz, c1 = sheet[n + p.y].xyz, c2 = sheet[n + p.z].xyz;
        const float3 off = i.p - (r0 * w.x + r1 * w.y + r2 * w.z); float s0, s1; const float3x3 from = Frame(r0, r1, r2, s0), to = Frame(c0, c1, c2, s1);
        // what stands off the sheet turns with it
        const bool turns = s0 > 1e-7 && s1 > 1e-7; i.p = c0 * w.x + c1 * w.y + c2 * w.z + (turns && dot(off, off) < 0.09 ? mul(mul(from, off), to) : off);
        if (turns) { i.n = mul(mul(from, i.n), to); i.tg.xyz = mul(mul(from, i.tg.xyz), to); }
    }
    return vs(i);
}
