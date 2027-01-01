// Reads the game's "parsed resources" (pres.v73 maps, pres.v74 archetypes): a table of structures with their members by hash, and blocks
// of data the values point into as block | offset << 20. Values are read in place, by the hash of the member. Plain "PSIN" files with
// the same tables are read too (without their enums' names).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace pres {

// testing aid: numbers cut to four decimals, as the Python reader does, to compare the two
inline bool g_round = false;
inline float R(float v) { return g_round ? (float)(nearbyint((double)v * 1e4) / 1e4) : v; }

class File;
struct Member { uint32_t name, offset; uint16_t type, index; uint32_t ref; };
struct Struct { uint32_t name = 0, size = 0; uint16_t count = 0; const uint8_t* members = nullptr; Member at(int i) const { Member m; memcpy(&m, members + 16 * i, 16); return m; } };

struct List { const File* f = nullptr; size_t at = 0, count = 0, size = 0; Member spec{}; };        // count values of `size` bytes, of the type in spec

struct Obj {
    const File* f = nullptr; const Struct* s = nullptr; size_t pos = 0;
    explicit operator bool() const { return s != nullptr; }
    uint32_t type() const { return s ? s->name : 0; }
    bool find(uint32_t name, Member& m) const { if (s) for (int i = 0; i < s->count; i++) { uint32_t n; memcpy(&n, s->members + 16 * i, 4); if (n == name) { m = s->at(i); return true; } } return false; }
    bool has(uint32_t name) const { Member m; return find(name, m); }
    uint64_t u(uint32_t name, uint64_t def = 0) const;          // whole numbers, hashes, enum values as the hash of their name, strings as theirs
    float n(uint32_t name, float def = 0) const;
    void vec(uint32_t name, float* out, int k) const;           // what there is; the rest stays as it was
    std::string text(uint32_t name) const;
    List list(uint32_t name) const;
    Obj sub(uint32_t name) const;
    std::vector<Obj> objs(uint32_t name) const;                 // structures, or what pointers to them point at
    std::vector<uint32_t> hashes(uint32_t name) const; std::vector<uint64_t> wholes(uint32_t name) const;
    std::vector<Obj> entries(uint32_t name) const;              // of a map: structures of KEY and VALUE (a sorted map or a hash table)
};
constexpr uint32_t KEY = 0x6098A50E, VALUE = 0x063FA3F2;

class File {
public:
    File(const std::vector<uint8_t>& data, uint32_t system) : d(data), system_(system) {
        if (d.size() >= 0x50 && !memcmp(&d[0], "PSIN", 4)) { Psin(); return; }
        if (d.size() < 0x50 || memcmp(&d[0x10], "0DRP", 4)) return;
        const uint16_t ns = get<uint16_t>(0x48), ne = get<uint16_t>(0x4A), nb = get<uint16_t>(0x4C);
        size_t t = Pos(get<uint64_t>(0x28), ns * 32); structs.resize(ns);
        for (int i = 0; i < ns; i++, t += 32) {
            Struct& s = structs[i]; s.name = get<uint32_t>(t); s.size = get<uint32_t>(t + 24); s.count = get<uint16_t>(t + 30);
            s.members = d.data() + Pos(get<uint64_t>(t + 16), s.count * 16);
        }
        enums_ = Pos(get<uint64_t>(0x30), ne * 24); nenums_ = ne;
        t = Pos(get<uint64_t>(0x38), nb * 16); blocks.resize(nb);
        for (int i = 0; i < nb; i++, t += 16) { blocks[i].type = get<uint32_t>(t); blocks[i].size = get<uint32_t>(t + 4); blocks[i].pos = Pos(get<uint64_t>(t + 8), blocks[i].size); }
        const uint32_t r = get<uint32_t>(0x20); if (r < 1 || r > nb) throw std::runtime_error("root block");
        root = {this, Find(blocks[r - 1].type), blocks[r - 1].pos};
    }
    Obj root;                      // none: another kind of file
    struct Block { uint32_t type, size; size_t pos; };
    std::vector<Struct> structs; std::vector<Block> blocks; const std::vector<uint8_t>& d;

    template <class T> T get(size_t at) const { if (at > d.size() || sizeof(T) > d.size() - at) throw std::runtime_error("read past the file"); T v; memcpy(&v, d.data() + at, sizeof v); return v; }
    const Struct* Find(uint32_t name) const { for (auto& s : structs) if (s.name == name) return &s; return nullptr; }
    const Block* Ref(uint64_t ref, size_t& pos) const {
        ref &= ~(1ull << 63); const size_t b = ref & 0xFFFFF; if (!b || b > blocks.size()) return nullptr;
        pos = blocks[b - 1].pos + (size_t)(ref >> 20); return &blocks[b - 1];
    }
    Obj Pointer(size_t at) const { size_t p; const Block* b = Ref(get<uint64_t>(at), p); if (!b) return {}; const Struct* s = Find(b->type); return s ? Obj{this, s, p} : Obj{}; }
    uint64_t EnumName(uint32_t type, uint64_t value) const {        // the value itself if it has none
        for (int i = 0; i < nenums_; i++) if (get<uint32_t>(enums_ + 24 * i) == type) {
            const size_t n = (size_t)get<uint64_t>(enums_ + 24 * i + 16), v = Pos(get<uint64_t>(enums_ + 24 * i + 8), n * 16);
            for (size_t k = n; k--;) if (get<uint64_t>(v + 16 * k) == value) return get<uint32_t>(v + 16 * k + 8);
        }
        return value;
    }
    static uint16_t Base(uint16_t t) { return t > 0xFF && (t & 0xFF) != 0x4D && (t & 0xFF) != 0x4F ? t & 0xFF : t; }
    static uint32_t Joaat(const std::string& s) { uint32_t h = 0; for (unsigned char c : s) { if (c >= 'A' && c <= 'Z') c += 32; h += c; h += h << 10; h ^= h >> 6; } h += h << 3; h ^= h >> 11; return h + (h << 15); }
    std::string Text(uint16_t type, size_t at) const {
        size_t p = 0, n = 0;
        if (type == 0x44) {
            const uint8_t last = get<uint8_t>(at + 15);
            if (last & 0x80) { p = at; n = last & 0x7F; } else { n = get<uint16_t>(at + 8); if (!n || !Ref(get<uint64_t>(at), p)) return ""; }
        } else if (type == 0x42) { if (!Ref(get<uint64_t>(at), p)) return ""; while (p + n < d.size() && d[p + n]) n++; }
        if (p > d.size() || n > d.size() - p) throw std::runtime_error("string past the file");
        return std::string((const char*)d.data() + p, n);
    }
    uint64_t Whole(uint16_t t, uint32_t ref, size_t at) const {
        t = Base(t);
        if (t > 0xFF) return (t & 0xFF) == 0x4D ? get<uint32_t>(at) : get<uint64_t>(at);
        switch (t) {
        case 0x01: case 0x11: case 0x63: return get<uint8_t>(at);
        case 0x10: return (uint64_t)(int64_t)get<int8_t>(at);
        case 0x12: return (uint64_t)(int64_t)get<int16_t>(at);
        case 0x13: case 0x20: return get<uint16_t>(at);
        case 0x15: return (uint64_t)(int64_t)get<int32_t>(at);
        case 0x4A: case 0x4B: case 0x65: return get<uint32_t>(at);
        case 0x08: case 0x16: case 0x17: case 0x30: case 0x0C: return get<uint64_t>(at);
        case 0x21: case 0x14: return (uint64_t)(int64_t)get<float>(at);
        case 0x60: return EnumName(ref, get<uint8_t>(at)); case 0x61: case 0x64: return EnumName(ref, get<uint16_t>(at)); case 0x62: return EnumName(ref, get<uint32_t>(at));
        case 0x44: case 0x42: return Joaat(Text(t, at));
        }
        throw std::runtime_error("not a whole number");
    }
    float Number(uint16_t t, uint32_t ref, size_t at) const { t = Base(t); return t == 0x21 || t == 0x14 ? R(get<float>(at)) : (float)(int64_t)Whole(t, ref, at); }
    size_t Size(const Member& m, const Struct& s) const {           // bytes of one value of a member's type, 0: unknown
        const uint16_t t = Base(m.type);
        if (t > 0xFF) return (t & 0xFF) == 0x4D ? 4 : 8;
        switch (t) {
        case 0x05: { const Struct* x = Find(m.ref); return x ? x->size : 0; }
        case 0x50: case 0x53: return m.index < s.count ? m.ref * Size(s.at(m.index), s) + (t == 0x53 ? 4 : 0) : 0;
        case 0x01: case 0x11: case 0x10: case 0x63: case 0x60: return 1;
        case 0x12: case 0x13: case 0x20: case 0x64: case 0x61: return 2;
        case 0x15: case 0x21: case 0x14: case 0x4A: case 0x4B: case 0x65: case 0x62: return 4;
        case 0x07: case 0x0A: case 0x42: case 0x08: case 0x16: case 0x17: case 0x30: case 0x0C: return 8;
        case 0x32: return 12; case 0x71: return 24; case 0x35: return 48; case 0x36: return 64;
        case 0x44: case 0x22: case 0x31: case 0x33: case 0x34: case 0x5C: case 0x52: case 0x67: case 0x75: case 0x77: case 0x73: case 0x5A: case 0x0D: case 0x5E: case 0x76: return 16;
        }
        return 0;
    }
private:
    void Psin() {
        size_t data = 0, schema = 0, end = 0;
        for (size_t at = 0; at + 8 <= d.size();) {                 // sections: a name, their size (big endian)
            const size_t n = (size_t)d[at + 4] << 24 | d[at + 5] << 16 | d[at + 6] << 8 | d[at + 7]; if (n < 8 || n > d.size() - at) break;
            if (!memcmp(&d[at], "PSIN", 4)) data = at + 8, end = at + n; else if (!memcmp(&d[at], "LSCH", 4)) schema = at + 8;
            at += n;
        }
        if (!data && !end || !schema) return;
        constexpr uint64_t kFill = 0xAAAAAAAAAAAAAAAAull; size_t t = schema;
        for (; get<uint64_t>(t + 16) == kFill; t += 32) { Struct s; s.name = get<uint32_t>(t); s.size = get<uint32_t>(t + 24); s.count = get<uint16_t>(t + 30); structs.push_back(s); }
        for (auto& s : structs) { if (t > d.size() || s.count * 16u > d.size() - t) throw std::runtime_error("structures"); s.members = d.data() + t; t += s.count * 16; }
        for (t = data; get<uint64_t>(t + 8) == kFill; t += 16) blocks.push_back({get<uint32_t>(t), get<uint32_t>(t + 4), 0});
        const size_t base = data - 8; size_t p = base + (t - base + 15) / 16 * 16;
        for (auto& b : blocks) { b.pos = p; if (b.size > end - std::min(end, p)) throw std::runtime_error("block outside the file"); p = base + (p - base + b.size + 15) / 16 * 16; }
        if (!structs.empty()) for (auto& b : blocks) if (b.type == structs[0].name) { root = {this, &structs[0], b.pos}; break; }
    }
    size_t Pos(uint64_t a, size_t n) const {
        if (!a && !n) return 0;
        const uint64_t p = a >= 0x60000000 ? system_ + a - 0x60000000 : a - 0x50000000;
        if (p > d.size() || n > d.size() - p) throw std::runtime_error("address outside the file");
        return (size_t)p;
    }
    uint32_t system_; size_t enums_ = 0; int nenums_ = 0;
};

inline uint64_t Obj::u(uint32_t name, uint64_t def) const { Member m; return find(name, m) ? f->Whole(m.type, m.ref, pos + m.offset) : def; }
inline float Obj::n(uint32_t name, float def) const { Member m; return find(name, m) ? f->Number(m.type, m.ref, pos + m.offset) : def; }
inline std::string Obj::text(uint32_t name) const { Member m; return find(name, m) ? f->Text(File::Base(m.type), pos + m.offset) : ""; }
inline Obj Obj::sub(uint32_t name) const { Member m; if (!find(name, m)) return {}; const uint16_t t = File::Base(m.type); return t == 5 ? Obj{f, f->Find(m.ref), pos + m.offset} : t == 7 || t == 10 ? f->Pointer(pos + m.offset) : Obj{}; }
inline List Obj::list(uint32_t name) const {
    Member m; if (!find(name, m)) return {};
    const uint16_t t = File::Base(m.type); const size_t at = pos + m.offset; List l; l.f = f;
    if (m.index >= s->count || (t != 0x5C && t != 0x5E && t != 0x52 && t != 0x50 && t != 0x53)) return {};
    l.spec = s->at(m.index); l.size = f->Size(l.spec, *s); if (!l.size) return {};
    if (t == 0x50) { l.at = at; l.count = m.ref; }
    else if (t == 0x53) { l.at = at; l.count = std::min<size_t>(f->get<uint32_t>(at + m.ref * l.size), m.ref); }
    else { l.count = t == 0x52 ? f->get<uint16_t>(at + 8) : f->get<uint32_t>(at); if (!l.count || !f->Ref(f->get<uint64_t>(t == 0x52 ? at : at + 8), l.at)) return {}; }
    if (l.at > f->d.size() || l.count > (f->d.size() - l.at) / l.size) throw std::runtime_error("list past the file");
    return l;
}
inline void Obj::vec(uint32_t name, float* out, int k) const {
    Member m; if (!find(name, m)) return;
    const uint16_t t = File::Base(m.type); const int have = t == 0x32 ? 3 : t == 0x33 || t == 0x34 || t == 0x31 || t == 0x22 ? 4 : 0;
    if (have) { for (int i = 0; i < k && i < have; i++) out[i] = R(f->get<float>(pos + m.offset + 4 * i)); return; }
    const List l = list(name); for (int i = 0; i < k && i < (int)l.count; i++) out[i] = f->Number(l.spec.type, l.spec.ref, l.at + i * l.size);
}
inline std::vector<Obj> Obj::objs(uint32_t name) const {
    const List l = list(name); std::vector<Obj> o; const uint16_t t = File::Base(l.spec.type); o.reserve(l.count);
    if (t == 5) { const Struct* x = f->Find(l.spec.ref); if (x) for (size_t i = 0; i < l.count; i++) o.push_back({f, x, l.at + i * l.size}); }
    else if (t == 7 || t == 10) for (size_t i = 0; i < l.count; i++) if (Obj x = f->Pointer(l.at + i * 8)) o.push_back(x);
    return o;
}
inline std::vector<uint64_t> Obj::wholes(uint32_t name) const { const List l = list(name); std::vector<uint64_t> o; for (size_t i = 0; i < l.count; i++) o.push_back(f->Whole(l.spec.type, l.spec.ref, l.at + i * l.size)); return o; }
inline std::vector<uint32_t> Obj::hashes(uint32_t name) const { const List l = list(name); std::vector<uint32_t> o; for (size_t i = 0; i < l.count; i++) o.push_back((uint32_t)f->Whole(l.spec.type, l.spec.ref, l.at + i * l.size)); return o; }
inline std::vector<Obj> Obj::entries(uint32_t name) const {
    Member m; std::vector<Obj> o; if (!find(name, m)) return o;
    const uint16_t t = File::Base(m.type); const size_t at = pos + m.offset; size_t p;
    if (t != 0x71 && t != 0x75) return o;
    const File::Block* b = f->Ref(f->get<uint64_t>(at + 8), p); const Struct* x = b ? f->Find(b->type) : nullptr; if (!x) return o;
    if (t == 0x71) { for (size_t i = 0, n = f->get<uint16_t>(at + 16); i < n; i++) o.push_back({f, x, p + i * x->size}); return o; }
    Member control, slots; const Obj group{f, x, p}; if (!group.find(0xB8794C89, control) || !group.find(0x93C495AF, slots) || slots.index >= x->count) return o;
    const Struct* e = f->Find(x->at(slots.index).ref); if (!e) return o;
    for (uint32_t g = 0, n = f->get<uint32_t>(at); g < n; g++) for (int i = 0; i < 16; i++)
        if (!(f->get<uint8_t>(p + g * (size_t)x->size + control.offset + i) & 0x80)) o.push_back({f, e, p + g * (size_t)x->size + slots.offset + i * (size_t)e->size});
    return o;
}

} // namespace pres
