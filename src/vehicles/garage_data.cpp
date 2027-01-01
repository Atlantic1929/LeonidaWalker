#include "garage_data.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#include "pres.h"
#include "rpf9.h"

using pres::Obj;

namespace garage {
constexpr const char* DATA = "packs/packs/base/data/vehicles/vehicle_metadata/";
constexpr const char* MODELS = "levels/levels/americas/vehicles/";
constexpr const char* LAMPS = "levels/levels/americas/props/lighting/am_lights_proxy";       // the models; am_lights_proxy_metadata/am_lights_proxy: their lights
constexpr uint32_t NAME = 0xE6E17F14;
enum : uint32_t { VEHICLE = 0xE59AA857, PRESET = 0x51019114, PART = 0x0CAEF606, COMPONENT = 0x77F2B89E, CHOICES = 0x6191DDC2, MODS = 0x78814510, SLOT = 0x000639E9, KIT = 0xF14244FD,
                  REGION = 0x6225734F, LINK = 0x501FF112, WHEELS = 0x9A172293, BRINGS = 0xF5E9D7DF, GROUP = 0x63368D27, BASE = 0x02EBC22C, SEAT = 0xCFFA35BD, LIGHTS = 0xDA592D57, LAMPS_OF = 0x865400AA, HIDES = 0x165ED3CD, TINT = 0x40F4FA58, TINTED = 0xEC982B65, STICKER = 0x86CDF3DF, LIVERY = 0x44CC9D8C, PLATE = 0x27118382, WRITING = 0x6C7B873D, INK = 0x476DD145, WEAR_STATE = 0x08B2439A, TYRE_ART = 0x41F487CD, ADVERTS = 0x2DCC9ACC, DIRT = 0x52CB3C20, NUMBER = 0x7E0936DE, PLATES = 0xAF8B78F0, PLATE_STYLE = 0x47CB0E95, PLATE_PATTERN = 0x085E175B, LOOK_OF = 0xB07176AB, FEW_OF = 0xD62C0436, ART = 0xED9CF5DF, FINISH = 0xB94308F5, PAINT = 0x84F5099B, GLOSS = 0x1F6C6730, TRIM = 0xC328E66E };
constexpr uint64_t DEFAULT = 0xE4DF46D5, NO_GLOSS = 0xFFAD4FA9E155C431, WHOLE = 0x790E7AE74F998CD9;      // (NO_GLOSS: what nearly every sticker names; no file has it)

static uint64_t HashOf(const std::string& n) {
    if (n[0] != '#') return rpf9::NameHash(n);
    uint64_t h = 0; for (int i = 0; i < 8; i++) h |= (uint64_t)strtoul(n.substr(1 + 2 * i, 2).c_str(), nullptr, 16) << 8 * i; return h;
}
std::string Library::Near(const std::string& name) const {
    for (const char* end : {"_hi", "_mid", ""}) if (auto i = models.find(rpf9::NameHash(name + end)); i != models.end()) return i->second;
    return "";
}
std::string Library::Near(uint64_t model) const {
    auto i = models.find(model); if (i == models.end()) return ""; const std::string n = i->second.substr(i->second.rfind('/') + 1);
    if (n[0] != '#') if (const std::string p = Near(n); !p.empty()) return p; return i->second;
}

std::vector<uint32_t> Library::Whole(const std::vector<uint32_t>& list) const {
    std::vector<uint32_t> all; std::set<uint32_t> taken; for (uint32_t n : list) if (auto p = parts.find(n); p != parts.end()) { all.push_back(n); taken.insert(p->second.slot); }
    for (size_t i = 0; i < all.size(); i++) for (uint32_t x : parts.at(all[i]).effects) if (auto e = effects.find(x); e != effects.end()) for (uint32_t n : e->second.brings) if (auto p = parts.find(n); p != parts.end() && taken.insert(p->second.slot).second) all.push_back(n);
    return all;
}

// the records of one file
struct Offer { std::vector<uint32_t> parts, groups, bases; };      // what a vehicle can wear: parts of its own, groups of parts (rims, tyres, engines ...), sets of such groups
struct Found {
    std::vector<std::pair<uint32_t, std::vector<uint32_t>>> groups, bases;
    std::vector<std::pair<uint32_t, Vehicle>> vehicles; std::vector<Preset> presets; std::vector<std::pair<uint32_t, Part>> parts; std::vector<std::pair<uint32_t, Component>> components;
    std::vector<std::pair<std::pair<uint32_t, uint32_t>, Effect>> effects;       // by name and type
    std::vector<std::pair<uint64_t, Kit>> kits; std::vector<std::pair<uint32_t, std::string>> slots; std::vector<std::pair<uint32_t, uint32_t>> tints; std::vector<std::pair<uint32_t, Art>> arts; std::vector<std::pair<uint32_t, Livery>> liveries; std::vector<std::pair<uint32_t, PlateKind>> plates; std::vector<std::pair<uint32_t, PlateStyle>> plateStyles; std::vector<std::pair<uint32_t, PlatePattern>> platePatterns; std::vector<std::pair<uint64_t, Offer>> mods;
};
static void Read(const pres::File& f, Found& o, special::Paints& paints, std::mutex& m) {
    for (auto& r : f.root.objs(0xB411FA7E)) {
        const uint32_t name = (uint32_t)r.u(NAME); auto effect = [&](auto make) { Effect e; make(e); o.effects.push_back({{name, r.type()}, std::move(e)}); };
        switch (r.type()) {
        case VEHICLE: { Vehicle v; v.hash = (uint32_t)r.u(0x0B939623); v.rim[0] = r.n(0x933301BE); v.rim[1] = r.n(0x76706238); o.vehicles.push_back({v.hash, v}); break; }
        case PRESET: { Preset p; p.name = name; p.vehicle = (uint32_t)r.u(0xFB1F80FF); const uint32_t c = (uint32_t)r.u(0x5BDC13E3); for (int k = 0; k < 3; k++) p.sample[k] = (uint8_t)(c >> 8 * k); p.parts = r.hashes(0xE89B8540); o.presets.push_back(std::move(p)); break; }
        case PART: { Part p; p.slot = (uint32_t)r.u(0x37A6F9EF); p.label = (uint32_t)r.u(0x73B59518); p.components = r.hashes(0x7E5D1612); p.effects = r.hashes(0x61E1E572); o.parts.push_back({name, std::move(p)}); break; }
        case COMPONENT: { Component c; c.model = r.u(0x8605BF0E); c.bone = (uint32_t)r.u(0x079BABA7); c.kind = (uint32_t)r.u(0x1470EDC0); c.hides = r.hashes(0x2B490AB7); o.components.push_back({name, std::move(c)}); break; }
        case CHOICES: effect([&](Effect& e) { for (auto& x : r.objs(0x99773916)) e.choices.push_back({(uint32_t)x.u(0x3FFE5FBC), (uint32_t)x.u(0x295C3278), (uint32_t)x.u(0x58994E97)}); }); break;
        case MODS: o.mods.push_back({r.u(0x9629979A), {r.hashes(0x381BAF1B), r.hashes(0xAB8E6E7D), r.hashes(0xAEB6536D)}}); break;
        case GROUP: o.groups.push_back({name, r.hashes(0xBF340AAB)}); break;
        case BASE: o.bases.push_back({name, r.hashes(0xAB8E6E7D)}); break;
        case SLOT: o.slots.push_back({name, r.text(0x3ACBCE85)}); break;
        case KIT: {
            Kit k; std::vector<std::pair<uint64_t, std::vector<Under>>> under;
            for (auto& s : r.objs(0x9AC2B332)) { std::vector<Under> u; for (auto& q : s.objs(0x4E3E21E7)) u.push_back({q.u(0x8576D517), q.u(0x2CC72F7C)}); under.push_back({s.u(NAME), std::move(u)}); }
            for (auto& s : r.objs(0x78476477)) { for (auto& q : s.objs(0x2EFFF0AE)) k.rows.push_back({q.u(0x4F9F7603), q.u(0x96479496)}); const uint64_t n = s.u(0x5625E5D2); for (auto& u : under) if (u.first == n) k.under = u.second; break; }
            k.tiles = r.n(0x98B8DBE2, 1); if (k.under.empty() && !under.empty()) k.under = under[0].second; o.kits.push_back({r.u(NAME), std::move(k)}); break;
        }
        case SEAT: effect([&](Effect& e) { Seat s; const Obj a = r.sub(0xA8F2CFB7); s.bone = (uint32_t)a.u(0xCA4BA271); a.vec(0xAEC34EAC, s.turn, 4); s.mirror = r.u(0x54603423) != 0; e.seats.push_back(s); }); break;
        case BRINGS: effect([&](Effect& e) { e.brings = r.hashes(0xBF340AAB); }); break;
        case LIGHTS: effect([&](Effect& e) { e.lights = r.hashes(0xDD466DFE); }); break;
        case LAMPS_OF: effect([&](Effect& e) { for (auto& x : r.objs(0x804FDCA7)) { Light l; l.name = (uint32_t)x.u(NAME); l.bone = (uint32_t)x.u(0x079BABA7); l.kind = x.u(0xEA42CB63); l.variant = (uint32_t)x.u(0x066532DD); x.vec(0x77DD4010, l.turn, 4); x.vec(0x01166164, l.at, 3); e.lamps.push_back(l); } }); break;
        case HIDES: if (r.u(0x4796E03F)) effect([&](Effect& e) { e.hides = r.hashes(0x2B490AB7); }); break;
        case WHEELS: effect([&](Effect& e) { e.wheels.push_back({(uint32_t)r.u(0xA12D16C3), r.u(0x0341FF8F) != 0, r.n(0x3D37E0DF), r.n(0x50A76E0E), r.n(0x96BEECA0), r.n(0x161B797E)}); }); break;
        case REGION: effect([&](Effect& e) { Region g; g.name = (uint32_t)r.u(0x662D9B79); g.depth = (int)r.n(0x1470EDC0); for (uint32_t n : r.hashes(0xE9BF9F2D)) if (n < 256) g.numbers.push_back((uint8_t)n); e.regions.push_back(std::move(g)); }); break;
        case LINK: if (r.u(0xC8D27281, 1)) effect([&](Effect& e) { e.links.push_back({(uint32_t)r.u(0x662D9B79), (uint32_t)r.u(0x178CC382), (uint32_t)r.u(0x08615607), r.n(0x1470EDC0)}); }); break;
        case STICKER: effect([&](Effect& e) { if (r.u(0xB407FDAA)) e.stickers.push_back({(uint32_t)r.u(0xB13F2C2F), (uint32_t)r.u(0x2F19C989), (uint32_t)r.u(0x22C10B34)}); }); break;
        case ART: { Art x; x.picture = r.u(0x3950A760); x.gloss = r.u(0xAA79DF8A); x.tinted = r.u(0x54EC9205) != 0; const uint32_t C[] = {0x9DBBD803, 0x9B5DCD73, 0xB5752AE0}; for (int k = 0; k < 3; k++) x.colours[k] = (uint32_t)r.u(C[k]); if (x.gloss == NO_GLOSS) x.gloss = 0; if (x.picture) o.arts.push_back({name, x}); break; }
        case DIRT: effect([&](Effect& e) {
            auto mid = [&](uint32_t a, uint32_t b) { return (r.n(a) + r.n(b)) / 2; };
            e.dirty = true; e.dirt = {mid(0x5D003E62, 0xEF2F8D62), mid(0x2A36A56F, 0xCA2A6E6C), mid(0x7CB13123, 0x970CCAA2), mid(0xCCA0C3AC, 0xE4D5F535), mid(0x25AEAC08, 0xC43EE072), (uint32_t)r.u(0xE953FD29), r.u(0x41FF2C2A) != 0}; }); break;
        case TYRE_ART: effect([&](Effect& e) { if (const Obj a = r.sub(0xF3B8348A)) e.tyre = {a.u(0xFA5A80CC), a.u(0x73702D04), a.u(0xAD349A5B)}; }); break;
        case ADVERTS: effect([&](Effect& e) { e.adverts = r.wholes(0xBF99F5BA); e.change[0] = (float)r.n(0x090181D7, 3); e.change[1] = (float)r.n(0xECFFDA51, 5); }); break;
        case WEAR_STATE: effect([&](Effect& e) {       // six states, from hardly to badly worn, as a surface names six kinds of wear
            static const uint32_t STATES[] = {0x1F9FE608, 0x12B096D1, 0x8D0CD4F6, 0xABD35BD7, 0xF9200AF2, 0x90E03D1C}; const auto s = std::find(STATES, STATES + 6, (uint32_t)r.u(0x5F89E0D0));
            if (s != STATES + 6) { Finish x; x.key = (uint32_t)r.u(0xCA2065A9); x.worn = int(s - STATES); e.finishes.push_back(std::move(x)); } }); break;
        case WRITING: effect([&](Effect& e) {
            Writing w; w.board = (uint32_t)r.u(0xF432A338); w.font = (uint32_t)r.u(0x21461EC6); w.colour = (uint32_t)r.u(0xFD6A4671); w.size = (float)r.n(0x7E4AA646); w.spacing = (float)r.n(0x71AE6BF6); w.x = (float)r.n(0x0A562894); w.y = (float)r.n(0xB367E962); w.left = (uint32_t)r.u(0xC59856D1) == 0x8906C758;
            if ((uint32_t)r.u(0x66D7A319) == 0xC27B1E0A) w.digits = (int)r.u(0x8A820C77), w.before = r.text(0x964A087F), w.after = r.text(0x100C1A48); else w.text = r.text(0x7F3B51AB);
            e.writings.push_back(std::move(w)); }); break;
        case INK: effect([&](Effect& e) { e.inks.push_back({(uint32_t)r.u(0xF432A338), (uint32_t)r.u(0xFD6A4671)}); }); break;
        case PLATE: effect([&](Effect& e) { e.plate = (uint32_t)r.u(0xA89914E5); }); break;
        case NUMBER: effect([&](Effect& e) { e.number = r.text(0x3ACBCE85); }); break;
        case PLATES: {
            PlateKind x; if (const Obj q = r.sub(0x48D0CECA)) { x.picture = q.u(0x5D97C6EC); x.relief = q.u(0xAA94CF1F); }
            if (const auto all = r.objs(0x2B002C56); !all.empty()) { x.letters = all[0].u(0x5D97C6EC); x.lettersRelief = all[0].u(0xAA94CF1F); x.style = (uint32_t)all[0].u(0x8ED43D97); x.pattern = (uint32_t)all[0].u(0xACB5F505); }
            o.plates.push_back({name, x}); break;
        }
        case PLATE_STYLE: {
            PlateStyle x; r.vec(0x3C152D7A, x.box, 4); auto pair = [&](uint32_t n, float* to) { const uint64_t v = r.u(n); memcpy(to, &v, 8); }; pair(0x4A624F27, x.cells); pair(0x4A655433, x.edge);
            x.ink = (uint32_t)r.u(0x65C55BE6); x.rim = (uint32_t)r.u(0x8E393A79); x.rimmed = r.u(0xD72EB171) != 0; o.plateStyles.push_back({name, x}); break;
        }
        case PLATE_PATTERN: { PlatePattern x; const pres::List l = r.list(0x3E815469); for (size_t k = 0; k < l.count; k++) x.push_back({(char)l.f->get<float>(l.at + k * l.size), (char)l.f->get<float>(l.at + k * l.size + 4)}); o.platePatterns.push_back({name, x}); break; }
        case LIVERY: effect([&](Effect& e) { e.liveries.push_back({(uint32_t)r.u(0xB13F2C2F), (uint32_t)r.u(0x2F19C989), (uint32_t)r.u(0x5EB5E655)}); }); break;
        case LOOK_OF: case FEW_OF: {
            Livery x; uint32_t bits[5]; const uint32_t B[] = {0xC8972740, 0x0CA3D8DD, 0x3B97F9DA, 0x825BDF52, 0x75C34D79}; for (int k = 0; k < 5; k++) bits[k] = (uint32_t)r.u(B[k]);
            auto mask = [&](Livery::Mask& m, uint32_t file, uint32_t scale, int from) { m.picture = r.u(file); m.whole = m.picture == WHOLE; if (m.whole) m.picture = 0; m.scale = (float)r.n(scale); m.paint = bits[0] >> from & 0xFFFF; m.show = bits[1] >> from & 0xFFFF; m.blend = bits[4] >> from & 0xFFFF; };
            mask(x.under, 0x4363C5D0, 0x8E53DD5E, 0); mask(x.over, 0x8AA8268C, 0x523D6730, 16); x.hidesPaint = bits[2] >> 16; x.hidesPicture = bits[2] & 0xFFFF; x.high = bits[3] >> 16; x.picture = r.u(0x5985B36D); x.scale = (float)r.n(0x4FE4A3FB);
            const uint32_t L[] = {0xD6E7BE1F, 0x984CB76A, 0x877C2010};
            for (int c = 0; c < 3; c++) {
                const auto all = r.objs(L[c]); auto coat = [](const Obj& o) { return Livery::Coat{o.u(0x328F860C), o.u(0xA609A79A), o.u(0xDB0F3F7C)}; };
                if (r.type() == LOOK_OF) { for (size_t k = 0; k < all.size() && k < 32; k++) x.paints[k][c] = coat(all[k]); continue; }
                for (auto& o : all) if (o.u(0x91501139) == 255) for (auto& q : x.paints) q[c] = coat(o);
                for (auto& o : all) if (const uint64_t k = o.u(0x91501139); k < 32) x.paints[k][c] = coat(o);
            }
            o.liveries.push_back({name, x}); break;
        }
        case TINT: o.tints.push_back({name, (uint32_t)r.u(0xE953FD29)}); break;
        case TINTED: effect([&](Effect& e) { e.tints.push_back({(uint32_t)r.u(0xCA2065A9), (uint32_t)r.u(0x1D74B72B)}); }); break;
        case FINISH: effect([&](Effect& e) { Finish x; x.key = (uint32_t)r.u(0xCA2065A9); x.colour = r.u(0x2C89A8D2); x.coat = r.u(0xA8167B82); x.surface = r.u(0x7A84E7BF); e.finishes.push_back(std::move(x)); }); break;
        case PAINT: case TRIM: effect([&](Effect& e) {
            Finish x; x.key = (uint32_t)r.u(0xCA2065A9); x.colour = r.u(0xA1F60489); x.paint = r.type() == PAINT; 
            for (auto& q : r.objs(0x413FDA43)) x.others.push_back({(uint32_t)q.u(x.paint ? 0xFE2CF67C : 0x43394F02), q.u(0xA1F60489)}); e.finishes.push_back(std::move(x)); }); break;
        case GLOSS: effect([&](Effect& e) { Finish x; x.key = (uint32_t)r.u(0xCA2065A9); x.coat = r.u(0xDB4BDEC4); x.kind = (uint32_t)r.u(0xFE2CF67C); e.finishes.push_back(std::move(x)); }); break;
        default: { std::lock_guard<std::mutex> l(m); paints.Keep(r); }
        }
    }
}

static float Linear(float v);
static DirtRules ReadDirt(const std::string& t) {
    DirtRules r; size_t a = t.find("<Item key=\"DEFAULT_VEH_DIRT_DEFINITION\">"); const size_t e = a == std::string::npos ? 0 : t.find("</VehDirtDefinitions>", a); if (!e || e == std::string::npos) return r;
    while ((a = t.find(" value=\"", a)) < e) { const size_t b = t.rfind('<', a); r.n[t.substr(b + 1, a - b - 1)] = (float)atof(t.c_str() + a + 8); a++; }
    if (size_t c = t.find("VEHICLE_DIRT_LIGHT_BROWN\""); c != std::string::npos) for (int k = 0; k < 3; k++) { const char n[] = {(char)('x' + k), '=', '"', 0}; const size_t x = t.find(n, c); if (x != std::string::npos) r.colour[k] = (float)atof(t.c_str() + x + 3) / 255; }
    return r;
}

std::shared_ptr<Library> Load(rpf9::Archives& a, const world_index::Paths& p, std::atomic<int>* progress) {
    auto lib = std::make_shared<Library>(); std::mutex m; std::vector<rpf9::Archives::Row> files;
    lib->places = ReadPlaces(a.Read("data/data/sticker_layout_presets"));
    { const auto d = a.Read("common/data/graphics/graphics_definitions.meta"); lib->dirtRules = ReadDirt(std::string(d.begin(), d.end())); }
    { Found none; rpf9::Entry e; const auto d = a.Read("data/#d558a75e9e420947", &e); Read(pres::File(d, e.system), none, lib->paints, m); }
    std::thread models([&] {
        for (auto& r : a.All({2, 3}, p.names, "levels")) {
            if (!r.path.compare(0, strlen(MODELS), MODELS)) lib->models.emplace(HashOf(r.path.substr(r.path.rfind('/') + 1)), r.path);
            else if (!r.path.compare(0, strlen(LAMPS), LAMPS)) { std::string n = r.path.substr(r.path.rfind('/') + 1); const uint64_t h = HashOf(n); if (!n.compare(0, 10, "veh_proxy_")) n.erase(0, 10); for (char& c : n) if (c == '_') c = ' '; lib->lights[h].name = n; }
        }
        for (auto& r : a.All({74}, p.names, "levels")) if (!r.path.compare(0, strlen(LAMPS), LAMPS)) try {
            for (auto& [kind, list] : world_index::LightKinds(a.Read(r.archive(), r.e), r.e.system)) for (auto& [variant, b] : list) { auto& to = lib->lights[kind].variants[variant]; to.resize(b.size() / sizeof(Library::Ray)); memcpy(to.data(), b.data(), to.size() * sizeof(Library::Ray)); }
        } catch (std::exception&) {}
    });
    std::string bad; std::vector<Found> found;
    try {
        for (auto& r : a.All({11}, p.names, "packs")) if (!r.path.compare(0, strlen(DATA), DATA) && r.e.decoded <= 4 << 20) files.push_back(std::move(r));      // the two large ones repeat the small ones
        std::sort(files.begin(), files.end(), [](auto& x, auto& y) { return x.path < y.path; });
        found.resize(files.size()); std::atomic<size_t> next{0}; std::vector<std::thread> t; progress[1] = (int)files.size();
        for (size_t w = 0, n = std::clamp<size_t>(std::thread::hardware_concurrency() / 2, 2, 12); w < n; w++) t.emplace_back([&] {
            for (size_t i; (i = next++) < files.size(); progress[0] = (int)i) try { const auto d = a.Read(files[i].archive(), files[i].e); const pres::File f(d, files[i].e.system); if (f.root) Read(f, found[i], lib->paints, m); }
                catch (std::exception& e) { std::lock_guard<std::mutex> l(m); bad = files[i].path + ": " + e.what(); }
        });
        for (auto& x : t) x.join();
    } catch (...) { models.join(); throw; }
    models.join();
    std::map<uint32_t, Vehicle> vehicles; std::set<uint32_t> presets; std::set<std::pair<uint32_t, uint32_t>> effects; std::map<uint64_t, Offer> mods; std::map<uint32_t, std::vector<uint32_t>> groups, bases;
    for (auto& f : found) {
        for (auto& v : f.vehicles) vehicles.emplace(v.first, v.second);
        for (auto& x : f.presets) if (presets.insert(x.name).second) lib->presets.push_back(std::move(x));
        for (auto& x : f.parts) lib->parts.emplace(x.first, std::move(x.second)); for (auto& x : f.components) lib->components.emplace(x.first, std::move(x.second));
        for (auto& x : f.tints) lib->tints.emplace(x); for (auto& x : f.arts) lib->arts.emplace(x); for (auto& x : f.liveries) lib->liveries.emplace(x); for (auto& x : f.plates) lib->plates.emplace(x); for (auto& x : f.plateStyles) lib->plateStyles.emplace(x); for (auto& x : f.platePatterns) lib->platePatterns.emplace(x); for (auto& x : f.slots) lib->slots.emplace(x.first, std::move(x.second)); for (auto& x : f.kits) lib->kits.emplace(x.first, std::move(x.second)); for (auto& x : f.mods) mods.emplace(x.first, std::move(x.second)); for (auto& x : f.groups) groups.emplace(x.first, std::move(x.second)); for (auto& x : f.bases) bases.emplace(x.first, std::move(x.second));
        for (auto& x : f.effects) if (effects.insert(x.first).second) {
            Effect& e = lib->effects[x.first.first]; auto add = [](auto& to, auto& from) { for (auto& v : from) to.push_back(std::move(v)); };
            add(e.regions, x.second.regions); add(e.writings, x.second.writings); add(e.inks, x.second.inks); add(e.links, x.second.links); add(e.stickers, x.second.stickers); add(e.liveries, x.second.liveries); if (x.second.plate) e.plate = x.second.plate; if (x.second.tyre[0]) e.tyre = x.second.tyre; if (!x.second.adverts.empty()) e.adverts = x.second.adverts, memcpy(e.change, x.second.change, sizeof e.change); if (x.second.dirty) e.dirty = true, e.dirt = x.second.dirt; if (!x.second.number.empty()) e.number = x.second.number; add(e.tints, x.second.tints); add(e.finishes, x.second.finishes); add(e.choices, x.second.choices); add(e.wheels, x.second.wheels); add(e.seats, x.second.seats); add(e.lights, x.second.lights); add(e.lamps, x.second.lamps); add(e.brings, x.second.brings); add(e.hides, x.second.hides);
        }
    }
    // a vehicle is known by the plain hash of its name; the name itself is that of its model
    std::set<uint32_t> named;
    for (auto& [h, path] : lib->models) {
        const std::string n = path.substr(path.rfind('/') + 1); auto it = vehicles.find(rpf9::Joaat(n)); if (it == vehicles.end() || !named.insert(it->first).second) continue;
        Vehicle v = it->second; v.name = n; const std::string rest = path.substr(strlen(MODELS)); v.kind = rest.substr(0, rest.find('/')); if (!v.kind.compare(0, 9, "vehicles_")) v.kind.erase(0, 9);
        if (auto q = mods.find(rpf9::NameHash(n)); q != mods.end()) {
            v.mods = q->second.parts; std::set<uint32_t> have(v.mods.begin(), v.mods.end()); std::vector<uint32_t> l = q->second.groups; for (uint32_t b : q->second.bases) if (auto s = bases.find(b); s != bases.end()) l.insert(l.end(), s->second.begin(), s->second.end());
            for (uint32_t g : l) if (auto s = groups.find(g); s != groups.end()) for (uint32_t p : s->second) if (auto i = lib->parts.find(p); i != lib->parts.end() && !i->second.components.empty() && have.insert(p).second) v.mods.push_back(p);
        } lib->vehicles.push_back(std::move(v));
    }
    std::sort(lib->vehicles.begin(), lib->vehicles.end(), [](auto& x, auto& y) { return x.kind != y.kind ? x.kind < y.kind : x.name < y.name; });
    std::unordered_map<uint32_t, size_t> at; for (size_t i = 0; i < lib->vehicles.size(); i++) at[lib->vehicles[i].hash] = i;
    // Some looks go by a name no vehicle has (trains, trailers, variants of a car): they are for the one whose own parts they are made of
    { std::unordered_map<uint32_t, std::vector<size_t>> whose; for (size_t n = 0; n < lib->vehicles.size(); n++) if (auto q = mods.find(rpf9::NameHash(lib->vehicles[n].name)); q != mods.end()) for (uint32_t p : q->second.parts) whose[p].push_back(n);
      std::map<uint32_t, std::map<size_t, int>> votes; for (auto& p : lib->presets) if (!at.count(p.vehicle)) for (uint32_t x : p.parts) if (auto w = whose.find(x); w != whose.end()) for (size_t n : w->second) votes[p.vehicle][n]++;
      for (auto& [name, v] : votes) at[name] = std::max_element(v.begin(), v.end(), [](auto& a, auto& b) { return a.second < b.second; })->first; }
    for (size_t i = 0; i < lib->presets.size(); i++) if (auto q = at.find(lib->presets[i].vehicle); q != at.end()) lib->vehicles[q->second].presets.push_back((uint32_t)i);
    if (lib->vehicles.empty()) throw std::runtime_error(bad.empty() ? "no vehicles in the game's files" : bad);
    return lib;
}

// ------------------------------------------------------------ what it is made of
static void Times(const float* a, const float* b, float* o) { float r[16]; for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { r[i * 4 + j] = 0; for (int k = 0; k < 4; k++) r[i * 4 + j] += a[i * 4 + k] * b[k * 4 + j]; } memcpy(o, r, sizeof r); }

Built Assemble(NativeMeshes& meshes, const Library& lib, const Vehicle& v, const std::vector<uint32_t>& chosen) {
    Built out; const std::vector<uint32_t> parts = lib.Whole(chosen); auto& files = meshes.files();
    auto resource = [&](const std::string& path, rpf9::Entry& e) { auto d = files.Read(path, &e); return rpf9::Resource(std::move(d), e.system); };
    auto root = [](const rpf9::Resource& r, const rpf9::Entry& e) { return e.version == 3 ? r.must(0x18) : (size_t)0; };
    const std::string body = lib.Near(v.name); auto far_ = lib.models.find(rpf9::NameHash(v.name)); if (body.empty() || far_ == lib.models.end()) throw std::runtime_error("no model of " + v.name);
    rpf9::Entry e; const rpf9::Resource low = resource(far_->second, e); const size_t lowAt = root(low, e); out.bones = raw::Bones(low, lowAt);
    std::vector<raw::Bone> own = out.bones; if (body != far_->second) { rpf9::Entry g; const auto r = resource(body, g); own = raw::Bones(r, root(r, g)); if (own.empty()) own = out.bones; }
    std::vector<std::array<float, 16>> world(out.bones.size()); std::unordered_map<uint32_t, size_t> at;
    for (size_t i = 0; i < out.bones.size(); i++) { const auto& b = out.bones[i]; if (b.parent >= 0 && b.parent < (int)i) Times(b.local, world[b.parent].data(), world[i].data()); else memcpy(world[i].data(), b.local, 64); at.emplace(rpf9::Joaat(b.name), i); at.emplace(b.hash, i); }
    auto place = [&](const float* w, float* m) { for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) m[r * 4 + c] = w[c * 4 + r]; };
    const float still[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    std::vector<std::pair<uint32_t, Item>> waiting; std::set<uint32_t> gone, torn; std::map<uint32_t, uint32_t> wheel;                 // wheel slots: the component
    Item bodyItem; bodyItem.path = body; bodyItem.slot = SLOT_CHASSIS; place(still, bodyItem.m); out.items.push_back(bodyItem);
    for (uint32_t name : parts) {
        auto p = lib.parts.find(name); if (p == lib.parts.end()) continue; std::vector<uint32_t> list = p->second.components; const uint32_t slot = p->second.slot;
        for (uint32_t n : p->second.effects) if (auto x = lib.effects.find(n); x != lib.effects.end()) { gone.insert(x->second.hides.begin(), x->second.hides.end()); if (list.empty()) torn.insert(x->second.hides.begin(), x->second.hides.end()); }
        // Some of the list only comes with something else (lamps with their mounts); of the plates there is one a place, the first is the usual one
        const bool plate = slot == SLOT_PLATES || slot == SLOT_PLATE_BASE; std::set<uint32_t> taken, depends;
        if (!plate) for (uint32_t n : p->second.effects) if (auto x = lib.effects.find(n); x != lib.effects.end()) for (auto& c : x->second.choices) depends.insert(c.component);
        for (uint32_t n : list) {
            auto c = lib.components.find(n); if (c == lib.components.end()) continue; const Component& k = c->second; if (depends.count(n) || (plate && (!at.count(k.bone) || !taken.insert(k.bone).second))) continue; for (uint32_t b : k.hides) gone.insert(b);
            if (slot == SLOT_RIMS || slot == SLOT_RIMS_REAR || slot == SLOT_TYRES || slot == SLOT_TYRES_REAR || slot == SLOT_CALIPERS || slot == SLOT_CALIPERS_REAR || slot == SLOT_DISCS || slot == SLOT_DISCS_REAR) { wheel[slot] = n; continue; }
            if (k.kind == 10 && !k.bone) { out.notes.push_back("Lights behind the rims are not drawn: they go with the calipers"); continue; }      // for a wheel, like the ones above
            Item i; i.path = lib.Near(k.model); i.part = name; i.slot = slot; char t[80];
            if (i.path == body) continue; if (i.path.empty()) { snprintf(t, sizeof t, "a part's model is not in the files: %016llx", (unsigned long long)k.model); out.notes.push_back(t); continue; }
            auto b = at.find(k.bone); if (k.bone && b == at.end()) { waiting.push_back({k.bone, std::move(i)}); continue; }
            place(k.bone ? world[b->second].data() : still, i.m); out.items.push_back(std::move(i));
        }
    }
    // the lamps: each kind's lights laid on a bone
    auto turned = [](const float* q, const float* v, float* o) { const float* u = q; float c[3] = {u[1] * v[2] - u[2] * v[1] + q[3] * v[0], u[2] * v[0] - u[0] * v[2] + q[3] * v[1], u[0] * v[1] - u[1] * v[0] + q[3] * v[2]}; const float r[3] = {v[0] + 2 * (u[1] * c[2] - u[2] * c[1]), v[1] + 2 * (u[2] * c[0] - u[0] * c[2]), v[2] + 2 * (u[0] * c[1] - u[1] * c[0])}; memcpy(o, r, 12); };
    auto shine = [&](const Light& l, const float* w) {
        auto kind = lib.lights.find(l.kind); if (kind == lib.lights.end()) return; auto list = kind->second.variants.find(l.variant); if (list == kind->second.variants.end()) return;
        static const uint32_t high[] = {rpf9::Joaat("headlight_high_left"), rpf9::Joaat("headlight_high_right"), rpf9::Joaat("headlight_high_m")};
        for (const Library::Ray& ray : list->second) { const Lamp& x = ray.lamp;
            Shining s; s.kind = kind->second.name + (std::find(std::begin(high), std::end(high), l.name) != std::end(high) ? " high" : ""); s.lamp = x; float* v[3] = {s.lamp.pos, s.lamp.dir, s.lamp.tan};
            for (int i = 0; i < 3; i++) { float t[3], o[3]; turned(l.turn, v[i], t); if (!i) for (int k = 0; k < 3; k++) t[k] += l.at[k]; for (int k = 0; k < 3; k++) o[k] = t[0] * w[k] + t[1] * w[4 + k] + t[2] * w[8 + k] + (i ? 0 : w[12 + k]); memcpy(v[i], o, 12); }
            for (uint32_t c = 0; c < std::min(x.planes, 8u); c++) { float t[3]; turned(l.turn, ray.cut[c], t); for (int k = 0; k < 3; k++) s.cuts.push_back(t[0] * w[k] + t[1] * w[4 + k] + t[2] * w[8 + k]); s.cuts.push_back(ray.cut[c][3]); s.cuts.push_back(ray.cut[c][4]); }
            s.beam = ray.beam; s.lamp.inside = -1; s.lamp.planes = 0; s.lamp.hours |= 0xFFFFFF; out.lamps.push_back(std::move(s));
        }
    };
    std::vector<const Light*> dark; for (uint32_t n : parts) if (auto p = lib.parts.find(n); p != lib.parts.end()) for (uint32_t x : p->second.effects) if (auto e = lib.effects.find(x); e != lib.effects.end()) for (uint32_t i : e->second.lights) if (auto s = lib.effects.find(i); s != lib.effects.end()) for (auto& l : s->second.lamps) { if (auto b = at.find(l.bone); b != at.end()) shine(l, world[b->second].data()); else dark.push_back(&l); }
    // what hangs on another part: that part's own bones
    for (size_t k = 1; k < out.items.size() && (!waiting.empty() || !dark.empty()); k++) {
        std::vector<raw::Bone> bones; try { rpf9::Entry g; const auto r = resource(out.items[k].path, g); bones = raw::Bones(r, root(r, g)); } catch (std::exception&) { continue; }
        std::vector<std::array<float, 16>> w(bones.size()); float base[16] = {}; base[15] = 1; for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) base[c * 4 + r] = out.items[k].m[r * 4 + c];
        for (size_t i = 0; i < bones.size(); i++) Times(bones[i].local, bones[i].parent >= 0 && bones[i].parent < (int)i ? w[bones[i].parent].data() : base, w[i].data());
        for (size_t q = 0; q < waiting.size();) { size_t i = 0; while (i < bones.size() && bones[i].hash != waiting[q].first && rpf9::Joaat(bones[i].name) != waiting[q].first) i++; if (i == bones.size()) { q++; continue; } place(w[i].data(), waiting[q].second.m); out.items.push_back(std::move(waiting[q].second)); waiting.erase(waiting.begin() + q); }
        for (size_t q = 0; q < dark.size();) { size_t i = 0; while (i < bones.size() && bones[i].hash != dark[q]->bone && rpf9::Joaat(bones[i].name) != dark[q]->bone) i++; if (i == bones.size()) { q++; continue; } shine(*dark[q], w[i].data()); dark.erase(dark.begin() + q); }
    }
    // What is written on the boards of its sign meshes: [[board, [text, font, size, spacing, x, y, box, line spacing, colour, left, wrap, from the top]]]
    std::map<uint32_t, uint32_t> ink; std::map<uint32_t, std::pair<const Writing*, uint32_t>> written;
    for (uint32_t n : parts) if (auto p = lib.parts.find(n); p != lib.parts.end()) for (uint32_t x : p->second.effects) if (auto e = lib.effects.find(x); e != lib.effects.end()) { for (auto& w : e->second.writings) written[w.board] = {&w, n}; for (auto& [b, c] : e->second.inks) ink[b] = c; }
    std::string sign; for (auto& [board, w] : written) {
        const Writing& q = *w.first; std::string t = q.before + q.text; uint32_t lot = (2166136261u ^ w.second) * 16777619u + q.digits; for (int i = 0; i < q.digits; i++) { lot = lot * 1664525u + 1013904223u; t += char('0' + (lot >> 8) % 10); } t += q.after; if (t.empty()) continue;      // (the same number on every board of one kind)
        char b[200]; snprintf(b, sizeof b, ", %u, %g, %g, %g, %g, 1, 1, %u, %s, false, true]]", q.font, q.size, q.spacing, q.x, q.y, ink.count(board) ? ink[board] : q.colour, q.left ? "true" : "false"); sign += (sign.empty() ? "[[" : ", [") + std::to_string(board) + ", [" + json::Quote(t) + b;
    }
    if (!sign.empty()) for (auto& i : out.items) if (i.slot == 0x31168094 || i.path.find("_sign_") != std::string::npos) i.sign = sign + "]";
    for (auto& [bone, i] : waiting) { char t[40]; snprintf(t, sizeof t, "no bone %08x for ", bone); out.notes.push_back(t + i.path.substr(i.path.rfind('/') + 1)); }
    // torn: a part that only takes away (a door, the grille) names the bone alone: what hangs on it, mirror and lamps, is taken to go with it. Inferred: parts
    // that bring something in its place name every bone that goes
    for (size_t i = 0; i < own.size() && !torn.empty(); i++) for (int q = own[i].parent; q >= 0 && q < (int)own.size(); q = own[q].parent) if (torn.count(rpf9::Joaat(own[q].name))) { gone.insert(rpf9::Joaat(own[i].name)); break; }
    for (size_t i = 0; i < own.size(); i++) if (gone.count(rpf9::Joaat(own[i].name)) || gone.count(own[i].hash)) out.items[0].without.push_back((uint16_t)i);

    // The wheels: on the far model's wheel bones and as large as its wheels are, changed by what the look says. How large the brake discs and
    // calipers of a car are is in none of the files read so far, so they are left out (motorbikes have theirs in their own model)
    struct Size { float lo[3], hi[3]; }; std::map<size_t, Size> sizes;
    for (auto& [b, lo, hi] : raw::BoneBoxes(low, lowAt, world)) if (!out.bones[b].name.compare(0, 6, "wheel_")) { Size s; memcpy(s.lo, lo.data(), 12); memcpy(s.hi, hi.data(), 12); sizes[b] = s; }
    if (wheel.count(SLOT_DISCS) || wheel.count(SLOT_CALIPERS)) out.notes.push_back("Brake discs and calipers are not drawn: their size is not known");
    std::map<std::string, float> wide; auto Wide = [&](const std::string& path, float none) {
        if (path.empty()) return none; auto [it, fresh] = wide.try_emplace(path, none); if (!fresh) return it->second;
        try { rpf9::Entry g; const auto r = resource(path, g); float lo = 1e9f, hi = -1e9f; std::array<float, 16> one; memcpy(one.data(), still, 64); for (auto& [b, l, h] : raw::BoneBoxes(r, root(r, g), std::vector<std::array<float, 16>>(64, one))) lo = std::min(lo, l[0]), hi = std::max(hi, h[0]); if (hi > lo) it->second = hi - lo; } catch (std::exception&) {}
        return it->second;
    };
    std::vector<const Wheels*> changes; for (uint32_t n : parts) if (auto p = lib.parts.find(n); p != lib.parts.end()) for (uint32_t x : p->second.effects) if (auto e = lib.effects.find(x); e != lib.effects.end()) for (auto& w : e->second.wheels) changes.push_back(&w);
    std::stable_sort(changes.begin(), changes.end(), [](auto* x, auto* y) { return x->add != y->add ? !x->add : (x->axle == 0xEF63F093) > (y->axle == 0xEF63F093); });
    std::map<uint32_t, std::vector<const Seat*>> seats; for (uint32_t n : parts) if (auto p = lib.parts.find(n); p != lib.parts.end()) for (uint32_t x : p->second.effects) if (auto e = lib.effects.find(x); e != lib.effects.end()) for (auto& s : e->second.seats) seats[p->second.slot].push_back(&s);
    const bool rims = wheel.count(SLOT_RIMS) || wheel.count(SLOT_RIMS_REAR);
    if (rims) for (auto& [b, s] : sizes) {
        const std::string& n = out.bones[b].name; if (n.size() < 8 || gone.count(rpf9::Joaat(n))) continue; const bool rear = n[7] != 'f', right = n[6] == 'r';
        const uint32_t axle = n[7] == 'f' ? 0x49129242 : n[7] == 'm' ? 0x6D54E66C : 0xED62EA69;
        float radius = (s.hi[2] - s.lo[2]) / 2, wider = 0, spacing = 0, share = v.rim[rear] > 0 ? v.rim[rear] / radius : 0.5f / 0.789f;
        for (auto* w : changes) if (w->axle == 0xEF63F093 || w->axle == axle) {
            auto set = [&](float& to, float x) { if (x) to = w->add ? to + x : x; }; set(radius, w->radius); set(wider, w->width); set(share, w->rim); set(spacing, w->spacing);
        }
        float tyre = 0.546f;                                                   // how wide the tyre's model is: that is as wide as the far model's wheel
        { auto w = wheel.find(rear ? SLOT_TYRES_REAR : SLOT_TYRES); if (w == wheel.end()) w = wheel.find(SLOT_TYRES); if (w != wheel.end()) tyre = Wide(lib.Near(lib.components.at(w->second).model), tyre); }
        for (auto [front, back] : {std::pair<uint32_t, uint32_t>{SLOT_RIMS, SLOT_RIMS_REAR}, {SLOT_TYRES, SLOT_TYRES_REAR}}) {
            auto w = wheel.find(rear ? back : front); if (w == wheel.end()) w = wheel.find(front); if (w == wheel.end()) w = wheel.find(back); if (w == wheel.end()) continue;
            Item i; i.path = lib.Near(lib.components.at(w->second).model); i.slot = front; i.rear = rear; if (i.path.empty()) continue; i.radius = radius; i.across = (s.hi[0] - s.lo[0]) / tyre; i.wider = wider; i.rim = radius * std::clamp(share, 0.05f, 0.98f);
            // turned as its record says for this bone; the game turns what hangs on the right side by half a turn itself (the records of truck
            // rims only come out alike on both sides that way)
            float t[16]; memcpy(t, still, 64); for (auto* s : seats[w->first]) if (s->bone == rpf9::Joaat(n)) {
                const float *a = s->turn, c = cosf(a[3]), q = sinf(a[3]), d = 1 - c, m = s->mirror ? -1.f : 1.f;
                const float f[9] = {a[0] * a[0] * d + c, a[0] * a[1] * d + a[2] * q, a[0] * a[2] * d - a[1] * q, a[0] * a[1] * d - a[2] * q, a[1] * a[1] * d + c, a[1] * a[2] * d + a[0] * q, a[0] * a[2] * d + a[1] * q, a[1] * a[2] * d - a[0] * q, a[2] * a[2] * d + c};
                for (int r = 0; r < 3; r++) for (int k = 0; k < 3; k++) t[r * 4 + k] = f[r * 3 + k] * (k ? 1 : m); break;
            }
            if (right) for (int r = 0; r < 3; r++) t[r * 4] *= -1, t[r * 4 + 1] *= -1;
            t[12] = right ? spacing : -spacing; Times(t, world[b].data(), t); place(t, i.m); out.items.push_back(std::move(i));
        }
    } else if (!sizes.empty() && body != far_->second) {                       // no rims of their own: the far model's wheels
        Item i; i.path = far_->second; i.slot = SLOT_RIMS; place(still, i.m); for (size_t b = 0; b < out.bones.size(); b++) if (!sizes.count(b) || gone.count(rpf9::Joaat(out.bones[b].name))) i.without.push_back((uint16_t)b); if (i.without.size() < out.bones.size()) out.items.push_back(std::move(i));      // (a car taken apart has none)
    }
    if (rims && body == far_->second) { for (auto& s : sizes) out.items[0].without.push_back((uint16_t)s.first); std::sort(out.items[0].without.begin(), out.items[0].without.end()); }
    return out;
}

int Check(const world_index::Paths& paths, const std::wstring& to) {
    auto meshes = std::make_shared<NativeMeshes>(paths); std::atomic<int> steps[2] = {}; std::shared_ptr<Library> lib; FILE* f = _wfopen(to.c_str(), L"wb"); if (!f) return 2;
    try { lib = Load(meshes->files(), paths, steps); } catch (std::exception& e) { fprintf(f, "%s\n", e.what()); fclose(f); return 3; }
    std::vector<std::string> said(lib->vehicles.size()); std::atomic<size_t> next{0}; std::vector<std::thread> t;
    for (int w = 0; w < 10; w++) t.emplace_back([&] { for (size_t n; (n = next++) < said.size();) {
        const Vehicle& v = lib->vehicles[n]; const auto& parts = v.presets.empty() ? std::vector<uint32_t>() : lib->presets[v.presets[0]].parts; std::string& o = said[n]; char b[200];
        try {
            const Built x = Assemble(*meshes, *lib, v, parts); int wheels = 0; size_t tris = 0; std::map<std::string, size_t> shaders; for (auto& i : x.items) wheels += i.slot == SLOT_RIMS;
            for (auto& i : x.items) try { NativeMeshes::Want q; q.path = i.path; q.detail = q.vehicle = true; q.without = i.without; q.wheel[0] = i.rim; q.wheel[1] = i.radius; q.wheel[2] = i.across; q.wheel[3] = i.wider; const Reply r = meshes->Mesh(q); for (auto& p : r.head["parts"].arr) { const size_t k = (size_t)p["triangles"].i64(); tris += k; shaders[p["shader"].str()] += k; } } catch (std::exception& e) { o += "\t! " + i.path.substr(i.path.rfind('/') + 1) + ": " + e.what(); }
            snprintf(b, sizeof b, "%s/%s\tlooks %d\tmods %d\tpieces %d\twheels %d\ttris %d\tkit %d", v.kind.c_str(), v.name.c_str(), (int)v.presets.size(), (int)v.mods.size(), (int)x.items.size(), wheels, (int)tris, (int)lib->kits.count(rpf9::NameHash(v.name))); o = b + o;
            for (auto& s : x.notes) o += "\t? " + s; for (auto& [s, k] : shaders) o += "\t" + s + "=" + std::to_string(k);
        } catch (std::exception& e) { o = v.kind + "/" + v.name + "\t! " + e.what(); }
    } });
    for (auto& x : t) x.join(); for (auto& s : said) fprintf(f, "%s\n", s.c_str()); fclose(f); return 0;
}

// ------------------------------------------------------------ its glass
std::array<uint32_t, 16> Tints(const Library& lib, const std::vector<uint32_t>& chosen) {
    std::array<uint32_t, 16> out{}; std::unordered_map<uint32_t, const Region*> regions; std::unordered_map<uint32_t, uint32_t> tints; std::vector<const Link*> links;
    for (uint32_t n : lib.Whole(chosen)) if (auto p = lib.parts.find(n); p != lib.parts.end()) for (uint32_t x : p->second.effects) if (auto e = lib.effects.find(x); e != lib.effects.end()) {
        for (auto& r : e->second.regions) regions[r.name] = &r; for (auto& l : e->second.links) links.push_back(&l);
        for (auto& [key, tint] : e->second.tints) if (auto c = lib.tints.find(tint); c != lib.tints.end()) tints[key] = c->second;
    }
    std::stable_sort(links.begin(), links.end(), [&](const Link* a, const Link* b) { auto d = [&](const Link* l) { auto r = regions.find(l->region); return r == regions.end() ? 0 : r->second->depth; }; return d(a) != d(b) ? d(a) < d(b) : a->order < b->order; });
    for (const Link* l : links) if (auto r = regions.find(l->region); r != regions.end()) if (auto c = tints.find(l->finish); c != tints.end()) for (uint8_t z : r->second->numbers) if (z < 15) out[z] = c->second;
    return out;
}

std::vector<Sticker> Stickers(const Library& lib, const std::vector<uint32_t>& chosen) {
    std::vector<Sticker> out;
    for (uint32_t n : lib.Whole(chosen)) if (auto p = lib.parts.find(n); p != lib.parts.end()) for (uint32_t x : p->second.effects) if (auto e = lib.effects.find(x); e != lib.effects.end())
        for (auto& s : e->second.stickers) { auto q = lib.places.find({s.collection, s.name}); auto a = lib.arts.find(s.art); if (q != lib.places.end() && a != lib.arts.end()) out.push_back({&q->second, &a->second}); }
    return out;
}

std::vector<uint64_t> Adverts(const Library& lib, const std::vector<uint32_t>& chosen, float (&change)[2]) {
    std::vector<uint64_t> out; for (uint32_t n : lib.Whole(chosen)) if (auto p = lib.parts.find(n); p != lib.parts.end()) for (uint32_t x : p->second.effects) if (auto e = lib.effects.find(x); e != lib.effects.end() && !e->second.adverts.empty()) out = e->second.adverts, memcpy(change, e->second.change, sizeof change);
    return out;
}
void TyrePictures(const Library& lib, const std::vector<uint32_t>& chosen, std::array<uint64_t, 3> (&out)[2][2]) {
    static const uint32_t SLOTS[2][2] = {{0x892F1B11, 0x17937B6A}, {0xFB87B9B9, 0xE8CB93ED}};      // "Tyre tread Swap", "Tyre wall Swap", the same with "rear"
    for (uint32_t n : lib.Whole(chosen)) if (auto p = lib.parts.find(n); p != lib.parts.end()) for (int r = 0; r < 2; r++) for (int w = 0; w < 2; w++) if (p->second.slot == SLOTS[r][w])
        for (uint32_t x : p->second.effects) if (auto e = lib.effects.find(x); e != lib.effects.end() && e->second.tyre[0]) out[r][w] = e->second.tyre;
    for (int w = 0; w < 2; w++) if (!out[1][w][0]) out[1][w] = out[0][w];
}
bool DirtOf(const Library& lib, const std::vector<uint32_t>& chosen, Dirt& out) {
    bool said = false; for (uint32_t n : lib.Whole(chosen)) if (auto p = lib.parts.find(n); p != lib.parts.end()) for (uint32_t x : p->second.effects) if (auto e = lib.effects.find(x); e != lib.effects.end() && e->second.dirty) out = e->second.dirt, said = true;
    return said;
}
// Each kind of dirt comes in between two values (...ModulateStart, ..End), soon or late (..FrontLoad). Of tiles that vary a little by vehicle, the middle
std::vector<float> DirtRows(const Library& lib, const Dirt& d, float tiles) {
    const DirtRules& q = lib.dirtRules; auto N = [&](const std::string& n) { return q(n.c_str()); };
    auto comes = [&](const std::string& k, float x) { const float a = N(k + "ModulateStart"), b = N(k + "ModulateEnd"), f = q.n.count(k + "FrontLoad") ? N(k + "FrontLoad") : 1; return b > a ? powf(std::clamp((x - a) / (b - a), 0.0f, 1.0f), f) : 0.0f; };
    auto tile = [&](const std::string& k) { return (N("min" + k + "Tile") + N("max" + k + "Tile")) / 2; };
    float c[3]; for (int k = 0; k < 3; k++) c[k] = Linear(d.coloured ? (d.colour >> 8 * k & 255) / 255.0f : q.colour[k]);
    return {comes("light", d.dirt), comes("medium", d.dirt), comes("heavy", d.dirt), comes("mudBody", d.mud),
        N("baseMax") * comes("base", d.dirt), d.wet, d.wetLine, comes("mudWheel", d.mud),
        comes("rainVert", d.rain), comes("rainTop", d.rain), comes("rainSpot", d.rain), d.dirt > 0 || d.mud > 0 ? 1.0f : 0.0f,
        N("lightStart"), N("lightEnd"), N("mediumStart"), N("mediumEnd"), N("heavyStart"), N("heavyEnd"), N("mudBodyStart"), N("mudBodyEnd"),
        N("mudWheelStart"), N("mudWheelEnd"), N("mudBodyWetness"), N("mudWheelWetness"), N("lightMax"), N("lightPower"), N("mediumMax"), N("mediumPower"),
        N("heavyMax"), N("heavyPower"), N("mudBodyMax"), N("mudBodyPower"), N("mudWheelMax"), N("mudWheelPower"), tile("General"), tile("Rain"), c[0], c[1], c[2], N("dirtWetnessTintMod"),
        tile("Detail"), N("wheelDetailTile"), N("detailMapIndex"), N("wheelDetailMapIndex"), N("detailMapRoughnessVariation"), N("detailMapIntensity"), N("detailMapStart"), N("detailMapEnd"),
        N("detailMapWheelStart"), N("detailMapWheelEnd"), N("mudBodyDetailMapTiling"), N("mudWheelDetailMapTiling"), N("mudBodyDetailMapIndex"), N("mudWheelDetailMapIndex"), N("mudBodyDetailMapIntensity"), N("mudWheelDetailMapIntensity"),
        N("mudBodyDetailMapStart"), N("mudBodyDetailMapEnd"), N("mudWheelDetailMapStart"), N("mudWheelDetailMapEnd"), N("mudBodyEraseNormalStart"), N("mudBodyEraseNormalEnd"), N("mudWheelEraseNormalStart"), N("mudWheelEraseNormalEnd"),
        N("roughnessLow"), N("roughnessHigh"), N("roughnessWetLow"), N("roughnessWetHigh"), N("metallicLow"), N("metallicHigh"), N("dirtMetallicStart"), N("dirtMetallicEnd"),
        N("dirtRoughnessStart"), N("dirtRoughnessEnd"), N("dirtAlbedoStart"), N("dirtAlbedoEnd"), N("dirtClearCoatDampening"), N("dirtClearCoatRoughDampening"), N("glassDirtMuting"), N("glassDirtTranslucency"),
        N("dirtGlassRoughnessStart"), N("dirtGlassRoughnessEnd"), N("glassDirtStart"), N("glassDirtEnd"), N("glassDirtIntensityMultiplier"), N("glassDirtInteriorAlbedoCurve"), N("glassDirtAlbedoCurve"), N("glassDirtSharpenCutoff"),
        N("glassDirtSharpenTop"), N("glassDirtSharpenBottom"), N("glassDirtDetailIntensity"), N("dirtWheelIntensityStart"), N("dirtWheelIntensityEnd"), N("dirtMasterIntensityStart"), N("dirtMasterIntensityEnd"), tiles,
        N("alphaDirtIntensityMultiplier"), N("alphaDirtAlbedoCurve"), N("alphaDirtSharpenCutoff"), N("alphaDirtSharpenTop"), N("alphaDirtSharpenBottom"), N("dirtAlphaRoughnessStart"), N("dirtAlphaRoughnessEnd"), N("glassMudMuting")};
}

Plate NumberPlate(const Library& lib, const std::vector<uint32_t>& chosen) {
    Plate out; uint32_t seed = 2166136261u;
    for (uint32_t n : lib.Whole(chosen)) if (auto p = lib.parts.find(n); p != lib.parts.end()) for (uint32_t x : p->second.effects) if (auto e = lib.effects.find(x); e != lib.effects.end()) {
        seed = (seed ^ x) * 16777619u; if (auto k = lib.plates.find(e->second.plate); k != lib.plates.end()) out.kind = &k->second; if (!e->second.number.empty()) out.text = e->second.number;
    }
    if (!out.kind) return out;
    if (auto s = lib.plateStyles.find(out.kind->style); s != lib.plateStyles.end()) out.style = &s->second;
    if (auto q = lib.platePatterns.find(out.kind->pattern); out.text.empty() && q != lib.platePatterns.end()) for (auto& [a, b] : q->second) { seed = seed * 1664525u + 1013904223u; out.text += char(a + (seed >> 8) % (b - a + 1)); }
    return out;
}

// Two parts can bring one: the vehicle's own paint job, and one over it
bool Liveries(const Library& lib, const std::vector<uint32_t>& chosen, Worn& w) {
    for (uint32_t n : lib.Whole(chosen)) if (auto p = lib.parts.find(n); p != lib.parts.end()) for (uint32_t x : p->second.effects) if (auto e = lib.effects.find(x); e != lib.effects.end())
        for (auto& s : e->second.liveries) { auto q = lib.places.find({s.collection, s.name}); auto l = lib.liveries.find(s.art); if (q != lib.places.end() && l != lib.liveries.end()) { const int k = p->second.slot == 0x46268FEE; w.livery[k] = &l->second; w.at[k] = &q->second; } }
    return w.livery[0] || w.livery[1];
}

// ------------------------------------------------------------ its materials
static float Srgb(float v) { v = std::clamp(v, 0.0f, 1.0f); return v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1 / 2.4f) - 0.055f; }
static float Linear(float v) { return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); }
std::vector<float> Materials(const Library& lib, const Vehicle& v, const std::vector<uint32_t>& chosen, const float* own, float* main, const Worn* livery, const Dirt* dirt, int state) {
    const std::vector<uint32_t> parts = lib.Whole(chosen);
    auto it = lib.kits.find(rpf9::NameHash(v.name)); static const Kit none; const Kit& kit = it == lib.kits.end() ? none : it->second;
    struct Mat { uint64_t colour = 0, coat = DEFAULT, surface = 0, shine = 0; uint32_t finish = 0, worn = 0; }; Mat t[256];
    for (size_t i = 0; i < 256; i++) { if (!kit.rows.empty()) { const Row& r = kit.rows[std::min(i, kit.rows.size() - 1)]; t[i].colour = r.colour; t[i].coat = r.coat; } if (!kit.under.empty()) { const Under& u = kit.under[std::min(i, kit.under.size() - 1)]; t[i].surface = u.surface; t[i].shine = u.shine; } }
    std::unordered_map<uint32_t, const Region*> regions; std::unordered_map<uint32_t, std::vector<const Finish*>> finishes; std::vector<const Link*> links;
    for (uint32_t n : parts) if (auto p = lib.parts.find(n); p != lib.parts.end()) for (uint32_t x : p->second.effects) if (auto e = lib.effects.find(x); e != lib.effects.end()) {
        for (auto& r : e->second.regions) regions[r.name] = &r; for (auto& f : e->second.finishes) finishes[f.key].push_back(&f); for (auto& l : e->second.links) links.push_back(&l);
    }
    // the smaller area wins over the one around it, then the later link
    std::stable_sort(links.begin(), links.end(), [&](const Link* a, const Link* b) { auto d = [&](const Link* l) { auto r = regions.find(l->region); return r == regions.end() ? 0 : r->second->depth; }; return d(a) != d(b) ? d(a) < d(b) : a->order < b->order; });
    for (const Link* l : links) {
        auto r = regions.find(l->region); auto f = finishes.find(l->finish); if (r == regions.end() || f == finishes.end()) continue;
        uint64_t colour = 0, coat = 0, surface = 0; uint32_t kind = 0; int worn = -1; for (auto* x : f->second) { if (x->worn >= 0) worn = x->worn; if (x->kind) kind = x->kind; if (x->colour) colour = x->colour; if (x->coat) coat = x->coat; if (x->surface) surface = x->surface; }
        for (auto* x : f->second) for (auto& o : x->others) if (kind && o.first == kind && o.second) colour = o.second;
        for (uint8_t n : r->second->numbers) { Mat& q = t[n]; if (l->sets & 1 && colour) q.colour = colour, q.finish = l->finish; if (l->sets & 4 && coat) q.coat = coat; if (l->sets & 8 && surface && surface != DEFAULT) q.surface = surface; if (l->sets & 16 && worn >= 0) q.worn = worn; }
    }
    if (state >= 0) for (Mat& q : t) q.worn = state;
    std::vector<float> out; out.reserve(256 * 40);
    for (auto& q : t) { std::vector<float> r; try { r = lib.paints.Row(q.colour, q.coat, q.surface, q.shine, q.worn); } catch (std::exception&) {} r.resize(40); out.insert(out.end(), r.begin(), r.end()); }
    if (main) for (int k = 0; k < 3; k++) main[k] = out[0] < 0 ? 0.5f : Srgb(out[k]);
    if (own && t[0].finish) for (int i = 0; i < 256; i++) if (t[i].finish == t[0].finish) for (int k = 0; k < 3; k++) out[i * 40 + k] = Linear(own[k]);
    { Dirt d; if (dirt) d = *dirt; else DirtOf(lib, chosen, d); const auto r = DirtRows(lib, d, kit.tiles); out.insert(out.end(), r.begin(), r.end()); }      // rows 2560 to 2585
    if (livery) {
        for (const Livery* l : livery->livery) for (int q = 0; q < 32; q++) for (int c = 0; c < 3; c++) { std::vector<float> r; if (l) try { const auto& x = l->paints[q][c]; r = lib.paints.Row(x.colour, x.coat, x.surface, 0, t[0].worn); } catch (std::exception&) {} r.resize(16); out.insert(out.end(), r.begin(), r.end()); }
    }
    out.resize((out.size() + 39) / 40 * 40); return out;
}
}
