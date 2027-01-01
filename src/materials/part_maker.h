// Makes one part of a model: its geometry with its material, as the world view draws it. Make() goes through the steps; the kinds of
// material are in files of their own: layers.cpp, water_parts.cpp, special_parts.cpp, glow.cpp
#pragma once
#include <set>

#include "cloth.h"
#include "geometry.h"
#include "part_json.h"
#include "shader_params.h"
#include "special.h"

struct PartMaker {
    struct Extra { bool marsh = false; int set = 0; bool vehicle = false; };      // marsh: a far tile of marsh water; set: the number of a vehicle's colour set
    // what it is made of
    Geometry& g; const Shader& s; const std::string& path; const Extra& extra; const size_t drawable; std::map<uint64_t, Palette>& palettes; special::Special& specials;
    // what comes out
    Part& part; std::vector<uint8_t>& blob;

    PartMaker(Geometry& g, const Shader& s, const std::string& path, const Extra& extra, size_t drawable, std::map<uint64_t, Palette>& palettes, special::Special& specials, Part& part, std::vector<uint8_t>& blob)
        : g(g), s(s), path(path), extra(extra), drawable(drawable), palettes(palettes), specials(specials), part(part), blob(blob) {}
    bool Make();                           // false: nothing of it is drawn

private:
    const size_t n = g.size(); const uint32_t shader = s.hash; const Resource& r = g.r;
    std::map<uint32_t, uint64_t> tex, flowTex; bool blank = false;      // the textures that count; of running water; its colour slot is blank
    std::vector<float> normals; std::vector<int8_t> tangent, first;
    const Stream *uvs = nullptr, *uv1 = nullptr, *uv2 = nullptr, *colour0 = nullptr, *colour1 = nullptr; bool hasUV = false; Stream moved, held;
    std::vector<uint8_t> weights, tint, tintOff;            // four, four and one byte a vertex; what they mean goes by the kind
    bool noOne = false;                                     // its one-texture constants do not count (water)
    bool decal = false, flow = false, lens = false, bare = false; double opacity = 1, relief = 0, gloss = 0;      // bare: relief alone
    double overlayWeight = 0; Vals overlayScale, overlayOffset, two, more, glow;         // two, more, glow: constant blocks
    struct Behind { int8_t t[4]; uint8_t c[4]; float uv[2]; }; std::vector<Behind> behind; std::vector<uint8_t> sway, hangs;

    bool has(uint32_t t) const { return tex.count(t) != 0; }
    uint64_t id(uint32_t t) const { auto it = tex.find(t); return it == tex.end() ? 0 : it->second; }
    bool isOne(uint32_t c) const { return !noOne && s.find(c); }
    double value(uint32_t c, double d) const { return noOne ? d : s.one(c, d); }
    float minAlpha(const Stream& c) const { float m = 1e9f; for (size_t i = 0; i < n; i++) m = std::min(m, c.at(i, 3)); return m; }
    const Palette* palette(uint64_t want) { auto it = palettes.find(want); if (it == palettes.end()) it = palettes.emplace(want, DrawablePalette(r, drawable, want)).first; return it->second.empty() ? nullptr : &it->second; }

    void Start(); bool Kind(); void FarGround(); void PaletteTint(); void Look(); void Detail(); void Opacity(); void NormalMaps(); void SecondUV(); void Tangents(); void Depth(); void Dirt(); void Covers(); void Gloss(); void ShineBack(); void Hang(); void Sway(); void Write();      // part_maker.cpp
    void OneTexture(); void Terrain(); void TwoLayers(); void Paint();                    // layers.cpp
    void WaterBucket(); bool Water(); void Scum(const Vals& t0, const Vals& t1); void Flow(); void FlowColours(); void Lens();                    // water_parts.cpp
    bool Cable(); void Lettering(); void Vehicle(); void Cloth(); void Room();            // special_parts.cpp
    void Glow();                                                                          // glow.cpp
};

// marsh water (water_parts.cpp)
void Spread(Geometry& g, const std::vector<float>& tiles);
void Trim(Geometry& g);
