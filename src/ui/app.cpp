// The archives, the world and the model viewer as the main window sees them (app_common.h: Rpf9...)
#include "app_state.h"

int g_loadThreadsArg = 0;
namespace app { State S; }
using namespace app;

std::wstring SaveFileDialog(const std::wstring& def, const wchar_t* filter, const wchar_t* ext) { return SaveDialog(def, filter, ext); }
// ------------------------------------------------------------------ for the main window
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
    S.inWorld = S.inClothes = S.inVehicles = false; S.inModel = true;
    if (!S.mvInit) {                     // before the answers are taken: its answer may bring a mesh
        S.mv.Init(g_dev, g_ctx); S.mvInit = true;
        S.mv.orbit = true; S.mv.allowRt = S.mv.rtShadows = false; S.mv.fog = S.mv.water = S.mv.grass = false;
    }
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
    S.inWorld = S.inModel = S.inVehicles = false; S.inClothes = true;
    Rpf9Frame();
    clothes::Draw(h, S.meshes, IndexPaths());
    DrawSettings();
}

void Rpf9VehiclesDraw(float h) {
    S.inWorld = S.inModel = S.inClothes = false; S.inVehicles = true;
    Rpf9Frame();
    VehiclesDraw(h);
    DrawSettings();
}

void Rpf9WorldDraw(float h) {
    S.inModel = S.inClothes = S.inVehicles = false;
    S.inWorld = true;
    Rpf9Frame();
    float rightW = 360, sp = ImGui::GetStyle().ItemSpacing.x;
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
    S.inWorld = S.inModel = S.inClothes = S.inVehicles = false;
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
    if (ImGui::MenuItem("Save OBJ...", nullptr, false, !S.mesh.empty())) SaveObj();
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
    return (S.inClothes && clothes::Busy()) || (S.inVehicles && VehiclesBusy()) || !S.started || (S.files && S.files->busy()) || S.pv.loading || S.meshLoading || S.texLoading || !S.cmdOpen.empty() ||
           (S.tab == T_3D && S.mesh.shade == SHADE_TEXTURED && !S.mesh.empty() && atlas::Busy()) || S.worldAuto || !S.fromFiles.empty() ||
           (S.inModel && (S.mvAuto || S.mvFinding || S.mvLoading || (S.mv.textured && atlas::Busy()))) ||
           (S.inWorld && (S.world.pickAt[0] >= 0 || S.worldLoading || S.worldInflight > 0 || (S.world.textured && atlas::Busy())));
}

void Rpf9Shutdown() {
    clothes::Shutdown(); VehiclesShutdown();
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
