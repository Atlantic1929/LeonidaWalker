// Lines of the plain model preview
cbuffer C : register(b0) { row_major float4x4 viewProj; float4 color; float4 lightDir; float4 params; };
struct VI { float3 p : POSITION; float4 c : COLOR; };
struct VO { float4 p : SV_POSITION; float4 c : COLOR; };
VO vs(VI i) { VO o; o.p = mul(float4(i.p, 1), viewProj); o.c = i.c; return o; }
float4 ps(VO i) : SV_TARGET { return i.c; }
