// Files of the archives turned into trees (tree.h) and meshes for the archive browser. Ported from OpenVI's readers; same results.
#pragma once
#include <string>
#include <unordered_map>
#include <vector>

#include "tree.h"

namespace decode {
using Bytes = std::vector<uint8_t>;
using Names = std::unordered_map<uint64_t, std::string>;         // hash -> name

Names LoadNames(const std::wstring& psoNames);                   // OpenVI's data/pso_names.json; empty without it
// PSIN (both dialects), 0DRP and RBF0 files. false: another kind of file. Throws on a broken one
bool Structured(const Bytes& d, uint32_t system, const Names& names, tree::V& out);
// Any member the browser knows how to show as text; false: none. data: OpenVI's data folder (lists of names)
bool Decode(const Bytes& d, int version, uint32_t system, const Names& names, const std::wstring& data, tree::V& out);

struct Mesh { std::string name; std::vector<float> pos; std::vector<uint32_t> idx; };       // no triangles: points
Mesh Collision(const Bytes& d, uint32_t system);                 // resource type 6
bool HolderCollision(const Bytes& d, uint32_t system, Mesh& out); // type 3; false: no physics
Mesh Navmesh(const Bytes& d, uint32_t system);                    // type 79
}
