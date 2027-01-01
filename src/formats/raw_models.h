// The geometry alone, for the archive browser and the clothes
#pragma once
#include <array>
#include <map>
#include <tuple>
#include <string>
#include <vector>

#include "rpf9.h"

namespace raw {
struct Part { int lod, model, geometry; std::vector<float> pos, nrm, uv; std::vector<uint32_t> idx; uint64_t diffuse = 0; };      // nrm, uv: empty without; model: numbered in its lod
struct Model { bool named = false; uint32_t hash = 0; std::vector<Part> parts; };
std::vector<Model> Models(const rpf9::Resource& r, int version, int lod, bool looks);      // lod -1: all; looks: with normals, uv and the colour texture's id. Resource types 2, 3, 4
int Lods(const rpf9::Resource& r, int version);
std::vector<std::pair<std::vector<float>, std::vector<int>>> VertexSets(const rpf9::Resource& r);      // type 18: positions, which slots they have
std::vector<float> Normals(const std::vector<float>& pos, const std::vector<uint32_t>& idx);
// a character's part (type 4): the finest level of the first drawable, with both UV sets and every texture of its materials
struct Worn { std::vector<float> pos, nrm, uv, uv1; std::vector<uint32_t> idx; uint32_t shader = 0; std::map<uint32_t, uint64_t> tex;
    std::vector<uint32_t> bones; std::vector<uint16_t> joints; std::vector<uint8_t> weights; };       // eight joints (places in `bones`, which are hashes) and weights a vertex; empty: none
// a bone: its place in its parent, or, without one, in the bone `attach` of another skeleton
struct Bone { uint32_t hash = 0, attach = 0; int parent = -1; std::string name; float local[16]; };
std::vector<Bone> Bones(const rpf9::Resource& r, size_t drawable);                                     // of all its skeletons
std::vector<std::tuple<size_t, std::array<float, 3>, std::array<float, 3>>> BoneBoxes(const rpf9::Resource& r, size_t drawable, const std::vector<std::array<float, 16>>& world);      // what each bone moves of the finest level, as the bone sees it: lowest and highest corner
std::vector<Worn> Wearable(const rpf9::Resource& r, std::vector<Bone>* bones = nullptr);
}
