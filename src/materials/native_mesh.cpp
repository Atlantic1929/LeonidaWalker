// The game's models: a file opened, its parts made (part_maker.cpp), described and packed
#include "native_mesh.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <list>
#include <mutex>

#include "cloth.h"
#include "part_maker.h"
#include "raw_models.h"
#include "ttpf.h"
#include "wind.h"

namespace fs = std::filesystem;
using namespace hash;
constexpr const char* SAME_TEXTURES = "textures/#fab49ff13d01e721";

static bool EndsWith(const std::string& s, const char* e) { const size_t n = strlen(e); return s.size() >= n && !s.compare(s.size() - n, n, e); }

struct Member { std::shared_ptr<const Resource> r; int version = -1; };
static std::vector<size_t> Drawables(const Member& m) {
    const Resource& r = *m.r; std::vector<size_t> o;
    if (m.version == 2) o.push_back(0);
    else if (m.version == 3) { const size_t d = r.deref(0x18); if (d != None) o.push_back(d); }
    else if (m.version == 4) { for (size_t d : r.array(0x30)) if (d != None) o.push_back(d); }
    else throw std::runtime_error("not a model");
    return o;
}

struct NativeMeshes::Impl {
    explicit Impl(const world_index::Paths& p) : special(files, p) { files.Open(p.game, p.toc); }
    rpf9::Archives files; cloth::Files cloths; special::Special special; std::mutex plantsM; PlantPaths plants;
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

    // The near model of a *_batchlod whose colour texture the game does not ship, if the near one's are there; else empty
    std::string InsteadOf(const std::string& path) {
        if (!EndsWith(path, "_batchlod")) return "";
        auto colours = [&](const std::string& p, bool& all) {
            const Member m = Get(p); int n = 0; all = true;
            auto ds = Drawables(m); if (ds.empty()) return 0;
            auto levels = DrawableLevels(*m.r, ds[0]);
            for (auto& g : levels[0]) { Shader s(*m.r, ds[0], g.model, g.index); for (uint32_t k : {DIFFUSE, PAINT_BASE}) { auto it = s.tex.find(k); if (it != s.tex.end()) { n++; all = all && InAtlases(it->second); } } }
            return n;
        };
        bool all; colours(path, all); if (all) return "";
        const std::string nearer = path.substr(0, path.size() - 9);
        return colours(nearer, all) && all ? nearer : "";
    }

    Reply Mesh(const Want& w);
};

// x_imposter: the file holds blank unit cards; the game draws one card a plant, turned to the camera, with the pictures of its table on
// it. Here: that card, its corners in the texture coordinates
// A rim has radius 0.5 in its model, a tyre one that fits it; both hang on the same bones (rim, side of the tyre, tread; outer and inner edge).
// The game sets those for the wheel's size and the corners follow by their weights. So here: everything grows with the rim, the tread with
// the whole wheel, and the inner edge moves where a look makes the wheel wider
static void Wheel(Geometry& g, const std::vector<raw::Bone>& bones, const float* size) {
    std::vector<uint16_t> j; std::vector<uint8_t> w; g.Skin(bones.size(), j, w); if (j.empty()) return;
    float outer = 0; for (size_t i = 0; i < g.size(); i++) outer = std::max(outer, hypotf(g.pos[i * 3 + 1], g.pos[i * 3 + 2]));
    const float rim = size[0] / 0.5f, tread = size[1] / std::max(outer, 0.01f), across = size[2]; Stream* ns = const_cast<Stream*>(g.get(NORMAL)); if (ns && ns->k < 3) ns = nullptr;
    for (size_t i = 0; i < g.size(); i++) {
        float* p = &g.pos[i * 3]; float grow = 0, move = 0, sum = 0;
        for (int k = 0; k < 8; k++) if (const float a = w[i * 8 + k]) { const std::string& n = bones[j[i * 8 + k]].name; grow += a * (!n.compare(0, 6, "tread_") ? tread : rim); if (n.find("inside") != std::string::npos) move += a * size[3]; sum += a; }
        if (!(sum > 0)) continue; grow /= sum; p[0] = p[0] * across + move / sum; p[1] *= grow; p[2] *= grow;
        if (ns) { float* q = &ns->v[i * ns->k]; const float x = q[0] / std::max(across, 0.01f), y = q[1] / std::max(grow, 0.01f), z = q[2] / std::max(grow, 0.01f), l = sqrtf(x * x + y * y + z * z); if (l > 1e-9f) q[0] = x / l, q[1] = y / l, q[2] = z / l; }
    }
}

static Reply Card(const special::Plant& p) {
    Reply out; out.ok = true; const float c[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}, up[3] = {0, -1, 0}; const uint32_t idx[] = {0, 1, 2, 2, 3, 0};
    for (auto& k : c) { const float v[3] = {(float)((double)p.x + (double)p.r * k[0]), p.y, (float)((double)p.z + (double)p.r * k[1])}; Put(out.bin, v, 3); }
    for (int i = 0; i < 4; i++) Put(out.bin, up, 3); Put(out.bin, &c[0][0], 8); Put(out.bin, idx, 6);
    Part part; part.set("vertices", Num(4)); part.set("triangles", Num(2)); part.set("uv", Yes(true)); part.set("imposter", Yes(true)); part.set("diffuse", Hex(p.tex[0]));
    part.set("normals", Hexes({p.tex[1]})); part.set("mats", Hexes({p.tex[2]})); Vals m = {p.x, p.y, p.z, p.r, (double)p.axis}; m.resize(16); part.set("material", Nums(m)); part.set("bytes", Num((double)out.bin.size()));
    json::Value parts = Arr(); parts.arr.push_back(std::move(part.v)); Part head; head.set("parts", std::move(parts)); head.set("lod", Num(0)); out.head = std::move(head.v); return out;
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
    json::Value sign; PartMaker::Extra extra; if (!ask.sign.empty()) { sign = json::Parse(ask.sign); extra.set = sign.i32(); } extra.vehicle = ask.vehicle; int hidden = 0; size_t boards = 0;
    if (std::string other = InsteadOf(path); !other.empty()) path = other;
    const Member m = Get(path); const Resource& r = *m.r;
    Reply out; out.ok = true; Part head; json::Value parts = Arr();
    const auto ds = Drawables(m); int level = -1;
    if (!ds.empty()) {
        const size_t drawable = ds[which >= 0 && which < (int)ds.size() ? which : 0];
        auto levels = DrawableLevels(r, drawable); std::map<uint64_t, Palette> palettes;
        std::vector<char> still;                // blades are in the model twice, as they stand and blurred: the bones of the one not wanted
        if (ask.vehicle) { const auto b = raw::Bones(r, drawable); std::vector<char> x(b.size()); bool any = false; for (size_t i = 0; i < b.size(); i++) { std::string n = b[i].name; for (char& c : n) c = (char)tolower(c); any |= n.find("_fast") != std::string::npos; x[i] = ask.turning ? n.find("slow_") == 0 || n.find("_slow") != std::string::npos : n.find("_fast") != std::string::npos; } if (any) still = std::move(x); }
        for (auto& [l, g] : levels) if (level < 0 || abs(l - want) < abs(level - want)) level = l;
        // every level of detail (lod -1), each until the distance the drawable gives for it; texts are only on the first
        const int finest = level; std::vector<int> all{level}; if (want < 0 && ask.sign.empty()) { all.clear(); for (auto& [l, g] : levels) all.push_back(l); }
        json::Value until = Arr(); for (int l = 0; l < 4; l++) until.arr.push_back(Num(r.f32(drawable + 0x70 + 4 * l))); head.set("until", std::move(until));
        for (int now : all) if (level = now; level >= 0) for (auto& ref : levels[level]) {
            if (!(r.u8(ref.model + 0x34) & 1) && !ask.standins) { hidden++; continue; }        // not drawn in the main view
            Shader s(r, drawable, ref.model, ref.index);
            if (std::find(std::begin(MASK_ONLY), std::end(MASK_ONLY), s.hash) != std::end(MASK_ONLY)) continue;      // drawn into a mask, never seen
            if (s.hash == RUNTIME_IMPOSTER) continue;                                // its pictures are made while playing
            auto about = [&](Part& p) { if (!ask.detail) return; char b[16]; snprintf(b, sizeof b, "%08x", s.hash); p.set("shader", Text(b)); p.set("mask", Num(r.u8(ref.model + 0x34))); };
            Part part;
            if (const bool board = ask.vehicle && s.hash == VEHICLE_SIGNS; board || s.hash == SIGNS_SHADER) {                                             // nothing but its text shows: the n-th board has the n-th
                const json::Value* say = nullptr; const int which_ = board ? (int)lround(s.one(SIGN_BOARD, 0)) : 0;
                if (board) { for (auto& q : sign.arr) if (q[0].i32() == which_) say = &q[1]; } else if (++boards <= sign.arr.size()) say = &sign.arr[boards - 1];
                if (!say) continue; const json::Value& text = *say; Geometry g(r, ref.geometry); const Stream *uv = Wide(g.get(UV0), 2), *ns = Wide(g.get(NORMAL), 3); if (!uv) continue;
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
            if (ask.wheel[0] > 0) Wheel(g, raw::Bones(r, drawable), ask.wheel);
            if (!ask.without.empty() || !still.empty()) if (const Stream* b = g.get(BONES)) {
                const size_t k = b->k; std::vector<uint32_t> kept; auto gone = [&](uint32_t v) { const uint16_t q = (uint16_t)b->v[v * k]; return std::binary_search(ask.without.begin(), ask.without.end(), q) || (q < still.size() && still[q]); };
                for (size_t t = 0; t + 2 < g.idx.size(); t += 3) if (!gone(g.idx[t])) kept.insert(kept.end(), &g.idx[t], &g.idx[t] + 3); if (kept.empty()) continue; g.idx = std::move(kept);
            }
            const size_t start = out.bin.size();
            if (!PartMaker(g, s, path, extra, drawable, palettes, special, part, out.bin).Make()) { out.bin.resize(start); continue; }
            about(part); part.set("level", Num(now)); if (card) part.set("noshadow", Yes(true));
            part.set("bytes", Num((double)(out.bin.size() - start))); parts.arr.push_back(std::move(part.v));
        }
    }
    if (!ds.empty() && level >= 0) {
        json::Value l = Arr(); for (auto& [k, g] : DrawableLevels(r, ds[which >= 0 && which < (int)ds.size() ? which : 0])) l.arr.push_back(Num(k)); head.set("lods", std::move(l));
        if (ask.detail) {
            json::Value names = Arr(); head.set("hidden", Num(hidden)); head.set("boards", Num((double)boards));
            if (m.version == 4) { const size_t h = r.deref(0x20); const auto items = r.array(0x30); for (size_t i = 0; i < items.size(); i++) if (items[i] != None) { char b[16] = ""; if (h != None) snprintf(b, sizeof b, "%08x", r.u32(h + 4 * i)); names.arr.push_back(Text(b)); } } else names.arr.push_back(Text(""));
            head.set("drawables", std::move(names));
        }
    }
    if (std::any_of(parts.arr.begin(), parts.arr.end(), [](const json::Value& p) { return p.find("sway") != nullptr; }))      // how the plant bends, after everything else
        if (const auto bones = Wind::Bones(files, path.substr(path.rfind('/') + 1)); !bones.empty()) { Put(out.bin, bones.data(), bones.size()); head.set("bones", Num((double)bones.size())); }
    if (std::any_of(parts.arr.begin(), parts.arr.end(), [](const json::Value& p) { return p.find("hangs") != nullptr; })) out.cloth = cloths.Read(files, path);
    head.set("parts", std::move(parts)); head.set("lod", Num(level));
    out.head = std::move(head.v); return out;
}

NativeMeshes::NativeMeshes(const world_index::Paths& paths) : i_(std::make_unique<Impl>(paths)) {}
void NativeMeshes::Plants(PlantPaths p) { std::lock_guard<std::mutex> l(i_->plantsM); i_->plants = std::move(p); }
special::Special& NativeMeshes::special() { return i_->special; }
rpf9::Archives& NativeMeshes::files() { return i_->files; }
NativeMeshes::~NativeMeshes() = default;
Reply NativeMeshes::Mesh(const Want& w) { return i_->Mesh(w); }
bool NativeMeshes::Box(const std::string& path, float* lo, float* hi) {
    const Member m = i_->Get(path); const auto ds = Drawables(m); if (ds.empty()) return false;
    bool any = false;
    auto levels = DrawableLevels(*m.r, ds[0]);
    for (auto& ref : levels[0]) {
        const Geometry g(*m.r, ref.geometry);
        for (size_t i = 0; i < g.pos.size(); i++) { const int a = (int)(i % 3); const bool first = !any && i < 3; lo[a] = first ? g.pos[i] : std::min(lo[a], g.pos[i]); hi[a] = first ? g.pos[i] : std::max(hi[a], g.pos[i]); }
        any |= !g.pos.empty();
    }
    return any;
}

static std::wstring g_toc;
void NativeMeshes::TocDir(const std::wstring& folder) { g_toc = folder; }
std::wstring NativeMeshes::TocDir() {
    if (!g_toc.empty()) return g_toc;
    if (const wchar_t* t = _wgetenv(L"RPF9_TOC_DIR")) return t;
    const wchar_t* home = _wgetenv(L"USERPROFILE"); return (fs::path(home ? home : L".") / L".cache" / L"openvi" / L"toc").wstring();
}
