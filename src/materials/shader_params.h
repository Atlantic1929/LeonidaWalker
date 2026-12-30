// What a model's file says about its materials: the shader, its textures and constants; and the constant blocks our shaders read
#pragma once
#include <array>
#include <cmath>
#include <map>

#include "hashes.h"
#include "rpf9.h"

using rpf9::NotHere; using rpf9::Resource;
constexpr size_t None = Resource::None;
constexpr uint32_t DIFFUSE = 0xC8E8C282, SIGNS_SHADER = 0x8E0475A1;
template <size_t N> bool In(uint32_t v, const uint32_t (&list)[N]) { return std::find(list, list + N, v) != list + N; }

using Vals = std::vector<double>;
struct Shader {
    uint32_t hash = 0;
    int bucket = 0;                                                     // how the game draws it: 0 solid, 1 see-through, 2 decal, 3 cut out (+ 0x80 plants)
    std::map<uint32_t, uint64_t> tex;                                   // parameter -> texture id
    struct Const { uint32_t name; size_t at; int size; };
    std::vector<Const> consts; const Resource& r;

    Shader(const Resource& res, size_t drawable, size_t model, size_t geometry) : r(res) {
        size_t s;
        try {
            const size_t group = r.must(drawable + 0x10); const uint32_t i = r.u16(r.must(model + 0x20) + 2 * geometry);
            if (i >= r.u16(group + 0x18)) return;
            s = r.must(r.must(group + 0x10) + 8 * i); hash = r.u32(s); bucket = r.u8(s + 0x39);
        } catch (NotHere&) { throw; } catch (std::exception&) { return; }
        try {
            const size_t textures = r.deref(s + 0x10), params = r.deref(s + 0x20);
            if (textures != None && params != None) for (int i = 0, n = r.u8(params + 1); i < n; i++) {
                const size_t head = r.deref(textures + (size_t)r.u32(params + 12 + 8 * i) * 2), link = head == None ? None : r.deref(head + 0x30);
                if (link != None) tex[r.u32(params + 8 + 8 * i)] = r.u64(link + 8);
            }
        } catch (std::exception&) { tex.clear(); }
        try {
            const size_t buffers = r.must(s + 8), params = r.must(s + 0x20);
            for (int i = r.u8(params + 1); i < 256; i++) {
                const uint32_t name = r.u32(params + 8 + 8 * i), code = r.u32(params + 12 + 8 * i), size = code >> 22, b = code >> 2 & 3;
                if ((code & 3) != 3 || size < 1 || size > 16 || b > 1) break;
                consts.push_back({name, r.must(buffers + 8 * b) + 4 * (code >> 10 & 0xFFF), (int)size});
            }
        } catch (std::exception&) {}
    }
    const Const* find(uint32_t name) const { for (size_t i = consts.size(); i--;) if (consts[i].name == name) return &consts[i]; return nullptr; }
    Vals get(uint32_t name) const { Vals v; if (auto* c = find(name)) for (int i = 0; i < c->size; i++) v.push_back(r.f32(c->at + 4 * i)); return v; }
    Vals get(uint32_t name, Vals def) const { Vals v = get(name); return v.empty() ? def : v; }
    double one(uint32_t name, double def) const { auto* c = find(name); return c ? r.f32(c->at) : def; }
    // as many values as `def` has, that one where the file holds no number, all of `def` where it holds fewer
    Vals like(uint32_t name, Vals def) const { Vals v = get(name); if (v.size() < def.size()) return def; for (size_t i = 0; i < def.size(); i++) if (std::isfinite(v[i])) def[i] = v[i]; return def; }
};
inline void Add(Vals& a, const Vals& b) { a.insert(a.end(), b.begin(), b.end()); }
inline double Clamp(double v, double lo, double hi) { return std::min(std::max(v, lo), hi); }

// constant blocks (shaders/world/inputs.hlsl); empty: the material is not of that kind
Vals TerrainConstants(const Shader& s);
Vals DetailConstants(const Shader& s, bool terrain, int layers);
Vals TwoLayerConstants(const Shader& s, bool dirt);
Vals LayeredConstants(const Shader& s, bool first0, bool first1, int count);

// The drawable's own colours: RGBA8 texels of the embedded texture whose record carries this id; white past its end. Empty: none
using Palette = std::vector<std::array<uint8_t, 3>>;
Palette DrawablePalette(const Resource& r, size_t drawable, uint64_t want);
inline uint8_t Byte(float v) { return (uint8_t)std::min(std::max(v * 255 + 0.5f, 0.0f), 255.0f); }
inline const uint8_t* Tint(const Palette& p, float entry) {                      // magenta (ffbbff) fills the slots that mean "untinted"
    static const uint8_t white[3] = {255, 255, 255}; const uint8_t* c = p[Byte(entry)].data();
    return c[0] == 0xFF && c[1] == 0xBB && c[2] == 0xFF ? white : c;
}
