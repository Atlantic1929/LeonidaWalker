#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "service.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>

#include "crypt.h"
#include "raw_models.h"
#include "texdict.h"

namespace fs = std::filesystem;
using J = json::Value; using tree::HexOf; using tree::Commas;
constexpr size_t kText = 400000, kHead = 256 * 1024, kFound = 5000;

static J Num(double v) { J j; j.type = J::Number; j.n = v; return j; }
static J Yes(bool v) { J j; j.type = J::Bool; j.b = v; return j; }
static J Str(std::string v) { J j; j.type = J::String; j.s = std::move(v); return j; }
static J Arr() { J j; j.type = J::Array; return j; }
static J Obj(std::vector<std::pair<std::string, J>> v = {}) { J j; j.type = J::Object; j.obj = std::move(v); return j; }
static std::string Lower(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }
static std::string Last(const std::string& p) { return p.substr(p.rfind('/') + 1); }
static bool IsModel(int v) { return v == 2 || v == 3 || v == 4; }
template <class T> static void Put(std::vector<uint8_t>& b, const std::vector<T>& v) { const size_t at = b.size(); b.resize(at + v.size() * sizeof(T)); if (!v.empty()) memcpy(&b[at], v.data(), v.size() * sizeof(T)); }

Service::Service(std::shared_ptr<NativeMeshes> meshes, const world_index::Paths& paths) : meshes_(std::move(meshes)), paths_(paths), data_(fs::path(paths.names).parent_path().wstring()) {
    for (Queue* q : {&quick_, &slow_}) threads_.emplace_back([this, q] { Loop(*q); });
}
Service::~Service() { { std::lock_guard<std::mutex> l(m_); quit_ = true; } cv_.notify_all(); for (auto& t : threads_) t.join(); }

// What takes a while does not hold up the tree and its previews
static bool Slow(const std::string& c) { for (const char* s : {"shared", "world_water", "world_tiles", "search", "model_find", "model_mesh"}) if (c == s) return true; return false; }

void Service::Ask(const std::string& cmd, const std::string& args, Callback cb, const std::string& tag) {
    { std::lock_guard<std::mutex> l(m_); auto& q = (Slow(cmd) ? slow_ : quick_).jobs; if (!tag.empty()) q.erase(std::remove_if(q.begin(), q.end(), [&](const Job& j) { return j.tag == tag; }), q.end()); q.push_back({cmd, args, tag, std::move(cb)}); }
    cv_.notify_all();
}
void Service::Loop(Queue& q) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);      // the drawing thread comes first
    for (;;) {
        Job j; { std::unique_lock<std::mutex> l(m_); q.now.clear(); cv_.wait(l, [&] { return quit_ || !q.jobs.empty(); }); if (quit_) return; j = std::move(q.jobs.front()); q.jobs.pop_front(); q.now = j.cmd; }
        Reply r; try { r = Answer(j.cmd, json::Parse("{" + j.args + "}")); r.ok = true; } catch (std::exception& e) { r = {}; r.error = e.what(); }
        std::lock_guard<std::mutex> l(m_); done_.emplace_back(std::move(j.cb), std::move(r));
    }
}
void Service::Poll() { std::vector<std::pair<Callback, Reply>> d; { std::lock_guard<std::mutex> l(m_); d.swap(done_); } for (auto& [cb, r] : d) if (cb) cb(r); }
bool Service::busy() const { std::lock_guard<std::mutex> l(m_); return !quick_.jobs.empty() || !slow_.jobs.empty() || !quick_.now.empty() || !slow_.now.empty() || !done_.empty(); }
std::string Service::busyWhat() const { std::lock_guard<std::mutex> l(m_); return !quick_.now.empty() ? quick_.now : slow_.now; }

const rpf9::Names& Service::names() { std::call_once(namesOnce_, [&] { names_ = std::make_unique<rpf9::Names>(paths_.names); }); return *names_; }
const decode::Names& Service::words() { std::call_once(wordsOnce_, [&] { words_ = decode::LoadNames((fs::path(data_) / L"pso_names.json").wstring()); }); return words_; }
const rpf9::Archives::Catalogue& Service::everything() { std::call_once(everythingOnce_, [&] { everything_ = meshes_->files().Everything(names()); }); return everything_; }

Reply Service::Answer(const std::string& cmd, const J& a) {
    std::call_once(refreshOnce_, [&] { meshes_->files().Refresh(); });
    Reply r;
    if (cmd == "roots") r = Roots(); else if (cmd == "ls") r = Children(a); else if (cmd == "preview") r = Preview(a); else if (cmd == "texture") r = Texture(a); else if (cmd == "mesh") r = Mesh(a);
    else if (cmd == "search") r = Search(a); else if (cmd == "model_find") r = Find(a); else if (cmd == "model_mesh") r = Model(a); else if (cmd == "shared") r = Shared(); else if (cmd == "world_water") r = Water(); else if (cmd == "world_tiles") r = Tiles();
    else if (cmd == "open_path") { const std::string p = a["path"].str(); std::string q = p; while (!q.empty() && q.back() == '/') q.pop_back(); r.head = Obj({{"row", Row(Last(q), meshes_->files().Find(p, names()))}}); }
    else if (cmd == "types") { J t = Obj(); for (auto& id : a["nodes"].arr) { std::string s; try { s = Type(Node(id)); } catch (std::exception&) { s = "unreadable"; } t.obj.push_back({std::to_string(id.i64()), Str(s)}); } r.head = Obj({{"types", t}}); }
    else if (cmd == "extract") { const Place p = Node(a["node"]); const Bytes d = Data(a["node"], p); std::ofstream f(fs::u8path(a["out"].str()), std::ios::binary); f.write((const char*)d->data(), (std::streamsize)d->size()); f.close(); if (!f) throw std::runtime_error("could not write the file"); r.head = Obj({{"written", Num((double)d->size())}}); }
    else throw std::runtime_error("unknown question " + cmd);
    r.ok = true; return r;
}

// ============================================================ the tree
J Service::Row(const std::string& label, const Place& p) {
    int id; { std::lock_guard<std::mutex> l(nodesM_); id = (int)nodes_.size(); nodes_.push_back(p); }
    J r = Obj({{"id", Num(id)}, {"label", Str(label)}}); if (!p.member) { r.obj.push_back({"kind", Str("folder")}); return r; }
    r.obj.push_back({"kind", Str(meshes_->files().IsArchive(p.archive, p.e) ? "archive" : "member")}); r.obj.push_back({"size", Num((double)p.e.decoded)}); r.obj.push_back({"version", p.e.version < 0 ? J() : Num(p.e.version)}); return r;
}
Service::Place Service::Node(const J& id) { std::lock_guard<std::mutex> l(nodesM_); const int i = id.i32(-1); if (i < 0 || i >= (int)nodes_.size()) throw std::runtime_error("no such entry"); return nodes_[i]; }
Service::Bytes Service::Data(const J& id, const Place& p) {
    { std::lock_guard<std::mutex> l(nodesM_); if (keptId_ == id.i32() && kept_) return kept_; } if (!p.member) throw std::runtime_error("a folder has no data");
    auto d = std::make_shared<const std::vector<uint8_t>>(meshes_->files().Read(p.archive, p.e)); std::lock_guard<std::mutex> l(nodesM_); keptId_ = id.i32(); kept_ = d; return d;
}
Reply Service::Roots() { Reply r; J rows = Arr(); for (auto& n : meshes_->files().List()) { Place p; p.archive = n; J q = Row(n, p); q.obj.back().second = Str("root"); rows.arr.push_back(std::move(q)); } r.head = Obj({{"rows", rows}, {"game", Str(fs::path(paths_.game).u8string())}}); return r; }
Reply Service::Children(const J& a) { Reply r; J rows = Arr(); for (auto& [label, p] : meshes_->files().Children(Node(a["node"]), names())) rows.arr.push_back(Row(label, p)); r.head = Obj({{"rows", rows}}); return r; }

static std::string TypeOf(const std::vector<uint8_t>& h, int version) {
    auto starts = [&](const char* m, size_t n) { return h.size() >= n && !memcmp(h.data(), m, n); };
    if (version >= 0) {
        if (h.size() >= 20 && !memcmp(&h[16], "0DRP", 4)) return "pres.v" + std::to_string(version);
        switch (version) { case 5: return "texdict"; case 15: case 16: case 17: return "bvh"; case 67: return "clipdict"; case 72: return "ptfx"; case 89: return "script"; } return "res.v" + std::to_string(version);
    }
    static const std::pair<const char*, const char*> magics[] = {{"9FPR", "rpf9"}, {"PSIN", "pso"}, {"PSCH", "pso"}, {"ADAT", "adat"}, {"KB2", "bink2"}, {"RBF0", "rbf"}, {"GFX", "gfx"}, {"DDS ", "dds"}, {"\x89PNG", "png"}, {"OggS", "ogg"}, {"RIFF", "riff"}};
    for (auto& [m, label] : magics) if (starts(m, strlen(m))) return label;
    auto isText = [](const uint8_t* p, size_t n) { size_t k = 0; for (size_t i = 0; i < n; i++) k += (p[i] >= 0x20 && p[i] < 0x7F) || p[i] == 9 || p[i] == 10 || p[i] == 13; return n && k >= 0.95 * n; };
    const size_t bom = starts("\xEF\xBB\xBF", 3) ? 3 : 0; std::string t((const char*)h.data() + bom, h.size() - bom); const size_t first = t.find_first_not_of(" \t\n\r\v\f");
    if (first != std::string::npos && t[first] == '<' && isText((const uint8_t*)t.data(), t.size())) {
        for (size_t i = 0; i < t.size();) { const size_t e = t[i] == '<' && i + 1 < t.size() && (t[i + 1] == '?' || t[i + 1] == '!') ? t.find('>', i) : std::string::npos; if (e != std::string::npos) t.erase(i, e + 1 - i); else i++; }
        for (size_t i = 0; i + 1 < t.size(); i++) if (t[i] == '<' && (isalpha((uint8_t)t[i + 1]) || t[i + 1] == '_')) { size_t e = i + 1; while (e < t.size() && (isalnum((uint8_t)t[e]) || strchr("_.:-", t[e]))) e++; return "xml:" + t.substr(i + 1, e - i - 1); } return "xml";
    }
    if (isText(h.data() + bom, h.size() - bom)) return "text"; if (h.empty()) return "empty"; return "bin:" + tree::RawHex(h.data(), std::min<size_t>(4, h.size()));
}
std::string Service::Type(const Place& p) { if (!p.member) return "folder"; auto& f = meshes_->files(); return f.IsArchive(p.archive, p.e) ? "rpf9" : TypeOf(f.Head(p.archive, p.e), p.e.version); }

Reply Service::Search(const J& a) {
    const auto& all = everything(); const std::string low = Lower(a["text"].str()); J rows = Arr(); std::vector<std::string> heads; for (auto& t : all.tables) heads.push_back(Lower(t.head));
    for (auto& i : all.items) {
        const char* known = i.named ? names().Find(i.hash) : nullptr; std::string label = known ? known : names().Label(i.hash, i.named, i.hash); if (Lower(heads[i.table] + label).find(low) == std::string::npos) continue;
        const Place p = meshes_->files().At(all, i); int id; { std::lock_guard<std::mutex> l(nodesM_); id = (int)nodes_.size(); nodes_.push_back(p); }
        rows.arr.push_back(Obj({{"id", Num(id)}, {"path", Str(all.tables[i.table].head + label)}, {"kind", Str(i.archive ? "archive" : "member")}, {"size", Num((double)i.decoded)}, {"version", i.version < 0 ? J() : Num(i.version)}})); if (rows.arr.size() >= kFound) break;
    }
    Reply r; r.head = Obj({{"rows", rows}, {"total_indexed", Num((double)all.items.size())}}); return r;
}

// ============================================================ one member
Reply Service::Preview(const J& a) {
    const Place p = Node(a["node"]); const Bytes data = Data(a["node"], p); const auto& d = *data; const auto& e = p.e; Reply r; J errors = Obj(), decoded, name, text, textures = Arr(); std::string type; try { type = Type(p); } catch (std::exception&) { type = "unreadable"; }
    std::string info = a["path"].str() + "\nname: " + a["label"].str() + "\ntype: " + type + "\noffset: " + HexOf(e.offset) + "\nstored: " + Commas(e.stored) + " bytes\ndecoded: " + Commas(e.decoded) + " bytes\nencrypted: " + (e.crypt ? "True" : "False");
    if (e.version >= 0) info += "\nresource version: " + std::to_string(e.version) + "\nsystem part: " + Commas(e.system) + " bytes\ngraphics part: " + Commas(e.decoded - e.system) + " bytes"; if (p.named) info += "\nname hash: " + HexOf(_byteswap_uint64(p.hash), "%016llx");
    try {
        tree::V v; if (decode::Decode(d, e.version, e.system, words(), data_, v)) { const std::string t = tree::Text(v, kText); const char* start = "{\n \"name\": \""; if (!t.compare(0, 12, start)) if (const size_t q = t.find('"', 12); q != std::string::npos) name = Str(t.substr(12, q - 12)); decoded = Str(t); }
    } catch (std::exception& x) { errors.obj.push_back({"decoded", Str(x.what())}); }
    { const size_t n = std::min<size_t>(4096, d.size()); size_t k = 0; for (size_t i = 0; i < n; i++) k += (d[i] >= 0x20 && d[i] != 0x7F) || d[i] == 9 || d[i] == 10 || d[i] == 13; if (n && k >= 0.95 * n) text = Str(tree::Replace(std::string(d.begin(), d.begin() + std::min(d.size(), kText)))); }
    int lods = 1; if (IsModel(e.version)) try { lods = raw::Lods(rpf9::Resource(d, e.system), e.version); } catch (std::exception&) {}
    if (e.version == 5) try { int i = 0; for (auto& t : texdict::List(d, e.system)) textures.arr.push_back(Obj({{"index", Num(i++)}, {"name", Str(t.name.empty() ? HexOf(t.hash, "%08llx") : t.name)}, {"width", Num(t.width)}, {"height", Num(t.height)}, {"dxgi", Num(t.dxgi)}, {"levels", Num(t.levels)}, {"kind", Str(t.kind)}})); } catch (std::exception& x) { textures = Arr(); errors.obj.push_back({"textures", Str(x.what())}); }
    else if (d.size() >= 4 && (!memcmp(d.data(), "DDS ", 4) || !memcmp(d.data(), "\x89PNG", 4))) textures.arr.push_back(Obj({{"index", Num(-1)}, {"name", Str("image")}, {"width", Num(0)}, {"height", Num(0)}, {"dxgi", Num(0)}, {"levels", Num(1)}, {"kind", Str("file")}}));
    r.head = Obj({{"errors", errors}, {"type", Str(type)}, {"info", Str(info)}, {"size", Num((double)d.size())}, {"decoded", decoded}, {"text", text}, {"lods", Num(lods)}, {"is_mesh", Yes(IsModel(e.version) || e.version == 6 || e.version == 79 || e.version == 18)}, {"is_script", Yes(e.version == 89)}, {"textures", textures}});
    if (!name.isNull()) r.head.obj.push_back({"display_name", name}); r.bin.assign(d.begin(), d.begin() + std::min(d.size(), kHead)); return r;
}
Reply Service::Texture(const J& a) {
    const Place p = Node(a["node"]); const Bytes d = Data(a["node"], p); const int i = a["index"].i32(); texdict::Picture pic;
    if (i < 0) pic = texdict::ShowFile(*d); else { const auto l = texdict::List(*d, p.e.system); if (i >= (int)l.size()) throw std::runtime_error("no such texture"); pic = texdict::Show(*d, l[i]); }
    Reply r; r.head = Obj({{"width", Num(pic.width)}, {"height", Num(pic.height)}}); r.bin = std::move(pic.rgba); return r;
}
Reply Service::Mesh(const J& a) {
    const Place p = Node(a["node"]); const Bytes d = Data(a["node"], p); const int v = p.e.version; Reply r; J parts = Arr();
    auto add = [&](const std::string& name, const std::vector<float>& pos, const std::vector<float>& nrm, const std::vector<float>& uv, const std::vector<uint32_t>& idx, uint64_t diffuse) {
        const bool has = !uv.empty(); J q = Obj({{"name", Str(name)}, {"vertices", Num((double)(pos.size() / 3))}, {"triangles", Num((double)(idx.size() / 3))}, {"uv", Yes(has)}}); if (diffuse) q.obj.push_back({"diffuse", Str(HexOf(diffuse, "%016llx"))}); parts.arr.push_back(std::move(q));
        Put(r.bin, pos); Put(r.bin, nrm.size() == pos.size() ? nrm : raw::Normals(pos, idx)); if (has) Put(r.bin, uv); Put(r.bin, idx);
    };
    auto plain = [&](const decode::Mesh& m) { add(m.name, m.pos, {}, {}, m.idx, 0); };
    if (IsModel(v)) {
        for (auto& m : raw::Models(rpf9::Resource(*d, p.e.system), v, a["lod"].i32(), true)) for (auto& q : m.parts) add((m.named ? HexOf(m.hash, "%08llx ") : "") + "model " + std::to_string(q.model) + " / geometry " + std::to_string(q.geometry), q.pos, q.nrm, q.uv, q.idx, q.diffuse);
        decode::Mesh m; if (v == 3 && decode::HolderCollision(*d, p.e.system, m)) plain(m);
    } else if (v == 6) plain(decode::Collision(*d, p.e.system)); else if (v == 79) plain(decode::Navmesh(*d, p.e.system));
    else if (v == 18) { int i = 0; for (auto& [pos, slots] : raw::VertexSets(rpf9::Resource(*d, p.e.system))) add("vertices " + std::to_string(i++), pos, {}, {}, {}, 0); }
    r.head = Obj({{"parts", parts}}); return r;
}

// ============================================================ the model viewer
Reply Service::Find(const J& a) {
    std::string text = a["text"].str(); while (!text.empty() && isspace((uint8_t)text.back())) text.pop_back(); while (!text.empty() && isspace((uint8_t)text[0])) text.erase(0, 1); J rows = Arr(); bool more = false;
    auto put = [&](const Placed& p) { rows.arr.push_back(Obj({{"name", Str(p.name)}, {"path", Str(p.path)}, {"drawable", Num(p.drawable)}})); };
    if (text.find('/') != std::string::npos) put({Last(text), text, -1});
    else {
        const std::string low = Lower(text); std::vector<Placed> found;
        if (!a["all"].boolean()) {
            std::call_once(placedOnce_, [&] { const Reply k = world_index::Kept(paths_); std::map<std::string, size_t> order; for (auto& m : k.head["models"].arr) { Placed p{Last(m["path"].str()), m["path"].str(), m["drawable"].i32(-1)}; if (p.drawable >= 0) p.name += ":" + m["name"].str(); order.try_emplace(p.name, order.size()); placed_.push_back(std::move(p)); }
                std::stable_sort(placed_.begin(), placed_.end(), [&](auto& x, auto& y) { return order[x.name] < order[y.name]; }); std::set<std::string> seen; placed_.erase(std::remove_if(placed_.begin(), placed_.end(), [&](auto& x) { return !seen.insert(x.name + "|" + x.path + "|" + std::to_string(x.drawable)).second; }), placed_.end()); });      // (signs with other texts are models of their own there)
            for (auto& p : placed_) if (Lower(p.name).find(low) != std::string::npos) found.push_back(p);
        }
        if (found.empty()) { const auto& all = everything(); for (auto& i : all.items) if (IsModel(i.version)) { std::string label = names().Label(i.hash, i.named, i.hash), name = Last(label); if (Lower(name).find(low) != std::string::npos) found.push_back({name, all.tables[i.table].head + label, -1}); } }
        auto key = [&](const Placed& p) { const std::string l = Lower(p.name); return std::make_tuple(l != low, l.compare(0, low.size(), low) != 0, p.name.size()); };
        std::stable_sort(found.begin(), found.end(), [&](auto& x, auto& y) { const auto p = key(x), q = key(y); return p != q ? p < q : x.name < y.name; }); more = found.size() > 300; for (size_t i = 0; i < found.size() && i < 300; i++) put(found[i]);
    }
    Reply r; r.head = Obj({{"rows", rows}, {"more", Yes(more)}}); return r;
}
Reply Service::Model(const J& a) {
    const std::string path = a["path"].str(), given = a["sign"].str(); auto& sp = meshes_->special(); std::vector<J> samples = sp.Texts(path); int sample = a["sample"].i32(); std::string sign; const special::Kit* kit = samples.empty() ? sp.Vehicle(path) : nullptr;
    if (kit) { sample = std::clamp(given.empty() ? sample : atoi(given.c_str()), 0, (int)kit->sets.size() - 1); sign = std::to_string(sample); }                       // a vehicle prop: which of its colour sets
    else if (!given.empty()) { const J want = json::Parse(given); size_t i = 0; while (i < samples.size() && !special::Same(samples[i], want)) i++; if (i == samples.size()) { samples.insert(samples.begin(), want); i = 0; } sample = (int)i; }        // the texts of an object chosen in the world view
    if (!samples.empty()) {
        J s = samples[std::clamp(sample, 0, (int)samples.size() - 1)]; const std::string t = a["text"].str(); size_t at = 0;
        if (!t.empty()) for (auto& board : s.arr) { const size_t e = t.find('|', at); if (!board.arr.empty()) board.arr[0] = Str(t.substr(at, e == std::string::npos ? e : e - at)); if (e == std::string::npos) break; at = e + 1; }
        json::Write(s, sign);
    }
    NativeMeshes::Want w{path, a["drawable"].i32(-1), a["lod"].i32(), sign, true, a["standins"].boolean()}; Reply r = meshes_->Mesh(w); J texts = Arr();
    if (kit) for (size_t i = 0; i < kit->sets.size(); i++) texts.arr.push_back(Str("Colour set " + std::to_string(i + 1))); else for (auto& s : samples) { std::string t; for (auto& b : s.arr) t += (t.empty() && &b == &s.arr[0] ? "" : " | ") + b[0].str(); texts.arr.push_back(Str(t)); }
    r.head.obj.push_back({"texts", texts}); r.head.obj.push_back({"sample", Num(sample)}); return r;
}

// ============================================================ for the world
Reply Service::Shared() {      // pairs of texture ids: a copy, the one that is in the atlases; two noise textures and the map of where puddles form, with their smaller sizes
    auto& f = meshes_->files(); Reply r; const auto same = f.Read("textures/#fab49ff13d01e721"); uint32_t n = 0; if (same.size() >= 8) memcpy(&n, &same[4], 4); if (same.size() < 8 || memcmp(same.data(), "EDUP", 4) || same.size() < 8 + 16 * (size_t)n) throw std::runtime_error("unexpected layout of the shared textures' list");
    r.bin.assign(same.begin() + 8, same.begin() + 8 + 16 * (size_t)n); J noise = Arr(); rpf9::Entry e; const auto d = f.Read("textures/textures/graphics/graphics", &e); const auto list = texdict::List(d, e.system);
    for (uint32_t h : {0x83C6939Eu, 0x17A0D013u, 0x375C13DAu}) {
        auto t = std::find_if(list.begin(), list.end(), [&](auto& x) { return x.hash == h; }); if (t == list.end()) throw std::runtime_error("a noise texture is missing"); J levels = Arr();
        for (int l = 0; l < t->levels; l++) { const auto b = texdict::Read(d, *t, 0, l); levels.arr.push_back(Num((double)b.size())); Put(r.bin, b); } noise.arr.push_back(Obj({{"width", Num(t->width)}, {"height", Num(t->height)}, {"dxgi", Num(t->dxgi)}, {"levels", levels}}));
    }
    r.head = Obj({{"same", Num(n)}, {"noise", noise}}); return r;
}
// How much light the water scatters and loses per metre (BC6H, rgb): both in 4 m texels, rows of 512 m tiles 25 to 65 from the north, zero where the game has none; then both in 32 m texels
Reply Service::Water() {
    constexpr int first = 25, last = 66, side = 32; constexpr size_t fine = (size_t)(last - first) * side * side * side * 16, coarse = 512 * 1056; const std::string folder = "textures/textures/waterfogatlas/waterfogatlas/"; const uint32_t names[] = {rpf9::Joaat("waterfog"), rpf9::Joaat("waterfog2")};
    auto& f = meshes_->files(); Reply r; r.bin.assign(2 * fine + 2 * coarse, 0); std::atomic<int> next{first * side}, found{0}; std::vector<std::thread> pool; f.Resolve(folder + "waterfogatlas_gfb");
    for (int k = 0; k < 6; k++) pool.emplace_back([&] {
        for (int n; (n = next++) < last * side;) try {
            rpf9::Entry e; const auto d = f.Read(folder + "waterfogatlas-" + std::to_string(n), &e); const auto l = texdict::List(d, e.system);
            for (int i = 0; i < 2; i++) for (auto& t : l) if (t.hash == names[i]) { const auto b = texdict::Read(d, t); if (b.size() < 16384) continue; for (int y = 0; y < side; y++) memcpy(&r.bin[i * fine + ((((size_t)(n / side - first) * side + y) * side + n % side) * side) * 16], &b[y * side * 16], side * 16); }
            found++;
        } catch (std::exception&) {}
    });
    for (auto& t : pool) t.join(); int i = 0; for (const char* n : {"waterfogatlas_gfb", "waterfogatlas_gfb2"}) { rpf9::Entry e; const auto d = f.Read(folder + n, &e); const auto b = texdict::Read(d, texdict::List(d, e.system).at(0)); if (b.size() < coarse) throw std::runtime_error("the water map's far part is short"); memcpy(&r.bin[2 * fine + i++ * coarse], b.data(), coarse); }
    r.head = Obj({{"tiles", Num(found)}, {"width", Num(side * 128)}, {"height", Num((last - first) * 128)}, {"top", Num(24576.0 - first * 512)}}); return r;
}
Reply Service::Tiles() {
    const std::string way = "/levels/americas/map/terrain/"; std::map<std::string, int> count; const auto& all = everything();         // the packs hold some of the tiles
    for (auto& i : all.items) if (i.version == 73) { const std::string& h = all.tables[i.table].head; const size_t at = h.find(way); if (at != std::string::npos) { const size_t end = h.find('/', at + way.size()); if (end != std::string::npos) count[h.substr(0, end)]++; } }
    J tiles = Arr(); auto span = [](char s, int a, int b) { J v = Arr(); const bool up = s == 'n' || s == 'e'; v.arr = {Num(up ? (a - 1) * 512.0 : -b * 512.0), Num(up ? b * 512.0 : -(a - 1) * 512.0)}; return v; };
    for (auto& [path, n] : count) { const std::string t = Last(path); char c[4]; int v[4], used = 0; if (sscanf(t.c_str(), "%1c%d_%1c%d_%1c%d_%1c%d%n", &c[0], &v[0], &c[1], &v[1], &c[2], &v[2], &c[3], &v[3], &used) != 8 || used != (int)t.size()) continue; const J y = span(c[0], v[0], v[2]), x = span(c[1], v[1], v[3]); J lo = Arr(), hi = Arr(); lo.arr = {x[0], y[0]}; hi.arr = {x[1], y[1]}; tiles.arr.push_back(Obj({{"name", Str(path)}, {"min", lo}, {"max", hi}, {"maps", Num(n)}})); }
    Reply r; r.head = Obj({{"tiles", tiles}}); return r;
}

// ============================================================ a test: the same questions put to tools/python_reference must give the same answers
int ServiceCheck(const world_index::Paths& paths, const std::wstring& list, const std::wstring& out, int threads) {
    const fs::path to(out); fs::create_directories(to); std::ofstream log(to / L"log.txt"); std::vector<std::pair<std::string, int>> rows; { std::ifstream f(list); std::string l; while (std::getline(f, l)) { if (!l.empty() && l.back() == '\r') l.pop_back(); const size_t t = l.find('\t'); if (t != std::string::npos) rows.push_back({l.substr(0, t), atoi(l.c_str() + t + 1)}); } }
    auto save = [&](const std::string& name, const Reply& r) { std::string t; json::Write(r.head, t); std::ofstream(to / (name + ".json"), std::ios::binary) << t; std::ofstream(to / (name + ".bin"), std::ios::binary).write((const char*)r.bin.data(), (std::streamsize)r.bin.size()); };
    std::atomic<size_t> next{0}; std::vector<std::thread> pool; auto meshes = std::make_shared<NativeMeshes>(paths); std::mutex m;
    for (int k = 0; k < threads; k++) pool.emplace_back([&] {
        Service s(meshes, paths);
        for (size_t i; (i = next++) < rows.size();) {
            const std::string id = std::to_string(i); auto ask = [&](const std::string& name, const char* cmd, const std::string& args) { const auto t0 = std::chrono::steady_clock::now(); Reply r; try { r = s.Answer(cmd, json::Parse("{" + args + "}")); } catch (std::exception& e) { r.head = Obj({{"error", Str(e.what())}}); } save(name, r); const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); if (ms > 1500) { std::lock_guard<std::mutex> l(m); log << name << " " << cmd << " " << ms << " ms\n"; } return r; };
            const std::string& path = rows[i].first; if (path[0] == '{') { ask(id, json::Parse(path)["cmd"].str().c_str(), path.substr(1, path.size() - 2)); continue; }           // a question of its own
            const Reply o = ask(id, "open_path", "\"path\":" + json::Quote(path)); if (!o.ok) continue; const std::string node = "\"node\":" + std::to_string(o.head["row"]["id"].i64());
            if (o.head["row"]["kind"].str() != "member") { ask(id + "_ls", "ls", node); continue; } const Reply p = ask(id + "_p", "preview", node + ",\"path\":" + json::Quote(path) + ",\"label\":" + json::Quote(Last(path)));
            for (size_t t = 0; t < p.head["textures"].size() && t < 4; t++) ask(id + "_t" + std::to_string(t), "texture", node + ",\"index\":" + std::to_string(p.head["textures"][t]["index"].i64())); if (p.head["is_mesh"].boolean()) ask(id + "_m", "mesh", node + ",\"lod\":0");
        }
    });
    for (auto& t : pool) t.join(); log << "done\n"; return 0;
}
