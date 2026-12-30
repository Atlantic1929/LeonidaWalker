// Falling rain, after the game's weather particles (data/data/weatherparticles, item e947723d and its three splashes): drops are strewn
// over a box before the camera, fall with the wind and splash where they land. What they land on is a picture of heights taken from
// above, so none fall under a roof
#pragma once
#include <cstdint>
#include <vector>
class Rain {
public:
    struct Weather { float heavy = 0, density = 1, wind = 0, angle = 0, strength = 0; };      // 0 to 1, x how many, metres a second, degrees, 0 to 1
    struct Ground { const float* z = nullptr; int n = 0; float x = 0, y = 0, size = 1; float level = 0; };      // n x n heights over size metres from x, y; the sea's level
    struct Item { float pos[3], width, axis[3], length; uint32_t frame; float alpha, mirror, pad; };            // a splash: axis 0, stands on pos
    enum { kDrops, kCrown, kCrown2, kSpray, kKinds };
    static const uint64_t kTexture[kKinds];
    std::vector<Item> items[kKinds];
    void Move(const float cam[3], const float fwd[3], const float right[3], float tanX, float tanY, float dt, const Weather& w, const Ground& g);
    void Clear() { drops_.clear(); splashes_.clear(); for (auto& i : items) i.clear(); due_ = 0; }
private:
    struct Drop { float p[3], v[3], life, width, length; uint8_t frame, mirror; };
    struct Splash { float p[3], age, life, w, h; uint8_t kind, row, mirror; };
    std::vector<Drop> drops_; std::vector<Splash> splashes_; float due_ = 0; uint32_t seed_ = 1;
    float R() { seed_ = seed_ * 1664525u + 1013904223u; return (seed_ >> 8) / 16777216.0f; }
};
