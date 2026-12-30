// The game's structured data: PSO files ("PSIN", in two dialects), parsed resources ("0DRP") and binary XML ("RBF0").
#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>
#include <unordered_set>

#include "decode.h"

namespace decode {
using tree::V; using tree::HexOf; using tree::Round;
[[noreturn]] static void Fail(const std::string& s) { throw std::runtime_error(s); }
constexpr uint64_t kFill = 0xAAAAAAAAAAAAAAAAull;

struct Reader {
    const Bytes& d;
    template <class T> T get(size_t at) const { if (at > d.size() || sizeof(T) > d.size() - at) Fail("read past the end of the file"); T v; memcpy(&v, d.data() + at, sizeof v); return v; }
    template <class T> T big(size_t at) const { if (at > d.size() || sizeof(T) > d.size() - at) Fail("read past the end of the file"); uint8_t b[sizeof(T)]; for (size_t i = 0; i < sizeof(T); i++) b[i] = d[at + sizeof(T) - 1 - i]; T v; memcpy(&v, b, sizeof v); return v; }
    std::string text(size_t at, size_t n) const { if (at >= d.size()) return ""; return tree::Replace(std::string((const char*)&d[at], std::min(n, d.size() - at))); }
    std::string ctext(size_t at) const { if (at >= d.size()) return ""; const void* e = memchr(&d[at], 0, d.size() - at); return text(at, e ? (const uint8_t*)e - &d[at] : d.size() - at); }
    std::string raw(size_t at, size_t n) const { if (at >= d.size()) return ""; return tree::RawHex(&d[at], std::min(n, d.size() - at)); }
};
static std::string NameOf(const Names& names, uint64_t h) { auto it = names.find(h); return it == names.end() ? HexOf(h) : it->second; }
static std::map<std::string, std::pair<size_t, size_t>> Sections(const Bytes& d) {
    Reader r{d}; std::map<std::string, std::pair<size_t, size_t>> o;
    for (size_t at = 0; at + 8 <= d.size();) { const uint32_t n = r.big<uint32_t>(at + 4); if (n < 8 || at + n > d.size()) break; o[std::string((const char*)&d[at], 4)] = {at, n}; at += n; }
    return o;
}
static V ToMap(std::vector<V> entries) {                                   // {key: value} from structures of two members
    V out = V::dict(); std::unordered_map<std::string, size_t> at;
    auto set = [&](std::string k, V v) { auto [it, fresh] = at.try_emplace(k, out.d.size()); if (fresh) out.put(std::move(k), std::move(v)); else out.d[it->second].second = std::move(v); };
    for (auto& e : entries) {
        std::vector<size_t> f; if (e.t == V::Dict) for (size_t i = 0; i < e.d.size(); i++) if (e.d[i].first != "_type") f.push_back(i);
        if (f.size() == 2) set(tree::Name(e.d[f[0]].second), std::move(e.d[f[1]].second)); else set(std::to_string(out.d.size()), std::move(e));
    }
    return out;
}

// ============================================================ VI's PSO and parsed resources
struct Member { uint32_t name, offset; uint16_t type, index; uint32_t ref; };
struct Struct { uint32_t name, size; std::vector<Member> members; };
struct Block { uint32_t type, size; size_t pos; };
static uint16_t Base(uint16_t t) { return t > 0xFF && (t & 0xFF) != 0x4D && (t & 0xFF) != 0x4F ? t & 0xFF : t; }

struct Pso : Reader {
    const Names& names; std::unordered_map<uint32_t, Struct> structs; uint32_t rootType = 0; std::unordered_map<uint32_t, std::unordered_map<uint64_t, uint32_t>> enums; std::vector<Block> blocks;
    std::unordered_set<size_t> visiting; std::unordered_set<uint32_t> reached; bool all = false;       // all: long lists to their end (to find what refers to what)
    Pso(const Bytes& b, const Names& n) : Reader{b}, names(n) {}

    void Add(Struct s, bool first) { if (first) rootType = s.name; structs[s.name] = std::move(s); }
    std::vector<Member> Members(size_t at, size_t n) const { std::vector<Member> m(n); for (size_t i = 0; i < n; i++) m[i] = get<Member>(at + 16 * i); return m; }
    void ReadPsin() {
        auto s = Sections(d); auto need = [&](const char* n) { auto it = s.find(n); if (it == s.end()) Fail(std::string("no section ") + n); return it->second; };
        auto [off, size] = need("LSCH"); size_t at = off + 8, end = off + size; std::vector<std::pair<Struct, uint16_t>> list;
        while (at + 32 <= end && get<uint64_t>(at + 16) == kFill) { list.push_back({{get<uint32_t>(at), get<uint32_t>(at + 24), {}}, get<uint16_t>(at + 30)}); at += 32; }
        if (list.empty()) Fail("no structures"); bool first = true;
        for (auto& [x, n] : list) { x.members = Members(at, n); at += 16 * (size_t)n; Add(std::move(x), first); first = false; }
        std::tie(off, size) = need("LENM"); end = off + size;
        for (at = off + 8; at + 24 <= end;) { const uint32_t name = get<uint32_t>(at); const uint64_t n = get<uint64_t>(at + 16); at += 24; if (n > (end - at) / 16) break; auto& e = enums[name]; e.clear(); for (uint64_t i = 0; i < n; i++, at += 16) e[get<uint64_t>(at)] = get<uint32_t>(at + 8); }
        std::tie(off, size) = need("PSIN"); at = off + 8; while (get<uint64_t>(at + 8) == kFill) { blocks.push_back({get<uint32_t>(at), get<uint32_t>(at + 4), 0}); at += 16; }
        size_t pos = off + (at - off + 15) / 16 * 16; for (auto& b : blocks) { b.pos = pos; pos = off + (pos - off + b.size + 15) / 16 * 16; }
    }
    size_t Position(uint64_t a, size_t n, uint32_t system) const {
        if (!a && !n) return 0; const uint64_t p = a >= 0x60000000 ? system + a - 0x60000000 : a - 0x50000000; if (p > d.size() || n > d.size() - p) Fail("address " + HexOf(a) + " outside the resource"); return (size_t)p;
    }
    uint32_t rootBlock = 0;
    void ReadPres(uint32_t system) {
        const uint16_t ns = get<uint16_t>(0x48), ne = get<uint16_t>(0x4A), nb = get<uint16_t>(0x4C); if (!ns) Fail("parsed resource has no struct definitions");
        size_t t = Position(get<uint64_t>(0x28), ns * 32, system); for (int i = 0; i < ns; i++, t += 32) { const uint16_t n = get<uint16_t>(t + 30); Add({get<uint32_t>(t), get<uint32_t>(t + 24), Members(Position(get<uint64_t>(t + 16), n * 16, system), n)}, !i); }
        t = Position(get<uint64_t>(0x30), ne * 24, system); for (int i = 0; i < ne; i++, t += 24) { const uint64_t n = get<uint64_t>(t + 16); if (n > d.size() / 16) Fail("enum"); const size_t v = Position(get<uint64_t>(t + 8), (size_t)n * 16, system); auto& e = enums[get<uint32_t>(t)]; e.clear(); for (uint64_t k = 0; k < n; k++) e[get<uint64_t>(v + 16 * k)] = get<uint32_t>(v + 16 * k + 8); }
        t = Position(get<uint64_t>(0x38), nb * 16, system); for (int i = 0; i < nb; i++, t += 16) { const uint32_t n = get<uint32_t>(t + 4); blocks.push_back({get<uint32_t>(t), n, Position(get<uint64_t>(t + 8), n, system)}); }
        rootBlock = get<uint32_t>(0x20); if (rootBlock < 1 || rootBlock > nb) Fail("root block " + std::to_string(rootBlock) + " out of range (" + std::to_string(nb) + " blocks)");
    }

    struct Spec { const Member* m = nullptr; const std::vector<Member>* of = nullptr; explicit operator bool() const { return m != nullptr; } };
    static Spec SpecOf(const Member& m, const std::vector<Member>& of) {
        const uint16_t t = Base(m.type); if ((t != 0x5C && t != 0x52 && t != 0x50 && t != 0x53 && t != 0x5E && t != 0x76) || m.index >= of.size()) return {}; return {&of[m.index], &of};
    }
    static size_t Primitive(uint16_t t) {
        if (t > 0xFF && (t & 0xFF) == 0x4D) return 4; if (t > 0xFF && (t & 0xFF) == 0x4F) return 8;
        switch (t) {
        case 0x01: case 0x11: case 0x10: case 0x63: case 0x60: return 1; case 0x13: case 0x12: case 0x20: case 0x64: case 0x61: return 2;
        case 0x15: case 0x21: case 0x4A: case 0x4B: case 0x65: case 0x14: case 0x62: return 4; case 0x08: case 0x16: case 0x17: case 0x30: case 0x0C: case 0x07: case 0x42: case 0x0A: return 8;
        case 0x32: return 12; case 0x71: return 24; case 0x35: return 48; case 0x36: return 64;
        case 0x22: case 0x31: case 0x33: case 0x34: case 0x44: case 0x5C: case 0x52: case 0x67: case 0x75: case 0x77: case 0x73: case 0x5A: case 0x0D: case 0x5E: case 0x76: return 16;
        } return 0;
    }
    size_t ElementSize(const Spec& s) const {
        if (!s) return 0; const uint16_t t = Base(s.m->type);
        if (t == 5) if (auto it = structs.find(s.m->ref); it != structs.end()) return it->second.size;
        if (t == 0x50 || t == 0x53) { const size_t inner = ElementSize(SpecOf(*s.m, *s.of)); return inner ? s.m->ref * inner + (t == 0x53 ? 4 : 0) : 0; }
        return Primitive(t);
    }
    bool Ref(uint64_t ref, size_t& at) { const uint32_t b = ref & 0xFFFFF; if (!b || b > blocks.size()) return false; reached.insert(b); at = blocks[b - 1].pos + (size_t)(ref >> 20); return true; }
    const Block& BlockOf(uint64_t ref) const { return blocks[(ref & 0xFFFFF) - 1]; }
    const Struct* Pair(uint64_t ref) const { const uint32_t b = ref & 0xFFFFF; if (!b || b > blocks.size()) return nullptr; auto it = structs.find(blocks[b - 1].type); return it == structs.end() ? nullptr : &it->second; }
    V Floats(size_t at, int n) const { V v = V::list(); for (int i = 0; i < n; i++) v.add(Round(get<float>(at + 4 * i), 4)); return v; }
    V Hash(uint64_t h) const { return NameOf(names, h); }
    V EnumValue(uint32_t ref, uint64_t x) const { auto it = enums.find(ref); if (it == enums.end()) return (int64_t)x; auto v = it->second.find(x); return Hash(v == it->second.end() ? x : v->second); }

    V Scalar(uint16_t t, uint32_t ref, size_t at, int64_t size) const {
        if (t > 0xFF && (t & 0xFF) == 0x4D) return Hash(get<uint32_t>(at)); if (t > 0xFF && (t & 0xFF) == 0x4F) return HexOf(get<uint64_t>(at));
        switch (t) {
        case 0x60: return EnumValue(ref, get<uint8_t>(at)); case 0x61: case 0x64: return EnumValue(ref, get<uint16_t>(at)); case 0x62: return EnumValue(ref, get<uint32_t>(at));
        case 0x01: case 0x11: case 0x63: return (int)get<uint8_t>(at); case 0x10: return (int)get<int8_t>(at); case 0x13: case 0x20: return (int)get<uint16_t>(at); case 0x12: return (int)get<int16_t>(at);
        case 0x15: return get<int32_t>(at); case 0x21: case 0x14: return Round(get<float>(at), 4); case 0x4A: case 0x4B: return Hash(get<uint32_t>(at)); case 0x65: return get<uint32_t>(at);
        case 0x08: return get<int64_t>(at); case 0x16: case 0x17: case 0x30: case 0x0C: return get<uint64_t>(at);
        case 0x22: case 0x31: case 0x33: case 0x34: return Floats(at, 4); case 0x32: return Floats(at, 3); case 0x35: return Floats(at, 12); case 0x36: return Floats(at, 16);
        }
        return V::dict({{"type", HexOf(t)}, {"raw", raw(at, (size_t)std::max<int64_t>(size, 0))}});
    }
    V Elements(bool have, size_t at, uint64_t count, const Spec& s) {
        if (!have || !s || !count) return V::list(); const size_t size = ElementSize(s);
        if (!size) return V::dict({{"type", HexOf(s.m->type)}, {"raw", "array of unknown element size"}, {"count", (int64_t)count}});
        V v = V::list(); const Spec inner = SpecOf(*s.m, *s.of);
        for (uint64_t i = 0; i < count; i++) { if (i >= tree::kMost && !all) { v.more = (size_t)(count - i); break; } v.add(Value(s.m->type, s.m->ref, at + (size_t)i * size, (int64_t)size, inner)); }
        return v;
    }
    V Pointer(size_t at) {
        const uint64_t ref = get<uint64_t>(at) & ~(1ull << 63); size_t to; if (!Ref(ref, to)) return {}; const Block& b = BlockOf(ref); if (!structs.count(b.type)) return HexOf(ref);
        if (!visiting.insert(to).second) return V::dict({{"_ref", HexOf(ref)}}); struct Out { std::unordered_set<size_t>& s; size_t k; ~Out() { s.erase(k); } } out{visiting, to}; return StructAt(b.type, to);
    }
    V HashTable(size_t at, bool map) {
        const uint32_t groups = get<uint32_t>(at), count = get<uint32_t>(at + 4); const uint64_t ref = get<uint64_t>(at + 8); size_t start; if (!groups || !Ref(ref, start)) return map ? V::dict() : V::list();
        const uint32_t type = BlockOf(ref).type; auto it = structs.find(type); const Member *control = nullptr, *slots = nullptr; size_t which = 0;
        if (it != structs.end()) { auto& m = it->second.members; for (size_t i = 0; i < m.size(); i++) if (m[i].name == 0xB8794C89) control = &m[i]; else if (m[i].name == 0x93C495AF) { slots = &m[i]; which = i; } }
        if (!control || !slots) return V::dict({{"type", "unknown group struct"}, {"group", HexOf(type)}});
        const Member& e = it->second.members[which ? which - 1 : it->second.members.size() - 1]; const size_t size = (it->second.size - slots->offset) / 16; std::vector<V> v;
        for (uint32_t g = 0; g < groups; g++) { const size_t base = start + g * (size_t)it->second.size; for (int i = 0; i < 16; i++) if (!(get<uint8_t>(base + control->offset + i) & 0x80)) v.push_back(Value(e.type, e.ref, base + slots->offset + i * size, (int64_t)size, {})); }
        if (v.size() != count) return V::dict({{"type", "map count mismatch"}, {"expected", (int64_t)count}, {"found", (int64_t)v.size()}});
        if (map) return ToMap(std::move(v)); V l = V::list(); for (auto& x : v) l.add(std::move(x)); return l;
    }
    V Value(uint16_t type, uint32_t ref, size_t at, int64_t size, const Spec& spec) {
        const uint16_t t = Base(type); size_t to = 0;
        switch (t) {
        case 0x05: return StructAt(ref, at);
        case 0x5C: case 0x5E: { const uint32_t n = get<uint32_t>(at); const uint64_t r = get<uint64_t>(at + 8) & ~(1ull << 63); const bool have = n && Ref(r, to); return Elements(have, to, n, spec); }
        case 0x52: { const uint16_t n = get<uint16_t>(at + 8); const bool have = n && Ref(get<uint64_t>(at), to); return Elements(have, to, n, spec); }
        case 0x50: return Elements(true, at, ref, spec);
        case 0x53: { const size_t e = ElementSize(spec); if (!e) return V::list(); return Elements(true, at, std::min(get<uint32_t>(at + ref * e), ref), spec); }
        case 0x75: return HashTable(at, true); case 0x77: return HashTable(at, false);
        case 0x71: case 0x73: {
            const bool sorted = t == 0x71; const uint64_t r = get<uint64_t>(at + 8); const uint32_t count = sorted ? get<uint16_t>(at + 16) : get<uint32_t>(at + 4), n = sorted ? count : get<uint32_t>(at);
            const bool have = count && Ref(r, to); const Struct* p = Pair(r); if (!have || !p) return V::dict(); std::vector<V> v; const uint32_t kind = p->name; const size_t e = p->size;
            for (uint32_t i = 0; i < n; i++) if (sorted || get<uint32_t>(to + i * e)) v.push_back(StructAt(kind, to + i * e));
            if (!sorted && v.size() != count) return V::dict({{"type", "map count mismatch"}, {"expected", (int64_t)count}, {"found", (int64_t)v.size()}});
            return ToMap(std::move(v));
        }
        case 0x44: { const uint8_t last = get<uint8_t>(at + 15); if (last & 0x80) return text(at, std::min(last & 0x7F, 16)); const uint16_t n = get<uint16_t>(at + 8); return n && Ref(get<uint64_t>(at), to) ? V(text(to, n)) : V(""); }
        case 0x07: case 0x0A: return Pointer(at);
        case 0x42: return Ref(get<uint64_t>(at), to) ? V(ctext(to)) : V();
        case 0x40: { if (at >= d.size()) return ""; const size_t n = std::min<size_t>(ref, d.size() - at); const void* z = memchr(&d[at], 0, n); return text(at, z ? (const uint8_t*)z - &d[at] : n); }
        case 0x68: { V v = V::list(); auto e = enums.find(ref); for (int64_t i = 0; i < size * 8 && at + i / 8 < d.size(); i++) if (d[at + i / 8] >> (i & 7) & 1) { if (e != enums.end()) if (auto x = e->second.find(i); x != e->second.end()) { v.add(Hash(x->second)); continue; } v.add(i); } return v; }
        case 0x67: {
            const uint64_t r = get<uint64_t>(at); const uint16_t n = get<uint16_t>(at + 8); if (!n || !Ref(r, to)) return V::list(); const uint32_t b = BlockOf(r).type; auto it = structs.find(b); const size_t e = it != structs.end() ? it->second.size : Primitive((uint16_t)b);
            if (!e) return V::dict({{"type", HexOf(b)}, {"raw", "block array of unknown element size"}, {"count", (int)n}}); V v = V::list(); const uint16_t kind = it != structs.end() ? 5 : (uint16_t)b; for (int i = 0; i < n; i++) v.add(Value(kind, b, to + i * e, (int64_t)e, {})); return v;
        }
        case 0x0D: { char b[40]; const uint32_t a = get<uint32_t>(at); const uint16_t p = get<uint16_t>(at + 4), q = get<uint16_t>(at + 6); (void)get<uint64_t>(at + 8); snprintf(b, sizeof b, "%08x-%04x-%04x-%02x%02x-", a, p, q, d[at + 8], d[at + 9]); return b + tree::RawHex(&d[at + 10], 6); }
        case 0x5A: { const uint64_t r = get<uint64_t>(at); V v = V::dict({{"a", (int)get<uint16_t>(at + 8)}, {"b", (int)get<uint16_t>(at + 10)}}); if (!Ref(r, to)) { v.put("bytes", ""); return v; } const Block& b = BlockOf(r); const size_t end = std::min(b.pos + b.size, d.size()); v.put("bytes", to < end ? tree::RawHex(&d[to], end - to) : ""); return v; }
        case 0x76: {
            const uint32_t n = get<uint32_t>(at), count = get<uint32_t>(at + 4); const size_t e = ElementSize(spec); if (!count || !Ref(get<uint64_t>(at + 8), to) || !e) return V::list(); V v = V::list(); size_t found = 0;
            for (uint32_t i = 0; i < n; i++) { const size_t s = to + i * e; if (s + e > d.size()) Fail("read past the end of the file"); if (std::all_of(&d[s], &d[s] + e, [](uint8_t x) { return !x; })) continue; found++; v.add(Value(spec.m->type, spec.m->ref, s, (int64_t)e, {})); }
            if (found != count) return V::dict({{"type", "set count mismatch"}, {"expected", (int64_t)count}, {"found", (int64_t)found}}); return v;
        }
        }
        return Scalar(t, ref, at, size);
    }
    V StructAt(uint32_t type, size_t at) {
        auto it = structs.find(type); if (it == structs.end()) return V::dict({{"type", HexOf(type)}, {"raw", "unknown struct"}});
        const Struct& s = it->second; V out = V::dict(); out.put("_type", Hash(type));
        for (auto& m : s.members) if (m.name != 0x100) {
            uint32_t end = ~0u; for (auto& x : s.members) if (x.name != 0x100 && x.offset > m.offset) end = std::min(end, x.offset);
            out.set(NameOf(names, m.name), Value(m.type, m.ref, at + m.offset, (int64_t)(end == ~0u ? s.size : end) - m.offset, SpecOf(m, s.members)));
        }
        return out;
    }
    V Root() {
        if (rootBlock) return StructAt(blocks[rootBlock - 1].type, blocks[rootBlock - 1].pos);
        for (auto& b : blocks) if (b.type == rootType) return StructAt(rootType, b.pos);
        reached.clear(); all = true;                                       // else the blocks no data refers to
        for (auto& b : blocks) if (auto it = structs.find(b.type); it != structs.end() && it->second.size) for (uint32_t i = 0; i < b.size / it->second.size; i++) StructAt(b.type, b.pos + i * (size_t)it->second.size);
        all = false; std::vector<V> roots; for (size_t i = 0; i < blocks.size(); i++) if (!reached.count((uint32_t)i + 1) && structs.count(blocks[i].type)) roots.push_back(StructAt(blocks[i].type, blocks[i].pos));
        if (roots.empty()) return {}; if (roots.size() == 1) return std::move(roots[0]); V l = V::list(), o = V::dict(); for (auto& r : roots) l.add(std::move(r)); o.put("_roots", std::move(l)); return o;
    }
};

// ============================================================ GTA V's PSO (big endian; 62 files use it)
struct VPso : Reader {
    struct M { uint32_t name; uint8_t type, sub; uint16_t offset; uint32_t ref; }; struct S { uint32_t size; std::vector<M> members; };
    const Names& names; uint32_t root = 0; std::vector<Block> blocks; std::unordered_map<uint32_t, S> structs; std::unordered_map<uint32_t, std::unordered_map<int64_t, uint32_t>> enums; std::set<std::pair<uint32_t, size_t>> visiting;
    VPso(const Bytes& b, const Names& n) : Reader{b}, names(n) {
        auto s = Sections(d); if (!s.count("PSIN") || !s.count("PMAP") || !s.count("PSCH")) Fail("not a V-dialect PSO (needs PSIN, PMAP, PSCH)");
        size_t o = s["PMAP"].first; root = big<uint32_t>(o + 8); const int nb = big<uint16_t>(o + 16); for (int i = 0; i < nb; i++) { const size_t a = o + 24 + 16 * i; blocks.push_back({big<uint32_t>(a), big<uint32_t>(a + 12), big<uint32_t>(a + 4)}); }
        o = s["PSCH"].first; const uint32_t n2 = big<uint32_t>(o + 8);
        for (uint32_t i = 0; i < n2; i++) {
            const uint32_t name = big<uint32_t>(o + 12 + 8 * i); const size_t a = o + big<uint32_t>(o + 16 + 8 * i); const int count = big<uint16_t>(a + 2);
            if (!get<uint8_t>(a)) { S x{big<uint32_t>(a + 4), {}}; for (int k = 0; k < count; k++) { const size_t m = a + 12 + 12 * k; x.members.push_back({big<uint32_t>(m), get<uint8_t>(m + 4), get<uint8_t>(m + 5), big<uint16_t>(m + 6), big<uint32_t>(m + 8)}); } structs[name] = std::move(x); }
            else { auto& e = enums[name]; e.clear(); for (int k = 0; k < count; k++) e[big<int64_t>(a + 4 + 16 * k + 8)] = big<uint32_t>(a + 4 + 16 * k); }
        }
    }
    bool Position(uint32_t p, size_t& at) const { const uint32_t b = p & 0xFFFFF, o = p >> 20; if (!b || b > blocks.size() || o >= blocks[b - 1].size) return false; at = blocks[b - 1].pos + o; return true; }
    uint32_t TypeOf(uint32_t p) const { return blocks[(p & 0xFFFFF) - 1].type; }
    std::string N(uint64_t h) const { return NameOf(names, h); }
    static int ScalarSize(uint8_t t) { switch (t) { case 0: case 1: case 2: return 1; case 3: case 4: return 2; case 5: case 6: case 7: return 4; case 8: return 8; case 9: case 0x14: return 12; case 0x0A: case 0x13: case 0x24: return 16; } return 0; }
    size_t ElementSize(const M& m) const {
        if (m.type == 0x0C) { auto it = structs.find(m.ref); return m.sub == 0 && it != structs.end() ? it->second.size : 8; }
        if (const int n = ScalarSize(m.type)) return n; if (m.type == 0x0B) return m.sub == 2 || m.sub == 0x0E ? 8 : m.sub == 3 ? 16 : 4; return m.type == 0x0E ? 4 : 0;
    }
    V Elements(bool have, size_t at, uint32_t count, const M& m, const std::vector<M>& of) {
        const size_t size = ElementSize(m); if (!have || !count) return V::list(); if (!size) return V::dict({{"type", HexOf(m.type)}, {"sub", (int)m.sub}, {"raw", "array of unknown element size"}, {"count", (int64_t)count}});
        V v = V::list(); for (uint32_t i = 0; i < count; i++) { if (i >= tree::kMost) { v.more = count - i; break; } v.add(Value(m, of, at + i * size)); } return v;
    }
    const M& At(const std::vector<M>& of, size_t i) const { if (i >= of.size()) Fail("member index"); return of[i]; }
    V Unknown(const M& m, size_t at) const { return V::dict({{"type", HexOf(m.type)}, {"sub", (int)m.sub}, {"raw", raw(at, 16)}}); }
    V PointerTo(uint32_t p) {
        size_t at; bool found = Position(p, at); uint32_t type = 0;
        if (found) {                                  // a pointer may address a structure inside a structure
            type = TypeOf(p); auto it = structs.find(type); uint32_t off = it != structs.end() && it->second.size ? (p >> 20) % it->second.size : 0;
            while (off && (it = structs.find(type)) != structs.end()) {
                const M* best = nullptr; for (auto& m : it->second.members) if (m.name != 0x100 && m.type == 0x0C && !m.sub && m.offset <= off) if (auto s = structs.find(m.ref); s != structs.end() && off < m.offset + s->second.size && (!best || m.offset > best->offset)) best = &m;
                if (!best) { found = false; break; } type = best->ref; off -= best->offset;
            }
        }
        if (found) return StructAt(type, at); if (!p) return {};
        const uint32_t b = p & 0xFFFFF; if (!b || b > blocks.size()) return V::dict({{"_ptr", HexOf(p)}, {"_ref", "invalid block"}});
        const uint32_t t = blocks[b - 1].type, off = p >> 20; auto it = structs.find(t); if (it == structs.end() || !it->second.size) return V::dict({{"_ptr", HexOf(p)}, {"_ref", N(t) + "+" + HexOf(off)}});
        const uint32_t i = off / it->second.size, in = off % it->second.size; const M* best = nullptr; for (auto& m : it->second.members) if (m.name != 0x100 && m.offset <= in && (!best || m.offset > best->offset)) best = &m;
        return V::dict({{"_ptr", HexOf(p)}, {"_ref", N(t) + "[" + std::to_string(i) + "]+" + HexOf(in)}, {"_member", best && best->offset == in ? V(N(best->name)) : V()}});
    }
    V Value(const M& m, const std::vector<M>& of, size_t at) {
        size_t to = 0; auto six = [&](int n) { V v = V::list(); for (int i = 0; i < n; i++) v.add(Round(big<float>(at + 4 * i), 6)); return v; };
        switch (m.type) {
        case 0: case 2: return (int)get<uint8_t>(at); case 1: return (int)get<int8_t>(at); case 3: return (int)big<int16_t>(at); case 4: return (int)big<uint16_t>(at); case 5: return big<int32_t>(at); case 6: return big<uint32_t>(at); case 7: return (double)big<float>(at);
        case 8: return six(2); case 9: case 0x14: return six(3); case 0x0A: case 0x13: case 0x24: return six(4);
        case 0x0B:
            if (m.sub == 7 || m.sub == 8 || m.sub == 0x0A) return N(big<uint32_t>(at)); if (m.sub == 0x0E) return HexOf(big<uint64_t>(at));
            if (m.sub == 2 || m.sub == 3) { if (!Position(big<uint32_t>(at), to)) return {}; return m.sub == 3 ? V(text(to, big<uint16_t>(at + 8))) : V(ctext(to)); } break;
        case 0x0C: if (!m.sub) return StructAt(m.ref, at); if (m.sub == 3 || m.sub == 4) return PointerTo(big<uint32_t>(at)); break;
        case 0x0D:
            if (m.sub == 0) { const bool h = Position(big<uint32_t>(at), to); return Elements(h, to, big<uint16_t>(at + 8), At(of, m.ref), of); }
            if (m.sub == 0x0A) { const bool h = Position(big<uint32_t>(at + 8), to); return Elements(h, to, big<uint32_t>(at), At(of, m.ref), of); }
            if (m.sub == 1 || m.sub == 4) return Elements(true, at, m.ref >> 16, At(of, m.ref & 0xFFFF), of); break;
        case 0x0E: { const int32_t v = big<int32_t>(at); if (auto it = enums.find(m.ref); it != enums.end()) if (auto x = it->second.find(v); x != it->second.end()) return N(x->second); return v; }
        case 0x0F:
            if (m.sub == 4) { V v = V::list(); const uint32_t bits = m.ref >> 16; for (uint32_t i = 0; i < bits; i++) if (big<uint32_t>(at + i / 32 * 4) >> (i % 32) & 1) v.add((int64_t)i); return v; }
            if (m.sub == 0) return big<uint32_t>(at); if (m.sub == 1) return (int)big<uint16_t>(at); if (m.sub == 2) return (int)get<uint8_t>(at); break;
        case 0x10:
            if (m.sub == 1) {
                const uint32_t p = big<uint32_t>(at + 8), n = big<uint16_t>(at + 16); if (!Position(p, to)) return V::dict(); std::vector<V> v;
                if (auto it = structs.find(TypeOf(p)); it != structs.end()) { const uint32_t t = it->first; const size_t e = it->second.size; for (uint32_t i = 0; i < n; i++) v.push_back(StructAt(t, to + i * e)); return ToMap(std::move(v)); }
                const M &k = At(of, m.ref >> 16), &x = At(of, m.ref & 0xFFFF); const size_t a = ElementSize(k), b = ElementSize(x); if (!a || !b) return V::dict({{"type", "map"}, {"raw", "pair of unknown size"}, {"count", (int64_t)n}});
                const size_t align = b >= 8 ? 8 : 4, first = (a + align - 1) / align * align, pair = (first + b + align - 1) / align * align; V o = V::dict(); for (uint32_t i = 0; i < n; i++) o.set(tree::Name(Value(k, of, to + i * pair)), Value(x, of, to + i * pair + first)); return o;
            }
            if (m.sub == 3) {
                const uint32_t groups = big<uint32_t>(at), n = big<uint32_t>(at + 4), p = big<uint32_t>(at + 8); if (!Position(p, to)) return V::dict(); auto it = structs.find(TypeOf(p)); if (it == structs.end()) Fail("map of an unknown structure"); const uint32_t t = it->first; const size_t e = it->second.size; std::vector<V> v;
                for (uint32_t g = 0; g < groups; g++) for (int i = 0; i < 16; i++) if (!(get<uint8_t>(to + g * (16 + 16 * e) + i) & 0x80)) v.push_back(StructAt(t, to + g * (16 + 16 * e) + 16 + i * e));
                if (v.size() != n) return V::dict({{"type", "map count mismatch"}, {"expected", (int64_t)n}, {"found", (int64_t)v.size()}}); return ToMap(std::move(v));
            } break;
        }
        return Unknown(m, at);
    }
    V StructAt(uint32_t type, size_t at) {
        auto it = structs.find(type); if (it == structs.end()) return V::dict({{"type", HexOf(type)}, {"raw", "unknown struct"}});
        if (!visiting.insert({type, at}).second) return V::dict({{"_ref", N(type) + "@" + HexOf(at)}}); struct Out { decltype(visiting)& s; std::pair<uint32_t, size_t> k; ~Out() { s.erase(k); } } out{visiting, {type, at}};
        V o = V::dict(); o.put("_type", N(type)); for (auto& m : it->second.members) if (m.name != 0x100) o.set(N(m.name), Value(m, it->second.members, at + m.offset)); return o;
    }
    V Root() { if (root < 1 || root > blocks.size()) Fail("root block"); return StructAt(blocks[root - 1].type, blocks[root - 1].pos); }
};

// ============================================================ binary XML
struct Rbf : Reader {
    size_t at = 4; std::vector<std::string> names; bool wide = false;           // wide: s64 and double values (files with a header)
    struct Token { uint8_t i, t; std::string name; };
    template <class T> T take() { const T v = get<T>(at); at += sizeof(T); return v; }
    std::string Take(size_t n) { if (n > d.size() - std::min(at, d.size())) Fail("text of " + std::to_string(n) + " bytes runs past the end at " + HexOf(at)); std::string s = text(at, n); at += n; return s; }
    static bool Special(const Token& t) { return t.t == 0xFF && (t.i == 0xFB || t.i == 0xFD || t.i == 0xFF); }
    Token Next() { const size_t from = at; Token t{take<uint8_t>(), 0, ""}; t.t = take<uint8_t>(); if (Special(t)) return t; if (t.i == names.size()) names.push_back(Take(take<uint16_t>())); if (t.i >= names.size()) Fail("descriptor " + std::to_string(t.i) + " not defined at " + HexOf(from)); t.name = names[t.i]; return t; }
    bool Value(uint8_t t, V& v) {
        switch (t) { case 0x10: v = wide ? V(take<int64_t>()) : V(take<int32_t>()); return true; case 0x20: v = true; return true; case 0x30: v = false; return true; case 0x40: v = wide ? take<double>() : (double)take<float>(); return true;
        case 0x50: v = V::list(); for (int i = 0; i < 3; i++) v.add((double)take<float>()); return true; } return false;
    }
    V Element(const std::string& name) {
        take<uint32_t>(); const int n = take<uint16_t>(); V o = V::dict(), kids = V::list(), v; o.put("_name", name);
        for (int i = 0; i < n; i++) { const size_t from = at; const Token t = Next(); if (t.t == 0x60) o.set("@" + t.name, Take(take<uint16_t>())); else if (Value(t.t, v)) o.set("@" + t.name, v); else Fail("attribute type " + HexOf(t.t) + " at " + HexOf(from)); }
        for (;;) {
            const size_t from = at; const Token t = Next(); if (t.t == 0xFF && t.i == 0xFF) break;
            if (t.t == 0xFF && t.i == 0xFD) { std::string s = Take(take<uint32_t>()); while (!s.empty() && !s.back()) s.pop_back(); o.set("_data", s); continue; }
            if (Value(t.t, v)) { V k = V::dict(); k.put("_name", t.name); k.put("_value", v); kids.add(std::move(k)); continue; }
            if (t.t) Fail("child type " + HexOf(t.t) + " at " + HexOf(from)); kids.add(Element(t.name));
        }
        if (!kids.l.empty()) o.put("_children", std::move(kids)); return o;
    }
    V Root() {
        Token t = Next(); if (t.i == 0xFB && t.t == 0xFF) { take<uint16_t>(); wide = true; t = Next(); } if (t.t) Fail("root token type " + HexOf(t.t));
        V v = Element(t.name); for (size_t i = at; i < d.size(); i++) if (d[i]) Fail(std::to_string(d.size() - at) + " trailing non-zero bytes at " + HexOf(at)); return v;
    }
};

bool Structured(const Bytes& d, uint32_t system, const Names& names, V& out) {
    auto is = [&](size_t at, const char* m) { return d.size() >= at + 4 && !memcmp(&d[at], m, 4); };
    if (is(0, "PSIN")) { if (Sections(d).count("PSCH")) { VPso p(d, names); out = p.Root(); return true; } Pso p(d, names); p.ReadPsin(); out = p.Root(); return !out.none(); }
    if (is(0x10, "0DRP")) { Pso p(d, names); p.ReadPres(system); out = p.Root(); return true; }
    if (is(0, "RBF0")) { Rbf r{d}; out = r.Root(); return true; }
    return false;
}
}
