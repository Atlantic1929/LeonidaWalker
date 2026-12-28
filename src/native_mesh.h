// The game's models with their materials (geometry, colours, textures' ids), ready for the world view. The few models that need more than their own file: special.h.
#pragma once
#include <map>
#include <memory>
#include <string>
#include <unordered_map>

#include "reply.h"
#include "rpf9.h"
#include "special.h"

class NativeMeshes {
public:
    // sign: the texts of its boards (JSON, special::Special::Write) or the number of a vehicle prop's colour set; detail: adds what the
    // parts are made of; standins: keeps the models the main view does not draw (both for the model viewer)
    struct Want { std::string path; int drawable = -1, lod = 0; std::string sign; bool detail = false, standins = false; };
    explicit NativeMeshes(const world_index::Paths& paths);
    ~NativeMeshes();
    Reply Mesh(const Want& w);                                        // any thread; throws
    // where the plant x of each x_imposter is (name of x -> path, drawable): drawn in its place if the table of pictures cannot be read
    using PlantPaths = std::unordered_map<std::string, std::pair<std::string, int>>;
    void Plants(PlantPaths p);
    special::Special& special();
    rpf9::Archives& files();
    bool Box(const std::string& path, float* lo, float* hi);                     // of the finest level of the first drawable; false: none; throws
    static std::wstring TocDir();                            // where the archives' tables are
    static void TocDir(const std::wstring& folder);          // from now on
private:
public:
    struct Impl;
private:
    std::unique_ptr<Impl> i_;
};

// The geometry alone, for the archive browser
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
std::vector<Worn> Wearable(const rpf9::Resource& r, std::vector<Bone>* bones = nullptr);
}

// --native-check list.txt folder [threads]: writes the answers (n.json, n.bin) for the models listed ("path TAB drawable")
int NativeCheck(const world_index::Paths& paths, const std::wstring& list, const std::wstring& out, int threads);
