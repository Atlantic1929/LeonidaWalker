#include "clothes_data.h"

#include "texdict.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;
using pres::Obj;

namespace clothes {
constexpr const char* KITS = "packs/packs/base/data/character_kits_streamed/";
constexpr const char* CLOTHS = "data/data/pedgarmentpresets_v2";
constexpr uint32_t LIST = 0x593BC9C3, NAME = 0x65121749, STATE = 0x3EADDCD7, TAGS = 0x12F85293;

void Kits::Link() {
    at.clear(); outfitAt.clear();
    for (uint32_t i = 0; i < kits.size(); i++) at.emplace(kits[i].name, i);
    for (uint32_t i = 0; i < outfits.size(); i++) outfitAt.emplace(outfits[i].name, i);
}

static uint32_t Tag(const Obj& o, uint32_t key) {
    for (auto& e : o.entries(TAGS)) if (e.u(pres::KEY) == key) { auto v = e.hashes(pres::VALUE); return v.empty() ? 0 : v[0]; }
    return 0;
}

void Kits::Read(const pres::File& f, bool withOutfits) {
    for (auto& side : f.root.objs(0x05269A03)) for (auto& k : side.objs(LIST)) {
        Kit x; x.name = (uint32_t)k.u(NAME); if (at.count(x.name)) continue;
        x.parent = (uint32_t)k.u(0x080EEC39); x.category = (uint32_t)k.u(0xB53667BE); x.preset = (uint32_t)k.u(0xE13EBAF8); x.gender = Tag(k, 0x3A57A0FC); x.palette = (uint32_t)k.u(0x5ECF9331);
        x.tint[0] = (uint8_t)k.u(0xC4D75D79, 255); x.tint[1] = (uint8_t)k.u(0xF4FB3DEC, 255); x.tint[2] = (uint8_t)k.u(0xAB5D2A85, 255);
        for (auto& e : k.entries(TAGS)) switch (const uint32_t key = (uint32_t)e.u(pres::KEY)) {
            case 0xB28C2B3F: { const auto v = e.hashes(pres::VALUE); if (v.size() > 1) x.dyes = v[0], x.dye = v[1]; break; }
            case 0x86A7E2F6: case 0xF7B14EB8: { const auto v = e.hashes(pres::VALUE); if (!v.empty()) (key == 0x86A7E2F6 ? x.gloss : x.usual) = v[0]; break; }
            case 0x81E331B5: case 0x2CD31B46: case 0x3938F375: { const auto v = e.hashes(pres::VALUE); if (!v.empty()) (key == 0x81E331B5 ? x.shave : key == 0x2CD31B46 ? x.mix : x.own) = v[0]; break; }      // a map of lengths, one of kinds, the colours that go with it
        }
        x.first = (uint32_t)looks.size();
        for (auto& s : k.objs(0xEBACF18C)) if (const Obj l = s.sub(0xE7CB9E1B)) {
            Look y; y.state = (uint32_t)s.u(STATE); y.model = l.u(0x41ACF8EB); y.colour = l.u(0xEAD733FC); y.normal = l.u(0xD689B17F); looks.push_back(y);
        }
        x.count = (uint32_t)looks.size() - x.first; at.emplace(x.name, (uint32_t)kits.size()); kits.push_back(x);
    }
    if (withOutfits) for (auto& side : f.root.objs(0x9BCF5F90)) for (auto& k : side.objs(LIST)) {
        Outfit o; o.name = (uint32_t)k.u(NAME); if (outfitAt.count(o.name)) continue;
        o.person = Tag(k, 0x2D497CDB) == 0x4F31C2D3;
        for (auto& e : k.objs(0xFB5BB20D)) o.parts.push_back({(uint32_t)e.u(NAME), (uint32_t)e.u(STATE)});
        outfitAt.emplace(o.name, (uint32_t)outfits.size()); outfits.push_back(std::move(o));
    }
}

std::vector<uint32_t> StatesOf(const Kits& all, const Kit& kit) {
    std::vector<uint32_t> o; const Kit* k = &kit;
    for (int d = 0; k && d < 8; d++) { for (uint32_t i = 0; i < k->count; i++) { const Look& l = all.looks[k->first + i]; if (l.model && std::find(o.begin(), o.end(), l.state) == o.end()) o.push_back(l.state); } if (!k->parent || k->parent == k->name) break; k = all.Find(k->parent); }
    auto b = std::find(o.begin(), o.end(), BASE); if (b != o.end()) std::rotate(o.begin(), b, b + 1); return o;
}
Look LookOf(const Kits& own, const Kits& all, const Kit& kit, uint32_t state) {
    auto chain = [&](auto&& each) {          // the kit, then what it is made from; one's own file first
        const Kit* k = &kit; const Kits* in = own.Find(kit.name) == k ? &own : &all;
        for (int d = 0; k && d < 8; d++) { for (uint32_t i = 0; i < k->count; i++) each(in->looks[k->first + i]); const uint32_t up = k->parent; if (!up || up == k->name) break; in = &own; k = own.Find(up); if (!k) { in = &all; k = all.Find(up); } }
    };
    auto of = [&](uint32_t st) {             // model, colour and normal map each come from the nearest one that names them
        Look r; r.state = st; chain([&](const Look& l) { if (l.state != st) return; if (!r.model) r.model = l.model; if (!r.colour) r.colour = l.colour; if (!r.normal) r.normal = l.normal; }); return r;
    };
    Look r; if (state) r = of(state); if (!r.model && state != BASE) r = of(BASE);
    if (!r.model) { uint32_t any = 0; chain([&](const Look& l) { if (!any && l.model) any = l.state; }); if (any) r = of(any); }
    return r;
}

std::shared_ptr<Kits> Person(rpf9::Archives& a, const std::string& name) {
    rpf9::Entry e; const auto d = a.Read(KITS + name, &e); const pres::File f(d, e.system);
    if (!f.root) throw std::runtime_error("not a file of kits");
    auto k = std::make_shared<Kits>(); k->Read(f, true); return k;
}

// ------------------------------------------------------------ the whole list, kept in a file
template <class T> static void Put(std::ofstream& o, const std::vector<T>& v) { const uint64_t n = v.size(); o.write((const char*)&n, 8); o.write((const char*)v.data(), n * sizeof(T)); }
template <class T> static bool Get(std::ifstream& i, std::vector<T>& v) { uint64_t n = 0; if (!i.read((char*)&n, 8) || n > (1u << 28) / sizeof(T)) return false; v.resize((size_t)n); return n == 0 || (bool)i.read((char*)v.data(), n * sizeof(T)); }

std::shared_ptr<Library> Load(rpf9::Archives& a, const world_index::Paths& p, std::atomic<int>* progress) {
    auto lib = std::make_shared<Library>(); const std::string stamp = "clothes 4 " + world_index::Stamp(p); const fs::path file = fs::path(p.cache) / "clothes.bin";
    std::vector<uint64_t> hashes; std::vector<char> text; bool kept = false;
    if (std::ifstream in(file, std::ios::binary); in) {
        std::vector<char> s; kept = Get(in, s) && std::string(s.begin(), s.end()) == stamp && Get(in, lib->all.kits) && Get(in, lib->all.looks) && Get(in, hashes) && Get(in, text);
        if (!kept) { lib->all = {}; hashes.clear(); text.clear(); }
    }
    if (!kept) {
        std::vector<rpf9::Archives::Row> kits;
        for (auto& r : a.All({4, 113}, p.names)) {
            if (r.e.version == 113) { if (!r.path.compare(0, strlen(KITS), KITS)) kits.push_back(std::move(r)); continue; }
            if (r.path.compare(0, 31, "packs/packs/base/models/metaped")) continue;
            const std::string n = r.path.substr(r.path.rfind('/') + 1); uint64_t h = 0;
            if (n[0] == '#') { for (int i = 0; i < 8; i++) h |= (uint64_t)strtoul(n.substr(1 + 2 * i, 2).c_str(), nullptr, 16) << 8 * i; } else h = rpf9::NameHash(n);
            hashes.push_back(h); text.insert(text.end(), r.path.begin(), r.path.end()); text.push_back(0);
        }
        hashes.push_back(0); text.push_back(0);                  // then the kit files' names
        // The same kit is in many files. Every thread keeps those it meets; the first file (by name) that has one counts
        std::sort(kits.begin(), kits.end(), [](auto& x, auto& y) { return x.path < y.path; });
        const size_t threads = std::clamp<size_t>(std::thread::hardware_concurrency() / 2, 2, 12);
        std::atomic<size_t> next{0}; std::mutex m; std::vector<std::thread> t; struct One { size_t file; Kits k; }; std::vector<One> parts(threads); std::string bad;
        std::vector<std::vector<std::pair<uint32_t, uint32_t>>> from(threads);       // per thread: which file each of its kits is from
        for (size_t w = 0; w < threads; w++) t.emplace_back([&, w] {
            for (size_t i; (i = next++) < kits.size();) {
                progress[0] = (int)i; progress[1] = (int)kits.size();
                try {
                    const auto d = a.Read(kits[i].archive(), kits[i].e); const pres::File f(d, kits[i].e.system); const size_t had = parts[w].k.kits.size();
                    if (f.root) parts[w].k.Read(f, false); from[w].push_back({(uint32_t)had, (uint32_t)i});
                } catch (std::exception& e) { std::lock_guard<std::mutex> l(m); bad = kits[i].path + ": " + e.what(); }
            }
        });
        for (auto& x : t) x.join();
        struct Ref { uint32_t file, thread, kit; }; std::vector<Ref> order;
        for (uint32_t w = 0; w < threads; w++) for (size_t i = 0; i < from[w].size(); i++) for (uint32_t k = from[w][i].first, e = (uint32_t)(i + 1 < from[w].size() ? from[w][i + 1].first : parts[w].k.kits.size()); k < e; k++) order.push_back({from[w][i].second, w, k});
        std::sort(order.begin(), order.end(), [](auto& x, auto& y) { return x.file != y.file ? x.file < y.file : x.kit < y.kit; });
        for (auto& o : order) {
            const Kits& k = parts[o.thread].k; Kit x = k.kits[o.kit]; if (!lib->all.at.emplace(x.name, (uint32_t)lib->all.kits.size()).second) continue;
            const uint32_t from = x.first; x.first = (uint32_t)lib->all.looks.size(); lib->all.looks.insert(lib->all.looks.end(), k.looks.begin() + from, k.looks.begin() + from + x.count); lib->all.kits.push_back(x);
        }
        if (lib->all.kits.empty()) throw std::runtime_error(bad.empty() ? "no clothes in the game's files" : bad);
        for (auto& r : kits) { const std::string n = r.path.substr(strlen(KITS)); text.insert(text.end(), n.begin(), n.end()); text.push_back(0); }
        std::error_code ec; fs::create_directories(p.cache, ec); const fs::path part = file.wstring() + L".part";
        { std::ofstream o(part, std::ios::binary); Put(o, std::vector<char>(stamp.begin(), stamp.end())); Put(o, lib->all.kits); Put(o, lib->all.looks); Put(o, hashes); Put(o, text); o.close(); if (o) fs::rename(part, file, ec); }
    }
    size_t at = 0;
    for (uint64_t h : hashes) { const std::string s(&text[at]); at += s.size() + 1; if (s.empty()) break; lib->modelAt.emplace(h, (uint32_t)lib->models.size()); lib->models.push_back({h, s}); }
    while (at < text.size()) { lib->people.push_back(&text[at]); at += lib->people.back().size() + 1; }
    lib->all.Link(); return lib;
}

// ------------------------------------------------------------ cloth
void Cloths::Read(rpf9::Archives& a) {
    rpf9::Entry e; bytes_ = a.Read(CLOTHS, &e); f_ = std::make_unique<pres::File>(bytes_, e.system); if (!f_->root) throw std::runtime_error("the cloths' file is of another kind");
    auto fill = [&](uint32_t name, auto& to) { for (auto& x : f_->root.entries(name)) if (Obj v = x.sub(pres::VALUE)) to.emplace((uint32_t)x.u(pres::KEY), v); };
    fill(0xFD540657, garments_); fill(0x42FA4D39, fabrics_); fill(0x951CF6E3, weaves_);
    const auto g = a.Read("textures/textures/graphics/graphics", &e); for (auto& t : texdict::List(g, e.system)) if (t.dxgi == 29 && t.kind == "2d" && t.width == 64 && t.height == 256) tints[t.hash] = texdict::Read(g, t);
}

static float Linear(float v) { return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); }
static float Srgb(float v) { v = std::clamp(v, 0.0f, 1.0f); return v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1 / 2.4f) - 0.055f; }
static void FromHsv(float h, float s, float v, float* o) {
    for (int i = 0; i < 3; i++) { const float x = fmodf(h * 6 + (i == 0 ? 0.0f : i == 1 ? 4.0f : 2.0f), 6.0f); o[i] = v * (1 - s * (1 - std::clamp(fabsf(x - 3) - 1, 0.0f, 1.0f))); }
}
// The three colours of a yarn: deep between the threads, itself, and lit on top (as the game's code makes them of the one in the file)
static Tones TonesOf(uint32_t c) {
    Tones t{}; if (c < 0x1000000) return t;
    for (int i = 0; i < 3; i++) t.mid[i] = Linear((c >> 8 * i & 255) / 255.0f); t.mid[3] = (c >> 24) / 255.0f;
    const float r = t.mid[0], g = t.mid[1], b = t.mid[2], v = std::max({r, g, b}), d = v - std::min({r, g, b}), s = v > 0 ? d / v : 0; float h = 0;
    if (d > 1e-10f) h = v == r ? (g - b) / d : v == g ? 2 + (b - r) / d : 4 + (r - g) / d; h /= 6; if (h < 0) h += 1;
    FromHsv(h, s, 0.1f * v, t.low); FromHsv(h, 0.55f * s, 0.55f * v + 0.45f, t.high); return t;
}
struct Values {        // the parameters used here, with the game's default values
    uint32_t thread[4] = {}, colour[8] = {}; float weight[4] = {1, 1, 1, 1}, scale[8] = {1, 1, 1, 1, 1, 1, 1, 1}, offset[8] = {}, turn[4] = {}; int32_t flags[4] = {8, 8, 8, 8}; uint64_t pattern[4] = {}, weave = 0;
    float weaveScale = 1, weaveOffset[2] = {}, weaveTurn = 0, power = 1, shade[2] = {}, wear[2] = {}, second = 0, shadeMiddle = 0.5f, wearMiddle = 0.5f;
    void Take(const Obj& o, int slot) {
        auto each = [&](uint32_t list, auto set) { for (auto& e : o.objs(list)) { const uint32_t s = (uint32_t)e.u(0xAADEB53E); if (s == 255 || (int)s == slot) set(e, (uint32_t)e.u(0xACEC22BE), (uint32_t)e.u(0x3DBCF2F4)); } };
        auto put = [](auto* to, uint32_t n, uint32_t i, auto v) { if (i == 255) for (uint32_t k = 0; k < n; k++) to[k] = v; else if (i < n) to[i] = v; };
        each(0x1652FCE8, [&](const Obj& e, uint32_t p, uint32_t i) {
            const float v = e.n(0xF4E53011);
            switch (p) {
            case 0x568FD269: put(weight, 4, i, v); break; case 0x5BB20A63: put(scale, 8, i, v); break; case 0xB3643800: put(offset, 8, i, v); break; case 0x3C72FD1C: put(turn, 4, i, v); break;
            case 0x01AE45D3: if (!i || i == 255) weaveScale = v; break; case 0x9DFE6ABF: put(weaveOffset, 2, i, v); break; case 0x8BBCE09B: if (!i || i == 255) weaveTurn = v; break;
            case 0xFB7F02D8: if (!i || i == 255) power = v; break; case 0x58645355: put(shade, 2, i, v); break; case 0x2830B00C: put(wear, 2, i, v); break;
            case 0x8DFFD2CD: if (!i || i == 255) second = v; break; case 0x8D9C4984: if (!i || i == 255) shadeMiddle = v; break; case 0x7D578005: if (!i || i == 255) wearMiddle = v; break;
            }
        });
        each(0xFC24D9C5, [&](const Obj& e, uint32_t p, uint32_t i) { const uint32_t v = (uint32_t)e.u(0xF4E53011); if (p == 0xF574261B) put(thread, 4, i, v); else if (p == 0x587B7F6D) put(colour, 8, i, v); });
        each(0x9F6B5B03, [&](const Obj& e, uint32_t p, uint32_t i) { if (p == 0x59303DA7) put(flags, 4, i, (int32_t)e.u(0xF4E53011)); });
        each(0x0F208402, [&](const Obj& e, uint32_t p, uint32_t i) { const uint64_t v = e.u(0xF4E53011); if (p == 0xD2B598E5) put(pattern, 4, i, v); else if (p == 0xC380E141) weave = v; });
    }
};
// rows u' = a u + b v + c of: turned over (flags 1: v, 2: u), scaled, moved, turned about the middle
static void Matrix(int flags, float su, float sv, float ou, float ov, float turn, float* u, float* v) {
    float m[2][3] = {{flags & 2 ? -su : su, 0, ou}, {0, flags & 1 ? -sv : sv, ov}};
    if (turn != 0) {
        const float c = cosf(turn), s = sinf(turn); float o[2][3];
        for (int k = 0; k < 3; k++) { const float x = m[0][k] - (k == 2 ? 0.5f : 0), y = m[1][k] - (k == 2 ? 0.5f : 0); o[0][k] = x * c + y * s + (k == 2 ? 0.5f : 0); o[1][k] = -x * s + y * c + (k == 2 ? 0.5f : 0); }
        memcpy(m, o, sizeof m);
    }
    memcpy(u, m[0], 12); memcpy(v, m[1], 12);
}
Cloth Cloths::Make(uint32_t preset) const {
    Cloth c{}; auto it = garments_.find(preset); if (it == garments_.end()) return c;
    const Obj& g = it->second; const auto fabrics = g.hashes(0x4A1EBC36), weaves = g.hashes(0x4BEE7340); c.found = true;
    for (int s = 0; s < 8; s++) {
        Values v; auto f = s < (int)fabrics.size() ? fabrics_.find(fabrics[s]) : fabrics_.end(); uint32_t w = s < (int)weaves.size() ? weaves[s] : 0;
        if (!w && f != fabrics_.end()) w = (uint32_t)f->second.u(0x03E52760);
        if (auto x = weaves_.find(w); x != weaves_.end()) v.Take(x->second, s);
        if (f != fabrics_.end()) v.Take(f->second, s);
        v.Take(g, s);
        ClothSlot& o = c.slot[s]; c.weave[s] = v.weave;
        Matrix(0, v.weaveScale, v.weaveScale, v.weaveOffset[0], v.weaveOffset[1], v.weaveTurn, o.weaveU, o.weaveV); o.weaveU[3] = v.weave != 0;
        o.face = TonesOf(v.thread[0]); o.back = TonesOf(v.thread[2]);
        for (int i = 0; i < 4; i++) {
            Pattern& p = o.pattern[i]; Matrix(v.flags[i], v.scale[2 * i], v.scale[2 * i + 1], v.offset[2 * i], v.offset[2 * i + 1], v.turn[i], p.u, p.v);
            p.u[3] = (float)(v.flags[i] & 0xFF); p.v[3] = v.weight[i]; p.face = TonesOf(v.colour[i]); p.back = TonesOf(v.colour[4 + i]); c.pattern[s][i] = v.pattern[i];
        }
        o.shade[0] = v.power; o.shade[1] = v.shade[0] * v.shade[0]; o.shade[2] = v.wear[0] * v.wear[0]; o.shade[3] = 0;
        if (!s) {
            c.all[0] = v.second; c.all[1] = (float)(g.u(0xC897AF02) & 1); c.all[2] = Linear(v.shadeMiddle); c.all[3] = v.wearMiddle;
            const Tones& t = v.second > 0.5f && o.back.mid[3] > 0 ? o.back : o.face; for (int i = 0; i < 3; i++) c.swatch[i] = Srgb(t.mid[i]);
        }
    }
    return c;
}
}
