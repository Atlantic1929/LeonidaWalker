// The last steps of the game's picture (PS_Composite): the screen's gradient, the tone curve and what the eye sees in the dark.
// They are part of every shader that writes a finished colour; Grade is filled by WorldView from the timecycle (postfx_*).
#pragma once
struct Grade { float top[4], mid[4], low[4], night[4], eye[4]; };      // top.w: E of the tone curve, mid.w: where the middle is; night: colour, strength; eye: scale, bias, cd/m2 per exposed unit, 1 / height
#define GRADE_HLSL R"(
cbuffer Grade : register(b6) { float4 grTop, grMid, grLow, grNight, grEye; };
static float3 grade = 1;
// the picture is multiplied by one colour at its top, one in the middle and one at the bottom
void GradeAt(float v) {
    float m = clamp(grMid.w, 0.01, 0.99);
    grade = max(lerp(lerp(grTop.rgb, grMid.rgb, saturate(v / m)), lerp(grMid.rgb, grLow.rgb, saturate((v - m) / (1 - m))), v), 1e-3);
}
// visualsettings.dat Tonemapping.*; E goes to 0 in the dark
float3 Curve(float3 x) {
    const float A = 0.22, B = 0.3, C = 0.1, D = 0.2, F = 0.3, W = 11.2; float E = grTop.w;
    x = max(x, 0); float w = (W * (A * W + C * B) + D * E) / (W * (A * W + B) + D * F) - E / F;
    return pow(saturate(((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F) - E / F) / w), 1 / 2.2);
}
float3 UnCurve(float3 y) {
    const float A = 0.22, B = 0.3, C = 0.1, D = 0.2, F = 0.3, W = 11.2; float E = grTop.w;
    y = pow(saturate(y), 2.2); float w = (W * (A * W + C * B) + D * E) / (W * (A * W + B) + D * F) - E / F;
    float3 k = y * w + E / F, a = A * (1 - k), b = B * (C - k), c = D * (E - k * F);
    return (-b + sqrt(max(b * b - 4 * a * c, 0))) / (2 * a);
}
// the dark seen with the rods of the eye: grey, a little blue
float3 Rods(float3 c) {
    float X = dot(c, float3(0.5149, 0.3244, 0.1607)), Y = dot(c, float3(0.2654, 0.6704, 0.0642)), Z = dot(c, float3(0.0248, 0.1248, 0.8504));
    return max(Y * (1.33 * (1 + (Y + Z) / max(X, 0.01)) - 1.68), 0) * grNight.w * grNight.rgb;
}
float RodShare(float3 x) { return saturate(0.04 / (dot(x, float3(0.2125, 0.7154, 0.0721)) * grEye.z + 0.04) * grEye.x + grEye.y); }
float3 FinishLit(float3 x) { float3 c = Curve(x); float s = RodShare(x); return s > 0 ? lerp(c, Rods(c), s) : c; }
float3 Finish(float3 x) { return FinishLit(max(x, 0) * grade); }
// for the picture itself (16 bits): what is brighter than the curve's white (11.2) is kept, from 2 up, for the bloom (bloom.cpp)
float3 Over(float3 x, float3 c) { x = max(x, 0) * grade; return float3(x.r > 11.2 ? 2 + log2(x.r / 11.2) / 8 : c.r, x.g > 11.2 ? 2 + log2(x.g / 11.2) / 8 : c.g, x.b > 11.2 ? 2 + log2(x.b / 11.2) / 8 : c.b); }
float3 UnFinish(float3 y0) {
    float3 y = min(y0, 1);
    float3 x = UnCurve(y); float s = RodShare(x);
    if (s > 0) for (int k = 0; k < 2; k++) { float3 c = saturate((y - Rods(Curve(x)) * s) / (1 - s)); x = UnCurve(c); s = RodShare(x); }
    return float3(y0.r > 2 ? 11.2 * exp2(min(y0.r - 2, 2) * 8) : x.r, y0.g > 2 ? 11.2 * exp2(min(y0.g - 2, 2) * 8) : x.g, y0.b > 2 ? 11.2 * exp2(min(y0.b - 2, 2) * 8) : x.b) / grade;
}
)"
