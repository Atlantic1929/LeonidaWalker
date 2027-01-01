// LeonidaWalker: the main window (Win32, Direct3D, Dear ImGui)
#include "app_common.h"
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

#include "atlas.h"
#include "clothes.h"
#include "command_line.h"
#include "device.h"
#include "perf.h"
#include "textures_state.h"
#include "version.h"
#include "world_view.h"

using namespace textures;

bool g_rpf9 = false;     // RPF9 archive browser mode
bool g_world = false;    // world (map) viewer mode
bool g_model = false;    // single model viewer mode (g_world is off)
bool g_vehicles = false; // the vehicles (the others are off)
bool g_clothes = false;  // the clothes (g_world and g_model are off)
bool g_modelRequest = false;
std::vector<std::wstring> g_dropped;

// ============================================================ one frame of the window
static void DrawFrame() {
    ImGuiIO& io = ImGui::GetIO();
    PollFind();
    if (!g_dropped.empty()) { auto d = std::move(g_dropped); g_dropped.clear(); AddPaths(d); }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_O)) AddPaths(OpenFilesDialog());

    ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0); ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("##root", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);

    if (ImGui::BeginMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Open...", "Ctrl+O")) AddPaths(OpenFilesDialog());
            if (ImGui::MenuItem("Open folder...")) { auto f = PickFolderDialog(); if (!f.empty()) AddPaths({f}); }
            ImGui::Separator();
            if (ImGui::MenuItem("Save as PNG...", nullptr, false, A.hasImg)) ExportPNG();
            ImGui::Separator();
            if (ImGui::MenuItem("Exit")) PostMessage(g_hwnd, WM_CLOSE, 0, 0);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("RPF9")) {
            if (ImGui::MenuItem("RPF9 archive browser", nullptr, g_rpf9 && !g_world && !g_model && !g_clothes && !g_vehicles)) { g_rpf9 = true; g_world = g_model = g_clothes = g_vehicles = false; }
            if (ImGui::MenuItem("World viewer", nullptr, g_world)) { g_rpf9 = true; g_world = true; g_model = g_clothes = g_vehicles = false; }
            if (ImGui::MenuItem("Model viewer", nullptr, g_model)) { g_rpf9 = g_model = true; g_world = g_clothes = g_vehicles = false; }
            if (ImGui::MenuItem("Clothes", nullptr, g_clothes)) { g_rpf9 = g_clothes = true; g_world = g_model = g_vehicles = false; }
            if (ImGui::MenuItem("Vehicles", nullptr, g_vehicles)) { g_rpf9 = g_vehicles = true; g_world = g_model = g_clothes = false; }
            ImGui::Separator();
            Rpf9MenuItems();
            ImGui::EndMenu();
        }
        if (!g_rpf9 && ImGui::BeginMenu("View")) {
            const char* n[4] = {"Preview", "Grid", "Hex", "File structure"};
            for (int i = 0; i < 4; i++) if (ImGui::MenuItem(n[i], nullptr, A.tab == i)) A.forceTab = i;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Help")) {
            ImGui::TextColored(C_ACC, "LeonidaWalker " LW_VERSION);
            ImGui::TextColored(C_DIM, "Map, model and texture explorer. Unofficial: not connected to Rockstar Games or Take-Two.");
            ImGui::TextColored(C_DIM, "Contains no game files; needs your own copy of the game.");
            ImGui::Separator();
            ImGui::TextColored(C_DIM, "UI: Dear ImGui (MIT license)");
            ImGui::EndMenu();
        }
        // the modes
        ImGui::SameLine(ImGui::GetWindowWidth() - 630);
        if (ImGui::MenuItem("TTPF textures", nullptr, !g_rpf9)) { g_rpf9 = g_world = g_model = g_clothes = g_vehicles = false; }
        if (ImGui::MenuItem("RPF9 archives", nullptr, g_rpf9 && !g_world && !g_model && !g_clothes && !g_vehicles)) { g_rpf9 = true; g_world = g_model = g_clothes = g_vehicles = false; }
        if (ImGui::MenuItem("World", nullptr, g_world)) { g_rpf9 = true; g_world = true; g_model = g_clothes = g_vehicles = false; }
        if (ImGui::MenuItem("Model", nullptr, g_model)) { g_rpf9 = g_model = true; g_world = g_clothes = g_vehicles = false; }
        if (ImGui::MenuItem("Clothes", nullptr, g_clothes)) { g_rpf9 = g_clothes = true; g_world = g_model = g_vehicles = false; }
        if (ImGui::MenuItem("Vehicles", nullptr, g_vehicles)) { g_rpf9 = g_vehicles = true; g_world = g_model = g_clothes = false; }
        ImGui::EndMenuBar();
    }

    float statusH = ImGui::GetFrameHeight();
    float leftW = 340, rightW = 330, sp = ImGui::GetStyle().ItemSpacing.x;
    float h = ImGui::GetContentRegionAvail().y - statusH - 4;

    if (g_rpf9) {
        if (g_modelRequest) { g_modelRequest = false; g_model = true; g_world = g_clothes = g_vehicles = false; }
        if (g_world) Rpf9WorldDraw(h); else if (g_model) Rpf9ModelDraw(h); else if (g_clothes) Rpf9ClothesDraw(h); else if (g_vehicles) Rpf9VehiclesDraw(h); else Rpf9Draw(h);
        ImGui::Separator();
        Rpf9StatusBar();
        ImGui::End();
        return;
    }
    ImGui::BeginChild("left", ImVec2(leftW, h), ImGuiChildFlags_Borders);
    if (ImGui::Button("Open file")) AddPaths(OpenFilesDialog());
    ImGui::SameLine(); if (ImGui::Button("Open folder")) { auto f = PickFolderDialog(); if (!f.empty()) AddPaths({f}); }
    DrawLeft();
    ImGui::EndChild();
    ImGui::SameLine();

    float cw = ImGui::GetContentRegionAvail().x - rightW - sp;
    ImGui::BeginChild("center", ImVec2(cw, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (ImGui::BeginTabBar("tabs")) {
        const char* n[4] = {"Preview", "Grid", "Hex", "File structure"};
        for (int i = 0; i < 4; i++) {
            ImGuiTabItemFlags f = A.forceTab == i ? ImGuiTabItemFlags_SetSelected : 0;
            if (ImGui::BeginTabItem(n[i], nullptr, f)) {
                A.tab = i;
                switch (i) { case 0: DrawPreview(); break; case 1: DrawGrid(); break; case 2: DrawHex(); break; case 3: DrawStruct(); break; }
                ImGui::EndTabItem();
            }
        }
        A.forceTab = -1;
        ImGui::EndTabBar();
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("right", ImVec2(rightW, h), ImGuiChildFlags_Borders);
    DrawRight();
    ImGui::EndChild();

    // status bar
    Archive* ar = CurArchive();
    ImGui::Separator();
    if (ar) {
        ImGui::TextColored(C_DIM, "%s   %s   %d textures   %d chunks (%d zlib, %d BCPack)   %d listed",
            A.files[A.cur]->name.c_str(), FmtBytes(ar->fileSize).c_str(), (int)ar->textures.size(), (int)ar->chunks.size(), ar->stats.zlib, ar->stats.other, (int)A.rows.size());
        if (!A.status.empty()) { ImGui::SameLine(0, 24); ImGui::TextColored(C_ACC, "%s", A.status.c_str()); }
    } else ImGui::TextColored(C_DIM, "%s", A.status.empty() ? "Ready" : A.status.c_str());
    ImGui::End();
}

// ============================================================ tema
static void ApplyStyle(float scale) {
    ImGuiStyle& s = ImGui::GetStyle();
    ImGui::StyleColorsDark();
    s.WindowPadding = ImVec2(10, 8); s.FramePadding = ImVec2(8, 4); s.ItemSpacing = ImVec2(8, 6); s.CellPadding = ImVec2(5, 2);
    s.FrameRounding = 4; s.ChildRounding = 4; s.PopupRounding = 4; s.TabRounding = 4; s.ScrollbarRounding = 6; s.GrabRounding = 4;
    s.ScrollbarSize = 13; s.ChildBorderSize = 1; s.SeparatorTextBorderSize = 1; s.SeparatorTextPadding = ImVec2(0, 3);
    ImVec4* c = s.Colors;
    auto rgb = [](int r, int g, int b, float a = 1) { return ImVec4(r / 255.f, g / 255.f, b / 255.f, a); };
    c[ImGuiCol_WindowBg] = rgb(20, 22, 26); c[ImGuiCol_ChildBg] = rgb(27, 30, 36); c[ImGuiCol_PopupBg] = rgb(30, 33, 40);
    c[ImGuiCol_MenuBarBg] = rgb(27, 30, 36); c[ImGuiCol_Border] = rgb(46, 51, 60); c[ImGuiCol_Separator] = rgb(46, 51, 60);
    c[ImGuiCol_Text] = rgb(215, 219, 226); c[ImGuiCol_TextDisabled] = rgb(110, 116, 126);
    c[ImGuiCol_FrameBg] = rgb(15, 17, 20); c[ImGuiCol_FrameBgHovered] = rgb(32, 40, 52); c[ImGuiCol_FrameBgActive] = rgb(38, 50, 66);
    c[ImGuiCol_Button] = rgb(34, 38, 45); c[ImGuiCol_ButtonHovered] = rgb(42, 58, 80); c[ImGuiCol_ButtonActive] = rgb(47, 111, 184);
    c[ImGuiCol_Header] = rgb(38, 64, 95); c[ImGuiCol_HeaderHovered] = rgb(34, 46, 62); c[ImGuiCol_HeaderActive] = rgb(47, 111, 184);
    c[ImGuiCol_Tab] = rgb(27, 30, 36); c[ImGuiCol_TabHovered] = rgb(42, 58, 80); c[ImGuiCol_TabSelected] = rgb(38, 64, 95);
    c[ImGuiCol_TabSelectedOverline] = rgb(78, 161, 255);
    c[ImGuiCol_TableHeaderBg] = rgb(30, 33, 40); c[ImGuiCol_TableRowBgAlt] = rgb(255, 255, 255, 0.025f);
    c[ImGuiCol_TableBorderStrong] = rgb(46, 51, 60); c[ImGuiCol_TableBorderLight] = rgb(38, 42, 49);
    c[ImGuiCol_CheckMark] = rgb(78, 161, 255); c[ImGuiCol_SliderGrab] = rgb(78, 161, 255); c[ImGuiCol_PlotHistogram] = rgb(78, 161, 255);
    c[ImGuiCol_ScrollbarBg] = rgb(20, 22, 26); c[ImGuiCol_ScrollbarGrab] = rgb(52, 57, 66);
    s.ScaleAllSizes(scale);
    s.FontScaleDpi = scale;
}

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
static LRESULT WINAPI WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui_ImplWin32_WndProcHandler(h, msg, wp, lp)) return true;
    switch (msg) {
    case WM_SIZE: if (wp == SIZE_MINIMIZED) return 0; g_resizeW = LOWORD(lp); g_resizeH = HIWORD(lp); return 0;
    case WM_SYSCOMMAND: if ((wp & 0xfff0) == SC_KEYMENU) return 0; break;
    case WM_DROPFILES: {
        HDROP d = (HDROP)wp; UINT n = DragQueryFileW(d, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < n; i++) { wchar_t p[MAX_PATH * 4]; DragQueryFileW(d, i, p, MAX_PATH * 4); g_dropped.push_back(p); }
        DragFinish(d); return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// A crash leaves a note beside the program: what, and where in which module (offsets into LeonidaWalker.map). Names of files only, no folders
static LONG WINAPI Crashed(EXCEPTION_POINTERS* e) {
    wchar_t path[MAX_PATH]; GetModuleFileNameW(nullptr, path, MAX_PATH); if (wchar_t* s = wcsrchr(path, L'\\')) s[1] = 0; wcscat_s(path, L"LeonidaWalker_crash.txt");
    FILE* f = nullptr; if (_wfopen_s(&f, path, L"w")) return EXCEPTION_CONTINUE_SEARCH;
    fprintf(f, "LeonidaWalker " LW_VERSION ", %s\ncode %08lx", g_gpuName.c_str(), e->ExceptionRecord->ExceptionCode);
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) fprintf(f, ", %s %p", e->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading", (void*)e->ExceptionRecord->ExceptionInformation[1]);
    fprintf(f, "\n"); CONTEXT c = *e->ContextRecord;
    for (int i = 0; i < 40 && c.Rip; i++) {
        HMODULE m = nullptr; char name[MAX_PATH] = "?"; GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)c.Rip, &m); if (m) GetModuleFileNameA(m, name, MAX_PATH);
        const char* s = strrchr(name, '\\'); fprintf(f, "%s + %llx\n", s ? s + 1 : name, (unsigned long long)(c.Rip - (m ? (DWORD64)m : 0))); fflush(f);
        DWORD64 base = 0, frame = 0; void* handler = nullptr; PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(c.Rip, &base, nullptr);
        if (fn) RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, fn, &c, &handler, &frame, nullptr);
        else if (!m && i) break;
        else { c.Rip = *(DWORD64*)c.Rsp; c.Rsp += 8; }
    }
    fclose(f); return EXCEPTION_CONTINUE_SEARCH;
}

// the window, and its loop
int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    SetUnhandledExceptionFilter(Crashed);
    if (getenv("TTPF_CRASH")) *(volatile int*)16 = 1;      // testing aid
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ImGui_ImplWin32_EnableDpiAwareness();
    float scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY));

    Options opt;
    if (const auto done = ReadCommandLine(opt)) return *done;

    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    A.patternsFile = (fs::path(exe).parent_path() / L"ttpf_patterns.txt").wstring();
    LearnLoad(A.patternsFile);
    Rpf9Init(fs::path(exe).parent_path().wstring());
    if (opt.argc == 1 && !std::filesystem::exists(std::filesystem::path(exe).parent_path() / L"rpf9_settings.ini")) g_rpf9 = g_world = true;      // the first start: into the map, whose window asks for the folders
    if (!opt.rpf9Open.empty() || !opt.rpf9Tab.empty()) Rpf9CommandLine(opt.rpf9Open, opt.rpf9Tab, opt.rpf9Lod);
    if (opt.world) { g_model = false; Rpf9WorldCommandLine(opt.worldTile, opt.worldCam); }
    if (g_clothes) clothes::CommandLine(opt.clothesOf, opt.clothesOutfit, opt.clothesWear, opt.clothesCam, opt.clothesSave);
    if (g_vehicles) Rpf9VehicleCommandLine(opt.vehicle, opt.vehicleParts, opt.vehicleCam, opt.vehicleSave, opt.vehicleLamps, opt.vehicleDirt, opt.vehicleTurning, opt.vehicleStudio);
    if (g_model) Rpf9ModelCommandLine(opt.modelName, opt.modelLod, opt.modelCam, opt.modelSign, opt.modelStandins);

    WNDCLASSEXW wc = {sizeof wc, CS_CLASSDC, WndProc, 0, 0, hInst, LoadIconW(hInst, L"IDI_APP"), LoadCursor(nullptr, IDC_ARROW), nullptr, nullptr, L"LeonidaWalker", nullptr};
    RegisterClassExW(&wc);
    int W = opt.argW ? opt.argW : (int)(1500 * scale), H = opt.argH ? opt.argH : (int)(900 * scale);
    RECT work; SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    if (!opt.argScreen) opt.argScreen = Rpf9Screen();
    if (opt.argScreen > 1) {                                      // 2 ..: the screens that are not the main one, from left to right
        std::vector<RECT> other; EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM o) -> BOOL { MONITORINFO i = {sizeof i}; if (GetMonitorInfoW(m, &i) && !(i.dwFlags & MONITORINFOF_PRIMARY)) ((std::vector<RECT>*)o)->push_back(i.rcWork); return TRUE; }, (LPARAM)&other);
        std::sort(other.begin(), other.end(), [](auto& a, auto& b) { return a.left < b.left; }); if (opt.argScreen - 2 < (int)other.size()) { work = other[opt.argScreen - 2]; scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromRect(&work, MONITOR_DEFAULTTONEAREST)); }
    }
    int workW = work.right - work.left, workH = work.bottom - work.top;
    bool fill = !opt.argW || W >= workW || H >= workH;            // no --size, or one the screen cannot hold: maximized
    int X = work.left + std::max(0, (workW - W) / 2), Y = work.top + std::max(0, (workH - H) / 2);   // else centred
    g_hwnd = CreateWindowW(wc.lpszClassName, L"LeonidaWalker", WS_OVERLAPPEDWINDOW, X, Y, std::min(W, workW), std::min(H, workH),
                           nullptr, nullptr, hInst, nullptr);
    if (!CreateDevice(g_hwnd, !opt.argDx11)) { CleanupDevice(); MessageBoxW(nullptr, L"Could not initialize Direct3D.", L"LeonidaWalker", MB_ICONERROR); return 1; }
    DragAcceptFiles(g_hwnd, TRUE);
    ShowWindow(g_hwnd, fill ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL); UpdateWindow(g_hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ApplyStyle(scale);
    ImGui::GetStyle().FontSizeBase = 15.0f;
    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);
    if (GetFileAttributesW(L"C:\\Windows\\Fonts\\segoeui.ttf") != INVALID_FILE_ATTRIBUTES) io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf");
    else io.Fonts->AddFontDefault();
    if (GetFileAttributesW(L"C:\\Windows\\Fonts\\consola.ttf") != INVALID_FILE_ATTRIBUTES) A.mono = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\consola.ttf");

    A.worker = std::thread(WorkerLoop);
    if (!opt.openPaths.empty()) AddPaths(opt.openPaths);
    if (opt.argSel >= 0 && CurArchive() && opt.argSel < (int)CurArchive()->textures.size()) {
        SelectTex(opt.argSel);
        if (opt.argMip > 0) { A.mipSel = opt.argMip; DecodeCurrent(true); }
    }
    if (opt.argTab >= 0) A.forceTab = opt.argTab;
    if (opt.argFind) StartFind();

    int frame = 0;
    bool done = false;
    while (!done) {
        MSG msg;
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessage(&msg); if (msg.message == WM_QUIT) done = true; }
        if (done) break;
        if (g_occluded && g_swap->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) { Sleep(10); continue; }
        g_occluded = false;
        if (g_resizeW && g_resizeH) { CleanupRT(); g_swap->ResizeBuffers(0, g_resizeW, g_resizeH, DXGI_FORMAT_UNKNOWN, 0); g_resizeW = g_resizeH = 0; CreateRT(); }
        LARGE_INTEGER tk[5], tf; QueryPerformanceFrequency(&tf); QueryPerformanceCounter(&tk[0]);
        Perf::Get().Begin(g_dev, g_ctx);
        QueryPerformanceCounter(&tk[1]);

        ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame();
        // testing aid: TTPF_FILM=<pictures a second>: each of --shots is the next picture of a film. Drawn a few times (the clouds and the
        // fading models need that), and time stands still while something loads
        static const float film = getenv("TTPF_FILM") ? (float)atof(getenv("TTPF_FILM")) : 0; const int kTakes = 6; static bool rolling = false;
        if (film > 0 && rolling) ImGui::GetIO().DeltaTime = frame >= opt.captureFrames - kTakes ? 1 / film / kTakes : 1e-5f;
        ImGui::NewFrame();
        DrawFrame();
        QueryPerformanceCounter(&tk[2]);
        PERF("after");
        ImGui::Render();
        const float clear[4] = {0.08f, 0.09f, 0.1f, 1};
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr); g_ctx->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        PERF("ui-draw");
        if (std::wstring lapse = Rpf9Lapse(); !lapse.empty()) CaptureBackbuffer(lapse);
        static const int asked = getenv("TTPF_QUIET") ? atoi(getenv("TTPF_QUIET")) : 20; const int quiet = rolling ? kTakes : asked;      // testing aid: frames drawn once all is loaded
        if (g_rpf9 && Rpf9Busy()) frame = std::min(frame, opt.captureFrames - quiet);    // until all has been read
        if (!opt.capture.empty() && ++frame >= opt.captureFrames && !A.finding) {
            CaptureBackbuffer(opt.capture);
            if (opt.shot < opt.shots.size()) { opt.capture = opt.shots[opt.shot].first; Rpf9WorldMoveTo(opt.shots[opt.shot++].second); frame = std::max(0, opt.captureFrames - 90); if (film > 0) { rolling = true; frame = opt.captureFrames - kTakes; } }
            else done = true;
        }
        QueryPerformanceCounter(&tk[3]);
        PERF("imgui"); Perf::Get().EndGpu();
        HRESULT hr = g_swap->Present(1, 0);
        Perf::Get().Mark("present", false);
        QueryPerformanceCounter(&tk[4]);
        static FILE* lap = getenv("TTPF_FRAMES") ? fopen(getenv("TTPF_FRAMES"), "w") : nullptr;      // testing aid: slow frames, in ms
        static const bool every = getenv("TTPF_FRAMES_ALL") != nullptr;
        if (lap && (every || (tk[4].QuadPart - tk[0].QuadPart) * 10 > tf.QuadPart * 3)) {
            auto ms = [&](int a) { return (tk[a + 1].QuadPart - tk[a].QuadPart) * 1000.0 / tf.QuadPart; };
            fprintf(lap, "begin %.0f  frame %.0f  render %.0f  present %.0f  textures %d (%.1f MB)  models %d (%.1f MB)  freed %d ", ms(0), ms(1), ms(2), ms(3),
                    g_made.textures, g_made.texBytes / 1048576.0, g_made.models, g_made.modelBytes / 1048576.0, g_made.freed);
            for (auto& [name, took] : Perf::Get().now) if (took > 5) fprintf(lap, " %s %.0f", name, took);
            const double MB = 1048576.0;
            fprintf(lap, " | tex %.0f/%.0f models %.0f rt %.0f in %.0f card %.0f+%.0f all %.0f\n", g_card.textures / MB, g_card.room / MB, g_card.models / MB, g_card.traced / MB, g_card.tracedBlocks / MB, g_card.local / MB, g_card.shared / MB, g_card.all / MB); fflush(lap);
        }
        g_made = {};
        g_occluded = hr == DXGI_STATUS_OCCLUDED;
    }

    Rpf9Shutdown();
    { std::lock_guard<std::mutex> l(A.qMutex); A.quit = true; } A.qCv.notify_all();
    if (A.worker.joinable()) A.worker.join();
    A.findCancel = true; if (A.finder.joinable()) A.finder.join();
    A.tex.Release(); for (auto& [k, t] : A.thumbs) t.tex.Release();
    ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext();
    CleanupDevice(); DestroyWindow(g_hwnd); UnregisterClassW(wc.lpszClassName, hInst);
    CoUninitialize();
    return 0;
}
