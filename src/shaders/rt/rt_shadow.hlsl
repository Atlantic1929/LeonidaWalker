// Ray traced sun shadows for the world view (DXR 1.1 inline ray queries, compute shader, cs_6_5).
// Each pixel's world position comes from the depth buffer; a ray towards the sun that hits anything removes
// that pixel's direct sunlight, which the raster pass wrote to its own target ("direct").
RaytracingAccelerationStructure scene : register(t0);
Texture2D<float> depth : register(t1);            // each pixel's first sample; reversed Z: 0 is the far plane (sky)
Texture2D<float4> direct : register(t2);          // resolved direct sunlight of each pixel (already fogged)
ByteAddressBuffer holes : register(t3);           // triangles with holes: three texture coordinates, mask + texels a metre
Texture2DArray<float> masks : register(t4); SamplerState wrap : register(s0);
RWTexture2D<float4> color : register(u0);         // the picture (light, exposed), changed in place

cbuffer C : register(b0) {
    row_major float4x4 invViewProj;   // clip -> world, row vectors (as the raster pass's viewProj)
    float4 sun;                       // xyz towards the sun
    float4 cam;                       // xyz camera, w maximum shadow distance
    uint2 size;
    uint who; float pixel;            // width of a pixel a metre away. who: testing aid (TTPF_RT_WHO): paint what blocks the sun: its number, and how far off
};

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= size.x || id.y >= size.y) return;
    float z = depth[id.xy];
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
    r.TMin = from.a > 3.99 ? from.a - 4 : from.a > 1.5 ? 0.3 : 0.02;      // raised ground (raised.hlsl), cloth lit from behind: not in their own light
    r.TMax = 3000;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(scene, 0, 0xFF, r);
    // What has holes: the alpha of its picture where the ray goes through (CS_TraceShadowRays_*). The game sends its rays to changing points of the
    // sun, takes alpha against a threshold and evens out over its pictures; here one ray takes the middle of what lies in its cone
    float open = 1;
    while (q.Proceed()) {
        if (q.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        const uint4 t = holes.Load4((q.CandidateInstanceContributionToHitGroupIndex() + q.CandidatePrimitiveIndex()) * 16);
        const float2 b = q.CandidateTriangleBarycentrics(), u0 = f16tof32(uint2(t.x, t.x >> 16)), u1 = f16tof32(uint2(t.y, t.y >> 16)), u2 = f16tof32(uint2(t.z, t.z >> 16));
        const float wide = max(q.CandidateTriangleRayT() * 0.0093, d * pixel) * f16tof32(t.w >> 16);      // the sun is half a degree wide
        open *= 1 - masks.SampleLevel(wrap, float3(u0 + (u1 - u0) * b.x + (u2 - u0) * b.y, t.w & 0xFFFF), log2(max(wide, 1)));
        if (open < 0.03) { open = 0; q.CommitNonOpaqueTriangleHit(); break; }
    }
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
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
