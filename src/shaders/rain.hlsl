// Falling drops and their splashes (added to world.hlsl)
// Rain (rain.cpp): a drop is a strip along its way, a splash a card on the ground. Thinner than a pixel a drop keeps a pixel's width
// and turns transparent instead
struct RI { float3 pos; float width; float3 axis; float len; uint frame; float alpha, mirror, flat; };
StructuredBuffer<RI> drops : register(t40);
cbuffer Q : register(b1) { uint first, splash, across, down; };
struct RV { float4 p : SV_POSITION; float2 uv : TEXCOORD0; float3 w : TEXCOORD1; nointerpolation float a : TEXCOORD2; };
RV rvs(uint v : SV_VertexID) {
    RV o; RI s = drops[first + v / 6]; uint k = v % 6; float2 q = float2(k == 1 || k == 2 || k == 4 ? 1 : -1, k == 2 || k == 4 || k == 5 ? 1 : -1);
    float3 to = cam.xyz - s.pos; float dist = max(length(to), 0.01), px = 2 * length(aUp.xyz) * grEye.w * dist; o.a = s.alpha;
    if (splash) {
        float3 z = to / dist, x = normalize(cross(float3(0, 0, 1), z) + float3(1e-5, 0, 0)), y = s.flat > 0.5 ? cross(z, x) : float3(0, 0, 1);
        o.w = s.pos + z * 0.02 + x * q.x * s.width * 0.5 + y * (s.flat > 0.5 ? q.y * 0.5 : q.y * 0.5 + 0.5) * s.len; o.a *= saturate(s.width / (px * 6)) * saturate(dist - 0.5);
    } else {
        float3 x = cross(s.axis, to / dist); x /= max(length(x), 1e-3); float wide = max(s.width, 1.2 * px); o.a *= s.width / wide * saturate((dist - 0.4) * 1.2);
        o.w = s.pos + x * q.x * wide * 0.5 - s.axis * q.y * s.len * 0.5;
    }
    float2 u = float2(q.x * (s.mirror > 0.5 ? -1 : 1), -q.y) * 0.5 + 0.5; o.uv = (float2(s.frame % across, s.frame / across) + clamp(u, 0.01, 0.99)) / float2(across, down);
    o.p = mul(float4(o.w, 1), viewProj); return o;
}
PO rps(RV i) {
    GradeAt(i.p.y * grEye.w); PO o; o.a = o.n = o.s = 0; UnderClouds(i.w); leaf = true;
    float a = tex.Sample(smp, i.uv).a * i.a; if (a <= 0.003) discard;
    // Water lets light through and sends it on around it: what is behind it, and some of all the light there is
    float3 v = normalize(cam.xyz - i.w); Lit l = LampLight(i.w, i.p.xy, v, v, 0.04, 1, 0);
    float3 col = 0.5 * (Amb(-v) + Amb(float3(0, 0, 1))) + SunL() * (0.25 + 2 * Forward(0.8, dot(SunDir(), -v))) + l.diffuse;
    a *= splash ? 0.6 : 0.85; o.c = float4(Bright(Haze(col, i.w)), saturate(a)); o.d = float4(0, 0, 0, saturate(a)); return o;
}
