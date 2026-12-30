// Hair, beards, brows and lashes: strands grown from the game's own files, the way its shaders grow them (docs/TECHNICAL.md, "Hair").
#pragma once
#include <d3d11.h>
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "rpf9.h"

namespace ttpf { class Archive; }
namespace hair {

// data/hair.bin (tools/make_hair.py): the colours and materials, from tables the game keeps encrypted
struct Tables {
    struct Colour { uint32_t name; uint8_t ramp[16][3]; };                  // sRGB, from the root to the tip
    struct Preset { uint32_t name; uint16_t colour[4]; uint16_t average, pad; std::string label; };
    struct Material { uint32_t name; float thickness; uint8_t thick[16], rough[16], clear[16]; };
    struct Kind { uint32_t name; uint16_t material[4]; uint8_t fresnel, pad[3]; };
    struct Map { uint32_t name, what; uint64_t texture; std::string label; };         // what: 0 how long the strands are by their place on the head, 1 of which kind they are
    std::vector<Map> maps; std::unordered_map<uint32_t, uint32_t> mapAt;
    std::vector<Colour> colours; std::vector<Preset> presets; std::vector<Material> materials; std::vector<Kind> kinds;
    std::unordered_map<uint32_t, uint32_t> presetAt, kindAt;
    void Read(const std::wstring& file);                                    // throws
    const Preset* Find(uint32_t name) const { auto i = presetAt.find(name); return i == presetAt.end() ? nullptr : &presets[i->second]; }
};

struct Point { float p[3]; uint32_t what; uint32_t light; uint32_t up; };                // what: width (16 bits, 0.02 um), place along the strand (8), kind (2), chance (6); light: how open it is, and from where; up: away from the skin at the root
struct Strands {
    struct Group { uint32_t first, strands, points; };                      // strands of the same number of points, one after another
    std::vector<Point> points; std::vector<Group> groups; float centre[3] = {}; size_t count = 0; uint32_t kind = 0;
    ID3D11Buffer* buffer = nullptr; ID3D11ShaderResourceView* view = nullptr;
    std::vector<Point> pressed; uint64_t under = 0;                         // the points under a hat, and whose hat; empty: none
    const std::vector<Point>& shown() const { return pressed.empty() ? points : pressed; }
    struct Shell { const std::vector<float>* pos; const std::vector<uint32_t>* idx; };
    void Press(const std::vector<Shell>& hats, uint64_t name);              // lays what would stand out of a hat along its inside
    ~Strands();
    bool Upload();                                                          // on the thread that draws
};

struct Shape { int w = 0, h = 0; std::vector<uint8_t> rgba; };
class Files {
public:
    void Read(rpf9::Archives& a, const std::wstring& tables, const std::wstring& game);     // throws; game: the game's folder, whose tables of light on hair are used
    // all the strands of a model; none: it has none. gloss: a material preset or 0 (then one that suits the files' own level of detail)
    std::shared_ptr<Strands> Grow(rpf9::Archives& a, uint64_t model, uint32_t gloss, uint32_t shave = 0, uint32_t mix = 0) const;      // shave, mix: maps of length and of kinds
    bool Has(uint64_t model) const { return of_.count(model) != 0; }
    Tables tables;
    std::vector<uint8_t> light[4];          // how light goes along a strand, around it, how much comes through, how much of a colour is seen (numbers of 16 bits)
private:
    std::unordered_map<uint64_t, std::vector<uint64_t>> of_; std::shared_ptr<ttpf::Archive> pictures_; mutable std::mutex mutex_; mutable std::map<uint32_t, std::shared_ptr<Shape>> shapes_;
    std::shared_ptr<Shape> ShapeOf(uint32_t name) const;
};

struct Lighting { float m[4][4], eye[4], key[4]; float height, lit; };
void Draw(Strands& s, const Files& t, uint32_t colour, const Lighting& l); // into the bound targets
void Ramp(const Tables& t, uint32_t colour, uint8_t (&rgb)[4][16][3]);
void Shutdown();
}
