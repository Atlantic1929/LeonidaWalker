// The other files of the archives as trees: models, physics, particles, motions, ray tracing structures and so on. Ported from OpenVI's
// readers (rpf9_fragment.py, rpf9_motion.py ...), whose heads say how each layout was found; field names are theirs.
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>

#include "decode.h"
#include "json.h"
#include "native_mesh.h"
#include "rpf9.h"
#include "texdict.h"

namespace fs = std::filesystem;
namespace decode {
using tree::V; using tree::HexOf; using rpf9::Resource;
constexpr size_t None = Resource::None;
[[noreturn]] static void Fail(const std::string& s) { throw std::runtime_error(s); }

Names LoadNames(const std::wstring& file) {
    Names n; std::ifstream f(fs::path(file), std::ios::binary); if (!f) return n; std::string line;                      // a line for each: "0x1234": "name",
    while (std::getline(f, line)) {
        const size_t a = line.find("\"0x"), b = line.find("\": \""); if (a == std::string::npos || b == std::string::npos) continue; const size_t e = line.rfind('"'); if (e < b + 4) continue;
        std::string s = line.substr(b + 4, e - b - 4); if (s.find('\\') != std::string::npos) try { s = json::Parse("\"" + s + "\"").s; } catch (std::exception&) {} n[strtoull(line.c_str() + a + 1, nullptr, 16)] = std::move(s);
    }
    return n;
}

// ============================================================ helpers
struct R {
    const Bytes& d; const Resource& r; R(const Resource& x) : d(x.data), r(x) {}
    uint8_t u8(size_t a) const { return r.u8(a); } uint16_t u16(size_t a) const { return r.u16(a); } uint32_t u32(size_t a) const { return r.u32(a); } uint64_t u64(size_t a) const { return r.u64(a); } double f(size_t a) const { return r.f32(a); }
    double half(size_t a) const { const uint16_t h = u16(a); const int e = h >> 10 & 31, m = h & 1023; const double v = e == 31 ? (m ? NAN : INFINITY) : e ? ldexp(1024.0 + m, e - 25) : ldexp((double)m, -24); return h >> 15 ? -v : v; }
    size_t ptr(size_t a) const { return r.deref(a); }
    V P(size_t a) const { const size_t p = ptr(a); return p == None ? V() : V((int64_t)p); }              // where a pointer leads, as a number
    V fl(size_t a, int n) const { V v = V::list(); for (int i = 0; i < n; i++) v.add(f(a + 4 * i)); return v; }
    V ints(size_t a, size_t n) const { V v = V::list(); if (n) r.Need(a, 4 * n); for (size_t i = 0; i < n; i++) { if (i >= tree::kMost) { v.more = n - i; break; } v.add(u32(a + 4 * i)); } return v; }
    static V Latin(const uint8_t* p, size_t n) { std::string s; for (size_t i = 0; i < n; i++) if (p[i] < 0x80) s += (char)p[i]; else { s += (char)(0xC0 | p[i] >> 6); s += (char)(0x80 | (p[i] & 63)); } return s; }
    V textAt(size_t p, size_t most = ~(size_t)0) const { if (p >= d.size()) return ""; const size_t n = std::min(most, d.size() - p); const void* e = memchr(&d[p], 0, n); return Latin(&d[p], e ? (const uint8_t*)e - &d[p] : n); }
    V text(size_t a) const { const size_t p = ptr(a); return p == None ? V() : textAt(p); }
    V bytes(size_t a, size_t n) const { r.Need(a, n); return tree::RawHex(&d[a], std::min<size_t>(n, 64)) + (n > 64 ? "..." : ""); }
    // a list {pointer, u16 count}; f(where an item is)
    template <class F> V array(size_t at, size_t stride, F each, size_t countAt = None, bool wide = false, bool strict = false) const {
        const size_t base = ptr(at), c = countAt == None ? at + 8 : countAt, n = wide ? u32(c) : u16(c); V v = V::list(); if (base == None) { if (n && strict) Fail("array at " + HexOf(at) + " has " + std::to_string(n) + " items and no pointer"); return v; }
        if (n > (d.size() - base) / stride) Fail("array at " + HexOf(at) + " runs past the resource");
        for (size_t i = 0; i < n; i++) { if (i >= tree::kMost) { v.more = n - i; break; } v.add(each(base + stride * i)); } return v;
    }
    size_t count(size_t base, size_t n, size_t stride) const { if (base == None) return 0; if (n > (d.size() - base) / stride) Fail("item array at " + HexOf(base) + " runs past the resource"); return n; }
};
static V Range(int64_t a, int64_t b) { V v = V::list(); v.add(a); v.add(b); return v; }
static V Pair(V a, V b) { V v = V::list(); v.add(std::move(a)); v.add(std::move(b)); return v; }

// ============================================================ physics bounds
struct Bound {
    int kind; std::array<double, 3> lo, hi; std::vector<std::pair<Bound, std::array<double, 16>>> children; bool geometry = false;
    std::vector<std::array<double, 3>> vertices; std::vector<std::array<int, 3>> triangles; std::vector<std::array<int, 4>> boxes; size_t spheres = 0, capsules = 0, cylinders = 0; std::vector<std::pair<int, std::string>> other;
};
static Bound ReadBound(const R& r, size_t at, int depth = 0) {
    if (depth > 8) Fail("bounds nested deeper than 8"); Bound b; b.kind = r.u8(at + 0x10); for (int a = 0; a < 3; a++) { b.lo[a] = r.f(at + 0x30 + 4 * a); b.hi[a] = r.f(at + 0x20 + 4 * a); }
    if (b.kind == 6) {
        const size_t children = r.ptr(at + 0x70), turns = r.ptr(at + 0x78); const int n = r.u16(at + 0x98);
        for (int i = 0; i < n; i++) if (const size_t c = r.ptr(children + 8 * i); c != None) { std::array<double, 16> m; for (int k = 0; k < 16; k++) m[k] = k % 4 == 3 ? k == 15 : r.f(turns + 64 * i + 4 * k); b.children.push_back({ReadBound(r, c, depth + 1), m}); }
    } else if (b.kind == 5) {
        const size_t n = r.u32(at + 0xD0), np = r.u32(at + 0xD4), v = r.r.must(at + 0xB0), p = r.r.must(at + 0x88); if (n > (r.d.size() - v) / 6 || np > (r.d.size() - p) / 16) Fail("geometry bound at " + HexOf(at) + " runs past the resource");
        b.geometry = true; b.vertices.resize(n); for (size_t i = 0; i < n; i++) for (int a = 0; a < 3; a++) b.vertices[i][a] = r.f(at + 0xA0 + 4 * a) + (int16_t)r.u16(v + 6 * i + 2 * a) * r.f(at + 0x90 + 4 * a);
        size_t top = 0; auto idx = [&](size_t w) { const int i = r.u16(w) & 0x7FFF; top = std::max<size_t>(top, i + 1); return i; };
        for (size_t i = 0; i < np; i++) { const size_t q = p + 16 * i; switch (r.u8(q + 3) & 7) { case 0: b.triangles.push_back({idx(q + 4), idx(q + 6), idx(q + 8)}); break; case 3: b.boxes.push_back({idx(q + 4), idx(q + 6), idx(q + 8), idx(q + 10)}); break; case 1: idx(q); b.spheres++; break; case 2: idx(q); idx(q + 8); b.capsules++; break; case 4: idx(q); idx(q + 8); b.cylinders++; break; default: b.other.push_back({r.u8(q + 3) & 7, tree::RawHex(&r.d[q], 16)}); } }
        if (top > n) Fail("primitive vertex " + std::to_string(top - 1) + " >= " + std::to_string(n) + " vertices");
    }
    return b;
}
static V Tree(const Bound& b) {
    auto three = [](const char* = nullptr) { return V::array({3}, "float64"); }; V c = V::list(); for (auto& [x, m] : b.children) { V p = V::list(); p.add(Tree(x)); p.add(V::array({4, 4}, "float64")); c.add(std::move(p)); }
    V other = V::list(); for (auto& [k, raw] : b.other) { V p = V::list(); p.add(k); p.add(raw); other.add(std::move(p)); }
    const int64_t t = (int64_t)b.triangles.size(); auto some = [&](std::vector<int64_t> s, const char* type) { return b.geometry ? V::array(std::move(s), type) : V(); };
    return V::dict({{"kind", b.kind}, {"box_min", three()}, {"box_max", three()}, {"children", c}, {"vertices", some({(int64_t)b.vertices.size(), 3}, "float64")}, {"triangles", some({t, 3}, "int64")}, {"neighbours", some({t, 3}, "int64")}, {"triangle_ids", some({t}, "int64")},
        {"boxes", some({(int64_t)b.boxes.size(), 4}, "int64")}, {"spheres", some({(int64_t)b.spheres, 2}, "float64")}, {"capsules", some({(int64_t)b.capsules, 3}, "float64")}, {"cylinders", some({(int64_t)b.cylinders, 3}, "float64")}, {"other", other}});
}
static void Collect(const Bound& b, const std::array<double, 16>& m, Mesh& out) {
    if (b.geometry) {
        const uint32_t base = (uint32_t)(out.pos.size() / 3); auto v = b.vertices; auto t = b.triangles;
        static const int faces[12][3] = {{0, 2, 1}, {1, 2, 3}, {4, 5, 6}, {5, 7, 6}, {0, 1, 4}, {1, 5, 4}, {2, 6, 3}, {3, 6, 7}, {0, 4, 2}, {2, 4, 6}, {1, 3, 5}, {3, 7, 5}};
        for (auto& x : b.boxes) {                              // given by four corners, no two of them on one edge
            const auto &c0 = b.vertices[x[0]], &c1 = b.vertices[x[1]], &c2 = b.vertices[x[2]], &c3 = b.vertices[x[3]]; double e[3][3], mid[3];
            for (int a = 0; a < 3; a++) { e[0][a] = (c1[a] + c3[a] - c0[a] - c2[a]) / 2; e[1][a] = (c2[a] + c3[a] - c0[a] - c1[a]) / 2; e[2][a] = (c1[a] + c2[a] - c0[a] - c3[a]) / 2; mid[a] = (c0[a] + c1[a] + c2[a] + c3[a]) / 4; }
            const double det = e[0][0] * (e[1][1] * e[2][2] - e[1][2] * e[2][1]) - e[0][1] * (e[1][0] * e[2][2] - e[1][2] * e[2][0]) + e[0][2] * (e[1][0] * e[2][1] - e[1][1] * e[2][0]); const int first = (int)v.size();
            for (int i = 0; i < 8; i++) { std::array<double, 3> p; for (int a = 0; a < 3; a++) p[a] = mid[a] + ((i & 1) - 0.5) * e[0][a] + ((i >> 1 & 1) - 0.5) * e[1][a] + ((i >> 2) - 0.5) * e[2][a]; v.push_back(p); }
            for (auto& f : faces) if (det >= 0) t.push_back({f[0] + first, f[1] + first, f[2] + first}); else t.push_back({f[2] + first, f[1] + first, f[0] + first});
        }
        for (auto& p : v) for (int a = 0; a < 3; a++) out.pos.push_back((float)(p[0] * m[a] + p[1] * m[4 + a] + p[2] * m[8 + a] + m[12 + a])); for (auto& x : t) for (int i : x) out.idx.push_back(base + i);
    }
    for (auto& [c, l] : b.children) { std::array<double, 16> x{}; for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) for (int k = 0; k < 4; k++) x[i * 4 + j] += l[i * 4 + k] * m[k * 4 + j]; Collect(c, x, out); }
}
static const std::array<double, 16> kStill = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
Mesh Collision(const Bytes& d, uint32_t system) { const Resource res(d, system); Mesh m; m.name = "collision"; Collect(ReadBound(R(res), 0), kStill, m); return m; }
bool HolderCollision(const Bytes& d, uint32_t system, Mesh& m) { const Resource res(d, system); const size_t p = res.deref(0x10), b = p == None ? None : res.deref(p + 0x20); if (b == None) return false; m = {}; m.name = "collision"; Collect(ReadBound(R(res), b), kStill, m); return true; }

// ============================================================ navmeshes
struct Nav { std::vector<std::array<double, 3>> vertices; std::vector<uint16_t> indices; std::vector<std::pair<uint32_t, uint32_t>> polygons; };
static std::vector<uint8_t> Paged(const R& r, size_t offset, size_t item, size_t& count) {
    const size_t at = r.r.must(offset); count = r.u32(at + 8); const size_t parts = r.ptr(at + 0x10), n = r.u32(at + 0x20); std::vector<uint8_t> o;
    for (size_t i = 0; i < n; i++) { const size_t items = r.r.must(parts + 16 * i), k = r.u32(parts + 16 * i + 8); if (k > (r.d.size() - items) / item) Fail("list part runs past the resource"); o.insert(o.end(), r.d.begin() + items, r.d.begin() + items + k * item); }
    if (o.size() != count * item) Fail("list parts hold " + std::to_string(o.size() / item) + " items, list says " + std::to_string(count)); return o;
}
static Nav ReadNav(const R& r) {
    Nav m; const size_t s = r.r.must(0xA0); size_t n, ne; auto raw = Paged(r, 0x70, 6, n); m.vertices.resize(n); for (size_t i = 0; i < n; i++) for (int a = 0; a < 3; a++) { uint16_t q; memcpy(&q, &raw[6 * i + 2 * a], 2); m.vertices[i][a] = r.f(s + 4 * a) + q / 65535.0 * r.f(0x60 + 4 * a); }
    raw = Paged(r, 0x80, 2, n); m.indices.resize(n); if (n) memcpy(m.indices.data(), raw.data(), 2 * n); raw = Paged(r, 0x88, 12, ne); if (ne != n) Fail(std::to_string(ne) + " edges for " + std::to_string(n) + " indices");
    size_t np; raw = Paged(r, 0x98, 44, np); for (size_t i = 0; i < np; i++) { uint32_t q; memcpy(&q, &raw[44 * i + 4], 4); m.polygons.push_back({q >> 4, q & 15}); if ((q >> 4) + (size_t)(q & 15) > n) Fail("polygon indices run past the index list"); }
    for (uint16_t i : m.indices) if (i >= m.vertices.size()) Fail("index " + std::to_string(i) + " >= " + std::to_string(m.vertices.size()) + " vertices"); return m;
}
Mesh Navmesh(const Bytes& d, uint32_t system) {
    const Resource res(d, system); const Nav n = ReadNav(R(res)); Mesh m; m.name = "navmesh"; for (auto& v : n.vertices) for (double x : v) m.pos.push_back((float)x);
    for (auto& [f, c] : n.polygons) for (uint32_t k = 1; k + 1 < c; k++) for (uint32_t i : {0u, k, k + 1}) m.idx.push_back(n.indices[f + i]); return m;
}

// ============================================================ fragments
static V Fragment(const R& r) {
    auto bound = [&](size_t a) { const size_t p = r.ptr(a); return p == None ? V() : Tree(ReadBound(r, p)); };
    std::function<void(size_t, int, V&)> nodes = [&](size_t a, int depth, V& out) { const size_t n = r.ptr(a); if (n == None) return; if (depth > 64) Fail("node tree at " + HexOf(a) + " is too deep"); out.add(r.text(n + 0x30)); nodes(n + 0x40, depth + 1, out); nodes(n + 0x48, depth + 1, out); };
    const size_t arch = r.ptr(0x10); V drawables = V::list(), groups = V::list(), children = V::list(), items64 = V::list(), pointers = V::list(), objects = V::dict(), glass = V::list();
    { const size_t b = r.ptr(0x18), n = r.count(b, r.u16(0x30), 272);
      for (size_t i = 0; i < n; i++) { const size_t a = b + 272 * i, list = r.ptr(a + 0xF0), k = r.count(list, r.u16(a + 0xF8), 8); V tree = V::list(), att = V::list(); nodes(a + 0xD0, 0, tree); for (size_t j = 0; j < k; j++) if (const size_t p = r.ptr(list + 8 * j); p != None) att.add(r.text(p + 0x18)); drawables.add(V::dict({{"at", (int64_t)a}, {"name", r.text(a + 0xE8)}, {"nodes", tree}, {"attachments", att}})); } }
    { const int c = (int16_t)r.u16(0x34); const size_t b = r.ptr(0x20); if (b != None && c < 0) Fail("group count"); const size_t n = r.count(b, c, 112);
      for (size_t i = 0; i < n; i++) { const size_t a = b + 112 * i; int h[8]; for (int k = 0; k < 8; k++) h[k] = (int16_t)r.u16(a + 0x10 + 2 * k); V p = V::list(); for (int k = 0; k < 36; k++) p.add(r.half(a + 0x28 + 2 * k));
        groups.add(V::dict({{"flags", r.u64(a)}, {"hash", r.u32(a + 8)}, {"bone", h[0]}, {"field_12", h[1]}, {"parent", h[3]}, {"child_groups", Range(h[2], h[2] + h[4])}, {"children", Range(h[5], h[7])}, {"children_split", h[6]}, {"parameters", p}})); } }
    { const size_t b = r.ptr(0x28), n = r.count(b, r.u16(0x36), 80); for (size_t i = 0; i < n; i++) { const size_t a = b + 80 * i; children.add(V::dict({{"rotation", r.fl(a, 4)}, {"translation", r.fl(a + 0x10, 3)}, {"inertia", r.fl(a + 0x20, 3)}, {"mass", r.f(a + 0x2C)}, {"bound", bound(a + 0x30)}, {"group", (int)r.u16(a + 0x48)}, {"matrix", (int)r.u16(a + 0x4A)}})); } }
    if (const size_t l = r.ptr(0x38); l != None) { const size_t b = r.ptr(l), n = r.count(b, r.u16(l + 8), 64); for (size_t i = 0; i < n; i++) items64.add(V::dict({{"raw", r.bytes(b + 64 * i, 64)}, {"bound", bound(b + 64 * i + 0x20)}})); }
    { const size_t b = r.ptr(0x98), n = r.count(b, r.u8(0xDA), 8); for (size_t i = 0; i < n; i++) pointers.add(r.P(b + 8 * i)); } for (int a : {0x48, 0x50, 0x58, 0xA0, 0xE8, 0xF0, 0xF8}) objects.put(std::to_string(a), r.P(a));
    if (const size_t b = r.ptr(0xF0); b != None) {
        const size_t header = std::max<size_t>(r.u16(b + 4), 96), total = r.u32(b + 8); if (total > r.d.size() - b) Fail("glass block at " + HexOf(b) + " runs past the resource");
        for (int k = 0, n = r.u16(b + 6); k < n; k++) { const size_t off = r.u32(b + 0x10 + 8 * k); if (off + header > total) Fail("glass entry " + std::to_string(k) + " runs past its block"); glass.add(V::dict({{"child", r.u32(b + 0x0C + 8 * k)}, {"header_at", (int64_t)(b + off)}, {"data_at", r.u32(b + off + 0x4C) ? V((int64_t)(b + off + header)) : V()}})); }
    }
    return V::dict({{"name", r.text(0xA8)}, {"flags", r.u32(0xB8)}, {"sphere", r.fl(0x60, 4)}, {"archetype", arch == None ? V() : V::dict({{"class", r.u32(arch + 0x10)}, {"name", r.text(arch + 0x18)}, {"bound", bound(arch + 0x20)}})}, {"drawables", drawables}, {"groups", groups}, {"children", children},
        {"items64", items64}, {"small", r.P(0x90)}, {"pointers", pointers}, {"objects", objects}, {"glass", glass}});
}

// ============================================================ motions
struct Motion {
    const R& r;
    template <class F> V array(size_t at, size_t stride, F f, size_t c = None, bool wide = false) const { return r.array(at, stride, f, c, wide, true); }
    static V Node(const char* kind, size_t at, V fields) { return V::dict({{"kind", kind}, {"at", (int64_t)at}, {"fields", std::move(fields)}}); }
    V vec4(size_t a) const { return r.fl(a, 4); }
    V keys(size_t at, size_t c, bool swap = false) const { return array(at, 8, [&](size_t i) { return swap ? Pair(r.f(i + 4), r.f(i)) : Pair(r.f(i), r.f(i + 4)); }, c); }
    V binding(size_t a) const { V v = V::list(); v.add(r.u32(a)); v.add((int)r.u16(a + 4)); v.add((int)r.u16(a + 6)); return v; }
    V r2(size_t at) const {
        if (at == None) return {}; const uint32_t k = r.u32(at + 8); if (k == 1) return Node("R2.1", at, V::dict({{"data", r.P(at + 0x10)}}));
        if (k == 2) return Node("R2.2", at, V::dict({{"curves", array(at + 0x10, 32, [&](size_t i) { return V::dict({{"keys", keys(i, i + 8, true)}, {"before_start", r.f(i + 0x10)}, {"cycle", r.f(i + 0x14)}, {"duration", r.f(i + 0x18)}}); })}})); Fail("R2 type " + std::to_string(k) + " at " + HexOf(at) + " is not registered");
    }
    template <class F> V counted(size_t at, size_t stride, F f) const { return array(at + 8, stride, f, at + 4, true); }
    V search(size_t at) const {
        auto row = [&](size_t i) { return vec4(i); };
        return V::dict({{"points", counted(at, 16, [&](size_t i) { return r.bytes(i, 16); })}, {"ids", counted(at + 0x10, 4, [&](size_t i) { return V(r.u32(i)); })},
            {"nodes", counted(at + 0x20, 20, [&](size_t i) { return r.u16(i + 14) == 240 ? V::dict({{"split", r.f(i)}, {"dimension", (int)r.u16(i + 12)}, {"below", r.u32(i + 4)}, {"above", r.u32(i + 8)}}) : V::dict({{"first_row", r.u32(i + 4)}, {"first_id", r.u32(i + 8)}, {"count", (int)r.u16(i + 16)}}); })},
            {"row_30", counted(at + 0x30, 16, row)}, {"row_40", counted(at + 0x40, 16, row)}, {"row_50", counted(at + 0x50, 16, row)}, {"rows_per_point", r.u32(at + 0x60)}, {"dimensions", (int)r.u8(at + 0x64)}, {"half_points", (r.u8(at + 0x65) & 1) != 0}});
    }
    V grid(size_t a) const {
        V ranges = V::list(), clamp = V::list(); for (int i = 0; i < 3; i++) { ranges.add(Pair((int64_t)(int32_t)r.u32(a + 8 + 8 * i), (int64_t)(int32_t)r.u32(a + 12 + 8 * i))); clamp.add(Pair(r.f(a + 0x20 + 8 * i), r.f(a + 0x24 + 8 * i))); }
        return V::dict({{"cells", r.u32(a)}, {"cells_per_layer", r.u32(a + 4)}, {"ranges", ranges}, {"clamp", clamp}, {"steps", r.fl(a + 0x38, 3)}});
    }
    V corners(size_t a, int per) const { V v = V::list(); for (int c = 0; c < 4; c++) { V q = V::list(); for (int k = 0; k < per; k++) { const int e = r.u16(a + 2 * (c * per + k)); q.add(Pair(e >> 7, (e & 0x7F) / 127.0)); } v.add(std::move(q)); } return v; }
    V cells2(size_t a) const { return array(a, 24, [&](size_t i) { return corners(i, 3); }); } V cells3(size_t a) const { return array(a, 32, [&](size_t i) { return corners(i, 4); }); }
    V inputs(size_t at) const { return array(at + 0x10, 8, [&](size_t i) { return binding(i); }); }
    V r3(size_t at) const {
        if (at == None) return {}; const uint32_t k = r.u32(at + 8); V f = V::dict(), in = inputs(at); auto done = [&](const char* n) { f.put("inputs", std::move(in)); return Node(n, at, std::move(f)); }; auto floats = [&](size_t i) { return V(r.f(i)); };
        switch (k) {
        case 1: f = V::dict({{"children", r.u32(at + 0x20)}}); return done("R3.1");
        case 2: { V s = V::list(); for (int i = 0, n = r.u8(at + 0x24); i < n; i++) s.add((int)r.u8(at + 0x20 + i));
            f = V::dict({{"axis_sizes", s}, {"remaps", array(at + 0x30, 24, [&](size_t i) { V v = V::list(); if (const size_t p = r.ptr(i); p != None) for (int j = 0, n = r.u16(i + 8); j < n; j++) v.add(Pair(r.f(p + 16 * j), r.f(p + 16 * j + 4))); return v; })}}); return done("R3.2"); }
        case 3: f = V::dict({{"thresholds", array(at + 0x20, 8, [&](size_t i) { return Pair(r.u32(i), r.f(i + 4)); })}, {"range", r.fl(at + 0x30, 2)}, {"fade", r.fl(at + 0x38, 2)}, {"fade_enabled", (int)r.u8(at + 0x40)}}); return done("R3.3");
        case 4: f = V::dict({{"list_20", array(at + 0x20, 36, [&](size_t i) { return r.bytes(i, 36); })}, {"cells", cells2(at + 0x30)}, {"grid", grid(at + 0x40)}, {"rectangle", vec4(at + 0x94)}}); return done("R3.4");
        case 5: f = V::dict({{"tetrahedra", array(at + 0x20, 112, [&](size_t i) { V c = V::list(), p = V::list(); for (int q = 0; q < 4; q++) { c.add((int)r.u16(i + 2 * q)); p.add(r.fl(i + 0x10 + 16 * q, 3)); } return V::dict({{"children", c}, {"points", p}}); })}, {"cells", cells3(at + 0x30)}, {"grid", grid(at + 0x40)}, {"bounds", r.fl(at + 0x94, 6)}}); return done("R3.5");
        case 6: f = V::dict({{"layer_cells", array(at + 0x20, 16, [&](size_t i) { return cells3(i); })}, {"layer_grids", array(at + 0x30, 80, [&](size_t i) { return grid(i); })}, {"layer_positions", array(at + 0x40, 4, floats)}}); return done("R3.6");
        case 7: f = V::dict({{"search", search(at + 0x20)}, {"weights", array(at + 0x98, 16, [&](size_t i) { return vec4(i); })}, {"metric", r.u32(at + 0xA8)}, {"k", r.u32(at + 0xAC)}}); return done("R3.7");
        case 8: f = V::dict({{"layer_cells", array(at + 0x20, 16, [&](size_t i) { return cells3(i); })}, {"layer_grids", array(at + 0x30, 80, [&](size_t i) { return grid(i); })}, {"cells", cells2(at + 0x40)}, {"grid", grid(at + 0x50)}}); return done("R3.8");
        } Fail("R3 type " + std::to_string(k) + " at " + HexOf(at) + " is not registered");
    }
    V r4(size_t at) const {
        if (at == None) return {}; const uint32_t k = r.u32(at + 8); V f = V::dict(), in = inputs(at); auto done = [&](const char* n) { f.put("inputs", std::move(in)); return Node(n, at, std::move(f)); }; auto whole = [&](size_t i) { return V(r.u32(i)); };
        switch (k) {
        case 1: f = V::dict({{"groups", array(at + 0x20, 16, [&](size_t g) { return array(g, 8, [&](size_t i) { return Pair(r.f(i), (r.u8(i + 4) & 1) != 0); }); })}}); return done("R4.1");
        case 2: f = V::dict({{"searches", array(at + 0x20, 120, [&](size_t i) { return search(i); })}, {"weights", array(at + 0x30, 16, [&](size_t i) { return vec4(i); })}, {"metric", r.u32(at + 0x40)}, {"k", r.u32(at + 0x44)}}); return done("R4.2");
        case 3: f = V::dict({{"ranges", array(at + 0x20, 4, [&](size_t i) { return Pair((int)r.u8(i), (int)r.u8(i + 1)); })}}); return done("R4.3");
        case 4: f = V::dict({{"keys", array(at + 0x20, 16, [&](size_t g) { return array(g, 4, whole); })}, {"first", array(at + 0x30, 4, whole)}, {"by_parameter", (int)r.u8(at + 0x40)}}); return done("R4.4");
        } Fail("R4 type " + std::to_string(k) + " at " + HexOf(at) + " is not registered");
    }
    std::vector<size_t> relative(size_t at, size_t c, size_t stride) const {
        const size_t n = r.u32(c) & 0x7FFFFFFF; const int64_t off = (int64_t)r.u64(at); if (!n || off == 1) return {}; const int64_t s = (int64_t)at + off; if (s < 0 || (size_t)s > r.d.size() || n > (r.d.size() - s) / stride) Fail("self-relative array at " + HexOf(at) + " runs outside the resource");
        std::vector<size_t> o; for (size_t i = 0; i < n; i++) o.push_back(s + stride * i); return o;
    }
    V properties(size_t at, size_t item) const {
        if (at == None) return {}; V items = V::list(); auto three = [](V a, V b, V c) { V v = V::list(); v.add(std::move(a)); v.add(std::move(b)); v.add(std::move(c)); return v; };
        for (size_t i : relative(at + 0x20, at + 0x1C, item)) {
            V att = V::list();
            for (size_t a : relative(i + 0x18, i + 0x14, 12)) { const int k = r.u8(a + 4); att.add(three(r.u32(a), k, k == 1 ? V(r.f(a + 8)) : k == 2 ? V((int64_t)(int32_t)r.u32(a + 8)) : k == 3 ? V((int)r.u8(a + 8)) : k == 12 ? V(r.u32(a + 8)) : r.bytes(a + 8, 4))); }
            for (size_t a : relative(i + 0x28, i + 0x24, 32)) { const int k = r.u8(a + 4); att.add(three(r.u32(a), k, k == 13 ? V::dict({{"count", (int64_t)(r.u32(a + 0x14) & 0x7FFFFFFF)}}) : r.bytes(a + 0x10, 16))); }
            V p = V::dict({{"key", r.u32(i + 0x3C)}, {"hash", r.u32(i + 0x40)}, {"attributes", att}}); if (item == 80) { p.put("start", r.f(i + 0x48)); p.put("end", r.f(i + 0x4C)); } items.add(std::move(p));
        }
        return Node("properties", at, V::dict({{"data", r.P(at + 0x10)}, {"items", items}}));
    }
    V motion(size_t at) const {
        const uint32_t k = r.u32(at + 0x58); if (k != 1 && k != 2) Fail("motion type " + std::to_string(k) + " at " + HexOf(at) + " is not registered"); auto whole = [&](size_t i) { return V(r.u32(i)); }; auto real = [&](size_t i) { return V(r.f(i)); }; auto bind = [&](size_t i) { return binding(i); };
        V name = r.text(at + 0x30);
        V f = V::dict({{"parent", r.P(at + 0x18)}, {"tags", properties(r.ptr(at + 0x20), 72)}, {"name", name.none() ? V("") : name}, {"animations", array(at + 0x60, 16, [&](size_t i) { return Pair(r.u32(i + 8), r.u32(i + 12)); })},
            {"clips", array(at + 0x70, 40, [&](size_t i) { return V::dict({{"duration", r.f(i)}, {"warped_duration", r.f(i + 4)}, {"keys", keys(i + 8, i + 0x10)}, {"field_18", r.P(i + 0x18)}}); })},
            {"parameter_curves", array(at + 0x80, 16, [&](size_t g) { return array(g, 32, [&](size_t i) { return V::dict({{"keys", keys(i, i + 8, true)}, {"weight", r.f(i + 0x10)}, {"low", r.f(i + 0x14)}, {"high", r.f(i + 0x18)}, {"period", r.f(i + 0x1C)}}); }); })},
            {"bindings", array(at + 0xA0, 8, bind)}, {"binding_flags", array(at + 0xB0, 4, whole)}, {"binding_min", array(at + 0xC0, 4, real)}, {"binding_max", array(at + 0xD0, 4, real)}, {"value_bindings", array(at + 0xE8, 8, bind, at + 0xE4, true)},
            {"clip_values", array(at + 0xF8, 16, [&](size_t i) { return array(i + 8, 4, real, i + 4, true); }, at + 0xF4, true)}, {"value_min", array(at + 0x108, 4, real, at + 0x104, true)}, {"value_max", array(at + 0x118, 4, real, at + 0x114, true)},
            {"clip_animations", array(at + 0x90, 16, [&](size_t g) { return array(g, 12, [&](size_t j) { V v = V::list(); v.add(r.u32(j)); v.add(r.f(j + 4)); v.add(r.f(j + 8)); return v; }); })}});
        if (k == 1) { f.put("intervals", properties(r.ptr(at + 0x120), 80)); f.put("r2", r2(r.ptr(at + 0x130))); f.put("r3", r3(r.ptr(at + 0x138))); }
        else {
            f.put("sources", array(at + 0x120, 56, [&](size_t i) { const int64_t a = r.u32(i + 0x20); return V::dict({{"intervals", properties(r.ptr(i), 80)}, {"r2", r2(r.ptr(i + 0x10))}, {"r3", r3(r.ptr(i + 0x18))}, {"clips", Range(a, a + r.u32(i + 0x24))}}); }));
            f.put("members", array(at + 0x130, 8, [&](size_t i) { return r4(r.ptr(i)); }));
        }
        return Node(k == 1 ? "motion.1" : "motion.2", at, std::move(f));
    }
    std::vector<std::pair<uint32_t, size_t>> chain(size_t buckets, size_t value, size_t next) const {
        std::vector<std::pair<uint32_t, size_t>> o; const size_t base = r.ptr(buckets), n = r.u32(buckets + 8); if (base == None) return o; if (n > (r.d.size() - base) / 8) Fail("hash map runs past the resource");
        for (size_t i = 0; i < n; i++) for (size_t e = r.ptr(base + 8 * i); e != None; e = r.ptr(e + next)) { if (o.size() > r.d.size() / 8) Fail("hash map runs in circles"); o.push_back({r.u32(e), e + value}); } return o;
    }
    V hashes(size_t at) const { V v = V::list(); for (auto& [h, x] : chain(at, 0, 8)) v.add(h); return v; }
    V references(size_t at) const { return array(at, 16, [&](size_t i) { V v = V::list(); v.add(r.P(i)); v.add(r.u32(i + 8)); v.add((int)r.u8(i + 12)); return v; }); }
    V dictionary() const { V m = V::list(); for (auto& [h, v] : chain(0x48, 8, 0x10)) m.add(Pair(h, motion(r.r.must(v)))); return V::dict({{"motions", m}, {"animation_dictionaries", references(0x70)}, {"map_80", hashes(0x80)}}); }
    V matcher(size_t at) const {
        V f = V::dict({{"parent", r.P(at + 0x18)}, {"object_20", r.P(at + 0x20)}, {"properties", properties(r.ptr(at + 0x48), 72)}, {"animations", array(at + 0x98, 16, [&](size_t i) { return Pair(r.u32(i + 8), r.u32(i + 12)); }, at + 0x94, true)},
            {"items_d8", array(at + 0xD8, 16, [&](size_t i) { return r.P(i + 8); }, at + 0xD4, true)}, {"items_158", array(at + 0x158, 16, [&](size_t i) { return r.P(i); }, at + 0x154, true)}});
        if (r.u8(at + 0x47) < 0x80) f.put("name", r.P(at + 0x38)); for (int l : {0x58, 0x68, 0x78, 0xA8, 0xB8, 0xC8, 0xE8, 0xF8, 0x108, 0x118, 0x128, 0x168}) f.put(HexOf(l, "list_%llx"), r.P(at + l));
        const size_t g = r.u32(at + 0x170), b = r.ptr(at + 0x178); if (b != None && g > (r.d.size() - b) / 144) Fail("matcher map at " + HexOf(at) + " runs past the resource"); f.put("map_groups", (int64_t)g); return Node("matcher", at, std::move(f));
    }
    V matchers() const { V m = V::list(); for (auto& [h, v] : chain(0x48, 8, 0x10)) m.add(Pair(h, matcher(r.r.must(v)))); return V::dict({{"matchers", m}, {"clip_dictionaries", references(0x70)}, {"motion_dictionaries", references(0xA0)}, {"map_80", hashes(0x80)}, {"map_b0", hashes(0xB0)}}); }
};

// ============================================================ small animation stores
static V AnimationData(const R& r, int version) {
    auto string = [&](size_t a) { return r.u8(a + 15) & 0x80 ? r.textAt(a, 15) : r.text(a); };
    auto dictionary = [&] { std::vector<size_t> o; const size_t b = r.ptr(0x30), n = r.u16(0x38); r.ptr(0x20); if (b == None) return o; r.count(b, n, 8); for (size_t i = 0; i < n; i++) o.push_back(r.r.must(b + 8 * i)); return o; };
    if (version == 86) {
        V out = V::list();
        for (size_t at : dictionary()) {
            if (r.u32(at + 0x10) != 14) Fail("frame filter type " + std::to_string(r.u32(at + 0x10)) + " at " + HexOf(at) + " is not read"); const size_t b = r.ptr(at + 0x28), n = b == None ? 0 : r.u16(at + 0x30); V items = V::list();
            for (size_t i = 0; i < n; i++) { const size_t q = b + 48 * i; items.add(V::dict({{"bone", r.u32(q)}, {"weight", r.f(q + 4)}, {"track_kind", r.u32(q + 0x28)}, {"bone_name", string(q + 8)}, {"track_name", string(q + 0x18)}})); }
            out.add(V::dict({{"name", string(at + 0x18)}, {"value_0c", r.u32(at + 0x0C) ^ 0x55F5B477}, {"items", items}}));
        } return out;
    }
    if (version == 77) {
        V out = V::list();
        for (size_t at : dictionary()) {
            const size_t b = r.ptr(at + 0x20), n = r.count(b, r.u32(at + 0x1C), 144); V items = V::list(), p = V::list();
            for (size_t i = 0; i < n; i++) { const size_t q = b + 144 * i, t = r.u32(q + 0x78); if (t > 8) Fail("joint limit at " + HexOf(q) + " has " + std::to_string(t) + " triples"); V tr = V::list(); for (size_t k = 0; k < t; k++) tr.add(r.fl(q + 0x18 + 12 * k, 3)); items.add(V::dict({{"rotation", r.fl(q, 4)}, {"range", r.fl(q + 0x10, 2)}, {"triples", tr}, {"value_7c", r.u32(q + 0x7C)}, {"bone", r.u32(q + 0x80)}})); }
            for (int o : {0x30, 0x40, 0x50}) p.add(r.P(at + o)); out.add(V::dict({{"name", string(at + 0x58)}, {"items", items}, {"pointers", p}}));
        } return out;
    }
    V out = V::dict();
    for (auto& [h, v] : Motion{r}.chain(0x48, 8, 0x10)) {
        const size_t at = r.r.must(v);
        if (version == 109) {
            const size_t block = r.ptr(at + 0x20); V chunks = V::dict();
            if (block != None) {
                const size_t c = block + 0x100; if (r.u32(c) != 0x30474952) Fail("rig block at " + HexOf(block) + " has no RIG0 container"); const size_t total = r.u32(c + 8), n = r.u32(c + 0x10); size_t end = None;
                for (size_t i = 0; i < n; i++) { const size_t off = r.u32(c + 0x14 + 4 * i), size = r.u32(c + off + 4); if (end != None && off != end) Fail("rig chunks at " + HexOf(c) + " do not tile"); chunks.set(std::to_string(r.u32(c + off)), r.bytes(c + off + 8, size < 8 ? 0 : size - 8)); end = off + size; }
                if (end != None && end + 0x100 != total) Fail("rig chunks at " + HexOf(c) + " end at " + HexOf(end) + ", size says " + HexOf(total));
            }
            out.set(std::to_string(h), V::dict({{"block_at", block == None ? V() : V((int64_t)block)}, {"chunks", chunks}})); continue;
        }
        const size_t nb = r.ptr(at + 0x30) == None ? 0 : r.u16(at + 0x38); V samples = V::list();
        r.array(at + 0x20, 8, [&](size_t p) {
            const size_t s = r.ptr(p); if (s == None) return V(); const uint32_t flags = r.u32(s + 12); V o = V::dict({{"set", r.u32(s)}, {"clip", r.u32(s + 4)}, {"value", r.f(s + 8)}, {"flags", flags}}); const size_t f = flags & 1 ? r.ptr(s + 0x20) : None;
            if (f != None) { const size_t np = r.ptr(f) == None ? 0 : r.u16(f + 8), nw = r.ptr(f + 0x10) == None ? 0 : r.u16(f + 0x18); if (np != nw || !nb || np % nb) Fail("pose sample at " + HexOf(s) + ": " + std::to_string(np) + " features for " + std::to_string(nb) + " bones"); o.put("positions", r.array(f, 16, [&](size_t i) { return r.fl(i, 3); })); o.put("weights", r.array(f + 0x10, 4, [&](size_t i) { return V(r.f(i)); })); o.put("box", Pair(r.fl(f + 0x20, 3), r.fl(f + 0x30, 3))); }
            samples.add(std::move(o)); return V(); });
        out.set(std::to_string(h), V::dict({{"name", string(at + 0x40)}, {"skeleton_pointer_at", (int64_t)at + 0x50}, {"bones", r.array(at + 0x30, 16, [&](size_t i) { return V::dict({{"bone", r.u32(i)}, {"weight", r.f(i + 4)}, {"inverse_weight", r.f(i + 8)}}); })}, {"samples", samples}}));
    }
    return out;
}

// ============================================================ particle effects
struct Schema { int size = 0; std::vector<std::tuple<int, int, std::string>> fields; };
static const std::map<std::string, Schema>& Behaviours(const std::wstring& data) {
    static std::map<std::string, Schema> s; static std::once_flag once;
    std::call_once(once, [&] {
        std::ifstream f(fs::path(data) / L"ptfx_behaviour_members.tsv", std::ios::binary); std::string line;
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back(); if (line.empty() || line[0] == '#') continue; std::vector<std::string> c(1); for (char x : line) if (x == '\t') c.emplace_back(); else c.back() += x; if (c.size() != 6) continue;
            if (c[1] == "size") { s[c[0]].size = atoi(c[4].c_str()); continue; } const bool named = !c[4].empty() && (!c[5].compare(0, 9, "confirmed") || !c[5].compare(0, 8, "resolved")); s[c[0]].fields.push_back({atoi(c[1].c_str()), atoi(c[2].c_str()), named ? c[4] : "#" + c[3]});
        }
        for (auto& [k, x] : s) std::sort(x.fields.begin(), x.fields.end());
    });
    return s;
}
static V Particles(const R& r, const std::wstring& data) {
    struct B { const char* name; int count, first; }; static const B kinds[] = {{"ptxu_CameraEvolution", 1, 8}, {"ptxu_Age", 0, 8}, {"ptxu_Acceleration", 2, 8}, {"ptxu_Attractor", 1, 8}, {"ptxu_Velocity", 1, 8}, {"ptxu_Rotation", 4, 8}, {"ptxu_Noise", 1, 8}, {"ptxu_Size", 4, 8}, {"ptxu_Dampening", 2, 8}, {"ptxu_MatrixWeight", 1, 8},
        {"ptxu_River", 0, 8}, {"ptxu_Wind", 1, 8}, {"ptxu_ZCull", 2, 8}, {"ptxu_ModifierCull", 0, 8}, {"ptxu_ModifierForce", 0, 8}, {"ptxu_ModifierRestrict", 0, 8}, {"ptxu_Collision", 2, 0x28}, {"ptxu_AnimateTexture", 1, 8}, {"ptxu_UvDistortion", 2, 8}, {"ptxu_Colour", 6, 8}, {"ptxu_ModifierTint", 0, 8}, {"ptxu_Decal", 1, 8}, {"ptxu_Liquid", 0, 8},
        {"ptxu_Light", 9, 8}, {"ptxu_FogVolume", 7, 8}, {"ptxu_CloudVolume", 11, 8}, {"ptxu_GameObject", 0, 8}, {"ptxd_Sprite", 0, 8}, {"ptxd_Trail", 1, 8}, {"ptxd_Model", 0, 8}};
    auto key = [&](size_t a) { return V::dict({{"id", r.u32(a + 0x28)}, {"entries", r.array(a + 8, 32, [&](size_t i) { return Pair(r.fl(i, 4), r.fl(i + 16, 4)); })}}); };
    auto list = [&](size_t a) { V v = V::list(); r.array(a, 8, [&](size_t i) { if (const size_t p = r.ptr(i); p != None) v.add(key(p)); return V(); }); return v; };
    auto each = [&](size_t a, auto f) { V v = V::list(); const size_t d = r.ptr(a); if (d == None) return v; r.array(d + 0x30, 8, [&](size_t i) { if (const size_t p = r.ptr(i); p != None) v.add(f(p)); return V(); }); return v; };
    V effects = each(0x28, [&](size_t a) { V p = V::list(); for (int o : {0xC0, 0x100, 0x140, 0x180, 0x1C0}) p.add(key(a + o)); return V::dict({{"name", r.text(a + 0x20)}, {"domains", (int64_t)(r.ptr(a + 0x38) == None ? 0 : r.u16(a + 0x40))}, {"properties", p}, {"property_list", list(a + 0x200)}}); });
    V emitters = each(0x30, [&](size_t a) { V p = V::list(), q = V::list(); for (int o : {0x30, 0x38, 0x40}) q.add(r.P(a + o)); for (int i = 0; i < 10; i++) p.add(key(a + 0x48 + 0x40 * i)); return V::dict({{"name", r.text(a + 0x20)}, {"references", q}, {"properties", p}, {"property_list", list(a + 0x2C8)}}); });
    V particles = each(0x38, [&](size_t a) {
        std::vector<int> bits; const uint64_t mask = r.u64(a + 0x180); for (int i = 0; i < 64; i++) if (mask >> i & 1) bits.push_back(i); const size_t b = r.ptr(a + 0x188), n = b == None ? 0 : r.count(b, r.u16(a + 0x190), 8); V out = V::list();
        if (n != bits.size()) Fail("particle rule at " + HexOf(a) + ": " + std::to_string(n) + " behaviours for " + std::to_string(bits.size()) + " mask bits");
        for (size_t k = 0; k < n; k++) {
            if (bits[k] >= (int)std::size(kinds)) Fail("behaviour type " + std::to_string(bits[k]) + " is not registered"); const B& kind = kinds[bits[k]]; const size_t at = r.r.must(b + 8 * k); V p = V::list(), m = V::dict(); for (int i = 0; i < kind.count; i++) p.add(key(at + kind.first + 0x40 * i));
            const auto& all = Behaviours(data); auto it = all.find(kind.name); if (it == all.end()) Fail(std::string("no list of members of ") + kind.name); const auto& f = it->second.fields;
            for (size_t i = 0; i < f.size(); i++) {
                const auto& [off, type, label] = f[i]; const int end = i + 1 < f.size() ? std::get<0>(f[i + 1]) : it->second.size; const size_t q = at + off; if (type == 12 && end - off >= 0x40) continue; V v;
                switch (type) { case 0: case 1: case 2: v = (int)r.u8(q); break; case 3: case 4: v = (int)r.u16(q); break; case 5: case 6: v = r.u32(q); break; case 7: v = r.f(q); break; case 30: v = r.half(q); break; case 35: v = r.fl(q, 2); break; case 40: v = r.fl(q, 3); break; case 21: v = r.fl(q, 4); break; default: v = r.bytes(q, std::max(end - off, 0)); }
                m.set(label, std::move(v));
            }
            out.add(V::dict({{"type", kind.name}, {"properties", p}, {"members", m}}));
        }
        return V::dict({{"name", r.text(a + 0x178)}, {"behaviours", out}, {"texture", r.P(a + 0x1B8)}}); });
    return V::dict({{"name", r.text(0x10)}, {"effect_rules", effects}, {"emitter_rules", emitters}, {"particle_rules", particles}});
}

// ============================================================ secondary motion
struct Second {
    const R& r;
    void pointers(V& o, size_t at, std::initializer_list<int> l) const { for (int k : l) o.set(HexOf(k), r.P(at + k)); }
    V items(size_t p, size_t c, size_t stride, size_t inner) const { const size_t b = r.ptr(p), n = r.u32(c); if (b == None) return 0; r.count(b, n, stride); for (size_t i = 0; i < n; i++) r.ptr(b + stride * i + inner); return (int64_t)n; }
    V map400(size_t at) const { const size_t g = r.u32(at), b = r.ptr(at + 8); if (b == None) return 0; r.count(b, g, 400); int used = 0; for (size_t i = 0; i < g; i++) for (int s = 0; s < 16; s++) if (!(r.u8(b + 400 * i + s) & 0x80)) { r.ptr(b + 400 * i + 16 + 24 * s + 16); used++; } return used; }
    V a(size_t at) const { V o = V::dict(); pointers(o, at, {0, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80, 0x90, 0xA0, 0xB0}); return o; }
    V b(size_t at) const { V o = a(at); pointers(o, at, {0x138, 0x148, 0x158, 0x168, 0x178, 0x188, 0x198, 0x1A8, 0x1C0, 0x1D0, 0x1E0, 0x1F8, 0x208, 0x218, 0x240, 0x250, 0x260, 0x280}); o.put("items_230", items(at + 0x230, at + 0x22C, 24, 16)); o.put("map_268", map400(at + 0x268)); return o; }
    V read() const {
        const int t = r.u8(0x1A); V o = V::dict();
        switch (t) {
        case 1: o.put("block_28", a(0x28)); pointers(o, 0, {0x150, 0x160, 0x1C0, 0x1D0, 0x1E0, 0x210, 0x218}); o.put("items_170", items(0x170, 0x16C, 32, 8)); o.put("items_180", items(0x180, 0x17C, 112, 72)); o.put("items_190", items(0x190, 0x18C, 40, 8)); o.put("items_1a0", items(0x1A0, 0x19C, 128, 88)); o.put("items_1b0", items(0x1B0, 0x1AC, 208, 152)); o.put("map_1e8", map400(0x1E8)); o.put("map_1f8", map400(0x1F8)); break;
        case 2: o.put("block_28", b(0x28)); o.put("block_2c8", b(0x2C8)); o.put("block_588", a(0x588)); pointers(o, 0, {0x570, 0x580, 0x6C0, 0x6D0, 0x6E0, 0x6F0, 0x700, 0x710, 0x728, 0x748}); o.put("items_738", items(0x738, 0x734, 24, 16)); break;
        case 3: { const size_t q = r.ptr(0xA0), w = r.ptr(0xB0), n = w == None ? 0 : r.count(w, r.u32(0xA8), 12); V rec = V::list(); for (size_t i = 0; i < n; i++) { const size_t x = w + 12 * i; V v = V::list(); v.add((int)r.u16(x)); v.add((int)r.u16(x + 2)); v.add((int)r.u16(x + 4)); v.add((int)r.u8(x + 6)); v.add((int)r.u8(x + 7)); v.add(r.u32(x + 8)); rec.add(std::move(v)); }
            o.put("buffer", r.P(0x70)); o.put("bones", q == None ? V::list() : r.ints(q, r.u32(0x98))); o.put("records", rec); o.put("key_bones", r.ints(0xB8, 4)); break; }
        case 4: pointers(o, 0, {0x28, 0x38, 0x78, 0x88}); break;
        case 5: { const size_t q = r.ptr(0x30), n = r.u32(0x2C); if (q != None) r.count(q, n, 144); o.put("items", (int64_t)n); o.put("items_at", q == None ? V() : V((int64_t)q)); break; }
        default: Fail("secondary-motion subtype " + std::to_string(t) + " is not one the title places");
        }
        V v = V::list(); v.add(t); const uint32_t s = r.u32(0x1C); v.add(s ? s : 0x7D8F3DB3u); v.add(std::move(o)); return v;
    }
    V maps() const {
        const size_t g = r.u32(0x10), n = r.u32(0x14), b = r.ptr(0x18); if (b == None || g > (r.d.size() - b) / 528) Fail("asset map groups run past the resource"); V assets = V::dict(), used = V::list(); size_t keys = 0;
        for (size_t i = 0; i < g; i++) for (int s = 0; s < 16; s++) if (!(r.u8(b + 528 * i + s) & 0x80)) {
            const size_t at = b + 528 * i + 16 + 32 * s, rec = r.ptr(at + 24); V h = V::list(); if (rec != None) { const uint32_t x = r.u32(rec), c = (x >> 3) + (x & 7); r.r.Need(rec + 4, 8 * (size_t)c); for (uint32_t k = 0; k < c; k++) h.add(r.u64(rec + 4 + 8 * k)); }
            V v = V::list(); v.add(r.P(at + 8)); v.add(r.P(at + 16)); v.add(std::move(h)); assets.set(std::to_string(r.u64(at)), std::move(v)); }
        keys = assets.d.size(); if (keys != n) Fail(std::to_string(keys) + " keys for " + std::to_string(n) + " entries"); for (int a : {0x20, 0x30, 0x40, 0x50}) used.add(map400(a)); return Pair(std::move(assets), std::move(used));
    }
};

// ============================================================ compute graphs: a stream of tensor instructions. The table says for each opcode its name and its fields (kind @ place : name)
static V Graph(const R& r) {
    struct Op { int code; const char *name, *fields; int length; };
    static const char *UN = "d4 s8 u12:count", *BI = "d4 s8 s12 u16:count", *MA = "d4 s8 s12 s16:mask u20:count", *BR = "d4 s8 s12 U4,16:a_strides U4,32:b_strides H4,48:dims h56:inner b58:scalar_side", *RE = "d4 s8 u12:length u16:outer u20:outer_stride u24:element_stride", *RA = "d4 s8 u12:count f16:low f20:high";
    static const std::string MM16 = " u16:m u20:k u24:n u28:rank u32:batches U3,36:batch_dims U3,48:a_dims U3,60:a_strides U3,72:b_dims U3,84:b_strides", MM20 = " u20:m u24:k u28:n u32:rank u36:batches U3,40:batch_dims U3,52:a_dims U3,64:a_strides U3,76:b_dims U3,88:b_strides";
    static const std::string C16 = " U4,16:input_dims U4,32:output_dims U2,48:kernel U2,56:padding U2,64:stride u72:group_a u76:group_b u80:flag", C20 = " U4,20:input_dims U4,36:output_dims U2,52:kernel U2,60:padding U2,68:stride u76:group_a u80:group_b u84:flag";
    static const std::string x2E = "d4 s8 s12" + MM16, x2F = x2E + " U5,96:b_permutation U5,116:b_shape U5,136:b_strides", x30 = "d4 s8:c s12 s16" + MM20, x3E = "d4 s8 s12:weights" + C16, x40 = "d4 s8 s12:weights s16:bias" + C20;
    static const Op ops[] = {{1, "zero", "d4 u12:count", 16}, {2, "square", UN, 16}, {3, "exp", UN, 16}, {4, "sqrt", UN, 16}, {5, "scale_bias_2x_minus_1", UN, 16}, {6, "sigmoid", UN, 16}, {7, "tanh", UN, 16}, {8, "relu", UN, 16}, {9, "leaky_relu", "d4 s8 u12:count f16:slope", 20}, {0xA, "silu", UN, 16}, {0xB, "clamp", RA, 24}, {0xC, "quantize_u8", RA, 24}, {0xD, "quantize_u16", RA, 24},
        {0xE, "top_k_u8", "d4 s8 d12:histogram u16:count b20:k b21:floor", 24}, {0xF, "top_k_u16", "d4 s8 d12:histogram u16:count h20:k h22:floor", 24}, {0x10, "gather", "d4 s8 s12:indices u16:count", 20}, {0x11, "add", BI, 20}, {0x12, "sub", BI, 20}, {0x13, "mul", BI, 20}, {0x14, "div", BI, 20}, {0x15, "masked_add", MA, 24}, {0x16, "masked_sub", MA, 24}, {0x17, "masked_mul", MA, 24}, {0x18, "masked_div", MA, 24},
        {0x19, "broadcast_add", BR, 60}, {0x1A, "broadcast_sub", BR, 60}, {0x1B, "broadcast_mul", BR, 60}, {0x1C, "broadcast_div", BR, 60}, {0x1D, "broadcast_less", BR, 60}, {0x1E, "broadcast_greater", BR, 60}, {0x1F, "trap", "", 104}, {0x20, "reduce_sum", RE, 28}, {0x21, "reduce_product", RE, 28}, {0x22, "reduce_l2", RE, 28}, {0x23, "reduce_max", RE, 28}, {0x24, "reduce_min", RE, 28}, {0x25, "reduce_mean", RE, 28}, {0x26, "reduce_variance", RE, 28}, {0x27, "reduce_std", RE, 28}, {0x28, "reduce_argmax", RE, 28}, {0x29, "reduce_argmin", RE, 28},
        {0x2A, "dot", BI, 20}, {0x2B, "dot_plus", "d4 s8:initial s12 s16 u20:count", 24}, {0x2C, "sparse_dot", "d4 s8 s12:indices s16 u20:count", 24}, {0x2D, "sparse_dot_plus", "d4 s8:initial s12 s16:indices s20 u24:count", 28}, {0x2E, "matmul", x2E.c_str(), 96}, {0x2F, "matmul_permuted_b", x2F.c_str(), 156}, {0x30, "gemm", x30.c_str(), 100},
        {0x31, "matmul_gathered_a", "d4 s8 s12:indices s16 u20:m u24:k u28:n", 100}, {0x32, "gemm_gathered_a", "d4 s8:c s12 s16:indices s20 u24:m u28:k u32:n", 36}, {0x33, "squared_distance", "d4 s8 s12 u16:m u20:k u24:n", 96}, {0x34, "squared_distance_gathered_a", "d4 s8 s12:indices s16 u20:m u24:k u28:n", 100}, {0x35, "concat", nullptr, 0}, {0x36, "transpose", "d4 s8 u12:count u96:rank U5,100:dims U5,120:permutation U5,140:strides", 160}, {0x39, "copy", UN, 16},
        {0x3B, "strided_copy", "d4 s8 u12:rank U5,16:a U5,36:b U5,56:c U5,76:d", 96}, {0x3C, "gather_axis", "d4 s8 s12:indices u16:rank U5,20:data_dims u40:axis U5,44:index_dims u64:index_rank U5,68:output_dims u88:output_rank u92:count u96:inner", 100}, {0x3D, "scatter", "d4 s8 s12:indices s16:values u20:rank U5,24:dims u44:axis U5,48:index_dims u68:index_rank u72:count u76:total", 80},
        {0x3E, "conv2d", x3E.c_str(), 84}, {0x3F, "conv_transpose2d", x3E.c_str(), 84}, {0x40, "conv2d_bias", x40.c_str(), 88}, {0x41, "conv_transpose2d_bias", x40.c_str(), 88}, {0x43, "copy_range", "d4 s8 u12:to u16:from u20:count", 24}, {0x44, "add_range", "d4 s8 u12:to u16:from u20:count", 24}, {0x45, "weighted_sum", nullptr, 0}, {0x46, "base_plus_weighted_sum", nullptr, 0}, {0x47, "less", BI, 20}, {0x48, "greater", BI, 20}, {0x49, "and", BI, 20}, {0x4A, "or", BI, 20}, {0x4B, "not", UN, 16},
        {0x4C, "range_masked_sum", "d4 s8 s12:low s16:high u20:count", 24}, {0x4D, "gathered_product", "d4 s8 s12:indices u16:count", 20}, {0x4E, "expression", "d4 s8:a s12:b s16:program d20:work", 24}, {0x5A, "batched_range_masked_sum", "d4 s12 s16 s20 s24 s28 s32 s36 u40:batches", 44}, {0x5B, "batched_gather", "d4 s8:offsets s12 s20 s24 s28:counts u32:batches", 36}, {0x5C, "batched_gathered_product", "d4 s8:offsets s12 s20 s24 s28:counts u32:batches", 36}};
    static const std::map<int, int> same = {{0x4F, 2}, {0x50, 3}, {0x51, 4}, {0x52, 5}, {0x53, 6}, {0x54, 8}, {0x55, 9}, {0x56, 0xA}, {0x57, 0xB}, {0x58, 0xC}, {0x59, 0xD}, {0x5D, 0x11}, {0x5E, 0x12}, {0x5F, 0x13}, {0x60, 0x14}};
    static const char* const from[] = {"node_input", "graph_input", "constants", "scratch", "state", "output", "scratch", "state"}; static const char* const to[] = {"scratch", "state", "output", "scratch", "state", "output", "constants?", "scratch?"};
    const size_t start = r.ptr(0x18), size = r.u32(0x14); if (start == None || size > r.d.size() - start) Fail("program pointer or size out of range"); V list = V::list(); size_t at = 0;
    auto operand = [&](size_t a, bool out) { const uint32_t w = r.u32(a); return V::dict({{"base", (out ? to : from)[w & 7]}, {"offset", (int64_t)(w >> 3)}}); };
    for (;; ) {
        if (at >= size) Fail("program has no terminator"); const size_t p = start + at; const int code = r.u8(p); if (!code) break; auto s = same.find(code); const int real = s == same.end() ? code : s->second; const Op* op = nullptr; for (auto& o : ops) if (o.code == real) op = &o;
        const int n = r.u8(p + 8); size_t length = op ? op->length : 0; if (code == 0x35) length = 4 * ((r.u32(p + 12) & 15) + 2 * (size_t)n) + 24; else if (code == 0x45 || code == 0x46) length = 4 * (size_t)n + 16;
        if (!length || at + length > size) Fail("opcode " + HexOf(code) + " at " + HexOf(at) + " has no length or runs past the end");
        V o = V::dict({{"at", (int64_t)at}, {"op", code}, {"name", op->name}, {"level", (int)r.u8(p + 1)}});
        if (list.l.size() >= tree::kMost) list.more++;
        else if (code == 0x35) {
            V in = V::list(), sizes = V::list(); const int skip = r.u32(p + 12) & 15; for (int i = 0; i < n; i++) in.add(operand(p + 24 + 4 * i, false)); for (int i = 0; i < n + skip; i++) sizes.add(r.u32(p + 24 + 4 * (n + i)));
            o.put("out", operand(p + 4, true)); o.put("inputs", in); o.put("size_skip", skip); o.put("inner", r.u32(p + 16)); o.put("outer", r.u32(p + 20)); o.put("sizes", sizes); list.add(std::move(o));
        } else if (!op->fields) { V in = V::list(); for (int i = 0; i + 1 < n; i++) in.add(operand(p + 16 + 4 * i, false)); o.put("out", operand(p + 4, true)); o.put("count", r.u32(p + 12)); o.put("inputs", in); o.put("weights", n ? operand(p + 16 + 4 * (n - 1), false) : V()); list.add(std::move(o)); }
        else {
            int unnamed = 0;
            for (const char* f = op->fields; *f;) {
                while (*f == ' ') f++; if (!*f) break; const char k = *f++; int count = 0; char* e; if (k == 'U' || k == 'H') { count = (int)strtol(f, &e, 10); f = e + 1; } const size_t a = p + strtol(f, &e, 10); f = e; std::string label; if (*f == ':') { f++; while (*f && *f != ' ') label += *f++; }
                if (label.empty()) { label = k == 'd' ? "out" : "in" + std::to_string(unnamed); unnamed += k == 's'; } V v;
                switch (k) { case 'd': v = operand(a, true); break; case 's': v = operand(a, false); break; case 'u': v = r.u32(a); break; case 'h': v = (int)r.u16(a); break; case 'b': v = (int)r.u8(a); break; case 'f': v = r.f(a); break; default: v = V::list(); for (int i = 0; i < count; i++) v.add(k == 'U' ? V(r.u32(a + 4 * i)) : V((int)r.u16(a + 2 * i))); }
                o.set(label, std::move(v));
            }
            list.add(std::move(o));
        }
        at += length;
    }
    return V::dict({{"root", V::dict({{"state_bytes", r.u32(0x30)}, {"scratch_bytes", r.u32(0x34)}, {"id", r.u64(0x48)}})}, {"instructions", list}, {"terminator_at", (int64_t)at}});
}
static V Constants(const R& r) {
    const size_t size = r.u32(0x28); size_t s = r.ptr(0x18); if (s == None) if (const size_t b = r.ptr(0x10); b != None) s = r.ptr(b + 0x18); if (s == None || size > r.d.size() - s) Fail("constants data out of range"); return Pair(r.u64(0x20), r.bytes(s, size));
}
static V Scheme(const R& r) {
    auto ids = [&](size_t a) { V v = V::list(); const size_t n = r.u32(a), b = r.ptr(a + 8); if (!n) return v; if (b == None || n > (r.d.size() - b) / 8) Fail("array at " + HexOf(a) + " out of range"); for (size_t i = 0; i < n; i++) v.l.push_back(Pair(r.u32(b + 8 * i), r.u32(b + 8 * i + 4))); return v; };
    auto nums = [&](size_t a, int w) { std::vector<int> v; const size_t n = r.u32(a), b = r.ptr(a + 8); if (!n) return v; if (b == None || n > (r.d.size() - b) / w) Fail("array at " + HexOf(a) + " out of range"); for (size_t i = 0; i < n; i++) v.push_back(w == 1 ? r.u8(b + i) : r.u16(b + 2 * i)); return v; };
    auto part = [](const std::vector<int>& v, size_t a, size_t n) { V o = V::list(); for (size_t i = a; i < a + n && i < v.size(); i++) o.add(v[i]); return o; };
    auto block = [&](size_t at) {
        V controls = V::list(), rotations = V::list(); size_t c = 0;
        { V id = ids(at); const auto slots = nums(at + 0x10, 2), n = nums(at + 0x20, 1); size_t sum = 0; for (int k : n) sum += k; if (id.l.size() != n.size() || sum != slots.size()) Fail("control arrays disagree"); for (size_t i = 0; i < n.size(); i++) { controls.add(V::dict({{"id", id.l[i]}, {"slots", part(slots, c, n[i])}})); c += n[i]; } }
        { V id = ids(at + 0x40); const auto pool = nums(at + 0x50, 2), first = nums(at + 0x60, 2), mask = nums(at + 0x70, 1); if (id.l.size() != first.size() || first.size() != mask.size()) Fail("rotation arrays disagree"); for (size_t i = 0; i < mask.size(); i++) { V axes = V::list(); for (int b : {1, 2, 4}) if (mask[i] & b) axes.add(b); const size_t k = axes.l.size(); rotations.add(V::dict({{"id", id.l[i]}, {"axes", axes}, {"slots", part(pool, first[i], k)}})); } }
        auto typed = [&](bool named, size_t idAt, size_t slotsAt, size_t kindsAt, const std::map<int, int>& per) {
            V id = named ? ids(at + idAt) : V::list(), out = V::list(); const auto slots = nums(at + slotsAt, 2), kinds = nums(at + kindsAt, 1); size_t cur = 0;
            for (size_t i = 0; i < kinds.size(); i++) { auto it = per.find(kinds[i]); if (it == per.end()) Fail("kind " + std::to_string(kinds[i]) + " has no slot count"); V e = V::dict({{"kind", kinds[i]}, {"slots", part(slots, cur, it->second)}}); if (named) { if (i >= id.l.size()) Fail("typed arrays disagree"); e.put("id", id.l[i]); } out.add(std::move(e)); cur += it->second; }
            if (cur != slots.size() || (named && id.l.size() != kinds.size())) Fail("typed arrays disagree"); return out;
        };
        V props = typed(true, 0x80, 0x90, 0xA0, {{1, 1}, {3, 1}, {5, 1}, {7, 2}, {8, 3}, {9, 4}, {10, 4}}), turn = typed(false, 0, 0xB0, 0xC0, {{0, 1}, {1, 3}, {2, 4}, {3, 3}});
        return V::dict({{"controls", controls}, {"rotations", rotations}, {"properties", props}, {"transform", turn}, {"reserved", r.ints(at + 0x30, 4)}});
    };
    V b = V::list(); for (int a : {0x18, 0xE8}) b.add(block(a)); return V::dict({{"graph_hash", r.u32(0x10)}, {"blocks", b}});
}

// ============================================================ open space for flying things
static V Space(const R& r) {
    const uint32_t groups = r.u32(0x10), count = r.u32(0x14); if (groups & (groups - 1)) Fail("group count " + std::to_string(groups) + " is not a power of two"); const size_t g = r.r.must(0x18), p = r.r.must(0x20); if (groups > (r.d.size() - g) / 0x110 || count > (r.d.size() - p) / 4) Fail("octree tables run past the resource");
    V nodes = V::dict(), placed = V::dict(); std::set<uint64_t> keys;
    for (uint32_t i = 0; i < groups; i++) for (int s = 0; s < 16; s++) { const size_t b = g + i * (size_t)0x110; if (r.u8(b + s) & 0x80) continue; const uint64_t k = r.u64(b + 16 + 16 * s), at = r.u64(b + 24 + 16 * s); if (at >= count) Fail("payload index " + std::to_string(at) + " >= " + std::to_string(count) + " nodes"); if (keys.insert(k).second && nodes.d.size() < tree::kMost) { nodes.put(std::to_string(k), r.u32(p + 4 * (size_t)at)); placed.put(std::to_string(k), Pair((int64_t)i, s)); } }
    if (keys.size() != count) Fail(std::to_string(keys.size()) + " keys for " + std::to_string(count) + " nodes"); return V::dict({{"origin", V::array({3}, "float64")}, {"size", V::array({3}, "float64")}, {"groups", (int64_t)groups}, {"nodes", nodes}, {"placed", placed}});
}

// ============================================================ animations: names, lengths, tracks
static V Animations(const R& r, int version, const std::wstring& data) {
    static std::unordered_map<uint32_t, std::string> bones; static std::once_flag once;
    std::call_once(once, [&] { std::ifstream f(fs::path(data) / L"bone_names.tsv", std::ios::binary); std::string l; while (std::getline(f, l)) { if (!l.empty() && l.back() == '\r') l.pop_back(); if (const size_t t = l.find('\t'); t != std::string::npos) bones[(uint32_t)strtoul(l.c_str(), nullptr, 16)] = l.substr(t + 1); } });
    V out = V::list(); size_t steps = 0;
    auto dictionary = [&](size_t d) {
        for (size_t e : r.r.array(d + 0x48)) for (; e != None; e = r.ptr(e + 0x10)) {
            if (++steps > r.d.size() / 16) Fail("animation list runs in circles"); const size_t a = r.r.must(e + 8), t = r.ptr(a + 0x60), n = r.u16(a + 0x68); if (n && t == None) Fail("track list runs past the resource"); r.count(t, n, 12); V name = r.text(a + 0x30), tracks = V::list(); int64_t frames = 1; const auto blocks = r.r.array(a + 0x50);
            for (size_t b : blocks) { if (b == None) Fail("block header past the resource"); frames += r.u16(b + 0x16) - 1; } if (frames != r.u16(a + 0x24)) Fail("block frame counts do not add up to the animation");
            for (size_t i = 0; i < n; i++) { const uint32_t bone = r.u32(t + 12 * i), f = r.u32(t + 12 * i + 8); if (f != 0 && f != 2 && f != 3 && f != 4) Fail("unknown track value format"); if (tracks.l.size() >= tree::kMost) { tracks.more = n - i; break; } auto it = bones.find(bone); tracks.add(V::dict({{"bone", HexOf(bone, "%08llx")}, {"bone_name", it == bones.end() ? V() : V(it->second)}, {"kind", HexOf(r.u32(t + 12 * i + 4), "%08llx")}, {"format", (int64_t)f}})); }
            out.add(V::dict({{"name", name.none() ? V("") : name}, {"frames", (int)r.u16(a + 0x24)}, {"duration", r.f(a + 0x28)}, {"blocks", (int64_t)blocks.size()}, {"tracks", tracks}}));
        }
    };
    if (version == 78) dictionary(0); else if (const size_t l = r.ptr(0x70); l != None) for (int i = 0, n = r.u16(0x78); i < n; i++) if (const size_t d = r.ptr(l + 16 * i); d != None) dictionary(d);
    return out;
}

// ============================================================ ray tracing structures
static V Rays(const R& r, int version) {
    if (version == 16) {
        const size_t h = r.ptr(0x20); V items = V::list(); const auto l = r.r.array(0x30); for (size_t i = 0; i < l.size(); i++) items.add(V::dict({{"drawable hash", h == None ? V() : V(HexOf(r.u32(h + 4 * i), "%08llx"))}, {"bvh member hash", l[i] == None ? V() : V(HexOf(r.u64(l[i] + 0x10), "%016llx"))}}));
        return V::dict({{"kind", "BvhDwd (dictionary of v15 references)"}, {"items", items}});
    }
    const uint32_t count = r.u32(0x10); const size_t sel = r.ptr(0x18); if (sel == None || !count || count > 64) Fail("root without selections (count " + std::to_string(count) + ")"); V selections = V::list(); for (uint32_t i = 0; i < count; i++) selections.add(HexOf(r.u64(sel + 8 * i), "0x%016llx"));
    const size_t turn = r.ptr(0x38), g = r.ptr(0x20); if (turn == None) Fail("root without a transform"); if (g == None) Fail("root without a structure"); V transform = V::list(); for (int i = 0; i < 3; i++) transform.add(r.fl(turn + 16 * i, 4));
    const uint64_t end = r.u64(g + 0x20), start = r.u64(g + 0x28); const size_t at = g + (size_t)(end < start ? 56 : end - start); r.r.Need(at, 64); uint32_t w[16]; for (int i = 0; i < 16; i++) w[i] = r.u32(at + 4 * i); const size_t header = ((size_t)w[1] + 1) * 64;
    if (!(w[0] >> 24 & 1)) Fail("structure is not dehydrated (flags " + HexOf(w[0]) + ")");
    struct Rg { size_t a, b; bool wide; }; std::vector<Rg> ranges; { const size_t ca = at + header - 4, n = r.u32(ca); if (n > r.d.size() / 8 || ca < 8 * n) Fail("node range table"); size_t cur = w[10], prev = 0; for (size_t i = 0; i < n; i++) { const size_t e32 = r.u32(ca - 8 * n + 8 * i), e16 = r.u32(ca - 8 * n + 8 * i + 4); if (e32 < prev || e16 < e32) Fail("node ranges out of order: " + HexOf(e32) + " " + HexOf(e16) + " after " + HexOf(prev)); for (int k = 0; k < 2; k++) { const size_t s = k ? (e16 - e32) >> 6 << 6 : (e32 - prev) >> 7 << 7; if (s) ranges.push_back({cur, cur + s, !k}); cur += s; } prev = e16; } }
    if (w[3] > 1 << 22) Fail("leaf count " + std::to_string(w[3]) + " is no header"); std::set<int> geometries; int64_t opaque = 0, paired = 0; V leaves = V::list(), nodes = V::list(); size_t boxes = 0;
    for (uint32_t first = 0, group = 0; first < w[3]; first += 2048, group++) {
        const size_t n = std::min<size_t>(2048, w[3] - first), b = at + w[13] + (size_t)group * 0x20000; r.r.Need(b, 11 * n); auto u24 = [&](size_t a) { return (int)(r.d[a] | r.d[a + 1] << 8 | r.d[a + 2] << 16); };
        for (size_t i = 0; i < n; i++) { const int geo = u24(b + 3 * i), fl = r.d[b + 3 * n + i], prim = u24(b + 4 * n + 3 * i), q = u24(b + 7 * n + 3 * i); geometries.insert(geo); opaque += fl & 1; paired += q != 0xFFFFFF; if (first + i < 256) leaves.add(V::dict({{"geometry", geo}, {"flags", HexOf(fl)}, {"primitive", prim}, {"pair", q == 0xFFFFFF ? -1 : q}, {"rotation", HexOf(r.d[b + 10 * n + i])}})); }
    }
    for (auto& q : ranges) {
        const size_t size = q.wide ? 128 : 64, total = (q.b - q.a) / size; boxes += total;
        for (size_t c = 0; c < total; c += 64) {
            const size_t n = std::min<size_t>(64, total - c), base = at + q.a + c * size; size_t pointer = base + 4 * n, kids = 0, planes = 0; for (size_t i = 0; i < n; i++) { const uint32_t x = r.u32(base + 4 * i); kids += x >> 24; for (int b = 0; b < 24; b++) planes += x >> b & 1; } r.r.Need(pointer, 4 * kids + planes * (q.wide ? 4 : 2));
            size_t value = pointer + 4 * kids;
            for (size_t i = 0; i < n; i++) {
                const uint32_t x = r.u32(base + 4 * i), k = x >> 24; V ch = V::list(); for (uint32_t j = 0; j < 4; j++) { const uint32_t p = j < k ? r.u32(pointer + 4 * j) : ~0u; ch.add(p == ~0u ? V("-") : V(HexOf(p))); } int stored = 0;
                for (int b = 0; b < 24; b++) if (x >> b & 1) { stored += !std::isnan(q.wide ? r.f(value) : r.half(value)); value += q.wide ? 4 : 2; } pointer += 4 * k; if (nodes.l.size() < 256) nodes.add(V::dict({{"at", HexOf(q.a + (c + i) * size)}, {"kind", q.wide ? "f32" : "f16"}, {"children", ch}, {"stored planes", stored}}));
            }
        }
    }
    V frame; { const uint32_t x = w[15]; V center = V::list(), scale = V::list(); if (x != 0x7F7F7F && (x >> 24 & 0x3F)) frame = "frame orientation " + std::to_string(x >> 24 & 0x3F) + " is not read (header +0x3C " + HexOf(x) + ")"; else { for (int a = 0; a < 3; a++) { const float lo = (float)r.f(at + 0x10 + 4 * a), hi = (float)r.f(at + 0x1C + 4 * a); const bool id = x == 0x7F7F7F; center.add(!id && (x >> 30 & 1) && (hi < 0 || lo > 0) ? (double)((hi + lo) * 0.5f) : 0.0); scale.add(!id && x >> 31 ? ldexp(1.0, (int)(x >> 8 * a & 0xFF) - 127) : 1.0); } frame = V::dict({{"center", center}, {"scale", scale}}); } }
    V rg = V::list(), named = V::list(); for (auto& q : ranges) rg.add(V::dict({{"from", HexOf(q.a)}, {"to", HexOf(q.b)}, {"kind", q.wide ? "f32 box" : "f16 box"}})); for (int x : geometries) named.add(x);
    V s = V::dict({{"flags", HexOf(w[0])}, {"dehydrated", true}, {"parent links", (w[0] >> 18 & 1) != 0}, {"header bytes", (int64_t)header}, {"geometry crc32c", HexOf(w[2], "0x%08llx")}, {"leaves", w[3]}, {"bounds low", r.fl(at + 0x10, 3)}, {"bounds high", r.fl(at + 0x1C, 3)}, {"root pointer", HexOf(w[12])}, {"nodes at", HexOf(w[10])}, {"leaves at", HexOf(w[13])},
        {"word 0x2c", HexOf(w[11])}, {"word 0x38", HexOf(w[14])}, {"frame (word 0x3c)", HexOf(w[15])}, {"frame", frame}, {"node ranges", rg}, {"box nodes", (int64_t)boxes}, {"geometries named", named}, {"opaque leaves", opaque}, {"paired leaves", paired}, {"leaf table (first 256)", leaves}, {"nodes (first 256)", nodes}});
    return V::dict({{"kind", version == 15 ? "BvhDrawable" : "BvhFragment"}, {"drawable lod", (int)(r.u64(sel) >> 54 & 3)}, {"selections", selections}, {"traced geometry hash", HexOf(r.u64(0x40), "0x%016llx")}, {"transform", transform}, {"structure", s}});
}

// ============================================================ Scaleform movies and Bink videos
static bool Movie(const Bytes& file, V& out) {
    static const std::map<int, const char*> names = {{0, "End"}, {1, "ShowFrame"}, {2, "DefineShape"}, {4, "PlaceObject"}, {5, "RemoveObject"}, {6, "DefineBits"}, {7, "DefineButton"}, {8, "JPEGTables"}, {9, "SetBackgroundColor"}, {10, "DefineFont"}, {11, "DefineText"}, {12, "DoAction"}, {13, "DefineFontInfo"}, {14, "DefineSound"}, {15, "StartSound"}, {17, "DefineButtonSound"}, {18, "SoundStreamHead"}, {19, "SoundStreamBlock"}, {20, "DefineBitsLossless"}, {21, "DefineBitsJPEG2"},
        {22, "DefineShape2"}, {23, "DefineButtonCxform"}, {24, "Protect"}, {26, "PlaceObject2"}, {28, "RemoveObject2"}, {32, "DefineShape3"}, {33, "DefineText2"}, {34, "DefineButton2"}, {35, "DefineBitsJPEG3"}, {36, "DefineBitsLossless2"}, {37, "DefineEditText"}, {39, "DefineSprite"}, {43, "FrameLabel"}, {45, "SoundStreamHead2"}, {46, "DefineMorphShape"}, {48, "DefineFont2"}, {56, "ExportAssets"}, {57, "ImportAssets"}, {58, "EnableDebugger"}, {59, "DoInitAction"}, {60, "DefineVideoStream"}, {61, "VideoFrame"},
        {62, "DefineFontInfo2"}, {64, "EnableDebugger2"}, {65, "ScriptLimits"}, {66, "SetTabIndex"}, {69, "FileAttributes"}, {70, "PlaceObject3"}, {71, "ImportAssets2"}, {73, "DefineFontAlignZones"}, {74, "CSMTextSettings"}, {75, "DefineFont3"}, {76, "SymbolClass"}, {77, "Metadata"}, {78, "DefineScalingGrid"}, {82, "DoABC"}, {83, "DefineShape4"}, {84, "DefineMorphShape2"}, {86, "DefineSceneAndFrameLabelData"}, {87, "DefineBinaryData"}, {88, "DefineFontName"}, {89, "StartSound2"}, {90, "DefineBitsJPEG4"}, {91, "DefineFont4"}};
    const bool packed = file[0] == 'C'; Bytes d = file; if (file.size() < 9) return false; uint32_t length; memcpy(&length, &file[4], 4);
    if (packed) { if (length > 1u << 28) return false; try { d.assign(file.begin(), file.begin() + 8); d[0] = 'G'; const Bytes body = rpf9::Inflate(&file[8], file.size() - 8, length); d.insert(d.end(), body.begin(), body.end()); if (d.size() > std::max<size_t>(length, 8)) d.resize(length); } catch (std::exception&) { return false; } }
    if (length != d.size() || d.size() <= 8) return false;
    struct Tag { int code; size_t start, a, b; }; const V cut; auto u16 = [&](size_t a, size_t e) { return a + 2 <= e ? d[a] | d[a + 1] << 8 : -1; };
    auto bits = [&](size_t base, size_t e, size_t bit, int w, int64_t& v) { v = 0; for (int i = 0; i < w; i++, bit++) { if (base + bit / 8 >= e) return false; v = v << 1 | (d[base + bit / 8] >> (7 - bit % 8) & 1); } if (w && v >> (w - 1)) v -= (int64_t)1 << w; return true; };
    auto tags = [&](size_t a, size_t e, std::vector<Tag>& o) { if (a > e) return false; while (a < e) { const int h = u16(a, e); if (h < 0) return false; size_t body = a + 2, n = h & 63; if (n == 63) { if (a + 6 > e) return false; uint32_t l; memcpy(&l, &d[a + 2], 4); n = l; body = a + 6; } if (n > e - body) return false; o.push_back({h >> 6, a, body, body + n}); if (!(h >> 6)) break; a = body + n; } return true; };
    auto placements = [&](const std::vector<Tag>& l, V& o) {
        o = V::list(); int frame = 0;
        for (auto& t : l) {
            int depth = -1, ch = -1; const char* what = "";
            switch (t.code) {
            case 1: frame = std::min(frame + 1, 0xFFFF); continue; case 4: depth = u16(t.a + 2, t.b); ch = u16(t.a, t.b); what = "place"; if (ch < 0) return false; break;
            case 26: { if (t.a >= t.b) return false; const int f = d[t.a]; depth = u16(t.a + 1, t.b); if (f & 2) { ch = u16(t.a + 3, t.b); if (ch < 0) return false; what = f & 1 ? "replace" : f & 0x40 ? "mask" : "place"; } else what = "modify"; break; }
            case 70: depth = u16(t.a + 2, t.b); what = "unread"; break; case 5: depth = u16(t.a + 2, t.b); what = "remove"; break; case 28: depth = u16(t.a, t.b); what = "remove"; break; default: continue;
            }
            if (depth < 0) return false; o.add(V::dict({{"frame", frame}, {"depth", depth}, {"change", what}, {"character", ch < 0 ? V() : V(ch)}}));
        } return true;
    };
    const int fb = d[8] >> 3; const size_t first = 8 + (5 + 4 * fb + 7) / 8 + 4; std::vector<Tag> all; if (!tags(first, d.size(), all)) return false; V stage = V::list(); for (int i = 0; i < 4; i++) { int64_t v; stage.add(bits(8, d.size(), 5 + i * fb, fb, v) ? V(v) : V()); }
    V counts = V::dict(), list = V::list(), shapes = V::dict(), sprites = V::dict(), classes = V::dict(), timeline; std::map<int, int> shapeCount; bool buttons = false, spritesCut = false, classesCut = false;
    for (auto& t : all) { auto it = names.find(t.code); const std::string n = it == names.end() ? "tag " + std::to_string(t.code) : it->second; bool found = false; for (auto& [k, v] : counts.d) if (k == n) { v.n.i++; found = true; } if (!found) counts.put(n, 1); list.add(V::dict({{"tag", n}, {"code", t.code}, {"at", (int64_t)t.start}, {"bytes", (int64_t)(t.b - t.a)}})); buttons |= t.code == 7 || t.code == 34; if (t.code == 32) if (const int id = u16(t.a, t.b); id >= 0) shapeCount[id]++; }
    for (auto& [id, n] : shapeCount) if (n == 1) for (auto& t : all) if (t.code == 32 && u16(t.a, t.b) == id) {
        const size_t s = t.a + 2; if (s >= t.b) break; const int w = d[s] >> 3; int64_t v[4]; bool ok = true; for (int i = 0; i < 4; i++) ok &= bits(s, t.b, 5 + i * w, w, v[i]); size_t at = s + (5 + 4 * w + 7) / 8; if (!ok || at >= t.b) break; int c = d[at]; if (c == 0xFF) { at += 2; c = u16(at - 1, t.b); if (c < 0) break; }
        V rgba; if (c >= 1 && at + 1 < t.b && !d[at + 1]) { if (at + 6 > t.b) break; rgba = V::list(); for (int k = 0; k < 4; k++) rgba.add((int)d[at + 2 + k]); } shapes.put(std::to_string(id), V::dict({{"low", Pair(v[0], v[2])}, {"high", Pair(v[1], v[3])}, {"rgba", rgba}})); break;
    }
    for (auto& t : all) if (t.code == 39 && !spritesCut) { std::vector<Tag> own; const int id = u16(t.a, t.b); V p; if (id < 0 || t.a + 4 > t.b || !tags(t.a + 4, t.b, own) || !placements(own, p)) spritesCut = true; else sprites.set(std::to_string(id), p); }
    for (auto& t : all) if (t.code == 76 && !classesCut) { const int n = u16(t.a, t.b); if (n < 0) { classesCut = true; break; } size_t at = t.a + 2; for (int i = 0; i < n; i++) { const int c = u16(at, t.b); const void* e = at + 2 <= t.b ? memchr(&d[0] + at + 2, 0, t.b - at - 2) : nullptr; if (c < 0 || !e) { classesCut = true; break; } const size_t end = (const uint8_t*)e - &d[0]; classes.set(std::to_string(c), R::Latin(&d[0] + at + 2, end - at - 2)); at = end + 1; } }
    if (!placements(all, timeline)) timeline = "a placement is cut short";
    out = V::dict({{"compressed", packed}, {"version", (int)d[3]}, {"bytes", (int64_t)d.size()}, {"stage twips", stage}, {"frame rate", d[first - 3] + d[first - 4] / 256.0}, {"frames", u16(first - 2, d.size())}, {"tag counts", counts}, {"defines buttons", buttons}, {"classes", classesCut ? V("table cut short") : classes}, {"shapes", shapes}, {"timeline", timeline}, {"sprites", spritesCut ? V("a sprite is cut short") : sprites}, {"tags", list}});
    return true;
}
static V Bink(const Bytes& d) {
    static const char* const f[] = {"file size - 8", "frames", "largest frame bytes", "frames (repeat)", "width", "height", "fps numerator", "fps denominator", "flags", "audio tracks"}; V o = V::dict(); o.put("format", std::string("Bink 2 (") + std::string((const char*)&d[0], 4) + ")"); uint32_t v[10]; memcpy(v, &d[4], 40);
    for (int i = 0; i < 10; i++) o.put(f[i], i == 8 ? V(HexOf(v[i])) : V(v[i])); o.put("duration s", v[6] ? V(tree::Round((double)v[1] * v[7] / v[6], 3)) : V()); return o;
}

// ============================================================ everything
static V Models(const Bytes& d, uint32_t system, int version) {
    V out = V::list(); const Resource res(d, system); for (auto& m : raw::Models(res, version, -1, false)) { V l = V::list(); for (auto& p : m.parts) l.add(V::dict({{"lod", p.lod}, {"geometry", p.geometry}, {"vertices", (int64_t)(p.pos.size() / 3)}, {"triangles", (int64_t)(p.idx.size() / 3)}})); out.add(V::dict({{"drawable", m.named ? V(m.hash) : V()}, {"meshes", l}})); } return out;
}
bool Decode(const Bytes& d, int version, uint32_t system, const Names& names, const std::wstring& data, V& out) {
    if (d.size() >= 48 && !memcmp(d.data(), "KB2", 3)) { out = Bink(d); return true; } if (d.size() >= 3 && (!memcmp(d.data(), "GFX", 3) || !memcmp(d.data(), "CFX", 3))) return Movie(d, out);
    if (Structured(d, system, names, out)) return true; if (version < 0) return false; const Resource res(d, system); const R r(res);
    switch (version) {
    case 2: case 4: out = Models(d, system, version); return true; case 3: out = Fragment(r); return true; case 6: out = Tree(ReadBound(r, 0)); return true;
    case 5: out = V::list(); for (auto& t : texdict::List(d, system)) { V s = V::list(); s.add(t.width); s.add(t.height); s.add(t.depth); out.add(V::dict({{"name", t.name}, {"size", s}, {"levels", t.levels}, {"dxgi", t.dxgi}, {"kind", t.kind}})); } return true;
    case 70: out = Motion{r}.dictionary(); return true; case 102: out = Motion{r}.matchers(); return true; case 72: out = Particles(r, data); return true; case 88: out = Second{r}.read(); return true; case 110: out = Second{r}.maps(); return true;
    case 79: { const Nav n = ReadNav(r); const int64_t i = (int64_t)n.indices.size(), p = (int64_t)n.polygons.size(); out = V::dict({{"vertices", V::array({(int64_t)n.vertices.size(), 3}, "float64")}, {"indices", V::array({i}, "int64")}, {"polygons", V::array({p, 2}, "int64")}, {"neighbours", V::array({i}, "int64")}, {"edges_raw", V::array({i, 12}, "uint8")}, {"polygons_raw", V::array({p, 44}, "uint8")}, {"aabb_min", V::array({3}, "float64")}, {"aabb_max", V::array({3}, "float64")}}); return true; }
    case 95: out = Graph(r); return true; case 114: out = Constants(r); return true; case 99: out = Scheme(r); return true; case 100: out = Space(r); return true; case 67: case 78: out = Animations(r, version, data); return true;
    case 69: case 77: case 86: case 109: out = AnimationData(r, version); return true; case 15: case 16: case 17: out = Rays(r, version); return true;
    case 18: { static const std::map<int, const char*> slots = {{4, "normal"}, {9, "tangent"}, {11, "binormal"}, {16, "blend_weights"}, {20, "blend_indices"}, {24, "colour0"}, {25, "colour1"}, {26, "colour2"}, {28, "texcoord0"}, {29, "texcoord1"}, {30, "texcoord2"}, {31, "texcoord3"}}; out = V::list(); for (auto& [n, used] : raw::VertexSets(res)) { std::vector<std::string> s; for (int k : used) if (k) { auto it = slots.find(k); s.push_back(it == slots.end() ? "slot" + std::to_string(k) : it->second); } std::sort(s.begin(), s.end()); V l = V::list(); for (auto& x : s) l.add(x); out.add(V::dict({{"vertices", (int64_t)(n.size() / 3)}, {"streams", l}})); } return true; }
    case 101: out = V::dict({{"note", "GPU buffer of 4-byte elements; layout defined by shaders (not decoded)"}, {"buffer object", HexOf(r.u64(0x10))}}); return true; case 103: out = V::dict({{"note", "GPU buffer of 4-byte elements; layout defined by shaders (not decoded)"}, {"buffer object", HexOf(r.u64(0x10))}, {"category hash", HexOf(r.u32(0x58))}}); return true;
    }
    return false;
}
}
