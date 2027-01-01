// Sun, sky light and studio light at a place
static bool room = false;
static float cloudLight = 1;                          // what the clouds let through of the direct light, here
bool Studio() { return aSun.w > 0.5 || (room && aLampGrid.w < 0.5); }      // (a room without its lamps)
float3 SunDir() { return Studio() ? float3(0.45025, 0.30017, 0.84047) : sun.xyz; }
float Dim() { return aSun.w > 0.5 ? aSun.r / 0.62 : 1; }        // the studio is darker while a vehicle's lamps burn
float3 SunL() { return Studio() ? 0.62 * Dim() : room ? 0 : aSun.rgb * cloudLight; }
void UnderClouds(float3 w) {
    if (aCloud.z <= 0 || Studio()) return;
    float3 l = sun.xyz; l.z = max(l.z, 0.06); float3 c = cloudShade.SampleLevel(smp, (w.xy - l.xy / l.z * w.z) / 32000 + 0.5, 0).rgb;
    cloudLight = lerp(1, w.z >= c.x ? 1 : exp(-min(c.z, c.y * (c.x - w.z) / l.z)), aCloud.z);
}
float Hemi(float3 n) { return lerp(0.22, 0.42, n.z * 0.5 + 0.5); }
// daylight in a room: a stand-in, the same share of the light outside everywhere, from above rather than from below
float3 Amb(float3 n) { return Studio() ? pow(Hemi(n), 2.2) * Dim() : room ? dot(aAmb[0].rgb + 0.3 * aSun.rgb, float3(0.2125, 0.7154, 0.0721)) * aMore.y * pow(Hemi(n), 2.2) * float3(12.8, 12.5, 12.1) : max(aAmb[0].rgb + aAmb[1].rgb * n.x + aAmb[2].rgb * n.y + aAmb[3].rgb * n.z, 0); }
