// Cloth that hangs in the map (curtains, tarps, flags, clothes on a rail: the *_secmo materials). The game moves it with a solver of its
// own; what that works on is in its files and read here: points, the links between them, where it hangs, how far a point may go, and the
// boxes it lies against. The solver itself is part of the game's program: the one in cloth.cpp is ours. Drawn by shaders/cloth.hlsl
#pragma once
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "rpf9.h"

namespace cloth {
struct Point { float rest[3], free, reach, tie; int to; };      // free: 1 / kg, 0: fixed; reach: metres it may go from where it rests, < 0: any; to, tie: the fixed point it hangs on and how far from that
struct Link { uint16_t a, b; float length, least, most, gives; };      // a spring: as long as it likes to be and how soft it is, and the lengths it never leaves
struct Knot { uint16_t point, a, b; float wa, wb; };            // a point of the sheet that sits on a rope, between two of the rope's
struct Box { float at[3], turn[4], half[3]; };
struct Sheet { std::vector<Point> points; std::vector<Link> links; std::vector<Knot> knots; std::vector<uint16_t> faces; std::vector<Box> boxes; uint32_t first = 0, own = 0; };      // points: the sheet's own, then its rope's; faces: four points each; first: of its points among the model's
struct Model { std::vector<Sheet> sheets; uint32_t points = 0; };
constexpr uint32_t kMark = 0xB2;                                // the top byte of a corner's fourth number, where it hangs on a sheet

// the sheets of models, by the game's table
class Files {
public:
    std::shared_ptr<const Model> Read(rpf9::Archives& files, const std::string& model);      // null: none
    std::vector<std::string> All(rpf9::Archives& files);
private:
    void Open(rpf9::Archives& files); std::once_flag once_; std::vector<uint8_t> map_; std::unordered_map<uint64_t, size_t> at_;
};

// four numbers of each corner as the file has them -> what the shader reads: point << 8 | weight, three times; all 0: it does not move. Returns whether any does
bool Tie(const Model& m, const float* corners, size_t n, const uint32_t* raw, uint32_t* out);

// every model's cloth blown about for some seconds, written down (--cloth-check)
int Check(rpf9::Archives& files, const std::wstring& to, float wind);

// one piece of cloth in the map, moving
struct State {
    std::shared_ptr<const Model> model; std::vector<float> now, before; std::vector<float> under; float late = 0;      // under: point x box: how deep it lies in it as it rests
    bool torn = false;                                       // its numbers pull it apart (a handful): it stays as it rests
    void Start(std::shared_ptr<const Model> m);
    // m: where it stands (3 x 4, rows); wind: metres a second in the world, at this moment
    void Step(float dt, const float* m, const float* wind);
};
}  // namespace cloth
