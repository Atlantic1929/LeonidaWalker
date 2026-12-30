// TTPF textures: what its parts share. The files are read by ttpf.h
#pragma once
#include "app_common.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "ttpf.h"

std::vector<std::wstring> OpenFilesDialog(); std::wstring SavePngDialog(const std::wstring& def);      // dialogs.cpp

namespace textures {
using namespace ttpf;
namespace fs = std::filesystem;
// ============================================================ colours
const ImVec4 C_DIM(0.55f, 0.58f, 0.63f, 1), C_OK(0.30f, 0.76f, 0.54f, 1), C_BAD(0.90f, 0.39f, 0.42f, 1), C_ACC(0.31f, 0.63f, 1.0f, 1), C_WARN(0.88f, 0.70f, 0.32f, 1);

// ============================================================ uygulama durumu
struct FileEntry {
    std::wstring path; std::string name; uint64_t size = 0;
    std::unique_ptr<Archive> archive; std::string error;
};

struct Thumb { GpuTex tex; int state = 0; std::string err; }; // 0 waiting, 1 ready, 2 error
struct ThumbResult { int gen; int tex; std::vector<uint8_t> rgba; int w = 0, h = 0; std::string err; };
enum Tab { TAB_PREVIEW, TAB_GRID, TAB_HEX, TAB_STRUCT };
struct App {
    std::vector<std::unique_ptr<FileEntry>> files;
    int cur = -1;
    std::vector<int> rows;
    char search[128] = "";
    int fCodec = 0, fSize = 0; bool fSupported = false;
    int sortCol = 0; bool sortAsc = true;
    bool rowsDirty = true;
    int sel = -1; bool scrollToSel = false;

    // preview
    Decoded img; bool hasImg = false; std::string err; GpuTex tex;
    int mipSel = 0, codecSel = 0, swzSel = 0; char customPat[64] = "";
    bool chans[4] = {true, true, true, true}; int bg = 0;
    float zoom = 1, panX = 0, panY = 0; int rot = 0; bool flip = false; bool fitNext = false;
    bool texDirty = false;

    int tab = TAB_PREVIEW, forceTab = -1;
    std::string status;

    // hex
    int hexSrc = -2; bool hexRaw = false; std::vector<uint8_t> hexData; uint64_t hexBase = 0; bool hexDirty = true; char hexGo[24] = ""; int hexJump = -1; std::string hexErr;

    // search for a pattern
    std::thread finder; std::atomic<bool> finding{false}, findCancel{false}, findDone{false};
    std::atomic<float> findProg{0}; std::mutex findMutex; std::string findPat, findErr; FindResult findRes; std::string findKey;

    // thumbnails
    std::unordered_map<int, Thumb> thumbs; int gen = 0;
    std::mutex qMutex; std::condition_variable qCv; std::deque<std::pair<int, int>> queue; // (gen, tex)
    std::vector<ThumbResult> results; bool quit = false; std::thread worker; Archive* workerArchive = nullptr;

    std::wstring patternsFile;
    ImFont* mono = nullptr;
};
extern App A;

// textures_files.cpp
Archive* CurArchive();
void WorkerLoop();
void PumpThumbResults();
void RequestThumb(int tex);
void AddPaths(const std::vector<std::wstring>& paths);
void SelectFile(int i);
void RebuildRows();
void UploadDisplay();
void DecodeCurrent(bool fit);
void SelectTex(int idx);
void ExportPNG();
void StartFind();
void PollFind();

// textures_tab.cpp
void DrawLeft();
void DrawPreview();
void DrawGrid();
void DrawHex();
void DrawStruct();
void DrawRight();
} // namespace textures
