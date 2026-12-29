#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <list>
#include <set>
#include <thread>

#include "hashes.h"
#include "native_mesh.h"
#include "ttpf.h"

namespace fs = std::filesystem;
using namespace hash;
using rpf9::NotHere; using rpf9::Resource;
constexpr size_t None = Resource::None;
constexpr uint32_t DIFFUSE = 0xC8E8C282, SIGNS_SHADER = 0x8E0475A1;
constexpr const char* SAME_TEXTURES = "textures/#fab49ff13d01e721";

template <size_t N> static bool In(uint32_t v, const uint32_t (&list)[N]) { return std::find(list, list + N, v) != list + N; }
static bool EndsWith(const std::string& s, const char* e) { const size_t n = strlen(e); return s.size() >= n && !s.compare(s.size() - n, n, e); }

// ============================================================ the reply's description
static json::Value Num(double v) { json::Value j; j.type = json::Value::Number; j.n = v; return j; }
static json::Value Yes(bool v) { json::Value j; j.type = json::Value::Bool; j.b = v; return j; }
static json::Value Text(std::string v) { json::Value j; j.type = json::Value::String; j.s = std::move(v); return j; }
static json::Value Hex(uint64_t v) { char b[24]; snprintf(b, sizeof b, "%016llx", (unsigned long long)v); return Text(b); }
static json::Value Arr() { json::Value j; j.type = json::Value::Array; return j; }
static json::Value Nums(const std::vector<double>& v) { json::Value j = Arr(); for (double x : v) j.arr.push_back(Num(x)); return j; }
static json::Value Hexes(const std::vector<uint64_t>& v) { json::Value j = Arr(); for (uint64_t x : v) j.arr.push_back(Hex(x)); return j; }
struct Part {
    json::Value v; Part() { v.type = json::Value::Object; }
    bool has(const char* k) const { return v.find(k) != nullptr; }
    bool on(const char* k) const { return v[k].boolean(); }
    void set(const char* k, json::Value x) { for (auto& [n, o] : v.obj) if (n == k) { o = std::move(x); return; } v.obj.emplace_back(k, std::move(x)); }
    void del(const char* k) { v.obj.erase(std::remove_if(v.obj.begin(), v.obj.end(), [&](auto& e) { return e.first == k; }), v.obj.end()); }
};

// ============================================================ geometry (GTA V's drawable, see docs/TECHNICAL.md)
struct Stream {
    int k = 0; size_t n = 0; std::vector<float> v;
    float at(size_t i, int c) const { return v[i * k + c]; }
};
enum Slot { POSITION = 0, NORMAL = 4, TANGENT = 9, TANGENT1 = 10, COLOUR0 = 24, COLOUR1 = 25, COLOUR2 = 26, UV0 = 28, UV1 = 29, UV2 = 30, UV3 = 31 };

// bit 31 set: octahedral, 10 bits each; clear: 8 bits each, the rest belongs to the tangent
static void Octahedral(uint32_t u, float* o) {
    const bool wide = u >> 31; const double a = (wide ? (u & 0x3FF) / 511.5 : (u & 0xFF) / 127.5) - 1, b = (wide ? (u >> 10 & 0x3FF) / 511.5 : (u >> 8 & 0xFF) / 127.5) - 1;
    const double z = 1 - fabs(a) - fabs(b), x = z < 0 ? (1 - fabs(b)) * (a < 0 ? -1 : 1) : a, y = z < 0 ? (1 - fabs(a)) * (b < 0 ? -1 : 1) : b;
    const double l = sqrt(x * x + y * y + z * z) + 1e-12;
    o[0] = (float)(x / l); o[1] = (float)(y / l); o[2] = (float)(z / l); o[3] = (float)(u >> 20);
}

struct Geometry {
    const Resource& r; size_t format = 0, vertices = 0, bytes = 0, count = 0;
    std::vector<float> pos; std::vector<uint32_t> idx;
    std::map<int, std::unique_ptr<Stream>> streams; bool replaced = false;      // replaced: only what is in `streams` counts

    explicit Geometry(const Resource& res) : r(res) {}
    Geometry(const Resource& res, size_t g) : r(res) {
        Vertices(r.must(g + 8));
        const size_t packed = r.deref(g + 0x40), index = r.deref(g + 0x10);
        if (packed != None) Meshlets(r.must(packed)); else if (index != None) Plain(index); else throw std::runtime_error("no indices");
        for (uint32_t i : idx) if (i >= size()) throw std::runtime_error("index past the vertices");
    }
    void Vertices(size_t vb) {
        format = r.must(vb + 0x40);
        count = r.u32(format + 0x138) >> 10;
        std::tie(vertices, bytes) = Buffer(vb);
        for (int s = 0; s < 52; s++) if (const size_t size = r.u8(format + 0xD0 + s)) {
            if (r.u32(format + 4 * s) + size * count > bytes) throw std::runtime_error("a stream runs past the vertex buffer");
            if (!Width(r.u8(format + 0x104 + s)) && !(s == 0 && r.u8(format + 0x104) == 0x10)) throw std::runtime_error("unknown vertex format");
        }
        Positions();
    }
    size_t size() const { return pos.size() / 3; }
    // eight joints and weights a vertex, from two pairs of streams
    void Skin(size_t bones, std::vector<uint16_t>& j, std::vector<uint8_t>& w) const {
        if (replaced || count != size() || !bones) return; j.assign(count * 8, 0); w.assign(count * 8, 0); bool any = false;
        for (int set = 0; set < 2; set++) {
            const int is = 20 + set, ws = 16 + set; if (!r.u8(format + 0xD0 + is) || !r.u8(format + 0xD0 + ws)) continue; const int f = r.u8(format + 0x104 + is), step = Width(f); if (r.u8(format + 0x104 + ws) != 0x1C) continue;
            const int each = f == 0x1E ? 1 : f == 0x0A || f == 0x0C ? 2 : f == 0x02 || f == 0x03 ? 4 : 0; if (!each) continue; any = true;
            const uint8_t *p = r.data.data() + vertices + r.u32(format + 4 * is), *q = r.data.data() + vertices + r.u32(format + 4 * ws);
            for (size_t i = 0; i < count; i++) for (int k = 0; k < 4; k++) {
                const uint8_t* v = p + i * step + k * each; const uint32_t b = each == 1 ? *v : (v[0] | v[1] << 8) & 0xFFF;       // above the 12 bits: marks, and in heads another number
                const size_t o = i * 8 + set * 4 + k; w[o] = q[i * 4 + k]; j[o] = (uint16_t)b; if (b >= bones) j[o] = 0, w[o] = 0;
            }
        }
        if (!any) j.clear(), w.clear();
    }
    size_t triangles() const { return idx.size() / 3; }

    // the stream of a slot if it has one value a vertex, else null (as the callers want it)
    const Stream* get(int slot) {
        auto it = streams.find(slot);
        if (it == streams.end()) it = streams.emplace(slot, replaced ? nullptr : Decode(slot)).first;
        return it->second && it->second->n == size() ? it->second.get() : nullptr;
    }
private:
    std::pair<size_t, size_t> Buffer(size_t b) const {
        const size_t n = (size_t)r.u32(b + 8) * (r.u16(b + 0xC) & 0xFFF), at = r.must(b + 0x18); r.Need(at, n); return {at, n};
    }
    static int Width(int dxgi) {                  // bytes of one value, 0: unknown
        switch (dxgi) { case 0x02: case 0x03: return 16; case 0x06: return 12; case 0x0A: case 0x0C: case 0x10: return 8;
        case 0x18: case 0x29: case 0x1C: case 0x1E: case 0x26: return 4; case 0x39: return 2; case 0x3E: return 1; } return 0;
    }
    std::unique_ptr<Stream> Decode(int slot) const {
        const size_t raw = r.u8(format + 0xD0 + slot) * count; const int f = r.u8(format + 0x104 + slot), w = Width(f);
        if (!r.u8(format + 0xD0 + slot)) return nullptr;
        if (!w || raw % w) throw std::runtime_error("vertex format");
        auto s = std::make_unique<Stream>(); s->n = raw / w;
        const uint8_t* p = r.data.data() + vertices + r.u32(format + 4 * slot);
        auto fill = [&](int k, auto one) { s->k = k; s->v.resize(s->n * k); for (size_t i = 0; i < s->v.size(); i++) s->v[i] = one(i); };
        auto u16 = [&](size_t i) { uint16_t v; memcpy(&v, p + 2 * i, 2); return v; };
        auto u32 = [&](size_t i) { uint32_t v; memcpy(&v, p + 4 * i, 4); return v; };
        auto f32 = [&](size_t i) { float v; memcpy(&v, p + 4 * i, 4); return v; };
        switch (f) {
        case 0x02: case 0x03: fill(4, [&](size_t i) { return (float)u32(i); }); break;
        case 0x06: fill(3, f32); break;
        case 0x10: fill(2, f32); break;
        case 0x0A: case 0x0C: fill(4, [&](size_t i) { return (float)u16(i); }); break;
        case 0x1C: fill(4, [&](size_t i) { return (float)(p[i] / 255.0); }); break;
        case 0x1E: fill(4, [&](size_t i) { return (float)p[i]; }); break;
        case 0x26: fill(2, [&](size_t i) { return (float)((int16_t)u16(i) / 8192.0); }); break;
        case 0x39: fill(1, [&](size_t i) { return (float)u16(i); }); break;
        case 0x3E: fill(1, [&](size_t i) { return (float)p[i]; }); break;
        case 0x18: fill(4, [&](size_t i) { const uint32_t u = u32(i / 4); return i % 4 < 3 ? (float)((u >> 10 * (i % 4) & 0x3FF) / 511.5 - 1) : (float)(u >> 30); }); break;
        case 0x29: s->k = 4; s->v.resize(s->n * 4); for (size_t i = 0; i < s->n; i++) Octahedral(u32(i), &s->v[i * 4]); break;
        }
        return s;
    }
    void Positions() {
        if (!r.u8(format + 0xD0)) throw std::runtime_error("no positions");
        if (r.u8(format + 0x104) != 0x10) {
            auto s = Decode(0); if (s->k < 3) throw std::runtime_error("position format");
            pos.resize(s->n * 3); for (size_t i = 0; i < s->n; i++) for (int a = 0; a < 3; a++) pos[i * 3 + a] = s->at(i, a);
            return;
        }
        // packed: a header with origin, scale and the axis that gets 16 bits; the others 24
        if (bytes < 0x80) throw std::runtime_error("position header");
        double origin[3], scale[3]; for (int a = 0; a < 3; a++) { origin[a] = r.f32(vertices + 0x60 + 4 * a); scale[a] = r.f32(vertices + 0x70 + 4 * a); }
        const uint32_t narrow = r.u32(vertices + 0x6C); if (narrow > 2) throw std::runtime_error("position mode");
        int axes[3] = {2, 1, 0}; for (int& a : axes) if (a == (int)narrow) { a = axes[2]; break; } axes[2] = (int)narrow;
        const size_t raw = r.u8(format + 0xD0) * count; if (raw % 8) throw std::runtime_error("position size");
        const uint8_t* p = r.data.data() + vertices + r.u32(format); pos.resize(raw / 8 * 3);
        for (size_t i = 0; i < raw / 8; i++) {
            uint64_t q; memcpy(&q, p + 8 * i, 8);
            const uint64_t f[3] = {q >> 8 & 0xFFFFFF, (q & 0xFF) | (q >> 32 & 0xFFFF) << 8, q >> 48};
            for (int a = 0; a < 3; a++) pos[i * 3 + axes[a]] = (float)(origin[a] + (double)f[a] * scale[a]);
        }
    }
    void Plain(size_t b) {
        const auto [at, n] = Buffer(b); const int w = r.u16(b + 0xC) & 0xFFF; if (w != 2 && w != 4) throw std::runtime_error("index size");
        idx.resize(n / w / 3 * 3);
        for (size_t i = 0; i < idx.size(); i++) { uint32_t v = 0; memcpy(&v, r.data.data() + at + i * w, w); idx[i] = v; }
    }
    void Meshlets(size_t b) {
        const auto [at, n] = Buffer(b); if (n < 12) throw std::runtime_error("meshlets");
        const uint32_t head = r.u32(at), tris = r.u32(at + 4), verts = r.u32(at + 8), lets = head & 0xFFFF;
        if (!(head >> 31)) throw std::runtime_error("no meshlet flag");
        const size_t t0 = 12 + 16 * (size_t)lets, v0 = t0 + 4 * (size_t)tris; if (v0 + 2 * (size_t)verts > n) throw std::runtime_error("meshlets run past the buffer");
        idx.resize(tris * 3); std::vector<uint32_t> first(tris);
        for (uint32_t m = 0; m < lets; m++) {
            const uint32_t from = r.u16(at + 12 + 16 * m + 6), to = m + 1 < lets ? r.u16(at + 12 + 16 * (m + 1) + 6) : tris, v = r.u16(at + 12 + 16 * m + 4);
            for (uint32_t t = from; t < to && t < tris; t++) first[t] = v;
        }
        for (uint32_t t = 0; t < tris; t++) {
            const uint32_t p = r.u32(at + t0 + 4 * (size_t)t);
            for (int c = 0; c < 3; c++) { const uint32_t s = (p >> 7 * c & 0x7F) + first[t]; if (s >= verts) throw std::runtime_error("meshlet slot"); idx[t * 3 + c] = r.u16(at + v0 + 2 * (size_t)s); }
        }
    }
};

static std::vector<float> SmoothNormals(const std::vector<float>& p, const std::vector<uint32_t>& idx) {
    std::vector<float> n(p.size()), face(idx.size());
    for (size_t t = 0; t < idx.size(); t += 3) {
        const float *a = &p[idx[t] * 3], *b = &p[idx[t + 1] * 3], *c = &p[idx[t + 2] * 3];
        const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        for (int k = 0; k < 3; k++) face[t + k] = u[(k + 1) % 3] * v[(k + 2) % 3] - u[(k + 2) % 3] * v[(k + 1) % 3];
    }
    for (int c = 0; c < 3; c++) for (size_t t = 0; t < idx.size(); t += 3) for (int k = 0; k < 3; k++) n[idx[t + c] * 3 + k] += face[t + k];
    for (size_t i = 0; i < n.size(); i += 3) {
        const float l = sqrtf(n[i] * n[i] + n[i + 1] * n[i + 1] + n[i + 2] * n[i + 2]);
        if (l > 1e-12f) for (int k = 0; k < 3; k++) n[i + k] /= l; else n[i] = n[i + 1] = 0, n[i + 2] = 1;
    }
    return n;
}

template <class T> static T Median(std::vector<T>& v) {
    const size_t m = v.size() / 2; std::nth_element(v.begin(), v.begin() + m, v.end()); const T hi = v[m];
    return v.size() % 2 ? hi : (*std::max_element(v.begin(), v.begin() + m) + hi) / 2;
}
// Fraction of the large faces (> 0.5 m2) whose UV area is under 1 % of the usual there: a texture stretched into streaks
static double CollapsedArea(const std::vector<float>& p, const std::vector<uint32_t>& idx, const Stream& uv) {
    std::vector<float> area, ratio;
    for (size_t t = 0; t < idx.size(); t += 3) {
        const float *a = &p[idx[t] * 3], *b = &p[idx[t + 1] * 3], *c = &p[idx[t + 2] * 3]; float n[3];
        for (int k = 0; k < 3; k++) { const int i = (k + 1) % 3, j = (k + 2) % 3; n[k] = (b[i] - a[i]) * (c[j] - a[j]) - (b[j] - a[j]) * (c[i] - a[i]); }
        const float w = 0.5f * sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]); if (!(w > 0.5f)) continue;
        const uint32_t i = idx[t], j = idx[t + 1], k = idx[t + 2];
        const float x1 = uv.at(j, 0) - uv.at(i, 0), y1 = uv.at(j, 1) - uv.at(i, 1), x2 = uv.at(k, 0) - uv.at(i, 0), y2 = uv.at(k, 1) - uv.at(i, 1);
        area.push_back(w); ratio.push_back(0.5f * fabsf(x1 * y2 - y1 * x2) / w);
    }
    if (area.empty()) return 0;
    std::vector<float> r = ratio; const float m = 0.01f * Median(r); double bad = 0, all = 0;
    for (size_t i = 0; i < area.size(); i++) { all += area[i]; if (ratio[i] < m) bad += area[i]; }
    return bad / all;
}
// (fraction of the surface where the mapping is stretched more than 6 : 1 in one direction, median texels a m2)
static std::pair<double, double> Stretched(const std::vector<float>& p, const std::vector<uint32_t>& idx, const Stream& uv) {
    double bad = 0, all = 0; std::vector<double> density;
    for (size_t t = 0; t < idx.size(); t += 3) {
        double a[3], b[3], n[3]; const uint32_t i0 = idx[t], i1 = idx[t + 1], i2 = idx[t + 2];
        for (int k = 0; k < 3; k++) { a[k] = (double)p[i1 * 3 + k] - p[i0 * 3 + k]; b[k] = (double)p[i2 * 3 + k] - p[i0 * 3 + k]; }
        for (int k = 0; k < 3; k++) { const int i = (k + 1) % 3, j = (k + 2) % 3; n[k] = a[i] * b[j] - a[j] * b[i]; }
        const double twice = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]), area = 0.5 * twice; if (!(area > 1e-4)) continue;
        const double la = sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]), bx = (a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) / la, by = twice / la;
        const double u1 = (double)uv.at(i1, 0) - uv.at(i0, 0), v1 = (double)uv.at(i1, 1) - uv.at(i0, 1), u2 = (double)uv.at(i2, 0) - uv.at(i0, 0), v2 = (double)uv.at(i2, 1) - uv.at(i0, 1);
        const double j00 = u1 / la, j01 = v1 / la, j10 = (u2 - bx * j00) / by, j11 = (v2 - bx * j01) / by;       // d(uv) / d(surface)
        const double s = j00 * j00 + j01 * j01 + j10 * j10 + j11 * j11, d = fabs(j00 * j11 - j01 * j10), q = sqrt(std::max(0.0, s * s - 4 * d * d));
        const double big = sqrt((s + q) / 2), small = big > 0 ? d / big : 0;
        all += area; if (small < big / 6) bad += area; density.push_back(d);
    }
    return density.empty() ? std::pair(0.0, 0.0) : std::pair(bad / all, Median(density));
}

// ============================================================ shaders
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
static void Add(Vals& a, const Vals& b) { a.insert(a.end(), b.begin(), b.end()); }
static double Clamp(double v, double lo, double hi) { return std::min(std::max(v, lo), hi); }

static Vals TerrainConstants(const Shader& s) {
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
    Add(o, {s.one(PAINT_FIRST, 1), s.one(PAINT_BY_ALPHA, 1), s.one(TINT_BY_ALPHA, 1), s.one(LOOKUP_CLAMP, 0), s.one(TINT_INSET, 0), 0, 0, 0, 0, 0});
    return o;
}

static Vals DetailConstants(const Shader& s, bool terrain, int layers) {          // empty: no detail
    struct Row { Vals shape; double mask, number, two, turn, bright; }; std::vector<Row> rows;
    if (terrain) {
        const Vals number = s.get(TERRAIN_DETAIL_LAYER);
        for (int i = 0; i < 4; i++) rows.push_back({s.get(TERRAIN_DETAIL[i]), 1, number.size() == 4 ? number[i] : -1, 0, 0, s.one(TERRAIN_DETAIL_COLOUR[i], 0)});
    } else for (int i = 0; i < layers; i++) { auto& l = DETAIL_LAYERS[i]; rows.push_back({s.get(l[0]), s.one(l[1], -1), s.one(l[2], -1), s.one(l[3], 0), s.one(l[4], 0), s.one(l[5], 0)}); }
    Vals o(32); bool any = false;
    for (size_t i = 0; i < rows.size(); i++) {
        auto& [shape, mask, number, two, turn, bright] = rows[i];
        if (shape.size() != 4 || (shape[2] == 24 && shape[3] == 24 && !terrain) || !std::isfinite(shape[0] + shape[1] + shape[2] + shape[3] + bright)) continue;    // 24 x 24 tiles: "none"
        if (terrain && (number < 0 || shape[1] <= 0)) continue;
        const double a[] = {shape[1], shape[2], shape[3], bright}, b[] = {mask, number, (double)(two != 0), turn * (3.141592653589793 / 180)};
        for (int k = 0; k < 4; k++) { o[4 * i + k] = a[k]; o[16 + 4 * i + k] = b[k]; }
        any |= a[0] != 0 || a[3] != 0;
    }
    if (!any) return {};
    for (uint32_t n : DETAIL_TABLES) {
        auto* c = s.find(n);
        if (c && c->size == 3) Add(o, {(double)s.r.u32(c->at), (double)s.r.u32(c->at + 4), (double)s.r.u32(c->at + 8), 0}); else Add(o, {(double)0xE4E4E4E4, (double)0x0055EAFF, 0, 0});
    }
    return o;
}

static Vals TwoLayerConstants(const Shader& s, bool dirt) {                       // empty: not such a material
    for (uint32_t n : {TWO_LAYER_set0, TWO_LAYER_set1, TWO_LAYER_setmask, TWO_LAYER_channels, TWO_LAYER_softness}) if (!s.find(n)) return {};
    Vals o; auto add = [&](uint32_t n, Vals d) { Add(o, s.like(n, d)); };
    add(TWO_LAYER_set0, {1}); add(TWO_LAYER_set1, {1}); add(TWO_LAYER_setmask, {1}); o.push_back(dirt);
    add(TWO_LAYER_scale1, {1, 1}); add(TWO_LAYER_dirtscale, {1, 1}); add(TWO_LAYER_channels, {0, 0, 1, 0}); add(TWO_LAYER_invert, {0});
    const double soft = s.like(TWO_LAYER_softness, {1})[0]; o.push_back(std::max(1e-3, soft * soft));
    add(TWO_LAYER_gain, {1}); add(TWO_LAYER_bias, {0}); add(TWO_LAYER_palette0, {1}); add(TWO_LAYER_palette1, {1}); add(TWO_LAYER_held, {0}); add(TWO_LAYER_cut, {0});
    add(TWO_LAYER_dirtoffset, {0, 0}); add(TWO_LAYER_dirt, {1}); add(TWO_LAYER_dirtmix, {1}); add(TWO_LAYER_dirtmode, {0}); add(TWO_LAYER_dirtgain, {1}); add(TWO_LAYER_dirtoverlay, {0});
    Add(o, Vals(5)); return o;
}
static Vals LayeredConstants(const Shader& s, bool first0, bool first1, int count) {
    Vals o; auto add = [&](uint32_t n, Vals d) { Add(o, s.like(n, d)); };
    for (auto& l : MORE_LAYERS) {
        add(l.set, {1}); add(l.setmask, {1}); add(l.scale, {1, 1}); add(l.channels, {0, 0, 1, 0}); add(l.invert, {0});
        const double soft = s.like(l.softness, {1})[0]; o.push_back(std::max(1e-3, soft * soft));
        add(l.palette, {1}); o.push_back(s.like(l.first, {1})[0] == 1);
    }
    Add(o, {(double)first0, (double)first1, (double)count, 0, 0, 0, 0, 0}); return o;
}

// The drawable's own colours: RGBA8 texels of the embedded texture whose record carries this id; white past its end. Empty: none
using Palette = std::vector<std::array<uint8_t, 3>>;
static Palette DrawablePalette(const Resource& r, size_t drawable, uint64_t want) {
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
static uint8_t Byte(float v) { return (uint8_t)std::min(std::max(v * 255 + 0.5f, 0.0f), 255.0f); }
static const uint8_t* Tint(const Palette& p, float entry) {                      // magenta (ffbbff) fills the slots that mean "untinted"
    static const uint8_t white[3] = {255, 255, 255}; const uint8_t* c = p[Byte(entry)].data();
    return c[0] == 0xFF && c[1] == 0xBB && c[2] == 0xFF ? white : c;
}

// ============================================================ models
struct Member { std::shared_ptr<const Resource> r; int version = -1; };
struct NativeMeshes::Impl {
    explicit Impl(const world_index::Paths& p) : special(files, p) { files.Open(p.game, p.toc); }
    rpf9::Archives files; special::Special special; std::mutex plantsM; PlantPaths plants;
    // the last few members: dictionaries hold many models each
    struct Slot { std::mutex m; Member member; };
    std::mutex m; std::list<std::pair<std::string, std::shared_ptr<Slot>>> kept;
    std::once_flag atlasOnce; std::vector<uint64_t> ids; std::unordered_map<uint64_t, uint64_t> same;

    Member Get(const std::string& path) {
        std::shared_ptr<Slot> s;
        {
            std::lock_guard<std::mutex> l(m);
            auto it = std::find_if(kept.begin(), kept.end(), [&](auto& k) { return k.first == path; });
            if (it != kept.end()) kept.splice(kept.begin(), kept, it); else kept.emplace_front(path, std::make_shared<Slot>());
            s = kept.front().second;
            while (kept.size() > 24) kept.pop_back();
        }
        std::lock_guard<std::mutex> l(s->m);
        if (!s->member.r) { rpf9::Entry e; auto d = files.Read(path, &e); s->member = {std::make_shared<Resource>(std::move(d), e.system), e.version}; }
        return s->member;
    }

    // whether a texture id is in the game's data/ttdb/*.ttpf atlases, under itself or the id it is a copy of
    bool InAtlases(uint64_t t) {
        std::call_once(atlasOnce, [&] {
            std::error_code ec;
            for (fs::recursive_directory_iterator it(fs::path(files.game()) / L"data" / L"ttdb", ec), end; !ec && it != end; it.increment(ec)) {
                if (it->path().extension() != L".ttpf") continue;
                std::ifstream f(it->path(), std::ios::binary); uint32_t h[8] = {};
                if (!f.read((char*)h, 32) || memcmp(h, "RDS5", 4)) continue;
                f.seekg((std::streamoff)h[4] * 256); if (!f.read((char*)h, 16) || memcmp(h, "ETPF", 4)) continue;
                const size_t n = h[2], at = ids.size(); f.seekg((std::streamoff)n * 16, std::ios::cur);
                ids.resize(at + n); f.read((char*)&ids[at], (std::streamsize)n * 8); ids.resize(at + (size_t)f.gcount() / 8);
            }
            std::sort(ids.begin(), ids.end());
            auto d = files.Read(SAME_TEXTURES); uint32_t n; if (d.size() < 8 || memcmp(d.data(), "EDUP", 4)) throw std::runtime_error("same textures");
            memcpy(&n, &d[4], 4); if (d.size() < 8 + 16 * (size_t)n) throw std::runtime_error("same textures");
            for (uint32_t i = 0; i < n; i++) { uint64_t p[2]; memcpy(p, &d[8 + 16 * (size_t)i], 16); same[p[0]] = p[1]; }
        });
        if (ids.empty() || std::binary_search(ids.begin(), ids.end(), t)) return true;
        auto it = same.find(t); return it != same.end() && std::binary_search(ids.begin(), ids.end(), it->second);
    }

    static std::vector<size_t> Drawables(const Member& m) {
        const Resource& r = *m.r; std::vector<size_t> o;
        if (m.version == 2) o.push_back(0);
        else if (m.version == 3) { const size_t d = r.deref(0x18); if (d != None) o.push_back(d); }
        else if (m.version == 4) { for (size_t d : r.array(0x30)) if (d != None) o.push_back(d); }
        else throw std::runtime_error("not a model");
        return o;
    }
    struct Ref { size_t model, geometry; int index; };
    static std::map<int, std::vector<Ref>> Levels(const Resource& r, size_t drawable) {
        std::map<int, std::vector<Ref>> o; static const int at[] = {0x50, 0x58, 0x60, 0x68};
        for (int l = 0; l < 4; l++) {
            const size_t list = r.deref(drawable + at[l]); if (list == None) continue;
            for (size_t m : r.array(list)) if (m != None) { int i = 0; for (size_t g : r.array(m + 8)) { if (g == None) throw std::runtime_error("no geometry"); o[l].push_back({m, g, i++}); } }
        }
        return o;
    }

    // The near model of a *_batchlod whose colour texture the game does not ship, if the near one's are there; else empty
    std::string InsteadOf(const std::string& path) {
        if (!EndsWith(path, "_batchlod")) return "";
        auto colours = [&](const std::string& p, bool& all) {
            const Member m = Get(p); int n = 0; all = true;
            auto ds = Drawables(m); if (ds.empty()) return 0;
            auto levels = Levels(*m.r, ds[0]);
            for (auto& g : levels[0]) { Shader s(*m.r, ds[0], g.model, g.index); for (uint32_t k : {DIFFUSE, PAINT_BASE}) { auto it = s.tex.find(k); if (it != s.tex.end()) { n++; all = all && InAtlases(it->second); } } }
            return n;
        };
        bool all; colours(path, all); if (all) return "";
        const std::string nearer = path.substr(0, path.size() - 9);
        return colours(nearer, all) && all ? nearer : "";
    }

    Reply Mesh(const Want& w);
    struct Extra { bool marsh = false; int set = 0; };
    bool MakePart(Geometry& g, const Shader& s, const std::string& path, const Extra& extra, size_t drawable, std::map<uint64_t, Palette>& palettes, Part& part, std::vector<uint8_t>& blob);
};

template <class T> static void Put(std::vector<uint8_t>& b, const T* p, size_t n) { const size_t at = b.size(); b.resize(at + n * sizeof(T)); if (n) memcpy(&b[at], p, n * sizeof(T)); }
static void PutUV(std::vector<uint8_t>& b, const Stream& s) { if (s.k == 2) { Put(b, s.v.data(), s.v.size()); return; } if (s.k < 2) throw std::runtime_error("uv format"); for (size_t i = 0; i < s.n; i++) Put(b, &s.v[i * s.k], 2); }
static const Stream* Wide(const Stream* s, int k) { if (s && s->k < k) throw std::runtime_error("stream format"); return s; }

// x_imposter: the file holds blank unit cards; the game draws one card a plant, turned to the camera, with the pictures of its table on
// it. Here: that card, its corners in the texture coordinates
static Reply Card(const special::Plant& p) {
    Reply out; out.ok = true; const float c[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}, up[3] = {0, -1, 0}; const uint32_t idx[] = {0, 1, 2, 2, 3, 0};
    for (auto& k : c) { const float v[3] = {(float)((double)p.x + (double)p.r * k[0]), p.y, (float)((double)p.z + (double)p.r * k[1])}; Put(out.bin, v, 3); }
    for (int i = 0; i < 4; i++) Put(out.bin, up, 3); Put(out.bin, &c[0][0], 8); Put(out.bin, idx, 6);
    Part part; part.set("vertices", Num(4)); part.set("triangles", Num(2)); part.set("uv", Yes(true)); part.set("imposter", Yes(true)); part.set("diffuse", Hex(p.tex[0]));
    part.set("normals", Hexes({p.tex[1]})); part.set("mats", Hexes({p.tex[2]})); Vals m = {p.x, p.y, p.z, p.r, (double)p.axis}; m.resize(16); part.set("material", Nums(m)); part.set("bytes", Num((double)out.bin.size()));
    json::Value parts = Arr(); parts.arr.push_back(std::move(part.v)); Part head; head.set("parts", std::move(parts)); head.set("lod", Num(0)); out.head = std::move(head.v); return out;
}

// A far tile of marsh water stands for near tiles of 64 m: one square each instead of its own flat one, the picture of the plants on it as before
static void Spread(Geometry& g, const std::vector<float>& tiles) {
    static const float c[4][2] = {{-32, -32}, {32, -32}, {32, 32}, {-32, 32}}; const size_t n = tiles.size() / 3;
    auto up = std::make_unique<Stream>(), lay = std::make_unique<Stream>(); up->k = 3; up->n = n * 4; std::vector<float> pos; std::vector<uint32_t> idx;
    for (size_t t = 0; t < n; t++) { for (auto& k : c) { pos.insert(pos.end(), {tiles[t * 3] + k[0], tiles[t * 3 + 1] + k[1], tiles[t * 3 + 2]}); up->v.insert(up->v.end(), {0, 0, 1}); } for (uint32_t i : {0, 1, 2, 0, 2, 3}) idx.push_back((uint32_t)(t * 4) + i); }
    if (const Stream* uv = g.get(UV0)) {
        double m[4] = {}, x = 0, y = 0, xx = 0, yy = 0, xy = 0, a[2] = {}, b[2] = {}; const size_t k = g.size();
        for (size_t i = 0; i < k; i++) { x += g.pos[i * 3]; y += g.pos[i * 3 + 1]; for (int q = 0; q < 2; q++) m[q] += uv->at(i, q); } x /= k; y /= k; m[0] /= k; m[1] /= k;
        for (size_t i = 0; i < k; i++) { const double dx = g.pos[i * 3] - x, dy = g.pos[i * 3 + 1] - y; xx += dx * dx; yy += dy * dy; xy += dx * dy; for (int q = 0; q < 2; q++) { a[q] += dx * (uv->at(i, q) - m[q]); b[q] += dy * (uv->at(i, q) - m[q]); } }
        const double det = xx * yy - xy * xy; if (!(det > 0)) throw std::runtime_error("marsh tile"); lay->k = 2; lay->n = n * 4;
        for (size_t i = 0; i < n * 4; i++) for (int q = 0; q < 2; q++) lay->v.push_back((float)(m[q] + (pos[i * 3] - x) * (a[q] * yy - b[q] * xy) / det + (pos[i * 3 + 1] - y) * (b[q] * xx - a[q] * xy) / det));
    }
    g.replaced = true; g.streams.clear(); g.pos = std::move(pos); g.idx = std::move(idx); g.streams[NORMAL] = std::move(up); if (lay->n) g.streams[UV0] = std::move(lay);
}
// Marsh water with four faces besides the two flat ones (above and below, for the bounds): the flat ones
static void Trim(Geometry& g) {
    std::vector<uint32_t> flat; int above = 0, below = 0;
    for (size_t t = 0; t < g.idx.size(); t += 3) {
        const float h[3] = {g.pos[g.idx[t] * 3 + 2], g.pos[g.idx[t + 1] * 3 + 2], g.pos[g.idx[t + 2] * 3 + 2]}; const float lo = std::min({h[0], h[1], h[2]}), hi = std::max({h[0], h[1], h[2]});
        if (lo > -1e-3f && hi < 1e-3f) flat.insert(flat.end(), &g.idx[t], &g.idx[t] + 3); above += lo > 1e-3f; below += hi < -1e-3f;
    }
    if (flat.size() == 6 && above == 2 && below == 2) g.idx = std::move(flat);
}

Reply NativeMeshes::Impl::Mesh(const Want& ask) {
    std::string path = ask.path; int which = ask.drawable, want = ask.lod; bool card = false;
    if (EndsWith(path, "_imposter")) {
        if (const special::Plant* p = special.Picture(path)) return Card(*p);
        // Not in the table (or none could be read): the plant itself stands there, its coarsest level. The file's own cards are blank.
        std::string x = path.substr(path.rfind('/') + 1); x.resize(x.size() - 9);
        std::lock_guard<std::mutex> l(plantsM); auto it = plants.find(x); if (it == plants.end()) throw NotHere("no pictures of this plant");
        path = it->second.first; which = it->second.second; want = 99; card = true;
    }
    json::Value sign; Extra extra; if (!ask.sign.empty()) { sign = json::Parse(ask.sign); extra.set = sign.i32(); } int hidden = 0; size_t boards = 0;
    if (std::string other = InsteadOf(path); !other.empty()) path = other;
    const Member m = Get(path); const Resource& r = *m.r;
    Reply out; out.ok = true; Part head; json::Value parts = Arr();
    const auto ds = Drawables(m); int level = -1;
    if (!ds.empty()) {
        const size_t drawable = ds[which >= 0 && which < (int)ds.size() ? which : 0];
        auto levels = Levels(r, drawable); std::map<uint64_t, Palette> palettes;
        for (auto& [l, g] : levels) if (level < 0 || abs(l - want) < abs(level - want)) level = l;
        // every level of detail (lod -1), each until the distance the drawable gives for it; texts are only on the first
        const int finest = level; std::vector<int> all{level}; if (want < 0 && ask.sign.empty()) { all.clear(); for (auto& [l, g] : levels) all.push_back(l); }
        json::Value until = Arr(); for (int l = 0; l < 4; l++) until.arr.push_back(Num(r.f32(drawable + 0x70 + 4 * l))); head.set("until", std::move(until));
        for (int now : all) if (level = now; level >= 0) for (auto& ref : levels[level]) {
            if (!(r.u8(ref.model + 0x34) & 1) && !ask.standins) { hidden++; continue; }        // not drawn in the main view
            Shader s(r, drawable, ref.model, ref.index);
            if (s.hash == RUNTIME_IMPOSTER) continue;                                // its pictures are made while playing
            auto about = [&](Part& p) { if (!ask.detail) return; char b[16]; snprintf(b, sizeof b, "%08x", s.hash); p.set("shader", Text(b)); p.set("mask", Num(r.u8(ref.model + 0x34))); };
            Part part;
            if (s.hash == SIGNS_SHADER) {                                             // nothing but its text shows: the n-th board has the n-th
                if (++boards > sign.arr.size()) continue;
                const json::Value& text = sign.arr[boards - 1]; Geometry g(r, ref.geometry); const Stream *uv = Wide(g.get(UV0), 2), *ns = Wide(g.get(NORMAL), 3); if (!uv) continue;
                std::vector<float> normals; if (ns) for (size_t i = 0; i < g.size(); i++) normals.insert(normals.end(), {ns->at(i, 0), ns->at(i, 1), ns->at(i, 2)}); else normals = SmoothNormals(g.pos, g.idx);
                special::Lettering q; if (!special.Write(text, g.pos, normals, uv->v.data(), uv->k, g.idx, q)) continue;
                const size_t start = out.bin.size(), n = q.pos.size() / 3; Put(out.bin, q.pos.data(), n * 3); Put(out.bin, q.nrm.data(), n * 3); Put(out.bin, q.uv.data(), n * 2);
                const uint8_t c[4] = {0, q.rgb[0], q.rgb[1], q.rgb[2]}; for (size_t i = 0; i < n; i++) Put(out.bin, c, 4); Put(out.bin, q.idx.data(), q.idx.size());
                part.set("vertices", Num((double)n)); part.set("triangles", Num((double)(q.idx.size() / 3))); part.set("uv", Yes(true)); part.set("diffuse", Text("")); part.set("sdf", Hex(q.atlas)); part.set("weights", Yes(true));
                part.set("text", text[0]); part.set("bytes", Num((double)(out.bin.size() - start))); if (ask.detail) { char b[16]; snprintf(b, sizeof b, "%08x", SIGNS_SHADER); part.set("shader", Text(b)); }
                parts.arr.push_back(std::move(part.v)); continue;
            }
            Geometry g(r, ref.geometry); extra.marsh = false;
            if (s.hash == WATER && g.size() == 3 && levels[level].size() > 1 && std::max({g.pos[2], g.pos[5], g.pos[8]}) < -0.05f) continue;      // only there for the bounds
            if (s.hash == WATER && g.size() == 12 && g.triangles() == 6) { if (const auto* tiles = special.Marsh(path, which)) { Spread(g, *tiles); extra.marsh = true; } else Trim(g); }
            const size_t start = out.bin.size();
            if (!MakePart(g, s, path, extra, drawable, palettes, part, out.bin)) { out.bin.resize(start); continue; }
            about(part); part.set("level", Num(now)); if (card) part.set("noshadow", Yes(true));
            part.set("bytes", Num((double)(out.bin.size() - start))); parts.arr.push_back(std::move(part.v));
        }
    }
    if (!ds.empty() && level >= 0) {
        json::Value l = Arr(); for (auto& [k, g] : Levels(r, ds[which >= 0 && which < (int)ds.size() ? which : 0])) l.arr.push_back(Num(k)); head.set("lods", std::move(l));
        if (ask.detail) {
            json::Value names = Arr(); head.set("hidden", Num(hidden)); head.set("boards", Num((double)boards));
            if (m.version == 4) { const size_t h = r.deref(0x20); const auto items = r.array(0x30); for (size_t i = 0; i < items.size(); i++) if (items[i] != None) { char b[16] = ""; if (h != None) snprintf(b, sizeof b, "%08x", r.u32(h + 4 * i)); names.arr.push_back(Text(b)); } } else names.arr.push_back(Text(""));
            head.set("drawables", std::move(names));
        }
    }
    head.set("parts", std::move(parts)); head.set("lod", Num(level));
    out.head = std::move(head.v); return out;
}

// One geometry with its material; false: nothing of it is drawn. The order of the steps is that of World.mesh.
bool NativeMeshes::Impl::MakePart(Geometry& g, const Shader& s, const std::string& path, const Extra& extra, size_t drawable, std::map<uint64_t, Palette>& palettes, Part& part, std::vector<uint8_t>& blob) {
    const size_t n = g.size(); const uint32_t shader = s.hash; const Resource& r = g.r;
    std::vector<float> normals;
    if (const Stream* ns = Wide(g.get(NORMAL), 3)) { normals.resize(n * 3); for (size_t i = 0; i < n; i++) for (int k = 0; k < 3; k++) normals[i * 3 + k] = ns->at(i, k); }
    else normals = SmoothNormals(g.pos, g.idx);
    const Stream* uvs = g.get(UV0); bool hasUV = uvs != nullptr;
    part.set("vertices", Num((double)n)); part.set("triangles", Num((double)g.triangles())); part.set("uv", Yes(hasUV));
    auto tex = s.tex; const bool blank = tex.count(DIFFUSE) && tex[DIFFUSE] == NO_TEXTURE;
    // Blank slots hold the game's texture "blank_white". Where white changes nothing they count as empty; the colours, masks and dirt of layers are read as white. (Banners have two white layers, and their picture where
    // others have dirt)
    std::set<uint32_t> white;
    if (tex.count(PAINT_BASE) && g.get(COLOUR0) && g.get(COLOUR1) && !In(shader, VEHICLE_SHADERS) && !TwoLayerConstants(s, false).empty()) { white = {PAINT_LAYERS[0], PAINT_LAYERS[1], PAINT_LAYERS[2]}; for (auto& t : MORE_TEXTURES) { white.insert(t[0]); white.insert(t[1]); }
        if (!In(shader, TWO_LAYER_DECALS) && s.like(TWO_LAYER_dirt, {1})[0] * s.like(TWO_LAYER_dirtmix, {1})[0] > 0) white.insert(PAINT_GRIME); }
    for (auto it = tex.begin(); it != tex.end();) it = it->second == NO_TEXTURE && !white.count(it->first) ? tex.erase(it) : std::next(it);
    auto has = [&](uint32_t t) { return tex.count(t) != 0; };
    auto id = [&](uint32_t t) { auto it = tex.find(t); return it == tex.end() ? 0 : it->second; };
    auto palette = [&](uint64_t want) -> const Palette* { auto it = palettes.find(want); if (it == palettes.end()) it = palettes.emplace(want, DrawablePalette(r, drawable, want)).first; return it->second.empty() ? nullptr : &it->second; };
    std::vector<uint8_t> weights, tint, tintOff;
    const Stream *colour0 = g.get(COLOUR0), *colour1 = g.get(COLOUR1);

    if (shader == CABLE) {
        const Stream* uv1 = g.get(UV1);
        if (!hasUV || !uv1 || !colour0) return false;
        Vals k; for (auto& c : CABLE_CONSTANTS) { Vals v = s.get(c.name); v.resize(std::max<size_t>(v.size() + 3, c.size)); v.resize(c.size); Add(k, v); } k.resize(16);
        part.set("cable", Yes(true)); part.set("material", Nums(k)); part.set("tint", Yes(true)); part.set("uv1", Yes(true));
        if (has(DIFFUSE)) part.set("diffuse", Hex(id(DIFFUSE)));
        Put(blob, g.pos.data(), n * 3); Put(blob, normals.data(), n * 3); PutUV(blob, *uvs); PutUV(blob, *uv1);
        std::vector<uint8_t> c(colour0->v.size()); for (size_t i = 0; i < c.size(); i++) c[i] = (uint8_t)std::min(std::max(nearbyintf(colour0->v[i] * 255), 0.0f), 255.0f);
        Put(blob, c.data(), c.size()); Put(blob, g.idx.data(), g.idx.size()); return true;
    }
    bool noOne = false;                                                          // its one-texture constants do not count (water)
    auto isOne = [&](uint32_t c) { return !noOne && s.find(c); };
    auto value = [&](uint32_t c, double d) { return noOne ? d : s.one(c, d); };
    bool decal = isOne(DECAL_MARK) || isOne(COLOUR_OPACITY); const double opacity = value(COLOUR_OPACITY, 1); double relief = 0;
    if (In(shader, RELIEF_DECALS) || In(shader, TERRAIN_DECALS)) decal = true;
    if (decal || In(shader, TWO_LAYER_DECALS) || shader == EDGE_BLEND || shader == WET_PATCH) relief = Clamp(value(RELIEF_OPACITY, 1), 0, 1);
    if (decal && std::max(opacity, relief) <= 0) return false;                   // only wetness
    if (shader == WATER_BUCKET) {                                                // goes the way of all water, with a medium and ripples of its own
        tex.clear(); noOne = true; decal = false; part.set("water", Yes(true));
        Vals k; for (double v : s.get(WATER_SCATTER, Vals(3))) k.push_back(v / 1000); for (double v : s.get(WATER_EXTINCT, Vals(3))) k.push_back(v / 1000);
        k.push_back(value(RIPPLE_BUMPINESS, 1)); k.push_back(value(RIPPLE_SCALE, 0.04)); Add(k, Vals(8)); part.set("material", Nums(k));
    }
    if (shader == WATER) {
        const Vals t0 = s.get(WATER_TINTS[0], Vals(4, 1.0)), t1 = s.get(WATER_TINTS[1], Vals(4, 1.0));
        if (t0 != Vals(4, 1.0) || t1 != Vals(4, 1.0)) {                          // scum: its texture, blended by its alpha
            if (*std::max_element(t1.begin(), t1.end()) <= 0 || !has(WATER_COLOUR) || !hasUV) return false;       // an oil film: only reflections
            tex = {{DIFFUSE, id(WATER_COLOUR)}}; decal = true; part.set("fade", Yes(true));
        } else {
            if ((extra.marsh || path.find("_waterveg") != std::string::npos) && hasUV && has(WATER_COLOUR) && has(PLANT_COLOUR)) { part.set("diffuse", Hex(id(PLANT_COLOUR))); part.set("masktex", Hex(id(WATER_COLOUR))); }
            tex.clear(); noOne = true; part.set("water", Yes(true));
            Vals k; for (double v : s.get(WATER_SCATTER, Vals(3))) k.push_back(v / 1000); for (double v : s.get(WATER_EXTINCT, Vals(3))) k.push_back(v / 1000);
            Add(k, Vals(10)); part.set("material", Nums(k));
        }
    }
    const bool flow = shader == FLOW_WATER || shader == FLOW_FALL; decltype(tex) flowTex;
    if (flow) {
        Vals f; auto add = [&](const Sized& c) { Vals v = s.get(c.name); v.resize(std::max<size_t>(v.size(), 4)); v.resize(c.size); Add(f, v); };
        if (shader == FLOW_FALL) for (auto& c : FLOW_CONSTANTS_FALL) add(c); else for (auto& c : FLOW_CONSTANTS_WATER) add(c);
        f.resize(63); f.push_back(shader == FLOW_FALL ? 3 : 2);
        double sway[3][2] = {}; for (int i = 0; i < 3; i++) { const Vals v = s.get(FLOW_SWAY[i]); for (size_t k = 0; k < v.size() && k < 2; k++) sway[i][k] = v[k]; }
        if (shader == FLOW_WATER) { const double share = f[55]; for (int i = 16; i < 24; i++) f[i] *= share; }
        if (shader == FLOW_WATER) { auto one = [&](uint32_t name) { const Vals v = s.get(name); return v.empty() ? 0.0 : v[0]; }; f[56] = one(FLOW_VIEW_SHARE); f[57] = one(FLOW_VIEW_MOST); }
        f[59] = sway[0][0]; f[60] = sway[0][1]; f[61] = sway[1][0]; f[62] = sway[2][0]; f[55] = sway[2][1];
        part.set("flow", Nums(f)); part.set("water", Yes(true)); flowTex = std::move(tex); tex.clear(); noOne = true; decal = false;
    }
    if (has(SDF_MASK)) {
        if (const Stream* glyph = g.get(UV2)) { uvs = glyph; hasUV = true; part.set("uv", Yes(true)); }
        if (hasUV) { part.set("sdf", Hex(id(SDF_MASK))); if (!has(DIFFUSE) && has(PAINT_BASE)) tex[DIFFUSE] = id(PAINT_BASE); }
    }
    if (In(shader, VEHICLE_SHADERS)) {                                           // masks everywhere, the colour slot too: the kit has its colours
        static const uint32_t MAPS[] = {0x346394EA, 0x4D56D7FE, 0xD37026CB, 0xB9F4BDAC}; std::vector<uint64_t> maps; for (uint32_t t : MAPS) maps.push_back(id(t));
        for (uint32_t t : PAINT_LAYERS) tex.erase(t); tex.erase(DIFFUSE);
        const special::Kit* kit = special.Vehicle(path);
        if (kit && colour0 && g.triangles()) {
            Wide(colour0, 4); const auto& set = kit->sets[Clamp(extra.set, 0, (double)kit->sets.size() - 1)]; std::vector<int> of(n), used;
            weights.assign(n * 4, 255); tint.assign(n * 4, 0);
            for (size_t i = 0; i < n; i++) { of[i] = set[std::min<size_t>(Byte(colour0->at(i, 3)), set.size() - 1)]; for (int c = 0; c < 3; c++) weights[i * 4 + 1 + c] = Byte(colour0->at(i, c)); }      // the rest: where it wears
            used = of; std::sort(used.begin(), used.end()); used.erase(std::unique(used.begin(), used.end()), used.end());
            for (size_t i = 0; i < n; i++) tint[i * 4 + 3] = (uint8_t)(std::lower_bound(used.begin(), used.end(), of[i]) - used.begin());
            Vals v; for (int u : used) for (float x : kit->mats[u]) v.push_back(x); part.set("vehicle", Nums(v)); part.set("vehiclemaps", Hexes(maps));
            if (has(PAINT_NORMAL)) tex[NORMAL_MAP] = id(PAINT_NORMAL);
            part.set("plain", Yes(true));
        }
    }
    auto minAlpha = [&](const Stream& c) { float m = 1e9f; for (size_t i = 0; i < n; i++) m = std::min(m, c.at(i, 3)); return m; };
    double overlayWeight = 0; Vals overlayScale, overlayOffset; Vals two;
    const bool terrain = std::all_of(std::begin(TERRAIN_LAYERS), std::end(TERRAIN_LAYERS), has) && colour1;
    if (has(DIFFUSE)) {
        part.set("diffuse", Hex(id(DIFFUSE)));
        if (has(OVERLAY) && hasUV && g.get(UV1)) {
            overlayWeight = Clamp(s.one(OVERLAY_LEVEL, 1) * s.one(OVERLAY_OPACITY, 1), 0, 1);
            if (overlayWeight > 0) {
                part.set("overlay", Hex(id(OVERLAY))); part.set("overlaymode", Num(s.one(OVERLAY_MODE, 0) != 0));
                overlayScale = s.get(OVERLAY_SCALE, {1, 1}); overlayOffset = s.get(OVERLAY_OFFSET, {0, 0});
            }
        }
    } else if (terrain) {
        // four colour layers, a weight each (colour1.rgb, colour2.a) or the lookup texture's where colour1.a is 0
        std::vector<uint64_t> l, k; for (uint32_t t : TERRAIN_LAYERS) l.push_back(id(t)); for (uint32_t t : TERRAIN_MATERIALS) k.push_back(id(t));
        part.set("layers", Hexes(l)); part.set("mats", Hexes(k)); if (has(BLEND_NOISE)) part.set("noise", Hex(id(BLEND_NOISE)));
        const Stream* colour2 = Wide(g.get(COLOUR2), 4); Wide(colour1, 4); Wide(colour0, 4);
        weights.assign(n * 4, 0); tint.assign(n * 4, 255); if (colour0) tintOff.resize(n);
        for (size_t i = 0; i < n; i++) {
            for (int c = 0; c < 3; c++) weights[i * 4 + c] = Byte(colour1->at(i, c));
            tint[i * 4 + 3] = Byte(colour1->at(i, 3)); if (colour2) weights[i * 4 + 3] = Byte(colour2->at(i, 3));
            if (colour0) { for (int c = 0; c < 3; c++) tint[i * 4 + c] = Byte(colour0->at(i, c)); tintOff[i] = Byte(colour0->at(i, 3)); }
        }
        const Vals k64 = TerrainConstants(s); part.set("terrain", Nums(k64));
        if (has(TINT_TEXTURE) && *std::max_element(k64.begin() + 16, k64.begin() + 20) > 0) part.set("tinttex", Hex(id(TINT_TEXTURE)));
    } else if (has(PAINT_BASE) && colour1 && colour0 && !(two = TwoLayerConstants(s, has(PAINT_GRIME))).empty()) {
        // two layers: colour1.r times the mask blends the second over the first, the palette colours each by its own amount, dirt by colour0.a
        int count = 2; for (auto& t : MORE_TEXTURES) count += has(t[0]);
        std::vector<uint64_t> l; for (uint32_t t : PAINT_LAYERS) l.push_back(id(t)); l.push_back(id(PAINT_GRIME));
        part.set("layers", Hexes(l)); part.set("paint", Yes(true)); Wide(colour0, 4); Wide(colour1, 4);
        weights.assign(n * 4, 255); tint.assign(n * 4, 255); tintOff.resize(n);
        for (size_t i = 0; i < n; i++) { weights[i * 4] = Byte(colour1->at(i, 0)); tint[i * 4 + 3] = Byte(colour0->at(i, 3)); tintOff[i] = Byte(colour1->at(i, 1)); }
        const bool own[2] = {s.one(TWO_LAYER_first0, 1) == 1, s.one(TWO_LAYER_first1, 1) == 1};
        if (has(PALETTE)) if (const Palette* pal = palette(id(PALETTE))) {
            const bool a = count > 2 || own[0], b = count <= 2 && own[1];         // (more layers: any may take either, the shader picks)
            for (size_t i = 0; i < n; i++) { const float e0 = colour0->at(i, 2), e1 = colour1->at(i, 3); memcpy(&weights[i * 4 + 1], Tint(*pal, a ? e0 : e1), 3); memcpy(&tint[i * 4], Tint(*pal, b ? e0 : e1), 3); }
            part.set("palette", Yes(true));
            if (two[18] > 0) {
                if (two[16] > 0 && has(PAINT_MATERIAL0)) part.set("noise", Hex(id(PAINT_MATERIAL0)));
                if (two[17] > 0 && has(PAINT_MATERIAL1)) part.set("tinttex", Hex(id(PAINT_MATERIAL1)));
            }
        }
        if (count > 2) {
            std::vector<uint64_t> a, b; for (auto& t : MORE_TEXTURES) { a.push_back(id(t[0])); a.push_back(id(t[1])); b.push_back(id(t[3])); }
            part.set("mats", Hexes(a)); part.set("matmaps", Hexes(b)); Add(two, LayeredConstants(s, own[0], own[1], count));
        }
        if ((shader == EDGE_BLEND || shader == WET_PATCH) && minAlpha(*colour0) < 0.98f) { part.set("valpha", Yes(true)); part.set("fade", Yes(true)); two[3] = 0; }     // a strip that fades out, not dirt
        if (In(shader, TWO_LAYER_DECALS)) part.set("adecal", Yes(true));
        part.set("twolayer", Nums(two));
    } else if (has(PAINT_BASE) && has(PAINT_LAYERS[1])) {
        // clean paint, weathered paint by a mask, and what is under it by colour1.r
        const uint64_t mask = id(PAINT_LAYERS[2]); json::Value l = Arr();
        l.arr = {Hex(id(PAINT_BASE)), Hex(id(has(PAINT_LAYERS[2]) ? PAINT_LAYERS[1] : PAINT_BASE)), has(PAINT_LAYERS[2]) ? Hex(mask) : Text("0"), Hex(id(PAINT_GRIME))};
        part.set("layers", std::move(l)); part.set("paint", Yes(true));
        weights.assign(n * 4, 255); for (size_t i = 0; i < n; i++) weights[i * 4] = has(PAINT_GRIME) && colour1 ? Byte(colour1->at(i, 0)) : 0;
        if (colour0) Wide(colour0, 4);
        if (has(PALETTE) && colour0) if (const Palette* pal = palette(id(PALETTE))) { for (size_t i = 0; i < n; i++) memcpy(&weights[i * 4 + 1], Tint(*pal, colour0->at(i, 2)), 3); part.set("palette", Yes(true)); }
        if ((shader == EDGE_BLEND || shader == WET_PATCH) && colour0 && minAlpha(*colour0) < 0.98f) {
            for (size_t i = 0; i < n; i++) weights[i * 4] = Byte(colour0->at(i, 3));
            part.set("valpha", Yes(true)); part.set("fade", Yes(true));
        }
        if (shader == LAYERED_DECAL) part.set("adecal", Yes(true));
    } else if (has(SIGN_MASK)) part.set("diffuse", Hex(id(SIGN_MASK)));
    else if (has(PAINT_BASE)) part.set("diffuse", Hex(id(PAINT_BASE)));

    if (weights.empty() && !part.has("layers") && has(PALETTE) && colour0) if (const Palette* pal = palette(id(PALETTE))) {      // their textures are grey
        Wide(colour0, 3); weights.assign(n * 4, 0); for (size_t i = 0; i < n; i++) memcpy(&weights[i * 4 + 1], Tint(*pal, colour0->at(i, 2)), 3);
        part.set("palette", Yes(true)); if (blank && !part.has("diffuse") && !part.has("sdf") && !decal) part.set("plain", Yes(true));
    }
    if (shader == CLOTH && weights.empty() && !part.has("diffuse")) for (auto& c : CLOTHS) if (path.substr(path.rfind('/') + 1) == c.model) {
        weights.assign(n * 4, 0); for (size_t i = 0; i < n; i++) memcpy(&weights[i * 4 + 1], c.rgb, 3);
        part.set("palette", Yes(true)); part.set("plain", Yes(true));
    }
    Vals second = noOne ? Vals(3, 1.0) : s.get(SECOND_COLOUR, Vals(3, 1.0)); if (second.size() < 3) throw NotHere("second colour"); second.resize(3);
    if ((part.has("diffuse") || part.has("plain")) && !part.has("layers") && isOne(PALETTE_MASKED) &&
        (part.on("palette") || (value(PALETTE_SHARPEN, 0) > 0 && *std::min_element(second.begin(), second.end()) < 1))) {
        part.set("tintmask", Nums({value(PALETTE_MASKED, 0), value(PALETTE_SHARPEN, 0)}));
        if (value(PALETTE_MASKED, 0) > 0 && has(MATERIAL_MASK)) part.set("masktex", Hex(id(MATERIAL_MASK)));
    }
    Vals more; for (double x : second) more.push_back(x <= 0.04045 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4));
    Add(more, {value(NORMAL_STRENGTH, 1), 0, 1, 1, 0, 0, 1, 0, 0, opacity, (double)In(shader, CUTOUTS), relief, 0});
    const bool bare = decal && relief > 0 && hasUV && has(NORMAL_MAP) && !part.has("diffuse") && !part.has("layers") && !part.has("sdf") && !part.has("water");      // relief alone
    if (isOne(FOLIAGE[0]) || isOne(FOLIAGE[1])) { more[13] = 2; for (int i = 0; i < 3; i++) more[4 + i] = value(FOLIAGE_EDGE[i], 0); more[9] = value(FOLIAGE_GAIN, 1); }
    if (In(shader, TERRAIN_DECALS) && (part.has("diffuse") || bare)) {
        const double t[] = {value(TD_LOW, 0), value(TD_HIGH, 1), 1 + 19 * value(TD_SHARP, 0), value(TD_IGNORE_ALPHA, 1) != 0 ? 1.0 : 2.0, value(TD_AMOUNT, 0), value(TD_GAIN, 1), value(TD_KEEPS_COLOUR, 0), value(TD_BY_ALPHA, 0)};
        std::copy(t, t + 8, more.begin() + 4);
        if (has(MATERIAL_MASK)) { part.set("tintmask", Nums({1, 0})); part.set("masktex", Hex(id(MATERIAL_MASK))); }
    }
    if ((part.has("diffuse") && !part.has("sdf") && !part.has("layers")) || part.has("twolayer") || part.has("terrain")) {
        const Vals fine = DetailConstants(s, part.has("terrain"), part.has("twolayer") ? (part.has("mats") ? 4 : 2) : 1);
        if (!fine.empty() && hasUV) {
            part.set("detail", Nums(fine));
            if (part.has("twolayer")) { const std::pair<const char*, uint32_t> at[] = {{"noise", PAINT_MATERIAL0}, {"tinttex", PAINT_MATERIAL1}}; for (int i = 0; i < 2; i++) if (std::min(fine[16 + 4 * i], fine[17 + 4 * i]) < 0 && has(at[i].second)) part.set(at[i].first, Hex(id(at[i].second))); }
            else if (!part.has("terrain") && std::min(fine[16], fine[17]) < 0) { if (has(MATERIAL_MASK)) part.set("masktex", Hex(id(MATERIAL_MASK))); else part.del("detail"); }
        }
    }
    if (more != Vals{1, 1, 1, 1, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 0, 0} && (part.has("diffuse") || part.has("twolayer") || part.has("plain") || bare)) part.set("material", Nums(more));
    if (bare) part.set("fade", Yes(true));
    if ((part.has("diffuse") || bare) && !part.has("layers") && colour0) {
        // colour0.a: a decal's opacity, the overlay's weight; elsewhere dirt
        Wide(colour0, 4);
        if (part.has("overlay")) { if (weights.empty()) weights.assign(n * 4, 255); const float w = (float)overlayWeight; for (size_t i = 0; i < n; i++) weights[i * 4] = Byte(colour0->at(i, 3) * w); }
        else if (!has(OVERLAY) && (decal || minAlpha(*colour0) < 0.98f)) {
            if (weights.empty()) weights.assign(n * 4, 255);
            for (size_t i = 0; i < n; i++) weights[i * 4] = Byte(colour0->at(i, 3));
            part.set("valpha", Yes(true)); part.set("fade", Yes(decal));
        }
    }
    if (decal && !bare && !part.has("diffuse") && !part.has("layers") && !part.has("sdf")) return false;
    if (flow) {
        // colour0.a: opacity, colour0.b: palette entry; colour2: foam, how far it sways along the normal and the tangent
        auto fid = [&](uint32_t t) { auto it = flowTex.find(t); return it == flowTex.end() ? 0 : it->second; };
        const Stream* colour2 = Wide(g.get(COLOUR2), 3); weights.assign(n * 4, 255); tint.assign(n * 4, 0);
        if (colour0) {
            Wide(colour0, 4); const Palette* pal = flowTex.count(PALETTE) ? palette(fid(PALETTE)) : nullptr;
            for (size_t i = 0; i < n; i++) { weights[i * 4] = Byte(colour0->at(i, 3)); if (pal) memcpy(&weights[i * 4 + 1], Tint(*pal, colour0->at(i, 2)), 3); }
        }
        if (colour2) for (size_t i = 0; i < n; i++) for (int c = 0; c < 3; c++) tint[i * 4 + c] = Byte(colour2->at(i, c));
        if (shader == FLOW_FALL && hasUV) { if (flowTex.count(DIFFUSE)) part.set("diffuse", Hex(fid(DIFFUSE))); if (flowTex.count(FLOW_TEXTURE1)) part.set("overlay", Hex(fid(FLOW_TEXTURE1))); }
    }
    if ((part.has("diffuse") || part.has("plain")) && has(METAL_MAP) && shader != CLOTH && !decal && !part.has("layers") && !part.has("sdf") && !part.has("water")) part.set("metalmap", Hex(id(METAL_MAP)));
    if (part.has("twolayer") && !part.on("fade") && has(PAINT_GLOSS0) && has(PAINT_GLOSS1)) { part.set("metalmap", Hex(id(PAINT_GLOSS0))); part.set("metalmap1", Hex(id(PAINT_GLOSS1))); }
    Vals glow;
    const bool glowPlain = In(shader, GLOW_IS_PLAIN), glowSign = In(shader, GLOW_IS_SIGN);
    if (!part.has("layers") && !part.has("water") && !part.has("flow") && hasUV && (has(GLOW_MAP) || glowPlain || glowSign)) {
        json::Value map;
        if (glowPlain && has(DIFFUSE)) { map = Hex(id(DIFFUSE)); glow = s.get(GLOW_PLAIN[1], {1, 1, 1}); Add(glow, {s.one(GLOW_PLAIN[0], 0), 1, 1, 1, 0, 0, 1, 0, -1}); }
        else if (glowSign && part.has("diffuse")) { map = part.v["diffuse"]; glow = {1, 1, 1, std::min(s.one(GLOW_SIGN, 0), 2000.0), 1, 1, 1, 0, 0, 1, 0, -1}; }
        else if (s.find(GLOW_colour) && has(GLOW_MAP)) {
            map = Hex(id(GLOW_MAP)); glow = s.get(GLOW_colour); glow.resize(std::min<size_t>(glow.size(), 3)); glow.push_back(s.one(GLOW_strength, 0));
            Vals p = s.get(GLOW_power, {1, 1, 1}); p.resize(std::min<size_t>(p.size(), 3)); Add(glow, p); Add(glow, {s.one(GLOW_view, 0), nearbyint(s.one(GLOW_uv, 0))});
            Vals t = s.get(GLOW_turn, {1, 0}); t.resize(std::min<size_t>(t.size(), 2)); Add(glow, t); glow.push_back(s.one(GLOW_day, -1));
            if (const Stream* c = Wide(g.get(COLOUR1), 3); c && tint.empty()) {      // the second vertex colour is the light's: neon tubes, rooms behind windows
                tint.assign(n * 4, 255); for (size_t i = 0; i < n; i++) for (int k = 0; k < 3; k++) tint[i * 4 + k] = Byte(c->at(i, k));
                if (std::all_of(tint.begin(), tint.end(), [](uint8_t v) { return v == 255; })) tint.clear(); else part.set("glowtint", Yes(true));
            }
            if (glow.size() == 12 && In(shader, GLOW_SCREEN_SHADERS) && has(GLOW_SCREEN) && g.get(UV1)) {
                glow[8] = 2; part.set("glowscreen", Hex(id(GLOW_SCREEN)));
                if (has(GLOW_OVER) && g.get(UV2)) {
                    Vals v = s.get(GLOW_OVER_SPEED, {0, 0}); v.resize(2); v.push_back(nearbyint(s.one(GLOW_OVER_MODE, 0)));
                    part.set("glowover", Hex(id(GLOW_OVER))); part.set("glowslide", Nums(v));
                }
            }
        }
        if (!glow.empty()) {
            if (glow.size() != 12) throw NotHere("glow constants");
            if (std::all_of(glow.begin(), glow.end(), [](double v) { return std::isfinite(v); }) && std::max(glow[3], glow[11]) > 0) { part.set("glowmap", map); part.set("glow", Nums(glow)); } else glow.clear();
        }
    }
    part.set("weights", Yes(!weights.empty())); part.set("tint", Yes(!tint.empty()));

    std::vector<uint64_t> maps; auto all = [&](auto& list) { return std::all_of(std::begin(list), std::end(list), has); };
    if (flow) { for (uint32_t t : {FLOW_NORMAL, FLOW_NORMAL1}) if (auto it = flowTex.find(t); it != flowTex.end()) maps.push_back(it->second); }
    else if (part.has("sdf")) {}
    else if (part.has("layers") && !part.on("paint") && all(TERRAIN_NORMALS)) for (uint32_t t : TERRAIN_NORMALS) maps.push_back(id(t));
    else if (part.has("twolayer") && has(PAINT_NORMAL)) {
        const bool many = part.has("mats"); auto add = [&](uint32_t t) { if (has(t)) maps.push_back(id(t)); else if (many) maps.push_back(id(PAINT_NORMAL)); };
        add(PAINT_NORMAL); add(PAINT_NORMAL1); if (many) for (auto& t : MORE_TEXTURES) add(t[2]);
    }
    else if (part.on("paint") && has(PAINT_NORMAL)) maps.push_back(id(PAINT_NORMAL));
    else if (has(NORMAL_MAP) && (part.has("diffuse") || part.has("layers") || part.has("plain") || bare)) maps.push_back(id(NORMAL_MAP));
    std::vector<int8_t> tangent;
    if (!maps.empty() && hasUV) if (const Stream* t = Wide(g.get(TANGENT), 3)) {
        tangent.resize(n * 4);
        for (size_t i = 0; i < n; i++) { for (int c = 0; c < 3; c++) tangent[i * 4 + c] = (int8_t)std::min(std::max(nearbyintf(t->at(i, c) * 127), -127.0f), 127.0f); tangent[i * 4 + 3] = t->k > 3 && t->at(i, 3) < 0 ? -127 : 127; }
        part.set("normals", Hexes(maps));
    }
    part.set("tangent", Yes(!tangent.empty()));

    const bool paintOnly = part.on("paint") && !part.has("twolayer");
    const Stream* uv1 = hasUV && (part.has("layers") || part.has("overlay") || part.has("flow") || (!glow.empty() && glow[8] != 0)) ? g.get(UV1) : nullptr; Stream moved;
    if (uv1 && paintOnly && CollapsedArea(g.pos, g.idx, *uv1) > CollapsedArea(g.pos, g.idx, *uvs)) uv1 = nullptr;
    if (uv1 && part.on("fade") && paintOnly) uv1 = nullptr;                       // trim sheets lie along the strip by texcoord0
    if (uv1 && part.has("layers") && !part.has("terrain") && !part.has("twolayer")) {
        const auto [s1, d1] = Stretched(g.pos, g.idx, *uv1);
        if (s1 > 0.1) { const auto [s0, d0] = Stretched(g.pos, g.idx, *uvs); if (s0 < s1 - 0.1 && d1 > 0 && 0.0625 < d0 / d1 && d0 / d1 < 16) uv1 = nullptr; }
    }
    if (uv1 && part.has("overlay") && !part.has("flow") && (overlayScale != Vals{1, 1} || overlayOffset != Vals{0, 0})) {
        if (overlayScale.size() != 2 || overlayOffset.size() != 2) throw NotHere("overlay place");
        const float sx = (float)overlayScale[0], sy = (float)overlayScale[1], ox = (float)overlayOffset[0], oy = (float)overlayOffset[1];
        moved.k = 2; moved.n = n; moved.v.resize(n * 2);
        for (size_t i = 0; i < n; i++) { moved.v[i * 2] = uv1->at(i, 0) * sx + ox; moved.v[i * 2 + 1] = 1 - (1 - uv1->at(i, 1)) * sy + oy; }
        uv1 = &moved;
    }
    const Stream* uv2 = (part.has("terrain") || part.has("glowover")) && hasUV ? g.get(UV2) : nullptr;
    // A room behind the glass: where in it a point lies (texcoord2), its measures (colour2, texcoord3), which way is along the wall
    struct Behind { int8_t t[4]; uint8_t c[4]; float uv[2]; }; std::vector<Behind> behind;
    if (In(shader, ROOM_SHADERS) && hasUV && !decal && !part.on("fade") && (part.has("diffuse") || part.has("twolayer")) && has(ROOM_TEXTURES[0]) && has(ROOM_TEXTURES[1])) {
        const Stream *t = g.get(TANGENT1), *c = g.get(COLOUR2), *m = g.get(UV3), *at = g.get(UV2); if (!t) t = g.get(TANGENT);
        if (t && c && m && at && t->k > 2 && c->k > 3 && m->k > 1 && at->k > 1) {
            behind.resize(n); uv2 = at;
            for (size_t i = 0; i < n; i++) {
                Behind& b = behind[i]; for (int k = 0; k < 3; k++) b.t[k] = (int8_t)std::min(std::max(nearbyintf(t->at(i, k) * 127), -127.0f), 127.0f); b.t[3] = t->k > 3 && t->at(i, 3) < 0 ? -127 : 127;
                for (int k = 0; k < 4; k++) b.c[k] = Byte(c->at(i, k)); b.uv[0] = m->at(i, 0); b.uv[1] = m->at(i, 1);
            }
            Vals k; for (auto& x : ROOM_CONSTANTS) { Vals v = s.get(x.name); v.resize(x.size, x.def); Add(k, v); }
            for (double& x : k) if (!std::isfinite(x)) x = 0;
            k.resize(24); part.set("room", Nums(k)); part.set("roomtex", Hexes({id(ROOM_TEXTURES[0]), id(ROOM_TEXTURES[1]), id(ROOM_TEXTURES[2])}));
        }
    }
    part.set("uv1", Yes(uv1 != nullptr)); part.set("uv2", Yes(uv2 != nullptr)); part.set("tintoff", Yes(!tintOff.empty()));
    part.set("bucket", Num(s.bucket & 0x7F));
    Put(blob, g.pos.data(), n * 3); Put(blob, normals.data(), n * 3);
    if (hasUV) PutUV(blob, *uvs); if (uv1) PutUV(blob, *uv1); if (uv2) PutUV(blob, *uv2);
    Put(blob, weights.data(), weights.size()); Put(blob, tangent.data(), tangent.size()); Put(blob, tint.data(), tint.size());
    if (!tintOff.empty()) { tintOff.resize((n + 3) & ~(size_t)3); Put(blob, tintOff.data(), tintOff.size()); }
    Put(blob, behind.data(), behind.size());
    Put(blob, g.idx.data(), g.idx.size());
    return true;
}

// ============================================================ outside
NativeMeshes::NativeMeshes(const world_index::Paths& paths) : i_(std::make_unique<Impl>(paths)) {}
void NativeMeshes::Plants(PlantPaths p) { std::lock_guard<std::mutex> l(i_->plantsM); i_->plants = std::move(p); }
special::Special& NativeMeshes::special() { return i_->special; }
rpf9::Archives& NativeMeshes::files() { return i_->files; }
NativeMeshes::~NativeMeshes() = default;
Reply NativeMeshes::Mesh(const Want& w) { return i_->Mesh(w); }
bool NativeMeshes::Box(const std::string& path, float* lo, float* hi) {
    const Member m = i_->Get(path); const auto ds = Impl::Drawables(m); if (ds.empty()) return false;
    bool any = false;
    auto levels = Impl::Levels(*m.r, ds[0]);
    for (auto& ref : levels[0]) {
        const Geometry g(*m.r, ref.geometry);
        for (size_t i = 0; i < g.pos.size(); i++) { const int a = (int)(i % 3); const bool first = !any && i < 3; lo[a] = first ? g.pos[i] : std::min(lo[a], g.pos[i]); hi[a] = first ? g.pos[i] : std::max(hi[a], g.pos[i]); }
        any |= !g.pos.empty();
    }
    return any;
}
std::vector<raw::Model> raw::Models(const Resource& r, int version, int lod, bool looks) {
    std::vector<raw::Model> out; std::vector<std::pair<size_t, raw::Model>> ds;
    if (version == 2) ds.push_back({0, {}}); else if (version == 3) { if (const size_t d = r.deref(0x18); d != None) ds.push_back({d, {}}); }
    else if (version == 4) { const size_t h = r.deref(0x20); const auto items = r.array(0x30); for (size_t i = 0; i < items.size(); i++) if (items[i] != None) ds.push_back({items[i], {h != None, h != None ? r.u32(h + 4 * i) : 0}}); } else throw std::runtime_error("not a model");
    for (auto& [d, m] : ds) {
        for (auto& [level, refs] : NativeMeshes::Impl::Levels(r, d)) {
            std::vector<size_t> seen;
            for (auto& ref : refs) {
                Geometry g(r, ref.geometry); if (lod >= 0 && level != lod) continue; size_t k = std::find(seen.begin(), seen.end(), ref.model) - seen.begin(); if (k == seen.size()) seen.push_back(ref.model);
                raw::Part p{level, (int)k, ref.index}; if (looks) {
                    if (const Stream* n = g.get(NORMAL); n && n->k >= 3) for (size_t i = 0; i < n->n; i++) p.nrm.insert(p.nrm.end(), &n->v[i * n->k], &n->v[i * n->k] + 3);
                    if (const Stream* u = g.get(UV0); u && u->k >= 2) for (size_t i = 0; i < u->n; i++) p.uv.insert(p.uv.end(), &u->v[i * u->k], &u->v[i * u->k] + 2);
                    try { const Shader s(r, d, ref.model, ref.index); if (auto it = s.tex.find(DIFFUSE); it != s.tex.end()) p.diffuse = it->second; } catch (std::exception&) {}
                } p.pos = std::move(g.pos); p.idx = std::move(g.idx); m.parts.push_back(std::move(p));
            }
        }
        out.push_back(std::move(m));
    }
    return out;
}
int raw::Lods(const Resource& r, int version) {
    int most = 0; std::vector<size_t> ds; if (version == 2) ds = {0}; else if (version == 3) { if (const size_t d = r.deref(0x18); d != None) ds = {d}; } else for (size_t d : r.array(0x30)) if (d != None) ds.push_back(d);
    for (size_t d : ds) { static const int at[] = {0x50, 0x58, 0x60, 0x68}; for (int l = 0; l < 4; l++) if (const size_t list = r.deref(d + at[l]); list != None) for (size_t x : r.array(list)) if (x != None) most = std::max(most, l + 1); } return std::max(most, 1);
}
std::vector<std::pair<std::vector<float>, std::vector<int>>> raw::VertexSets(const Resource& r) {
    std::vector<std::pair<std::vector<float>, std::vector<int>>> o; for (size_t b : r.array(0x10)) if (b != None) { Geometry g(r); g.Vertices(b); std::vector<int> s; for (int i = 0; i < 52; i++) if (r.u8(g.format + 0xD0 + i)) s.push_back(i); o.push_back({std::move(g.pos), std::move(s)}); } return o;
}
std::vector<raw::Bone> raw::Bones(const Resource& r, size_t d) {
    std::vector<Bone> out; std::vector<size_t> all = {r.deref(d + 0x18)}; if (const size_t more = r.deref(d + 0xA0); more != None) for (int i = 0, n = r.u16(d + 0x9C); i < n; i++) all.push_back(r.deref(more + i * 8));
    for (size_t s : all) if (s != None) {
        const int n = r.u16(s + 0x6C), first = (int)out.size(); if (!n) continue; const size_t rec = r.must(s + 0x28), local = r.must(s + 0x38), up = r.must(s + 0x40);
        for (int i = 0; i < n; i++) {
            Bone b; const size_t at = rec + i * 80; b.hash = r.u32(at + 0x1C); b.attach = r.u32(at + 0x2C); const uint16_t p = r.u16(up + i * 2); b.parent = p == 0xFFFF ? -1 : first + p;
            if (size_t t = r.deref(at + 0x30); t != None) for (char c; b.name.size() < 100 && (c = (char)r.u8(t)) != 0; t++) b.name += isalnum((unsigned char)c) || c == '_' ? c : '_'; if (b.name.empty()) b.name = "bone_" + std::to_string(b.hash);
            for (int k = 0; k < 16; k++) b.local[k] = k % 4 == 3 ? (k == 15 ? 1.0f : 0.0f) : r.f32(local + i * 64 + k * 4); out.push_back(std::move(b));
        }
    }
    return out;
}
std::vector<raw::Worn> raw::Wearable(const Resource& r, std::vector<Bone>* bones) {
    std::vector<raw::Worn> out;
    for (size_t d : r.array(0x30)) if (d != None) {
        const auto levels = NativeMeshes::Impl::Levels(r, d); if (levels.empty()) continue;
        for (auto& ref : levels.begin()->second) {
            Geometry g(r, ref.geometry); raw::Worn w; const size_t n = g.size();
            auto take = [&](int slot, int k, std::vector<float>& o) { if (const Stream* s = g.get(slot); s && s->k >= k) { o.reserve(n * k); for (size_t i = 0; i < n; i++) o.insert(o.end(), &s->v[i * s->k], &s->v[i * s->k] + k); } };
            take(NORMAL, 3, w.nrm); take(UV0, 2, w.uv); take(UV1, 2, w.uv1);
            if (w.nrm.empty()) w.nrm = SmoothNormals(g.pos, g.idx); if (w.uv.empty()) w.uv.assign(n * 2, 0.0f); if (w.uv1.empty()) w.uv1 = w.uv;
            const Shader s(r, d, ref.model, ref.index); w.shader = s.hash; w.tex = s.tex; if (bones) if (const size_t list = r.deref(ref.model + 0x28); list != None) { const int k = r.u16(ref.model + 0x14); for (int i = 0; i < k; i++) w.bones.push_back(r.u32(list + i * 4)); g.Skin(k, w.joints, w.weights); }
            w.pos = std::move(g.pos); w.idx = std::move(g.idx); out.push_back(std::move(w));
        }
        if (bones) try { *bones = Bones(r, d); } catch (...) {}      // it can still be looked at
        break;
    }
    return out;
}
std::vector<float> raw::Normals(const std::vector<float>& p, const std::vector<uint32_t>& i) { return SmoothNormals(p, i); }

static std::wstring g_toc;
void NativeMeshes::TocDir(const std::wstring& folder) { g_toc = folder; }
std::wstring NativeMeshes::TocDir() {
    if (!g_toc.empty()) return g_toc;
    if (const wchar_t* t = _wgetenv(L"RPF9_TOC_DIR")) return t;
    const wchar_t* home = _wgetenv(L"USERPROFILE"); return (fs::path(home ? home : L".") / L".cache" / L"openvi" / L"toc").wstring();
}

void json::Write(const json::Value& v, std::string& o) {
    char b[40];
    switch (v.type) {
    case json::Value::Bool: o += v.b ? "true" : "false"; break;
    case json::Value::Number: if (std::isnan(v.n)) o += "NaN"; else if (std::isinf(v.n)) o += v.n < 0 ? "-Infinity" : "Infinity"; else { snprintf(b, sizeof b, "%.17g", v.n); o += b; } break;
    case json::Value::String: o += json::Quote(v.s); break;
    case json::Value::Array: o += '['; for (size_t i = 0; i < v.arr.size(); i++) { if (i) o += ','; json::Write(v.arr[i], o); } o += ']'; break;
    case json::Value::Object: o += '{'; for (size_t i = 0; i < v.obj.size(); i++) { if (i) o += ','; o += json::Quote(v.obj[i].first) + ':'; json::Write(v.obj[i].second, o); } o += '}'; break;
    default: o += "null";
    }
}

int NativeCheck(const world_index::Paths& paths, const std::wstring& list, const std::wstring& out, int threads) {
    using Clock = std::chrono::steady_clock; const auto t0 = Clock::now();
    fs::create_directories(out); std::ofstream log(fs::path(out) / L"log.txt");
    try {
        NativeMeshes meshes(paths); log << "opened in " << std::chrono::duration<double>(Clock::now() - t0).count() << " s\n";
        std::vector<NativeMeshes::Want> models; std::ifstream f(list); std::string line;       // path, drawable, sign (JSON), d: with details
        while (std::getline(f, line)) {
            std::vector<std::string> c(1); for (char x : line) if (x == '\t') c.emplace_back(); else if (x != '\r') c.back() += x;
            if (c.size() > 1) { c.resize(4); models.push_back({c[0], atoi(c[1].c_str()), 0, c[2], !c[3].empty(), !c[3].empty()}); }
        }
        std::atomic<size_t> next = 0; std::atomic<int64_t> us = 0; std::vector<std::thread> pool; const auto t1 = Clock::now();
        for (int k = 0; k < std::max(1, threads); k++) pool.emplace_back([&] {
            for (size_t i; (i = next++) < models.size();) {
                Reply r; std::string text; const auto t = Clock::now();
                try { r = meshes.Mesh(models[i]); us += std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t).count(); json::Write(r.head, text); }
                catch (NotHere& e) { text = std::string("{\"bridge\":") + json::Quote(e.what()) + "}"; } catch (std::exception& e) { text = std::string("{\"error\":") + json::Quote(e.what()) + "}"; }
                std::ofstream(fs::path(out) / (std::to_wstring(i) + L".json"), std::ios::binary) << text;
                std::ofstream(fs::path(out) / (std::to_wstring(i) + L".bin"), std::ios::binary).write((const char*)r.bin.data(), (std::streamsize)r.bin.size());
            }
        });
        for (auto& t : pool) t.join();
        log << models.size() << " models, wall " << std::chrono::duration<double>(Clock::now() - t1).count() << " s, mean " << us / 1000.0 / std::max<size_t>(1, models.size()) << " ms\n";
    } catch (std::exception& e) { log << "failed: " << e.what() << "\n"; return 1; }
    return 0;
}
