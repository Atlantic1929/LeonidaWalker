// What a few world models need beyond their own file: the texts on signs, the paint of vehicle props, the pictures of far plants and
// where the near tiles of a far marsh water tile lie. The same results as tools/python_reference/openvi_signs.py, openvi_vehicles.py and the
// functions marsh_water and imposters of openvi_world.py. Safe to use from several threads.
#pragma once
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "json.h"
#include "pres.h"
#include "rpf9.h"
#include "world_index.h"

namespace special {

struct Kit { std::vector<std::vector<float>> mats; std::vector<std::vector<int>> sets; };      // materials of 40 numbers; colour sets: material number -> which of them
using Kits = std::unordered_map<uint64_t, Kit>;                                               // by the prop's name (rpf9::NameHash)
struct Plant { float x, y, z, r; uint32_t axis; uint64_t tex[3]; };
struct Lettering { uint64_t atlas = 0; uint8_t rgb[3] = {}; std::vector<float> pos, nrm, uv; std::vector<uint32_t> idx; };
struct Font;

// The paint of every vehicle prop, kept in native_vehicles.json until the game changes
std::shared_ptr<const Kits> Vehicles(rpf9::Archives& files, const world_index::Paths& paths);
const Kit* Find(const Kits& kits, const std::string& path);

// The records colours and surfaces are made of, for whole vehicles (vehicles/garage_data.cpp)
class Paints {
public:
    Paints(); ~Paints();
    bool Keep(const pres::Obj& record);                                                  // false: not one of them
    std::vector<float> Row(uint64_t colour, uint64_t coat, uint64_t surface, uint64_t shine, uint32_t kind) const;      // the 40 numbers of a material; throws
    bool Rgb(uint64_t colour, uint8_t* rgb) const;                                       // false: not a plain colour
private:
    struct Impl; std::unique_ptr<Impl> i_;
};

class Special {
public:
    Special(rpf9::Archives& files, world_index::Paths paths);
    ~Special();
    const Kit* Vehicle(const std::string& path);                                 // null: not a vehicle prop
    const std::vector<float>* Marsh(const std::string& path, int drawable);      // xyz, xyz, ...; null: not such a tile
    const Plant* Picture(const std::string& path);
    // text: [string, font, size, spacing, x, y, box, line spacing, colour, left, wrap]; false: nothing to write
    bool Write(const json::Value& text, const std::vector<float>& pos, const std::vector<float>& nrm, const float* uv, int uvStride, const std::vector<uint32_t>& idx, Lettering& out);
    const std::vector<json::Value>& Texts(const std::string& path);              // the different texts the map puts on this model (up to 200), first seen first
private:
    const Font* GetFont(uint32_t key);
    rpf9::Archives& files_; world_index::Paths paths_;
    std::mutex m_; bool marshRead_ = false, plantsRead_ = false, fontsRead_ = false, textsRead_ = false;
    std::shared_ptr<const Kits> kits_; std::unordered_map<std::string, std::vector<float>> marsh_; std::unordered_map<uint64_t, Plant> plants_;
    std::unordered_map<uint32_t, std::pair<std::string, rpf9::Entry>> fontFiles_; std::unordered_map<uint32_t, std::unique_ptr<Font>> fonts_;
    std::unordered_map<uint32_t, std::vector<json::Value>> texts_;
};

bool Same(const json::Value& a, const json::Value& b);
}
