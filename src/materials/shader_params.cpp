// The constant blocks of terrain, close-up detail and layered walls, read from a material
#include "shader_params.h"

#include <algorithm>
#include <cstring>

using namespace hash;

Vals TerrainConstants(const Shader& s) {
    auto four = [&](uint32_t n, double d) { Vals v = s.get(n); if (v.size() != 4) return Vals(4, d); for (double& x : v) if (!std::isfinite(x)) x = d; return v; };
    auto set = [](double v) { if (!std::isfinite(v)) throw NotHere("uv set"); return Clamp(trunc(v), 1, 3); };
    auto over = [](Vals v, auto f) { for (double& x : v) x = f(x); return v; };
    auto unit = [](double v) { return Clamp(v, 0, 1); }; auto pos = [](double v) { return std::max(v, 0.0); };
    const Vals uv0 = s.get(UV0_SCALE, {1, 1, 0, 0}), uv1 = s.get(UV1_SCALE, {1, 1, 0, 0});
    Vals o = over(four(VERT_TINT_AMOUNT, 0), unit);
    Add(o, over(four(VERT_TINT_INTENSITY, 1), pos)); Add(o, four(VERT_TINT_KEEPS_COLOUR, 1)); Add(o, over(four(UV_SET, 2), set));
    Add(o, over(four(TINT_AMOUNT, 0), unit)); Add(o, over(four(TINT_INTENSITY, 0), pos));
    Add(o, over(four(BLEND_SOFTNESS, 1), [](double v) { return 20 - 19 * Clamp((v - 0.2) * 1.75439, 0, 1); }));       // how soft the edges are, as a power
    Add(o, Vals(uv0.begin(), uv0.begin() + std::min<size_t>(2, uv0.size()))); Add(o, {set(s.one(LOOKUP_UV_SET, 2)), set(s.one(TINT_UV_SET, 2))});
    Add(o, four(TINT_KEEPS_COLOUR, 0)); Add(o, four(HEIGHT_OFFSET, 0)); Add(o, four(HEIGHT_SCALE, 1)); Add(o, four(NORMAL_STRENGTH, 1));
    if (uv0.size() > 2) Add(o, Vals(uv0.begin() + 2, uv0.begin() + std::min<size_t>(4, uv0.size())));
    Add(o, Vals(uv1.begin(), uv1.begin() + std::min<size_t>(4, uv1.size())));
    Add(o, {s.one(PAINT_FIRST, 1), s.one(PAINT_BY_ALPHA, 1), s.one(TINT_BY_ALPHA, 1), s.one(LOOKUP_CLAMP, 0), s.one(TINT_INSET, 0), 0}); Add(o, four(GLANCE, 0));
    const Vals place = s.get(TINT_BUMP_PLACE, {1, 1, 0, 0});
    Add(o, four(TINT_BUMP, 0)); Add(o, place.size() == 4 ? place : Vals{1, 1, 0, 0}); Add(o, {set(s.one(TINT_BUMP_UV_SET, 1)), s.one(TINT_BUMP_CLAMP, 0), 0, 0});
    Add(o, over(four(TRANSLUCENCY, 0), unit));
    Add(o, four(RAISE_BY, 0)); Add(o, four(RAISE_FROM, 0.5)); Add(o, four(RAISE_OWN, 0));
    Add(o, {s.one(RAISE, 0), 0, s.one(RAISE_FINE, 1), 0});                       // (second: has a lookup texture, PartMaker::Terrain)
    return o;
}

Vals DetailConstants(const Shader& s, bool terrain, int layers) {          // empty: no detail
    struct Row { Vals shape; double mask, number, two, turn, bright; }; std::vector<Row> rows;
    if (terrain) {
        const Vals number = s.get(TERRAIN_DETAIL_LAYER);
        for (int i = 0; i < 4; i++) rows.push_back({s.get(TERRAIN_DETAIL[i]), 1, number.size() == 4 ? number[i] : -1, 0, 0, s.one(TERRAIN_DETAIL_COLOUR[i], 0)});
    } else for (int i = 0; i < layers; i++) { auto& l = DETAIL_LAYERS[i]; rows.push_back({s.get(l[0]), s.one(l[1], -1), s.one(l[2], -1), s.one(l[3], 0), s.one(l[4], 0), s.one(l[5], 0)}); }
    Vals o(32), dull(4); bool any = false;
    auto packed = [](double v) { return (uint32_t)(uint16_t)(int16_t)std::lround(std::min(std::max(std::isfinite(v) ? v : 0.0, -1.999), 1.999) * 16384); };
    for (size_t i = 0; i < rows.size(); i++) {
        auto& [shape, mask, number, two, turn, bright] = rows[i];
        if (shape.size() != 4 || (shape[2] == 24 && shape[3] == 24 && !terrain) || !std::isfinite(shape[0] + shape[1] + shape[2] + shape[3] + bright)) continue;    // 24 x 24 tiles: "none"
        if (terrain && (number < 0 || shape[1] <= 0)) continue;
        const double a[] = {shape[1], shape[2], shape[3], bright}, b[] = {mask, number, (double)(two != 0), turn * (3.141592653589793 / 180)};
        for (int k = 0; k < 4; k++) { o[4 * i + k] = a[k]; o[16 + 4 * i + k] = b[k]; }
        const uint32_t rough = packed(s.one(DETAIL_ROUGH[i][0], 0)) << 16 | packed(s.one(DETAIL_ROUGH[i][1], 0)); dull[i] = rough;      // (two 16 bit numbers in the free place of the table)
        any |= a[0] != 0 || a[3] != 0 || rough != 0;
    }
    if (!any) return {};
    for (int i = 0; i < 4; i++) {
        auto* c = s.find(DETAIL_TABLES[i]);
        if (c && c->size == 3) Add(o, {(double)s.r.u32(c->at), (double)s.r.u32(c->at + 4), (double)s.r.u32(c->at + 8), dull[i]}); else Add(o, {(double)0xE4E4E4E4, (double)0x0055EAFF, 0, dull[i]});
    }
    return o;
}

Vals TwoLayerConstants(const Shader& s, bool dirt) {                       // empty: not such a material
    for (uint32_t n : {TWO_LAYER_set0, TWO_LAYER_set1, TWO_LAYER_setmask, TWO_LAYER_channels, TWO_LAYER_softness}) if (!s.find(n)) return {};
    Vals o; auto add = [&](uint32_t n, Vals d) { Add(o, s.like(n, d)); };
    add(TWO_LAYER_set0, {1}); add(TWO_LAYER_set1, {1}); add(TWO_LAYER_setmask, {1}); o.push_back(dirt);
    add(TWO_LAYER_scale1, {1, 1}); add(TWO_LAYER_dirtscale, {1, 1}); add(TWO_LAYER_channels, {0, 0, 1, 0}); add(TWO_LAYER_invert, {0});
    const double soft = s.like(TWO_LAYER_softness, {1})[0]; o.push_back(std::max(1e-3, soft * soft));
    add(TWO_LAYER_gain, {1}); add(TWO_LAYER_bias, {0}); add(TWO_LAYER_palette0, {1}); add(TWO_LAYER_palette1, {1}); add(TWO_LAYER_held, {0});
    // the second layer's alpha. 0: its weight is multiplied by it; 1: it has none, the first one's counts for both; 2: only what is see-through goes by it; 3: a shader without the setting
    o.push_back(!s.find(TWO_LAYER_whole) ? 3 : s.like(TWO_LAYER_whole, {0})[0] == 0 ? 0 : s.like(TWO_LAYER_alpha, {0})[0] != 0 ? 2 : 1);
    add(TWO_LAYER_dirtoffset, {0, 0}); add(TWO_LAYER_dirt, {1}); add(TWO_LAYER_dirtmix, {1}); add(TWO_LAYER_dirtmode, {0}); add(TWO_LAYER_dirtgain, {1}); add(TWO_LAYER_dirtoverlay, {0});
    Add(o, Vals(5)); return o;
}
Vals LayeredConstants(const Shader& s, bool first0, bool first1, int count) {
    Vals o; auto add = [&](uint32_t n, Vals d) { Add(o, s.like(n, d)); };
    for (auto& l : MORE_LAYERS) {
        add(l.set, {1}); add(l.setmask, {1}); add(l.scale, {1, 1}); add(l.channels, {0, 0, 1, 0}); add(l.invert, {0});
        const double soft = s.like(l.softness, {1})[0]; o.push_back(std::max(1e-3, soft * soft));
        add(l.palette, {1}); o.push_back(s.like(l.first, {1})[0] == 1);
    }
    Add(o, {(double)first0, (double)first1, (double)count, 0, 0, 0, 0, 0}); return o;
}

Palette DrawablePalette(const Resource& r, size_t drawable, uint64_t want) {
    try {
        const size_t first = r.deref(r.must(drawable + 0x10) + 0x30); if (first == None) return {};
        for (int i = 0; i < 64; i++) {
            const size_t head = r.deref(first + 8 * i), link = head == None ? None : r.deref(head + 0x30);
            if (link == None) return {};
            if (r.u64(link + 8) != want) continue;
            const size_t width = r.u16(head + 0x38), height = r.u16(head + 0x3A), pix = r.deref(head + 0x18);
            if (pix == None || !width || height != 1) return {};
            Palette p(256, {255, 255, 255});
            for (size_t k = 0, n = std::min({width, (size_t)256, (r.data.size() - pix) / 4}); k < n; k++) memcpy(p[k].data(), &r.data[pix + 4 * k], 3);
            return p;
        }
    } catch (std::exception&) {}
    return {};
}
