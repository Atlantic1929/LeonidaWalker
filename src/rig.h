// The bones of characters and of what they wear, put together into one skeleton.
#pragma once
#include "native_mesh.h"
#include <array>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace rig {
using M4 = std::array<double, 16>;                  // row vectors: the place is in the last row
M4 Mul(const M4& a, const M4& b);
M4 Inverse(const M4& a);                            // of a turn, a scale and a move
struct Bone { std::string name; int parent = -1; M4 world; };
struct Skeleton {
    std::vector<Bone> bones; std::unordered_map<uint32_t, int> at;      // by the hash the models name them with
    void Add(const std::vector<raw::Bone>& more);                       // those not known yet, hung on the bones they name
    int Find(const char* name) const;                                   // -1: none
    bool Wrist(M4& move);                                               // how a watch gets from the place it is kept at to the left wrist; the skeleton's own watch bones go with it
};
const Skeleton& Main(rpf9::Archives& a, bool man);                      // the game's skeleton of a grown man or woman; throws
}
