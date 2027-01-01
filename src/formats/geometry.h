// A model's geometry as the game stores it (GTA V's drawable, see docs/TECHNICAL.md): vertex streams, packed positions, meshlets
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <vector>

#include "rpf9.h"

struct Stream {
    int k = 0; size_t n = 0; std::vector<float> v;
    float at(size_t i, int c) const { return v[i * k + c]; }
};
enum Slot { POSITION = 0, NORMAL = 4, TANGENT = 9, TANGENT1 = 10, BONES = 20, COLOUR0 = 24, COLOUR1 = 25, COLOUR2 = 26, UV0 = 28, UV1 = 29, UV2 = 30, UV3 = 31,
    FIRST = 100 };         // no slot: the tangent of the first texture coordinates, packed into the normal's 32 bits, or in slot 8 (x, y, z; 0 mirrored, 3 not)

struct Geometry {
    const rpf9::Resource& r; size_t format = 0, vertices = 0, bytes = 0, count = 0;
    std::vector<float> pos; std::vector<uint32_t> idx;
    std::map<int, std::unique_ptr<Stream>> streams; bool replaced = false;      // replaced: only what is in `streams` counts

    explicit Geometry(const rpf9::Resource& res) : r(res) {}
    Geometry(const rpf9::Resource& res, size_t g);
    void Vertices(size_t vb);
    size_t size() const { return pos.size() / 3; }
    size_t triangles() const { return idx.size() / 3; }
    void Skin(size_t bones, std::vector<uint16_t>& j, std::vector<uint8_t>& w) const;      // eight joints and weights a vertex
    const uint8_t* raw(int slot, int& step) const;
    const Stream* get(int slot);           // the stream of a slot if it has one value a vertex, else null
private:
    std::pair<size_t, size_t> Buffer(size_t b) const;
    std::unique_ptr<Stream> Decode(int slot) const; std::unique_ptr<Stream> First() const;
    void Positions(); void Plain(size_t b); void Meshlets(size_t b);
};

std::vector<float> SmoothNormals(const std::vector<float>& p, const std::vector<uint32_t>& idx);
double CollapsedArea(const std::vector<float>& p, const std::vector<uint32_t>& idx, const Stream& uv);      // share of the large faces whose texture is a streak
std::pair<double, double> Stretched(const std::vector<float>& p, const std::vector<uint32_t>& idx, const Stream& uv);      // share stretched more than 6 : 1, median texels a m2

inline const Stream* Wide(const Stream* s, int k) { if (s && s->k < k) throw std::runtime_error("stream format"); return s; }
// the geometries of each level of detail of a drawable
struct GeometryRef { size_t model, geometry; int index; };
std::map<int, std::vector<GeometryRef>> DrawableLevels(const rpf9::Resource& r, size_t drawable);
