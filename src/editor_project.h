// Project data stays independent of renderer and game archives.
#pragma once
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include "json.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>
#include <vector>
#include <unordered_set>
#include <atomic>
#include <cstring>
namespace editor {
struct Item {
    int source = -1;                 // original world index, -1 for a copy
    uint32_t signature = 0;
    int model = -1;                  // runtime only
    std::string path;
    std::array<float,12> matrix{};
    bool hidden = false, removed = false;
};
inline uint32_t Signature(const float* m, const std::string& path) {
    uint32_t h = 2166136261u;
    auto add = [&](unsigned char c) { h = (h ^ c) * 16777619u; };
    for (size_t i=0;i<48;i++) add(((const unsigned char*)m)[i]);
    for (unsigned char c : path) add(c);
    return h;
}
struct Project {
    std::vector<Item> items;
    std::vector<std::vector<Item>> undo, redo;
    void Checkpoint() {
        undo.push_back(items);
        if (undo.size()>64) undo.erase(undo.begin());
        redo.clear();
    }
    void Undo() { if (!undo.empty()) { redo.push_back(items); items=std::move(undo.back()); undo.pop_back(); } }
    void Redo() { if (!redo.empty()) { undo.push_back(items); items=std::move(redo.back()); redo.pop_back(); } }
    int FindSource(int source) const {
        for (size_t i=0;i<items.size();i++) if (items[i].source==source && source>=0 && items[i].model>=0) return (int)i;
        return -1;
    }
    bool Suppressed(int source) const { return FindSource(source)>=0; }
    static std::string Quote(const std::string& s) {
        std::string r="\"";
        const char* hex="0123456789abcdef";
        for (unsigned char c:s) {
            if (c=='"' || c=='\\') { r+='\\'; r+=(char)c; }
            else if (c<32) { r+="\\u00"; r+=hex[c>>4]; r+=hex[c&15]; }
            else r+=(char)c;
        }
        return r+"\"";
    }
    bool Save(const std::filesystem::path& path, std::string& error) const {
        try {
            // Write beside the destination, then replace only a project file.
            if(path.extension()!=L".lwproj") throw std::runtime_error("Project files must use .lwproj");
            auto tmp=path;
#ifdef _WIN32
            static std::atomic<unsigned long> serial{0};
            bool reserved=false;
            for(int attempt=0;attempt<100 && !reserved;attempt++) {
                tmp=path; tmp+=L".tmp-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(++serial);
                HANDLE h=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
                if(h!=INVALID_HANDLE_VALUE) { CloseHandle(h); reserved=true; }
            }
            if(!reserved) throw std::runtime_error("Cannot create temporary project file");
#else
            tmp+=L".tmp";
            if(std::filesystem::exists(tmp)) throw std::runtime_error("Temporary file already exists");
#endif
            std::ofstream f(tmp, std::ios::binary|std::ios::trunc);
            f << "{\"version\":1,\"entities\":[\n" << std::setprecision(9);
            for (size_t i=0;i<items.size();i++) {
                const auto& e=items[i];
                if(i) f << ",\n";
                f << "{\"source\":" << e.source << ",\"signature\":" << e.signature
                  << ",\"model\":" << Quote(e.path) << ",\"hidden\":" << (e.hidden?"true":"false")
                  << ",\"removed\":" << (e.removed?"true":"false") << ",\"matrix\":[";
                for (int j=0;j<12;j++) { if(j) f << ','; f << e.matrix[j]; }
                f << "]}";
            }
            f << "\n]}"; f.close();
            if (!f) throw std::runtime_error("Could not write project");
#ifdef _WIN32
            // MoveFileExW provides replacement on Windows without deleting the destination first.
            if (!MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
                throw std::runtime_error("Could not replace project file");
#else
            std::filesystem::rename(tmp,path);
#endif
            return true;
        } catch (const std::exception& e) { error=e.what(); return false; }
    }
    static Project Parse(const std::string& text) {
        auto root=json::Parser(text).Parse();
        if (root["version"].i32()!=1 || !root["entities"].isArr()) throw std::runtime_error("Unsupported project");
        Project p;
        std::unordered_set<int> sources;
        for (const auto& v:root["entities"].arr) {
            Item e;
            if (!v["source"].isNum() || !v["signature"].isNum() || !v["model"].isStr() || v["matrix"].size()!=12 || !v["matrix"].isArr())
                throw std::runtime_error("Invalid entity");
            e.source=v["source"].i32(); e.signature=(uint32_t)v["signature"].i64(); e.path=v["model"].str();
            e.hidden=v["hidden"].boolean(); e.removed=v["removed"].boolean();
            for(int j=0;j<12;j++) {
                double n=v["matrix"][(size_t)j].num(std::numeric_limits<double>::quiet_NaN());
                if(!std::isfinite(n) || std::abs(n)>1e12) throw std::runtime_error("Invalid transform");
                e.matrix[j]=(float)n;
            }
            if(e.source < -1 || (e.source>=0 && !sources.insert(e.source).second)) throw std::runtime_error("Invalid source");
            p.items.push_back(std::move(e));
        }
        return p;
    }
};
}
