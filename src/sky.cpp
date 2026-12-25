#include "sky.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <thread>

namespace {
const float kPi = 3.14159265f;
struct V3 { float x = 0, y = 0, z = 0; };
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, V3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
V3 operator/(V3 a, V3 b) { return {a.x / b.x, a.y / b.y, a.z / b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float Len(V3 a) { return sqrtf(Dot(a, a)); }
V3 Exp(V3 a) { return {expf(a.x), expf(a.y), expf(a.z)}; }
float Lum(V3 c) { return 0.2125f * c.x + 0.7154f * c.y + 0.0721f * c.z; }     // the game's weights
float Sat(float x) { return std::clamp(x, 0.0f, 1.0f); }

template <class F> void Parallel(int n, F f) {
    std::atomic<int> next{0};
    auto run = [&] { for (int i; (i = next++) < n;) f(i); };
    std::vector<std::thread> t;
    for (int k = std::clamp((int)std::thread::hardware_concurrency() - 1, 0, 11); k > 0; k--) t.emplace_back(run);
    run();
    for (auto& x : t) x.join();
}

// Distances in km, scattering per km
struct Air {
    float R, top, hRay, hMie, g, ozW, oz0c, oz0l, oz1c, oz1l, multi, boost, shift;
    V3 ray, mie, mieExt, ozone;
    static const int TW = 256, TH = 64, MS = 32;
    std::vector<V3> trans, multiple;

    void Medium(float h, V3& r, V3& m, V3& ext) const {
        float a = expf(-h / hRay), b = expf(-h / hMie);
        float o = Sat(h < ozW ? oz0l * h + oz0c : oz1l * h + oz1c);
        r = ray * a; m = mie * b; ext = r + mieExt * b + ozone * o;
    }
    float ToTop(float r, float mu) const { return std::max(-r * mu + sqrtf(std::max(r * r * (mu * mu - 1) + top * top, 0.0f)), 0.0f); }
    bool Ground(float r, float mu) const { return mu < 0 && r * r * (mu * mu - 1) + R * R >= 0; }
    static V3 Tap(const std::vector<V3>& t, int w, int h, float u, float v) {
        float x = std::clamp(u * w - 0.5f, 0.0f, w - 1.0f), y = std::clamp(v * h - 0.5f, 0.0f, h - 1.0f);
        int a = std::min((int)x, w - 2), b = std::min((int)y, h - 2); x -= a; y -= b;
        const V3* p = &t[(size_t)b * w + a];
        return (p[0] * (1 - x) + p[1] * x) * (1 - y) + (p[w] * (1 - x) + p[w + 1] * x) * y;
    }
    V3 Trans(float r, float mu) const {         // CS_SkyView's lookup (Bruneton's layout)
        float H = sqrtf(top * top - R * R), rho = sqrtf(std::max(r * r - R * R, 0.0f)), d = ToTop(r, mu), lo = top - r;
        return Tap(trans, TW, TH, ((d - lo) / std::max(rho + H - lo, 1e-6f) * (TW - 1) + 0.5f) / TW, (rho / H * (TH - 1) + 0.5f) / TH);
    }
    V3 Multi(float h, float mu, float du) const {
        auto uv = [](float x) { return (x + 0.5f / MS) * MS / (MS + 1.0f); };
        return Tap(multiple, MS, MS, Sat(uv(mu * 0.5f + 0.5f) + du), uv(Sat(h / (top - R))));
    }
    void Build() {
        trans.resize(TW * TH);
        float H = sqrtf(top * top - R * R);
        Parallel(TH, [&](int y) {               // CS_Transmittance: 32 steps
            for (int x = 0; x < TW; x++) {
                float rho = H * y / (TH - 1.0f), r = sqrtf(rho * rho + R * R), lo = top - r, d = lo + (rho + H - lo) * x / (TW - 1.0f);
                float mu = d == 0 ? 1 : std::clamp((H * H - rho * rho - d * d) / (2 * r * d), -1.0f, 1.0f), dt = d / 32;
                V3 od;
                for (int i = 0; i < 32; i++) {
                    float t = (i + 0.5f) * dt; V3 a, b, e;
                    Medium(std::max(sqrtf(r * r + t * t + 2 * r * t * mu) - R, 0.0f), a, b, e);
                    od = od + e * dt;
                }
                trans[(size_t)y * TW + x] = Exp(od * -1.0f);
            }
        });
        // a texel's middle is a node of the layout above, so look half a texel in
        std::vector<V3> out(MS * MS);
        Parallel(MS, [&](int y) {               // CS_MultipleScattering: 64 directions, 20 steps
            for (int x = 0; x < MS; x++) {
                float mu = std::clamp(((x + 0.5f) / MS * (MS + 1.0f) / MS - 0.5f / MS) * 2 - 1, -1.0f, 1.0f);
                float h = Sat((y + 0.5f) / MS * (MS + 1.0f) / MS - 0.5f / MS) * (top - R - 0.01f) + 0.005f;
                V3 sun{sqrtf(std::max(1 - mu * mu, 0.0f)), 0, mu}, L, F;
                for (int k = 0; k < 64; k++) {
                    float cz = 1 - 2 * (k / 8 + 0.5f) / 8, sz = sqrtf(1 - cz * cz), ph = 2 * kPi * (k % 8 + 0.5f) / 8;
                    V3 d{sz * cosf(ph), sz * sinf(ph), cz}, p{0, 0, R + h}, T{1, 1, 1};
                    bool gr = Ground(R + h, cz);
                    float tm = gr ? -(R + h) * cz - sqrtf(std::max((R + h) * (R + h) * (cz * cz - 1) + R * R, 0.0f)) : ToTop(R + h, cz), dt = tm / 20;
                    for (int i = 0; i < 20; i++) {
                        V3 q = p + d * ((i + 0.5f) * dt); float r = Len(q); V3 a, b, e;
                        Medium(std::max(r - R, 0.0f), a, b, e);
                        V3 s = a + b, st = Exp(e * -dt), w = (V3{1, 1, 1} - st) / e * T;
                        float m = Dot(q, sun) / r;
                        if (!Ground(r, m)) L = L + s * Trans(r, m) * w * (1 / (4 * kPi));
                        F = F + s * w; T = T * st;
                    }
                }
                L = L * (4 * kPi / 64) * (1 / (4 * kPi)); F = F * (1 / 64.0f);
                out[(size_t)y * MS + x] = L / (V3{1, 1, 1} - V3{std::min(F.x, 0.99f), std::min(F.y, 0.99f), std::min(F.z, 0.99f)}) * (4 * kPi) * (1 / (4 * kPi));
            }
        });
        multiple = out;
    }
    // CS_SkyView: light along d for a light of 1 from l, seen from h km up. 24 steps
    V3 Look(V3 d, V3 l, float h) const {
        V3 p{0, 0, R + h}, T{1, 1, 1}, sr, sm, ms;
        float tm = ToTop(R + h, d.z), dt = tm / 24;
        for (int i = 0; i < 24; i++) {
            V3 q = p + d * ((i + 0.5f) * dt); float r = Len(q); V3 a, b, e;
            Medium(std::clamp(r - R, 0.05f, top - R), a, b, e);
            V3 st = Exp(e * -dt), w = (V3{1, 1, 1} - st) / e * T;
            float along = Dot(q, l), m = along / r;
            float lit = along > 0 ? 1.0f : Sat(Len(q - l * along) + 1 - R);                // the planet's shadow, soft over 1 km
            V3 t = Trans(r, m) * lit;
            sr = sr + a * t * w; sm = sm + b * t * w;
            ms = ms + (a + b) * (Multi(r - R, m, 0) + Multi(r - R, m, shift) * boost) * w * multi;
            T = T * st;
        }
        float c = Dot(d, l), pr = 3 / (16 * kPi) * (1 + c * c);
        float pm = 3 / (8 * kPi) * (1 - g * g) / (2 + g * g) * (1 + c * c) / powf(std::max(1 + g * g - 2 * g * c, 1e-4f), 1.5f);
        return sr * pr + sm * pm + ms;
    }
};

// Where the sun stands in Vice City at this hour (daylight saving time). The date is a choice of ours: midsummer, when it rises
// and sets where the timecycle has its dawn (5 - 6 h) and dusk (20 - 21 h). Latitude, longitude: visualsettings.dat (sky.*)
V3 SunAt(float hour) {
    const float lat = 25.8f * kPi / 180, dec = 23.4f * kPi / 180, lon = -80.7f;
    float H = (hour - 1 + (lon + 75) / 15 - 12) * 15 * kPi / 180;
    return {-cosf(dec) * sinf(H), cosf(lat) * sinf(dec) - sinf(lat) * cosf(dec) * cosf(H), sinf(lat) * sinf(dec) + cosf(lat) * cosf(dec) * cosf(H)};
}
}  // namespace

void Sky::Load(const json::Value& v) {
    names_.clear(); fields_.clear(); hours_.clear(); smooth_.clear(); data_.clear();
    for (auto& h : v["hours"].arr) hours_.push_back(h.i32());
    for (auto& e : v["ease"].arr) smooth_.push_back(e.str().find("INOUT") != std::string::npos);
    for (auto& f : v["fields"].arr) fields_.push_back(f.str());
    for (auto& w : v["weathers"].arr) {
        std::vector<float> d;
        for (auto& f : w["v"].arr) for (auto& x : f.arr) d.push_back((float)x.num());
        if (d.size() != fields_.size() * hours_.size() || smooth_.size() != hours_.size()) continue;
        names_.push_back(w["name"].str()); data_.push_back(std::move(d));
    }
    loaded_++;
}

float Sky::Setting(const char* field, float def) const {
    for (int k = 1; k >= 0; k--)
        if (mod_[k] >= 0 && mod_[k] < (int)modifiers.size())
            if (auto it = modifiers[mod_[k]].v.find(field); it != modifiers[mod_[k]].v.end()) return it->second;
    return def;
}

float Sky::At(int weather, const char* field, float hour, float def) const {
    if (float over = Setting(field, NAN); !std::isnan(over)) return over;
    if (weather < 0 || weather >= (int)data_.size() || hours_.empty()) return def;
    size_t f = std::find(fields_.begin(), fields_.end(), field) - fields_.begin(), n = hours_.size(), i = n - 1;
    if (f == fields_.size()) return def;
    while (i > 0 && hours_[i] > hour) i--;
    float a = (float)hours_[i], b = i + 1 < n ? (float)hours_[i + 1] : 24.0f + hours_[0], t = Sat((hour - a) / std::max(b - a, 1e-3f));
    if (smooth_[i]) t = t < 0.5f ? 8 * t * t * t * t : 1 - powf(2 - 2 * t, 4) / 2;       // EASE_QUARTIC_INOUT
    const float* d = &data_[weather][f * n];
    return d[i] + (d[(i + 1) % n] - d[i]) * t;
}

void Sky::Studio(Consts& c) {
    c = {};
    for (int a = 0; a < 3; a++) { c.sun[a] = 0.62f; c.amb[0][a] = 0.09f; }
    c.sun[3] = 1;
}

bool Sky::Update(float hour, int weather, int mod0, int mod1) {
    if (hour == hour_ && weather == weather_ && loaded_ == used_ && mod0 == mod_[0] && mod1 == mod_[1]) return false;
    mod_[0] = mod0; mod_[1] = mod1; hour_ = hour; weather_ = weather; used_ = loaded_;
    LARGE_INTEGER q0, q1, qf; QueryPerformanceFrequency(&qf); QueryPerformanceCounter(&q0);
    auto at = [&](const char* f, float def) { return At(weather, f, hour, def); };
    auto col = [&](const char* f, V3 def) {
        std::string s = f;
        return V3{at((s + "_r").c_str(), def.x), at((s + "_g").c_str(), def.y), at((s + "_b").c_str(), def.z)};
    };
    // the timecycle's colours have length 1; the lengths are the model's published ones (per km)
    Air air;
    air.R = at("sky_new_planet_radius", 6360); air.top = air.R + at("sky_new_karman_line", 100);
    air.hRay = std::max(at("sky_new_ray_density_scale", 8), 0.1f); air.hMie = std::max(at("sky_new_mie_density_scale", 1.2f), 0.05f);
    air.g = std::clamp(at("sky_new_mie_phase_eccentricity", 0.78f), -0.95f, 0.95f);
    air.ray = col("sky_new_ray_scattering_col", {0.1598f, 0.3738f, 0.9131f}) * (0.03624f * at("sky_new_ray_scattering_intensity", 1));
    air.mie = col("sky_new_mie_scattering_col", {0.5767f, 0.5767f, 0.5767f}) * (0.006921f * at("sky_new_mie_scattering_intensity", 1));
    air.mieExt = air.mie + col("sky_new_mie_absorption_col", {0.5767f, 0.5767f, 0.5767f}) * (0.000769f * at("sky_new_mie_absorption_intensity", 1));
    air.ozone = col("sky_new_ozo_extinction_col", {0.3262f, 0.9434f, 0.0427f}) * (0.001992f * at("sky_new_ozo_extinction_intensity", 1));
    air.ozW = at("sky_new_ozo_0_width", 25); air.oz0c = at("sky_new_ozo_0_constant", -0.6646f); air.oz0l = at("sky_new_ozo_0_linear", 0.0666f);
    air.oz1c = at("sky_new_ozo_1_constant", 2.6641f); air.oz1l = at("sky_new_ozo_1_linear", -0.0666f);
    air.multi = at("sky_new_intensity_multiscattering", 1); air.boost = at("sky_new_multiscattering_extra_boost", 0.3f);
    // looked up as if the light stood that many degrees higher (how the game turns the angle into its offset is not known)
    air.shift = 0.5f * sinf(-at("sky_new_multiscattering_angle_offset", -18) * kPi / 180);
    air.Build();

    // light in thousands of lux
    const float eye = 0.05f;
    V3 sun = SunAt(hour), moon = sun * -1.0f;                  // full moon, opposite the sun
    float sunE = at("sky_scattering_sun_illuminance", 99968) / 1000, moonE = at("sky_scattering_moon_illuminance", 1) / 1000;
    V3 sunSky = col("sky_scattering_sun_col", {1, 1, 1}) * (sunE * at("sky_scattering_sun_intensity_multiplier", 1));
    V3 moonSky = col("sky_scattering_moon_col", {1, 1, 1}) * (moonE * at("sky_scattering_moon_intensity_multiplier", 1));
    V3 glow = col("sky_air_glow_base_color", {0.07f, 0.35f, 1}) * (at("sky_air_glow_base_intensity", 0.1f) * 2e-4f);   // stand-in for its unit
    pic_.assign((size_t)kW * kH * 4, 1.0f);
    std::vector<V3> rowC(kH), rowX(kH), rowY(kH), rowZ(kH);
    Parallel(kH, [&](int y) {
        float k = 1 - (y + 0.5f) / kH, el = k * k * kPi / 2, k0 = 1 - (float)y / kH, k1 = 1 - (y + 1.0f) / kH;
        float dw = (sinf(k0 * k0 * kPi / 2) - sinf(k1 * k1 * kPi / 2)) * 2 * kPi / kW;
        for (int x = 0; x < kW; x++) {
            float az = (x + 0.5f) / kW * 2 * kPi;
            V3 d{cosf(el) * cosf(az), cosf(el) * sinf(az), sinf(el)}, L = glow;
            if (sun.z > -0.35f) L = L + air.Look(d, sun, eye) * sunSky;
            if (moon.z > -0.2f && sun.z < 0.1f) L = L + air.Look(d, moon, eye) * moonSky;
            float* p = &pic_[((size_t)y * kW + x) * 4]; p[0] = L.x; p[1] = L.y; p[2] = L.z;
            rowC[y] = rowC[y] + L * dw; rowX[y] = rowX[y] + L * (dw * d.x); rowY[y] = rowY[y] + L * (dw * d.y); rowZ[y] = rowZ[y] + L * (dw * d.z);
        }
    });
    V3 s0, sx, sy, sz;
    for (int y = 0; y < kH; y++) { s0 = s0 + rowC[y]; sx = sx + rowX[y]; sy = sy + rowY[y]; sz = sz + rowZ[y]; }

    // direct light: the sun, or the moon once the sun is down
    bool night = sun.z < -0.02f;
    V3 dir = night ? moon : sun;
    V3 direct = air.Trans(air.R + eye, std::max(dir.z, -0.02f)) * col("light_dir_col", {1, 1, 1}) * ((night ? moonE : sunE) * at("light_dir_mult", 1) * Sat((dir.z + 0.02f) / 0.04f));
    const float bounce = 0.2f;                                 // the ground's albedo, for the light it sends back up
    V3 ground = (direct * std::max(dir.z, 0.0f) + sz) * (bounce / kPi);
    V3 a0 = (s0 + ground * (2 * kPi)) * (1 / (4 * kPi)), ax = sx * (1 / (2 * kPi)), ay = sy * (1 / (2 * kPi)), az = (sz - ground * kPi) * (1 / (2 * kPi));

    // exposure: the game's curve, 6.9 - 1.15 ln(luminance) stops (visualsettings.dat Exposure.curve.*). Its luminance comes from the
    // picture and has a unit we do not know; here it is that of a grey ground, and the curve is set to the look of a sunny noon
    float lum = 0.18f / kPi * (Lum(direct) * 0.5f + Lum(sz)) + 1e-9f;
    exposure = 0.105f * powf(3.4f / lum, 1.15f * 0.693147f);
    for (size_t i = 0; i < pic_.size(); i += 4) for (int k = 0; k < 3; k++) pic_[i + k] *= exposure;
    auto put = [&](float* d, V3 v, float s) { d[0] = v.x * s; d[1] = v.y * s; d[2] = v.z * s; };
    c_ = {};
    put(c_.sun, direct, exposure / kPi);
    put(c_.amb[0], a0, exposure); put(c_.amb[1], ax, exposure); put(c_.amb[2], ay, exposure); put(c_.amb[3], az, exposure);
    c_.fog[0] = std::max(at("local_atmosphere_fog_density", 0.0002f), 0.0f); c_.fog[1] = at("local_atmosphere_fog_height", 100);
    c_.fog[2] = std::max(at("local_atmosphere_fog_falloff", 500), 1.0f); c_.fog[3] = std::clamp(at("local_atmosphere_haze_phase_anisotropy", 0.65f), -0.9f, 0.9f);
    put(c_.ray, air.ray, 0.001f); c_.ray[3] = 1;
    put(c_.sunDir, sun, 1); c_.sunDir[3] = cosf(at("sky_sun_disc_size", 2) * 0.5f * kPi / 180);
    put(c_.moonDir, moon, 1); c_.moonDir[3] = cosf(at("sky_moon_disc_size", 2) * 0.5f * kPi / 180);
    V3 sd = air.Trans(air.R + eye, std::max(sun.z, -0.02f));
    put(c_.sunDisc, sd * (1 / std::max({sd.x, sd.y, sd.z, 1e-3f})), 40 * Sat(Lum(sd) * 20)); c_.sunDisc[3] = Sat((-sun.z - 0.06f) / 0.14f);
    put(c_.moonDisc, col("sky_moon_col", {1, 1, 1}) * air.Trans(air.R + eye, std::max(moon.z, -0.02f)), 1.6f * Sat((0.1f - sun.z) / 0.2f));
    light_[0] = dir.x; light_[1] = dir.y; light_[2] = dir.z;
    QueryPerformanceCounter(&q1);
    ms = (float)((q1.QuadPart - q0.QuadPart) * 1000.0 / qf.QuadPart);
    return true;
}
