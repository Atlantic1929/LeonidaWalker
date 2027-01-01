#define NOMINMAX
#include "stickers.h"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <unordered_map>

#include "atlas.h"
#include "world_view.h"

namespace garage {
static float Half(uint32_t h) {
    const uint32_t e = h >> 10 & 31, m = h & 1023; const float v = e ? ldexpf(float(m + 1024), (int)e - 25) : ldexpf((float)m, -24); return h & 0x8000 ? -v : v;
}
// A "PSIN" file of four blocks: a head; collections (name, 0, how many, how many, where: 24 bytes each); panel numbers; places (40 bytes each). "Where" holds the
// block in its lowest 20 bits and the offset in it above them
Places ReadPlaces(const std::vector<uint8_t>& d) {
    auto u = [&](size_t o) { uint32_t v; if (o + 4 > d.size()) throw std::runtime_error("short sticker places"); memcpy(&v, &d[o], 4); return v; };
    auto where = [&](size_t o) { return (size_t)(u(o) >> 20) | (size_t)u(o + 4) << 12; }; auto block = [&](size_t o) { return u(o) & 0xFFFFF; };
    if (d.size() < 0x80 || memcmp(d.data(), "PSIN", 4)) throw std::runtime_error("not a file of sticker places");
    struct Set { uint32_t name; size_t count, at; }; std::vector<Set> sets; size_t o = 0x50, next = 0;
    while (u(o + 4) == 0 && u(o + 8) == u(o + 12) && block(o + 16) == 3 && where(o + 16) == next) { sets.push_back({u(o), u(o + 8), next}); next += sets.back().count * 40; o += 24; }
    // the places follow the numbers, which end where the last place's do: the block that makes the first place's offset 0 and keeps every one in order
    const size_t numbers = o; size_t places = 0;
    for (size_t at = (numbers + 15) & ~(size_t)15; at + next <= d.size() && !places; at += 16) {
        size_t sum = 0; bool good = next > 0; for (size_t i = 0; i < next && good; i += 40) { const size_t p = at + i; good = u(p + 24) == u(p + 28) && (!u(p + 24) || (block(p + 32) == 2 && where(p + 32) == sum)); sum += u(p + 24); }
        if (good && ((numbers + sum + 15) & ~(size_t)15) == at) places = at;
    }
    if (!places) throw std::runtime_error("sticker places of another build");
    Places out;
    for (auto& s : sets) for (size_t i = 0; i < s.count; i++) {
        const size_t p = places + s.at + i * 40; Place x; x.sheet = d[p + 8]; x.scale[0] = Half(u(p + 12) & 0xFFFF); x.scale[1] = Half(u(p + 12) >> 16); x.shift[0] = Half(u(p + 16) & 0xFFFF); x.shift[1] = Half(u(p + 16) >> 16); x.turn = Half(u(p + 20) & 0xFFFF);
        const size_t n = u(p + 24), at = numbers + where(p + 32); if (n) x.panels.assign(d.begin() + at, d.begin() + at + n); out.emplace(std::pair(s.name, u(p)), std::move(x));
    }
    return out;
}

void Wear(WorldPart& p, const Worn& w) {
    const size_t n = p.pos.size() / 3; if (p.panel.size() != n || p.sheets.size() != n * 6 || p.uv.size() < n * 2 || p.tint.size() != n * 4) return;
    std::vector<float>* to[] = {&p.uv1, &p.uv2}; float k[32] = {}; bool any = false;
    for (int l = 0; l < 2; l++) if (to[l]->resize(n * 2); w.livery[l] && w.at[l]->sheet >= 1 && w.at[l]->sheet <= 4) {
        const Livery& q = *w.livery[l]; const int sheet = w.at[l]->sheet; std::bitset<256> in; for (uint8_t x : w.at[l]->panels) in.set(x);
        for (size_t v = 0; v < n; v++) if (in[p.panel[v]]) { p.tint[v * 4 + l] = 255; any = true; for (int c = 0; c < 2; c++) (*to[l])[v * 2 + c] = sheet == 1 ? p.uv[v * 2 + c] : p.sheets[v * 6 + (sheet - 2) * 2 + c]; }
        const float f[] = {(float)q.under.paint, (float)q.under.show, (float)q.under.blend, q.under.picture ? 2.0f : q.under.whole ? 1.0f : 0.0f, (float)q.over.paint, (float)q.over.show, (float)q.over.blend, q.over.picture ? 1.0f : 0.0f,
            (float)q.hidesPaint, (float)q.hidesPicture, (float)q.high, !q.picture ? 0.0f : atlas::Srgb(q.picture) ? 1.0f : 2.0f, q.under.scale, q.over.scale, q.scale, 0}; memcpy(k + l * 16, f, sizeof f);
        p.livery[l * 3] = q.under.picture; p.livery[l * 3 + 1] = q.over.picture; p.livery[l * 3 + 2] = q.picture;
    }
    p.liveried = any; if (any) memcpy(p.terrain, k, sizeof k);
}

bool Lettered(const WorldPart& on, const Plate& q, WorldPart& out) {
    if (!q.kind || !q.kind->picture || !on.hasUV) return false;
    WorldPart p = on; p.sheets.clear(); p.panel.clear(); p.uv2 = on.uv1; p.uv1 = p.uv; p.liveried = false; p.noShadow = true; p.sticker[0] = q.kind->picture; if (q.kind->relief) p.normals[0] = q.kind->relief;
    float k[32] = {}; k[12] = 3; k[15] = -1;
    if (q.style && q.kind->letters && !q.text.empty()) {
        p.sticker[1] = q.kind->letters; p.livery[0] = q.kind->lettersRelief; for (int b = 0; b < 3; b++) { k[b] = (q.style->ink >> 8 * b & 255) / 255.0f; k[4 + b] = (q.style->rim >> 8 * b & 255) / 255.0f; }
        k[3] = q.style->cells[0]; k[7] = q.style->cells[1]; k[13] = q.style->rimmed; k[14] = q.style->edge[0]; k[15] = q.style->edge[1]; memcpy(k + 16, q.style->box, 16);
        for (int c = 0; c < 8; c++) { const char x = c < (int)q.text.size() ? q.text[c] : ' '; k[20 + c] = x >= '0' && x <= '9' ? float(x - '0') : x >= 'A' && x <= 'Z' ? float(x - 'A' + 10) : x >= 'a' && x <= 'z' ? float(x - 'a' + 10) : 63.0f; }
    }
    memcpy(p.terrain, k, sizeof k); out = std::move(p); return true;
}

bool Stick(const WorldPart& on, const Sticker& s, WorldPart& out) {
    const size_t n = on.pos.size() / 3; const Place& q = *s.place; if (on.panel.size() != n || on.sheets.size() != n * 6 || on.uv.size() < n * 2 || q.sheet < 1 || q.sheet > 4) return false;
    std::bitset<256> in; for (uint8_t p : q.panels) in.set(p);
    const float a = q.turn / 57.29578f, c = cosf(a), si = sinf(a); std::unordered_map<uint32_t, uint32_t> put; std::vector<uint32_t> from, idx; std::vector<float> uv;
    auto lay = [&](uint32_t v, float* o) {
        const float* t = q.sheet == 1 ? &on.uv[v * 2] : &on.sheets[v * 6 + (q.sheet - 2) * 2]; const float x = t[0] - 0.5f + q.shift[0], y = t[1] - 0.5f + q.shift[1];
        o[0] = (c * x - si * y) * q.scale[0] + 0.5f; o[1] = (c * y + si * x) * q.scale[1] + 0.5f;
    };
    for (size_t i = 0; i + 2 < on.idx.size(); i += 3) {
        const uint32_t* t = &on.idx[i]; if (!in[on.panel[t[0]]] || !in[on.panel[t[1]]] || !in[on.panel[t[2]]]) continue;
        float w[3][2]; for (int k = 0; k < 3; k++) lay(t[k], w[k]); bool off = false; for (int k = 0; k < 2; k++) off |= std::max({w[0][k], w[1][k], w[2][k]}) <= 0 || std::min({w[0][k], w[1][k], w[2][k]}) >= 1; if (off) continue;
        for (int k = 0; k < 3; k++) { auto [it, fresh] = put.emplace(t[k], (uint32_t)from.size()); if (fresh) { from.push_back(t[k]); uv.push_back(w[k][0]); uv.push_back(w[k][1]); } idx.push_back(it->second); }
    }
    if (idx.empty()) return false;
    WorldPart p = on; p.sheets.clear(); p.panel.clear(); p.idx = std::move(idx); p.uv1 = std::move(uv);
    auto pick = [&](auto& v, size_t each) { if (v.size() < n * each) return; std::decay_t<decltype(v)> w(from.size() * each); for (size_t i = 0; i < from.size(); i++) std::copy_n(&v[from[i] * each], each, &w[i * each]); v = std::move(w); };
    pick(p.pos, 3); pick(p.nrm, 3); pick(p.uv, 2); pick(p.uv2, 2); pick(p.tangents, 4); pick(p.first, 4); pick(p.weights, 4); pick(p.tint, 4); p.tintOff.clear();
    p.liveried = false; p.sticker[0] = s.art->picture; p.sticker[1] = s.art->gloss; p.noShadow = true;
    float* k = p.terrain + (p.flow == 5 ? 20 : 0); for (int l = 0; l < 3; l++) for (int b = 0; b < 4; b++) k[l * 4 + b] = (s.art->colours[l] >> 8 * b & 255) / 255.0f;
    p.terrain[p.flow == 5 ? 62 : 12] = s.art->tinted ? 2.0f : 1.0f; if (p.flow != 5) p.terrain[13] = s.art->gloss ? 1.0f : 0.0f; else p.terrain[19] = s.art->gloss ? 1.0f : 0.0f;
    out = std::move(p); return true;
}
}
