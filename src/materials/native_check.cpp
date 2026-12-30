// --native-check: every model of a list, written out (testing aid)
#define NOMINMAX
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

#include "json.h"
#include "native_mesh.h"

namespace fs = std::filesystem;
using rpf9::NotHere;

int NativeCheck(const world_index::Paths& paths, const std::wstring& list, const std::wstring& out, int threads) {
    using Clock = std::chrono::steady_clock; const auto t0 = Clock::now();
    fs::create_directories(out); std::ofstream log(fs::path(out) / L"log.txt");
    try {
        NativeMeshes meshes(paths); log << "opened in " << std::chrono::duration<double>(Clock::now() - t0).count() << " s\n";
        std::vector<NativeMeshes::Want> models; std::ifstream f(list); std::string line;       // path, drawable, sign (JSON), d: with details
        while (std::getline(f, line)) {
            std::vector<std::string> c(1); for (char x : line) if (x == '\t') c.emplace_back(); else if (x != '\r') c.back() += x;
            if (c.size() > 1) { c.resize(4); models.push_back({c[0], atoi(c[1].c_str()), 0, c[2], !c[3].empty(), !c[3].empty()}); }
        }
        std::atomic<size_t> next = 0; std::atomic<int64_t> us = 0; std::vector<std::thread> pool; const auto t1 = Clock::now();
        for (int k = 0; k < std::max(1, threads); k++) pool.emplace_back([&] {
            for (size_t i; (i = next++) < models.size();) {
                Reply r; std::string text; const auto t = Clock::now();
                try { r = meshes.Mesh(models[i]); us += std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t).count(); json::Write(r.head, text); }
                catch (NotHere& e) { text = std::string("{\"bridge\":") + json::Quote(e.what()) + "}"; } catch (std::exception& e) { text = std::string("{\"error\":") + json::Quote(e.what()) + "}"; }
                std::ofstream(fs::path(out) / (std::to_wstring(i) + L".json"), std::ios::binary) << text;
                std::ofstream(fs::path(out) / (std::to_wstring(i) + L".bin"), std::ios::binary).write((const char*)r.bin.data(), (std::streamsize)r.bin.size());
            }
        });
        for (auto& t : pool) t.join();
        log << models.size() << " models, wall " << std::chrono::duration<double>(Clock::now() - t1).count() << " s, mean " << us / 1000.0 / std::max<size_t>(1, models.size()) << " ms\n";
    } catch (std::exception& e) { log << "failed: " << e.what() << "\n"; return 1; }
    return 0;
}
