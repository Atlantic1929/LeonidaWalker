#include "app_common.h"

#include <d3dcompiler.h>
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <fstream>

#include "hair.h"
#include "texdict.h"
#include "ttpf.h"

namespace hair {
namespace {
constexpr const char* FOLDER = "packs/packs/base/secondary_motion/characters_secondary_motion/";
constexpr const char* MAP = "packs/packs/base/secondary_motion/characters_secondary_motion_asset_map/characters_secondary_motion_asset_map";

struct V3 { float x, y, z; };
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float Length(V3 a) { return sqrtf(Dot(a, a)); }
V3 Unit(V3 a, V3 other) { const float l = Length(a); return l > 1e-9f ? a * (1 / l) : other; }
float Clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

// The game's table of 64 places in a square, by which strands lie in their lock
const float kDisc[64][2] = {
#include "hair_disc.inc"
};

float Half(const uint8_t* p) {
    uint16_t h; memcpy(&h, p, 2); const int e = h >> 10 & 31, m = h & 1023; const float v = e == 0 ? m * 5.9604645e-8f : e == 31 ? 65504.0f : ldexpf((float)(m | 1024), e - 25); return h & 0x8000 ? -v : v;
}
uint32_t Hash(uint32_t v) { v = v * 0x2C9277B5u + 0xAC564B05u; const uint32_t w = ((v >> ((v >> 28) + 4)) ^ v) * 0x108EF2D9u; return (w >> 22) ^ w; }      // the game's
float Unit01(uint32_t h) { return (h & 0xFFFFFF) * (1.0f / 16777216); }

void Look(const Shape& m, const float* at, float* o) {        // between the four nearest texels, the picture repeating
    const float x = at[0] * m.w - 0.5f, y = at[1] * m.h - 0.5f, fx = x - floorf(x), fy = y - floorf(y); auto in = [](int v, int n) { v %= n; return v < 0 ? v + n : v; }; const int x0 = in((int)floorf(x), m.w), y0 = in((int)floorf(y), m.h), x1 = in(x0 + 1, m.w), y1 = in(y0 + 1, m.h);
    auto px = [&](int a, int b, int c) { return m.rgba[((size_t)b * m.w + a) * 4 + c] / 255.0f; }; for (int c = 0; c < 4; c++) { const float p = px(x0, y0, c) + (px(x1, y0, c) - px(x0, y0, c)) * fx, q = px(x0, y1, c) + (px(x1, y1, c) - px(x0, y1, c)) * fx; o[c] = p + (q - p) * fy; }
}
struct Grower {
    const std::vector<uint8_t>& d; size_t g = 0; uint32_t V = 0, T = 0, K = 0; size_t end;
    const uint8_t* at(size_t o, size_t n) const { if (o + n > d.size()) throw std::runtime_error("a file of strands ends early"); return d.data() + o; }
    uint32_t u32(size_t o) const { uint32_t v; memcpy(&v, at(o, 4), 4); return v; }
    uint32_t place(uint32_t field) const { const uint32_t o = u32(g + field); return o == 0 || o == 0xFFFFFFFF ? 0 : o; }
    const uint8_t* table(uint32_t field, size_t bytes) const { const uint32_t o = place(field); return o ? at(g + o, bytes) : nullptr; }

    explicit Grower(const std::vector<uint8_t>& data) : d(data), end(data.size()) {
        // the block the game gives to its shaders lies a little after one of two structures; its numbers of vertices and triangles say where
        const uint32_t a = u32(0xB0) & 0xFFFFFFF, b = u32(8) & 0xFFFFFFF; const uint32_t w = u32(0xDC), turned = w >> 16 | w << 16; if (!w) return;
        for (uint32_t c : {a + 16, b + 0x20, b + 0x30, b + 0x40, b + 0x10, b + 0x50, b + 0x60, b + 0x70}) if (c + 0x100ull < d.size() && u32(c + 0x58) == turned) { g = c; break; }
        if (g) { V = turned & 0xFFFF; T = turned >> 16; K = u32(g + 0x5C); }
    }

    struct Root { uint32_t v[3]; float b[3]; };
    void Into(Strands& out, const Tables& t, const Tables::Kind* kind, const Shape* shave, const Shape* mixed) const {
        if (!g || K < 2 || K > 255 || !V || !T) return;
        const uint32_t counts[2] = {u32(0xD0), u32(0xD4)}; if (counts[0] + (uint64_t)counts[1] > 400000) return;
        const uint8_t *tri = table(0x40, T * 6ull), *rest = table(0x44, (size_t)V * K * 8), *lens = table(0x30, V * 2ull), *dense = table(0x48, T * 4ull), *kinds = table(0x0C, V * 4ull), *turns = table(0x24, V * 4ull), *clump = table(0, V * 4ull);
        if (!tri || !rest || !lens || !dense) return;
        std::vector<V3> guide((size_t)V * K); for (size_t i = 0; i < guide.size(); i++) guide[i] = {Half(rest + i * 8), Half(rest + i * 8 + 2), Half(rest + i * 8 + 4)};
        std::vector<float> len(V); for (uint32_t i = 0; i < V; i++) len[i] = Half(lens + i * 2);
        std::vector<V3> skin(V); float sign = 0; for (uint32_t i = 0; i < T; i++) { uint16_t v[3]; memcpy(v, tri + i * 6, 6); if (v[0] >= V || v[1] >= V || v[2] >= V) continue; const V3 c = Cross(guide[(size_t)v[1] * K] - guide[(size_t)v[0] * K], guide[(size_t)v[2] * K] - guide[(size_t)v[0] * K]); for (int k = 0; k < 3; k++) { skin[v[k]] = skin[v[k]] + c; sign += Dot(c, guide[(size_t)v[k] * K + 1] - guide[(size_t)v[k] * K]); } }
        for (V3& c : skin) c = Unit(c, {0, 0, 1}) * (sign < 0 ? -1.0f : 1.0f);
        const uint32_t flags = u32(g + 0x50), seeds[3] = {u32(g + 0x78), u32(g + 0x7C), u32(g + 0x80)};
        // the curl: a path beside the strand's middle line, given at places along it
        std::vector<std::array<float, 3>> curl; if (const uint32_t o = place(0x20)) {
            const uint8_t* p = at(g + o, 12); const float low[2] = {Half(p), Half(p + 2)}, high[2] = {Half(p + 4), Half(p + 6)};
            for (size_t i = 0; i < 256 && g + o + 12 + i * 4 <= d.size(); i++) { const uint32_t w = u32(g + o + 8 + i * 4); const float f = (w >> 20) / 4095.0f; if (i && f <= curl.back()[2]) break; curl.push_back({low[0] + (high[0] - low[0]) * (w & 1023) / 1023, low[1] + (high[1] - low[1]) * (w >> 10 & 1023) / 1023, f}); }
            if (curl.size() < 2 || curl.back()[2] < 0.99f) curl.clear();
            for (auto& c : curl) { const float r = sqrtf(c[0] * c[0] + c[1] * c[1]); const float k = r > 0.0008f ? (r - 0.0008f) / r : 0; c[0] *= k; c[1] *= k; if (!(r < 1)) { curl.clear(); break; } }
        }
        const uint8_t* uv = shave || mixed ? table(0x08, V * 4ull) : nullptr; const float low = Half(at(0xEC, 2)), high = Half(at(0xEE, 2));      // where the vertices are on the maps; the lengths a map's black and white stand for
        const float own = Half(at(0xF0, 2)); const uint8_t* taper = at(0x110, 16), *lock = at(g + 0x90, 16); const float lockLength = flags & 64 ? Half(at(g + 0x70, 2)) : 0;
        std::vector<V3> path(K), way, U; std::vector<float> arc(K);
        for (int cls = 0; cls < 2; cls++) if (counts[cls]) {
            float wild[6]; for (int i = 0; i < 6; i++) wild[i] = Half(at((cls ? 0x104 : 0xF8) + i * 2, 2));      // slant at the root; where the rest begins; frizz: how far; curl: how far; how often each
            float vary[3][2]; for (int i = 0; i < 3; i++) for (int k = 0; k < 2; k++) vary[i][k] = Half(at(g + 0x60 + i * 4 + k * 2, 2));
            auto shorten = [](float l, const float (&how)[2], float chance) { const float k = chance * how[1] + 1 - how[1]; return l + (l * k - l) * how[0]; };
            // points on a strand: enough for the guide's bends, the curl and the waves
            float longest = 0; for (float l : len) longest = std::max(longest, l);
            uint32_t n = std::max<uint32_t>(K, 4); if (!curl.empty()) n = std::max<uint32_t>(n, std::min<uint32_t>((uint32_t)curl.size(), 72));
            if (wild[3] > 0) n = std::max<uint32_t>(n, (uint32_t)std::min(48.0f, wild[5] * longest * 8 + 2)); if (wild[2] > 0) n = std::max<uint32_t>(n, (uint32_t)std::min(40.0f, wild[4] * longest * 8 + 2));
            n = std::min<uint32_t>(n, std::max<uint32_t>(4, (uint32_t)(1600000 / std::max(1u, counts[cls])))); n = std::clamp<uint32_t>(n, 4, 80);
            double sum = 0; auto weight = [&](uint32_t i) { if (!cls || !clump) return 1.0f; uint16_t v[3]; memcpy(v, tri + i * 6, 6); float w = 0; for (int k = 0; k < 3; k++) w += v[k] < V ? clump[v[k] * 4] / 765.0f : 0; return w; };
            for (uint32_t i = 0; i < T; i++) sum += dense[i * 4 + cls] * weight(i); if (sum <= 0) continue;
            const double scale = counts[cls] / sum; double due = 0; Strands::Group group{(uint32_t)out.points.size(), 0, n}; way.resize(n); U.resize(n);
            for (uint32_t i = 0; i < T; i++) {
                uint16_t v[3]; memcpy(v, tri + i * 6, 6); if (v[0] >= V || v[1] >= V || v[2] >= V) continue; const uint32_t locks = std::max<uint32_t>(1, dense[i * 4 + 2]);
                for (due += dense[i * 4 + cls] * weight(i) * scale; due >= 0.5; due -= 1) {
                    const uint32_t me = Hash(group.strands * 31 + seeds[1] * 0x8A30D + cls * 77777u + 1), which = cls ? me % locks : 0, lockSeed = Hash(which * 37 + i * 0x559 + seeds[2] * 0xA0C39);
                    uint32_t r = cls ? lockSeed : Hash(me + 11); const float r1 = sqrtf(Unit01(r)), r2 = Unit01(Hash(r + 5)); const float b[3] = {1 - r1, (1 - r2) * r1, r2 * r1};
                    auto mix = [&](const uint8_t* t, int k) { return t ? (t[v[0] * 4 + k] * b[0] + t[v[1] * 4 + k] * b[1] + t[v[2] * 4 + k] * b[2]) : 0.0f; };
                    float L = len[v[0]] * b[0] + len[v[1]] * b[1] + len[v[2]] * b[2];
                    if (cls) { L = shorten(L, vary[1], Unit01(Hash(lockSeed + 3))); L = shorten(L, vary[2], Unit01(Hash(me + 7))); } else L = shorten(L, vary[0], Unit01(Hash(me + 3)));
                    group.strands++; const V3 up = Unit(skin[v[0]] * b[0] + skin[v[1]] * b[1] + skin[v[2]] * b[2], {0, 0, 1}); auto ub = [](float x) { return (uint32_t)(x * 127 + 128); }; const uint32_t away = ub(up.x) | ub(up.y) << 8 | ub(up.z) << 16;
                    for (uint32_t k = 0; k < K; k++) { path[k] = guide[(size_t)v[0] * K + k] * b[0] + guide[(size_t)v[1] * K + k] * b[1] + guide[(size_t)v[2] * K + k] * b[2]; arc[k] = k ? arc[k - 1] + Length(path[k] - path[k - 1]) : 0; }
                    float place[2] = {}; if (uv) for (int q = 0; q < 3; q++) for (int c = 0; c < 2; c++) place[c] += Half(uv + v[q] * 4 + c * 2) * b[q];
                    if (uv && shave) { float c[4]; Look(*shave, place, c); L = std::min(L, low + (high - low) * c[1]); }
                    L = std::clamp(L, 0.0f, arc[K - 1]);
                    // along the guide, with a frame that is carried from the root without turning
                    uint32_t k = 0; V3 T0{}; const float step = L / (n - 1);
                    for (uint32_t j = 0; j < n; j++) {
                        const float s = step * j; while (k + 2 < K && arc[k + 1] < s) k++; const float f = arc[k + 1] > arc[k] ? Clamp01((s - arc[k]) / (arc[k + 1] - arc[k])) : 0; way[j] = path[k] + (path[k + 1] - path[k]) * f;
                    }
                    std::vector<V3>& c = way; const V3 edge = guide[(size_t)v[1] * K] - guide[(size_t)v[0] * K];
                    for (uint32_t j = 0; j < n; j++) {
                        const V3 t = Unit(c[std::min(j + 1, n - 1)] - c[j ? j - 1 : 0], T0);
                        if (!j) { V3 e = edge - t * Dot(edge, t); U[0] = Unit(e, Unit(Cross(t, {0.3f, 0.5f, 0.81f}), {1, 0, 0})); } else { V3 e = U[j - 1] - t * Dot(U[j - 1], t); U[j] = Unit(e, U[j - 1]); }
                        T0 = t;
                    }
                    const float R = cls ? mix(clump, 1) * 0.001f : 0; const float* seat = kDisc[Hash(me + 13) & 63]; const float* slant = kDisc[Hash(me + 17) & 63]; const float jitter[2] = {Unit01(Hash(me + 19)) * 0.12f - 0.06f, Unit01(Hash(me + 23)) * 0.12f - 0.06f};
                    const float chance = Unit01(Hash(me + 29)) * 255; uint32_t kindOf = 0; if (kinds) for (int q = 0; q < 3; q++) kindOf += chance >= mix(kinds, q); if (uv && mixed) { float c[4]; Look(*mixed, place, c); const float all = c[0] + c[1] + c[2] + c[3] + 1.2e-7f, at01 = chance / 255 * all; kindOf = (at01 >= c[0]) + (at01 >= c[0] + c[1]) + (at01 >= c[0] + c[1] + c[2]); } kindOf = std::min(kindOf, 3u);
                    const Tables::Material* m = kind && kind->material[kindOf] < t.materials.size() ? &t.materials[kind->material[kindOf]] : nullptr;
                    // which way the curl begins, and how it is turned on the way
                    float begin = 0; bool flip = false; const uint32_t mode = flags & 7; if (mode == 3) { const float* w = kDisc[Hash(lockSeed + seeds[0] + 1) & 63]; begin = atan2f(w[1], w[0]); flip = Hash(lockSeed + 31) & 1; } else if (mode == 2) { const float* w = kDisc[Hash(me + seeds[0] + 1) & 63]; begin = atan2f(w[1], w[0]); flip = Hash(me + 31) & 1; } else if (mode != 1) flip = Hash((cls ? lockSeed : me) + 31) & 1;
                    const float phase = Unit01(Hash(me + 37)); size_t q = 0;
                    for (uint32_t j = 0; j < n; j++) {
                        const float s = step * j, f = (float)j / (n - 1); const V3 t = Unit(c[std::min(j + 1, n - 1)] - c[j ? j - 1 : 0], {0, 0, 1}), B = Cross(t, U[j]); float x = 0, y = 0;
                        if (R > 0) { const float a = Clamp01(s / std::max(lockLength > 0 ? lockLength : L, 1e-6f)) * 15; const int i0 = std::min(14, (int)a); const float w = 1 - (lock[i0] + (lock[i0 + 1] - lock[i0]) * (a - i0)) / 255; x += (seat[0] + jitter[0]) * R * w; y += (seat[1] + jitter[1]) * R * w; }
                        x += slant[0] * wild[0] * s; y += slant[1] * wild[0] * s;
                        const float on = wild[1] > 0 ? Clamp01(2 * s / wild[1] - 1) : 1;
                        if (wild[2] > 0 && wild[4] > 0) { const float a = 4 * s * wild[4]; const uint32_t i0 = (uint32_t)a; const float* p0 = kDisc[Hash(me * 31 + i0) & 63]; const float* p1 = kDisc[Hash(me * 31 + i0 + 1) & 63]; const float w = a - i0; x += on * wild[2] * (p0[0] + (p1[0] - p0[0]) * w); y += on * wild[2] * (p0[1] + (p1[1] - p0[1]) * w); }
                        if (wild[3] > 0 && wild[5] > 0) { const float a = (s * wild[5] + phase) * 6.2831853f; x += on * wild[3] * sinf(a); y += on * wild[3] * cosf(a); }
                        if (!curl.empty()) {
                            while (q + 2 < curl.size() && curl[q + 1][2] < f) q++; const float w = Clamp01((f - curl[q][2]) / std::max(1e-6f, curl[q + 1][2] - curl[q][2])); const float cx = curl[q][0] + (curl[q + 1][0] - curl[q][0]) * w, cy = (curl[q][1] + (curl[q + 1][1] - curl[q][1]) * w) * (flip ? -1.0f : 1.0f);
                            float turn = begin; if (turns) { const float a = f * 3; const int i0 = std::min(2, (int)a); turn += ((mix(turns, i0) + (mix(turns, i0 + 1) - mix(turns, i0)) * (a - i0)) / 255) * 6.2831853f - 3.1415927f; }
                            const float co = cosf(turn), si = sinf(turn); x += cx * co - cy * si; y += cx * si + cy * co;
                        }
                        const V3 p = c[j] + U[j] * x + B * y; const float a = f * 15; const int i0 = std::min(14, (int)a); const uint8_t* thick = own > 0 || !m ? taper : m->thick; const float shape = own > 0 || m ? (thick[i0] + (thick[i0 + 1] - thick[i0]) * (a - i0)) / 255 : 1;
                        const float wide = L > 1e-4f ? (own > 0 ? own : m ? m->thickness : 0.00025f) * shape : 0;
                        Point o{}; o.p[0] = p.x; o.p[1] = p.y; o.p[2] = p.z; o.up = away; o.what = std::min<uint32_t>(65535, (uint32_t)(wide * 5e7f)) | (uint32_t)(f * 255) << 16 | kindOf << 24 | (me >> 9 & 63) << 26; out.points.push_back(o);
                    }
                }
            }
            if (group.strands) out.groups.push_back(group);
        }
    }
};

// How much hair lies around each point, in which directions: one number for all sides and one direction of the light (a byte each)
void Shade(Strands& s) {
    V3 lo{FLT_MAX, FLT_MAX, FLT_MAX}, hi{-FLT_MAX, -FLT_MAX, -FLT_MAX}; for (auto& p : s.points) { lo = {std::min(lo.x, p.p[0]), std::min(lo.y, p.p[1]), std::min(lo.z, p.p[2])}; hi = {std::max(hi.x, p.p[0]), std::max(hi.y, p.p[1]), std::max(hi.z, p.p[2])}; }
    const V3 size = hi - lo; const float cell = std::max(0.004f, std::max({size.x, size.y, size.z}) / 110); const int N[3] = {(int)(size.x / cell) + 3, (int)(size.y / cell) + 3, (int)(size.z / cell) + 3};
    s.centre[0] = (lo.x + hi.x) / 2; s.centre[1] = (lo.y + hi.y) / 2; s.centre[2] = (lo.z + hi.z) / 2;
    std::vector<float> fill((size_t)N[0] * N[1] * N[2]); auto index = [&](int x, int y, int z) { return ((size_t)z * N[1] + y) * N[0] + x; };
    auto cellOf = [&](const float* p, int* c) { c[0] = (int)((p[0] - lo.x) / cell) + 1; c[1] = (int)((p[1] - lo.y) / cell) + 1; c[2] = (int)((p[2] - lo.z) / cell) + 1; };
    for (auto& g : s.groups) for (uint32_t i = 0; i < g.strands; i++) for (uint32_t j = 1; j < g.points; j++) { const Point &a = s.points[g.first + (size_t)i * g.points + j - 1], &b = s.points[g.first + (size_t)i * g.points + j]; int c[3]; cellOf(b.p, c); fill[index(c[0], c[1], c[2])] += Length({b.p[0] - a.p[0], b.p[1] - a.p[1], b.p[2] - a.p[2]}) * (b.what & 0xFFFF) * 2e-8f; }
    for (float& f : fill) f = f / (cell * cell) * 0.7f;       // what a cell keeps of the light that crosses it
    std::vector<V3> ways; for (int i = 0; i < 26; i++) { const float z = 1 - (2 * i + 1) / 26.0f, r = sqrtf(1 - z * z), a = i * 2.3999632f; ways.push_back({r * cosf(a), r * sinf(a), z}); }
    std::vector<uint32_t> light(fill.size()); std::vector<std::array<int, 3>> steps; for (const V3& w : ways) for (int k = 1; k < 18; k++) steps.push_back({(int)lroundf(w.x * k), (int)lroundf(w.y * k), (int)lroundf(w.z * k)});
    for (int z = 0; z < N[2]; z++) for (int y = 0; y < N[1]; y++) for (int x = 0; x < N[0]; x++) if (fill[index(x, y, z)] > 0) {
        float all = 0; V3 to{};
        for (size_t way = 0; way < ways.size(); way++) { const V3& w = ways[way]; const auto* step = &steps[way * 17]; float through = fill[index(x, y, z)] * 0.5f; for (int k = 1; k < 18; k++) { const int a = x + step[k - 1][0], b = y + step[k - 1][1], c = z + step[k - 1][2]; if (a < 0 || b < 0 || c < 0 || a >= N[0] || b >= N[1] || c >= N[2]) break; through += fill[index(a, b, c)]; } const float open = expf(-through); all += open; to = to + w * open; }
        all /= ways.size(); to = to * (3.0f / ways.size()); auto byte = [](float v) { return (uint32_t)std::clamp(v * 127 + 128, 0.0f, 255.0f); }; light[index(x, y, z)] = (uint32_t)(all * 255) | byte(to.x) << 8 | byte(to.y) << 16 | byte(to.z) << 24;
    }
    for (auto& p : s.points) { int c[3]; cellOf(p.p, c); p.light = light[index(c[0], c[1], c[2])]; if (!p.light) p.light = 0x808080FF; }
}

const char* kShader = R"(
cbuffer A : register(b0) { row_major float4x4 m; float4 eye, key; float height, lit; uint first, points; float4 colour[64]; float4 shine[64]; };
struct P { float3 p; uint what; uint light; uint up; };
StructuredBuffer<P> strands : register(t0);
Texture3D<float4> Along : register(t1); Texture3D<float4> Around : register(t2); Texture2D<float4> Through : register(t3); Texture3D<float> Seen : register(t4); SamplerState Edge : register(s0);
struct VO { float4 p : SV_POSITION; float3 w : WORLD; float3 t : TANGENT; float cover : COVER; float along : ALONG; float side : SIDE; nointerpolation uint what : WHAT; nointerpolation float3 up : UP; float4 light : LIGHT; };
VO vs(uint v : SV_VertexID, uint i : SV_InstanceID) {
    static const uint2 corner[6] = {uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(0, 1), uint2(1, 0), uint2(1, 1)};
    const uint at = first + i * points, j = v / 6 + corner[v % 6].y; const float side = corner[v % 6].x - 0.5; const P a = strands[at + j];
    const float3 t = normalize(strands[at + min(j + 1, points - 1)].p - strands[at + (j ? j - 1 : 0)].p + 1e-9);
    const float3 to = eye.xyz - a.p; const float3 across = normalize(cross(t, to) + 1e-9); float wide = (a.what & 0xFFFF) * 2e-8; const float least = length(to) * height;
    VO o; o.cover = saturate(wide / least); wide = max(wide, least); o.w = a.p + across * side * wide; o.p = mul(float4(o.w, 1), m); o.t = t; o.along = (a.what >> 16 & 255) / 255.0; o.side = side * 2; o.what = strands[at].what; o.up = normalize((float3(a.up & 255, a.up >> 8 & 255, a.up >> 16 & 255) - 128) / 127);
    o.light = float4(a.light & 255, a.light >> 8 & 255, a.light >> 16 & 255, a.light >> 24) / 255.0; return o;
}
// The game's light on hair (TL_PS_PBR_MATERIAL_HAIR): Chiang's model. Light goes four ways: off the strand, through it, through it with one turn
// inside, and with more. Its tables have how each spreads along the strand (Along) and around it (Around). s: roughness, how clear.
// Returns the light sent to the eye for light of 1 a square metre.
float3 Strand(float3 c, float2 s, float3 n, float3 t, float3 up, float3 v, float3 l) {
    const float r = s.x, k = 0.5 + 0.0266667 * floor(7.5 * s.y + 0.5), tl = dot(t, l), tv = dot(t, v), cl = sqrt(saturate(1 - tl * tl)); const float3 b = normalize(cross(t, n) + 1e-6);
    const float2 vp = float2(dot(n, v), dot(b, v)), lp = float2(dot(n, l), dot(b, l)); const float around = clamp(dot(lp, vp) * rsqrt(max(dot(lp, lp) * dot(vp, vp), 1.2e-7)), -1, 1);
    const float4 f = Through.SampleLevel(Edge, float2(tv * tv, 0.5), 0); const float off = f.x; const float3 g = log2(max(c, 1e-7)), into = exp2(-0.0478501 * f.w * g * g);
    const float3 a1 = (1 - off) * (1 - off) * into, a2 = off * into * a1, a3 = off * into * a2 / max(1e-4, 1 - off * into), ka = k * a1;
    const float r1 = 0.25 + 0.5 * r, r2 = 0.25 + 0.5 * r1; const float2 at = float2(tl, tv) * 0.5 + 0.5;       // wider for light that met other strands before
    const float4 m0 = Along.SampleLevel(Edge, float3(at, r), 0), m1 = Along.SampleLevel(Edge, float3(at, r1), 0), m2 = Along.SampleLevel(Edge, float3(at, r2), 0);
    const float x = saturate(tv * tv * abs(tv)), y = 0.484127 * (around * 0.5 + 0.5), z = clamp(vp.y * rsqrt(max(1 - tv * tv, 1.2e-7)), -1, 1) * 0.5 + 0.5, q = 0.15915494;
    float3 w = Around.SampleLevel(Edge, float3(x, y + 0.515873, z), 0).xyz, e = Around.SampleLevel(Edge, float3(x, y, z), 0).xyz;
    w.x += 0.333 * (0.31831 * cl - w.x); w.z += 0.25 * (cl - w.z); e = lerp(e, w, float3(0.333, 0.333, 0.25));
    const float3 once = a1 * m0.y * e.y + a2 * m0.z * e.z + a3 * m0.w * q, twice = off * m1.x * w.x + a1 * m1.y * w.y + a2 * m1.z * w.z + a3 * m1.w * q, more = q * (off * m2.x + a1 * m2.y + a2 * m2.z + a3 * m2.w + ka * ka * cl);
    const float3 seen = float3(Seen.SampleLevel(Edge, float3(c.r, k, r), 0), Seen.SampleLevel(Edge, float3(c.g, k, r), 0), Seen.SampleLevel(Edge, float3(c.b, k, r), 0));
    const float side = saturate(dot(up, l)) * saturate(around + 1); return ((once + ka * twice + ka * ka * more) * seen + off * m0.x * e.x) * side * (1.5 - 0.5 * side);
}
float3 Sky(float up) { return lerp(float3(0.16, 0.15, 0.15), float3(0.42, 0.46, 0.54), 0.5 + 0.5 * up); }
struct PO { float4 c : SV_TARGET0; uint cover : SV_Coverage; };
PO ps(VO i) {
    const uint2 px = uint2(i.p.xy); const uint h = (px.x * 1973 + px.y * 9277 + (i.what >> 26) * 26699) * 2654435761u; const float chance = (h >> 8 & 1023) / 1024.0;
    const uint n = min(4, (uint)(i.cover * 4 + chance)); if (!n) discard; const uint turn = h >> 20 & 3; uint bits = (1u << n) - 1; bits = (bits << turn | bits >> (4 - turn)) & 15;
    const uint kind = i.what >> 24 & 3; const float x = i.along * 15; const uint k = min(14, (uint)x) + kind * 16; const float3 c = lerp(colour[k].rgb, colour[k + 1].rgb, saturate(x - (k & 15))); const float2 s = lerp(shine[k].xy, shine[k + 1].xy, saturate(x - (k & 15)));
    const float3 t = normalize(i.t), v = normalize(eye.xyz - i.w), l = key.xyz, front = normalize(v - t * dot(t, v) + 1e-6), across = normalize(cross(t, v) + 1e-6), nn = normalize(across * i.side + front * sqrt(saturate(1 - i.side * i.side)));
    const float3 open = i.light.yzw * 2 - 1; const float sky = i.light.x, sun = saturate(sky + dot(open, l) * 0.9), shadow = sun * sun * (3 - 2 * sun);
    float3 r = Strand(c, s, nn, t, normalize(i.up), v, l) * float3(1.0, 0.97, 0.92) * (1.25 * 3.14159265) * shadow;
    // light from all around, as the game takes it, with this studio's sky
    const float tv = dot(t, v), off = Through.SampleLevel(Edge, float2(tv * tv, 0.5), 0).x, a = s.x * s.x, near = sqrt(0.5333 * sky), nv = saturate(dot(nn, v)); const float4 e = s.x * float4(-1, -0.0275, -0.572, 0.022) + float4(1, 0.0425, 1.04, -0.04); const float2 ab = float2(-1.04, 1.04) * (min(e.x * e.x, exp2(-9.28 * nv)) * e.x + e.y) + e.zw;
    const float shiny = (0.046461 * ab.x + ab.y) * saturate(lerp(0.55 + 0.65 * a, 1.4 + 0.16 * a, a) * (0.3 + 1.4 * near)), much = (0.31831 + 0.68169 * exp2(-7.21348 * (1 - s.x) * (1 - 0.5 * (1 - off + sqrt(saturate(1 - tv * tv)))))) * (0.195 + 0.91 * near);
    r += c * Sky(normalize(open + i.up * 0.5 + 1e-4).z) * much * (1 - shiny) + Sky(reflect(-v, nn).z) * shiny * sky;
    r = lerp(r, float3(1, 0.6, 0.15), lit * 0.25); r = r * 1.15 / (1 + 0.3 * max(r.r, max(r.g, r.b)));
    PO o; o.c = float4(r <= 0.0031308 ? r * 12.92 : 1.055 * pow(max(r, 1e-6), 1 / 2.4) - 0.055, 1); o.cover = bits; return o;
}
)";
struct Constants { float m[4][4], eye[4], key[4]; float height, lit; uint32_t first, points; float colour[64][4], shine[64][4]; };
ID3D11VertexShader* vs = nullptr; ID3D11PixelShader* ps = nullptr; ID3D11Buffer* constants = nullptr; bool made = false; ID3D11ShaderResourceView* light[4] = {}; ID3D11SamplerState* edge = nullptr;
template <class T> void Drop(T*& p) { if (p) { p->Release(); p = nullptr; } }
float Linear(float v) { return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); }
}

void Tables::Read(const std::wstring& file) {
    std::ifstream f(file.c_str(), std::ios::binary); std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {}); if (d.size() < 24 || memcmp(d.data(), "LWH2", 4)) throw std::runtime_error("data/hair.bin is missing");
    uint32_t n[5]; memcpy(n, &d[4], 20); if (24 + n[4] * 16ull + n[0] * 52ull + n[1] * 16ull + n[2] * 56ull + n[3] * 16ull > d.size()) throw std::runtime_error("data/hair.bin is damaged"); const uint8_t* p = &d[24];
    for (uint32_t i = 0; i < n[0]; i++, p += 52) { Colour c; memcpy(&c.name, p, 4); memcpy(c.ramp, p + 4, 48); colours.push_back(c); }
    for (uint32_t i = 0; i < n[1]; i++, p += 16) { Preset c{}; memcpy(&c.name, p, 4); memcpy(c.colour, p + 4, 8); memcpy(&c.average, p + 12, 2); presetAt.emplace(c.name, i); presets.push_back(c); }
    for (uint32_t i = 0; i < n[2]; i++, p += 56) { Material c; memcpy(&c.name, p, 4); memcpy(&c.thickness, p + 4, 4); memcpy(c.thick, p + 8, 16); memcpy(c.rough, p + 24, 16); memcpy(c.clear, p + 40, 16); materials.push_back(c); }
    for (uint32_t i = 0; i < n[3]; i++, p += 16) { Kind c{}; memcpy(&c.name, p, 4); memcpy(c.material, p + 4, 8); c.fresnel = p[12]; kindAt.emplace(c.name, i); kinds.push_back(c); }
    for (uint32_t i = 0; i < n[4]; i++, p += 16) { Map c; memcpy(&c.name, p, 4); memcpy(&c.what, p + 4, 4); memcpy(&c.texture, p + 8, 8); mapAt.emplace(c.name, i); maps.push_back(c); }
    const uint8_t* end = d.data() + d.size(); auto word = [&](std::string& o) { const uint8_t* e = std::find(p, end, (uint8_t)0); o.assign(p, e); p = e == end ? e : e + 1; }; for (auto& c : presets) word(c.label); for (auto& c : maps) word(c.label);
}

struct Table { uint64_t id; int w, h, d, bytes; }; constexpr Table kLight[4] = {{0xa08990fd0ae2b38e, 32, 32, 32, 8}, {0x325a463e5738bef9, 32, 64, 32, 8}, {0xe928838e4c2cb253, 256, 2, 1, 8}, {0xfd954c597b21d41c, 256, 32, 8, 2}};
void Files::Read(rpf9::Archives& a, const std::wstring& file, const std::wstring& game) {
    const auto pack = ttpf::Archive::Open(game + L"\\data\\ttdb\\graphics\\ttdb_graphics.ttpf");
    for (int i = 0; i < 4; i++) {
        const Table& t = kLight[i]; const ttpf::Texture* x = nullptr; for (auto& y : pack->textures) if (y.hash == t.id) x = &y; if (!x || x->width != t.w || x->height != t.h || x->dxgi != (t.bytes == 8 ? 10 : 54)) throw std::runtime_error("the game's tables of light on hair are not where they were");
        const auto raw = pack->ReadVirtual((uint64_t)x->vpage << 12, i == 1 ? 524288 : i == 2 ? 32768 : 262144); light[i] = texdict::Rows(raw.data(), raw.size(), t.w, t.h, t.d, t.bytes, t.d > 1);
    }
    tables.Read(file); const auto d = a.Read(MAP); auto u64 = [&](size_t o) { uint64_t v; memcpy(&v, &d[o], 8); return v; };
    for (size_t i = 0; i + 32 <= d.size(); i += 8) {
        const uint64_t k = u64(i), to = u64(i + 24); if (!k || u64(i + 8) || u64(i + 16) || to >> 28 != 5) continue; const size_t o = to & 0xFFFFFFF; if (o + 4 > d.size()) continue;
        uint32_t n; memcpy(&n, &d[o], 4); if (!n || n % 8 || n >= 400 || o + 4 + n > d.size()) continue; std::vector<uint64_t> v(n / 8); memcpy(v.data(), &d[o + 4], n); of_.emplace(k, std::move(v));
    }
    try { pictures_ = ttpf::Archive::Open(game + L"\\data\\ttdb\\peds\\peds_loose.ttpf"); } catch (...) {}         // without it no shaved patterns
    if (of_.empty()) throw std::runtime_error("the list of the strands' files is of another kind");
}

std::shared_ptr<Shape> Files::ShapeOf(uint32_t name) const {
    auto i = tables.mapAt.find(name); if (i == tables.mapAt.end() || !pictures_) return nullptr; std::lock_guard<std::mutex> l(mutex_); auto [it, fresh] = shapes_.try_emplace(name); if (!fresh) return it->second;
    for (auto& t : pictures_->textures) if (t.hash == tables.maps[i->second].texture) try { auto d = pictures_->Thumbnail(t, 512); if (d.rgba.size() == (size_t)d.width * d.height * 4 && d.width) it->second = std::make_shared<Shape>(Shape{d.width, d.height, std::move(d.rgba)}); } catch (...) {}
    return it->second;
}
std::shared_ptr<Strands> Files::Grow(rpf9::Archives& a, uint64_t model, uint32_t gloss, uint32_t shave, uint32_t mix) const {
    const auto lengths = ShapeOf(shave), mixed = ShapeOf(mix);
    auto s = std::make_shared<Strands>(); auto it = of_.find(model); if (it == of_.end()) return s; std::string bad;
    for (uint64_t h : it->second) {
        char name[20]; char* c = name; *c++ = '#'; for (int i = 0; i < 8; i++) c += snprintf(c, 3, "%02x", (unsigned)(h >> 8 * i & 255));
        try {
            const auto d = a.Read(std::string(FOLDER) + name); const Grower g(d); uint32_t suits = gloss;
            if (!tables.kindAt.count(suits)) {        // most kits name none: one that fits what the file says of its level of detail
                uint32_t lod = 0; if (d.size() > 0xD0) memcpy(&lod, &d[0xCC], 4); static const std::pair<const char*, const char*> fit[] = {{"Groom_Buzz_Main", "Buzz_MidGloss_000"}, {"Groom_Short_Main", "Short_MidGloss_000"}, {"Groom_Short_Details", "Short_MidGloss_000"}, {"Beard", "Beard_MidGloss_000"}, {"Beard_Stubble", "Beard_MidGloss_000"}, {"Beard_Short", "Beard_MidGloss_000"}, {"Beard_Mid", "Beard_MidGloss_000"}, {"Lashes", "Eyelashes_MidGloss_000"}, {"Brows", "Eyebrows_MidGloss_000"}};
                suits = rpf9::Joaat("Long_MidGloss_000"); for (auto& f : fit) if (rpf9::Joaat(f.first) == lod) suits = rpf9::Joaat(f.second);
            }
            auto k = tables.kindAt.find(suits); if (k != tables.kindAt.end() && !s->kind) s->kind = suits; g.Into(*s, tables, k == tables.kindAt.end() ? nullptr : &tables.kinds[k->second], lengths.get(), mixed.get());
        } catch (std::exception& e) { bad = e.what(); }
    }
    if (s->points.empty()) { if (!bad.empty()) throw std::runtime_error(bad); return s; }
    if (getenv("TTPF_HAIR")) if (FILE* f = fopen(getenv("TTPF_HAIR"), "a")) { for (auto& g : s->groups) fprintf(f, "%016llx %u x %u\n", (unsigned long long)model, g.strands, g.points); fclose(f); }
    for (auto& g : s->groups) s->count += g.strands; Shade(*s); return s;
}

void Strands::Press(const std::vector<Shell>& hats, uint64_t name) {
    if (name == under) return; under = name; pressed.clear(); Drop(view); Drop(buffer); if (hats.empty()) return;
    V3 lo{FLT_MAX, FLT_MAX, FLT_MAX}, hi{-FLT_MAX, -FLT_MAX, -FLT_MAX}; for (auto& s : hats) for (size_t i = 0; i + 2 < s.pos->size(); i += 3) { const float* p = &(*s.pos)[i]; lo = {std::min(lo.x, p[0]), std::min(lo.y, p[1]), std::min(lo.z, p[2])}; hi = {std::max(hi.x, p[0]), std::max(hi.y, p[1]), std::max(hi.z, p[2])}; }
    if (!(hi.z > lo.z)) return; const V3 mid{(lo.x + hi.x) / 2, std::max(centre[1], (lo.y + hi.y) / 2), lo.z + 0.02f}; constexpr int A = 180, B = 60; std::vector<float> reach(A * B, FLT_MAX);       // how far the hat is from the middle, by direction
    auto at = [&](V3 d, float r) { const int a = (int)((atan2f(d.y, d.x) / 6.2831853f + 0.5f) * A) % A, b = std::clamp((int)(asinf(std::clamp(d.z / r, -1.0f, 1.0f)) / 1.5707963f * B), -1, B - 1); return b < 0 || d.z < 0 ? -1 : b * A + a; };
    for (auto& s : hats) for (size_t i = 0; i + 2 < s.idx->size(); i += 3) {
        V3 v[3]; for (int k = 0; k < 3; k++) { const float* p = &(*s.pos)[(*s.idx)[i + k] * 3ull]; v[k] = V3{p[0], p[1], p[2]} - mid; }
        const int n = std::clamp((int)(std::max(Length(v[1] - v[0]), Length(v[2] - v[0])) / 0.0025f) + 1, 1, 60); for (int a = 0; a <= n; a++) for (int b = 0; a + b <= n; b++) { const V3 p = v[0] + (v[1] - v[0]) * ((float)a / n) + (v[2] - v[0]) * ((float)b / n); const float r = Length(p); if (const int k = r > 0.02f ? at(p, r) : -1; k >= 0) reach[k] = std::min(reach[k], r); }
    }
    // directions no point of the hat fell in take their neighbours' (near the top they are narrow)
    for (int pass = 0; pass < 8; pass++) { const auto was = reach; for (int b = 0; b < B; b++) for (int a = 0; a < A; a++) if (was[b * A + a] == FLT_MAX) { float r = FLT_MAX; const int wide = b > B - 8 ? 12 : 1; for (int y = std::max(0, b - 1); y <= std::min(B - 1, b + 1); y++) for (int x = -wide; x <= wide; x++) r = std::min(r, was[y * A + (a + x + A) % A]); reach[b * A + a] = r; } }
    pressed = points; for (auto& p : pressed) { const V3 d = V3{p.p[0], p.p[1], p.p[2]} - mid; const float r = Length(d); const int k = r > 0.01f ? at(d, r) : -1; if (k < 0 || reach[k] > 0.3f || r < reach[k] - 0.004f) continue; const float to = std::max(0.02f, reach[k] - 0.004f - (p.what >> 26) * 0.0001f) / r; p.p[0] = mid.x + d.x * to; p.p[1] = mid.y + d.y * to; p.p[2] = mid.z + d.z * to; }
}
Strands::~Strands() { Drop(view); Drop(buffer); }
bool Strands::Upload() {
    if (view) return true; if (points.empty()) return false;
    D3D11_BUFFER_DESC b = {}; b.ByteWidth = (UINT)(points.size() * sizeof(Point)); b.Usage = D3D11_USAGE_IMMUTABLE; b.BindFlags = D3D11_BIND_SHADER_RESOURCE; b.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; b.StructureByteStride = sizeof(Point); D3D11_SUBRESOURCE_DATA d = {shown().data()};
    if (FAILED(g_dev->CreateBuffer(&b, &d, &buffer))) return false; return SUCCEEDED(g_dev->CreateShaderResourceView(buffer, nullptr, &view));
}

void Ramp(const Tables& t, uint32_t colour, uint8_t (&rgb)[4][16][3]) {
    const Tables::Preset* p = t.Find(colour); if (!p) p = t.Find(rpf9::Joaat("Brown_Dark_000")); memset(rgb, 40, sizeof rgb); if (p) for (int i = 0; i < 4; i++) if (p->colour[i] < t.colours.size()) memcpy(rgb[i], t.colours[p->colour[i]].ramp, 48);
}

void Draw(Strands& s, const Files& files, uint32_t colour, const Lighting& l) {
    const Tables& t = files.tables;
    if (!made) {
        made = true; auto compile = [](const char* e, const char* to) { ID3DBlob *b = nullptr, *x = nullptr; if (FAILED(D3DCompile(kShader, strlen(kShader), nullptr, nullptr, nullptr, e, to, D3DCOMPILE_OPTIMIZATION_LEVEL2, 0, &b, &x)) && x) if (FILE* f = getenv("TTPF_HAIR") ? fopen(getenv("TTPF_HAIR"), "a") : nullptr) { fprintf(f, "%s\n", (const char*)x->GetBufferPointer()); fclose(f); } Drop(x); return b; };
        if (ID3DBlob* b = compile("vs", "vs_5_0")) { g_dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &vs); Drop(b); } if (ID3DBlob* b = compile("ps", "ps_5_0")) { g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &ps); Drop(b); }
        D3D11_BUFFER_DESC b = {}; b.ByteWidth = sizeof(Constants); b.Usage = D3D11_USAGE_DYNAMIC; b.BindFlags = D3D11_BIND_CONSTANT_BUFFER; b.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; g_dev->CreateBuffer(&b, nullptr, &constants);
        D3D11_SAMPLER_DESC sd = {}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD = D3D11_FLOAT32_MAX; g_dev->CreateSamplerState(&sd, &edge);
        for (int i = 0; i < 4; i++) {
            const Table& k = kLight[i]; if (files.light[i].empty()) continue; const D3D11_SUBRESOURCE_DATA d = {files.light[i].data(), (UINT)(k.w * k.bytes), (UINT)(k.w * k.h * k.bytes)}; const DXGI_FORMAT f = k.bytes == 8 ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R16_FLOAT; ID3D11Resource* r = nullptr;
            if (k.d > 1) { D3D11_TEXTURE3D_DESC q = {(UINT)k.w, (UINT)k.h, (UINT)k.d, 1, f, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE}; ID3D11Texture3D* x = nullptr; g_dev->CreateTexture3D(&q, &d, &x); r = x; } else { D3D11_TEXTURE2D_DESC q = {(UINT)k.w, (UINT)k.h, 1, 1, f, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE}; ID3D11Texture2D* x = nullptr; g_dev->CreateTexture2D(&q, &d, &x); r = x; }
            if (r) { g_dev->CreateShaderResourceView(r, nullptr, &light[i]); r->Release(); }
        }
    }
    if (!vs || !ps || !constants || !s.Upload()) return;
    Constants c = {}; memcpy(c.m, l.m, 96); c.height = l.height; c.lit = l.lit; uint8_t rgb[4][16][3]; Ramp(t, colour, rgb);
    const auto kind = t.kindAt.find(s.kind);
    for (int i = 0; i < 64; i++) { for (int k = 0; k < 3; k++) c.colour[i][k] = Linear(rgb[i / 16][i % 16][k] / 255.0f); const uint32_t m = kind == t.kindAt.end() ? 0 : t.kinds[kind->second].material[i / 16]; if (m < t.materials.size()) { c.shine[i][0] = t.materials[m].rough[i % 16] / 255.0f; c.shine[i][1] = t.materials[m].clear[i % 16] / 255.0f; } }
    g_ctx->IASetInputLayout(nullptr); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0); g_ctx->VSSetConstantBuffers(0, 1, &constants); g_ctx->PSSetConstantBuffers(0, 1, &constants); g_ctx->VSSetShaderResources(0, 1, &s.view); g_ctx->PSSetShaderResources(1, 4, light); g_ctx->PSSetSamplers(0, 1, &edge);
    for (auto& g : s.groups) { c.first = g.first; c.points = g.points; D3D11_MAPPED_SUBRESOURCE m; if (FAILED(g_ctx->Map(constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) break; memcpy(m.pData, &c, sizeof c); g_ctx->Unmap(constants, 0); g_ctx->DrawInstanced((g.points - 1) * 6, g.strands, 0, 0); }
    ID3D11ShaderResourceView* none = nullptr; g_ctx->VSSetShaderResources(0, 1, &none);
}
void Shutdown() { Drop(vs); Drop(ps); Drop(constants); Drop(edge); for (auto& x : light) Drop(x); made = false; }
}
