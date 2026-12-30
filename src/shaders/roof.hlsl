// What the rain falls on, drawn from above (added to world.hlsl)
cbuffer Roof : register(b2) { float4 rfK; float4 rfZ; };         // from x, y, 2 / size; lowest, 1 / height
float4 roofvs(VI i) : SV_Position {
    float4 q = float4(i.p, 1); float3 w = float3(dot(i.r0, q), dot(i.r1, q), dot(i.r2, q));
    return float4((w.xy - rfK.xy) * rfK.z - 1, min((w.z - rfZ.x) * rfZ.y, 1), 1) * float4(1, -1, 1, 1);      // row 0 is the south, as in memory
}
