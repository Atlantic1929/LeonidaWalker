// Ray traced sun shadows for the world view (DXR 1.1 inline ray queries, compute shader, cs_6_5).
// Each pixel's world position comes from the depth buffer; a ray towards the sun that hits anything removes
// that pixel's direct sunlight, which the raster pass wrote to its own target ("direct").
RaytracingAccelerationStructure scene : register(t0);
Texture2D<float2> depth : register(t1);           // each pixel's first sample; reversed Z: 0 is the far plane (sky). y: its normal (2 x 11 bits, unfolded octahedron), below 0: none
Texture2D<float4> direct : register(t2);          // resolved direct sunlight of each pixel (already fogged)
ByteAddressBuffer holes : register(t3);           // triangles with holes: three texture coordinates, mask + texels a metre
Texture2DArray<float> masks : register(t4); SamplerState wrap : register(s0);
Texture2DArray<float2> plants : register(t5);     // plants far away: 8 x 8 pictures of each; coverage, coverage x depth
RWTexture2D<float4> color : register(u0);         // the picture (light, exposed), changed in place

cbuffer C : register(b0) {
    row_major float4x4 invViewProj;   // clip -> world, row vectors (as the raster pass's viewProj)
    float4 sun;                       // xyz towards the sun
    float4 cam;                       // xyz camera, w maximum shadow distance
    uint2 size;
    uint who; float pixel;            // width of a pixel a metre away. who: testing aid (TTPF_RT_WHO): paint what blocks the sun: its number, and how far off
};

float3 NormalOf(float v) {
    const uint n = (uint)v; float2 e = float2(n & 2047, n >> 11) / 2047 * 2 - 1; float3 r = float3(e, 1 - abs(e.x) - abs(e.y));
    if (r.z < 0) r.xy = (1 - abs(r.yx)) * float2(r.x < 0 ? -1 : 1, r.y < 0 ? -1 : 1);
    return normalize(r);
}
// a plant far away as the sun sees it, after VS_OctaOrtho / PS_OctaOrtho (see imposter.hlsl for the pictures): the three pictures nearest to the
// sun's direction, laid on a card through its middle; first how deep it is, then once more shifted by that. o, D: the ray in units of its radius.
float2 On(float3 p, float2 c, float3 U, float wide) {
    const float2 d = float2(c.x - c.y, c.x + c.y) / 7 - float2(0, 1);
    const float3 F = normalize(float3(d, (1 - abs(d.x) - abs(d.y)) * 8 / 7 - 1.0 / 7)), R = normalize(cross(U, F));
    return float2(dot(p, R) / (2 * wide), dot(p, cross(R, F)) / 2);
}
float2 Look(float2 uv, float2 c, float slot, float mip) { return plants.SampleLevel(wrap, float3((clamp(uv + 0.5, 0.02, 0.98) + c) / 8, slot), mip); }
float Plant(float3 o, float3 D, uint info, float mip, out float at) {
    const float3 U = float3((info >> 9 & 3) == 0, (info >> 9 & 3) == 1, (info >> 9 & 3) == 2); const float slot = info & 511, wide = (info >> 11 & 255) / 128.0;
    float3 l = normalize(float3(D.xy, saturate((D.z + 1.0 / 14) * 14 / 15))); l.xy /= abs(l.x) + abs(l.y) + l.z;
    const float2 g = saturate(float2(1 + l.x + l.y, 1 - l.x + l.y) / 2) * 7, c = min(floor(g), 6), f = g - c; const bool low = f.x + f.y <= 1;
    const float2 q = low ? f : 1 - f.yx; const float3 w = float3(q, 1 - q.x - q.y); const float2 c0 = c + float2(1, 0), c1 = c + float2(0, 1), c2 = low ? c : c + 1;
    const float3 p = o - D * dot(o, D); const float2 u0 = On(p, c0, U, wide), u1 = On(p, c1, U, wide), u2 = On(p, c2, U, wide);
    float2 s = Look(u0, c0, slot, mip + 1) * w.x + Look(u1, c1, slot, mip + 1) * w.y + Look(u2, c2, slot, mip + 1) * w.z;
    at = 0; if (s.x < 1e-3) return 0;
    const float t = clamp(1 - 2 * s.y / s.x, -1, 1);
    s = Look(u0 + On(D, c0, U, wide) * t, c0, slot, mip) * w.x + Look(u1 + On(D, c1, U, wide) * t, c1, slot, mip) * w.y + Look(u2 + On(D, c2, U, wide) * t, c2, slot, mip) * w.z;
    at = clamp(1 - 2 * s.y / max(s.x, 1e-3), -1, 1) - dot(o, D);         // how far along the ray
    return saturate(s.x);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= size.x || id.y >= size.y) return;
    const float2 first = depth[id.xy]; const float z = first.x;
    if (z <= 0) return;
    const float4 from = direct[id.xy]; float3 dl = from.rgb;
    if (max(dl.r, max(dl.g, dl.b)) < 1e-4) return;     // no sunlight here anyway
    // the depth is that of the first sample, which is not the pixel's middle: taken for it, flat ground far away came out some
    // 0.1 m under itself and lay in its own shadow
    float2 at = id.xy + 0.5 + float2(-0.125, -0.375)      /* the first of 4 samples */;
    float2 ndc = float2(at.x / size.x * 2 - 1, 1 - at.y / size.y * 2);
    float4 h = mul(float4(ndc, z, 1), invViewProj);
    float3 p = h.xyz / h.w;
    float3 toCam = cam.xyz - p;
    float d = length(toCam);
    if (d > cam.w) return;
    // start a little towards the camera so the surface does not shadow itself (more further away,
    // where depth is less exact)
    RayDesc r;
    r.Origin = p + toCam / max(d, 1e-3) * (0.03 + d * 0.0015);
    r.Direction = sun.xyz;
    r.TMin = from.a > 3.99 ? from.a - 4 : 0.02;      // raised ground (raised.hlsl): not in its own light
    // lit from behind (leaves, cloth): the ray starts 0.1 m through the surface, along its normal (CS_RTShadowTrace32HQ)
    if (from.a > 1.5 && from.a < 3 && first.y >= 0) { const float3 n = NormalOf(first.y); if (dot(n, sun.xyz) < 0) { r.Origin = p - n * 0.1; r.TMin = 0.001; } }
    r.TMax = 3000;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(scene, 0, 0xFF, r);
    // What has holes: the alpha of its picture where the ray goes through (CS_TraceShadowRays_*). The game sends its rays to changing points of the
    // sun, takes alpha against a threshold and evens out over its pictures; here one ray takes the middle of what lies in its cone
    float open = 1;
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_PROCEDURAL_PRIMITIVE) {        // a plant far away
            const float3 od = q.CandidateObjectRayDirection(); const float k = length(od); float at;
            const float much = Plant(q.CandidateObjectRayOrigin(), od / k, q.CandidateInstanceContributionToHitGroupIndex(), clamp(log2(d * pixel * k * 32), 0, 3), at);
            if (much <= 0 || at < 0.08 + r.TMin * k) continue;             // (its own near side: the pictures are 64 wide)
            open *= 1 - much;
            if (open < 0.03) { open = 0; q.CommitProceduralPrimitiveHit(at / k); break; }
            continue;
        }
        if (q.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        const uint4 t = holes.Load4((q.CandidateInstanceContributionToHitGroupIndex() + q.CandidatePrimitiveIndex()) * 16);
        const float2 b = q.CandidateTriangleBarycentrics(), u0 = f16tof32(uint2(t.x, t.x >> 16)), u1 = f16tof32(uint2(t.y, t.y >> 16)), u2 = f16tof32(uint2(t.z, t.z >> 16));
        const float wide = max(q.CandidateTriangleRayT() * 0.0093, d * pixel) * f16tof32(t.w >> 16);      // the sun is half a degree wide
        open *= 1 - masks.SampleLevel(wrap, float3(u0 + (u1 - u0) * b.x + (u2 - u0) * b.y, t.w & 0xFFFF), log2(max(wide, 1)));
        if (open < 0.03) { open = 0; q.CommitNonOpaqueTriangleHit(); break; }
    }
    if (q.CommittedStatus() != COMMITTED_NOTHING) {
        if (who) {
            uint n = q.CommittedInstanceID();
            color[id.xy] = float4((n & 255) / 255.0, (n >> 8 & 255) / 255.0, saturate(q.CommittedRayT() / 25.5), 1);
            return;
        }
        float4 c = color[id.xy];
        c.rgb = max(c.rgb - dl, 0);
        color[id.xy] = c;
    } else if (open < 1) { float4 c = color[id.xy]; c.rgb = max(c.rgb - dl * (1 - open), 0); color[id.xy] = c; }
}
