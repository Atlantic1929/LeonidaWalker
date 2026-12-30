// The vertex shader of nearly everything in the world
struct VI { float3 p : POSITION; float3 n : NORMAL; float2 uv : TEXCOORD0; float4 wt : COLOR0; float4 vt : COLOR1; float4 vx : COLOR2; float2 uv2 : TEXCOORD7; float4 tg : TANGENT; float2 uv1 : TEXCOORD4; float4 r0 : TEXCOORD1; float4 r1 : TEXCOORD2; float4 r2 : TEXCOORD3; float fd : TEXCOORD5; float4 tn : TEXCOORD6;
#if ROOM
    float4 rt : TANGENT1; float4 rc : COLOR3; float2 ru : TEXCOORD9;
#endif
};
struct VO { float4 p : SV_POSITION; float3 n : NORMAL; float2 uv : TEXCOORD0; float3 w : TEXCOORD1; float4 wt : COLOR0; float4 vt : COLOR1; float4 vx : COLOR2; float2 uv2 : TEXCOORD7; float4 tg : TANGENT; float2 uv1 : TEXCOORD4; float fd : TEXCOORD5; float4 tn : TEXCOORD6; float sc : TEXCOORD8;
#if ROOM
    float4 rt : TANGENT1; nointerpolation float4 rc : COLOR3; nointerpolation float2 ru : TEXCOORD9;
#endif
};
VO vs(VI i) {
    VO o;
    float4 p = float4(i.p, 1);
    float3 w = float3(dot(i.r0, p), dot(i.r1, p), dot(i.r2, p));
    o.w = w;
#if ROOM
    o.rt = float4(dot(i.r0.xyz, i.rt.xyz), dot(i.r1.xyz, i.rt.xyz), dot(i.r2.xyz, i.rt.xyz), i.rt.w); o.rc = i.rc; o.ru = i.ru;
#endif
    o.p = mul(float4(w, 1), viewProj);
    o.n = float3(dot(i.r0.xyz, i.n), dot(i.r1.xyz, i.n), dot(i.r2.xyz, i.n));
    o.uv = i.uv;
    o.wt = i.wt;
    o.vt = i.vt;
    o.vx = i.vx;
    o.uv2 = i.uv2;
    o.uv1 = i.uv1;
    o.fd = i.fd;
    o.sc = length(float3(i.r0.x, i.r1.x, i.r2.x));   // the instance's scale: detail keeps its size on scaled objects
    o.tn = i.tn;
    o.tg = float4(dot(i.r0.xyz, i.tg.xyz), dot(i.r1.xyz, i.tg.xyz), dot(i.r2.xyz, i.tg.xyz), i.tg.w);
    return o;
}
