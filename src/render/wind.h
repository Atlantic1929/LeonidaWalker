// The wind: how fast it blows now and from where (weather.xml), and what plants need to bend in it: the game's response curve and its noise. The bending itself is in shaders/wind.hlsl
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>

#include <memory>
#include <vector>

#include "rpf9.h"

class Wind {
public:
    struct Data { std::vector<float> curve; int width = 0, height = 0, dxgi = 0; std::vector<uint8_t> noise; };      // curve: 128 x (branches, leaves, distance, 0)
    static std::shared_ptr<Data> Read(rpf9::Archives& files);        // throws
    // the bends of a plant (data/data/treewinddata), as the shader's Bone: the whole plant, then its branches. Empty: none for this model
    static std::vector<float> Bones(rpf9::Archives& files, const std::string& model);
    static constexpr int kBone = 28;                                 // floats

    // of a weather: metres a second, degrees; gusts: how likely (percent), speed, seconds, the shares of that when they are up and begin to fall
    struct Weather { float least = 0, most = 0, angle = 0, chance = 0, speed[2] = {}, time[2] = {}, up[2] = {}, down[2] = {}; };
    void Set(std::shared_ptr<Data> d) { data_ = std::move(d); }
    bool Ready() const { return data_ && !failed_; }
    void Step(float dt, const Weather& w, bool still);
    const float* now() const { return now_; }                        // x, y, speed

    // the wind at a place, x y z: it comes in gusts that drift with it, after the same noise picture as the plants'
    void Blow(float x, float y, float time, float* out) const;

    // binds what the vertex shader reads; until: how far away branches and leaves still move on their own; on: false: everything stands still
    bool Bind(ID3D11Device* dev, ID3D11DeviceContext* ctx, float time, float until, bool on);
    void NewFrame() { bound_ = false; }
    void Release();

private:
    bool Make(ID3D11Device* dev);
    std::shared_ptr<Data> data_; bool failed_ = false, bound_ = false, started_ = false;
    float now_[3] = {}, walk_ = 0.5f, tick_ = 0, wait_ = 0, gustAt_ = -1, gustTime_ = 0, gustUp_ = 0, gustDown_ = 0, gustSpeed_ = 0, last_[8] = {};
    void *cb_ = nullptr, *noise_ = nullptr, *curve_ = nullptr, *wrap_ = nullptr;
};
