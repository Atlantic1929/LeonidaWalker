#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>

#include "pres.h"
#include "special.h"

namespace fs = std::filesystem;
namespace special {
using pres::File; using pres::Obj;

static std::string Label(const std::string& path) { return path.substr(path.rfind('/') + 1); }
static bool Starts(const std::string& s, const char* a) { return !s.compare(0, strlen(a), a); }
static float Half(uint32_t h) {
    const uint32_t s = h >> 15 & 1, e = h >> 10 & 31, m = h & 1023; const double v = e == 31 ? (m ? NAN : INFINITY) : e ? ldexp(1024.0 + m, (int)e - 25) : ldexp((double)m, -24);
    return (float)(s ? -v : v);
}
bool Same(const json::Value& a, const json::Value& b) {
    if (a.type != b.type) return false;
    if (a.isArr()) { if (a.arr.size() != b.arr.size()) return false; for (size_t i = 0; i < a.arr.size(); i++) if (!Same(a.arr[i], b.arr[i])) return false; return true; }
    return a.n == b.n && a.b == b.b && a.s == b.s;
}

// ============================================================ vehicle props (see the head of tools/python_reference/openvi_vehicles.py for how the game does it)
constexpr int kKitVersion = 1;
constexpr uint32_t kName = 0xE6E17F14, kLink = 0xF9749148, kKit = 0xF14244FD, kDefault = 0xE4DF46D5;
enum Kind : uint32_t { COLOUR = 0xF1379639, PLAIN = 0xE50EFCDE, SHINE = 0x307F162C, COAT = 0x2B84F07E, SURFACE = 0x9E4DE959, WEARS = 0x1B1A2E6C, WEAR = 0xCC518AF0, AGE = 0xFE5D32E7, MASK = 0x3539C333 };
static const uint32_t kKinds[] = {COLOUR, PLAIN, SHINE, COAT, SURFACE, WEARS, WEAR, AGE, MASK};

struct Rec {                                    // a record's members in their order, as numbers (names: their hash); one list of names
    std::vector<std::pair<uint32_t, double>> v; std::vector<uint64_t> names;
    double operator[](uint32_t n) const { for (auto& [k, x] : v) if (k == n) return x; throw std::runtime_error("vehicle record without a member"); }
    int64_t i(uint32_t n) const { return (int64_t)(*this)[n]; }
    double at(size_t i) const { if (i >= v.size()) throw std::runtime_error("short vehicle record"); return v[i].second; }
};
static std::vector<uint64_t> Names64(const Obj& o, uint32_t name) { const pres::List l = o.list(name); std::vector<uint64_t> r; for (size_t i = 0; i < l.count; i++) r.push_back(l.f->Whole(l.spec.type, l.spec.ref, l.at + i * l.size)); return r; }
static Rec ReadRec(const Obj& o) {
    Rec r;
    for (int i = 0; i < o.s->count; i++) {
        const pres::Member m = o.s->at(i); if (m.name == 0x100) continue;
        const uint16_t t = File::Base(m.type); const size_t at = o.pos + m.offset; double x = 0;
        if (t == 0x21) x = nearbyint((double)o.f->get<float>(at) * 1e4) / 1e4; else if (t == 0x14) x = o.f->get<int32_t>(at);      // (rows of the ramp are whole numbers)
        else if (m.name == 0xEDAD007E) r.names = Names64(o, m.name); else try { const uint64_t w = o.f->Whole(m.type, m.ref, at); x = t == 0x12 || t == 0x10 || t == 0x15 ? (double)(int64_t)w : (double)w; } catch (std::exception&) {}
        r.v.push_back({m.name, x});
    }
    return r;
}
using Numbers = std::map<uint32_t, std::unordered_map<uint64_t, Rec>>;
static const Rec* Get(const Numbers& n, uint32_t kind, uint64_t name) { auto& m = n.at(kind); auto it = m.find(name); return it == m.end() ? nullptr : &it->second; }
static int Layer(int64_t v) { return (int)(v > 127 ? v - 256 : v); }
static uint32_t Crc(const std::string& s) { uint32_t c = ~0u; for (uint8_t b : s) { c ^= b; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1))); } return ~c; }

static std::vector<float> Material(const Numbers& n, uint64_t colour, uint64_t coat, uint64_t surface, uint64_t shine, uint32_t kind) {
    auto rgbOf = [](uint32_t abgr) { return (abgr & 0xFF) << 16 | (abgr & 0xFF00) | (abgr >> 16 & 0xFF); };
    const Rec *c = Get(n, COLOUR, colour), *plain = Get(n, PLAIN, colour), *s = Get(n, SURFACE, surface);
    const uint32_t rgb = c ? rgbOf((uint32_t)c->i(0x5BDC13E3)) : plain ? rgbOf((uint32_t)plain->i(0x8D7D1121)) : 0x6E6E6E;
    double row = -1, layer = -1, wornRow = -1, wornLayer = -1;
    if (c) {
        if (!rgb && Layer(c->i(0x09714F5C)) >= 0) { row = (*c)[0x9BDD4C51]; layer = Layer(c->i(0x09714F5C)); }
        const bool other = s && (*s)[0x78B545DD]; const uint32_t a = other ? 0xAA45174E : 0xC8313558, b = other ? 0xBC3D1F2B : 0xADB52EC3;
        if (Layer(c->i(b)) >= 0 && (*c)[a] >= 0) { wornRow = (*c)[a]; wornLayer = Layer(c->i(b)); }
    }
    if (coat == kDefault && s) coat = (uint64_t)(*s)[0x96479496];                                         // the kit leaves it to the surface
    const Rec* k = Get(n, COAT, coat); const bool coated = k && (*k)[0xF6D2A18E];
    const double amount = coated ? Half((uint32_t)k->i(0xF0310A8B) & 0xFFFF) : 0, coatRough = coated ? Half((uint32_t)k->i(0xC5CB49BA) & 0xFFFF) : 0;
    const Rec* p = Get(n, SHINE, s ? (uint64_t)(*s)[0x2CC72F7C] : shine); if (!p) p = Get(n, SHINE, shine);        // the kit's own shine may be left over from an earlier surface
    auto lin = [](double v) { return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4); };
    std::vector<double> o; if (row < 0) for (int b : {16, 8, 0}) o.push_back(lin((rgb >> b & 255) / 255.0)); else o = {-1, 0, 0};
    o.push_back(amount); if (p) for (uint32_t m : {0xF763652Du, 0x09DD33C1u, 0xE4BE3B70u, 0x26E5D460u}) o.push_back((*p)[m]); else o.insert(o.end(), {0, 0, 0.5, 0.5});
    o.insert(o.end(), {(row + 0.5) / 256, layer, (wornRow + 0.5) / 256, wornLayer});
    const Rec *wear = nullptr, *group = s ? Get(n, WEARS, (uint64_t)(*s)[0xE9AAA040]) : nullptr;
    if (group && wornLayer >= 0) { if (kind % 6 >= group->names.size()) throw std::runtime_error("kinds of wear"); wear = Get(n, WEAR, group->names[kind % 6]); }
    const Rec *age = wear ? Get(n, AGE, (uint64_t)(*wear)[0x993A1850]) : nullptr, *mask = wear ? Get(n, MASK, (uint64_t)(*wear)[0x879774BD]) : nullptr, *first = wear ? Get(n, MASK, (uint64_t)(*wear)[0x02A27216]) : nullptr;
    if (!age || !mask || !first) { o.push_back(coatRough); o.resize(40); }
    else {
        auto byte = [&](int i) { return wear->at(i - 23) / 255; };                                          // bytes 28.. follow five names
        auto mid = [&](int i) { return (mask->at(i) + mask->at(i + 3)) / 510; };
        const bool one = byte(29) > 0; const Rec* tile = one ? first : mask; auto width = [&](int a, int b) { return std::max(byte(b) - byte(a), 1 / 255.0); };
        o.insert(o.end(), {coatRough, (double)one, ((double)Half((uint32_t)tile->at(21) & 0xFFFF) + Half((uint32_t)tile->at(22) & 0xFFFF)) / 2, width(0x44, 0x45)});
        o.insert(o.end(), {mid(1), mid(2), mid(3), byte(0x42), mid(7), mid(8), mid(9), width(0x42, 0x43), mid(13), mid(14), mid(15), byte(0x1F)});
        o.insert(o.end(), {byte(39), byte(45), byte(51), (*age)[0x4E71EFC8], byte(40), byte(46), byte(52), (*age)[0xB5FCDEC9], byte(41), byte(47), byte(53), byte(0x44)});
    }
    std::vector<float> r; for (double v : o) r.push_back((float)(nearbyint(v * 1e4) / 1e4)); return r;
}

struct Paints::Impl { Numbers n; };
Paints::Paints() : i_(std::make_unique<Impl>()) { for (uint32_t k : kKinds) i_->n[k]; }
Paints::~Paints() = default;
bool Paints::Keep(const Obj& r) { const auto it = i_->n.find(r.type()); if (it == i_->n.end()) return false; it->second.try_emplace(r.u(kName), ReadRec(r)); return true; }
std::vector<float> Paints::Row(uint64_t colour, uint64_t coat, uint64_t surface, uint64_t shine, uint32_t kind) const { return Material(i_->n, colour, coat, surface, shine, kind); }
bool Paints::Rgb(uint64_t colour, uint8_t* rgb) const {
    const Rec *c = Get(i_->n, COLOUR, colour), *p = Get(i_->n, PLAIN, colour); if (!c && !p) return false; const uint32_t v = (uint32_t)(c ? c->i(0x5BDC13E3) : p->i(0x8D7D1121));
    for (int k = 0; k < 3; k++) rgb[k] = (uint8_t)(v >> 8 * k); return (v & 0xFFFFFF) != 0;
}

static Kits Build(rpf9::Archives& files, const world_index::Paths& paths) {
    Numbers numbers; for (uint32_t k : kKinds) numbers[k];
    struct Data { std::vector<uint8_t> d; std::unique_ptr<File> f; };
    auto open = [&](const std::string& archive, const rpf9::Entry& e) { auto x = std::make_unique<Data>(); x->d = files.Read(archive, e); x->f = std::make_unique<File>(x->d, e.system); return x; };
    auto records = [](const Data& x) { return x.f->root.objs(0xB411FA7E); };
    auto keep = [&](const Data& x) { for (auto& r : records(x)) if (auto it = numbers.find(r.type()); it != numbers.end()) it->second.try_emplace(r.u(kName), ReadRec(r)); };
    auto holds = [](const std::vector<uint8_t>& d, uint64_t v, size_t n) { return std::search(d.begin(), d.end(), (const uint8_t*)&v, (const uint8_t*)&v + n) != d.end(); };
    { rpf9::Entry e; const std::string p = "data/#d558a75e9e420947"; e = files.Resolve(p); keep(*open("data", e)); }
    std::vector<std::pair<uint64_t, uint64_t>> props; std::unordered_map<uint64_t, size_t> at; std::vector<rpf9::Archives::Row> holders;
    for (auto& r : files.All({11}, paths.names, "packs")) {
        if (!Starts(r.path, "packs/packs/base/data/vehicles/vehicle_metadata/") || r.e.decoded > 4 << 20) continue;       // the large ones repeat what the small ones hold
        auto x = open("packs", r.e);
        if (holds(x->d, kLink, 4)) for (auto& o : records(*x)) if (o.type() == kLink) for (uint64_t p : Names64(o, 0x8856F65A)) { const uint64_t kit = o.u(0xCFF74A31); auto [it, fresh] = at.try_emplace(p, props.size()); if (fresh) props.push_back({p, kit}); else props[it->second].second = kit; }
        if (holds(x->d, kKit, 4)) holders.push_back(r); else if (std::any_of(std::begin(kKinds), std::end(kKinds), [&](uint32_t k) { return holds(x->d, k, 4); })) keep(*x);
    }
    // a kit read ahead of its materials: only names, so it can wait for all of them
    struct Mat { uint64_t colour, coat, shine; }; struct Under { uint64_t surface, shine; };
    struct Read { std::vector<std::pair<uint64_t, std::vector<Under>>> surfaces; std::vector<std::pair<uint64_t, std::vector<Mat>>> sets; }; std::unordered_map<uint64_t, Read> found;
    std::set<uint64_t> wanted; for (auto& [p, k] : props) if (k) wanted.insert(k);
    for (auto& h : holders) {
        const auto x = open("packs", h.e);
        for (auto& r : records(*x)) if (r.type() == kKit && wanted.count(r.u(kName))) {
            Read k;
            for (auto& s : r.objs(0x9AC2B332)) { std::vector<Under> u; for (auto& q : s.objs(0x4E3E21E7)) u.push_back({q.u(0x8576D517), q.u(0x2CC72F7C)}); const uint64_t name = s.u(kName); auto it = std::find_if(k.surfaces.begin(), k.surfaces.end(), [&](auto& a) { return a.first == name; }); if (it == k.surfaces.end()) k.surfaces.push_back({name, std::move(u)}); else it->second = std::move(u); }
            for (auto& s : r.objs(0x78476477)) { std::vector<Mat> m; for (auto& q : s.objs(0x2EFFF0AE)) m.push_back({q.u(0x4F9F7603), q.u(0x96479496), 0}); k.sets.push_back({s.u(0x5625E5D2), std::move(m)}); }
            found[r.u(kName)] = std::move(k);
        }
    }
    Kits out; static const std::vector<Under> none;
    for (auto& [prop, kitName] : props) {
        auto it = found.find(kitName); if (it == found.end()) continue;
        Kit kit; std::map<std::vector<float>, int> mats; const Read& r = it->second; char id[24]; snprintf(id, sizeof id, "%016llx", (unsigned long long)prop);
        for (size_t i = 0; i < r.sets.size(); i++) {
            const std::vector<Under>* under = &none; for (auto& [n, u] : r.surfaces) if (n == r.sets[i].first) under = &u;
            if (under->empty()) under = r.surfaces.empty() ? &none : &r.surfaces[0].second;
            const uint32_t kind = Crc(std::string(id) + "/" + std::to_string(i)); std::vector<int> row; const auto& list = r.sets[i].second;
            for (size_t m = 0; m < list.size(); m++) {
                const Under u = under->empty() ? Under{0, 0} : (*under)[std::min(m, under->size() - 1)];
                auto [f, fresh] = mats.try_emplace(Material(numbers, list[m].colour, list[m].coat, u.surface, u.shine, kind), (int)kit.mats.size()); if (fresh) kit.mats.push_back(f->first);
                row.push_back(f->second);
            }
            while (row.size() > 1 && row.back() == row[row.size() - 2]) row.pop_back();                      // numbers past the end read the last one
            if (!row.empty() && std::find(kit.sets.begin(), kit.sets.end(), row) == kit.sets.end()) kit.sets.push_back(std::move(row));
        }
        if (!kit.sets.empty()) out[prop] = std::move(kit);
    }
    return out;
}

static void Keep(const fs::path& file, const std::string& text) {
    const fs::path part = file.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L".part"; std::error_code ec; fs::create_directories(file.parent_path(), ec);
    { std::ofstream o(part, std::ios::binary); o << text; o.close(); if (!o) { fs::remove(part, ec); return; } } fs::rename(part, file, ec);
}
static bool Kept(const fs::path& file, const std::string& stamp, json::Value& v) {
    std::ifstream f(file, std::ios::binary); std::string s; if (!f || !std::getline(f, s) || s != stamp) return false;
    try { v = json::Parse(std::string(std::istreambuf_iterator<char>(f), {})); return true; } catch (std::exception&) { return false; }
}

std::shared_ptr<const Kits> Vehicles(rpf9::Archives& files, const world_index::Paths& paths) {
    const std::string stamp = world_index::Stamp(paths) + " " + std::to_string(kKitVersion); const fs::path file = fs::path(paths.cache) / L"native_vehicles.json"; json::Value v; auto kits = std::make_shared<Kits>();
    if (Kept(file, stamp, v)) {
        for (auto& [k, x] : v["props"].obj) {
            Kit& kit = (*kits)[strtoull(k.c_str(), nullptr, 16)];
            for (auto& m : x["mats"].arr) { kit.mats.emplace_back(); for (auto& n : m.arr) kit.mats.back().push_back((float)n.num()); }
            for (auto& s : x["sets"].arr) { kit.sets.emplace_back(); for (auto& n : s.arr) kit.sets.back().push_back(n.i32()); }
        }
        return kits;
    }
    *kits = Build(files, paths); if (kits->empty()) return kits;             // (without the list of names nothing is found: not worth keeping)
    std::string t = stamp + "\n{\"version\": 5, \"props\": {"; char b[40]; bool first = true;
    for (auto& [id, kit] : *kits) {
        snprintf(b, sizeof b, "%s\"%016llx\": {\"mats\": [", first ? "" : ", ", (unsigned long long)id); t += b; first = false;
        for (size_t i = 0; i < kit.mats.size(); i++) { t += i ? ", [" : "["; for (size_t k = 0; k < kit.mats[i].size(); k++) { snprintf(b, sizeof b, "%s%.9g", k ? ", " : "", kit.mats[i][k]); t += b; } t += "]"; }
        t += "], \"sets\": ["; for (size_t i = 0; i < kit.sets.size(); i++) { t += i ? ", [" : "["; for (size_t k = 0; k < kit.sets[i].size(); k++) t += (k ? ", " : "") + std::to_string(kit.sets[i][k]); t += "]"; } t += "]}";
    }
    Keep(file, t + "}}"); return kits;
}
const Kit* Find(const Kits& kits, const std::string& path) {
    const std::string l = Label(path); const uint64_t h = !l.empty() && l[0] == '#' ? _byteswap_uint64(strtoull(l.c_str() + 1, nullptr, 16)) : rpf9::NameHash(l);
    auto it = kits.find(h); if (it == kits.end()) it = kits.find(_byteswap_uint64(h)); return it == kits.end() ? nullptr : &it->second;
}

// ============================================================ the fonts of signs: tables of glyphs, whose pictures are an atlas texture named like the font
struct Glyph { float x, y, w, h, ox, oy, advance; };
struct Font {
    uint64_t atlas; std::unordered_map<uint32_t, Glyph> glyphs; std::map<std::pair<uint32_t, uint32_t>, float> kern; uint32_t line, base, w, h;
    Font(const std::string& name, const std::vector<uint8_t>& d) : atlas(rpf9::NameHash(name)) {
        auto get = [&](size_t at, auto& v) { if (at + sizeof v > d.size()) throw std::runtime_error("font file"); memcpy(&v, &d[at], sizeof v); };
        auto tag = [&](std::initializer_list<uint8_t> t) { return (size_t)(std::search(d.begin(), d.end(), t.begin(), t.end()) - d.begin()); };
        const size_t at = tag({0x3B, 0xC5, 0xE9, 0xD7}), head = tag({0x16, 0xEC, 0x31, 0x87}), pairs = tag({0xCC, 0x3B, 0x39, 0xAC}); uint32_t s[2], p, code;
        get(at + 4, s); s[1] &= 0xFFFFFFF; for (uint32_t o = 0; o < s[0]; o += 32) { Glyph g; get(s[1] + o, code); get(s[1] + o + 4, g); glyphs[code] = g; }
        get(head + 8, p); uint32_t v[4]; get(p & 0xFFFFFFF, v); line = v[0]; base = v[1]; w = v[2]; h = v[3];
        if (pairs && pairs < at) { get(pairs + 4, s); s[1] &= 0xFFFFFFF; for (uint32_t o = 0; o < s[0]; o += 12) { uint32_t k[2]; float x; get(s[1] + o, k); get(s[1] + o + 8, x); kern[{k[0], k[1]}] = x; } }
    }
    using Row = std::pair<std::vector<std::pair<const Glyph*, double>>, double>;
    Row place(const std::u32string& t, double spacing) const {               // the glyphs of one line and its width, in font pixels
        Row r; double x = 0; bool any = false; char32_t prev = 0;
        for (char32_t c : t) {
            auto it = glyphs.find(c); if (it == glyphs.end()) { any = false; continue; }
            if (any) if (auto k = kern.find({prev, c}); k != kern.end()) x += k->second;
            r.first.push_back({&it->second, x}); x += it->second.advance + spacing; prev = c; any = true;
        }
        r.second = r.first.empty() ? 0 : std::max(0.0, x - spacing); return r;
    }
};
static std::u32string Codes(const std::string& s) {
    std::u32string o; for (size_t i = 0; i < s.size();) { const uint8_t c = s[i]; const int n = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2; uint32_t v = n == 1 ? c : c & (0xFF >> (n + 1)); for (int k = 1; k < n && i + k < s.size(); k++) v = v << 6 | (s[i + k] & 63); o += v; i += n; } return o;
}
static std::u32string Strip(const std::u32string& s) { auto blank = [](char32_t c) { return c == ' ' || (c >= 9 && c <= 13) || (c >= 28 && c <= 31) || c == 0x85 || c == 0xA0; }; size_t a = 0, b = s.size(); while (a < b && blank(s[a])) a++; while (b > a && blank(s[b - 1])) b--; return s.substr(a, b - a); }
static std::vector<std::u32string> Split(const std::u32string& s, char32_t at) { std::vector<std::u32string> o(1); for (char32_t c : s) if (c == at) o.emplace_back(); else o.back() += c; return o; }

struct Quad { double uv[4], st[4]; };
// a text's glyphs: their rectangle on the sign (0..1 across, 0..height down) and in the font's picture (as openvi_signs.layout)
static std::vector<Quad> Layout(const json::Value& t, const Font& font, double height) {
    const std::u32string s = Codes(t[0].str()); const double size = t[2].num(), box = t[6].num(), lineScale = t[7].num(); double dx = t[4].num(), dy = t[5].num(), spacing = t[3].num() / std::max(size, 1e-3), px = size / 1024; const bool left = t[9].boolean(), high = t.size() > 11; bool wrap = t[10].boolean();
    if (!wrap && !high) dx = dy = 0;                                          // the one-line mode ignores the offsets
    { bool letters = true; for (auto& w : Split(s, ' ')) letters &= w.size() < 2; if (letters) wrap = false; }      // W O O D: one name
    std::vector<std::u32string> lines; std::u32string plain; for (char32_t c : s) if (c != '\r') plain += c;
    for (auto& para : Split(plain, '\n')) {
        if (!wrap) { lines.push_back(Strip(para)); continue; }
        std::u32string cur;
        for (auto& word : Split(para, ' ')) {                        // runs of spaces are kept: they place the arrows
            std::u32string grown = cur.empty() ? word : cur + U" " + word;
            if (!word.empty() && !Strip(cur).empty() && font.place(Strip(grown), spacing).second * px > box * 1.05) { lines.push_back(Strip(cur)); cur = word; } else cur = std::move(grown);
        }
        lines.push_back(Strip(cur));
    }
    std::vector<Font::Row> rows; double widest = 0; for (auto& l : lines) { rows.push_back(font.place(l, spacing)); widest = std::max(widest, rows.back().second); }
    if (!wrap && widest * px > box && box > 0) px *= box / (widest * px);
    const double step = font.line * (lineScale ? lineScale : 1), pad = high ? 0 : 8 * px, top = high ? dy : height * (0.5 - dy) - (font.line + step * ((double)rows.size() - 1)) * px / 2 + pad; std::vector<Quad> out;      // high (vehicles): dy from the top edge, every letter within 0.002 of the middle of its board; pad: letters sit 8 font pixels right and down, measured on a picture of the game (Catalan Blvd)
    for (size_t i = 0; i < rows.size(); i++) {
        const double x0 = (left ? (1 - box) / 2 : 0.5 - rows[i].second * px / 2) + dx + pad, y0 = top + (double)i * step * px;
        for (auto& [g, at] : rows[i].first) {
            const double u0 = x0 + (at + g->ox) * px, v0 = y0 + g->oy * px, u1 = u0 + g->w * px, v1 = v0 + g->h * px, a = std::max(u0, 0.0), b = std::max(v0, 0.0), c = std::min(u1, 1.0), d = std::min(v1, height), k = 1 / px;      // cut at the sign's edges
            if (a < c && b < d) out.push_back({{a, b, c, d}, {(g->x + (a - u0) * k) / font.w, (g->y + (b - v0) * k) / font.h, (g->x + (c - u0) * k) / font.w, (g->y + (d - v0) * k) / font.h}});
        }
    }
    for (auto& q : out) { for (double& x : q.uv) x = (float)x; for (double& x : q.st) x = (float)x; }
    return out;
}

Special::Special(rpf9::Archives& files, world_index::Paths paths) : files_(files), paths_(std::move(paths)) {}
Special::~Special() = default;

const Font* Special::GetFont(uint32_t key) {              // (m_ is held)
    if (!fontsRead_) {
        fontsRead_ = true; const fs::path file = fs::path(paths_.cache) / L"native_fonts.json"; const std::string stamp = world_index::Stamp(paths_); json::Value v; std::vector<std::string> list;
        if (Kept(file, stamp, v)) for (auto& p : v.arr) list.push_back(p.str());
        else { std::string t; for (auto& r : files_.All({-1, 11}, paths_.names, "data")) if (r.path.find("signfonts_metadata/signfonts/") != std::string::npos) { list.push_back(r.path); t += (t.empty() ? "" : ", ") + json::Quote(r.path); } if (!list.empty()) Keep(file, stamp + "\n[" + t + "]"); }
        for (auto& p : list) fontFiles_[rpf9::Joaat(Label(p))] = {p, files_.Resolve(p)};
    }
    if (!fontFiles_.count(key)) key = rpf9::Joaat("overpassmedium");       // for a font no file has
    auto it = fonts_.find(key); if (it != fonts_.end()) return it->second.get();
    std::unique_ptr<Font> f; if (auto p = fontFiles_.find(key); p != fontFiles_.end()) f = std::make_unique<Font>(Label(p->second.first), files_.Read("data", p->second.second));
    return (fonts_[key] = std::move(f)).get();
}

bool Special::Write(const json::Value& text, const std::vector<float>& pos, const std::vector<float>& nrm, const float* uv, int stride, const std::vector<uint32_t>& idx, Lettering& out) {
    const Font* font; { std::lock_guard<std::mutex> l(m_); font = GetFont((uint32_t)text[1].i64()); } if (!font) return false;
    if (text.size() > 11) {                  // a vehicle's: laid on the board, whatever its shape, triangle by triangle
        for (auto& q : Layout(text, *font, 1)) for (size_t t = 0; t + 2 < idx.size(); t += 3) {
            struct P { double w[3], u, v; }; std::vector<P> p; for (int c = 0; c < 3; c++) { P x{}; x.w[c] = 1; x.u = uv[idx[t + c] * stride]; x.v = uv[idx[t + c] * stride + 1]; p.push_back(x); }
            for (int side = 0; side < 4 && !p.empty(); side++) {
                auto in = [&](const P& x) { return side == 0 ? x.u - q.uv[0] : side == 1 ? q.uv[2] - x.u : side == 2 ? x.v - q.uv[1] : q.uv[3] - x.v; }; std::vector<P> o;
                for (size_t i = 0; i < p.size(); i++) { const P &a = p[i], &b = p[(i + 1) % p.size()]; const double x = in(a), y = in(b); if (x >= 0) o.push_back(a); if ((x < 0) != (y < 0)) { const double k = x / (x - y); P m; for (int c = 0; c < 3; c++) m.w[c] = a.w[c] + (b.w[c] - a.w[c]) * k; m.u = a.u + (b.u - a.u) * k; m.v = a.v + (b.v - a.v) * k; o.push_back(m); } }
                p = std::move(o);
            }
            if (p.size() < 3) continue; const uint32_t first = (uint32_t)(out.pos.size() / 3);
            for (auto& x : p) {
                for (int a = 0; a < 3; a++) { double at = 0, up = 0; for (int c = 0; c < 3; c++) at += x.w[c] * pos[idx[t + c] * 3 + a], up += x.w[c] * nrm[idx[t + c] * 3 + a]; out.pos.push_back((float)at); out.nrm.push_back((float)up); }
                out.uv.push_back((float)(q.st[0] + (q.st[2] - q.st[0]) * (x.u - q.uv[0]) / (q.uv[2] - q.uv[0]))); out.uv.push_back((float)(q.st[1] + (q.st[3] - q.st[1]) * (x.v - q.uv[1]) / (q.uv[3] - q.uv[1])));
            }
            for (uint32_t i = 2; i < p.size(); i++) out.idx.insert(out.idx.end(), {first, first + i - 1, first + i});
        }
    }
    else { const int n = (int)(pos.size() / 3); std::vector<int> root(n); for (int i = 0; i < n; i++) root[i] = i;
    auto find = [&](int a) { while (root[a] != a) { root[a] = root[root[a]]; a = root[a]; } return a; };
    for (size_t t = 0; t < idx.size(); t += 3) { root[find((int)idx[t + 1])] = find((int)idx[t]); root[find((int)idx[t + 2])] = find((int)idx[t]); }
    std::vector<std::vector<int>> faces; std::unordered_map<int, size_t> at;             // connected pieces: a tee marker has the same board on its four sides
    for (int v = 0; v < n; v++) { auto [it, fresh] = at.try_emplace(find(v), faces.size()); if (fresh) faces.emplace_back(); faces[it->second].push_back(v); }
    for (auto& f : faces) if (f.size() >= 3) {
        // the place on the board as a linear function of u and v, by least squares
        double cu = 0, cv = 0, cp[3] = {}, lo = 1e30, hi = -1e30, mean[3] = {}; const double k = 1.0 / (double)f.size();
        for (int v : f) { cu += uv[v * stride] * k; cv += uv[v * stride + 1] * k; lo = std::min(lo, (double)uv[v * stride + 1]); hi = std::max(hi, (double)uv[v * stride + 1]); for (int a = 0; a < 3; a++) { cp[a] += pos[v * 3 + a] * k; mean[a] += nrm[v * 3 + a] * k; } }
        double uu = 0, vv = 0, uw = 0, pu[3] = {}, pv[3] = {}; for (int v : f) { const double u = uv[v * stride] - cu, w = uv[v * stride + 1] - cv; uu += u * u; vv += w * w; uw += u * w; for (int a = 0; a < 3; a++) { pu[a] += u * (pos[v * 3 + a] - cp[a]); pv[a] += w * (pos[v * 3 + a] - cp[a]); } }
        const double det = uu * vv - uw * uw; const auto quads = Layout(text, *font, hi + lo); if (!(det > 1e-24 * (1 + (uu + vv) * (uu + vv))) || quads.empty()) continue;
        double du[3], dv[3]; for (int a = 0; a < 3; a++) { du[a] = (pu[a] * vv - pv[a] * uw) / det; dv[a] = (pv[a] * uu - pu[a] * uw) / det; }
        const double len = std::max(sqrt(mean[0] * mean[0] + mean[1] * mean[1] + mean[2] * mean[2]), 1e-6);
        for (auto& q : quads) {
            const uint32_t first = (uint32_t)(out.pos.size() / 3); static const int ku[] = {0, 2, 2, 0}, kv[] = {1, 1, 3, 3};
            for (int c = 0; c < 4; c++) { for (int a = 0; a < 3; a++) { out.pos.push_back((float)(cp[a] + (q.uv[ku[c]] - cu) * du[a] + (q.uv[kv[c]] - cv) * dv[a])); out.nrm.push_back((float)(mean[a] / len)); } out.uv.push_back((float)q.st[ku[c]]); out.uv.push_back((float)q.st[kv[c]]); }
            for (uint32_t i : {0, 1, 2, 0, 2, 3}) out.idx.push_back(first + i);
        }
    }
    }
    if (out.pos.empty()) return false;
    const uint32_t c = (uint32_t)text[8].i64(); out.atlas = font->atlas; for (int i = 0; i < 3; i++) { const double x = (c >> 8 * i & 255) / 255.0; out.rgb[i] = (uint8_t)(255 * (x <= 0.0031308 ? 12.92 * x : 1.055 * pow(x, 1 / 2.4) - 0.055) + 0.5); } return true;      // the colour is linear light
}

const std::vector<json::Value>& Special::Texts(const std::string& path) {
    std::lock_guard<std::mutex> l(m_); static const std::vector<json::Value> none;
    if (!textsRead_) {
        textsRead_ = true; std::ifstream f(fs::path(paths_.cache) / L"all.texts.json", std::ios::binary);
        try { json::Value all; if (f) all = json::Parse(std::string(std::istreambuf_iterator<char>(f), {})); for (auto& t : all["texts"].arr) { auto& v = texts_[(uint32_t)t[0].i64()]; if (v.size() < 200 && std::none_of(v.begin(), v.end(), [&](auto& x) { return Same(x, t[2]); })) v.push_back(t[2]); } } catch (std::exception&) {}
    }
    const std::string n = Label(path); auto it = texts_.find(!n.empty() && n[0] == '#' ? (uint32_t)strtoull(n.c_str() + 1, nullptr, 16) : rpf9::Joaat(n)); return it == texts_.end() ? none : it->second;
}

const Kit* Special::Vehicle(const std::string& path) {
    std::lock_guard<std::mutex> l(m_); if (!kits_) { try { kits_ = Vehicles(files_, paths_); } catch (std::exception&) { kits_ = std::make_shared<Kits>(); } }      // grey boats are better than no map
    return Find(*kits_, path);
}

const std::vector<float>* Special::Marsh(const std::string& path, int drawable) {      // the file is made with the map's index
    std::lock_guard<std::mutex> l(m_);
    if (!marshRead_) {
        marshRead_ = true; std::ifstream f(fs::path(paths_.cache) / L"native_all.marsh", std::ios::binary); uint32_t n = 0;
        while (f.read((char*)&n, 4) && n < 4096) { std::string key(n, 0); f.read(key.data(), n); f.read((char*)&n, 4); if (!f || n > 1 << 20) break; auto& v = marsh_[key]; v.resize(n); f.read((char*)v.data(), n * 4); if (!f) break; }
    }
    auto it = marsh_.find(path + "|" + std::to_string(drawable)); return it == marsh_.end() ? nullptr : &it->second;
}

const Plant* Special::Picture(const std::string& path) {
    std::lock_guard<std::mutex> l(m_);
    if (!plantsRead_) {
        plantsRead_ = true;       // data/plants.bin (tools/make_plants.py): the game's own table of them is encrypted; it goes first where it can be read
        try {
            const auto d = files_.Read("data/data/metadata/impostertiledtextureinfo"); uint16_t n; if (d.size() < 0x40) throw std::runtime_error("table of plant pictures"); memcpy(&n, &d[0x38], 2);
            for (size_t i = 0; i < n && 0x80 + 64 * i <= d.size(); i++) { struct { uint64_t name, zero; float x, y, z, r; uint64_t axis, tex[3]; } q; static_assert(sizeof q == 64); memcpy(&q, &d[0x40 + 64 * i], 64); plants_[q.name] = {q.x, q.y, q.z, q.r, (uint32_t)q.axis, {q.tex[0], q.tex[1], q.tex[2]}}; }
        } catch (std::exception&) {
            std::ifstream f(fs::path(paths_.names).parent_path() / L"plants.bin", std::ios::binary); char mark[4]; uint32_t n = 0;
            if (f.read(mark, 4) && !memcmp(mark, "LWP1", 4) && f.read((char*)&n, 4)) for (uint32_t i = 0; i < n; i++) {
                char b[52]; if (!f.read(b, 52)) break;
                uint64_t name; memcpy(&name, b, 8); Plant p; memcpy(&p.x, b + 8, 16); memcpy(&p.axis, b + 24, 4); memcpy(p.tex, b + 28, 24); plants_[name] = p;
            }
        }
    }
    const std::string n = Label(path); if (n.size() < 9) return nullptr;
    auto it = plants_.find(rpf9::NameHash(n.substr(0, n.size() - 9))); return it == plants_.end() ? nullptr : &it->second;
}
} // namespace special
