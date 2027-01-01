#include "cloth.h"
#include "command_line.h"

#include "app_common.h"
#include <shellapi.h>
#include <filesystem>
#include <fstream>
#include <map>

#include "garage_data.h"
#include "native_mesh.h"
#include "pres.h"
#include "service.h"
#include "timecycle_files.h"
#include "ttpf.h"
#include "world_index.h"

using namespace ttpf;
namespace fs = std::filesystem;

std::optional<int> ReadCommandLine(Options& opt) {
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &opt.argc);
    for (int i = 1; i < opt.argc; i++) {
        std::wstring a = argv[i];
        if (a == L"--select" && i + 1 < opt.argc) opt.argSel = _wtoi(argv[++i]);
        else if (a == L"--mip" && i + 1 < opt.argc) opt.argMip = _wtoi(argv[++i]);
        else if (a == L"--tab" && i + 1 < opt.argc) { std::wstring t = argv[++i]; opt.argTab = t == L"grid" ? 1 : t == L"hex" ? 2 : t == L"struct" ? 3 : 0; }
        else if (a == L"--capture" && i + 1 < opt.argc) opt.capture = argv[++i];
        else if (a == L"--shots" && i + 1 < opt.argc) {
            // testing aid: more captures of the same world after --capture; a text file, "<png path>|<camera>" per line
            std::wifstream f(argv[++i]); std::wstring l;
            while (std::getline(f, l)) if (size_t bar = l.find(L'|'); bar != std::wstring::npos) opt.shots.push_back({l.substr(0, bar), l.substr(bar + 1)});
        }
        else if (a == L"--frames" && i + 1 < opt.argc) opt.captureFrames = _wtoi(argv[++i]);
        else if (a == L"--find") opt.argFind = true;
        else if (a == L"--dx11") opt.argDx11 = true;
        else if (a == L"--load-threads" && i + 1 < opt.argc) { extern int g_loadThreadsArg; g_loadThreadsArg = _wtoi(argv[++i]); }
        else if (a == L"--rpf9") g_rpf9 = true;
        else if (a == L"--rpf9-open" && i + 1 < opt.argc) { g_rpf9 = true; opt.rpf9Open = argv[++i]; }
        else if (a == L"--rpf9-tab" && i + 1 < opt.argc) opt.rpf9Tab = argv[++i];
        else if (a == L"--rpf9-lod" && i + 1 < opt.argc) opt.rpf9Lod = _wtoi(argv[++i]);
        else if (a == L"--model") { g_rpf9 = g_model = true; if (i + 1 < opt.argc && argv[i + 1][0] != L'-') opt.modelName = argv[++i]; }
        else if (a == L"--clothes") { g_rpf9 = g_clothes = true; if (i + 1 < opt.argc && argv[i + 1][0] != L'-') opt.clothesOf = argv[++i]; }      // lucia, jason or a kit file's name
        else if (a == L"--clothes-outfit" && i + 1 < opt.argc) opt.clothesOutfit = argv[++i];
        else if (a == L"--clothes-wear" && i + 1 < opt.argc) opt.clothesWear = argv[++i];                    // models, with commas; "#3" after one: its fourth colour
        else if (a == L"--clothes-cam" && i + 1 < opt.argc) opt.clothesCam = argv[++i];                      // yaw, pitch, distance, x, y, z
        else if (a == L"--clothes-save" && i + 1 < opt.argc) opt.clothesSave = argv[++i];
        else if (a == L"--vehicle") { g_rpf9 = g_vehicles = true; if (i + 1 < opt.argc && argv[i + 1][0] != L'-') opt.vehicle = argv[++i]; }      // its name; "name,3": its fourth look
        else if (a == L"--vehicle-parts" && i + 1 < opt.argc) opt.vehicleParts = argv[++i];                  // models bolted on, with commas
        else if (a == L"--vehicle-studio" && i + 1 < opt.argc) opt.vehicleStudio = (float)_wtof(argv[++i]);           // light around it, 0.02 to 1
        else if (a == L"--vehicle-turning") opt.vehicleTurning = true;                                        // rotors and propellers at speed
        else if (a == L"--vehicle-dirt" && i + 1 < opt.argc) opt.vehicleDirt = argv[++i];                    // dirt, rain, mud, 0 to 1
        else if (a == L"--vehicle-lamps" && i + 1 < opt.argc) opt.vehicleLamps = argv[++i];                  // kinds of lamps that burn, with commas, or "all"
        else if (a == L"--vehicle-cam" && i + 1 < opt.argc) opt.vehicleCam = argv[++i];                      // yaw, pitch, distance, x, y, z
        else if (a == L"--vehicle-save" && i + 1 < opt.argc) opt.vehicleSave = argv[++i];
        else if (a == L"--model-lod" && i + 1 < opt.argc) opt.modelLod = _wtoi(argv[++i]);
        else if (a == L"--model-cam" && i + 1 < opt.argc) opt.modelCam = argv[++i];
        else if (a == L"--model-standins") opt.modelStandins = true;
        else if (a == L"--sign" && i + 1 < opt.argc) opt.modelSign = argv[++i];
        else if (a == L"--world") { g_rpf9 = g_world = opt.world = true; }
        else if (a == L"--world-tile" && i + 1 < opt.argc) { g_rpf9 = g_world = opt.world = true; opt.worldTile = argv[++i]; }
        else if (a == L"--world-cam" && i + 1 < opt.argc) { g_rpf9 = g_world = opt.world = true; opt.worldCam = argv[++i]; }
        else if (a == L"--export-png" && i + 3 < opt.argc) {
            // Test: writes a texture's mip 0 as a PNG (file, number of the texture, output)
            try {
                auto ar = Archive::Open(argv[i + 1]); int idx = _wtoi(argv[i + 2]);
                if (idx < 0 || idx >= (int)ar->textures.size()) return 2;
                DecodeOptions o; o.normalZ = false;
                if (i + 4 < opt.argc && iswdigit(argv[i + 4][0])) o.slice = _wtoi(argv[i + 4]);   // array layer
                Decoded d = ar->DecodeMip(ar->textures[idx], getenv("TTPF_MIP") ? atoi(getenv("TTPF_MIP")) : 0, o);
                return SavePNG(argv[i + 3], d.width, d.height, d.rgba.data()) ? 0 : 3;
            } catch (...) { return 4; }
        }
        else if (a == L"--native-world" && i + 3 < opt.argc) {      // <game> <names.tsv> <folder> [round]: makes the whole map's index there; round: four decimals, as the Python scripts
            pres::g_round = i + 4 < opt.argc && !wcscmp(argv[i + 4], L"round");
            try { world_index::Build({argv[i + 1], NativeMeshes::TocDir(), argv[i + 2], argv[i + 3]}); return 0; } catch (std::exception& e) { FILE* f = _wfopen((std::wstring(argv[i + 3]) + L"\\failed.txt").c_str(), L"w"); if (f) { fputs(e.what(), f); fclose(f); } return 1; }
        }
        else if (a == L"--native-files" && i + 3 < opt.argc) {      // <game> <names.tsv> <file>: every encrypted member read here, with a checksum; the weathers and modifiers
            std::ofstream o(argv[i + 3], std::ios::binary);
            try {
                rpf9::Archives f; f.Open(argv[i + 1], NativeMeshes::TocDir());
                std::vector<int> all{-1}; for (int v = 0; v < 256; v++) all.push_back(v);
                for (auto& r : f.All(all, argv[i + 2])) if (r.e.crypt) {
                    o << r.path << "\t" << r.e.offset << "\t";
                    try { const auto d = f.Read(r.archive(), r.e); uint32_t h = 2166136261u; for (uint8_t b : d) h = (h ^ b) * 16777619u; o << d.size() << "\t" << h << "\n"; } catch (std::exception& e) { o << "error " << e.what() << "\n"; }
                }
                std::string t; json::Write(timecycle_files::Weathers(f, argv[i + 2]), t); o << "WEATHERS\t" << t << "\n"; t.clear();
                std::vector<uint32_t> want; if (const char* w = getenv("TTPF_MODS")) for (const char* p = w; *p;) { char* e; want.push_back(strtoul(p, &e, 10)); p = *e ? e + 1 : e; }
                json::Write(timecycle_files::Modifiers(f, argv[i + 2], want), t); o << "MODS\t" << t << "\n"; return 0;
            } catch (std::exception& e) { o << "FAILED\t" << e.what() << "\n"; return 1; }
        }
        else if ((a == L"--native-check" || a == L"--service-check") && i + 3 < opt.argc) {      // <game> <list> <folder> [threads]
            const std::filesystem::path openvi = getenv("OPENVI_DIR") ? _wgetenv(L"OPENVI_DIR") : L"../OpenVI", home = _wgetenv(L"USERPROFILE");
            return (a == L"--native-check" ? NativeCheck : ServiceCheck)({argv[i + 1], NativeMeshes::TocDir(), (openvi / L"data" / L"rpf9_names.tsv").wstring(), (home / L".cache" / L"openvi" / L"world").wstring()}, argv[i + 2], argv[i + 3], i + 4 < opt.argc ? _wtoi(argv[i + 4]) : 8);
        }
        else if (a == L"--cloth-check" && i + 2 < opt.argc) {      // <game> <file> [wind]: every piece of cloth blown about
            rpf9::Archives files; files.Open(argv[i + 1], NativeMeshes::TocDir()); return cloth::Check(files, argv[i + 2], i + 3 < opt.argc ? (float)_wtof(argv[i + 3]) : 5.0f);
        }
        else if (a == L"--vehicle-check" && i + 2 < opt.argc) {      // <game> <file>: every vehicle put together, what is missing
            const std::filesystem::path openvi = getenv("OPENVI_DIR") ? _wgetenv(L"OPENVI_DIR") : L"../OpenVI", home = _wgetenv(L"USERPROFILE");
            return garage::Check({argv[i + 1], NativeMeshes::TocDir(), (openvi / L"data" / L"rpf9_names.tsv").wstring(), (home / L".cache" / L"openvi" / L"world").wstring()}, argv[i + 2]);
        }
        else if (a == L"--check-chunks" && i + 2 < opt.argc) {
            // Test: tries to open every packed chunk of the file, writes the result to a text file
            std::wstring in = argv[i + 1], outp = argv[i + 2];
            std::ofstream out{fs::path(outp)};
            try {
                auto ar = Archive::Open(in);
                std::map<std::string, std::pair<int, int>> res; std::map<std::string, std::string> firstErr;
                for (auto& c : ar->chunks) {
                    std::string k = ChunkCodecName(c.flags);
                    try { auto d = ar->ReadChunk(c.id); if (d->size() != c.vlen) throw std::runtime_error("size " + std::to_string(d->size())); res[k].first++; }
                    catch (std::exception& e) { res[k].second++; if (!firstErr.count(k)) firstErr[k] = "chunk " + std::to_string(c.id) + ": " + e.what(); }
                }
                for (auto& [k, v] : res) out << k << ": " << v.first << " ok, " << v.second << " failed" << (firstErr.count(k) ? "  (first error: " + firstErr[k] + ")" : "") << "\n";
            } catch (std::exception& e) { out << "ERROR: " << e.what() << "\n"; }
            return 0;
        }
        else if (a == L"--screen" && i + 1 < opt.argc) opt.argScreen = _wtoi(argv[++i]);
        else if (a == L"--size" && i + 1 < opt.argc) { swscanf_s(argv[++i], L"%dx%d", &opt.argW, &opt.argH); }
        else opt.openPaths.push_back(a);
    }
    LocalFree(argv);
    return std::nullopt;
}
