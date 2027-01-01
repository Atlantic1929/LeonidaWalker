// The world's lamps (openvi_lights.py): which ones light the picture, sorted into a grid of the view for the pixel shader,
// and the brightness of the picture, which sets the exposure at night and in rooms.
#pragma once
#include <cstdint>
#include <unordered_map>
#include <vector>

struct ID3D11Device; struct ID3D11DeviceContext;

struct Lamp {                                // openvi_lights.RECORD
    float pos[3], falloff, dir[3], inner, tan[3], outer, col[3], length;
    uint32_t hours, type, flags;                 // hours: bits 30, 31: Groups::Mark
    int32_t inside; uint64_t picture; float fade; uint32_t planes;
};
static_assert(sizeof(Lamp) == 96);

class Lamps {
public:
    static const uint32_t kDisc = 1u << 29;                       // in hours: a spot that shines from a disc: its radius is the float in picture's lower half, length how far along the axis it lies
    static const uint32_t kBeam = 1u << 28;                       // ... one that throws a picture: its layer in atlas::Beams is picture's upper half
    static const int kX = 32, kY = 18, kZ = 24, kMost = 2048;      // the grid, and the most lamps at once
    struct View { float cam[3], fwd[3], right[3], up[3], tanX, tanY; int W, H, hour; bool outside, inside; int scripts; float scale, tint[3]; };
    void Set(const uint8_t* data, size_t size, size_t lamps, size_t cuts);
    void Mark(const std::vector<uint8_t>& marks);      // Groups::Mark of each, in the order Set got them
    bool empty() const { return lamps_.empty(); }
    // picks the lamps of this view and binds them (t29..t31); grid: cells per pixel x, y, slices per doubling of the depth, 1
    void Bind(ID3D11Device* dev, ID3D11DeviceContext* ctx, const View& v, float grid[4]);
    // Brightness of the finished picture `srv` (shader: the program's own, it undoes the tone curve), read back some frames later
    void Meter(ID3D11Device* dev, ID3D11DeviceContext* ctx, void* vs, void* ps, void* srv, float exposure);
    // the game's exposure for it (per 1000 cd/m2), following slowly; seed: where to start
    float Exposure(ID3D11DeviceContext* ctx, float seed, float least, float seconds);
    void Reset() { now_ = 0; }
    void Release();
    int lit = 0; float ms = 0, luminance = 0;
private:
    bool Room(ID3D11Device* dev, int k, size_t bytes, int format);
    std::vector<Lamp> lamps_; std::vector<uint32_t> from_; std::vector<float> cuts_;      // from_: a lamp's place in what Set got
    std::unordered_map<int64_t, std::pair<uint32_t, uint32_t>> cells_;
    void *buf_[3] = {}, *srv_[3] = {}; size_t cap_[3] = {};
    static const int kMW = 64, kMH = 36, kRing = 4;
    void *mTex_ = nullptr, *mRtv_ = nullptr, *mStage_[kRing] = {}; float mExp_[kRing] = {}; int mAt_ = 0;
    float now_ = 0;
};
