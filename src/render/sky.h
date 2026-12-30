// Sun, sky, haze and exposure of the world view, from the game's timecycle (openvi_timecycle.py).
// The atmosphere is the game's own model ("sky_new_*", its shaders CS_Transmittance, CS_MultipleScattering, CS_SkyView of
// sky_scattering): S. Hillaire, "A Scalable and Production Ready Sky and Atmosphere Rendering Technique", 2020.
#pragma once
#include <future>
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
        float cloud[4];                     // z: how much of a cloud's shadow counts (0: no clouds), w: the share of the direct light in the haze
        float wet[4], roof[4], wet2[4];     // rain: wetness, how soaked the ground is, seconds, height of the rings; roofs: from x, y, 1 / size, 1: known; rings' sharpness, 1: past is, wind x, y
        float past[16];                     // the last picture's camera
    };
    float Var(int weather, const char* name, float def) const { if (weather < 0 || weather >= (int)vars_.size()) return def; auto it = vars_[weather].find(name); return it == vars_[weather].end() ? def : it->second; }      // one of the weather's own numbers
    static const int kW = 256, kH = 108;    // the sky picture: azimuth x elevation (finer towards the horizon)

    void Load(const json::Value& v);        // timecycle_files::Weathers
    const std::vector<std::string>& names() const { return names_; }
    // A timecycle modifier: settings laid over the weather's while it holds. Rooms name theirs
    struct Modifier { std::string name; std::map<std::string, float> v; };
    std::vector<Modifier> modifiers;
    // recomputes when the hour, the weather or the modifiers (indices, -1: none) changed; true if so (the picture has to go to
    // the GPU again)
    // place: where the camera is. The game's modules change some settings with the hour, the weather's own numbers, the height and
    // masks laid over the map (over a city the air is dirtier and the night brighter); those are followed on a thread
    bool Update(float hour, int weather, int mod0 = -1, int mod1 = -1, const float* place = nullptr);
    float Setting(const char* field, float def) const;      // a setting only the modifiers in force have
    float Get(const char* field, float def) const { auto it = now_.find(field); return it == now_.end() ? def : it->second; }
    const float* iceLight() const { return r_.ice; }          // ... at 8 km
    const float* highLight() const { return r_.high; }        // direct light among the clouds, exposed
    const float* skyUp() const { return r_.up; }            // light of the sky on level ground, exposed
    static void Studio(Consts& c);
    const Consts& consts() const { return r_.c; }
    const std::vector<float>& picture() const { return r_.pic; }      // kW x kH RGBA, light as in Consts
    const float* lightDir() const { return r_.light; }                 // towards the sun, at night the moon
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
    using Values = std::map<std::string, float>;
    struct Result { Consts c = {}; std::vector<float> pic; float light[3] = {0.45f, 0.3f, 0.84f}, high[3] = {}, ice[3] = {}, up[3] = {}, exposure = 1, ms = 0; } r_;
    static Result Make(const Values& v, float hour, int threads);
    // a timecycle module: rows of values along its first axis; the other axes choose between the rows
    struct Module { struct Axis { std::string by; float lo = 0, hi = 1; }; std::vector<Axis> axes; std::vector<float> t; std::vector<std::vector<float>> alpha; std::map<std::string, std::vector<std::vector<float>>> v; };
    struct Mask { std::string name; int w = 0, h = 0; float low[4], high[4], box[4], outside[4]; std::vector<uint8_t> px; };      // box: from x, y, to x, y; the picture's top is north
    std::vector<Module> modules_; std::vector<Mask> masks_; std::vector<Values> vars_;
    float By(const std::string& what) const;                // a module's axis now: 0 to 1
    Values Settle() const;                                   // every setting now
    float place_[3] = {}; Values now_, made_; std::future<Result> job_;
};
