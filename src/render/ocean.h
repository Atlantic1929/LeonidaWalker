// The sea's waves as the game makes them: a spectrum by the wind (JONSWAP), three sizes of waves of 256 x 256 points each by inverse Fourier transform, and its
// maps of where which waves are. How the water shows them is in shaders/water.hlsl
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>

#include <future>
#include <memory>
#include <vector>

#include "rpf9.h"

class Ocean {
public:
    struct Map { int width = 0, height = 0, dxgi = 0; std::vector<uint8_t> px; std::vector<std::vector<uint8_t>> sizes; };
    struct Preset { float id = 0; float curve[3][4][2] = {}; };                      // of an octave: wind 0..1, how high its waves are
    struct Data { Map waves, calm, foam, bump; std::vector<Preset> presets; };       // waves: r height of the longest, g preset, b direction; calm: a; for rivers: "waterfoam", "waterbump"
    static std::shared_ptr<Data> Read(rpf9::Archives& files);        // throws
    void Set(std::shared_ptr<Data> d) { data_ = std::move(d); }
    bool Ready() const { return data_ && !failed_; }
    // binds the waves of this moment; beaufort, fetch (km): the weather's; toX, toY: where the wind blows to; exact: this very moment's (tests)
    void Bind(ID3D11Device* dev, ID3D11DeviceContext* ctx, float time, float beaufort, float fetch, float toX, float toY, bool exact, bool on);
    void Release();
    ~Ocean() { Wait(); }

private:
    static constexpr int N = 256;
    struct Octave { std::vector<float> re, im, omega; std::vector<uint16_t> half[9]; float highest = 0; };      // its waves at the start; the picture made of them, all sizes
    bool Make(ID3D11Device* dev);
    void Spectrum(); void Waves(int o, float time); void Wait() { for (auto& j : jobs_) if (j.valid()) j.wait(); }
    std::shared_ptr<Data> data_; bool failed_ = false, shown_ = false; Octave oct_[3]; std::future<void> jobs_[3];
    float wind_[4] = {-1, 0, 0, 0}, high_[3] = {};
    void *cb_ = nullptr, *tex_ = nullptr, *view_ = nullptr, *maps_[4] = {};
};
