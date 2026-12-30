// From light to the screen and back; the sky and the haze between
// The picture is light, exposed, until everything is in it; the gradient and the tone curve come last, once (bloom.cpp), as in the
// game: glass, haze, water and smoke are laid over light. The model viewer's picture is what the screen shows from the start
bool Shown() { return aSun.w > 0.5; }
float3 Paint(float3 c) { return Shown() ? c : UnFinish(saturate(c)); }                        // a colour as the screen shall show it
float3 Bright(float3 x) { x = min(max(x, 0), 60000); return Studio() ? Paint(pow(x, 1 / 2.2)) : x; }
float3 UnTone(float3 y) { return Shown() ? pow(saturate(y), 2.2) : y; }
float3 SkyAt(float3 d) {
    float v = 1 - sqrt(asin(saturate(d.z)) / 1.5707963);
    return skyTex.SampleLevel(smp, float2(atan2(d.y, d.x) / 6.2831853, clamp(v, 0.5 / 108, 1 - 0.5 / 108)), 0).rgb * aMore.x;
}
float Forward(float g, float c) { return (1 - g * g) / pow(max(1 + g * g - 2 * g * c, 1e-4), 1.5) * 0.0795775; }
// ground haze (thins with the height) and the blue of the air between the camera and a point
float HazeSum(float z) { return z < aFog.y ? z - aFog.y : aFog.z * (1 - exp((aFog.y - z) / aFog.z)); }
float3 HazeOver(float3 col, float3 d, float3 ray, float mist) {
    float c = dot(d, sun.xyz); float3 e = ray + mist, E = 3.14159265 * aSun.rgb * aCloud.w;
    float3 s = ray * (E * 0.0596831 * (1 + c * c) + aAmb[0].rgb) + mist * (E * Forward(aFog.w, c) + aAmb[0].rgb);
    return col * exp(-e) + s / max(e, 1e-6) * (1 - exp(-e));
}
float3 Haze(float3 col, float3 w) {
    if (Studio() || room || aRay.w < 0.5) return col;
    float3 d = w - cam.xyz; float l = max(length(d), 1e-3), dz = d.z;
    float mist = abs(dz) > 0.5 ? (HazeSum(w.z) - HazeSum(cam.z)) / dz : cam.z < aFog.y ? 1 : exp((aFog.y - cam.z) / aFog.z);
    return HazeOver(col, d / l, aRay.rgb * l, aFog.x * mist * l);
}
float3 Thinned(float3 a, float3 w) { return max(Haze(a, w) - Haze(0, w), 0); }      // what the haze leaves of it
float3 SkyHazed(float3 d) {
    float3 c = SkyAt(d); if (Studio() || aRay.w < 0.5) return c;
    float up = max(d.z, 0.002);
    return HazeOver(c, d, 0, aFog.x * min((aFog.z - HazeSum(cam.z)) / up, 40000));
}
