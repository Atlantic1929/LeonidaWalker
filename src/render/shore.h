// Waves that break on the shore, as the game makes them: pictures of one wave from the sea to the sand, and maps of how far each place is from the shore.
// Which wave is where at a moment: shaders/shore.hlsl
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>

#include <map>
#include <memory>
#include <vector>

#include "rpf9.h"

class Shore {
public:
    struct Tile { std::vector<uint16_t> from, to; std::vector<uint32_t> px; };       // 256 x 256 at 2 m; of each row only the part with waves
    struct Data {
        std::map<int, Tile> tiles;                                                   // row * 32 + column
        std::vector<uint8_t> far_, wave[8], dice;                                    // all shores at 16 m (BC7); of 4 kinds: height, then slope and foam; chance
        float size = 10, period = 4.5f, still = 0.4f, high = 1.7f, frames[3][4] = {}, apart[4][2] = {}, stays[4][2] = {}; int kinds[4] = {};
    };
    static std::shared_ptr<Data> Read(rpf9::Archives& files);        // throws
    void Set(std::shared_ptr<Data> d) { data_ = std::move(d); }
    bool Ready() const { return data_ && !failed_; }
    bool Bind(ID3D11Device* dev, ID3D11DeviceContext* ctx, float time, float beaufort, const float cam[3], float level, bool on);
    void DrawGrid(ID3D11DeviceContext* ctx);                          // the raised water around the camera; its shaders are bound by the caller
    void Unbind(ID3D11DeviceContext* ctx);
    void Release();

private:
    static constexpr int kSide = 128, kLevels = 6; static constexpr float kCell = 0.25f;      // squares along one side of a ring, rings, the finest square in metres
    bool Make(ID3D11Device* dev);
    std::shared_ptr<Data> data_; bool failed_ = false; int at_[2] = {-99, -99}; float have_[12] = {}, grid_[kLevels][5] = {};
    void *cb_ = nullptr, *near_ = nullptr, *views_[4] = {}, *vb_ = nullptr, *ib_ = nullptr, *inst_ = nullptr;
};
