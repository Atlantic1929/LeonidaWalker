// What the panels share: the state of the program's side of the game's files (archives, world, model viewer), and what each file offers the others
#pragma once
#include "app_common.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <commdlg.h>
#include <cstdarg>
#include <dxgi1_4.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <psapi.h>
#include <set>
#include <shellapi.h>
#include <thread>
#include <unordered_map>

#include "atlas.h"
#include "clothes.h"
#include "crypt.h"
#include "mesh_view.h"
#include "native_mesh.h"
#include "parallel.h"
#include "perf.h"
#include "places.h"
#include "rt_shadow.h"
#include "service.h"
#include "timecycle_files.h"
#include "ttpf.h"
#include "world_index.h"
#include "world_view.h"

using ttpf::Utf8;
using ttpf::Wide;
using ttpf::FmtBytes;
namespace fs = std::filesystem;
extern int g_loadThreadsArg;               // --load-threads N (this run only, not saved)
extern std::string g_gpuName, g_apiName;

namespace app {
const ImVec4 C_DIM(0.55f, 0.58f, 0.63f, 1), C_OK(0.30f, 0.76f, 0.54f, 1), C_BAD(0.90f, 0.39f, 0.42f, 1),
    C_ACC(0.31f, 0.63f, 1.0f, 1), C_WARN(0.88f, 0.70f, 0.32f, 1);

enum Kind { K_ROOT, K_FOLDER, K_ARCHIVE, K_MEMBER };

enum Tab { T_INFO, T_HEX, T_DECODED, T_TEXTURES, T_3D, T_TEXT, T_COUNT };
inline const char* const kTabNames[T_COUNT] = {"Info", "Hex", "Decoded", "Textures", "3D", "Text"};
// the city centre: the four tiles around (0, 0)
inline const char* const kDefaultTile = "all";
inline const char* const kLodLevelNames[] = {"HD", "LOD", "SLOD1", "SLOD2", "SLOD3", "SLOD4", "instances", "?"};

struct Node {
    int bid = -1;                // its number at the service (service.h)
    std::string label, path, type, alias;   // alias: its name inside the resource itself (for those whose name's hash is unknown)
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
    // search
    char search[160] = "";
    bool searchMode = false, searching = false;
    std::vector<int> results; std::string searchInfo;
    // preview
    Preview pv; int gen = 0;
    int tab = T_INFO, forceTab = -1;
    // 3D
    MeshView mesh; bool meshInit = false; int lod = 0; bool meshLoading = false; int meshFor = -1; std::string meshErr;
    // textures
    int texSel = 0, texFor = -1; bool texLoading = false; std::string texErr;
    GpuTex tex; std::vector<uint8_t> texRgba; int texW = 0, texH = 0;
    float zoom = 1, panX = 0, panY = 0; bool fitNext = true; int texBg = 0;
    // decoded view
    bool decodedAsText = false; std::map<const json::Value*, int> arrayLimit;
    // hex
    char hexGo[24] = ""; int hexJump = -1;
    std::string status;
    bool settingsOpen = false;
    char sLists[512], sGame[512], sExe[512], sKeybank[512], sCrypt[512];
    // tests from the command line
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
    WorldView mv; bool mvInit = false, inModel = false, inClothes = false, inVehicles = false;
    char mvFind[256] = "", mvText[256] = ""; bool mvAll = false, mvOpenFirst = false, mvFinding = false, mvMore = false; std::string mvFound;
    std::vector<ModelRow> mvRows; ModelRow mvModel{"", "", -1};
    std::vector<ModelPart> mvParts; std::vector<int> mvLods; std::vector<std::string> mvDrawables, mvTexts;
    int mvLod = 0, mvLodShown = 0, mvSample = 0, mvBoards = 0, mvHidden = 0, mvGen = 0, mvLoading = 0; bool mvStandins = false, mvAuto = false;
    std::string mvErr; float mvMin[3] = {}, mvMax[3] = {}; size_t mvVerts = 0, mvTris = 0;
    std::string mvSign;      // texts of the entity picked in the world view (JSON), until the service has found them
    bool mvCamSet = false; float mvCam[6] = {110, -12, 0};      // command line: yaw, pitch, distance (0: fit), point looked at
};
extern State S;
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

struct Everything {              // the entities, then the instances
    std::vector<WorldEntity>& ents; std::vector<WorldInstance>& insts;
    struct One { int model; bool hasM; float x, y, z, lodDist; };
    size_t size() const { return ents.size() + insts.size(); }
    One operator[](size_t i) const { if (i < ents.size()) { auto& e = ents[i]; return {e.model, e.hasM, e.m[3], e.m[7], e.m[11], e.lodDist}; } auto& q = insts[i - ents.size()]; return {q.model, true, q.pos[0], q.pos[1], q.pos[2], q.lodDist}; }
    float& nearDist(size_t i) { return i < ents.size() ? ents[i].nearDist : insts[i - ents.size()].nearDist; }
    int& model(size_t i) { return i < ents.size() ? ents[i].model : insts[i - ents.size()].model; }
};

// settings.cpp
std::wstring EnvW(const wchar_t* k);
void LoadSettings();
void SaveSettings();
void DrawSettings();

// game_files.cpp
void Ask(const std::string& cmd, const std::string& args, Service::Callback done, const std::string& tag = "");
std::wstring Nearby(const std::wstring& chosen, const wchar_t* file, std::initializer_list<const wchar_t*> inside);
std::map<std::string, std::wstring> ArchivesIn(const std::wstring& game);
bool TableThere(const std::string& name, const std::wstring& archive);
void StartFiles();
world_index::Paths IndexPaths();
void FromFiles(const char* name, const std::string& args, std::function<json::Value(rpf9::Archives&, const world_index::Paths&)> make, std::function<void(Reply&)> done);

// archive_tree.cpp
void ResetTree();
int AddNode(const json::Value& r, int parent);
void LoadChildren(int i);
void SelectNode(int i);
void OpenPath(const std::string& path, int into);
void RequestMesh();
void RequestTexture();
std::wstring SaveDialog(const std::wstring& def, const wchar_t* filter, const wchar_t* ext);
void ExtractRaw();
void SaveObj();
void SaveTexPng();
void RunSearch();
void DrawLeft();

// archive_preview.cpp
void DrawInfo();
void DrawHex();
void DrawDecoded();
void DrawText();
void DrawTextures();
void Draw3D();
void DrawRight();

// batch_lods.cpp
void BatchLodBands(Everything ents, std::vector<WorldModel>& models);

// world_load.cpp
void StartLog(const char* what);
void ApplyPlaces();
void LoadWorld(bool rebuild);

// model_loader.cpp
int DefaultLoadThreads();
int LoadThreads();
std::vector<WorldPart> ParseParts(Reply& r);
double TakeNative(double ms);
void PumpWorld();

// world_tab.cpp
void DrawWorld();

// world_panel.cpp
void WearSlider(WorldView& w);
void DrawWorldOptions();
void DrawWorldInfo();
void DrawWorldPlaces();

// model_tab.cpp
std::string ModelLabel(const WorldModel& m);
void ModelFind(bool openFirst);
void ModelOpenPath(const std::string& path);
void ModelOpenPicked();
void DrawModelList();
void DrawModelView();
void DrawModelParts();

// vehicle_tab.cpp
void VehiclesDraw(float h);
bool VehiclesBusy();
void VehiclesShutdown();

// widgets.cpp
void PushMono();
void PopMono();
void SectionTitle(const char* s);
void KV(const char* k, const char* fmt, ...);
void CenterMessage(ImDrawList* dl, ImVec2 p0, ImVec2 sz, const std::string& msg, ImU32 col);
std::string Lower(std::string s);
} // namespace app
