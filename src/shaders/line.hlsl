// Lines and boxes over the world
#include "grade.hlsl"

cbuffer C : register(b0) { row_major float4x4 viewProj; float4 cam; float4 sun; float4 params; float4 sky; };
struct VI { float3 p : POSITION; float4 c : COLOR; };
struct VO { float4 p : SV_POSITION; float4 c : COLOR; };
VO vs(VI i) { VO o; o.p = mul(float4(i.p, 1), viewProj); o.c = i.c; return o; }
float4 ps(VO i) : SV_TARGET { GradeAt(i.p.y * grEye.w); return float4(params.x > 0.5 ? UnFinish(i.c.rgb) : i.c.rgb, i.c.a); }
