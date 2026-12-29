#include "image_uri.h"
#include "project_textures.h"
#include <future>
#include <chrono>
// The game's archives: tree, previews, textures and models; the world and the model viewer. The files are read by service.h and native_mesh.h.
#include "app_common.h"
#include <wincodec.h>
#include "collision_gpu.h"
#include "collision_benchmark.h"
#include "d3d12_layer.h"
#include "clothes.h"
#include <shellapi.h>
#include "rt_shadow.h"
extern std::string g_gpuName, g_apiName;
#include <commdlg.h>
#include <psapi.h>
#include <algorithm>
#include <chrono>
#include <dxgi1_4.h>
#include <functional>
#include <future>
#include <mutex>
#include "parallel.h"
#include <cmath>
#include <cstdarg>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <unordered_map>

#include "atlas.h"
#include "service.h"
#include "crypt.h"
#include "places.h"
#include "native_mesh.h"
#include "editor_collision_import.h"
#include "native_collision_preview.h"
#include "native_collision_instances.h"
#include "native_interior_collisions.h"
#include "decode.h"
#include <future>
#include "timecycle_files.h"
#include "world_index.h"
#include <memory>
#include <thread>
#include "mesh_view.h"
#include "world_view.h"
#include "project_inspection.h"
#include "resource_graph.h"
#include "resource_validation.h"
#include "resource_description.h"
#include "project_resource.h"
#include "perf.h"
#include "ttpf.h"

using ttpf::Utf8;
using ttpf::Wide;
using ttpf::FmtBytes;
namespace fs = std::filesystem;
int g_loadThreadsArg = 0;     // --load-threads N (this run only, not saved)

namespace {
const ImVec4 C_DIM(0.55f, 0.58f, 0.63f, 1), C_OK(0.30f, 0.76f, 0.54f, 1), C_BAD(0.90f, 0.39f, 0.42f, 1),
    C_ACC(0.31f, 0.63f, 1.0f, 1), C_WARN(0.88f, 0.70f, 0.32f, 1);

enum Kind { K_ROOT, K_FOLDER, K_ARCHIVE, K_MEMBER };
enum Tab { T_INFO, T_HEX, T_DECODED, T_TEXTURES, T_3D, T_TEXT, T_COUNT };
const char* kTabNames[T_COUNT] = {"Info", "Hex", "Decoded", "Textures", "3D", "Text"};
// the city centre: the four tiles around (0, 0)
const char* kDefaultTile = "all";
const char* kLodLevelNames[] = {"HD", "LOD", "SLOD1", "SLOD2", "SLOD3", "SLOD4", "instances", "?"};

struct Node {
    int bid = -1;                // its number at the service (service.h)
    std::string label, path, type, alias;   // alias: kaynağın kendi içindeki adı (ad hash'i bilinmeyenlerde)
    int kind = K_MEMBER;
    int64_t size = -1;
    int version = -1;
    int parent = -1, depth = 0;
    std::vector<int> kids;
    bool loaded = false, loading = false, open = false, typeAsked = false;
};

struct TexInfo { int index; std::string name, kind; int w, h, dxgi, levels; };
struct Preview {
    int node = -1;
    bool ready = false, loading = false;
    std::string error, info, type, text, decodedText, displayName;
    json::Value decoded; bool decodedParsed = false, decodedOk = false;
    std::vector<uint8_t> head; int64_t size = 0;
    std::vector<TexInfo> textures;
    std::map<std::string, std::string> errors;
    int lods = 1; bool isMesh = false, isScript = false;
};

struct Settings {
    struct { std::wstring lists, game, exe, keybank, cryptCfg; } b;      // lists: the folder with OpenVI's lists of names
    std::wstring file;
    int loadThreads = 0; int screen = 0;       // world models read by this many threads at once (0: chosen from the CPU)
};
int DefaultLoadThreads() { return std::clamp((int)std::thread::hardware_concurrency() / 2, 1, 8); }

struct State {
    std::wstring exeDir;
    Settings cfg;
    std::unique_ptr<Service> files; std::shared_ptr<NativeMeshes> meshes; std::string filesError;      // files: null when it could not start
    std::future<std::function<void()>> worldBuild;         // the map being put together; what to do with it on the main thread
    std::shared_ptr<const world_index::Groups> groups;     // what the game's scripts load
    std::vector<world_index::Spot> places; std::map<int, int> placeState;       // the places with states, and those whose state was chosen by hand
    bool stay = false; float stayAt[5] = {};               // the map is loaded again: the camera stays where it is
    std::unique_ptr<struct NativePool> native; int nativeDone = 0, nativeFailed = 0;       // the threads that read the world's models
    bool started = false;
    std::vector<Node> nodes;
    std::vector<int> roots;
    std::vector<int> rows; bool rowsDirty = true;
    char filter[128] = "";
    int sel = -1; bool scrollToSel = false;
    // arama
    char search[160] = "";
    bool searchMode = false, searching = false;
    std::vector<int> results; std::string searchInfo;
    // önizleme
    Preview pv; int gen = 0;
    int tab = T_INFO, forceTab = -1;
    // 3D
    MeshView mesh; bool meshInit = false; int lod = 0; bool meshLoading = false; int meshFor = -1; std::string meshErr;
    // dokular
    int texSel = 0, texFor = -1; bool texLoading = false; std::string texErr;
    GpuTex tex; std::vector<uint8_t> texRgba; int texW = 0, texH = 0;
    float zoom = 1, panX = 0, panY = 0; bool fitNext = true; int texBg = 0;
    // çözülmüş görünüm
    bool decodedAsText = false; std::map<const json::Value*, int> arrayLimit;
    // hex
    char hexGo[24] = ""; int hexJump = -1;
    std::string status;
    bool settingsOpen = false;
    char sLists[512], sGame[512], sExe[512], sKeybank[512], sCrypt[512];
    // komut satırı testleri
    std::wstring cmdOpen; int cmdTab = -1, cmdLod = 0;
    // world
    struct FromFile { std::future<Reply> f; std::function<void(Reply&)> done; }; std::vector<FromFile> fromFiles;      // small things made from the game's files
    std::future<Reply> worldIndex; double worldSince = 0; world_index::Progress worldSteps; std::function<void(Reply&)> worldIndexed;
    WorldView world; bool worldInit = false, worldLoading = false, worldAuto = false;
    struct TileInfo { std::string name; float mn[2], mx[2]; int maps; bool sel; };
    std::vector<TileInfo> tiles; bool tilesAsked = false, tilesOpen = false;
    char worldTile[1024] = ""; std::string worldErr, worldInfo; int worldGen = 0, worldInflight = 0;   // worldInflight: model requests not answered yet (all loaders)
    bool worldCamSet = false, inWorld = false; float worldCam[5] = {};
    // model viewer: one model with the world's materials
    struct ModelRow { std::string name, path; int drawable; };
    struct ModelPart { std::string shader, what, textures; int verts, tris, mask; };
    WorldView mv; bool mvInit = false, inModel = false, inClothes = false;
    char mvFind[256] = "", mvText[256] = ""; bool mvAll = false, mvOpenFirst = false, mvFinding = false, mvMore = false; std::string mvFound;
    std::vector<ModelRow> mvRows; ModelRow mvModel{"", "", -1};
    std::vector<MeshPart> mvExportParts;
    std::vector<ModelPart> mvParts; std::vector<int> mvLods; std::vector<std::string> mvDrawables, mvTexts;
    int mvLod = 0, mvLodShown = 0, mvSample = 0, mvBoards = 0, mvHidden = 0, mvGen = 0, mvLoading = 0; bool mvStandins = false, mvAuto = false;
    std::string mvErr; float mvMin[3] = {}, mvMax[3] = {}; size_t mvVerts = 0, mvTris = 0;
    std::string mvSign;      // texts of the entity picked in the world view (JSON), until the service has found them
    bool mvCamSet = false; float mvCam[6] = {110, -12, 0};      // command line: yaw, pitch, distance (0: fit), point looked at
};
State S;

// Threads that read the world's models (native_mesh.h). They stay behind the drawing thread
struct NativePool {
    struct Job { int gen, model, drawable; std::string path, sign; };
    struct Done { int gen, model, lod = 0; float until[4] = {}; bool ok = false; std::vector<WorldPart> parts; std::unique_ptr<PackedMesh> made; };
    explicit NativePool(std::shared_ptr<NativeMeshes> m) : meshes(std::move(m)) {}
    ~NativePool() { { std::lock_guard<std::mutex> l(m); quit = true; jobs.clear(); } cv.notify_all(); for (auto& t : threads) t.join(); }
    void Threads(int n) {
        { std::lock_guard<std::mutex> l(m); limit = n; }
        while ((int)threads.size() < n) threads.emplace_back([this, k = (int)threads.size()] { Loop(k); });
        cv.notify_all();
    }
    int Room() { std::lock_guard<std::mutex> l(m); return limit * 2 - (int)jobs.size() - busy - (int)done.size(); }
    void Add(Job j) { { std::lock_guard<std::mutex> l(m); jobs.push_back(std::move(j)); } cv.notify_all(); }
    bool Next(Done& d) { std::lock_guard<std::mutex> l(m); if (done.empty()) return false; d = std::move(done.front()); done.pop_front(); return true; }
    void Trash(std::vector<WorldPart>&& p) { std::lock_guard<std::mutex> l(m); trash.push_back(std::move(p)); }        // to be freed by the threads
    std::atomic<bool> rays{false};
private:
    void Loop(int k);
    std::shared_ptr<NativeMeshes> meshes; std::vector<std::thread> threads; std::mutex m; std::condition_variable cv; std::deque<Job> jobs; std::deque<Done> done; std::vector<std::vector<WorldPart>> trash; int limit = 0, busy = 0; bool quit = false;
};

void PushMono() { if (MonoFont()) ImGui::PushFont(MonoFont(), ImGui::GetStyle().FontSizeBase - 2.5f); }
void PopMono() { if (MonoFont()) ImGui::PopFont(); }
void SectionTitle(const char* s) { ImGui::PushStyleColor(ImGuiCol_Text, C_DIM); ImGui::SeparatorText(s); ImGui::PopStyleColor(); }
void KV(const char* k, const char* fmt, ...) {
    ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextColored(C_DIM, "%s", k); ImGui::TableNextColumn();
    va_list a; va_start(a, fmt); ImGui::TextWrappedV(fmt, a); va_end(a);
}
void CenterMessage(ImDrawList* dl, ImVec2 p0, ImVec2 sz, const std::string& msg, ImU32 col) {
    float wrap = std::min(600.0f, sz.x - 40);
    ImVec2 ts = ImGui::CalcTextSize(msg.c_str(), nullptr, false, wrap);
    ImVec2 c(p0.x + (sz.x - ts.x) / 2, p0.y + (sz.y - ts.y) / 2);
    dl->AddRectFilled(ImVec2(c.x - 16, c.y - 12), ImVec2(c.x + ts.x + 16, c.y + ts.y + 12), IM_COL32(0, 0, 0, 170), 8);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), c, col, msg.c_str(), nullptr, wrap);
}
std::string Lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }

// ------------------------------------------------------------------ ayarlar
std::wstring EnvW(const wchar_t* k) { wchar_t b[2048]; DWORD n = GetEnvironmentVariableW(k, b, 2048); return n && n < 2048 ? std::wstring(b, n) : L""; }
std::wstring FirstExisting(std::initializer_list<fs::path> c) { for (auto& p : c) { std::error_code ec; if (fs::exists(p, ec)) return fs::weakly_canonical(p, ec).wstring(); } return L""; }

void LoadSettings() {
    auto& b = S.cfg.b;
    fs::path exe = S.exeDir, up = exe.parent_path();
    S.cfg.file = (exe / L"rpf9_settings.ini").wstring();
    // varsayılanlar: ortam değişkenleri, sonra exe'nin yanındaki klasörler
    b.lists = EnvW(L"OPENVI_DIR"); if (!b.lists.empty()) b.lists = (fs::path(b.lists) / L"data").wstring(); else b.lists = FirstExisting({exe / L"data", exe / L"names", up / L"names", exe / L"OpenVI" / L"data", up / L"OpenVI" / L"data"});
    b.game = EnvW(L"RPF9_GAME");
    b.exe = EnvW(L"RPF9_EXE");
    b.keybank = EnvW(L"RPF9_KEYBANK"); if (b.keybank.empty()) b.keybank = FirstExisting({up / L"openvi_keys" / L"keybank", exe / L"openvi_keys" / L"keybank"});
    b.cryptCfg = EnvW(L"RPF9_CRYPT_CFG"); if (b.cryptCfg.empty()) b.cryptCfg = FirstExisting({up / L"openvi_keys" / L"crypt.cfg", exe / L"openvi_keys" / L"crypt.cfg"});
    std::ifstream f{fs::path(S.cfg.file)};
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('='); if (eq == std::string::npos || line[0] == '#') continue;
        std::string k = line.substr(0, eq); std::wstring v = Wide(line.substr(eq + 1));
        if (k == "names") b.lists = v; else if (k == "openvi") b.lists = (fs::path(v) / L"data").wstring();          // (openvi: files of older versions)
        else if (k == "game") b.game = v; else if (k == "exe") b.exe = v; else if (k == "keybank") b.keybank = v; else if (k == "crypt_cfg") b.cryptCfg = v;
        else if (k == "screen") S.cfg.screen = std::clamp(_wtoi(v.c_str()), 0, 16);
        else if (k == "load_threads") S.cfg.loadThreads = std::clamp(_wtoi(v.c_str()), 0, 64);
    }
    std::error_code ec; if (!fs::exists(fs::path(b.lists) / L"rpf9_names.tsv", ec) && fs::exists(exe / L"data" / L"rpf9_names.tsv", ec)) b.lists = (exe / L"data").wstring();       // (the program was moved)
    if (b.exe.empty() && !b.game.empty()) b.exe = (fs::path(b.game) / L"game_scarlett_master.exe").wstring();
}
void SaveSettings() {
    auto& b = S.cfg.b;
    std::ofstream f{fs::path(S.cfg.file)};
    f << "# LeonidaWalker - settings\n";
    f << "names=" << Utf8(b.lists) << "\ngame=" << Utf8(b.game)
      << "\nexe=" << Utf8(b.exe) << "\nkeybank=" << Utf8(b.keybank) << "\ncrypt_cfg=" << Utf8(b.cryptCfg) << "\n";
    if (S.cfg.screen > 0) f << "screen=" << S.cfg.screen << "\n";
    if (S.cfg.loadThreads > 0) f << "load_threads=" << S.cfg.loadThreads << "\n";
}
void CopyField(char* dst, const std::wstring& v) { strncpy_s(dst, 512, Utf8(v).c_str(), _TRUNCATE); }

// ------------------------------------------------------------------ the files
// Asks the service; done runs on this thread
void Ask(const std::string& cmd, const std::string& args, Service::Callback done, const std::string& tag = "") {
    if (S.files) { S.files->Ask(cmd, args, std::move(done), tag); return; }
    Reply r; r.error = S.filesError.empty() ? "the game's files are not open" : S.filesError; done(r);
}
void OpenPath(const std::string& path, int into);
world_index::Paths IndexPaths();
void ResetTree() {
    S.nodes.clear(); S.roots.clear(); S.rows.clear(); S.rowsDirty = true; S.sel = -1; S.results.clear(); S.searchMode = false;
    S.pv = Preview(); S.mesh.Clear(); S.tex.Release(); S.texFor = -1; S.meshFor = -1;
}
int AddNode(const json::Value& r, int parent) {
    Node n;
    n.bid = r["id"].i32(); n.label = r["label"].str();
    std::string k = r["kind"].str();
    n.kind = k == "root" ? K_ROOT : k == "folder" ? K_FOLDER : k == "archive" ? K_ARCHIVE : K_MEMBER;
    n.size = r["size"].isNum() ? r["size"].i64() : -1;
    n.version = r["version"].isNum() ? r["version"].i32() : -1;
    n.parent = parent;
    if (n.kind == K_ROOT) n.type = "archive"; else if (n.kind == K_FOLDER) n.type = "folder"; else if (n.kind == K_ARCHIVE) n.type = "rpf9";
    if (parent >= 0) { n.depth = S.nodes[parent].depth + 1; n.path = S.nodes[parent].path + "/" + n.label; }
    else n.path = n.label;
    S.nodes.push_back(std::move(n));
    return (int)S.nodes.size() - 1;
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
std::wstring CacheDir(const wchar_t* of, const wchar_t* what) { const wchar_t* home = _wgetenv(L"USERPROFILE"); return (fs::path(home ? home : L".") / L".cache" / of / what).wstring(); }
std::wstring OpenViTables() { const std::wstring t = EnvW(L"RPF9_TOC_DIR"); return t.empty() ? CacheDir(L"openvi", L"toc") : t; }
bool TableThere(const std::string& name, const std::wstring& archive) { return KnownPlaces().Knows(name, archive) || places::Current(name, archive, OpenViTables()) || places::Current(name, archive, CacheDir(L"leonidawalker", L"toc")); }
void PrepareTables(const std::map<std::string, std::wstring>& archives) {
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
void LoadChildren(int i) {
    Node& n = S.nodes[i];
    if (n.loaded || n.loading) return;
    n.loading = true;
    Ask("ls", "\"node\":" + std::to_string(n.bid), [i](Reply& r) {
        if (i >= (int)S.nodes.size()) return;
        S.nodes[i].loading = false; S.nodes[i].loaded = true;
        if (!r.ok) { S.status = S.nodes[i].label + ": " + r.error; return; }
        std::vector<int> kids;
        for (auto& row : r.head["rows"].arr) kids.push_back(AddNode(row, i));
        S.nodes[i].kids = std::move(kids);
        S.rowsDirty = true;
    });
}

// ------------------------------------------------------------------ önizleme
void RequestMesh();
void RequestTexture();
int PreferredTab(const Preview& p) {
    if (p.isMesh) return T_3D;
    if (!p.textures.empty()) return T_TEXTURES;
    if (!p.decodedText.empty()) return T_DECODED;
    if (!p.text.empty()) return T_TEXT;
    return T_INFO;
}
void SelectNode(int i) {
    if (i < 0 || i >= (int)S.nodes.size()) return;
    S.sel = i; S.scrollToSel = true;
    Node& n = S.nodes[i];
    if (n.bid < 0) { OpenPath(n.path, i); return; }     // known by its path only
    int g = ++S.gen;
    S.pv = Preview(); S.pv.node = i; S.arrayLimit.clear();
    S.mesh.Clear(); S.meshFor = -1; S.meshErr.clear(); S.lod = 0;
    S.tex.Release(); S.texFor = -1; S.texSel = 0; S.texErr.clear(); S.fitNext = true;
    if (n.kind != K_MEMBER) return;
    S.pv.loading = true;
    std::string args = "\"node\":" + std::to_string(n.bid) + ",\"path\":" + json::Quote(n.path) + ",\"label\":" + json::Quote(n.label);
    Ask("preview", args, [g, i](Reply& r) {
        if (g != S.gen) return;
        Preview& p = S.pv; p.loading = false;
        if (!r.ok) { p.error = r.error; S.forceTab = T_INFO; return; }
        const auto& h = r.head;
        p.ready = true; p.info = h["info"].str(); p.type = h["type"].str(); p.text = h["text"].str();
        p.decodedText = h["decoded"].str(); p.size = h["size"].i64(); p.lods = std::max(1, h["lods"].i32(1));
        p.isMesh = h["is_mesh"].boolean(); p.isScript = h["is_script"].boolean(); p.displayName = h["display_name"].str();
        if (!p.displayName.empty() && p.displayName != S.nodes[i].label) S.nodes[i].alias = p.displayName;
        p.head = std::move(r.bin);
        for (auto& [k, v] : h["errors"].obj) p.errors[k] = v.str();
        for (auto& t : h["textures"].arr)
            p.textures.push_back({t["index"].i32(), t["name"].str(), t["kind"].str(), t["width"].i32(), t["height"].i32(), t["dxgi"].i32(), t["levels"].i32()});
        if (S.nodes[i].type.empty()) S.nodes[i].type = p.type;
        int want = S.cmdTab >= 0 ? S.cmdTab : PreferredTab(p);
        S.cmdTab = -1;
        S.forceTab = want;
        if (want == T_3D) { if (S.cmdLod > 0 && S.cmdLod < p.lods) S.lod = S.cmdLod; S.cmdLod = 0; RequestMesh(); }
        if (want == T_TEXTURES) RequestTexture();
    }, "preview");
}
void OpenPath(const std::string& path, int into) {
    Ask("open_path", "\"path\":" + json::Quote(path), [path, into](Reply& r) {
        if (!r.ok) { S.status = "Could not open: " + r.error; return; }
        int i = into;
        if (i < 0 || i >= (int)S.nodes.size()) { i = AddNode(r.head["row"], -1); S.nodes[i].depth = 0; }
        else {
            const auto& row = r.head["row"];
            S.nodes[i].bid = row["id"].i32();
            std::string k = row["kind"].str();
            S.nodes[i].kind = k == "folder" ? K_FOLDER : k == "archive" ? K_ARCHIVE : K_MEMBER;
        }
        S.nodes[i].path = path;
        if (S.sel == into || into < 0) SelectNode(i);
    }, "open_path");
}
void RequestMesh() {
    if (S.pv.node < 0 || !S.pv.ready || !S.pv.isMesh) return;
    if (S.meshFor == S.pv.node * 64 + S.lod || S.meshLoading) return;
    S.meshLoading = true; S.meshErr.clear();
    int g = S.gen, key = S.pv.node * 64 + S.lod;
    Ask("mesh", "\"node\":" + std::to_string(S.nodes[S.pv.node].bid) + ",\"lod\":" + std::to_string(S.lod), [g, key](Reply& r) {
        S.meshLoading = false;
        if (g != S.gen) { RequestMesh(); return; }
        S.meshFor = key;
        if (!r.ok) { S.meshErr = r.error; S.mesh.Clear(); return; }
        std::vector<MeshPart> parts;
        size_t off = 0; const uint8_t* b = r.bin.data(); size_t n = r.bin.size();
        auto take = [&](std::vector<float>& v, size_t count) {
            if (off + count * 4 > n) throw std::runtime_error("short data");
            v.resize(count); memcpy(v.data(), b + off, count * 4); off += count * 4;
        };
        try {
            for (auto& pi : r.head["parts"].arr) {
                MeshPart p; p.name = pi["name"].str();
                size_t nv = (size_t)pi["vertices"].i64(), nt = (size_t)pi["triangles"].i64();
                p.hasUV = pi["uv"].boolean();
                std::string dh = pi["diffuse"].str();
                if (!dh.empty()) p.diffuse = strtoull(dh.c_str(), nullptr, 16);
                take(p.pos, nv * 3); take(p.nrm, nv * 3);
                if (p.hasUV) take(p.uv, nv * 2);
                if (off + nt * 12 > n) throw std::runtime_error("short index data");
                p.idx.resize(nt * 3); memcpy(p.idx.data(), b + off, nt * 12); off += nt * 12;
                parts.push_back(std::move(p));
            }
        } catch (std::exception& e) { S.meshErr = e.what(); }
        S.mesh.SetParts(std::move(parts));
    }, "mesh");
}
void RequestTexture() {
    Preview& p = S.pv;
    if (p.node < 0 || p.textures.empty() || S.texLoading) return;
    if (S.texFor == p.node * 4096 + S.texSel) return;
    S.texLoading = true; S.texErr.clear();
    int g = S.gen, key = p.node * 4096 + S.texSel, idx = p.textures[std::clamp(S.texSel, 0, (int)p.textures.size() - 1)].index;
    Ask("texture", "\"node\":" + std::to_string(S.nodes[p.node].bid) + ",\"index\":" + std::to_string(idx), [g, key](Reply& r) {
        S.texLoading = false;
        if (g != S.gen || key != S.pv.node * 4096 + S.texSel) { RequestTexture(); return; }
        S.texFor = key;
        if (!r.ok) { S.texErr = r.error; S.tex.Release(); return; }
        S.texW = r.head["width"].i32(); S.texH = r.head["height"].i32();
        S.texRgba = std::move(r.bin);
        if ((size_t)S.texW * S.texH * 4 == S.texRgba.size()) S.tex.Upload(S.texRgba.data(), S.texW, S.texH);
        else S.texErr = "unexpected texture size";
        S.fitNext = true;
    }, "texture");
}

// ------------------------------------------------------------------ dialoglar
std::wstring SaveDialog(const std::wstring& def, const wchar_t* filter, const wchar_t* ext) {
    wchar_t buf[MAX_PATH]; wcsncpy_s(buf, def.c_str(), _TRUNCATE);
    for (wchar_t* c = buf; *c; c++) if (wcschr(L"\\/:*?\"<>|#", *c)) *c = L'_';
    OPENFILENAMEW o = {sizeof o}; o.hwndOwner = g_hwnd; o.lpstrFilter = filter; o.lpstrFile = buf; o.nMaxFile = MAX_PATH;
    o.lpstrDefExt = ext; o.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    return GetSaveFileNameW(&o) ? std::wstring(buf) : std::wstring();
}
void ExtractRaw() {
    if (S.pv.node < 0) return;
    Node& n = S.nodes[S.pv.node];
    std::wstring out = SaveDialog(Wide(n.label), L"All files\0*.*\0", L"");
    if (out.empty()) return;
    Ask("extract", "\"node\":" + std::to_string(n.bid) + ",\"out\":" + json::Quote(Utf8(out)), [out](Reply& r) {
        S.status = r.ok ? "Extracted: " + Utf8(out) + " (" + FmtBytes(r.head["written"].i64()) + ")" : "Extract failed: " + r.error;
    });
}
struct ObjExportJob {
    std::wstring path;
    std::vector<uint64_t> hashes, exported;
    size_t next=0, failed=0;
    std::unique_ptr<MeshView> model;
    int meshKey=-1, generation=0;
    double started=0;
};
static ObjExportJob objExport;

// Read the top mip of an atlas texture into a portable PNG.
static bool ExportDiffuse(ID3D11ShaderResourceView* view,const std::wstring& path,uint32_t tint=0xffffff) {
    if(!view || !g_dev || !g_ctx) return false;
    ID3D11Resource* res=nullptr; ID3D11Texture2D *tex=nullptr,*stage=nullptr;
    view->GetResource(&res);
    if(!res) return false;
    HRESULT hr=res->QueryInterface(IID_PPV_ARGS(&tex)); res->Release();
    if(FAILED(hr)) return false;
    D3D11_TEXTURE2D_DESC d{}; tex->GetDesc(&d);
    if(!d.Width || !d.Height || d.Width>8192 || d.Height>8192 || d.ArraySize!=1 || d.SampleDesc.Count!=1) { tex->Release(); return false; }
    auto fmt=d.Format; UINT w=d.Width,h=d.Height; d.ArraySize=1;
    d.Usage=D3D11_USAGE_STAGING; d.BindFlags=0; d.CPUAccessFlags=D3D11_CPU_ACCESS_READ; d.MiscFlags=0;
    hr=g_dev->CreateTexture2D(&d,nullptr,&stage);
    if(FAILED(hr)) { tex->Release(); return false; }
    g_ctx->CopyResource(stage,tex); tex->Release();
    D3D11_MAPPED_SUBRESOURCE map{};
    if(FAILED(g_ctx->Map(stage,0,D3D11_MAP_READ,0,&map))) { stage->Release(); return false; }
    std::vector<uint8_t> rgba((size_t)w*h*4);
    ttpf::Codec codec=ttpf::Codec::Raw; int block=0;
    switch(fmt) {
        case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC1_UNORM_SRGB: codec=ttpf::Codec::BC1; block=8; break;
        case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC2_UNORM_SRGB: codec=ttpf::Codec::BC2; block=16; break;
        case DXGI_FORMAT_BC3_UNORM: case DXGI_FORMAT_BC3_UNORM_SRGB: codec=ttpf::Codec::BC3; block=16; break;
        case DXGI_FORMAT_BC4_UNORM: codec=ttpf::Codec::BC4; block=8; break;
        case DXGI_FORMAT_BC5_UNORM: codec=ttpf::Codec::BC5; block=16; break;
        case DXGI_FORMAT_BC7_UNORM: case DXGI_FORMAT_BC7_UNORM_SRGB: codec=ttpf::Codec::BC7; block=16; break;
        default: break;
    }
    bool ok=true;
    if(block) {
        size_t row=((w+3)/4)*block, rows=(h+3)/4;
        std::vector<uint8_t> bytes(row*rows);
        if(map.RowPitch<row) ok=false;
        else {
            for(size_t y=0;y<rows;y++) memcpy(bytes.data()+y*row,(const uint8_t*)map.pData+y*map.RowPitch,row);
            ttpf::DecodeBC(codec,bytes.data(),bytes.size(),(int)w,(int)h,rgba.data(),false);
        }
    } else if(fmt==DXGI_FORMAT_R8G8B8A8_UNORM || fmt==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
              fmt==DXGI_FORMAT_B8G8R8A8_UNORM || fmt==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) {
        for(UINT y=0;y<h;y++) memcpy(rgba.data()+(size_t)y*w*4,(const uint8_t*)map.pData+(size_t)y*map.RowPitch,(size_t)w*4);
        if(fmt==DXGI_FORMAT_B8G8R8A8_UNORM || fmt==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB)
            for(size_t i=0;i<rgba.size();i+=4) std::swap(rgba[i],rgba[i+2]);
    } else ok=false;
    g_ctx->Unmap(stage,0); stage->Release();
    if(ok && tint!=0xffffff) {
        const unsigned rgb[3]={(tint>>16)&255,(tint>>8)&255,tint&255};
        for(size_t i=0;i<rgba.size();i+=4) for(int c=0;c<3;c++) rgba[i+c]=(uint8_t)((rgba[i+c]*rgb[c]+127)/255);
    }
    return ok && SavePNG(path,(int)w,(int)h,rgba.data());
}
static void TickObjExport() {
    auto& j=objExport; if(j.path.empty()) return;
    if(j.model ? j.generation!=S.mvGen : (j.meshKey!=S.meshFor || j.generation!=S.gen || S.mesh.empty())) {
        j={}; S.status="OBJ export cancelled because the model changed."; return;
    }
    if(j.next<j.hashes.size()) {
        uint64_t hash=j.hashes[j.next]; bool failed=false;
        auto* view=atlas::GetWhole(hash,&failed);
        if(!view && !failed && ImGui::GetTime()-j.started<60) { S.status="Loading textures for OBJ export..."; return; }
        bool saved=false, all=true;
        const auto& parts=j.model ? j.model->parts() : S.mesh.parts();
        std::set<uint32_t> tints;
        for(const auto& p:parts) if(p.visible && p.hasUV && p.diffuse==hash) tints.insert(p.exportTint);
        for(uint32_t tint:tints) {
            auto file=std::filesystem::path(j.path).parent_path()/Wide(ObjTextureName(hash,tint));
            bool ok=view && ExportDiffuse(view,file.wstring(),tint);
            saved|=ok; all&=ok;
        }
        if(saved && all) j.exported.push_back(hash); else ++j.failed;
        ++j.next; return;
    }
    bool ok=(j.model ? *j.model : S.mesh).SaveObj(j.path,j.exported);
    S.status=ok ? "Saved OBJ and MTL: "+Utf8(j.path)+(j.failed?" (some textures unavailable)":"") : "Could not save OBJ or MTL.";
    j={};
}
static void QueueModelObj(const std::wstring& path) {
    if(path.empty() || S.mvExportParts.empty()) return;
    objExport={}; auto& j=objExport; j.path=path; j.generation=S.mvGen;
    j.started=ImGui::GetTime(); j.model=std::make_unique<MeshView>();
    auto& parts=j.model->parts();
    const auto& models=S.mv.models();
    for(size_t i=0;i<S.mvExportParts.size();++i) {
        if(!models.empty() && i<models[0].subs.size() && models[0].subs[i].hidden) continue;
        parts.push_back(S.mvExportParts[i]);
        auto& p=parts.back();
        if(p.hasUV && p.diffuse && std::find(j.hashes.begin(),j.hashes.end(),p.diffuse)==j.hashes.end()) j.hashes.push_back(p.diffuse);
    }
    if(parts.empty()) { j={}; S.status="No visible model parts to export."; return; }
    S.status="Preparing model OBJ material export...";
}
static void SaveModelObj() {
    if(S.mvExportParts.empty()) return;
    auto path=SaveDialog(Wide(S.mvModel.name+"_lod"+std::to_string(S.mvLodShown)+".obj"),L"Wavefront OBJ (*.obj)\0*.obj\0",L"obj");
    QueueModelObj(path);
}
void SaveObj() {
    if (S.pv.node < 0 || S.mesh.empty()) return;
    std::wstring out = SaveDialog(Wide(S.nodes[S.pv.node].label + "_lod" + std::to_string(S.lod) + ".obj"), L"Wavefront OBJ (*.obj)\0*.obj\0", L"obj");
    if(out.empty()) return;
    objExport={}; objExport.path=out; objExport.meshKey=S.meshFor; objExport.generation=S.gen; objExport.started=ImGui::GetTime();
    for(const auto& p:S.mesh.parts()) if(p.visible && p.diffuse && p.hasUV &&
        std::find(objExport.hashes.begin(),objExport.hashes.end(),p.diffuse)==objExport.hashes.end()) objExport.hashes.push_back(p.diffuse);
    S.status="Preparing OBJ material export...";
}
void SaveTexPng() {
    if (S.texRgba.empty() || S.pv.textures.empty()) return;
    std::string name = S.pv.textures[std::clamp(S.texSel, 0, (int)S.pv.textures.size() - 1)].name;
    std::wstring out = SaveDialog(Wide(name + ".png"), L"PNG image (*.png)\0*.png\0", L"png");
    if (out.empty()) return;
    S.status = SavePNG(out, S.texW, S.texH, S.texRgba.data()) ? "Saved: " + Utf8(out) : "Could not save PNG.";
}

// ------------------------------------------------------------------ sol panel: ağaç
bool Matches(int i, const std::string& q) { return Lower(S.nodes[i].label).find(q) != std::string::npos; }
bool SubtreeMatch(int i, const std::string& q, std::vector<int>& out) {
    // filtre: yüklenmiş düğümler arasında eşleşenler ve ataları
    size_t mark = out.size();
    out.push_back(i);
    bool any = Matches(i, q);
    if (S.nodes[i].loaded) for (int k : S.nodes[i].kids) any |= SubtreeMatch(k, q, out);
    if (!any) out.resize(mark);
    return any;
}
void Flatten(int i, std::vector<int>& out) {
    out.push_back(i);
    if (S.nodes[i].open && S.nodes[i].loaded) for (int k : S.nodes[i].kids) Flatten(k, out);
}
void RebuildRows() {
    S.rows.clear();
    std::string q = Lower(S.filter);
    if (q.empty()) for (int r : S.roots) Flatten(r, S.rows);
    else for (int r : S.roots) SubtreeMatch(r, q, S.rows);
    S.rowsDirty = false;
}
void Toggle(int i) {
    Node& n = S.nodes[i];
    if (n.kind == K_MEMBER) return;
    n.open = !n.open;
    if (n.open) LoadChildren(i);
    S.rowsDirty = true;
}
ImU32 KindColor(const Node& n) {
    switch (n.kind) {
    case K_ROOT: return IM_COL32(232, 178, 82, 255);
    case K_FOLDER: return IM_COL32(200, 170, 110, 255);
    case K_ARCHIVE: return IM_COL32(150, 130, 230, 255);
    }
    if (n.version >= 2 && n.version <= 4) return IM_COL32(90, 200, 150, 255);
    if (n.version == 5) return IM_COL32(90, 170, 255, 255);
    return IM_COL32(140, 146, 156, 255);
}
void DrawRows(const std::vector<int>& rows, bool tree) {
    std::vector<int> needType;
    ImGuiTableFlags tf = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Resizable;
    if (!ImGui::BeginTable(tree ? "tree" : "results", 4, tf, ImVec2(0, 0))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Type", 0, 62);
    ImGui::TableSetupColumn("Size", 0, 62);
    ImGui::TableSetupColumn("Ver", 0, 24);
    ImGui::TableHeadersRow();
    // klavye
    int selRow = -1;
    for (int r = 0; r < (int)rows.size(); r++) if (rows[r] == S.sel) { selRow = r; break; }
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::GetIO().WantTextInput && !rows.empty()) {
        int d = ImGui::IsKeyPressed(ImGuiKey_DownArrow) ? 1 : ImGui::IsKeyPressed(ImGuiKey_UpArrow) ? -1 : ImGui::IsKeyPressed(ImGuiKey_PageDown) ? 20 : ImGui::IsKeyPressed(ImGuiKey_PageUp) ? -20 : 0;
        if (d) { int n = std::clamp(selRow < 0 ? 0 : selRow + d, 0, (int)rows.size() - 1); SelectNode(rows[n]); selRow = n; }
        if (tree && selRow >= 0) {
            Node& n = S.nodes[rows[selRow]];
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) && n.kind != K_MEMBER && !n.open) Toggle(rows[selRow]);
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) {
                if (n.open) Toggle(rows[selRow]);
                else if (n.parent >= 0) SelectNode(n.parent);
            }
        }
    }
    float rh = ImGui::GetTextLineHeightWithSpacing();
    if (S.scrollToSel && selRow >= 0) {
        float y = selRow * rh, top = ImGui::GetScrollY(), hh = ImGui::GetWindowHeight() - rh * 3;
        if (y < top) ImGui::SetScrollY(y); else if (y > top + hh) ImGui::SetScrollY(y - hh);
        S.scrollToSel = false;
    }
    ImGuiListClipper clip; clip.Begin((int)rows.size());
    while (clip.Step()) for (int r = clip.DisplayStart; r < clip.DisplayEnd; r++) {
        int i = rows[r]; Node& n = S.nodes[i];
        ImGui::TableNextRow(); ImGui::TableNextColumn();
        ImGui::PushID(i);
        float x0 = ImGui::GetCursorPosX();
        float indent = tree ? n.depth * 14.0f : 0;
        if (ImGui::Selectable("##row", i == S.sel, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_AllowOverlap)) {
            ImVec2 mp = ImGui::GetIO().MousePos; float itemX = ImGui::GetItemRectMin().x;
            bool onArrow = tree && mp.x < itemX + indent + 16 && mp.x >= itemX + indent - 2;
            if (onArrow || ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) Toggle(i);
            if (!onArrow) { SelectNode(i); S.scrollToSel = false; }
        }
        if (ImGui::IsItemHovered() && ImGui::GetIO().KeyCtrl) ImGui::SetTooltip("%s", n.path.c_str());
        if (ImGui::BeginPopupContextItem("ctx")) {
            if (n.kind == K_MEMBER) {
                if (ImGui::MenuItem("Preview")) SelectNode(i);
                if (ImGui::MenuItem("Extract raw...")) { SelectNode(i); ExtractRaw(); }
            } else if (ImGui::MenuItem(n.open ? "Collapse" : "Expand")) Toggle(i);
            if (ImGui::MenuItem("Copy path")) ImGui::SetClipboardText(n.path.c_str());
            ImGui::EndPopup();
        }
        ImGui::SameLine(); ImGui::SetCursorPosX(x0 + indent);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos(); float th = ImGui::GetTextLineHeight();
        if (tree && n.kind != K_MEMBER) {
            ImU32 c = IM_COL32(160, 166, 176, 255);
            float cx = p.x + 6, cy = p.y + th / 2;
            if (n.open) dl->AddTriangleFilled(ImVec2(cx - 4, cy - 2), ImVec2(cx + 4, cy - 2), ImVec2(cx, cy + 3), c);
            else dl->AddTriangleFilled(ImVec2(cx - 2, cy - 4), ImVec2(cx - 2, cy + 4), ImVec2(cx + 3, cy), c);
        }
        float ix = p.x + (tree ? 16 : 0);
        dl->AddRectFilled(ImVec2(ix, p.y + th / 2 - 4), ImVec2(ix + 8, p.y + th / 2 + 4), KindColor(n), n.kind == K_MEMBER ? 1.0f : 2.0f);
        ImGui::SetCursorScreenPos(ImVec2(ix + 13, p.y));
        if (tree) ImGui::TextUnformatted(n.label.c_str());
        else ImGui::TextUnformatted(n.path.c_str());
        if (!n.alias.empty()) { ImGui::SameLine(); ImGui::TextColored(C_ACC, "%s", n.alias.c_str()); }
        if (n.loading) { ImGui::SameLine(); ImGui::TextColored(C_DIM, "..."); }
        ImGui::TableNextColumn();
        if (n.type.empty() && n.kind == K_MEMBER) { if (!n.typeAsked) needType.push_back(i); ImGui::TextColored(C_DIM, "-"); }
        else ImGui::TextColored(C_DIM, "%s", n.type.c_str());
        ImGui::TableNextColumn(); if (n.size >= 0) ImGui::TextColored(C_DIM, "%s", FmtBytes(n.size).c_str());
        ImGui::TableNextColumn(); if (n.version >= 0) ImGui::TextColored(C_DIM, "%d", n.version);
        ImGui::PopID();
    }
    ImGui::EndTable();
    if (!needType.empty()) {
        std::string ids;
        for (int i : needType) { S.nodes[i].typeAsked = true; ids += (ids.empty() ? "" : ",") + std::to_string(S.nodes[i].bid); }
        std::map<int, int> back; for (int i : needType) back[S.nodes[i].bid] = i;
        Ask("types", "\"nodes\":[" + ids + "]", [back](Reply& r) {
            if (!r.ok) return;
            for (auto& [k, v] : r.head["types"].obj) {
                auto it = back.find(atoi(k.c_str()));
                if (it != back.end() && it->second < (int)S.nodes.size()) S.nodes[it->second].type = v.str();
            }
        });
    }
}

void RunSearch() {
    if (!S.search[0] || S.searching) return;
    S.searching = true; S.searchMode = true; S.searchInfo = "Searching... (the first search reads every name)";
    std::string q = S.search;
    Ask("search", "\"text\":" + json::Quote(q), [q](Reply& r) {
        S.searching = false;
        if (!r.ok) { S.searchInfo = "Search error: " + r.error; return; }
        S.results.clear();
        for (auto& row : r.head["rows"].arr) {
            Node n; n.path = row["path"].str();
            size_t sl = n.path.rfind('/'); n.label = sl == std::string::npos ? n.path : n.path.substr(sl + 1);
            n.size = row["size"].isNum() ? row["size"].i64() : -1; n.version = row["version"].isNum() ? row["version"].i32() : -1;
            n.kind = row["kind"].str() == "archive" ? K_ARCHIVE : K_MEMBER; if (n.kind == K_ARCHIVE) n.type = "rpf9"; n.bid = row["id"].i32(-1);
            S.nodes.push_back(std::move(n)); S.results.push_back((int)S.nodes.size() - 1);
        }
        char b[160]; snprintf(b, sizeof b, "\"%s\": %d results%s (%s names indexed)", q.c_str(), (int)S.results.size(),
                              S.results.size() >= 5000 ? " (first 5000)" : "", std::to_string(r.head["total_indexed"].i64()).c_str());
        S.searchInfo = b;
    }, "search");
}

void DrawLeft() {
    if (!S.files) {
        ImGui::PushTextWrapPos(0); ImGui::TextColored(C_BAD, "%s", S.filesError.c_str()); ImGui::PopTextWrapPos();
        if (ImGui::Button("Settings...")) S.settingsOpen = true;
        ImGui::SameLine(); if (ImGui::Button("Retry")) StartFiles();
        return;
    }

    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##q", "Search all archives (Enter): ambulance, vehicles_...", S.search, sizeof S.search, ImGuiInputTextFlags_EnterReturnsTrue)) RunSearch();
    if (S.searchMode) {
        if (ImGui::SmallButton("< Back to tree")) S.searchMode = false;
        ImGui::SameLine(); ImGui::TextColored(S.searching ? C_WARN : C_DIM, "%s", S.searchInfo.c_str());
        DrawRows(S.results, false);
        return;
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##f", "Filter expanded folders", S.filter, sizeof S.filter)) S.rowsDirty = true;
    if (S.rowsDirty) RebuildRows();
    DrawRows(S.rows, true);
}

// ------------------------------------------------------------------ orta: sekmeler
void DrawInfo() {
    Preview& p = S.pv;
    if (S.sel < 0) { ImGui::TextColored(C_DIM, "Pick an item on the left."); return; }
    Node& n = S.nodes[S.sel];
    if (n.kind != K_MEMBER) {
        ImGui::Text("%s", n.path.c_str());
        ImGui::TextColored(C_DIM, "%s%s", n.kind == K_ROOT ? "archive" : n.kind == K_FOLDER ? "folder" : "nested archive (rpf9)",
                           n.size >= 0 ? (", " + FmtBytes(n.size)).c_str() : "");
        if (n.loaded) ImGui::TextColored(C_DIM, "%d items", (int)n.kids.size());
        return;
    }
    if (p.loading) { ImGui::TextColored(C_DIM, "Loading..."); return; }
    if (!p.error.empty()) { ImGui::PushTextWrapPos(0); ImGui::TextColored(C_BAD, "%s", p.error.c_str()); ImGui::PopTextWrapPos(); return; }
    if (ImGui::BeginTable("inf", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("k", 0, 160); ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
        size_t s = 0; bool first = true;
        while (s < p.info.size()) {
            size_t e = p.info.find('\n', s); if (e == std::string::npos) e = p.info.size();
            std::string line = p.info.substr(s, e - s); s = e + 1;
            if (first) { KV("path", "%s", line.c_str()); first = false; continue; }
            size_t c = line.find(": ");
            if (c == std::string::npos) KV("", "%s", line.c_str()); else KV(line.substr(0, c).c_str(), "%s", line.substr(c + 2).c_str());
        }
        ImGui::EndTable();
    }
    if (!p.errors.empty()) {
        SectionTitle("DECODER ERRORS");
        for (auto& [k, v] : p.errors) { ImGui::TextColored(C_WARN, "%s:", k.c_str()); ImGui::SameLine(); ImGui::TextWrapped("%s", v.c_str()); }
    }
}

void DrawHex() {
    Preview& p = S.pv;
    if (!p.ready) { ImGui::TextColored(C_DIM, p.loading ? "Loading..." : "Pick a member."); return; }
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(C_DIM, "Go to"); ImGui::SameLine(); ImGui::SetNextItemWidth(110);
    if (ImGui::InputTextWithHint("##go", "0x1A00", S.hexGo, sizeof S.hexGo, ImGuiInputTextFlags_EnterReturnsTrue)) S.hexJump = (int)(strtoull(S.hexGo, nullptr, 16) / 16);
    ImGui::SameLine(); ImGui::TextColored(C_DIM, "First %s of the decoded data (total %s)", FmtBytes(p.head.size()).c_str(), FmtBytes(p.size).c_str());
    ImGui::BeginChild("hex", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    PushMono();
    float lh = ImGui::GetTextLineHeightWithSpacing();
    if (S.hexJump >= 0) { ImGui::SetScrollY(S.hexJump * lh); S.hexJump = -1; }
    int lines = (int)((p.head.size() + 15) / 16);
    ImGuiListClipper clip; clip.Begin(lines, lh);
    while (clip.Step()) for (int L = clip.DisplayStart; L < clip.DisplayEnd; L++) {
        size_t o = (size_t)L * 16; char hx[64] = {}, tx[17] = {}; int q = 0;
        for (int k = 0; k < 16; k++) {
            if (o + k < p.head.size()) { uint8_t b = p.head[o + k]; q += snprintf(hx + q, sizeof hx - q, "%02X ", b); tx[k] = (b >= 32 && b < 127) ? (char)b : '.'; }
            else { q += snprintf(hx + q, sizeof hx - q, "   "); tx[k] = ' '; }
            if (k == 7) hx[q++] = ' ';
        }
        ImGui::TextColored(C_DIM, "%08llX", (unsigned long long)o); ImGui::SameLine();
        ImGui::TextUnformatted(hx); ImGui::SameLine();
        ImGui::TextColored(ImVec4(.62f, .72f, .83f, 1), "%s", tx);
    }
    PopMono();
    ImGui::EndChild();
}

std::string Scalar(const json::Value& v) {
    char b[64];
    switch (v.type) {
    case json::Value::Null: return "null";
    case json::Value::Bool: return v.b ? "true" : "false";
    case json::Value::Number:
        if (v.n == floor(v.n) && fabs(v.n) < 1e15) snprintf(b, sizeof b, "%lld", (long long)v.n); else snprintf(b, sizeof b, "%.6g", v.n);
        return b;
    case json::Value::String: return "\"" + v.s + "\"";
    default: return "";
    }
}
bool IsSmallNumberArray(const json::Value& v) {
    if (!v.isArr() || v.arr.empty() || v.arr.size() > 6) return false;
    for (auto& x : v.arr) if (!x.isNum()) return false;
    return true;
}
void JsonNode(const char* key, const json::Value& v) {
    ImGuiTreeNodeFlags leaf = ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (v.isObj() || (v.isArr() && !IsSmallNumberArray(v))) {
        char lbl[64];
        snprintf(lbl, sizeof lbl, v.isObj() ? "{%d}" : "[%d]", (int)v.size());
        bool open = ImGui::TreeNodeEx((const void*)&v, ImGuiTreeNodeFlags_SpanAvailWidth, "%s", key);
        ImGui::SameLine(); ImGui::TextColored(C_DIM, "%s", lbl);
        if (open) {
            if (v.isObj()) for (auto& [k, c] : v.obj) JsonNode(k.c_str(), c);
            else {
                int& lim = S.arrayLimit.try_emplace(&v, 200).first->second;
                int n = std::min((int)v.arr.size(), lim);
                for (int i = 0; i < n; i++) { char k[24]; snprintf(k, sizeof k, "%d", i); ImGui::PushID(i); JsonNode(k, v.arr[i]); ImGui::PopID(); }
                if (n < (int)v.arr.size()) { ImGui::PushID("more"); if (ImGui::SmallButton(("+" + std::to_string(std::min(1000, (int)v.arr.size() - n)) + " more").c_str())) lim += 1000; ImGui::PopID(); }
            }
            ImGui::TreePop();
        }
        return;
    }
    std::string val;
    if (v.isArr()) { val = "["; for (size_t i = 0; i < v.arr.size(); i++) val += (i ? ", " : "") + Scalar(v.arr[i]); val += "]"; }
    else val = Scalar(v);
    ImGui::TreeNodeEx((const void*)&v, leaf, "%s", key);
    ImGui::SameLine(); ImGui::TextColored(v.isStr() ? ImVec4(.62f, .82f, .62f, 1) : ImVec4(.62f, .72f, .9f, 1), "%s", val.c_str());
}
void DrawDecoded() {
    Preview& p = S.pv;
    if (!p.ready) { ImGui::TextColored(C_DIM, p.loading ? "Loading..." : "Pick a member."); return; }
    if (p.decodedText.empty()) {
        auto it = p.errors.find("decoded");
        if (it != p.errors.end()) ImGui::TextColored(C_BAD, "Could not decode: %s", it->second.c_str());
        else ImGui::TextColored(C_DIM, "No reader for this member.");
        return;
    }
    if (!p.decodedParsed) {
        p.decodedParsed = true;
        try { p.decoded = json::Parse(p.decodedText); p.decodedOk = true; } catch (...) { p.decodedOk = false; }   // kesilmiş büyük metin
    }
    ImGui::Checkbox("Show as text", &S.decodedAsText);
    ImGui::SameLine(); if (ImGui::SmallButton("Copy")) ImGui::SetClipboardText(p.decodedText.c_str());
    if (!p.decodedOk && !S.decodedAsText) { ImGui::SameLine(); ImGui::TextColored(C_WARN, "(output was truncated; showing text instead of a tree)"); }
    ImGui::BeginChild("dec", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    PushMono();
    if (S.decodedAsText || !p.decodedOk) ImGui::InputTextMultiline("##dt", (char*)p.decodedText.c_str(), p.decodedText.size() + 1, ImVec2(-1, -1), ImGuiInputTextFlags_ReadOnly);
    else if (p.decoded.isObj()) for (auto& [k, c] : p.decoded.obj) JsonNode(k.c_str(), c);
    else if (p.decoded.isArr()) JsonNode("root", p.decoded);
    else ImGui::TextUnformatted(Scalar(p.decoded).c_str());
    PopMono();
    ImGui::EndChild();
}

void DrawText() {
    Preview& p = S.pv;
    if (!p.ready) { ImGui::TextColored(C_DIM, p.loading ? "Loading..." : "Pick a member."); return; }
    if (p.text.empty()) { ImGui::TextColored(C_DIM, "Not text."); return; }
    PushMono();
    ImGui::InputTextMultiline("##tx", (char*)p.text.c_str(), p.text.size() + 1, ImVec2(-1, -1), ImGuiInputTextFlags_ReadOnly);
    PopMono();
}

void DrawTextures() {
    Preview& p = S.pv;
    if (!p.ready) { ImGui::TextColored(C_DIM, p.loading ? "Loading..." : "Pick a member."); return; }
    if (p.textures.empty()) { auto it = p.errors.find("textures"); ImGui::TextColored(it != p.errors.end() ? C_BAD : C_DIM, "%s", it != p.errors.end() ? it->second.c_str() : "This member is not a texture dictionary."); return; }
    RequestTexture();
    float listW = 250;
    ImGui::BeginChild("tl", ImVec2(listW, 0), ImGuiChildFlags_Borders);
    for (int i = 0; i < (int)p.textures.size(); i++) {
        auto& t = p.textures[i];
        char b[256]; snprintf(b, sizeof b, "%s##t%d", t.name.c_str(), i);
        if (ImGui::Selectable(b, i == S.texSel)) { S.texSel = i; RequestTexture(); }
        ImGui::SameLine(listW - 90); ImGui::TextColored(C_DIM, "%dx%d", t.w, t.h);
    }
    if (ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput) {
        int d = ImGui::IsKeyPressed(ImGuiKey_DownArrow) ? 1 : ImGui::IsKeyPressed(ImGuiKey_UpArrow) ? -1 : 0;
        if (d) { S.texSel = std::clamp(S.texSel + d, 0, (int)p.textures.size() - 1); RequestTexture(); }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("tv", ImVec2(0, 0));
    ImGui::SetNextItemWidth(85); ImGui::Combo("##bg", &S.texBg, "Checker\0Black\0Gray\0White\0");
    ImGui::SameLine(); if (ImGui::Button("Fit")) S.fitNext = true;
    ImGui::SameLine(); bool one = ImGui::Button("1:1");
    ImGui::SameLine(); ImGui::BeginDisabled(S.texRgba.empty()); if (ImGui::Button("Save PNG")) SaveTexPng(); ImGui::EndDisabled();
    ImGui::SameLine(); ImGui::TextColored(C_DIM, "%d%%", (int)std::lround(S.zoom * 100));
    ImVec2 p0 = ImGui::GetCursorScreenPos(), sz = ImGui::GetContentRegionAvail();
    if (sz.x < 10 || sz.y < 10) { ImGui::EndChild(); return; }
    ImGui::InvisibleButton("##tvp", sz, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p0, ImVec2(p0.x + sz.x, p0.y + sz.y), true);
    if (S.texBg == 0) {
        dl->AddRectFilled(p0, ImVec2(p0.x + sz.x, p0.y + sz.y), IM_COL32(31, 34, 39, 255));
        const float s = 10;
        for (float y = 0; y < sz.y; y += s) for (float x = (fmodf(y / s, 2) < 1 ? 0 : s); x < sz.x; x += 2 * s)
            dl->AddRectFilled(ImVec2(p0.x + x, p0.y + y), ImVec2(p0.x + x + s, p0.y + y + s), IM_COL32(42, 45, 51, 255));
    } else dl->AddRectFilled(p0, ImVec2(p0.x + sz.x, p0.y + sz.y), S.texBg == 1 ? IM_COL32(0, 0, 0, 255) : S.texBg == 2 ? IM_COL32(128, 128, 128, 255) : IM_COL32_WHITE);
    if (S.tex.srv) {
        float dw = (float)S.texW, dh = (float)S.texH;
        if (S.fitNext) {
            S.zoom = std::min(1.0f, std::min((sz.x - 20) / dw, (sz.y - 20) / dh)); if (S.zoom <= 0) S.zoom = 1;
            S.panX = (sz.x - dw * S.zoom) / 2; S.panY = (sz.y - dh * S.zoom) / 2; S.fitNext = false;
        }
        if (one) { S.zoom = 1; S.panX = (sz.x - dw) / 2; S.panY = (sz.y - dh) / 2; }
        ImVec2 m = ImGui::GetIO().MousePos;
        if (hovered && ImGui::GetIO().MouseWheel != 0) {
            float f = ImGui::GetIO().MouseWheel > 0 ? 1.15f : 1 / 1.15f, nz = std::clamp(S.zoom * f, 0.05f, 64.0f);
            float cx = m.x - p0.x, cy = m.y - p0.y;
            S.panX = cx - (cx - S.panX) * nz / S.zoom; S.panY = cy - (cy - S.panY) * nz / S.zoom; S.zoom = nz;
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0)) { S.panX += ImGui::GetIO().MouseDelta.x; S.panY += ImGui::GetIO().MouseDelta.y; }
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) S.fitNext = true;
        ImVec2 a(p0.x + S.panX, p0.y + S.panY), b(a.x + dw * S.zoom, a.y + dh * S.zoom);
        dl->AddImage(S.tex.Ref(), a, b);
        dl->AddRect(ImVec2(a.x - 1, a.y - 1), ImVec2(b.x + 1, b.y + 1), IM_COL32(0, 0, 0, 120));
        if (hovered) {
            int u = (int)floorf((m.x - a.x) / S.zoom), v = (int)floorf((m.y - a.y) / S.zoom);
            if (u >= 0 && v >= 0 && u < S.texW && v < S.texH) {
                const uint8_t* px = &S.texRgba[((size_t)v * S.texW + u) * 4];
                char t[96]; snprintf(t, sizeof t, "x %d  y %d   R %d  G %d  B %d  A %d", u, v, px[0], px[1], px[2], px[3]);
                ImVec2 ts = ImGui::CalcTextSize(t), q(p0.x + sz.x - ts.x - 14, p0.y + sz.y - ts.y - 12);
                dl->AddRectFilled(ImVec2(q.x - 6, q.y - 4), ImVec2(q.x + ts.x + 6, q.y + ts.y + 4), IM_COL32(0, 0, 0, 190), 4);
                dl->AddText(q, IM_COL32(230, 230, 230, 255), t);
            }
        }
    }
    if (S.texLoading) CenterMessage(dl, p0, sz, "Decoding texture...", IM_COL32(200, 205, 215, 255));
    else if (!S.texErr.empty()) CenterMessage(dl, p0, sz, S.texErr, IM_COL32(230, 100, 107, 255));
    dl->PopClipRect();
    ImGui::EndChild();
}

// ------------------------------------------------------------------ world
// Batch LODs ("x_batchlod", "y_batch_slod" instances) stand in for many small props at a distance; their records
// carry only an outer lodDist, so without a near limit they draw on top of the props themselves. A batchlod starts
// where its prop ("x") ends, a batch_slod where the batchlods whose names it begins ("y...") end. Batch LODs with no
// such match (generic "prop_box_regiontint_batch_slod" stand-ins, ~250k instances) start at 0.3 of their own
// lodDist, the median ratio of the matched ones (0.26 batchlod, 0.30 batch_slod).
// The names come in several spellings, so the kind (1 batchlod, 2 batch_slod, 0 neither) and x / y are read here.
static int BatchKind(const std::string& nm, std::string& stem) {
    static const struct { const char* t; int kind; } kEnds[] = {
        {"_batchlod", 1}, {"_batch_lod", 1}, {"_batch_slod", 2}, {"_batchslod", 2}, {"_bathchslod", 2}, {"_batch_sslod", 2}, {"_batch_slo", 2}};
    for (auto& e : kEnds) {
        size_t n = strlen(e.t);
        if (nm.size() > n && nm.compare(nm.size() - n, n, e.t) == 0) { stem = nm.substr(0, nm.size() - n); return e.kind; }
    }
    if (nm.compare(0, 11, "batch_slod_") == 0) { stem = nm.substr(11); return 2; }
    if (nm.compare(0, 5, "prop_") == 0 && nm.size() > 10 && nm.compare(nm.size() - 5, 5, "_slod") == 0) { stem = nm.substr(0, nm.size() - 5); return 2; }
    return 0;
}
// What stands in for x (its imposter, its batchlod) stands exactly where x does: the lodDist of the x at the very place of each stand-in
// (0: none there). Taken from the whole map's largest x instead, one far-reaching x anywhere left gaps everywhere else.
struct Everything {              // the entities, then the instances
    std::vector<WorldEntity>& ents; std::vector<WorldInstance>& insts;
    struct One { int model; bool hasM; float x, y, z, lodDist; };
    size_t size() const { return ents.size() + insts.size(); }
    One operator[](size_t i) const { if (i < ents.size()) { auto& e = ents[i]; return {e.model, e.hasM, e.m[3], e.m[7], e.m[11], e.lodDist}; } auto& q = insts[i - ents.size()]; return {q.model, true, q.pos[0], q.pos[1], q.pos[2], q.lodDist}; }
    float& nearDist(size_t i) { return i < ents.size() ? ents[i].nearDist : insts[i - ents.size()].nearDist; }
    int& model(size_t i) { return i < ents.size() ? ents[i].model : insts[i - ents.size()].model; }
};
static std::vector<float> OwnReach(const Everything& ents, const std::vector<int>& stemOf, const std::vector<char>& standIn) {
    struct Rec { uint64_t key; uint32_t at; float lod; }; constexpr int kRounds = 2, kBuckets = 64; std::vector<float> own(ents.size(), 0.0f);
    for (int round = 0; round < kRounds; round++) {              // in rounds, to need less memory
        std::mutex join; std::vector<std::vector<std::vector<Rec>>> parts[2];
        ParallelRanges(ents.size(), [&](size_t from, size_t to) {
            std::vector<std::vector<Rec>> mine[2]; mine[0].resize(kBuckets); mine[1].resize(kBuckets);
            for (size_t i = from; i < to; i++) {
                const auto e = ents[i]; if (e.model < 0 || stemOf[e.model] < 0) continue; const bool in = standIn[e.model]; if (in && !e.hasM) continue;
                uint32_t b[3]; memcpy(b, &e.x, 4); memcpy(b + 1, &e.y, 4); memcpy(b + 2, &e.z, 4);
                uint64_t h = (uint64_t)stemOf[e.model] + 1; for (uint32_t v : b) { h = (h ^ v) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
                if ((int)(h % kRounds) != round) continue; mine[in][(h >> 8) % kBuckets].push_back({h, (uint32_t)i, e.lodDist});
            }
            std::lock_guard<std::mutex> l(join); for (int k = 0; k < 2; k++) parts[k].push_back(std::move(mine[k]));
        });
        std::atomic<int> next{0}; std::vector<std::thread> pool;
        auto work = [&] { for (int b; (b = next++) < kBuckets;) {
            std::vector<Rec> x; for (auto& q : parts[0]) { x.insert(x.end(), q[b].begin(), q[b].end()); std::vector<Rec>().swap(q[b]); }
            std::sort(x.begin(), x.end(), [](const Rec& a, const Rec& c) { return a.key != c.key ? a.key < c.key : a.lod > c.lod; });       // the farthest of two first
            for (auto& q : parts[1]) for (auto& r : q[b]) { auto it = std::lower_bound(x.begin(), x.end(), r.key, [](const Rec& a, uint64_t k) { return a.key < k; }); if (it != x.end() && it->key == r.key) own[r.at] = it->lod; }
        } };
        for (int k = 0; k < std::clamp((int)std::thread::hardware_concurrency() / 2, 1, 12); k++) pool.emplace_back(work); for (auto& t : pool) t.join();
    }
    return own;
}
static void BatchLodBands(Everything ents, std::vector<WorldModel>& models) {
    auto base = [](const std::string& p) { size_t s = p.find_last_of('/'); return s == std::string::npos ? p : p.substr(s + 1); };
    auto ends = [](const std::string& s, const char* t) { size_t n = strlen(t); return s.size() > n && s.compare(s.size() - n, n, t) == 0; };
    std::vector<std::string> names(models.size());
    for (size_t i = 0; i < models.size(); i++) names[i] = base(models[i].path);
    std::vector<int> kind(models.size()); std::vector<std::string> stem(models.size());
    for (size_t i = 0; i < models.size(); i++) kind[i] = BatchKind(names[i], stem[i]);
    std::vector<int> stemOf(models.size(), -1); std::vector<char> standIn(models.size(), 0), imposter(models.size(), 0);
    {
        std::unordered_map<std::string, int> ids;
        for (size_t i = 0; i < models.size(); i++) { imposter[i] = ends(names[i], "_imposter"); if (!imposter[i] && kind[i] != 1) continue; standIn[i] = 1; stemOf[i] = ids.try_emplace(imposter[i] ? names[i].substr(0, names[i].size() - 9) : stem[i], (int)ids.size()).first->second; }
        for (size_t i = 0; i < models.size(); i++) if (!standIn[i]) if (auto it = ids.find(names[i]); it != ids.end()) stemOf[i] = it->second;
    }
    const std::vector<float> own = OwnReach(ents, stemOf, standIn);
    std::unordered_map<std::string, float> reach;                 // model name -> largest lodDist of its users
    std::vector<float> most(models.size(), -1.0f);
    std::mutex join;
    ParallelRanges(ents.size(), [&](size_t from, size_t to) {
        std::vector<float> mine(models.size(), -1.0f);
        for (size_t i = from; i < to; i++) if (const auto e = ents[i]; e.model >= 0) mine[e.model] = std::max(mine[e.model], e.lodDist);
        std::lock_guard<std::mutex> l(join);
        for (size_t i = 0; i < mine.size(); i++) most[i] = std::max(most[i], mine[i]);
    });
    for (size_t i = 0; i < models.size(); i++) {
        if (most[i] < 0) continue;
        float& r = reach[names[i]];
        r = std::max(r, most[i]);
    }
    std::vector<float> nearOf(models.size(), 0.0f); std::vector<std::vector<int>> before(models.size());        // the models a stand-in follows
    {
        std::unordered_map<std::string, std::vector<int>> called; for (size_t i = 0; i < models.size(); i++) if (most[i] >= 0 && kind[i] != 1) called[names[i]].push_back((int)i);
        std::map<std::string, std::vector<int>> batches; for (size_t i = 0; i < models.size(); i++) if (most[i] >= 0 && kind[i] == 1) batches[stem[i]].push_back((int)i);
        for (size_t i = 0; i < models.size(); i++) {
            const std::string& pre = stem[i]; if (!kind[i] || most[i] < 0) continue;
            if (kind[i] == 2) for (auto it = batches.lower_bound(pre); it != batches.end() && !it->first.compare(0, pre.size(), pre); ++it) before[i].insert(before[i].end(), it->second.begin(), it->second.end());
            if (before[i].empty()) if (auto it = called.find(pre); it != called.end()) before[i] = it->second;        // no batchlod between it and the prop
            for (int m : before[i]) nearOf[i] = std::max(nearOf[i], most[m]);
        }
    }
    // the farthest-reaching of them around (cells of 1 km), for the stand-ins that are not at the place of one
    std::vector<char> asked(models.size(), 0); for (auto& b : before) for (int m : b) asked[m] = 1;
    auto cellOf = [](int model, int cx, int cy) { return (uint64_t)(uint32_t)model << 32 | (uint64_t)(uint16_t)cx << 16 | (uint16_t)cy; };
    auto at = [](float v) { return (int)floorf(v / 1024); };
    std::unordered_map<uint64_t, float> around;
    ParallelRanges(ents.size(), [&](size_t from, size_t to) {
        std::unordered_map<uint64_t, float> mine; uint64_t last = ~0ull; float* r = nullptr;       // (neighbours in the list are mostly of one cell)
        for (size_t i = from; i < to; i++) { const auto e = ents[i]; if (e.model < 0 || !asked[e.model]) continue; const uint64_t k = cellOf(e.model, at(e.x), at(e.y)); if (k != last) { r = &mine[k]; last = k; } *r = std::max(*r, e.lodDist); }
        std::lock_guard<std::mutex> l(join); for (auto& [k, v] : mine) { float& r = around[k]; r = std::max(r, v); }
    });
    auto nearby = [&](const Everything::One& e, std::unordered_map<uint64_t, float>& known) {
        const int cx = at(e.x), cy = at(e.y); auto [it, fresh] = known.try_emplace(cellOf(e.model, cx, cy), 0.0f); if (!fresh) return it->second; float r = 0;
        for (int m : before[e.model]) for (int dx = -1; dx <= 1; dx++) for (int dy = -1; dy <= 1; dy++) if (auto q = around.find(cellOf(m, cx + dx, cy + dy)); q != around.end()) r = std::max(r, q->second);
        return it->second = r > 0 ? r : nearOf[e.model];
    };
    // x_imposter: a few flat cards standing in for the plant x far away, each exactly where an x is: it starts where that x ends.
    // The few without one: their own lodDist scaled by x's / the imposter's.
    std::vector<float> impRatio(models.size(), 0.0f);
    for (size_t i = 0; i < models.size(); i++) {
        const std::string& nm = names[i];
        if (!ends(nm, "_imposter")) continue;
        auto b = reach.find(nm.substr(0, nm.size() - 9)), me = reach.find(nm);
        if (b != reach.end() && me != reach.end() && me->second > 0) impRatio[i] = b->second / me->second;
    }
    ParallelRanges(ents.size(), [&](size_t from, size_t to) { for (size_t i = from; i < to; i++) {
        const auto e = ents[i]; if (!e.hasM || e.model < 0 || !imposter[e.model]) continue;
        const float nearD = own[i] > 0 ? own[i] : e.lodDist * impRatio[e.model];
        if (nearD > 0 && nearD < e.lodDist) ents.nearDist(i) = nearD;
    } });
    for (size_t i = 0; i < models.size(); i++) models[i].batch = kind[i] != 0;
    // invisible helpers of the game: untextured shells for its global illumination, rain, effects, shadows and
    // collision (x_gi_proxy ...). Drawn, they cover the building they stand for. Other "proxy" models are real ones.
    static const char* kHelpers[] = {"gi_proxy", "giproxy", "gi_occ_proxy", "rainfall_proxy", "rainfallproxy", "vfx_proxy", "vfx_drip_proxy",
                                     "shadow_proxy", "_col_proxy", "fire_proxy", "fire_burning_proxy"};
    std::vector<char> helper(models.size(), 0);
    for (size_t i = 0; i < models.size(); i++)
        for (const char* h : kHelpers) if (names[i].find(h) != std::string::npos) { helper[i] = 1; break; }
    ParallelRanges(ents.size(), [&](size_t from, size_t to) { std::unordered_map<uint64_t, float> known; for (size_t i = from; i < to; i++) {
        const auto e = ents[i]; if (e.model >= 0 && helper[e.model]) { ents.model(i) = -1; continue; } if (!e.hasM || e.model < 0 || !models[e.model].batch) continue;
        float nearD = own[i] > 0 ? own[i] : before[e.model].empty() ? 0 : nearby(e, known); if (nearD <= 0) nearD = 0.3f * e.lodDist;
        if (nearD < e.lodDist) ents.nearDist(i) = nearD;
    } });
}

// testing aid: TTPF_START_LOG=<file> gets the seconds since the program's start at which each step of opening the map was done
static void StartLog(const char* what) {
    static FILE* f = [] { const char* v = getenv("TTPF_START_LOG"); return v ? fopen(v, "w") : nullptr; }();
    if (!f) return;
    FILETIME a, b, c, d, n; GetProcessTimes(GetCurrentProcess(), &a, &b, &c, &d); GetSystemTimeAsFileTime(&n);
    auto t = [](FILETIME x) { return ((uint64_t)x.dwHighDateTime << 32 | x.dwLowDateTime) / 1e7; };
    fprintf(f, "%6.2f  %s\n", t(n) - t(a), what); fflush(f);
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

// The areas of the tiles in the field (metres; the names say them: n01_e01_n04_e04 = rows and columns of 512 m); none: the whole map
struct Area { float lo[2], hi[2]; };
std::vector<Area> ChosenAreas() {
    std::vector<Area> o; std::string s = std::string(S.worldTile) + ";";
    for (size_t at = 0, e; (e = s.find(';', at)) != std::string::npos; at = e + 1) {
        std::string t = s.substr(at, e - at); while (!t.empty() && (t.back() == ' ' || t.back() == '/')) t.pop_back(); t = t.substr(t.rfind('/') + 1); char c[4]; int v[4];
        if (sscanf(t.c_str(), "%1c%d_%1c%d_%1c%d_%1c%d", &c[0], &v[0], &c[1], &v[1], &c[2], &v[2], &c[3], &v[3]) != 8) continue; Area a;
        for (int k = 0; k < 2; k++) { const bool up = c[1 - k] == 'n' || c[1 - k] == 'e'; a.lo[k] = (up ? v[1 - k] - 1 : -v[3 - k]) * 512.0f; a.hi[k] = (up ? v[3 - k] : 1 - v[1 - k]) * 512.0f; } o.push_back(a);
    }
    return o;
}

// Which of n things of a kind scripts of the game load (Groups::Mark; 0: none)
std::vector<uint8_t> ScriptMarks(world_index::Span::Of of, size_t n) {
    std::vector<uint8_t> o(n);
    if (S.groups) for (auto& s : S.groups->spans) if (s.of == of) for (size_t i = s.first; i < std::min(n, (size_t)s.first + s.count); i++) o[i] = S.groups->Mark(s);
    return o;
}

void LoadFarLamps() {
    std::vector<world_index::Far> f; if (S.world.HasFarLamps() || !world_index::ReadFar(IndexPaths(), f)) return;
    const auto script = ScriptMarks(world_index::Span::FarLamp, f.size()); std::vector<world_index::Far> last[2]; size_t k = 0;
    for (size_t i = 0; i < f.size(); i++) if (script[i]) last[script[i] == 1].push_back(f[i]); else f[k++] = f[i];
    for (auto& l : last) k = std::copy(l.begin(), l.end(), f.begin() + k) - f.begin(); S.world.SetFarLamps(f.data(), f.size(), sizeof f[0], last[0].size(), last[1].size());
}
// A place was put into another state: what is there changes at once, nothing is loaded again
void ApplyPlaces() {
    if (!S.groups || S.places.empty()) return;
    auto q = std::make_shared<world_index::Groups>(*S.groups); q->start = world_index::InStates(q->hashes.size(), S.places, S.placeState);
    std::vector<uint8_t> changed(q->start.size()); for (size_t i = 0; i < changed.size() && i < S.groups->start.size(); i++) changed[i] = q->start[i] != S.groups->start[i];
    bool lamps = false, far_ = false, fx = false; using world_index::Span;
    for (auto& s : q->spans) if (s.group < changed.size() && changed[s.group]) { lamps |= s.of == Span::Lamp; far_ |= s.of == Span::FarLamp; fx |= s.of == Span::Effect; }
    S.groups = q; S.world.SetStates(q); auto count = [&](Span::Of of) { size_t n = 0; for (auto& s : q->spans) if (s.of == of) n = std::max(n, (size_t)s.first + s.count); return n; };
    if (lamps) S.world.lamps.Mark(ScriptMarks(Span::Lamp, count(Span::Lamp)));
    if (fx) S.world.particles.Mark(ScriptMarks(Span::Effect, count(Span::Effect)));
    if (far_ && S.world.HasFarLamps()) { S.world.DropFarLamps(); LoadFarLamps(); }
}

void LoadWorld(bool rebuild) {
    StartLog("asked for the map");
    if (S.worldLoading) return;
    if (!S.worldTile[0]) snprintf(S.worldTile, sizeof S.worldTile, "%s", kDefaultTile);
    S.worldLoading = true; S.worldErr.clear(); S.worldGen++; S.worldInflight = 0;
    int g = S.worldGen;
    auto later = [] {       // what the map can do without for a moment: asked for after it
    if (!S.world.HasWaterMap()) Ask("world_water", "", [](Reply& r) {
        if (r.ok) S.world.SetWaterMap(r.bin.data(), r.bin.size(), (int)r.head["width"].i64(), (int)r.head["height"].i64());
    });
    using world_index::Span;
    if (world_index::Lights l; S.world.lamps.empty() && world_index::ReadLights(IndexPaths(), l)) {
        const auto script = ScriptMarks(Span::Lamp, l.lights); for (size_t i = 0; i < l.lights; i++) { uint32_t h; uint8_t* at = &l.data[i * sizeof(Lamp) + offsetof(Lamp, hours)]; memcpy(&h, at, 4); h = (h & 0xFFFFFF) | (uint32_t)script[i] << 30; memcpy(at, &h, 4); }
        S.world.lamps.Set(l.data.data(), l.data.size(), l.lights, l.cuts);
    }
    LoadFarLamps();
    if (world_index::Windows w; !S.world.HasWindows() && world_index::ReadWindows(IndexPaths(), w)) { S.world.SetWindows(std::move(w)); if (S.groups) S.world.SetGroups(S.groups); }
    if (world_index::Rooms q; S.world.rooms.empty() && world_index::ReadRooms(IndexPaths(), q) && !q.names.empty()) {
        std::set<uint32_t> want; for (size_t i = 0; i < q.names.size(); i++) if (i % 3 < 2 && q.names[i]) want.insert(q.names[i]);
        std::string list; for (uint32_t h : want) list += (list.empty() ? "" : ",") + std::to_string(h);
        FromFiles("modifiers", "\"hashes\":[" + list + "]", [hashes = std::vector<uint32_t>(want.begin(), want.end())](rpf9::Archives& a, const world_index::Paths& p) { return timecycle_files::Modifiers(a, p.names, hashes); }, [q = std::move(q)](Reply& r) {
            if (!r.ok) return;
            auto& w = S.world; std::unordered_map<uint32_t, int> at; w.timecycle.modifiers.clear();
            for (auto& m : r.head["mods"].arr) {
                Sky::Modifier x; x.name = m["name"].str(); at[(uint32_t)m["hash"].i64()] = (int)w.timecycle.modifiers.size();
                for (auto& [k, v] : m["v"].obj) x.v[k] = (float)v.num();
                w.timecycle.modifiers.push_back(std::move(x));
            }
            static_assert(sizeof(WorldView::Room) == 80); const size_t n = q.names.size() / 3; w.rooms.resize(n);
            for (size_t i = 0; i < n; i++) {
                float f[20]; memcpy(f, &q.rows[i * 18], 72);
                for (int k = 0; k < 2; k++) { auto it = at.find(q.names[i * 3 + k]); f[18 + k] = it == at.end() ? -1.0f : (float)it->second; }
                memcpy((void*)&w.rooms[i], f, 80);
            }
        });
    }
    };
    if (S.world.timecycle.names().empty()) FromFiles("timecycle", "regions 9", [](rpf9::Archives& a, const world_index::Paths& p) { return timecycle_files::Weathers(a, p.names); }, [](Reply& r) {
        if (!r.ok) return;
        auto& w = S.world; w.timecycle.Load(r.head);
        char want[64] = "Sunny", t[16] = "";
        GetEnvironmentVariableA("TTPF_WEATHER", want, sizeof want);          // testing aids
        if (GetEnvironmentVariableA("TTPF_HOUR", t, sizeof t)) w.hour = (float)atof(t);
        if (GetEnvironmentVariableA("TTPF_LOD", t, sizeof t)) w.lodScale = (float)atof(t);
        for (size_t i = 0; i < w.timecycle.names().size(); i++) if (!_stricmp(w.timecycle.names()[i].c_str(), want)) w.weather = (int)i;
    });
    if (!S.world.clouds.Ready()) {
        auto data = std::make_shared<std::shared_ptr<Clouds::Data>>();
        S.fromFiles.push_back({std::async(std::launch::async, [p = IndexPaths(), data] { Reply r; try { rpf9::Archives a; a.Open(p.game, p.toc); a.Refresh(); *data = Clouds::Read(a); r.ok = true; } catch (std::exception& e) { r.ok = false; r.error = e.what(); } return r; }),
            [data](Reply& r) { StartLog(r.ok ? "clouds read" : r.error.c_str()); if (r.ok) S.world.clouds.Set(*data); else S.status = "Could not read the clouds: " + r.error; }});
    }
    auto put = [g](Reply& reply) {
        if (g != S.worldGen) return;
        if (!reply.ok) { S.worldLoading = false; S.worldErr = reply.error; return; }
        // 27 million records: put together on threads, the window stays alive
        auto kept = std::make_shared<Reply>(std::move(reply));
        const bool turned = S.world.invertRot;
        S.worldBuild = std::async(std::launch::async, [kept, g, turned, areas = ChosenAreas(), meshes = S.meshes, withSets = S.world.roomSets, groups = S.groups]() -> std::function<void()> {
        Reply& r = *kept;
        StartLog("map's index came");
        std::vector<WorldModel> models;
        for (auto& m : r.head["models"].arr) {
            WorldModel wm; wm.path = m["path"].str(); wm.name = m["name"].str(); wm.drawable = (int)m["drawable"].i64(); wm.sign = m["sign"].str();
            models.push_back(std::move(wm));
        }
        if (meshes) {
            auto base = [](const std::string& p) { return p.substr(p.rfind('/') + 1); };
            NativeMeshes::PlantPaths plants;
            for (auto& m : models) if (m.path.size() > 9 && !m.path.compare(m.path.size() - 9, 9, "_imposter")) { std::string x = base(m.path); x.resize(x.size() - 9); plants[x]; }
            for (auto& m : models) if (auto it = plants.find(base(m.path)); it != plants.end() && it->second.first.empty()) it->second = {m.path, m.drawable};
            for (auto it = plants.begin(); it != plants.end();) it = it->second.first.empty() ? plants.erase(it) : std::next(it);
            meshes->Plants(std::move(plants));
        }
        const size_t rec = 84;     // openvi_world.ENTITY: 17 floats + 4 ints
        const size_t irec = 80;    // openvi_world.INSTANCE: 12 + 1 + 6 floats + 1 int
        size_t n = (size_t)r.head["entities"].i64(), ni = (size_t)r.head["instances"].i64();
        // the index comes as its cache file (mapped, read once) or, as the reply's data
        struct Mapped {
            HANDLE fh = INVALID_HANDLE_VALUE, mh = nullptr; void* view = nullptr; size_t size = 0;
            void Open(const std::string& file) {
                if (file.empty()) return;
                fh = CreateFileW(Wide(file).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
                LARGE_INTEGER fsz{};
                if (fh != INVALID_HANDLE_VALUE && GetFileSizeEx(fh, &fsz) && fsz.QuadPart > 0) {
                    mh = CreateFileMappingW(fh, nullptr, PAGE_READONLY, 0, 0, nullptr);
                    if (mh) view = MapViewOfFile(mh, FILE_MAP_READ, 0, 0, 0);
                    if (view) size = (size_t)fsz.QuadPart;
                }
            }
            void Close() { if (view) UnmapViewOfFile(view); if (mh) CloseHandle(mh); if (fh != INVALID_HANDLE_VALUE) CloseHandle(fh); view = nullptr; mh = nullptr; fh = INVALID_HANDLE_VALUE; }
        } index, inner, bulbs, sets;
        std::string file = r.head["file"].str();
        const uint8_t* data = r.bin.data(); size_t size = r.bin.size();
        if (!file.empty()) { index.Open(file); data = (const uint8_t*)index.view; size = index.size; }
        // the interiors' entities, a file of their own: placed after the map's, before the instances
        inner.Open(r.head["interiors"]["file"].str());
        size_t nx = inner.view ? std::min((size_t)r.head["interiors"]["entities"].i64(), inner.size / rec) : 0;
        // ... and the lamps' bulbs (openvi_lights.BULB): matrix, lodDist, box, model, colour, inside
        const size_t brec = 88;
        bulbs.Open(r.head["bulbs"]["file"].str());
        size_t nb = bulbs.view ? std::min((size_t)r.head["bulbs"]["count"].i64(), bulbs.size / brec) : 0;
        // ... and what stands in the rooms' sets that are off, if asked for
        if (withSets) sets.Open(r.head["sets"]["file"].str());
        const size_t ns = sets.view ? std::min((size_t)r.head["sets"]["entities"].i64(), sets.size / rec) : 0;
        const size_t nmap = n, nin = n + nx, nrec = nin + ns; n += nx + ns + nb;
        std::vector<uint32_t> bulbColour(nb);
        auto unmap = [&] { index.Close(); inner.Close(); bulbs.Close(); sets.Close(); };
        if (!data || nmap * rec + ni * irec > size) { unmap(); return [file] { S.worldErr = file.empty() ? "short world data" : "could not read " + file; }; }
        std::vector<WorldEntity> ents(n); std::vector<WorldInstance> insts(ni); InstanceFile irecs;
        std::vector<WorldEntitySrc> src(n);
        ParallelRanges(nb, [&](size_t from, size_t to) { for (size_t i = from; i < to; i++) {
            const uint8_t* b = (const uint8_t*)bulbs.view + i * brec;
            WorldEntity& e = ents[nrec + i];
            float f[19]; int32_t k[3];
            memcpy(f, b, 76); memcpy(k, b + 76, 12);
            memcpy(e.m, f, 48); e.hasM = true; e.inside = k[2] != 0;
            e.lodDist = f[12]; e.childLod = 0; WorldInstanceBounds(e, f + 13, f + 16);
            e.model = k[0] < (int)models.size() ? k[0] : -1; e.children = 0; e.lodLevel = 0; e.parent = -1;
            bulbColour[i] = ((uint32_t)k[1] & 0xFFFFFFu) | (k[2] ? 2u : 1u) << 24;
        } });
        ParallelRanges(nrec, [&](size_t from, size_t to) { for (size_t i = from; i < to; i++) {
            const uint8_t* b = i < nmap ? data + i * rec : i < nin ? (const uint8_t*)inner.view + (i - nmap) * rec : (const uint8_t*)sets.view + (i - nin) * rec;
            WorldEntity& e = ents[i]; WorldEntitySrc& q = src[i];
            float f[17]; int32_t k[4];
            memcpy(f, b, 68); memcpy(k, b + 68, 16);
            memcpy(q.pos, f, 12); memcpy(q.rot, f + 3, 16); q.sxy = f[7]; q.sz = f[8]; e.lodDist = f[9]; e.childLod = f[10];
            memcpy(q.bmin, f + 11, 12); memcpy(q.bmax, f + 14, 12);
            e.m[3] = f[0]; e.m[7] = f[1]; e.m[11] = f[2];       // the rest of m: Derive
            e.model = k[0] < (int)models.size() ? k[0] : -1; e.children = k[1]; e.lodLevel = (int16_t)k[2]; e.parent = k[3];
            e.inside = i >= nmap;
        } });
        if (groups) for (auto& s : groups->spans) {
            using world_index::Span; const bool of = s.of == Span::Entity || s.of == Span::Bulb || (s.of == Span::Set && ns); if (!of) continue;
            const size_t at = s.first + (s.of == Span::Bulb ? nrec : s.of == Span::Set ? nin : 0), end = std::min(at + s.count, s.of == Span::Entity ? nin : s.of == Span::Set ? nrec : n);
            for (size_t i = at; i < end; i++) { ents[i].group = (uint16_t)(s.group + 1); ents[i].script = s.of == Span::Set ? 0 : groups->Mark(s); }
        }
        // the instances' matrices stay in the file
        if (file.empty()) { auto kept = std::make_shared<std::vector<uint8_t>>(std::move(r.bin)); data = kept->data(); irecs.held = kept; }
        else irecs.held = std::shared_ptr<void>(new Mapped(index), [](void* p) { ((Mapped*)p)->Close(); delete (Mapped*)p; });
        irecs.rec = data + nmap * rec; static_assert(InstanceFile::kRecord == 80);
        ParallelRanges(ni, [&](size_t from, size_t to) { for (size_t i = from; i < to; i++) {
            const uint8_t* b = data + nmap * rec + i * irec;
            WorldEntity e; WorldInstance& q = insts[i]; float box[6]; int32_t mi;
            irecs.Read(i, e.m, box); WorldInstanceBounds(e, box, box + 3); memcpy(&q.lodDist, b + 48, 4); memcpy(&mi, b + 76, 4);
            q.pos[0] = e.px(); q.pos[1] = e.py(); q.pos[2] = e.pz(); q.radius = e.radius; q.nearDist = 0; q.reach = MatrixReach(e.m);
            q.model = mi < (int)models.size() ? mi : -1;
        } });
        inner.Close(); bulbs.Close(); sets.Close();
        if (!file.empty()) VirtualUnlock((void*)data, size);          // read through once: out of the program's memory again (what is drawn comes back)
        for (auto& q : r.head["signs"].arr) {        // entities with texts of their own: a model each
            size_t e = (size_t)q[0].i64(); int m = (int)q[1].i64();
            if (e < n && m >= 0 && m < (int)models.size()) ents[e].model = m;
        }
        StartLog("records read");
        size_t bulbAt = nrec;
        if (!areas.empty()) {                        // only some tiles: what stands in them, and what stands for it from far away
            std::vector<uint8_t> in(ents.size()); std::vector<int32_t> to(ents.size(), -1); size_t k = 0, nk = 0, bk = 0;
            for (size_t i = 0; i < ents.size(); i++) for (auto& a : areas) if (ents[i].m[3] >= a.lo[0] && ents[i].m[3] < a.hi[0] && ents[i].m[7] >= a.lo[1] && ents[i].m[7] < a.hi[1]) in[i] = 1;
            for (size_t i = 0; i < ents.size(); i++) if (in[i]) for (int p = ents[i].parent; p >= 0 && p < (int)ents.size() && in[p] != 2; p = ents[p].parent) in[p] = 2;
            for (size_t i = 0; i < ents.size(); i++) {
                if (i == nrec) bk = k; if (!in[i]) continue; if (i >= nrec) bulbColour[k - bk] = bulbColour[i - nrec];
                to[i] = (int32_t)k; src[k] = src[i]; ents[k++] = ents[i];
            }
            nk = k; if (nrec == n) bk = k; bulbAt = bk; bulbColour.resize(nk - bk); src.resize(nk); ents.resize(k); for (auto& e : ents) e.children = 0;
            for (auto& e : ents) if (e.parent >= 0) { e.parent = to[e.parent]; if (e.parent >= 0) ents[e.parent].children++; }
            size_t ik = 0;
            for (size_t i = 0; i < ni; i++) for (auto& a : areas) if (insts[i].pos[0] >= a.lo[0] && insts[i].pos[0] < a.hi[0] && insts[i].pos[1] >= a.lo[1] && insts[i].pos[1] < a.hi[1]) { insts[ik++] = insts[i]; irecs.which.push_back((uint32_t)i); break; }
            insts.resize(ik); insts.shrink_to_fit(); ents.shrink_to_fit(); src.shrink_to_fit();
            n = nk; ni = ik;
        }
        BatchLodBands({ents, insts}, models);
        StartLog("distance bands");
        float mn[3], mx[3];
        for (int a = 0; a < 3; a++) { mn[a] = (float)r.head["min"][a].num(); mx[a] = (float)r.head["max"][a].num(); }
        if (r.head["area"].arr.size() == 2)          // home / outline: the tile itself, not every district map around it
            for (int a = 0; a < 2; a++) { mn[a] = (float)r.head["area"][0][a].num(); mx[a] = (float)r.head["area"][1][a].num(); }
        for (size_t i = 0; i < areas.size(); i++) for (int a = 0; a < 2; a++) { mn[a] = i ? std::min(mn[a], areas[i].lo[a]) : areas[i].lo[a]; mx[a] = i ? std::max(mx[a], areas[i].hi[a]) : areas[i].hi[a]; }
        auto built = std::make_shared<WorldView>();
        built->invertRot = turned;
        built->SetWorld(std::move(ents), std::move(src), std::move(models), mn, mx, std::move(insts), std::move(irecs));
        built->bulbFirst = bulbAt; built->bulbs = std::move(bulbColour);
        StartLog("tree and grid");
        return [kept, built, g, n, ni, nx, areas, groups] {
        if (g != S.worldGen) return;
        Reply& r = *kept;
        S.world.groups = groups; S.world.Adopt(*built);
        StartLog("map there");
        if (std::vector<effects::Placed> fx; S.meshes && effects::Read(IndexPaths(), fx)) {
            const size_t nfx = fx.size(); std::vector<std::string> paths; std::vector<int> which; for (auto& m : r.head["models"].arr) { paths.push_back(m["path"].str()); which.push_back((int)m["drawable"].i64()); }
            S.world.particles.Start(S.meshes); S.world.particles.Set(std::move(fx), std::move(paths), std::move(which), ScriptMarks(world_index::Span::Effect, nfx));
        }
        if (static bool first = true; std::exchange(first, false) && !S.worldCamSet && areas.empty()) S.world.SetCamera(-1100, -1130, 960, 46, -31);      // over the city, not over the whole state
        if (S.worldCamSet) S.world.SetCamera(S.worldCam[0], S.worldCam[1], S.worldCam[2], S.worldCam[3], S.worldCam[4]);
        if (std::exchange(S.stay, false)) S.world.SetCamera(S.stayAt[0], S.stayAt[1], S.stayAt[2], S.stayAt[3], S.stayAt[4]);
        std::string gfile = r.head["grass_file"].str();
        if (!gfile.empty()) { S.world.SetGrassFile(Wide(gfile)); std::vector<float> boxes; for (auto& a : areas) boxes.insert(boxes.end(), {a.lo[0], a.lo[1], a.hi[0], a.hi[1]}); S.world.KeepGrass(boxes); S.world.SetGroups(groups); }
        char t[160]; snprintf(t, sizeof t, "%zu entities, %zu instances, %zu models, %d maps%s", n, ni, S.world.models().size(),
                              (int)r.head["maps"].i64(), r.head["cached"].boolean() ? " (index from cache)" : "");
        S.worldInfo = t;
        if (nx) S.worldInfo += ", " + std::to_string(r.head["interiors"]["count"].i64()) + " interiors";
        if (S.world.grassBatches()) S.worldInfo += ", " + std::to_string(S.world.grassBatches()) + " grass batches";
        std::string ds;
        for (auto& d : r.head["districts"].arr) ds += (ds.empty() ? "" : ", ") + d.str();
        if (!ds.empty()) S.worldInfo += "\ndistricts: " + ds;
        };
        });
    };
    S.worldSteps.all = S.worldSteps.done = S.worldSteps.part = 0; S.worldSince = ImGui::GetTime();
    const world_index::Paths paths = IndexPaths(); std::error_code ec;
    if (!S.files || !fs::exists(paths.names, ec)) { S.worldLoading = false; S.worldErr = !S.files ? S.filesError : "The list of names (rpf9_names.tsv) is missing: set its folder in the settings."; return; }
    S.worldIndex = std::async(std::launch::async, [paths, rebuild]() -> Reply {
        Reply r;
        try { if (!rebuild) r = world_index::Kept(paths); if (!r.ok) r = world_index::Build(paths, &S.worldSteps); } catch (std::exception& e) { r = {}; r.error = e.what(); }
        return r;
    });
    S.worldIndexed = [g, put, later](Reply& r) { if (g != S.worldGen) return; const bool ok = r.ok; if (auto q = std::make_shared<world_index::Groups>(); ok && world_index::ReadGroups(IndexPaths(), *q)) {
            std::vector<world_index::Spot> places; world_index::ReadPlaces(IndexPaths(), places); if (places.size() != S.places.size()) S.placeState.clear(); S.places = std::move(places);
            if (!S.placeState.empty()) q->start = world_index::InStates(q->hashes.size(), S.places, S.placeState);
            S.groups = q;
        }
        put(r); if (ok) later(); };
}

int LoadThreads() { return g_loadThreadsArg > 0 ? g_loadThreadsArg : S.cfg.loadThreads > 0 ? S.cfg.loadThreads : DefaultLoadThreads(); }

static void WearSlider(WorldView& w) {
    ImGui::SetNextItemWidth(130);
    ImGui::SliderFloat("##wear", &w.wear, 0, 1, "Vehicle wear %.2f");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How worn boats, wrecks and car parts look.\nThe game rolls this for each vehicle; the map files do not store it.");
}

// the parts of a world_mesh reply; throws when the data does not match its description
static std::vector<WorldPart> ParseParts(Reply& r) {
    std::vector<WorldPart> parts;
    size_t off = 0; const uint8_t* b = r.bin.data(); size_t n = r.bin.size();
    auto take = [&](std::vector<float>& v, size_t count) {
        if (off + count * 4 > n) throw std::runtime_error("short data");
        v.resize(count); memcpy(v.data(), b + off, count * 4); off += count * 4;
    };
    for (auto& pi : r.head["parts"].arr) {
        WorldPart p; p.level = pi["level"].i32();
        size_t nv = (size_t)pi["vertices"].i64(), nt = (size_t)pi["triangles"].i64();
        p.hasUV = pi["uv"].boolean();
        std::string dh = pi["diffuse"].str();
        if (!dh.empty()) p.diffuse = strtoull(dh.c_str(), nullptr, 16);
        std::string oh = pi["overlay"].str();
        if (!oh.empty()) p.overlay = strtoull(oh.c_str(), nullptr, 16);
        p.overlayMode = pi["overlaymode"].num() != 0;
        auto& tm = pi["tintmask"].arr;
        if (tm.size() == 2) { p.tintMasked = (float)tm[0].num(); p.tintSharpen = (float)tm[1].num(); }
        auto& mo = pi["material"].arr;

        if (mo.size() == 16) for (int l = 0; l < 16; l++) p.one[l] = (float)mo[l].num();

        auto& de = pi["detail"].arr;
        if (de.size() == 48) {
            p.detail = true;
            for (int l = 0; l < 32; l++) p.detailK[l] = (float)de[l].num();
            for (int l = 0; l < 16; l++) p.detailTable[l] = (uint32_t)de[32 + l].i64();
        }
        auto& gl = pi["glow"].arr;
        if (gl.size() == 12) { p.glowMap = strtoull(pi["glowmap"].str().c_str(), nullptr, 16); for (int l = 0; l < 12; l++) p.glow[l] = (float)gl[l].num(); }
        std::string gs = pi["glowscreen"].str();
        if (!gs.empty()) p.glowScreen = strtoull(gs.c_str(), nullptr, 16);
        if (auto& sl = pi["glowslide"].arr; sl.size() == 3) { p.glowOver = strtoull(pi["glowover"].str().c_str(), nullptr, 16); for (int l = 0; l < 3; l++) p.glow[12 + l] = (float)sl[l].num(); p.glow[15] = 1; }
        if (pi["glowtint"].boolean()) p.glow[15] += 2;
        std::string me = pi["metalmap"].str();
        if (!me.empty()) p.metalMap = strtoull(me.c_str(), nullptr, 16);
        std::string m1 = pi["metalmap1"].str();
        if (!m1.empty()) p.metalMap1 = strtoull(m1.c_str(), nullptr, 16);
        std::string mh = pi["masktex"].str();
        if (!mh.empty()) p.maskTex = strtoull(mh.c_str(), nullptr, 16);
        std::string gh = pi["sdf"].str();
        if (!gh.empty()) p.sdf = strtoull(gh.c_str(), nullptr, 16);
        std::string nh = pi["noise"].str();
        if (!nh.empty()) p.noise = strtoull(nh.c_str(), nullptr, 16);
        size_t start = off;
        auto& ls = pi["layers"].arr;
        auto& ma = pi["mats"].arr;
        for (size_t l = 0; l < ma.size() && l < 4; l++) p.mats[l] = strtoull(ma[l].str().c_str(), nullptr, 16);
        auto& tc = pi["terrain"].arr;
        if (tc.size() == 64) for (int l = 0; l < 64; l++) p.terrain[l] = (float)tc[l].num();
        auto& tw = pi["twolayer"].arr;
        if (tw.size() == 32 || tw.size() == 64) { p.twoLayer = true; for (size_t l = 0; l < tw.size(); l++) p.terrain[l] = (float)tw[l].num(); }
        auto& mm = pi["matmaps"].arr;
        for (size_t l = 0; l < mm.size() && l < 2; l++) p.matMaps[l] = strtoull(mm[l].str().c_str(), nullptr, 16);
        std::string th = pi["tinttex"].str();
        if (!th.empty()) p.tintTex = strtoull(th.c_str(), nullptr, 16);
        for (size_t l = 0; l < ls.size() && l < 4; l++) p.layers[l] = strtoull(ls[l].str().c_str(), nullptr, 16);
        take(p.pos, nv * 3); take(p.nrm, nv * 3);
        if (p.hasUV) take(p.uv, nv * 2);
        if (pi["uv1"].boolean()) take(p.uv1, nv * 2);
        if (pi["uv2"].boolean()) take(p.uv2, nv * 2);
        p.paint = pi["paint"].boolean();
        p.fade = pi["fade"].boolean();
        p.valpha = pi["valpha"].boolean();
        p.adecal = pi["adecal"].boolean(); p.noShadow = pi["noshadow"].boolean();
        p.water = pi["water"].boolean();
        p.cable = pi["cable"].boolean();
        p.imposter = pi["imposter"].boolean();
        p.plain = pi["plain"].boolean();
        for (auto& x : pi["vehicle"].arr) p.vehicle.push_back((float)x.num());
        auto& vm = pi["vehiclemaps"].arr;
        for (size_t l = 0; l < vm.size() && l < 4; l++) p.vehicleMaps[l] = strtoull(vm[l].str().c_str(), nullptr, 16);
        auto& fw = pi["flow"].arr;
        if (fw.size() == 64) { for (int l = 0; l < 64; l++) p.terrain[l] = (float)fw[l].num(); p.flow = (int)p.terrain[63]; }
        auto& nm = pi["normals"].arr;
        for (size_t l = 0; l < nm.size() && l < 4; l++) p.normals[l] = strtoull(nm[l].str().c_str(), nullptr, 16);
        if (pi["weights"].boolean()) {
            if (off + nv * 4 > n) throw std::runtime_error("short weight data");
            p.weights.assign(b + off, b + off + nv * 4); off += nv * 4;
        }
        if (pi["tangent"].boolean()) {
            if (off + nv * 4 > n) throw std::runtime_error("short tangent data");
            p.tangents.assign((const int8_t*)b + off, (const int8_t*)b + off + nv * 4); off += nv * 4;
        }
        if (pi["tint"].boolean()) {
            if (off + nv * 4 > n) throw std::runtime_error("short tint data");
            p.tint.assign(b + off, b + off + nv * 4); off += nv * 4;
        }
        if (pi["tintoff"].boolean()) {
            size_t padded = (nv + 3) & ~(size_t)3;
            if (off + padded > n) throw std::runtime_error("short tint data");
            p.tintOff.assign(b + off, b + off + nv); off += padded;
        }
        if (auto& rm = pi["room"].arr; rm.size() == 24) {
            if (off + nv * 16 > n) throw std::runtime_error("short room data");
            for (int l = 0; l < 24; l++) p.roomK[l] = (float)rm[l].num();
            auto& rt = pi["roomtex"].arr; for (size_t l = 0; l < rt.size() && l < 3; l++) p.roomMaps[l] = strtoull(rt[l].str().c_str(), nullptr, 16);
            p.room.assign(b + off, b + off + nv * 16); off += nv * 16;
        }
        if (off + nt * 12 > n) throw std::runtime_error("short index data");
        p.idx.resize(nt * 3); memcpy(p.idx.data(), b + off, nt * 12); off += nt * 12;
        // native_mesh.cpp says how many bytes it wrote: a mismatch means it sends fields this build does
        // not know (scripts newer than the exe), and reading on would turn the mesh into garbage
        if (pi["bytes"].i64() && (size_t)pi["bytes"].i64() != off - start)
            throw std::runtime_error("mesh layout mismatch: rebuild the viewer");
        parts.push_back(std::move(p));
    }
    return parts;
}

void NativePool::Loop(int k) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        Job j; std::vector<std::vector<WorldPart>> old;
        {
            std::unique_lock<std::mutex> l(m); cv.wait(l, [&] { return quit || (k < limit && !jobs.empty()); });
            if (quit) return;
            old.swap(trash); j = std::move(jobs.front()); jobs.pop_front(); busy++;
        }
        old.clear(); Done d; d.gen = j.gen; d.model = j.model;
        try { Reply r = meshes->Mesh({j.path, j.drawable, -1, j.sign}); d.parts = ParseParts(r);
            static const char* skip = getenv("TTPF_SKIP"); if (skip && j.path.size() >= strlen(skip) && !j.path.compare(j.path.size() - strlen(skip), std::string::npos, skip)) d.parts.clear();      // testing aid: a model left out
            auto& u = r.head["until"].arr; for (size_t k = 0; k < 4 && k < u.size(); k++) d.until[k] = (float)u[k].num(); d.made = PackMesh(g_dev, d.parts, d.until, rays); d.lod = r.head["lod"].i32(); d.ok = true; } catch (std::exception& e) { d.parts.clear(); static const char* tell = getenv("TTPF_FAILED"); if (tell) { std::lock_guard<std::mutex> l(m); std::ofstream(tell, std::ios::app) << j.path << "\t" << j.drawable << "\t" << e.what() << "\n"; } }        // (testing aid)
        std::lock_guard<std::mutex> l(m); busy--; done.push_back(std::move(d));
    }
}

// models the program's own threads have read, some `ms` of them
static double TakeNative(double ms) {
    if (!S.native) return 0;
    const auto t0 = std::chrono::steady_clock::now(); double took = 0; NativePool::Done d;
    while (took < ms && S.native->Next(d)) {
        if (d.gen != S.worldGen) continue;
        if (d.ok) { S.worldInflight--; S.nativeDone++; S.world.OnMesh(d.model, std::move(d.parts), d.lod, d.until, std::move(d.made)); S.native->Trash(std::move(d.parts)); } else { S.worldInflight--; S.nativeFailed++; S.world.OnFailed(d.model); }
        took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    return took;
}

void PumpWorld() {
    if (!S.native) return;
    S.native->Threads(LoadThreads()); S.native->rays = rt::Available() && S.world.rtShadows;
    for (int room = S.native->Room(); room > 0; room--) {
        const int m = S.world.NextRequest(); if (m < 0) break;
        auto& wm = S.world.models()[m]; S.worldInflight++;
        S.native->Add({S.worldGen, m, wm.drawable, wm.path, wm.sign});
    }
}

// A map of the terrain tiles: click to choose which ones the world index covers.
void DrawTilePicker() {
    if (S.tilesOpen) { ImGui::OpenPopup("Tiles"); S.tilesOpen = false; }
    ImGui::SetNextWindowSize(ImVec2(620, 640), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Tiles", nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
    if (S.tiles.empty()) {
        ImGui::TextColored(C_DIM, S.tilesAsked ? "Reading the tile list..." : "No tiles");
    } else {
        // mark the tiles of the current field
        std::string cur = S.worldTile;
        float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
        for (auto& t : S.tiles) for (int a = 0; a < 2; a++) { lo[a] = std::min(lo[a], t.mn[a]); hi[a] = std::max(hi[a], t.mx[a]); }
        ImVec2 avail = ImGui::GetContentRegionAvail(); avail.y = std::max(100.0f, avail.y - 130);
        float sc = std::min(avail.x / (hi[0] - lo[0]), avail.y / (hi[1] - lo[1]));
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        int maxMaps = 1; for (auto& t : S.tiles) maxMaps = std::max(maxMaps, t.maps);
        int selMaps = 0, selCount = 0;
        float bottom = p0.y;
        for (size_t i = 0; i < S.tiles.size(); i++) {
            auto& t = S.tiles[i];
            ImVec2 a(p0.x + (t.mn[0] - lo[0]) * sc + 1, p0.y + (hi[1] - t.mx[1]) * sc + 1), b(p0.x + (t.mx[0] - lo[0]) * sc - 1, p0.y + (hi[1] - t.mn[1]) * sc - 1);
            ImGui::SetCursorScreenPos(a);
            ImGui::PushID((int)i);
            if (ImGui::InvisibleButton("t", ImVec2(b.x - a.x, b.y - a.y))) t.sel = !t.sel;
            bool hov = ImGui::IsItemHovered();
            if (hov) ImGui::SetTooltip("%s\n%d maps\nx %.0f..%.0f  y %.0f..%.0f", t.name.c_str() + t.name.rfind('/') + 1, t.maps, t.mn[0], t.mx[0], t.mn[1], t.mx[1]);
            ImGui::PopID();
            float k = 0.25f + 0.75f * t.maps / (float)maxMaps;
            ImU32 fill = t.sel ? IM_COL32(70, 150, 230, 255) : IM_COL32((int)(40 + 50 * k), (int)(60 + 90 * k), (int)(50 + 40 * k), 255);
            dl->AddRectFilled(a, b, fill);
            if (hov) dl->AddRect(a, b, IM_COL32(255, 255, 255, 200), 0.0f, 0, 2.0f);
            if (t.sel) { selMaps += t.maps; selCount++; }
            bottom = std::max(bottom, b.y);
        }
        // origin cross: the city is around (0, 0)
        ImVec2 o(p0.x + (0 - lo[0]) * sc, p0.y + (hi[1] - 0) * sc);
        dl->AddLine(ImVec2(o.x - 6, o.y), ImVec2(o.x + 6, o.y), IM_COL32(255, 200, 80, 255), 2.0f);
        dl->AddLine(ImVec2(o.x, o.y - 6), ImVec2(o.x, o.y + 6), IM_COL32(255, 200, 80, 255), 2.0f);
        ImGui::SetCursorScreenPos(ImVec2(p0.x, bottom + 10));
        ImGui::Text("%d tiles selected, %d terrain maps (the city districts over them are added too)", selCount, selMaps);
        ImGui::TextColored(C_DIM, "Building an index reads every map once: 4 central tiles take about 3 minutes and 5 GB of memory.");
        ImGui::BeginDisabled(selCount == 0);
        if (ImGui::Button("Load selected", ImVec2(140, 0))) {
            std::string list;
            for (auto& t : S.tiles) if (t.sel) list += (list.empty() ? "" : ";") + t.name;
            snprintf(S.worldTile, sizeof S.worldTile, "%s", list.c_str());
            ImGui::CloseCurrentPopup();
            LoadWorld(false);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Load all tiles", ImVec2(140, 0))) {
            snprintf(S.worldTile, sizeof S.worldTile, "all");
            ImGui::CloseCurrentPopup();
            LoadWorld(false);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Every terrain tile and city district. The first build takes about a minute; then it loads\n"
                              "from the cache (6 GB on the disk). The viewer holds ~2 GB for it.");
        ImGui::SameLine();
        if (ImGui::Button("Clear")) for (auto& t : S.tiles) t.sel = false;
        ImGui::SameLine();
    }
    if (ImGui::Button("Close")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void OpenTilePicker() {
    S.tilesOpen = true;
    auto mark = [] {
        std::string cur = std::string(";") + S.worldTile + ";";
        bool all = cur == ";all;";
        for (auto& t : S.tiles) t.sel = all || cur.find(";" + t.name + ";") != std::string::npos;
    };
    if (!S.tiles.empty()) { mark(); return; }
    if (S.tilesAsked) return;
    S.tilesAsked = true;
    Ask("world_tiles", "", [mark](Reply& r) {
        S.tilesAsked = false;
        if (!r.ok) return;
        for (auto& t : r.head["tiles"].arr) {
            State::TileInfo ti;
            ti.name = t["name"].str(); ti.maps = (int)t["maps"].i64(); ti.sel = false;
            for (int a = 0; a < 2; a++) { ti.mn[a] = (float)t["min"][a].num(); ti.mx[a] = (float)t["max"][a].num(); }
            S.tiles.push_back(ti);
        }
        mark();
    });
}

#include "project_recovery.h"
#include "editor_ui.h"


#include "editor_collision_ui.h"
#include "editor_collision_draw.h"
#include "collision_gpu_ui.h"
void ModelOpenPath(const std::string& path);
static void OpenCollisionModel(const editor::Collision& c);
#include "interior_ui.h"
#include "interior_viewport_ui.h"
#include "project_explorer_ui.h"


void DrawWorldToolbar() {
    WorldView& w = S.world;
    if (!S.worldTile[0]) snprintf(S.worldTile, sizeof S.worldTile, "%s", kDefaultTile);
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(C_DIM, "Tile"); ImGui::SameLine();
    ImGui::SetNextItemWidth(std::clamp(ImGui::GetContentRegionAvail().x-260.f,100.f,380.f)); ImGui::InputText("##tile", S.worldTile, sizeof S.worldTile);
    ImGui::SameLine(); ImGui::BeginDisabled(S.worldLoading || !S.files);
    if (ImGui::Button("Tiles...")) OpenTilePicker();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Choose the terrain tiles to load on a map");
    ImGui::SameLine();
    if (ImGui::Button(w.empty() ? "Load" : "Reload")) LoadWorld(false);
    ImGui::SameLine(); if (ImGui::Button("Rebuild index")) LoadWorld(true);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Reads the tile's map data again instead of the cached index");
    ImGui::EndDisabled();
    static bool pickerEnv = GetEnvironmentVariableW(L"TTPF_OPEN_TILES", nullptr, 0) > 0;   // testing aid
    if (pickerEnv && S.files && !w.empty()) { pickerEnv = false; OpenTilePicker(); }
    DrawTilePicker();
    ImGui::TextColored(C_DIM, "Time"); ImGui::SameLine(); ImGui::SetNextItemWidth(220);
    {
        char clock[16]; int mins = std::clamp((int)(w.hour * 60 + 0.5f), 0, 1439); snprintf(clock, sizeof clock, "%02d:%02d", mins / 60, mins % 60);
        ImGui::SliderFloat("##hour", &w.hour, 0, 23.99f, clock);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Time of day: the game's own sky, sun and haze settings for this hour");
        auto& names = w.timecycle.names();
        ImGui::SameLine(); ImGui::TextColored(C_DIM, "Weather"); ImGui::SameLine(); ImGui::SetNextItemWidth(200);
        ImGui::BeginDisabled(names.empty());
        if (ImGui::BeginCombo("##weather", w.weather < (int)names.size() ? names[w.weather].c_str() : "-")) {
            for (int i = 0; i < (int)names.size(); i++) if (ImGui::Selectable(names[i].c_str(), i == w.weather)) w.weather = i;
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Light, sky, clouds, rain and wet ground of one of the game's weathers");
    }
    ImGui::SameLine(); if (ImGui::Button("Home (H)")) w.Home();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Above the middle of what is loaded, looking down at it");

}

void DrawWorld() {
    WorldView& w = S.world;
    if(!w.empty()) { world_editor_ui::Tick(w); w.collisionPicking=collision_ui::Mode()!=0; collision_ui::Native().enabled=(collision_ui::ShowNative() || collision_ui::ShowInterior()) && collision_ui::Mode()!=0; collision_ui::Native().Tick(S.meshes,IndexPaths(),w.cam,ImGui::GetTime(),w.yaw,w.pitch,ImGui::GetIO().DisplaySize.x/std::max(1.f,ImGui::GetIO().DisplaySize.y)); }
    ImVec2 p0 = ImGui::GetCursorScreenPos(), sz = ImGui::GetContentRegionAvail();
    if (sz.x < 20 || sz.y < 20) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (w.empty()) {
        ImGui::Dummy(sz);
        std::string msg = S.worldLoading ? "Opening the map..."
                        : !S.worldErr.empty() ? "Could not load the tile: " + S.worldErr
                        : "Press Load to stream this tile's map. Models are placed from the tile's map data (pres.v73).";
        if (const int part = S.worldSteps.part, all = std::max(1, (int)S.worldSteps.all), done = S.worldSteps.done; S.worldLoading && part) {       // the first start with this version of the game
            const char* what[3] = {"Step 1 of 3: listing the game's files", "Step 2 of 3: reading the map", "Step 3 of 3: writing the index"};
            msg = std::string("Preparing the map. This is done once and takes about a minute.\n\n") + what[std::clamp(part, 1, 3) - 1] + (part == 2 ? "  " + std::to_string(done * 100ll / all) + "%" : "") + "\n" + std::to_string((int)(ImGui::GetTime() - S.worldSince)) + " s";
            ImGui::SetCursorScreenPos(ImVec2(p0.x + sz.x / 2 - 200, p0.y + sz.y / 2 + 60)); ImGui::ProgressBar(part == 2 ? (float)done / all : -1.0f * (float)ImGui::GetTime(), ImVec2(400, 10), "");
        }
        CenterMessage(dl, p0, sz, msg, S.worldErr.empty() ? IM_COL32(200, 205, 215, 255) : IM_COL32(230, 100, 107, 255));
        return;
    }
    w.collisionPass=collision_ui::Mode()!=0; w.collectCollisionCandidates=collision_ui::Mode()!=0 && collision_ui::ShowEmbedded();
    auto& bench=collision_bench::Current();
    w.cameraLocked=bench.Active();
    if(w.cameraLocked) { memcpy(w.cam,bench.cam,sizeof(w.cam)); w.yaw=bench.yaw; w.pitch=bench.pitch; }
    collision_ui::PrepareGpu(w,sz.x/std::max(1.f,sz.y));
    recovery_ui::Recovery().Tick(w.project);
    project_explorer_ui::TickImports(w);
    w.Draw(sz.x, sz.y); collision_ui::UpdateInstances(w,S.meshes,IndexPaths().cache,ImGui::GetTime());
    if(bench.Active()) {
        auto stats=bench.phase?collision_gpu::GetStats():collision_gpu::Stats{};
        bench.Tick(ImGui::GetIO().DeltaTime*1000.,stats,collision_gpu::LocalUsage());
        if(!bench.Active()) collision_ui::Mode()=bench.oldMode;
    } collision_ui::Draw(w,p0,sz); if(w.interiorTool) interior_viewport_ui::Draw(w,p0,sz); else if(w.collisionPicking) { if(collision_ui::Selected()>=0) world_editor_ui::Gizmo(w,p0,sz,collision_ui::Selected(),collision_ui::AnchorIndex()==collision_ui::Selected()?&collision_ui::AnchorPoint():nullptr); } else world_editor_ui::Gizmo(w,p0,sz); static const bool film = getenv("TTPF_FILM") != nullptr; if (film) return;      // (no text in the picture)

}

void ModelOpenPath(const std::string& path);
void Draw3D() {
    Preview& p = S.pv;
    if (!p.ready) { ImGui::TextColored(C_DIM, p.loading ? "Loading..." : "Pick a model, collision bounds (v6) or navmesh (v79)."); return; }
    if (!p.isMesh) { ImGui::TextColored(C_DIM, "This member cannot be shown in 3D (version %d).", S.nodes[p.node].version); return; }
    RequestMesh();
    static bool toModel = GetEnvironmentVariableW(L"TTPF_TO_MODEL", nullptr, 0) > 0;     // testing aid: presses the button
    if (toModel) { toModel = false; ModelOpenPath(S.nodes[p.node].path); }
    // araç çubuğu
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(C_DIM, "LOD"); ImGui::SameLine(); ImGui::SetNextItemWidth(70);
    char lodName[16]; snprintf(lodName, sizeof lodName, "%d / %d", S.lod, p.lods);
    if (ImGui::BeginCombo("##lod", lodName)) {
        for (int i = 0; i < p.lods; i++) { char b[16]; snprintf(b, sizeof b, "%d", i); if (ImGui::Selectable(b, i == S.lod)) { S.lod = i; RequestMesh(); } }
        ImGui::EndCombo();
    }
    ImGui::SameLine(); ImGui::TextColored(C_DIM, "Shading"); ImGui::SameLine(); ImGui::SetNextItemWidth(120);
    ImGui::Combo("##sh", &S.mesh.shade, "Textured\0Plain gray\0Part colors\0Normals\0UV checker\0");
    if (S.mesh.shade == SHADE_TEXTURED) {
        ImGui::SameLine(); ImGui::Checkbox("Alpha test", &S.mesh.alphaTest);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Hide pixels whose diffuse alpha is below 0.3 (decals, grilles, glass edges)");
    }
    ImGui::SameLine(); ImGui::Checkbox("Wireframe", &S.mesh.wire);
    ImGui::SameLine(); ImGui::Checkbox("Grid", &S.mesh.grid);
    ImGui::SameLine(); ImGui::Checkbox("Bounding box", &S.mesh.showBounds);
    ImGui::SameLine(); ImGui::Checkbox("Cull back faces", &S.mesh.backfaceCull);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Hide back faces (to check face orientation)");
    ImGui::SameLine(); if (ImGui::Button("Fit")) S.mesh.Fit();
    if (int v = S.nodes[p.node].version; v == 2 || v == 3 || v == 4) {
        ImGui::SameLine(); if (ImGui::Button("Open in Model viewer")) ModelOpenPath(S.nodes[p.node].path);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("With the materials the World view uses");
    }
    ImGui::SameLine(); ImGui::BeginDisabled(S.mesh.empty()); if (ImGui::Button("Save OBJ")) SaveObj(); ImGui::EndDisabled();

    ImVec2 p0 = ImGui::GetCursorScreenPos(), sz = ImGui::GetContentRegionAvail();
    if (sz.x < 20 || sz.y < 20) return;
    // diffuse textures from the ttdb atlases
    int withTex = 0, loaded = 0, missing = 0;
    for (auto& q : S.mesh.parts()) {
        if (!q.diffuse) continue;
        withTex++;
        q.tex = nullptr;     // asked again every frame: the atlas cache may evict textures nobody draws
        if (!q.texFailed && S.mesh.shade == SHADE_TEXTURED) q.tex = atlas::Get(q.diffuse, &q.texFailed);
        loaded += q.tex != nullptr; missing += q.texFailed;
    }
    S.mesh.Draw(sz.x, sz.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    char st[160];
    snprintf(st, sizeof st, "%d parts   %zu vertices   %zu triangles", (int)S.mesh.parts().size(), S.mesh.totalVerts(), S.mesh.totalTris());
    dl->AddText(ImVec2(p0.x + 10, p0.y + 8), IM_COL32(200, 205, 215, 220), st);
    if (S.mesh.shade == SHADE_TEXTURED && !S.mesh.empty()) {
        auto as = atlas::state();
        if (as == atlas::Scanning) snprintf(st, sizeof st, "Indexing texture atlases (data\\ttdb)...");
        else if (as == atlas::Failed) snprintf(st, sizeof st, "Texture atlases unavailable: %s", atlas::error().c_str());
        else if (!withTex) snprintf(st, sizeof st, "No diffuse texture references in this model");
        else snprintf(st, sizeof st, "Diffuse textures: %d of %d parts%s%s", loaded, withTex,
                      missing ? "   (" : "", missing ? (std::to_string(missing) + " not in the atlases; drawn gray)").c_str() : "");
        dl->AddText(ImVec2(p0.x + 10, p0.y + 26), as == atlas::Failed ? IM_COL32(230, 100, 107, 230) : IM_COL32(150, 156, 166, 220), st);
    }
    dl->AddText(ImVec2(p0.x + 10, p0.y + sz.y - 24), IM_COL32(140, 146, 156, 200), "Left drag: orbit   Right/middle (or Shift+left): pan   Wheel: zoom   Double-click / F: fit");
    if (S.meshLoading) CenterMessage(dl, p0, sz, "Reading model...", IM_COL32(200, 205, 215, 255));
    else if (!S.meshErr.empty()) CenterMessage(dl, p0, sz, "Could not read model: " + S.meshErr, IM_COL32(230, 100, 107, 255));
    else if (S.mesh.empty() && S.meshFor >= 0) CenterMessage(dl, p0, sz, "No geometry at this LOD.", IM_COL32(200, 205, 215, 255));
}

// ------------------------------------------------------------------ model viewer
static std::string ModelLabel(const WorldModel& m) {
    std::string file = m.path.substr(m.path.rfind('/') + 1);      // npos + 1 = 0: the whole path
    return m.drawable >= 0 && !m.name.empty() && m.name != file ? file + ":" + m.name : file;
}
static void ModelFrame() {
    S.mv.Frame(S.mvMin, S.mvMax, S.mvCam[0], S.mvCam[1]);
    if (S.mvCam[2] > 0) S.mv.orbitDist = S.mvCam[2];
    if (S.mvCamSet) memcpy(S.mv.target, S.mvCam + 3, 12);
}
// (re)loads the chosen model with the chosen LOD and text; reframe: point the camera at it
static void ModelLoad(bool reframe) {
    if (S.mvModel.path.empty()) return;
    int g = ++S.mvGen;
    S.mvLoading++; S.mvErr.clear();
    std::string args = "\"path\":" + json::Quote(S.mvModel.path) + ",\"drawable\":" + std::to_string(S.mvModel.drawable) + ",\"lod\":" + std::to_string(S.mvLod) +
                       (S.mvSign.empty() ? "" : ",\"sign\":" + json::Quote(S.mvSign)) + ",\"sample\":" + std::to_string(S.mvSample) + ",\"text\":" + json::Quote(S.mvText) + (S.mvStandins ? ",\"standins\":true" : "");
    Ask("model_mesh", args, [g, reframe](Reply& r) {
        S.mvLoading--;
        if (g != S.mvGen) return;
        S.mvExportParts.clear(); S.mvParts.clear(); S.mvLods.clear(); S.mvDrawables.clear(); S.mvTexts.clear(); S.mvVerts = S.mvTris = 0;
        std::vector<WorldPart> parts;
        try { if (r.ok) parts = ParseParts(r); else S.mvErr = r.error; } catch (std::exception& e) { S.mvErr = e.what(); }
        for (auto& v : r.head["lods"].arr) S.mvLods.push_back(v.i32());
        for (auto& v : r.head["drawables"].arr) S.mvDrawables.push_back(v.str());
        for (auto& v : r.head["texts"].arr) S.mvTexts.push_back(v.str());
        if (!S.mvSign.empty()) { S.mvSign.clear(); S.mvSample = r.head["sample"].i32(); }
        S.mvLodShown = r.head["lod"].i32(); S.mvBoards = r.head["boards"].i32(); S.mvHidden = r.head["hidden"].i32();
        if (parts.empty()) { S.mv.Clear(); if (S.mvErr.empty()) S.mvErr = "No geometry in this model."; return; }
        float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
        for (size_t i = 0; i < parts.size(); i++) {
            auto& p = parts[i]; auto& pi = r.head["parts"].arr[i];
            for (size_t v = 0; v < p.pos.size(); v++) if (std::isfinite(p.pos[v])) { mn[v % 3] = std::min(mn[v % 3], p.pos[v]); mx[v % 3] = std::max(mx[v % 3], p.pos[v]); }
            State::ModelPart q;
            q.shader = pi["shader"].str(); q.verts = pi["vertices"].i32(); q.tris = pi["triangles"].i32(); q.mask = pi["mask"].i32(0xFF);
            std::string txt = pi["text"].str();
            q.what = !txt.empty() ? "text \"" + txt + "\"" : p.layers[0] ? (p.paint ? "paint layers" : "terrain layers") : p.sdf ? "lettering" : p.diffuse ? "diffuse" : "no texture";
            if (p.overlay) q.what += p.overlayMode ? " + overlay blend" : " + overlay";
            if (p.valpha) q.what += " + vertex alpha";
            if (p.tintMasked > 0) q.what += " + masked palette"; else if (pi["palette"].boolean()) q.what += " + palette";
            auto tex = [&](const char* n, uint64_t h) { if (h) { char b[64]; snprintf(b, sizeof b, "%s%-8s %016llx", q.textures.empty() ? "" : "\n", n, (unsigned long long)h); q.textures += b; } };
            tex("diffuse", p.diffuse); for (int l = 0; l < 4; l++) tex("layer", p.layers[l]);
            if (p.twoLayer) for (int l = 0; l < 4; l++) tex(l & 1 ? "mask" : "layer", p.mats[l]);
            tex("overlay", p.overlay); tex("glyphs", p.sdf); tex("mask", p.maskTex); tex("metal", p.metalMap); tex("lookup", p.noise); tex("tint", p.tintTex);
            for (int l = 0; l < 4; l++) tex("normal", p.normals[l]);
            S.mvVerts += q.verts; S.mvTris += q.tris;
            MeshPart exported; exported.name="part_"+std::to_string(i);
            exported.pos=p.pos; exported.nrm=p.nrm; exported.uv=p.uv; exported.idx=p.idx;
            exported.hasUV=p.hasUV && p.uv.size()>=p.pos.size()/3*2;
            exported.diffuse=p.diffuse ? p.diffuse : p.layers[0] ? p.layers[0] : p.twoLayer ? p.mats[0] : 0;
            // Approximate the game palette with a representative per-part tint.
            if(p.paint && pi["palette"].boolean() && p.weights.size()>=4) {
                double rgb[3]={}; size_t count=p.weights.size()/4;
                for(size_t v=0;v<count;v++) for(int c=0;c<3;c++) {
                    double value=p.weights[v*4+1+c];
                    if(p.twoLayer && p.tint.size()>=v*4+3) {
                        double blend=p.weights[v*4]/255.0;
                        value=value*(1-blend)+p.tint[v*4+c]*blend;
                    }
                    rgb[c]+=value;
                }
                uint32_t tint=0;
                for(int c=0;c<3;c++) tint=(tint<<8)|(uint32_t)std::clamp((int)(rgb[c]/count+0.5),0,255);
                exported.exportTint=tint;
            }
            S.mvExportParts.push_back(std::move(exported));
            S.mvParts.push_back(std::move(q));
        }
        for (int a = 0; a < 3; a++) if (mn[a] > mx[a]) mn[a] = mx[a] = 0;
        memcpy(S.mvMin, mn, 12); memcpy(S.mvMax, mx, 12);
        std::vector<WorldEntity> ents(1); std::vector<WorldEntitySrc> src(1); std::vector<WorldModel> models(1);
        WorldEntity& e = ents[0]; e = WorldEntity{};
        e.lodDist = 1e9f; e.childLod = 0; e.model = 0; e.parent = -1; e.children = 0; e.lodLevel = 0;
        WorldEntitySrc& q = src[0]; q = WorldEntitySrc{}; q.rot[3] = 1; q.sxy = q.sz = 1; memcpy(q.bmin, mn, 12); memcpy(q.bmax, mx, 12);
        models[0].path = S.mvModel.path; models[0].name = S.mvModel.name; models[0].drawable = S.mvModel.drawable;
        float keep[3] = {S.mv.yaw, S.mv.pitch, 0};
        S.mv.SetWorld(std::move(ents), std::move(src), std::move(models), mn, mx);
        S.mv.yaw = keep[0]; S.mv.pitch = keep[1];
        S.mv.OnMesh(0, std::move(parts), S.mvLodShown);
        if (reframe) ModelFrame();
    }, "model_mesh");
}
static bool showingCollisionModel=false;
static void EnsureModelViewer() {
    if(!S.mvInit && g_dev && g_ctx) {
        S.mv.Init(g_dev,g_ctx); S.mvInit=true;
        S.mv.orbit=true; S.mv.allowRt=S.mv.rtShadows=false;
        S.mv.fog=S.mv.water=S.mv.grass=false;
    }
}
static void ModelOpen(const State::ModelRow& row, const std::string& sign = "") {
    showingCollisionModel=false;
    S.mvModel = row; S.mvSign = sign; S.mvLod = 0; S.mvSample = 0; S.mvText[0] = 0;
    S.mvCamSet = false; S.mvCam[2] = 0;                    // the command line's camera was for its own model
    ModelLoad(true);
}
static void ModelFind(bool openFirst) {
    if (!S.mvFind[0] || S.mvFinding) return;
    S.mvFinding = true; S.mvOpenFirst = openFirst; S.mvFound = "Searching...";
    Ask("model_find", "\"text\":" + json::Quote(S.mvFind) + (S.mvAll ? ",\"all\":true" : ""), [](Reply& r) {
        S.mvFinding = false; S.mvRows.clear();
        if (!r.ok) { S.mvFound = "Search error: " + r.error; return; }
        for (auto& row : r.head["rows"].arr) S.mvRows.push_back({row["name"].str(), row["path"].str(), row["drawable"].i32(-1)});
        S.mvFound = S.mvRows.empty() ? "No model with this name." : std::to_string(S.mvRows.size()) + (r.head["more"].boolean() ? "+ models (first shown)" : " models");
        if (S.mvOpenFirst && !S.mvRows.empty()) {
            State::ModelRow row = S.mvRows[0];
            S.mvModel = row; ModelLoad(true);          // keeps the LOD and text the command line asked for
        }
    }, "model_find");
}
void ModelOpenPath(const std::string& path) {
    size_t sl = path.rfind('/');
    snprintf(S.mvFind, sizeof S.mvFind, "%s", path.substr(sl == std::string::npos ? 0 : sl + 1).c_str());
    ModelOpen({S.mvFind, path, -1});
    S.world.pickNew = false;                // asked for by name: the world view's choice waits for its next click
    g_modelRequest = true;
}
// Display the selected collision geometry in the existing orbit viewer.
static void OpenCollisionModel(const editor::Collision& c) {
    if(!c.geometry || c.geometry->indices.empty() || !g_dev || !g_ctx) return;
    EnsureModelViewer();
    const auto& g=*c.geometry;
    ++S.mvGen; S.mvExportParts.clear(); // discard any outstanding model request
    showingCollisionModel=true;
    S.mvModel={c.name,c.nativeSource,-1};
    S.mvParts.clear(); S.mvLods.clear(); S.mvDrawables.clear(); S.mvTexts.clear();
    S.mvLods.push_back(0); S.mvLod=S.mvLodShown=0; S.mvHidden=0; S.mvVerts=g.vertices.size(); S.mvTris=g.indices.size()/3;
    WorldPart p; p.idx=g.indices;
    p.pos.reserve(g.vertices.size()*3); p.nrm.assign(g.vertices.size()*3,0);
    for(auto v:g.vertices) for(float x:v) p.pos.push_back(x);
    for(size_t i=0;i+2<p.idx.size();i+=3) {
        auto a=p.idx[i],b=p.idx[i+1],d=p.idx[i+2];
        if(a>=g.vertices.size() || b>=g.vertices.size() || d>=g.vertices.size()) continue;
        float u[3],v[3],n[3];
        for(int k=0;k<3;k++) { u[k]=g.vertices[b][k]-g.vertices[a][k]; v[k]=g.vertices[d][k]-g.vertices[a][k]; }
        for(int k=0;k<3;k++) n[k]=u[(k+1)%3]*v[(k+2)%3]-u[(k+2)%3]*v[(k+1)%3];
        for(auto j:{a,b,d}) for(int k=0;k<3;k++) p.nrm[j*3+k]+=n[k];
    }
    for(size_t i=0;i<p.nrm.size();i+=3) {
        float len=sqrtf(p.nrm[i]*p.nrm[i]+p.nrm[i+1]*p.nrm[i+1]+p.nrm[i+2]*p.nrm[i+2]);
        if(len>1e-8f) for(int k=0;k<3;k++) p.nrm[i+k]/=len;
    }
    std::vector<WorldPart> parts; parts.push_back(std::move(p));
    S.mvParts.push_back({"Collision","Collision geometry","",(int)S.mvVerts,(int)S.mvTris,255});
    memcpy(S.mvMin,g.lo.data(),12); memcpy(S.mvMax,g.hi.data(),12);
    std::vector<WorldEntity> ents(1); std::vector<WorldEntitySrc> src(1); std::vector<WorldModel> models(1);
    ents[0]=WorldEntity{}; ents[0].lodDist=1e9f; ents[0].model=0; ents[0].parent=-1;
    src[0]=WorldEntitySrc{}; src[0].rot[3]=1; src[0].sxy=src[0].sz=1;
    memcpy(src[0].bmin,S.mvMin,12); memcpy(src[0].bmax,S.mvMax,12);
    models[0].name=c.name; models[0].path=c.nativeSource;
    S.mv.SetWorld(std::move(ents),std::move(src),std::move(models),S.mvMin,S.mvMax);
    S.mv.OnMesh(0,std::move(parts),0); S.mvCam[2]=0; S.mvCamSet=false; ModelFrame();
    g_modelRequest=true;
}
// the object chosen in the world view, alone in the list
static void ModelOpenPicked() {
    WorldView& w = S.world;
    w.pickNew = false;
    if (w.hitSel < 0 || w.hitSel >= (int)w.hits.size()) return;
    const WorldModel& m = w.models()[w.hits[w.hitSel].model];
    State::ModelRow row{ModelLabel(m), m.path, m.drawable};
    snprintf(S.mvFind, sizeof S.mvFind, "%s", row.name.c_str());
    S.mvRows.assign(1, row); S.mvFound = "Picked in the World view";
    ModelOpen(row, m.sign);
}
static void DrawPicked() {
    WorldView& w = S.world;
    SectionTitle("SELECTED OBJECT");
    if (w.hitSel < 0 || w.hitSel >= (int)w.hits.size()) {
        ImGui::PushTextWrapPos(0); ImGui::TextColored(C_DIM, "Right click an object to see what it is."); ImGui::PopTextWrapPos();
        return;
    }
    const WorldHit& q = w.hits[w.hitSel];
    const WorldModel& m = w.models()[q.model];
    std::string name = ModelLabel(m);
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(C_ACC, "%s", name.c_str());
    ImGui::TextColored(C_DIM, "%s", m.path.c_str());
    ImGui::PopTextWrapPos();
    if (ImGui::Button("Open in Model viewer")) { w.pickNew = true; g_modelRequest = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The Model tab shows it too");
    ImGui::SameLine(); if (ImGui::Button("Copy name")) ImGui::SetClipboardText(name.c_str());
    ImGui::SameLine(); bool clear = ImGui::Button("Clear");
    float sc[3];
    for (int c = 0; c < 3; c++) sc[c] = sqrtf(q.m[c] * q.m[c] + q.m[4 + c] * q.m[4 + c] + q.m[8 + c] * q.m[8 + c]);
    WorldEntity own; const WorldEntity* e = nullptr; if (q.entity >= 0 && q.entity < (int)w.entityCount()) { own = w.Entity(q.entity); e = &own; }
    if (ImGui::BeginTable("picked", 2)) {
        ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed, 80); ImGui::TableSetupColumn("v");
        KV("Type", "%s", !e ? "grass batch plant" : e->hasM && e->lodLevel == 0 ? "a lamp's bulb" : e->hasM ? m.batch ? "instance, batch LOD" : "instance" : e->inside ? "interior" : "map entity");
        if (e) KV("LOD level", "%s", kLodLevelNames[std::clamp((int)e->lodLevel, 0, 6)]);
        if (e && e->group && w.groups && e->group <= w.groups->hashes.size()) {
            const std::string& known = w.groups->names[e->group - 1]; char id[16]; snprintf(id, sizeof id, "#%08x", w.groups->hashes[e->group - 1]);
            KV(e->script ? "Script group" : "Room set", "%s", known.empty() ? id : known.c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(e->script ? e->script == 2 ? "There now, as the states of places say (tab Places); scripts of the game can take it away" : "Not there as places stand now: a script of the game loads it" : "Only there when a script of the game switches this set on");
        }
        if (e && e->script && w.groups && e->group && e->group <= w.groups->layers.size() && !w.groups->layers[e->group - 1].empty()) KV("Layer", "%s", w.groups->layers[e->group - 1].c_str());
        KV("Position", "%.2f, %.2f, %.2f", q.m[3], q.m[7], q.m[11]);
        KV("Rotation", "%.1f\xC2\xB0 about z", atan2f(q.m[4], q.m[0]) * 57.29578f);
        if (fabsf(sc[0] - 1) > 0.005f || fabsf(sc[1] - 1) > 0.005f || fabsf(sc[2] - 1) > 0.005f) KV("Scale", "%.2f, %.2f, %.2f", sc[0], sc[1], sc[2]);
        KV("Size", "%.2f x %.2f x %.2f m", (q.mx[0] - q.mn[0]) * sc[0], (q.mx[1] - q.mn[1]) * sc[1], (q.mx[2] - q.mn[2]) * sc[2]);
        KV("Distance", "%.1f m", q.dist);
        if (e) {
            KV("Drawn", "%.0f to %.0f m", e->nearDist, e->lodDist);
            if (e->children > 0) KV("Children", "%d, within %.0f m", e->children, e->childLod);
            if (e->parent >= 0 && e->parent < (int)w.entityCount())
                if (const int m = w.Entity(e->parent).model; m >= 0) KV("Parent", "%s", ModelLabel(w.models()[m]).c_str());
        }
        KV("Mesh", "LOD %d, %d parts, %.0f KB", q.lod, q.subs, q.bytes / 1024.0);
        KV("", "%d triangles, %d vertices", q.tris, q.verts);
        KV("Clicked", "part %d (%s)", q.sub, q.blend == 1 ? "terrain layers" : q.blend == 2 ? "paint layers" : "one texture");
        if (q.tex) {
            KV("Texture", "%016llx", (unsigned long long)q.tex);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to copy");
            if (ImGui::IsItemClicked()) { char b[24]; snprintf(b, sizeof b, "%016llx", (unsigned long long)q.tex); ImGui::SetClipboardText(b); }
        }
        ImGui::EndTable();
    }
    if (w.hits.size() > 1) {
        ImGui::TextColored(C_DIM, "Also under the cursor:");
        for (int i = 0; i < (int)w.hits.size(); i++) {
            const WorldHit& o = w.hits[i];
            char t[200]; snprintf(t, sizeof t, "%.1f m  %s%s##hit%d", o.dist, ModelLabel(w.models()[o.model]).c_str(), o.soft ? "  (see-through)" : "", i);
            if (ImGui::Selectable(t, i == w.hitSel)) { w.hitSel = i; w.pickNew = true; w.SelectEntity(o.entity); }
        }
    }
    if (clear) { w.hits.clear(); w.hitSel = -1; w.pickNew = false; }
}
static void DrawModelList() {
    SectionTitle("MODEL");
    ImGui::SetNextItemWidth(-60);
    bool go = ImGui::InputTextWithHint("##mfind", "name or full path", S.mvFind, sizeof S.mvFind, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    ImGui::BeginDisabled(!S.files || S.mvFinding);
    if (ImGui::Button("Find") || go) { bool path = strchr(S.mvFind, '/') != nullptr; if (path) { S.mvLod = S.mvSample = 0; S.mvText[0] = 0; } ModelFind(path); }
    ImGui::EndDisabled();
    ImGui::Checkbox("Search every archive", &S.mvAll);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off: only models placed on the map (quick).\nOn: every model of the game; the first search reads all the names (10-30 s).");
    if (!S.mvFound.empty()) ImGui::TextColored(C_DIM, "%s", S.mvFound.c_str());
    ImGui::BeginChild("mrows");
    ImGuiListClipper clip; clip.Begin((int)S.mvRows.size());
    int open = -1;
    while (clip.Step()) for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
        auto& q = S.mvRows[i];
        ImGui::PushID(i);
        if (ImGui::Selectable(q.name.c_str(), q.path == S.mvModel.path && q.drawable == S.mvModel.drawable)) open = i;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", q.path.c_str());
        ImGui::PopID();
    }
    if (open >= 0) { State::ModelRow row = S.mvRows[open]; ModelOpen(row); }
    ImGui::EndChild();
}
static void DrawModelView() {
    WorldView& w = S.mv;
    if(!showingCollisionModel) {
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(C_DIM, "LOD"); ImGui::SameLine(); ImGui::SetNextItemWidth(60);
    char b[64]; snprintf(b, sizeof b, "%d", S.mvLodShown);
    if (ImGui::BeginCombo("##mlod", b)) {
        for (int l : S.mvLods) { snprintf(b, sizeof b, "%d", l); if (ImGui::Selectable(b, l == S.mvLodShown)) { S.mvLod = l; ModelLoad(false); } }
        ImGui::EndCombo();
    }
    if (S.mvDrawables.size() > 1) {
        int cur = std::clamp(S.mvModel.drawable, 0, (int)S.mvDrawables.size() - 1);
        ImGui::SameLine(); ImGui::TextColored(C_DIM, "Drawable"); ImGui::SameLine(); ImGui::SetNextItemWidth(140);
        snprintf(b, sizeof b, "%d  %s", cur, S.mvDrawables[cur].c_str());
        if (ImGui::BeginCombo("##mdraw", b)) {
            for (int i = 0; i < (int)S.mvDrawables.size(); i++) {
                snprintf(b, sizeof b, "%d  %s", i, S.mvDrawables[i].c_str());
                if (ImGui::Selectable(b, i == cur)) { S.mvModel.drawable = i; ModelLoad(true); }
            }
            ImGui::EndCombo();
        }
    }
    }
    ImGui::SameLine(); ImGui::Checkbox("Textured", &w.textured);
    ImGui::SameLine(); ImGui::Checkbox("Wireframe", &w.wire);
    ImGui::SameLine(); ImGui::Checkbox("Decals", &w.decals);
    ImGui::SameLine(); ImGui::Checkbox("Normal maps", &w.normalMaps); ImGui::SameLine(); ImGui::Checkbox("Detail", &w.detail);
    ImGui::SameLine(); WearSlider(w);
    ImGui::SameLine(); ImGui::Checkbox("Grid", &w.floorGrid);
    ImGui::SameLine(); if (!showingCollisionModel && ImGui::Checkbox("Stand-ins", &S.mvStandins)) ModelLoad(false);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Also show the parts the game does not draw in the main view\n(simplified shapes for shadows, reflections and rain)");
    ImGui::SameLine(); ImGui::BeginDisabled(S.mvExportParts.empty());
    if(ImGui::Button("Save OBJ")) SaveModelObj();
    ImGui::SameLine();
    if(ImGui::Button("Save GLB")) {
        auto path=SaveDialog(Wide(S.mvModel.name+".glb"),L"glTF binary (*.glb)\0*.glb\0",L"glb");
        if(!path.empty()) try {
            if(std::filesystem::exists(path)) throw std::runtime_error("Choose a new GLB file");
            editor::ModelAsset a; a.id="reference"; a.name=S.mvModel.name; a.source=S.mvModel.path;
            for(const auto& src:S.mvExportParts) {
                editor::AssetPart p; p.material=src.name;
                if(src.diffuse) { char name[40]; snprintf(name,sizeof name,"texture_%016llx",(unsigned long long)src.diffuse); p.textureReference=name; }
                for(size_t i=0;i<src.pos.size()/3;++i) {
                    editor::AssetVertex v;
                    for(int k=0;k<3;++k) {v.position[k]=src.pos[i*3+k]; if(i*3+k<src.nrm.size()) v.normal[k]=src.nrm[i*3+k];}
                    if(i*2+1<src.uv.size()) {v.uv[0]=src.uv[i*2]; v.uv[1]=src.uv[i*2+1];}
                    p.vertices.push_back(v);
                }
                p.indices=src.idx; a.parts.push_back(std::move(p));
            }
            editor::ExportGlb(a,path); S.status="Saved reference GLB";
        } catch(const std::exception& e) { S.status=e.what(); }
    }
    ImGui::EndDisabled();
    ImGui::SameLine(); if (ImGui::Button("Fit (F)") || (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F))) w.Frame(S.mvMin, S.mvMax, w.yaw * 57.29578f, w.pitch * 57.29578f);
    if (!S.mvTexts.empty()) {
        ImGui::AlignTextToFramePadding(); const bool sets = S.mvTexts[0].rfind("Colour set", 0) == 0;       // a vehicle prop's paints, not a sign
        ImGui::TextColored(C_DIM, sets ? "Colours" : "Sign text"); ImGui::SameLine(); ImGui::SetNextItemWidth(260);
        int cur = std::clamp(S.mvSample, 0, (int)S.mvTexts.size() - 1);
        if (ImGui::BeginCombo("##msample", S.mvTexts[cur].c_str())) {
            for (int i = 0; i < (int)S.mvTexts.size(); i++) { ImGui::PushID(i); if (ImGui::Selectable(S.mvTexts[i].c_str(), i == cur)) { S.mvSample = i; S.mvText[0] = 0; ModelLoad(false); } ImGui::PopID(); }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Texts the map puts on this model");
        ImGui::SameLine(); ImGui::SetNextItemWidth(260);
        if (ImGui::InputTextWithHint("##mtext", "own text, Enter to apply", S.mvText, sizeof S.mvText, ImGuiInputTextFlags_EnterReturnsTrue)) ModelLoad(false);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("One text a board, separated by |");
    }
    ImVec2 p0 = ImGui::GetCursorScreenPos(), sz = ImGui::GetContentRegionAvail();
    if (sz.x < 20 || sz.y < 20) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (w.empty()) {
        ImGui::Dummy(sz);
        CenterMessage(dl, p0, sz, S.mvLoading ? "Reading model..." : !S.mvErr.empty() ? S.mvErr : "Type a model's name on the left and press Enter.", S.mvErr.empty() ? IM_COL32(200, 205, 215, 255) : IM_COL32(230, 100, 107, 255));
        return;
    }
    w.Draw(sz.x, sz.y);
    char st[256];
    snprintf(st, sizeof st, "%s   LOD %d   %zu vertices   %zu triangles   %.2f x %.2f x %.2f m", S.mvModel.name.c_str(), S.mvLodShown, S.mvVerts, S.mvTris,
             S.mvMax[0] - S.mvMin[0], S.mvMax[1] - S.mvMin[1], S.mvMax[2] - S.mvMin[2]);
    dl->AddText(ImVec2(p0.x + 10, p0.y + 8), IM_COL32(220, 225, 235, 230), st);
    float yd = fmodf(w.yaw * 57.29578f, 360.0f); if (yd < 0) yd += 360;
    snprintf(st, sizeof st, "--model-cam %.0f,%.0f,%.2f,%.2f,%.2f,%.2f", yd, w.pitch * 57.29578f, w.orbitDist, w.target[0], w.target[1], w.target[2]);
    dl->AddText(ImVec2(p0.x + 10, p0.y + 26), IM_COL32(160, 166, 176, 220), st);
    dl->AddText(ImVec2(p0.x + 10, p0.y + sz.y - 24), IM_COL32(160, 166, 176, 200), "Left drag: turn   Right drag (or Shift+left): move   Wheel: zoom   F: fit");
    if (S.mvLoading) CenterMessage(dl, p0, sz, "Reading model...", IM_COL32(230, 235, 245, 255));
}
static void DrawModelParts() {
    char t[64]; snprintf(t, sizeof t, "PARTS (%d)", (int)S.mvParts.size());
    SectionTitle(t);
    auto& ms = S.mv.models();
    if (ms.empty() || ms[0].subs.size() != S.mvParts.size()) { ImGui::TextColored(C_DIM, ms.empty() ? "No model loaded." : "Some parts are empty."); return; }
    if (ImGui::SmallButton("All")) for (auto& s : ms[0].subs) s.hidden = false;
    ImGui::SameLine(); if (ImGui::SmallButton("None")) for (auto& s : ms[0].subs) s.hidden = true;
    if (S.mvHidden) { ImGui::SameLine(); ImGui::TextColored(C_DIM, "%d stand-in left out", S.mvHidden); }
    for (size_t i = 0; i < S.mvParts.size(); i++) {
        auto& q = S.mvParts[i]; auto& s = ms[0].subs[i];
        ImGui::PushID((int)i);
        bool on = !s.hidden; if (ImGui::Checkbox("##on", &on)) s.hidden = !on;
        ImGui::SameLine();
        snprintf(t, sizeof t, "%2d  %s  %d tris", (int)i, q.shader.c_str(), q.tris);
        if (ImGui::Selectable(t)) { bool only = true; for (size_t k = 0; k < ms[0].subs.size(); k++) only &= ms[0].subs[k].hidden == (k != i);
                                    for (size_t k = 0; k < ms[0].subs.size(); k++) ms[0].subs[k].hidden = !only && k != i; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click: show only this part, again: all\n%d vertices, render mask %02x\n%s", q.verts, q.mask, q.textures.c_str());
        ImGui::Indent(26); ImGui::PushTextWrapPos(0); ImGui::TextColored(q.mask & 1 ? C_DIM : C_WARN, "%s%s", q.what.c_str(), q.mask & 1 ? "" : "  (stand-in)"); ImGui::PopTextWrapPos(); ImGui::Unindent(26);
        ImGui::PopID();
    }
}

// The world's settings, by what they are about: two columns of boxes, sliders below them
void DrawWorldOptions() {
    WorldView& w = S.world; int col = 0; const float half = ImGui::GetContentRegionAvail().x / 2;
    auto title = [&](const char* t) { col = 0; SectionTitle(t); };
    auto box = [&](const char* label, bool* on, const char* tip) {
        if (col++ & 1) ImGui::SameLine(half); const bool hit = ImGui::Checkbox(label, on);
        if (*tip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tip); return hit;
    };
    auto label = [&](const char* t) { col = 0; ImGui::AlignTextToFramePadding(); ImGui::TextColored(C_DIM, "%s", t); ImGui::SameLine(110); ImGui::SetNextItemWidth(-1); };

    title("MAP");
    box("Interiors", &w.interiors, "Rooms and furniture inside buildings, loaded as you get near");
    box("Rocks and plants", &w.instances, "Instanced rocks, plants and small props");
    box("Grass", &w.grass, "Grass, weeds and ground litter from the maps' grass batches,\nfaded out at the batches' own distances");
    box("Water", &w.water, "The sea, lakes and canals");
    box("Decals", &w.decals, "Blend soft-alpha parts (stains, puddles, tyre marks) over the ground instead of cutting them");
    box("Particles", &w.particlesOn, "Falling and splashing water");

    title("LOADED BY SCRIPTS");
    auto again = [&] { const float c[5] = {w.cam[0], w.cam[1], w.cam[2], w.yaw * 57.29578f, w.pitch * 57.29578f}; memcpy(S.stayAt, c, sizeof c); S.stay = true; LoadWorld(false); };
    static int toggle = getenv("TTPF_TOGGLE_SETS") ? 200 : 0; if (toggle && !w.empty() && !--toggle) { w.yaw += 0.5f; w.roomSets = !w.roomSets; again(); }      // testing aid
    ImGui::BeginDisabled(!S.groups);
    ImGui::SetNextItemWidth(-1); ImGui::Combo("##scripts", &w.scripts, "Only what is always there\0As in a new game\0Every state at once\0");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Parts of the map that the game loads and drops: for missions, races and events, and for the states of a\nplace (intact, burnt ..). As in a new game: each place in the state the game's own files give it at first.\nEvery state at once: things stand in each other.");
    ImGui::EndDisabled(); col = 0;
    ImGui::BeginDisabled(!S.groups || S.worldLoading);
    if (box("Other furniture in rooms", &w.roomSets, "The sets of furniture that scripts switch on in rooms (stages of a story, shops, damage). All of them at\nonce, so they stand in each other. Loads the map again and takes some 300 MB more memory.\nThe lamps of these sets are not lit.")) again();
    ImGui::EndDisabled();
    if (S.groups) ImGui::TextColored(C_DIM, "%d groups; right click a thing for its group", (int)S.groups->scripts);

    title("LIGHT AND WEATHER");
    box("Lamps", &w.lampsOn, "Street lamps, room lamps and lit signs. They matter after sunset and indoors");
    box("Fog", &w.fog, "The haze of this weather and hour");
    box("Clouds", &w.cloudsOn, "The game's clouds for this weather, with their shadows");
    box("Rain", &w.rainOn, "Falling drops, wet ground and puddles in the weathers that have rain");
    box("Occlusion", &w.aoOn, "Corners and what lies under things get less of the sky's light");
    const std::string rays = std::string("Ray traced sun shadows (Direct3D 12, DXR 1.1): ") + rt::Status();
    ImGui::BeginDisabled(!rt::Available()); box("RT shadows", &w.rtShadows, rays.c_str()); ImGui::EndDisabled();

    title("MATERIALS");
    box("Textured", &w.textured, "Off: plain shapes");
    box("Normal maps", &w.normalMaps, "The fine relief of surfaces");
    box("Close-up detail", &w.detail, "The small textures that are added to surfaces near the camera");
    label("Vehicle wear"); ImGui::SliderFloat("##wear", &w.wear, 0, 1, "%.2f");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How worn boats, wrecks and car parts look.\nThe game rolls this for each vehicle; the map files do not store it.");

    title("LEVEL OF DETAIL");
    box("Lighter models far off", &w.modelLevels, "Plants, rocks and props change to their own lighter models with the distance, where the game's files say.\nOff: always the most detailed one (slower).");
    label("LOD distance"); ImGui::SliderFloat("##lods", &w.lodScale, 0.25f, 4.0f, "x%.2f", ImGuiSliderFlags_Logarithmic);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Multiplies every lodDist / childLodDist: higher = more detail further away");
    label("Finest level"); ImGui::Combo("##finest", &w.finestLevel, "HD\0LOD\0SLOD1\0SLOD2\0SLOD3\0");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Most detailed LOD level to switch to (coarser levels stay in place of finer ones)");

    title("LOADING");
    {
        int lt = LoadThreads(), maxT = std::max(2, (int)std::thread::hardware_concurrency()); label("Threads");
        if (ImGui::SliderInt("##loadthreads", &lt, 1, maxT)) { S.cfg.loadThreads = lt; g_loadThreadsArg = 0; }
        if (ImGui::IsItemDeactivatedAfterEdit()) SaveSettings();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Models are read by this many threads at once (%d CPU threads).\n%d read so far, %d could not be read.", (int)std::thread::hardware_concurrency(), S.nativeDone, S.nativeFailed);
    }

    title("FOR TESTING");
    box("Wireframe", &w.wire, "Edges of the triangles only");
    box("Boxes for missing", &w.showMissing, "Draws the archetype box of entities whose model is still loading (gray) or was not found (red)");
    if (box("Invert rotations", &w.invertRot, "On is right: the map stores its rotations inverted")) w.Derive();
}

// What is there: the clicked object, the light, the numbers
void DrawWorldInfo() {
    WorldView& w = S.world;
    int selected=collision_ui::Selected();
    if(collision_ui::Mode()!=0 && selected>=0 && (size_t)selected<w.project.collisions.size()) {
        const auto& c=w.project.collisions[selected];
        SectionTitle("SELECTED COLLISION");
        ImGui::TextColored(C_ACC,"%s",c.name.empty()?"Unnamed project collision":c.name.c_str());
        if(!c.nativeSource.empty()) { ImGui::PushTextWrapPos(0); ImGui::TextColored(C_DIM,"%s",c.nativeSource.c_str()); ImGui::PopTextWrapPos(); }
        ImGui::BeginDisabled(!c.geometry);
        if(ImGui::Button("Open in Model viewer")) OpenCollisionModel(c);
        ImGui::EndDisabled(); ImGui::SameLine();
        if(ImGui::Button("Copy collision name")) ImGui::SetClipboardText(c.name.c_str());
        ImGui::SameLine(); if(ImGui::Button("Clear collision")) { collision_ui::Selected()=-1; collision_ui::AnchorIndex()=-1; }
        auto m=collision_ui::World(w,c);
        ImGui::Text("Type: %s",c.nativeSource.empty()?"Project collision":"Native collision copy");
        ImGui::Text("Position: %.2f, %.2f, %.2f",m[3],m[7],m[11]);
        if(c.owner>=0 && (size_t)c.owner<w.project.items.size()) ImGui::TextWrapped("Owner: %s",w.project.items[c.owner].path.c_str());
        if(c.geometry) {
            ImGui::Text("Triangles: %zu",c.geometry->indices.size()/3);
            if(!c.geometry->triangleMaterials.empty()) ImGui::Text("First surface ID: %016llX",(unsigned long long)c.geometry->triangleMaterials.front());
            else ImGui::Text("Project material: %u",c.material);
        }
    } else if (!w.empty()) DrawPicked();
    SectionTitle("LIGHT");
    const float* sd = w.timecycle.lightDir();
    ImGui::Text("%s %.0f deg above the horizon", w.timecycle.consts().sunDir[2] < -0.02f ? "moon" : "sun", asinf(std::clamp(sd[2], -1.0f, 1.0f)) * 57.29578f);
    if (w.room >= 0) {
        ImGui::TextUnformatted("inside a room; its timecycle modifiers:");
        for (float m : w.rooms[w.room].mod) if (m >= 0 && m < w.timecycle.modifiers.size()) {
            auto& mod = w.timecycle.modifiers[(size_t)m];
            ImGui::TextColored(C_DIM, "%s", mod.name.c_str());
            if (ImGui::IsItemHovered() && ImGui::BeginTooltip()) {
                ImGui::TextUnformatted("Used now: sky, sun, haze, water, the lamps' tint and strength. Not yet: exposure curves, contrast.");
                for (auto& [k, v] : mod.v) ImGui::Text("%s  %g", k.c_str(), v);
                ImGui::EndTooltip();
            }
        }
    } else ImGui::TextColored(C_DIM, "outside");
    ImGui::Text("%d lamps in view (%.1f ms)", w.lamps.lit, w.lamps.ms);
    if (w.particles.emitters) ImGui::TextUnformatted((std::to_string(w.particles.alive) + " particles from " + std::to_string(w.particles.emitters) + " emitters (" + std::to_string(w.particles.ms).substr(0, 4) + " ms)").c_str());
    ImGui::TextColored(C_DIM, "sky computed in %.0f ms", w.timecycle.ms);
    SectionTitle("WORLD");
    ImGui::TextWrapped("%s", S.worldTile);
    if (!S.worldInfo.empty()) { ImGui::PushTextWrapPos(0); ImGui::TextColored(C_DIM, "%s", S.worldInfo.c_str()); ImGui::PopTextWrapPos(); }
    SectionTitle("DRAWN BY LOD LEVEL");
    for (int i = 0; i < 7; i++) ImGui::Text("%-9s %d", kLodLevelNames[i], w.levelCount[i]);
    if (w.grassBatches()) ImGui::Text("%-9s %d", "grass", w.grassDrawn);
    SectionTitle("TEXTURES");
    auto as = atlas::state();
    ImGui::TextColored(as == atlas::Ready ? C_OK : as == atlas::Failed ? C_BAD : C_WARN, "%s",
                       as == atlas::Ready ? "atlas index ready" : as == atlas::Failed ? atlas::error().c_str() : "indexing atlases...");
    ImGui::Text("%.0f MB on the GPU", atlas::GpuBytes() / 1048576.0);
    int tr = 0, tb = 0, tm = 0; atlas::Counts(tr, tb, tm);
    ImGui::Text("%d loaded, %d failed, %d not in atlases", tr, tb, tm);
    SectionTitle("RENDERER");
    ImGui::TextWrapped("%s on %s", g_apiName.c_str(), g_gpuName.c_str());
    ImGui::PushTextWrapPos(0); ImGui::TextColored(rt::Available() ? C_OK : C_DIM, "ray tracing: %s", rt::Status()); ImGui::PopTextWrapPos();
    ImGui::Text("world view %.1f ms CPU (ray tracing %.1f ms)", w.cpuMs, w.rtMs);
    if (rt::Available()) { float gb, gr; rt::GpuTimes(gb, gr); ImGui::Text("GPU: structures %.2f ms, shadow rays %.2f ms", gb, gr); }
    if (rt::Available()) {
        ImGui::Text("%s, %d casters within %.0f m", w.rtActive ? "shadows on" : "shadows off", w.rtInstances, w.rtDistance);
        ImGui::Text("%.0f MB of structures, %d models waiting", rt::Bytes() / 1048576.0, rt::Pending());
    }
    SectionTitle("HOW IT WORKS");
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(C_DIM, "Entities come from the tile's map data (pres.v73). An entity is drawn while the camera is "
                              "within its lodDist, unless it has children and the camera is within its childLodDist: "
                              "then its more detailed children are drawn instead (HD < LOD < SLOD1 < SLOD2 ...). "
                              "Models are requested nearest first and dropped when GPU memory runs over budget.");
    ImGui::PopTextWrapPos();
}

// The places near the camera whose state can be chosen
void DrawWorldPlaces() {
    WorldView& w = S.world; static char find[64] = ""; static std::vector<std::pair<float, int>> list; const bool ready = S.groups && !S.worldLoading && !w.empty();
    ImGui::PushTextWrapPos(0); ImGui::TextColored(C_DIM, "Places the game's scripts put into another state: a door, a stage of building, a wreck. Choose one to see it."); ImGui::PopTextWrapPos();
    if (S.places.empty()) { ImGui::TextColored(C_DIM, ready ? "The game files tell of none" : "Loading.."); return; }
    ImGui::SetNextItemWidth(-1); ImGui::InputTextWithHint("##find", "Find anywhere: bk_04, motel, shutters", find, sizeof find);
    ImGui::BeginDisabled(S.placeState.empty() || !ready); if (ImGui::Button("As in a new game")) { S.placeState.clear(); ApplyPlaces(); } ImGui::EndDisabled();
    ImGui::SameLine(); ImGui::TextColored(C_DIM, "%d changed", (int)S.placeState.size());
    if (w.scripts != 1) { ImGui::PushTextWrapPos(0); ImGui::TextColored(C_DIM, "Options, \"Loaded by scripts\" is not on \"As in a new game\": choosing a state sets it to that."); ImGui::PopTextWrapPos(); }
    if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {        // (the list stays as it is while one is being chosen)
        list.clear(); std::string q = find; for (char& c : q) c = (char)tolower((uint8_t)c);
        for (int i = 0; i < (int)S.places.size(); i++) {
            auto& p = S.places[i]; const float d = sqrtf((p.at[0] - w.cam[0]) * (p.at[0] - w.cam[0]) + (p.at[1] - w.cam[1]) * (p.at[1] - w.cam[1]) + (p.at[2] - w.cam[2]) * (p.at[2] - w.cam[2]));
            if (p.active && p.states.size() < 2) continue;
            if (q.empty()) { if (d > 1000 && !S.placeState.count(i)) continue; }
            else { std::string all = p.name + " " + p.layer; for (auto& s : p.states) all += " " + s.name + " " + s.what; for (char& c : all) c = (char)tolower((uint8_t)c); if (all.find(q) == std::string::npos) continue; }
            list.push_back({d, i});
        }
        std::sort(list.begin(), list.end());
    }
    ImGui::SeparatorText(find[0] ? "FOUND" : "WITHIN 1 KM"); if (list.empty()) ImGui::TextColored(C_DIM, "None");
    ImGui::BeginChild("places"); ImGui::BeginDisabled(!ready);
    for (size_t n = 0; n < std::min<size_t>(list.size(), 60); n++) {
        const auto [d, i] = list[n]; auto& p = S.places[i]; auto it = S.placeState.find(i); const bool changed = it != S.placeState.end(); const int now = changed ? it->second : p.active ? p.first : -1;
        ImGui::PushID(i);
        auto called = [&](int s) { if (s < 0) return std::string("not loaded"); auto& t = p.states[s]; std::string o = t.name; if (o[0] == '#') o = "state " + std::to_string(s + 1) + (t.what.empty() ? "" : ": " + t.what.substr(0, t.what.find('\n'))); return o; };
        ImGui::TextColored(changed ? C_ACC : ImGui::GetStyleColorVec4(ImGuiCol_Text), "%s", p.name.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Layer: %s\n%.0f, %.0f, %.0f%s", p.layer.c_str(), p.at[0], p.at[1], p.at[2], p.active ? "" : "\nIts layer is loaded by a script: not there in a new game");
        ImGui::SameLine(); ImGui::TextColored(C_DIM, d < 1000 ? "%.0f m" : "%.1f km", d < 1000 ? d : d / 1000);
        const float bw = ImGui::CalcTextSize("Go").x + ImGui::GetStyle().FramePadding.x * 2; ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - bw - ImGui::GetStyle().ItemSpacing.x);
        if (ImGui::BeginCombo("##state", called(now).c_str(), ImGuiComboFlags_HeightLarge)) {
            for (int s = p.active ? 0 : -1; s < (int)p.states.size(); s++) {
                const bool first = s == (p.active ? p.first : -1); ImGui::PushID(s);
                if (ImGui::Selectable((called(s) + (first ? "  (new game)" : "")).c_str(), s == now)) { if (first) S.placeState.erase(i); else S.placeState[i] = s; w.scripts = 1; ApplyPlaces(); }
                if (s >= 0 && ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s", p.states[s].name.c_str(), p.states[s].what.empty() ? p.states[s].on.empty() ? "takes things away" : "things without a name" : p.states[s].what.c_str());
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine(); if (ImGui::Button("Go")) w.SetCamera(p.at[0] - 35, p.at[1] - 35, p.at[2] + 25, 45, -25);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Fly there");
        ImGui::PopID();
    }
    ImGui::EndDisabled(); if (list.size() > 60) ImGui::TextColored(C_DIM, "and %d more", (int)list.size() - 60);
    ImGui::EndChild();
}

// ------------------------------------------------------------------ sağ panel
void DrawRight() {
    Preview& p = S.pv;
    if (S.inWorld) {
        WorldView& w = S.world;
        if (static int wait = getenv("TTPF_PLACE") ? 120 : 0; wait && !w.empty() && !S.worldLoading && !--wait) {      // testing aid: place:state,..
            for (const char* v = getenv("TTPF_PLACE"); v && *v;) { int p, s; if (sscanf_s(v, "%d:%d", &p, &s) == 2) S.placeState[p] = s; v = strchr(v, ','); if (v) v++; }
            const auto t = std::chrono::steady_clock::now(); ApplyPlaces(); printf("places set in %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count()); fflush(stdout);
        }
        static bool projectSmoke=getenv("TTPF_TEST_PROJECT_WORKFLOW")!=nullptr;
        if(projectSmoke && !w.empty() && !S.worldLoading) {
            projectSmoke=false;
            auto asset=std::make_shared<editor::ModelAsset>();
            asset->id="smoke-box"; asset->name="Synthetic box"; asset->source="test";
            editor::AssetPart part; part.material="test";
            if(const char* texture=getenv("LW_PROJECT_TEST_TEXTURE")) part.textureReference=texture;
            auto box=editor::CollisionBox(2,2,2);
            for(auto v:box->vertices) { editor::AssetVertex q; q.position=v; q.normal=editor::Unit(v); q.uv={v[0]*0.5f+0.5f,v[2]*0.5f+0.5f}; part.vertices.push_back(q); }
            part.indices=box->indices; asset->parts.push_back(part);
            int model=w.InstallProjectAsset(*asset);
            if(model>=0) {
                w.project.assets.push_back(asset);
                editor::Archetype a; a.id="smoke-arch"; a.name="Synthetic"; a.model="project://smoke-box"; w.project.archetypes.push_back(a);
                editor::Interior in; in.id="smoke-interior"; in.name="Synthetic interior";
                in.world[3]=w.cam[0]+cosf(w.pitch)*cosf(w.yaw)*8; in.world[7]=w.cam[1]+cosf(w.pitch)*sinf(w.yaw)*8; in.world[11]=w.cam[2]+sinf(w.pitch)*8;
                editor::Room r; r.id="room1"; r.name="Room 1"; in.rooms.push_back(r);
                r.id="room2"; r.name="Room 2"; r.local[3]=4; in.rooms.push_back(r);
                editor::Portal p; p.id="portal1"; p.front="room1"; p.back="room2"; in.portals.push_back(p);
                in.portals.back().vertices={editor::Vec{2,-1,-1},editor::Vec{2,1,-1},editor::Vec{2,1,1},editor::Vec{2,-1,1}};
                w.project.interiors.push_back(in);
                editor::Item q; q.model=model; q.path=a.model; q.archetype=a.id; q.interior=in.id; q.room="room1"; q.matrix=in.world;
                w.project.items.push_back(q); w.showInteriorGuides=true;
                if(getenv("TTPF_TEST_PHASE21")) {
                    auto& room=w.project.interiors.back().rooms[0];
                    room.lightColor={1,.35f,.1f}; room.lightIntensity=4; room.lightRadius=8;
                    editor::MapCollection map; map.id="smoke-map"; map.name="Synthetic map"; map.entities={0};
                    w.project.maps.push_back(map); w.project.Touch();
                    w.showMapExtents=true; w.showPortalNormals=true;
                    w.previewInteriorLight=true; w.previewLightInterior=in.id; w.previewLightRoom=room.id;
                    editor::ResourceGraph graph(w.project);
                    editor::ResourceValidation validation(w.project);
                    auto found=graph.Search("Synthetic map",(int)editor::ResourceKind::Map);
                    if(const char* report=getenv("TTPF_PHASE21_REPORT")) {
                        std::ofstream out(report);
                        out<<(found.size()==1 && w.previewInteriorLight?"PASS":"FAIL")
                           <<": resource graph and viewport preview initialized\n"<<validation.Report();
                    }
                }
                if(getenv("TTPF_TEST_PHASE17_TOOLS")) {
                    w.toolInterior=in.id; w.toolRoom="room1"; w.interiorTool=1;
                    project_explorer_ui::RequestEditor(project_explorer_ui::Kind::Interior,in.id);
                }
                if(getenv("TTPF_TEST_PHASE17_STRESS")) {
                    w.project.interiors.back().sets.push_back("Night");
                    bool dense=getenv("TTPF_PHASE21_DENSE")!=nullptr;
                    if(dense) {
                        w.project.interiors.back().rooms[0].half={160,100,12};
                        w.isolatedInterior=in.id; w.isolatedRoom="room1"; w.visibleEntitySet="Night";
                    }
                    editor::Collision collision; collision.name="Synthetic floor";
                    collision.owner=0; collision.geometry=box; w.project.collisions.push_back(collision);
                    for(int n=0;n<5000;++n) {
                        auto copy=q; copy.room=dense?"room1":n%2?"room1":"room2"; copy.entitySet="Night";
                        copy.matrix[3]+=(n%100-50)*3.f;
                        copy.matrix[7]+=(n/100-25)*3.f;
                        w.project.items.push_back(copy);
                    }
                    w.project.Touch();
                }
            }
        }
        if(const char* report=getenv("LW_PROJECT_UPLOAD_TEST")) {
            static int stage=0;
            auto ready=[&] {
                return !w.project.items.empty() && w.project.items[0].model>=0 &&
                    (size_t)w.project.items[0].model<w.models().size() &&
                    w.models()[w.project.items[0].model].state==WorldModel::Loaded;
            };
            if(stage==0 && ready()) {
                std::string error;
                auto path=std::filesystem::path(report).replace_extension(".lwproj");
                if(!w.project.Save(path,error)) {
                    std::ofstream(report)<<"save failed: "<<error; stage=3;
                } else {
                    w.project=editor::Project{}; w.PruneProjectAssets();
                    if(!w.OpenProject(path)) {
                        std::ofstream(report)<<"reopen failed: "<<w.projectError; stage=3;
                    } else stage=1;
                }
            } else if(stage==1 && ready()) {
                std::ofstream(report)<<"PASS: project mesh uploaded, saved and reopened\n";
                stage=3;
            }
        }
        if(const char* report=getenv("TTPF_PHASE17_STRESS_REPORT")) {
            static int frames=0;
            if(w.project.items.size()>=5000 && ++frames==120) {
                PROCESS_MEMORY_COUNTERS_EX mem{}; mem.cb=sizeof(mem);
                GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&mem,sizeof(mem));
                std::ofstream out{std::filesystem::path(report)};
                out<<"entities,"<<w.project.items.size()<<"\nfps,"<<ImGui::GetIO().Framerate
                   <<"\nworld_cpu_ms,"<<w.cpuMs<<"\ndraw_calls,"<<w.draws
                   <<"\nram_bytes,"<<mem.WorkingSetSize<<"\nlocal_gpu_bytes,"<<g_card.local<<"\n";
            }
        }
        // a right click shows what was clicked: the Info tab comes up with it
        static int picks = 0; static const bool info = getenv("TTPF_INFO") != nullptr; static bool first = info; const bool show = w.picks != picks || std::exchange(first, false); picks = w.picks;
        static int lastEntity=-1,lastCollision=-1;
        static std::string lastNative;
        const int entity=w.editSelected, collision=collision_ui::Selected();
        const std::string native=collision_ui::Native().selected;
        const bool showCollision=(collision>=0 && collision!=lastCollision) || (!native.empty() && native!=lastNative);
        const bool showEditor=entity>=0 && entity!=lastEntity && !showCollision;
        lastEntity=entity; lastCollision=collision; lastNative=native;
        if (!ImGui::BeginTabBar("wtabs", ImGuiTabBarFlags_FittingPolicyScroll)) return;
        static bool testProjectTab=getenv("TTPF_TEST_PROJECT_TAB")!=nullptr;
        if (ImGui::BeginTabItem("Project",nullptr,std::exchange(testProjectTab,false) ? ImGuiTabItemFlags_SetSelected : 0)) {
            ImGui::BeginChild("wproject");
            if(!w.empty()) project_explorer_ui::Draw(w);
            else ImGui::TextDisabled("Load a world to inspect the project.");
            ImGui::EndChild(); ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Editor",nullptr,showEditor ? ImGuiTabItemFlags_SetSelected : 0)) {
            ImGui::BeginChild("weditor");
            if(!w.empty()) world_editor_ui::Controls(w);
            else ImGui::TextDisabled("Load a world to edit entities.");
            ImGui::EndChild(); ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Collision",nullptr,(showCollision && !collision_ui::RequestInfo()) ? ImGuiTabItemFlags_SetSelected : 0)) {
            ImGui::BeginChild("wcollision");
            if(!w.empty()) collision_ui::Controls(w,S.meshes);
            else ImGui::TextDisabled("Load a world to inspect collisions.");
            ImGui::EndChild(); ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Viewport")) {
            ImGui::BeginChild("wviewport");
            ImGui::Text("FPS: %.0f", ImGui::GetIO().Framerate);
            ImGui::Text("Camera: %.0f, %.0f, %.0f", w.cam[0],w.cam[1],w.cam[2]);
            ImGui::Text("Yaw %.1f | Pitch %.1f", w.yaw*57.29578f,w.pitch*57.29578f);
            ImGui::Text("Speed %.0f m/s | LOD x%.2f",w.speed,w.lodScale);
            ImGui::Separator();
            ImGui::Text("Visible %d | Drawn %d | Loading %d",w.visible,w.drawn,w.waiting);
            ImGui::Text("Draw calls %d | GPU models %.0f MiB",w.draws,w.gpuBytes/1048576.);
            ImGui::SeparatorText("Navigation");
            ImGui::TextWrapped("Drag to look. WASD or arrows to move. E/Space and Q to rise and descend. Shift speeds up, Ctrl slows down. Wheel changes speed. H returns home.");
            ImGui::EndChild(); ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Options")) { ImGui::BeginChild("wopts"); DrawWorldOptions(); ImGui::EndChild(); ImGui::EndTabItem(); }
        static bool places = getenv("TTPF_PLACES") != nullptr;
        if (ImGui::BeginTabItem("Places", nullptr, std::exchange(places, false) ? ImGuiTabItemFlags_SetSelected : 0)) { ImGui::BeginChild("wplaces"); DrawWorldPlaces(); ImGui::EndChild(); ImGui::EndTabItem(); }
        const bool collisionInfo=std::exchange(collision_ui::RequestInfo(),false);
        const bool open = ImGui::BeginTabItem("Info", nullptr, (show || collisionInfo) ? ImGuiTabItemFlags_SetSelected : 0);
        if (open) { ImGui::BeginChild("winfo"); DrawWorldInfo(); ImGui::EndChild(); ImGui::EndTabItem(); }
        ImGui::EndTabBar(); return;
    }
    if (S.tab == T_3D && !S.mesh.empty()) {
        char t[48]; snprintf(t, sizeof t, "PARTS (%d)", (int)S.mesh.parts().size());
        SectionTitle(t);
        if (ImGui::SmallButton("All")) for (auto& q : S.mesh.parts()) q.visible = true;
        ImGui::SameLine(); if (ImGui::SmallButton("None")) for (auto& q : S.mesh.parts()) q.visible = false;
        ImGui::SameLine(); if (ImGui::SmallButton("Hide collision")) for (auto& q : S.mesh.parts()) if (q.name.find("collision") != std::string::npos || q.name.find("collision") != std::string::npos) q.visible = false;
        S.mesh.highlight = -1;
        ImGui::BeginChild("parts", ImVec2(0, 0));
        for (int i = 0; i < (int)S.mesh.parts().size(); i++) {
            auto& q = S.mesh.parts()[i];
            ImGui::PushID(i);
            ImGui::Checkbox("##v", &q.visible); ImGui::SameLine();
            ImGui::ColorButton("##c", ImVec4(q.color[0], q.color[1], q.color[2], 1), ImGuiColorEditFlags_NoTooltip, ImVec2(12, 12)); ImGui::SameLine();
            ImGui::TextUnformatted(q.name.c_str());
            ImVec2 rmin = ImGui::GetItemRectMin(), rmax = ImGui::GetItemRectMax();
            if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ImVec2(rmin.x - 60, rmin.y), ImVec2(rmax.x + 400, rmax.y))) {
                S.mesh.highlight = i;
                std::string tx;
                if (q.diffuse) {
                    std::string where = atlas::Where(q.diffuse);
                    tx = "\ndiffuse " + ttpf::Hex(q.diffuse, 16) + "\n" + (where.empty() ? std::string("(not in the ttdb atlases)") : where);
                }
                ImGui::SetTooltip("%zu vertices, %zu triangles%s\nsize: %.2f x %.2f x %.2f%s", q.pos.size() / 3, q.idx.size() / 3, q.hasUV ? ", has UVs" : "",
                                  q.bmax[0] - q.bmin[0], q.bmax[1] - q.bmin[1], q.bmax[2] - q.bmin[2], tx.c_str());
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        return;
    }
    if (S.tab == T_TEXTURES && !p.textures.empty()) {
        auto& t = p.textures[std::clamp(S.texSel, 0, (int)p.textures.size() - 1)];
        SectionTitle("TEXTURE");
        if (ImGui::BeginTable("ti", 2, ImGuiTableFlags_SizingFixedFit)) {
            ImGui::TableSetupColumn("k", 0, 90); ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
            KV("Name", "%s", t.name.c_str()); KV("Size", "%d x %d", t.w, t.h);
            KV("DXGI", "%s (%d)", ttpf::DxgiName(t.dxgi), t.dxgi); KV("Mip", "%d", t.levels); KV("Type", "%s", t.kind.c_str());
            ImGui::EndTable();
        }
        ImGui::TextColored(C_DIM, "%d textures", (int)p.textures.size());
        return;
    }
    SectionTitle("SELECTION");
    if (S.sel < 0) { ImGui::TextColored(C_DIM, "Pick an item on the left."); return; }
    Node& n = S.nodes[S.sel];
    ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(n.path.c_str()); ImGui::PopTextWrapPos();
    if (ImGui::BeginTable("si", 2, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("k", 0, 90); ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
        if (!n.alias.empty()) KV("Internal name", "%s", n.alias.c_str());
        KV("Type", "%s", (p.ready ? p.type : n.type).c_str());
        if (n.size >= 0) KV("Size", "%s", FmtBytes(n.size).c_str());
        if (n.version >= 0) KV("Resource version", "%d", n.version);
        if (p.ready) {
            if (p.isMesh) KV("LOD", "%d", p.lods);
            if (!p.textures.empty()) KV("Textures", "%d", (int)p.textures.size());
        }
        ImGui::EndTable();
    }
    if (n.kind == K_MEMBER && p.ready) {
        SectionTitle("ACTIONS");
        if (ImGui::Button("Extract raw...", ImVec2(-1, 0))) ExtractRaw();
        if (p.isMesh && ImGui::Button("Open in 3D", ImVec2(-1, 0))) S.forceTab = T_3D;
        if (!p.textures.empty() && ImGui::Button("Show textures", ImVec2(-1, 0))) S.forceTab = T_TEXTURES;
    }
    SectionTitle("LEGEND");
    const char* legend[] = {"archive", "folder", "nested archive", "model (v2-4)", "texture dictionary (v5)", "other"};
    ImU32 cols[] = {IM_COL32(232, 178, 82, 255), IM_COL32(200, 170, 110, 255), IM_COL32(150, 130, 230, 255), IM_COL32(90, 200, 150, 255), IM_COL32(90, 170, 255, 255), IM_COL32(140, 146, 156, 255)};
    for (int i = 0; i < 6; i++) { ImGui::ColorButton(legend[i], ImGui::ColorConvertU32ToFloat4(cols[i]), ImGuiColorEditFlags_NoTooltip, ImVec2(10, 10)); ImGui::SameLine(); ImGui::TextColored(C_DIM, "%s", legend[i]); }
}

// What a first start needs, and which of it is there
struct SetupState { std::string key; double when = -1; bool game = false, names = false; int archives = 0; std::vector<std::string> missing; } g_setup;
void LookAtSetup() {
    const std::string key = std::string(S.sGame) + "|" + S.sLists; SetupState& s = g_setup;
    if (s.key == key && s.when >= 0 && ImGui::GetTime() - s.when < 2) return;
    s = SetupState(); s.key = key; s.when = ImGui::GetTime(); std::error_code ec;
    s.names = S.sLists[0] && fs::is_regular_file(fs::path(Wide(S.sLists)) / L"rpf9_names.tsv", ec);
    s.game = S.sGame[0] && fs::is_regular_file(fs::path(Wide(S.sGame)) / L"common.rpf", ec); if (!s.game) return;
    for (auto& [name, path] : ArchivesIn(Wide(S.sGame))) { s.archives++; if (!TableThere(name, path)) s.missing.push_back(name); }
}
void DrawSettings() {
    if (S.settingsOpen) {
        auto& b = S.cfg.b;
        CopyField(S.sLists, b.lists); CopyField(S.sGame, b.game.empty() ? b.game : Nearby(b.game, L"common.rpf", {L"game", L"Content"}));
        CopyField(S.sExe, b.exe); CopyField(S.sKeybank, b.keybank); CopyField(S.sCrypt, b.cryptCfg);
        g_setup.when = -1; ImGui::OpenPopup("Set up"); S.settingsOpen = false;
    }
    ImGui::SetNextWindowSize(ImVec2(860, 0), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("Set up", nullptr)) return;
    LookAtSetup(); const SetupState& s = g_setup; const bool crypt = crypt::Ready(), tables = s.game && (crypt || s.missing.empty()); std::wstring pick;
    auto text = [](const ImVec4& c, const std::string& t) { ImGui::PushTextWrapPos(0); ImGui::TextColored(c, "%s", t.c_str()); ImGui::PopTextWrapPos(); };
    auto field = [&](const char* label, char* buf, const wchar_t* title) {
        ImGui::PushID(label); const float w = ImGui::CalcTextSize("Browse...").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetStyle().ItemSpacing.x; bool chosen = false;
        ImGui::SetNextItemWidth(title ? -w : -1); ImGui::InputText("##", buf, 512);
        if (title) { ImGui::SameLine(); if (ImGui::Button("Browse...")) { pick = PickFolderDialog(title); chosen = !pick.empty(); } }
        ImGui::PopID(); return chosen;
    };
    text(C_DIM, "The map and the models are read from your own copy of the game: show where it is, the rest happens by itself. Texture packs (.ttpf) open without it: \"TTPF textures\", top right.");

    ImGui::Spacing(); ImGui::SeparatorText("The game's folder");
    if (field("game", S.sGame, L"Choose the game's folder")) CopyField(S.sGame, Nearby(pick, L"common.rpf", {L"game", L"Content"}));
    text(s.game ? C_OK : C_BAD, s.game ? "OK: " + std::to_string(s.archives) + " archives. The first start takes about a minute and some 6 GB on the disk of your user folder." : S.sGame[0] ? "common.rpf is not in this folder." : "Choose the folder that holds common.rpf and the other .rpf archives of your own copy of the game.");

    static bool askNames = false; if (ImGui::IsWindowAppearing()) askNames = !s.names;       // they come with the program
    if (askNames) {
    ImGui::Spacing(); ImGui::SeparatorText("The lists of names, from OpenVI");
    if (field("names", S.sLists, L"Choose OpenVI's folder")) CopyField(S.sLists, Nearby(pick, L"rpf9_names.tsv", {L"data", L"OpenVI\\data"}));
    text(s.names ? C_OK : C_BAD, s.names ? "OK" : "rpf9_names.tsv is not here. Download OpenVI (Code > Download ZIP), unpack it and choose its folder.");
    if (!s.names && ImGui::Button("Open OpenVI's page")) ShellExecuteW(g_hwnd, L"open", L"https://github.com/PhialsBasement/OpenVI", nullptr, nullptr, SW_SHOWNORMAL);
    }

    if (s.game && !crypt && !s.missing.empty()) {
        ImGui::Spacing(); ImGui::SeparatorText("Another version of the game");
        text(C_BAD, std::to_string(s.missing.size()) + " of " + std::to_string(s.archives) + " archives are of another version than the program knows. Look for a newer LeonidaWalker first.");
        text(C_DIM, "Or have OpenVI make their tables of contents, which are encrypted; this program does not decrypt. Set OpenVI up as its README says, then run this in PowerShell. This window sees by itself when they are there.");
        static std::string cmd; const fs::path here = fs::path(S.exeDir), script = fs::exists(here / L"make_tables.py") ? here / L"make_tables.py" : here / L"tools" / L"make_tables.py";
        cmd = "python \"" + Utf8(script.wstring()) + "\" \"" + (s.names ? Utf8(fs::path(Wide(S.sLists)).parent_path().wstring()) : "<OpenVI's folder>") + "\" \"" + S.sGame + "\"";
        ImGui::PushID("cmd"); const float w = ImGui::CalcTextSize("Copy").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetStyle().ItemSpacing.x; ImGui::SetNextItemWidth(-w);
        ImGui::InputText("##", cmd.data(), cmd.size() + 1, ImGuiInputTextFlags_ReadOnly); ImGui::SameLine(); if (ImGui::Button("Copy")) ImGui::SetClipboardText(cmd.c_str()); ImGui::PopID();
    }
    if (crypt) {
        ImGui::Spacing(); ImGui::SeparatorText("Encrypted files");
        text(C_DIM, "Opened with the game's own program file and your key files. OpenVI's README says how those are recovered (find_keybank, cryptfind, rpf9_roles).");
        ImGui::TextColored(C_DIM, "Game executable (RPF9_EXE)"); field("exe", S.sExe, nullptr);
        ImGui::TextColored(C_DIM, "Key packages (RPF9_KEYBANK)"); field("keys", S.sKeybank, nullptr);
        ImGui::TextColored(C_DIM, "Crypt config (RPF9_CRYPT_CFG)"); field("cfg", S.sCrypt, nullptr);
    }
    ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
    ImGui::BeginDisabled(!tables || !s.names);
    if (ImGui::Button("Save and start")) {
        auto& b = S.cfg.b;
        if (b.game != Wide(S.sGame) && b.exe == Wide(S.sExe)) CopyField(S.sExe, (fs::path(Wide(S.sGame)) / L"game_scarlett_master.exe").wstring());
        b.lists = Wide(S.sLists); b.game = Wide(S.sGame);
        b.exe = Wide(S.sExe); b.keybank = Wide(S.sKeybank); b.cryptCfg = Wide(S.sCrypt);
        SaveSettings(); StartFiles(); S.worldAuto = S.worldAuto || S.inWorld; ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine(); if (ImGui::Button("Save and close")) { S.cfg.b.lists = Wide(S.sLists); S.cfg.b.game = Wide(S.sGame); S.cfg.b.exe = Wide(S.sExe); S.cfg.b.keybank = Wide(S.sKeybank); S.cfg.b.cryptCfg = Wide(S.sCrypt); SaveSettings(); ImGui::CloseCurrentPopup(); }
    ImGui::SameLine(); if (ImGui::Button("Cancel")) { if (!fs::exists(S.cfg.file)) SaveSettings(); ImGui::CloseCurrentPopup(); }      // (not asked again)
    ImGui::SameLine(); ImGui::TextColored(C_DIM, "kept in rpf9_settings.ini beside the program");
    ImGui::EndPopup();
}
} // namespace
std::wstring SaveFileDialog(const std::wstring& def, const wchar_t* filter, const wchar_t* ext) { return SaveDialog(def, filter, ext); }

// ------------------------------------------------------------------ dışa açık
int Rpf9Screen() { return S.cfg.screen; }
void Rpf9Init(const std::wstring& exeDir) { S.exeDir = exeDir; LoadSettings(); }

void Rpf9CommandLine(const std::wstring& openPath, const std::wstring& tab, int lod) {
    S.cmdOpen = openPath; S.cmdLod = lod;
    for (int i = 0; i < T_COUNT; i++) if (Wide(kTabNames[i]) == tab) S.cmdTab = i;
    if (tab == L"3d") S.cmdTab = T_3D; else if (tab == L"textures") S.cmdTab = T_TEXTURES; else if (tab == L"decoded") S.cmdTab = T_DECODED;
    else if (tab == L"hex") S.cmdTab = T_HEX; else if (tab == L"info") S.cmdTab = T_INFO;
}

// testing aid (--shots): moves the camera of the loaded world; x,y,z,yaw,pitch and optionally boxes, ray tracing, decals, detail, hour, weather
void Rpf9WorldMoveTo(const std::wstring& cam) {
    float c[5], hour = S.world.hour; int boxes = 0, rtOn = 0, decals = 1, fine = 1, weather = S.world.weather;
    if (swscanf_s(cam.c_str(), L"%f,%f,%f,%f,%f,%d,%d,%d,%d,%f,%d", &c[0], &c[1], &c[2], &c[3], &c[4], &boxes, &rtOn, &decals, &fine, &hour, &weather) < 5) return;
    S.world.hour = hour; S.world.weather = weather;
    S.world.SetCamera(c[0], c[1], c[2], c[3], c[4]);
    S.world.showMissing = boxes != 0; S.world.rtShadows = rtOn != 0; S.world.decals = decals != 0; S.world.detail = fine != 0;
}
void Rpf9WorldCommandLine(const std::wstring& tile, const std::wstring& cam) {
    if (!tile.empty()) snprintf(S.worldTile, sizeof S.worldTile, "%s", Utf8(tile).c_str());
    int boxes = 0, rtOn = 1, decals = 1;   // optional 6th value: 1 = boxes for missing models; 7th: 0 = no ray traced
                                           // shadows; 8th: 0 = no decals (testing)
    if (!cam.empty() && swscanf_s(cam.c_str(), L"%f,%f,%f,%f,%f,%d,%d,%d", &S.worldCam[0], &S.worldCam[1], &S.worldCam[2], &S.worldCam[3], &S.worldCam[4], &boxes, &rtOn, &decals) >= 5)
        S.worldCamSet = true;
    S.world.decals = decals != 0;
    S.world.showMissing = boxes != 0;
    S.world.rtShadows = rtOn != 0;
    S.worldAuto = true;
    if (const char* p = getenv("TTPF_PICK")) sscanf_s(p, "%f,%f", &S.world.pickAt[0], &S.world.pickAt[1]);      // testing aid: right click there
}

static void Rpf9Frame() {
    if (!S.started) { StartFiles(); std::error_code ec; if (!S.files || !fs::exists(IndexPaths().names, ec) || getenv("TTPF_SETUP")) S.settingsOpen = true; }      // the first start: what is missing
    if (!S.meshInit) { S.mesh.Init(g_dev, g_ctx); S.meshInit = true; }
    if (!S.worldInit) { S.world.Init(g_dev, g_ctx); S.worldInit = true; if (const char* fl = getenv("TTPF_FINEST")) S.world.finestLevel = atoi(fl); }   // testing aid
    if (S.files) S.files->Poll();
    // the decryption's memory (some 170 MB) goes back when nobody has needed the files for a while
    static double used = 0; static bool held = false; if ((S.files && S.files->busy()) || !S.fromFiles.empty() || S.worldIndex.valid()) { used = ImGui::GetTime(); held = true; } else if (held && ImGui::GetTime() - used > 20) { static std::future<void> gone; gone = std::async(std::launch::async, crypt::Release); held = false; }      // (takes 60 ms)
    for (size_t i = 0; i < S.fromFiles.size();) {
        if (S.fromFiles[i].f.wait_for(std::chrono::seconds(0)) != std::future_status::ready) { i++; continue; }
        auto x = std::move(S.fromFiles[i]); S.fromFiles.erase(S.fromFiles.begin() + i); Reply r = x.f.get(); x.done(r);
    }
    if (S.worldIndex.valid() && S.worldIndex.wait_for(std::chrono::seconds(0)) == std::future_status::ready) { Reply r = S.worldIndex.get(); S.worldIndexed(r); }
    if (S.worldBuild.valid() && S.worldBuild.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto show = S.worldBuild.get(); S.worldLoading = false; show();
    }
    TakeNative(8);              // some 8 ms of models a frame
    PERF("panels");
    atlas::Poll();
    // Opt-in synthetic OBJ/PNG export smoke test.
    static bool exportTestDone=false;
    if(!exportTestDone) if(const wchar_t* dir=_wgetenv(L"TTPF_TEST_OBJ_EXPORT")) {
        exportTestDone=true;
        const uint8_t pixels[]={255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,255,255};
        D3D11_TEXTURE2D_DESC d{}; d.Width=d.Height=2; d.MipLevels=d.ArraySize=1;
        d.Format=DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count=1; d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{pixels,8,0}; ID3D11Texture2D* tex=nullptr; ID3D11ShaderResourceView* srv=nullptr;
        bool ok=SUCCEEDED(g_dev->CreateTexture2D(&d,&data,&tex));
        if(ok) ok=SUCCEEDED(g_dev->CreateShaderResourceView(tex,nullptr,&srv));
        std::filesystem::path folder(dir);
        if(ok) ok=ExportDiffuse(srv,(folder/L"texture_0000000000001234.png").wstring());
        MeshView mesh; MeshPart part; part.name="Test"; part.hasUV=true; part.diffuse=0x1234;
        part.pos={0,0,0, 1,0,0, 0,1,0}; part.nrm={0,0,1, 0,0,1, 0,0,1};
        part.uv={0,0, 1,0, 0,1}; part.idx={0,1,2}; mesh.parts().push_back(std::move(part));
        if(ok) ok=mesh.SaveObj((folder/L"test.obj").wstring(),{0x1234});
        std::ofstream(folder/L"result.txt")<<(ok?"pass":"fail");
        if(srv) srv->Release(); if(tex) tex->Release();
    }
    TickObjExport();
    static bool modelExportTest=false;
    if(!modelExportTest && S.inModel && !S.mvExportParts.empty()) if(const wchar_t* out=_wgetenv(L"TTPF_TEST_MODEL_EXPORT")) { modelExportTest=true; QueueModelObj(out); }
    PERF("poll");
    if (S.worldAuto) { S.worldAuto = false; LoadWorld(false); }
    // testing aid: TTPF_FIND=<text> searches and opens the first member found; TTPF_EXPAND=<archive>/<folder>/... opens these in the tree
    static const char* find = getenv("TTPF_FIND"); static const char* expand = getenv("TTPF_EXPAND"); static bool asked = false;
    if (find && !S.roots.empty()) { if (!asked) { snprintf(S.search, sizeof S.search, "%s", find); asked = true; RunSearch(); } else if (!S.searching) { for (int i : S.results) if (S.nodes[i].kind == K_MEMBER) { SelectNode(i); break; } find = nullptr; } }
    if (expand) { const std::string way = std::string(expand) + "/"; for (size_t i = 0; i < S.nodes.size(); i++) if (!S.nodes[i].open && !way.compare(0, S.nodes[i].path.size() + 1, S.nodes[i].path + "/")) { S.nodes[i].open = true; S.rowsDirty = true; LoadChildren((int)i); } }
}

void Rpf9ModelCommandLine(const std::wstring& name, int lod, const std::wstring& cam, const std::wstring& sign, bool standins) {
    snprintf(S.mvFind, sizeof S.mvFind, "%s", Utf8(name).c_str());
    snprintf(S.mvText, sizeof S.mvText, "%s", Utf8(sign).c_str());
    S.mvLod = lod; S.mvStandins = standins; S.mvAuto = S.mvFind[0] != 0;
    if (!cam.empty()) S.mvCamSet = swscanf_s(cam.c_str(), L"%f,%f,%f,%f,%f,%f", &S.mvCam[0], &S.mvCam[1], &S.mvCam[2], &S.mvCam[3], &S.mvCam[4], &S.mvCam[5]) == 6;
}

void Rpf9ModelDraw(float h) {
    S.inWorld = S.inClothes = false; S.inModel = true;
    EnsureModelViewer();
    Rpf9Frame();
    if (S.mvAuto) { S.mvAuto = false; ModelFind(true); }
    if (S.world.pickNew && S.files) ModelOpenPicked();
    float leftW = 330, rightW = 330, sp = ImGui::GetStyle().ItemSpacing.x;
    ImGui::BeginChild("mleft", ImVec2(leftW, h), ImGuiChildFlags_Borders); DrawModelList(); ImGui::EndChild();
    ImGui::SameLine();
    float cw = ImGui::GetContentRegionAvail().x - rightW - sp;
    ImGui::BeginChild("mcenter", ImVec2(cw, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse); DrawModelView(); ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("mright", ImVec2(rightW, h), ImGuiChildFlags_Borders); DrawModelParts(); ImGui::EndChild();
    DrawSettings();
}

void Rpf9ClothesDraw(float h) {
    S.inWorld = S.inModel = false; S.inClothes = true;
    Rpf9Frame();
    clothes::Draw(h, S.meshes, IndexPaths());
    DrawSettings();
}

void Rpf9WorldDraw(float h) {
    S.inModel = S.inClothes = false;
    S.inWorld = true;
    Rpf9Frame();
    // Opt-in smoke test for the collision-to-model handoff.
    static bool testCollisionViewer=std::getenv("TTPF_TEST_COLLISION_VIEWER")!=nullptr;
    if(testCollisionViewer) {
        testCollisionViewer=false;
        editor::Collision c; c.name="Synthetic collision box"; c.geometry=editor::CollisionBox(4,3,2);
        OpenCollisionModel(c);
    }
    float toolbarH = ImGui::GetFrameHeightWithSpacing()*2 + ImGui::GetStyle().WindowPadding.y*2;
    ImGui::BeginChild("worldtoolbar", ImVec2(0,toolbarH), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
    DrawWorldToolbar();
    ImGui::EndChild();
    h = std::max(20.f, h-toolbarH-ImGui::GetStyle().ItemSpacing.y);
    float rightW = std::min(480.f, std::max(330.f, ImGui::GetContentRegionAvail().x*0.30f)), sp = ImGui::GetStyle().ItemSpacing.x;
    float cw = ImGui::GetContentRegionAvail().x - rightW - sp;
    ImGui::BeginChild("wcenter", ImVec2(cw, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    DrawWorld();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("wright", ImVec2(rightW, h), ImGuiChildFlags_Borders);
    DrawRight();
    ImGui::EndChild();
    DrawSettings();
    if (!S.world.empty()) PumpWorld();
    static bool toModel = GetEnvironmentVariableW(L"TTPF_TO_MODEL", nullptr, 0) > 0;     // testing aid: on to the Model tab
    if (toModel && S.world.pickNew) { toModel = false; g_modelRequest = true; }
}

void Rpf9Draw(float h) {
    S.inWorld = S.inModel = S.inClothes = false;
    Rpf9Frame();
    float leftW = 400, rightW = 300, sp = ImGui::GetStyle().ItemSpacing.x;
    ImGui::BeginChild("r9left", ImVec2(leftW, h), ImGuiChildFlags_Borders);
    DrawLeft();
    ImGui::EndChild();
    ImGui::SameLine();
    float cw = ImGui::GetContentRegionAvail().x - rightW - sp;
    ImGui::BeginChild("r9center", ImVec2(cw, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (ImGui::BeginTabBar("r9tabs")) {
        for (int i = 0; i < T_COUNT; i++) {
            ImGuiTabItemFlags f = S.forceTab == i ? ImGuiTabItemFlags_SetSelected : 0;
            if (ImGui::BeginTabItem(kTabNames[i], nullptr, f)) {
                S.tab = i;
                switch (i) {
                case T_INFO: DrawInfo(); break; case T_HEX: DrawHex(); break; case T_DECODED: DrawDecoded(); break;
                case T_TEXTURES: DrawTextures(); break; case T_3D: Draw3D(); break; case T_TEXT: DrawText(); break;
                }
                ImGui::EndTabItem();
            }
        }
        S.forceTab = -1;
        ImGui::EndTabBar();
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("r9right", ImVec2(rightW, h), ImGuiChildFlags_Borders);
    DrawRight();
    ImGui::EndChild();
    DrawSettings();
    if (!S.world.empty()) PumpWorld();      // keeps streaming in the background
}

void Rpf9StatusBar() {
    ImGui::TextColored(S.files ? C_OK : S.started ? C_BAD : C_WARN, "%s", S.files ? "Game files open" : S.started ? "Game files not open" : "Game files");
    if (S.files && S.files->busy()) { ImGui::SameLine(); ImGui::TextColored(C_WARN, "  working: %s", S.files->busyWhat().c_str()); }
    if (S.sel >= 0 && S.sel < (int)S.nodes.size()) { ImGui::SameLine(0, 24); ImGui::TextColored(C_DIM, "%s", S.nodes[S.sel].path.c_str()); }
    if (!S.status.empty()) { ImGui::SameLine(0, 24); ImGui::TextColored(C_ACC, "%s", S.status.c_str()); }
}

void Rpf9MenuItems() {
    if (ImGui::MenuItem("Settings...")) S.settingsOpen = true;
    if (ImGui::MenuItem("Open the files again")) StartFiles();
    ImGui::Separator();
    bool member = S.pv.ready;
    if (ImGui::MenuItem("Extract raw...", nullptr, false, member)) ExtractRaw();
    if(S.inModel) { if(ImGui::MenuItem("Save OBJ...",nullptr,false,!S.mvExportParts.empty())) SaveModelObj(); }
    else if (ImGui::MenuItem("Save OBJ...", nullptr, false, !S.mesh.empty())) SaveObj();
    if (ImGui::MenuItem("Save texture as PNG...", nullptr, false, !S.texRgba.empty())) SaveTexPng();
}

// testing aid (TTPF_LAPSE=<path prefix>): what the loading looks like. A picture 2, 4, 7, 11, 16, 23, 32 and 45 s after the map
// came, and a line a second in <prefix>log.txt
std::wstring Rpf9Lapse() {
    static const wchar_t* prefix = _wgetenv(L"TTPF_LAPSE");
    if (!prefix || S.world.empty() || S.worldLoading) return L"";
    static const double t0 = ImGui::GetTime();
    static size_t next = 0; static int sec = -1;
    static FILE* log = _wfopen((std::wstring(prefix) + L"log.txt").c_str(), L"w");
    static const bool quiet = getenv("TTPF_LAPSE_QUIET") != nullptr;          // only TTPF_FLY and TTPF_WIGGLE
    const double t = ImGui::GetTime() - t0, at[] = {2, 4, 7, 11, 16, 23, 32, 45};
    static double prev = t; static FILE* slow = _wfopen((std::wstring(prefix) + L"slow.txt").c_str(), L"w");
    if (slow && t - prev > 0.4) { fprintf(slow, "%.1f s: a frame of %.1f s, world %.0f ms, sky %.0f ms\n", t, t - prev, S.world.lastMs, S.world.timecycle.ms); fflush(slow); }
    prev = t;
    if (log && !quiet && (int)t != sec) {
        sec = (int)t;
        const atlas::Traffic tr = atlas::TakeTraffic();
        DXGI_QUERY_VIDEO_MEMORY_INFO vm{};
        IDXGIDevice* dd = nullptr; IDXGIAdapter* ad = nullptr; IDXGIAdapter3* a3 = nullptr;
        if (g_dev && SUCCEEDED(g_dev->QueryInterface(&dd)) && SUCCEEDED(dd->GetAdapter(&ad)) && SUCCEEDED(ad->QueryInterface(&a3)))
            { a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &vm); fprintf(log, "shared %.0f of %.0f MB ", vm.CurrentUsage / 1048576.0, vm.Budget / 1048576.0); a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &vm); }
        if (a3) a3->Release(); if (ad) ad->Release(); if (dd) dd->Release();
        int a = 0, b = 0, c = 0, n = 0; atlas::Counts(a, b, c);
        for (auto& m : S.world.models()) n += m.state == WorldModel::Loaded;
        { PROCESS_MEMORY_COUNTERS_EX pm = {sizeof pm}; GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pm, sizeof pm); HEAP_SUMMARY hs = {sizeof hs}; HeapSummary(GetProcessHeap(), 0, &hs);
          fprintf(log, "RAM own %zu MB (most %zu), in use %zu, heap %zu of %zu; %s ", pm.PrivateUsage >> 20, pm.PeakPagefileUsage >> 20, pm.WorkingSetSize >> 20, hs.cbAllocated >> 20, hs.cbCommitted >> 20, S.world.Memory().c_str()); }
        fprintf(log, "read %d failed %d ", S.nativeDone, S.nativeFailed);
        fprintf(log, "%3d s  visible %6d  drawn %6d  waiting %5d  grey parts %5d  holes %d + %d  models %5d  textures %5d (%.0f MB)  %.0f fps, cpu %.1f ms, sent %.0f MB in %d (again %d), dropped %d, models %.0f MB, card %.0f of %.0f MB\n", sec, S.world.visible,
                S.world.drawn, S.world.waiting, S.world.grey, S.world.holes, S.world.holesTex, n, a, atlas::GpuBytes() / 1048576.0, ImGui::GetIO().Framerate, S.world.cpuMs, tr.sent / 1048576.0, tr.uploads, tr.again, tr.dropped, S.world.gpuBytes / 1048576.0,
                vm.CurrentUsage / 1048576.0, vm.Budget / 1048576.0);
        if (sec == 11 || sec == 30) fprintf(log, "%s", atlas::Kinds().c_str());
        fflush(log);
    }
    // TTPF_FLY: metres a second straight ahead from 12 s on
    static const char* fly = getenv("TTPF_FLY"); static double flown = 12;
    if (fly && t > flown) {
        const float step = (float)((t - flown) * atof(fly)); flown = t;
        S.world.cam[0] += cosf(S.world.yaw) * step; S.world.cam[1] += sinf(S.world.yaw) * step;
    }
    // TTPF_WIGGLE: from 14 s on what a hand does with the mouse: 1.5 s of turning a little, 2.5 s of rest, there and back
    static const char* wig = getenv("TTPF_WIGGLE"); static double wigged = 14;
    if (wig && t > wigged) {
        const double in = fmod(t - 14, 4); const int turn = (int)((t - 14) / 4);
        if (in < 1.5) S.world.yaw += (float)((t - wigged) * atof(wig) * 3.14159265 / 180 / 1.5) * (turn % 4 < 2 ? 1 : -1);
        wigged = t;
    }
    if (quiet || next >= std::size(at) || t < at[next]) return L"";
    wchar_t n[16]; swprintf_s(n, L"%02d.png", (int)at[next++]);
    return std::wstring(prefix) + n;
}

bool Rpf9Busy() {
    return (S.inClothes && clothes::Busy()) || !S.started || (S.files && S.files->busy()) || S.pv.loading || S.meshLoading || S.texLoading || !S.cmdOpen.empty() ||
           (S.tab == T_3D && S.mesh.shade == SHADE_TEXTURED && !S.mesh.empty() && atlas::Busy()) || S.worldAuto || !S.fromFiles.empty() ||
           !objExport.path.empty() || (S.inModel && (S.mvAuto || S.mvFinding || S.mvLoading || (S.mv.textured && atlas::Busy()))) ||
           (S.inWorld && (S.world.pickAt[0] >= 0 || S.worldLoading || S.worldInflight > 0 || (S.world.textured && atlas::Busy())));
}

void Rpf9Shutdown() {
    clothes::Shutdown();
    S.worldSteps.stop = true; for (auto& x : S.fromFiles) x.f.wait();
    if (S.worldIndex.valid()) S.worldIndex.wait();
    if (S.worldBuild.valid()) S.worldBuild.wait();
    S.native.reset(); S.files.reset(); S.meshes.reset();
    if (S.meshInit) S.mesh.Shutdown();
    if (S.worldInit) S.world.Shutdown();
    if (S.mvInit) S.mv.Shutdown();
    atlas::Shutdown();
    S.tex.Release();
}
