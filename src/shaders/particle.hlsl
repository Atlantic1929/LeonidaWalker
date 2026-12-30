// Particles (added to world.hlsl and water.hlsl)
// Particles, after the game's ptfx shaders: a colour, lit, under an opacity map; drops of water shine
struct SP { float3 pos, right, up; float4 colour, uv; float soft, seed, time, depth; float2 distort; float pad; };
StructuredBuffer<SP> parts : register(t40);
cbuffer Q : register(b1) { uint first; float lies, hasNormal, bends; float4 move, tile; };
struct PV { float4 p : SV_POSITION; float2 q : TEXCOORD0; float3 w : TEXCOORD1; nointerpolation uint id : TEXCOORD2; };
PV pvs(uint v : SV_VertexID) {
    PV o; o.id = first + v / 6; SP s = parts[o.id]; uint k = v % 6;
    o.q = float2(k == 1 || k == 2 || k == 4 ? 1 : -1, k == 2 || k == 4 || k == 5 ? 1 : -1);
    if (lies > 0.5) {                                  // what lies on things: everything its flat box covers on the screen
        float r = sqrt(dot(s.right, s.right) + dot(s.up, s.up) + s.depth * s.depth); float3 z = normalize(cam.xyz - s.pos), x = normalize(cross(abs(z.z) > 0.99 ? float3(1, 0, 0) : float3(0, 0, 1), z));
        o.w = s.pos + z * r + (x * o.q.x + cross(z, x) * o.q.y) * r * 1.3;
    } else o.w = s.pos + s.right * o.q.x + s.up * o.q.y;
    o.p = mul(float4(o.w, 1), viewProj); return o;
}
PO pps(PV i) {
    GradeAt(i.p.y * grEye.w);
    PO o; o.a = o.n = o.s = 0; UnderClouds(i.w); SP s = parts[i.id]; float3 w = i.w; float2 q = i.q; int2 px = int2(i.p.xy);
    float here = mul(float4(i.w, 1), viewProj).w, back = ViewW(depth.Load(px, 0)); float a = s.colour.a;
    float3 R = normalize(s.right), U = normalize(s.up), N = normalize(cross(R, U));
    if (lies > 0.5) {
        w = cam.xyz + (i.w - cam.xyz) * back / here; float3 d = w - s.pos;
        q = float2(dot(d, R) / length(s.right), dot(d, U) / length(s.up)); float h = abs(dot(d, N)) / max(s.depth, 1e-4);
        if (h > 1 || any(abs(q) > 1)) discard;
        a *= saturate((1 - h) * 4);
    } else if (s.soft > 0) a *= saturate((back - here) / s.soft);
    float3 toCam = cam.xyz - w; float dist = length(toCam); toCam /= dist; if (dot(N, toCam) < 0) N = -N;
    float2 uv = float2(q.x, -q.y) * 0.5 + 0.5;
    if (bends > 0.5) {
        float edge = tex2.SampleLevel(smp, uv, 0).r; float2 at = uv + s.seed * float2(17.3, 9.1);
        float2 d = (tex3.SampleLevel(smp, at * tile.xy + move.xy * s.time, 0).rg * 2 - 1) * s.distort.x + (tex3.SampleLevel(smp, at * tile.zw + move.zw * s.time, 0).rg * 2 - 1) * s.distort.y;
        uv = saturate(uv + d * edge);
    }
    float2 m = s.uv.xy + s.uv.zw * uv, dx = ddx(i.q) * 0.5 * abs(s.uv.zw), dy = ddy(i.q) * 0.5 * abs(s.uv.zw);
    if (lies > 0.5) { dx = dy = abs(s.uv.zw) * dist * 0.0015 / length(s.right); }
    a *= tex.SampleGrad(smp, m, dx, dy).r;
    if (a <= 0.002) discard;
    float3 n = N;
    if (hasNormal > 0.5) { float2 t = (nrm0.SampleGrad(smp, m, dx, dy).rg * 2 - 1) * sign(s.uv.zw); n = normalize(R * t.x + U * t.y + N * sqrt(max(1 - dot(t, t), 0.0001))); }
    float3 col = s.colour.rgb * (Amb(n) + SunL() * saturate(dot(n, SunDir())));
    if (hasNormal > 0.5) {
        float3 r = reflect(-toCam, n); float F = 0.02 + 0.98 * pow(1 - saturate(dot(n, toCam)), 5);
        col += F * lerp(Amb(r), SkyHazed(normalize(float3(r.xy, max(r.z, 0.01)))), smoothstep(-0.05, 0.05, r.z));
        float3 hv = normalize(toCam + SunDir()); col += SunL() * Glint(0.3, saturate(dot(n, hv)), saturate(dot(n, SunDir())), max(saturate(dot(n, toCam)), 0.02), 0) * saturate(dot(n, SunDir())) * (0.02 + 0.98 * pow(1 - saturate(dot(toCam, hv)), 5));
    }
    // ptfx_CS_lightAtlas_Sprite: what falls on it, what shines, and what goes through (leaf: a stand-in, the rule's share is not known)
    leaf = hasNormal > 0.5; Lit l = LampLight(w, i.p.xy, n, toCam, 0.02, 0.3, hasNormal); col += s.colour.rgb * l.diffuse + l.mirror;
    o.c = float4(Bright(Haze(col, w)), saturate(a)); o.d = float4(0, 0, 0, saturate(a));
    return o;
}
