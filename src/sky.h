// Sun, sky, haze and exposure of the world view, from the game's timecycle (openvi_timecycle.py).
// The atmosphere is the game's own model ("sky_new_*", its shaders CS_Transmittance, CS_MultipleScattering, CS_SkyView of
// sky_scattering): S. Hillaire, "A Scalable and Production Ready Sky and Atmosphere Rendering Technique", 2020.
#pragma once
#include <map>
#include <string>
#include <vector>

#include "json.h"

class Sky {
public:
    // cbuffer A of the shaders (world_view.cpp). Light is exposed: 1 is about a sunlit white wall's
    struct Consts {
        float sun[4];                       // sunlight on a surface facing it / pi; w 1: studio light (model viewer)
        float amb[4][4];                    // light from the sky and the ground / pi: constant, x, y, z of the normal
        float fog[4];                       // density per metre, height it starts to thin at, metres it thins over, forward scattering
        float ray[4];                       // Rayleigh scattering per metre; w 1: haze on
        float fwd[4], right[4], up[4];      // the camera's axes, right and up times the picture's half size at 1 m
        float sunDir[4], moonDir[4];        // towards them; w cosine of the disc's radius
        float sunDisc[4], moonDisc[4];      // light of the discs; sunDisc.w: stars, moonDisc.w: unused
        float lampGrid[4];                  // Lamps::Bind; w 1: lamps on
        float more[4];                      // x: exposure now / the one in the sky picture; y: part of the sky's light that gets into rooms
    };
    static const int kW = 256, kH = 108;    // the sky picture: azimuth x elevation (finer towards the horizon)

    void Load(const json::Value& v);        // reply of the bridge's "timecycle"
    const std::vector<std::string>& names() const { return names_; }
    // A timecycle modifier: settings laid over the weather's while it holds. Rooms name theirs
    struct Modifier { std::string name; std::map<std::string, float> v; };
    std::vector<Modifier> modifiers;
    // recomputes when the hour, the weather or the modifiers (indices, -1: none) changed; true if so (the picture has to go to
    // the GPU again)
    bool Update(float hour, int weather, int mod0 = -1, int mod1 = -1);
    float Setting(const char* field, float def) const;      // a setting only the modifiers in force have
    static void Studio(Consts& c);
    const Consts& consts() const { return c_; }
    const std::vector<float>& picture() const { return pic_; }      // kW x kH RGBA, light as in Consts
    const float* lightDir() const { return light_; }                 // towards the sun, at night the moon
    float ms = 0;                           // time the last change took
    float exposure = 1;

private:
    std::vector<std::string> names_, fields_;
    std::vector<int> hours_;
    std::vector<uint8_t> smooth_;           // eased from this sample to the next
    std::vector<std::vector<float>> data_;  // per weather: field x hour
    float At(int weather, const char* field, float hour, float def) const;
    int mod_[2] = {-1, -1};
    float hour_ = -1; int weather_ = -1; size_t loaded_ = 0, used_ = 0;
    Consts c_ = {};
    std::vector<float> pic_;
    float light_[3] = {0.45f, 0.3f, 0.84f};
};
