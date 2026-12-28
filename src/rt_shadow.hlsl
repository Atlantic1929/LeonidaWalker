// Ray traced sun shadows for the world view (DXR 1.1 inline ray queries, compute shader, cs_6_5).
// Each pixel's world position comes from the depth buffer; a ray towards the sun that hits anything removes
// that pixel's direct sunlight, which the raster pass wrote to its own target ("direct").
RaytracingAccelerationStructure scene : register(t0);
Texture2D<float> depth : register(t1);            // each pixel's first sample; reversed Z: 0 is the far plane (sky)
Texture2D<float4> direct : register(t2);          // resolved direct sunlight of each pixel (already fogged)
RWTexture2D<float4> color : register(u0);         // the picture (light, exposed), changed in place

cbuffer C : register(b0) {
    row_major float4x4 invViewProj;   // clip -> world, row vectors (as the raster pass's viewProj)
    float4 sun;                       // xyz towards the sun
    float4 cam;                       // xyz camera, w maximum shadow distance
    uint2 size;
    uint who;                         // testing aid (TTPF_RT_WHO): paint what blocks the sun: its number, and how far off
};

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= size.x || id.y >= size.y) return;
    float z = depth[id.xy];
    if (z <= 0) return;
    float3 dl = direct[id.xy].rgb;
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
    r.TMin = 0.02;
    r.TMax = 3000;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(scene, 0, 0xFF, r);
    q.Proceed();
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        if (who) {
            uint n = q.CommittedInstanceID();
            color[id.xy] = float4((n & 255) / 255.0, (n >> 8 & 255) / 255.0, saturate(q.CommittedRayT() / 25.5), 1);
            return;
        }
        float4 c = color[id.xy];
        c.rgb = max(c.rgb - dl, 0);
        color[id.xy] = c;
    }
}
