// The game's models: a file opened, its parts made (part_maker.cpp), described and packed
#include "native_mesh.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <list>
#include <mutex>

#include "part_maker.h"
#include "ttpf.h"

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
    json::Value sign; PartMaker::Extra extra; if (!ask.sign.empty()) { sign = json::Parse(ask.sign); extra.set = sign.i32(); } int hidden = 0; size_t boards = 0;
    if (std::string other = InsteadOf(path); !other.empty()) path = other;
    const Member m = Get(path); const Resource& r = *m.r;
    Reply out; out.ok = true; Part head; json::Value parts = Arr();
    const auto ds = Drawables(m); int level = -1;
    if (!ds.empty()) {
        const size_t drawable = ds[which >= 0 && which < (int)ds.size() ? which : 0];
        auto levels = DrawableLevels(r, drawable); std::map<uint64_t, Palette> palettes;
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
