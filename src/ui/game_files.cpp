// The game's files behind the program: the service that reads them, the archives' tables, small things made on a thread
#include "app_state.h"

namespace app {
// ------------------------------------------------------------------ the files
// Asks the service; done runs on this thread
void Ask(const std::string& cmd, const std::string& args, Service::Callback done, const std::string& tag) {
    if (S.files) { S.files->Ask(cmd, args, std::move(done), tag); return; }
    Reply r; r.error = S.filesError.empty() ? "the game's files are not open" : S.filesError; done(r);
}

// A folder close to the one that was meant: the one with the file in it, or itself
std::wstring Nearby(const std::wstring& chosen, const wchar_t* file, std::initializer_list<const wchar_t*> inside) {
    std::error_code ec; const fs::path p = chosen; if (fs::exists(p / file, ec)) return chosen;
    for (auto* i : inside) if (fs::exists(p / i / file, ec)) return (p / i).wstring();
    if (fs::exists(p.parent_path() / file, ec)) return p.parent_path().wstring();
    for (auto* i : inside) if (fs::exists(p.parent_path() / i / file, ec)) return (p.parent_path() / i).wstring();
    int n = 0; for (auto& d : fs::directory_iterator(p, fs::directory_options::skip_permission_denied, ec)) { std::error_code e2; if (++n > 200) break; if (!d.is_directory(e2)) continue; for (auto* i : inside) if (fs::exists(d.path() / i / file, e2)) return (d.path() / i).wstring(); if (fs::exists(d.path() / file, e2)) return d.path().wstring(); }
    return chosen;
}

// The game's archives by name, as rpf9::Archives finds them; whether one's table of contents is there (it starts with the archive's first 64 bytes)
std::map<std::string, std::wstring> ArchivesIn(const std::wstring& game) {
    std::map<std::string, std::wstring> o; std::error_code ec;
    for (fs::recursive_directory_iterator it(game, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) if (it->path().extension() == L".rpf") o.try_emplace(Utf8(it->path().stem().wstring()), it->path().wstring());
    return o;
}

// The tables of contents: OpenVI's own, where it has made them all; else a folder of the program's, filled from data/places.bin, which
// goes with one version of the game, and from OpenVI's for archives that are of another one
const places::Pack& KnownPlaces() { static const places::Pack p((fs::path(S.exeDir) / L"data" / L"places.bin").wstring()); return p; }
static std::wstring CacheDir(const wchar_t* of, const wchar_t* what) { const wchar_t* home = _wgetenv(L"USERPROFILE"); return (fs::path(home ? home : L".") / L".cache" / of / what).wstring(); }
static std::wstring OpenViTables() { const std::wstring t = EnvW(L"RPF9_TOC_DIR"); return t.empty() ? CacheDir(L"openvi", L"toc") : t; }
bool TableThere(const std::string& name, const std::wstring& archive) { return KnownPlaces().Knows(name, archive) || places::Current(name, archive, OpenViTables()) || places::Current(name, archive, CacheDir(L"leonidawalker", L"toc")); }
static void PrepareTables(const std::map<std::string, std::wstring>& archives) {
    const std::wstring theirs = OpenViTables(), own = CacheDir(L"leonidawalker", L"toc"); NativeMeshes::TocDir(theirs); if (crypt::Ready()) return;
    bool all = true; for (auto& [name, path] : archives) all = all && places::Current(name, path, theirs); if (all) return;
    NativeMeshes::TocDir(own); std::vector<std::future<void>> work;
    for (auto& a : archives) work.push_back(std::async(std::launch::async, [&, name = a.first, path = a.second] {
        if (places::Current(name, path, own)) return;
        if (KnownPlaces().Knows(name, path)) { KnownPlaces().Unpack(name, path, own); return; }
        if (!places::Current(name, path, theirs)) return;
        const fs::path from = fs::path(theirs) / Wide(name), to = fs::path(own) / Wide(name); fs::remove_all(to); fs::create_directories(to); const wchar_t* top = L"000000000000.toc.bin";
        for (auto& f : fs::directory_iterator(from)) if (f.path().extension() == L".bin" && f.path().filename() != top) fs::copy_file(f.path(), to / f.path().filename());
        fs::copy_file(from / top, to / top);
    }));
    std::string error; for (auto& w : work) try { w.get(); } catch (std::exception& e) { error = e.what(); } if (!error.empty()) throw std::runtime_error("The list of the game's files could not be written to " + Utf8(own) + ": " + error);
}

void StartFiles() {
    ResetTree(); S.started = true; S.native.reset(); S.files.reset(); S.meshes.reset(); S.filesError.clear();
    std::error_code ec; auto& game = S.cfg.b.game;
    if (!game.empty()) game = Nearby(game, L"common.rpf", {L"game", L"Content"});      // the textures are looked for right in it
    if (!game.empty() && !fs::exists(S.cfg.b.exe, ec)) S.cfg.b.exe = (fs::path(game) / L"game_scarlett_master.exe").wstring();
    crypt::Settings(S.cfg.b.exe, S.cfg.b.cryptCfg, S.cfg.b.keybank); atlas::Start(game);
    world_index::Paths paths = IndexPaths();
    if (game.empty() || !fs::is_regular_file(fs::path(game) / L"common.rpf", ec)) { S.filesError = "The game folder is not set or not there. Choose it in the settings."; S.cmdOpen.clear(); return; }
    try { PrepareTables(ArchivesIn(game)); paths.toc = NativeMeshes::TocDir(); S.meshes = std::make_shared<NativeMeshes>(paths); } catch (std::exception& e) { S.filesError = e.what(); return; }
    if (S.meshes->files().List().empty()) { S.filesError = "No .rpf archives in " + Utf8(S.cfg.b.game); S.cmdOpen.clear(); S.meshes.reset(); return; }
    if (!crypt::Ready()) {        // tables of contents have to be there already
        std::string none; for (auto& [name, path] : ArchivesIn(S.cfg.b.game)) if ((name == "common" || name == "levels") && !TableThere(name, path)) none = name;
        if (!none.empty()) { S.filesError = "This is another version of the game than the program knows (" + none + ".rpf). RPF9 > Settings says what can be done."; S.cmdOpen.clear(); S.meshes.reset(); S.native.reset(); return; }
        S.status = "Encrypted files stay closed in this build";
    }
    if (!fs::exists(paths.names, ec)) S.status = "The list of names is missing (rpf9_names.tsv): files are shown by their numbers. Set its folder in the settings.";
    S.native = std::make_unique<NativePool>(S.meshes); S.files = std::make_unique<Service>(S.meshes, paths);
    Ask("shared", "", [](Reply& r) {      // same textures under other names, noise images
        if (!r.ok) { S.status = "Could not read the shared textures: " + r.error; return; }
        size_t n = (size_t)r.head["same"].i64(), at = n * 16;
        if (r.bin.size() < at) return;
        std::vector<uint64_t> pairs(n * 2); memcpy(pairs.data(), r.bin.data(), at);
        atlas::SetSame(pairs.data(), n);
        int k = 0;
        for (auto& t : r.head["noise"].arr) {
            std::vector<uint32_t> sizes; size_t len = 0;
            for (auto& l : t["levels"].arr) { sizes.push_back((uint32_t)l.i64()); len += sizes.back(); }
            if (at + len > r.bin.size()) return;
            WorldView::SetNoise(k++, r.bin.data() + at, sizes, (int)t["width"].i64(), (int)t["height"].i64(), (int)t["dxgi"].i64());
            at += len;
        }
    });
    Ask("roots", "", [](Reply& r) {
        if (!r.ok) { S.status = "Could not list archives: " + r.error; return; }
        for (auto& row : r.head["rows"].arr) S.roots.push_back(AddNode(row, -1));
        S.rowsDirty = true;
        S.status = std::to_string(S.roots.size()) + " archives: " + r.head["game"].str();
        if (!S.cmdOpen.empty()) {
            std::string p = Utf8(S.cmdOpen); S.cmdOpen.clear();
            OpenPath(p, -1);
        }
    });
}

world_index::Paths IndexPaths() {
    const wchar_t* home = _wgetenv(L"USERPROFILE");
    return {S.cfg.b.game, NativeMeshes::TocDir(), (fs::path(S.cfg.b.lists) / L"rpf9_names.tsv").wstring(), (fs::path(home ? home : L".") / L".cache" / L"openvi" / L"world").wstring()};
}
// Something the game's files hold, made on a thread by `make` and kept beside the index until the game changes
void FromFiles(const char* name, const std::string& args, std::function<json::Value(rpf9::Archives&, const world_index::Paths&)> make, std::function<void(Reply&)> done) {
    const world_index::Paths p = IndexPaths(); const std::string cmd = name;
    auto f = std::async(std::launch::async, [p, cmd, args, make] {
        Reply r;
        try {
            const fs::path file = fs::path(p.cache) / ("native_" + cmd + ".json"); const std::string stamp = world_index::Stamp(p) + " " + std::to_string(rpf9::Joaat(args));
            { std::ifstream in(file, std::ios::binary); std::string s; if (in && std::getline(in, s) && s == stamp) { try { r.head = json::Parse(std::string(std::istreambuf_iterator<char>(in), {})); r.ok = true; return r; } catch (std::exception&) {} } }
            rpf9::Archives a; a.Open(p.game, p.toc); a.Refresh(); r.head = make(a, p); r.ok = true;
            std::string text = stamp + "\n"; json::Write(r.head, text); std::error_code ec; fs::create_directories(p.cache, ec);
            const fs::path part = file.wstring() + L".part"; { std::ofstream o(part, std::ios::binary); o << text; o.close(); if (!o) return r; } fs::rename(part, file, ec);
        } catch (std::exception& e) { r.ok = false; r.error = e.what(); }
        return r;
    });
    S.fromFiles.push_back({std::move(f), [cmd, done](Reply& r) { if (!r.ok) { StartLog((cmd + ": " + r.error).c_str()); S.status = "Could not read the " + cmd + ": " + r.error; } done(r); }});
}
} // namespace app
