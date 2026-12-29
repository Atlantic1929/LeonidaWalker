// Project data stays independent of renderer and game archives.
#pragma once
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include "json.h"
#include "model_asset.h"
#include "project_archetype.h"
#include "project_interior.h"
#include "editor_collision.h"
#include "editor_collision_io.h"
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
#include <unordered_map>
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
    int parent = -1; // project slot, world-space transforms
    bool lodChild = false;
    std::string archetype, room, entitySet;
    std::string interior, collision; // association identifiers, resolved by the host
};
struct MapCollection {
    std::string id,name;
    std::vector<int> entities;
    float streamingDistance=100;
};
inline uint32_t Signature(const float* m, const std::string& path) {
    uint32_t h = 2166136261u;
    auto add = [&](unsigned char c) { h = (h ^ c) * 16777619u; };
    for (size_t i=0;i<48;i++) add(((const unsigned char*)m)[i]);
    for (unsigned char c : path) add(c);
    return h;
}
inline uint64_t NextProjectRevision() {
    static std::atomic<uint64_t> serial{0}; return ++serial;
}
struct Project {
    uint64_t revision=NextProjectRevision();
    void Touch() { revision=NextProjectRevision(); }
    std::vector<Item> items;
    std::vector<Collision> collisions;
    std::vector<std::shared_ptr<const ModelAsset>> assets;
    std::vector<Archetype> archetypes;
    std::vector<Interior> interiors;
    std::vector<MapCollection> maps;
    struct State { std::vector<Item> items; std::vector<Collision> collisions; std::vector<std::shared_ptr<const ModelAsset>> assets; std::vector<Archetype> archetypes; std::vector<Interior> interiors; std::vector<MapCollection> maps; };
    std::vector<State> undo, redo;
    mutable std::unordered_map<int,int> sources;
    mutable bool sourceIndexValid=false;
    void RegisterSource(int source,int slot) { if(sourceIndexValid && source>=0) sources[source]=slot; }
    void Checkpoint() {
        Touch();
        sourceIndexValid=false; sources.clear();
        undo.push_back({items,collisions,assets,archetypes,interiors,maps});
        if (undo.size()>64) undo.erase(undo.begin());
        redo.clear();
    }
    void Undo() { if (!undo.empty()) { Touch(); sourceIndexValid=false; sources.clear(); redo.push_back({items,collisions,assets,archetypes,interiors,maps}); maps=std::move(undo.back().maps); interiors=std::move(undo.back().interiors); archetypes=std::move(undo.back().archetypes); assets=std::move(undo.back().assets); items=std::move(undo.back().items); collisions=std::move(undo.back().collisions); undo.pop_back(); } }
    void Redo() { if (!redo.empty()) { Touch(); sourceIndexValid=false; sources.clear(); undo.push_back({items,collisions,assets,archetypes,interiors,maps}); maps=std::move(redo.back().maps); interiors=std::move(redo.back().interiors); archetypes=std::move(redo.back().archetypes); assets=std::move(redo.back().assets); items=std::move(redo.back().items); collisions=std::move(redo.back().collisions); redo.pop_back(); } }
    int FindSource(int source) const {
        if(source<0) return -1;
        if(!sourceIndexValid) {
            sources.clear();
            for(size_t i=0;i<items.size();i++) if(items[i].source>=0) sources[items[i].source]=(int)i;
            sourceIndexValid=true;
        }
        auto it=sources.find(source);
        return it!=sources.end() && (size_t)it->second<items.size() && items[it->second].model>=0 ? it->second : -1;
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
            f << "{\"version\":3,\"entities\":[\n" << std::setprecision(9);
            for (size_t i=0;i<items.size();i++) {
                const auto& e=items[i];
                if(i) f << ",\n";
                f << "{\"source\":" << e.source << ",\"signature\":" << e.signature
                  << ",\"model\":" << Quote(e.path) << ",\"hidden\":" << (e.hidden?"true":"false")
                  << ",\"removed\":" << (e.removed?"true":"false")
                  << ",\"parent\":" << e.parent << ",\"lodChild\":" << (e.lodChild?"true":"false")
                  << ",\"room\":" << Quote(e.room) << ",\"entitySet\":" << Quote(e.entitySet) << ",\"archetype\":" << Quote(e.archetype) << ",\"interior\":" << Quote(e.interior) << ",\"collision\":" << Quote(e.collision) << ",\"matrix\":[";
                for (int j=0;j<12;j++) { if(j) f << ','; f << e.matrix[j]; }
                f << "]}";
            }
            f << "\n],\"collisions\":"; WriteCollisions(f,collisions,Quote); f << ",\"assets\":["; for(size_t i=0;i<assets.size();++i) { if(i) f << ','; WriteAsset(f,*assets[i]); } f << "],\"archetypes\":["; for(size_t i=0;i<archetypes.size();++i) { if(i) f << ','; WriteArchetype(f,archetypes[i]); } f << "],\"interiors\":["; for(size_t i=0;i<interiors.size();++i) { if(i) f << ','; WriteInterior(f,interiors[i]); } f << "],\"maps\":[";
            for(size_t i=0;i<maps.size();++i) {
                if(i) f<<','; const auto& m=maps[i];
                f<<"{\"id\":"<<Quote(m.id)<<",\"name\":"<<Quote(m.name)<<",\"streamingDistance\":"<<m.streamingDistance<<",\"entities\":[";
                for(size_t j=0;j<m.entities.size();++j) {if(j) f<<','; f<<m.entities[j];}
                f<<"]}";
            }
            f << "]}"; f.close();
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
        int version=root["version"].i32();
        if ((version!=1 && version!=2 && version!=3) || !root["entities"].isArr()) throw std::runtime_error("Unsupported project");
        Project p;
        if(root["interiors"].isArr()) {
            std::unordered_set<std::string> ids;
            for(const auto& a:root["interiors"].arr) { auto q=ReadInterior(a); if(!ids.insert(q.id).second) throw std::runtime_error("Duplicate interior ID"); p.interiors.push_back(std::move(q)); }
        }
        if(root["archetypes"].isArr()) {
            std::unordered_set<std::string> ids;
            for(const auto& a:root["archetypes"].arr) { auto q=ReadArchetype(a); if(!ids.insert(q.id).second) throw std::runtime_error("Duplicate archetype ID"); p.archetypes.push_back(std::move(q)); }
        }
        if(root["assets"].isArr()) { std::unordered_set<std::string> ids; for(const auto& a:root["assets"].arr) { auto asset=ReadAsset(a); if(!ids.insert(asset.id).second) throw std::runtime_error("Duplicate asset ID"); p.assets.push_back(std::make_shared<ModelAsset>(std::move(asset))); } }
        std::unordered_set<int> sources;
        for (const auto& v:root["entities"].arr) {
            Item e;
            if (!v["source"].isNum() || !v["signature"].isNum() || !v["model"].isStr() || v["matrix"].size()!=12 || !v["matrix"].isArr())
                throw std::runtime_error("Invalid entity");
            e.source=v["source"].i32(); e.signature=(uint32_t)v["signature"].i64(); e.path=v["model"].str();
            e.room=v["room"].str(); e.entitySet=v["entitySet"].str(); e.archetype=v["archetype"].str();
            e.hidden=v["hidden"].boolean(); e.removed=v["removed"].boolean();
            if(version>=2) { e.parent=v["parent"].i32(-1); e.lodChild=v["lodChild"].boolean(); e.interior=v["interior"].str(); e.collision=v["collision"].str(); }
            for(int j=0;j<12;j++) {
                double n=v["matrix"][(size_t)j].num(std::numeric_limits<double>::quiet_NaN());
                if(!std::isfinite(n) || std::abs(n)>1e12) throw std::runtime_error("Invalid transform");
                e.matrix[j]=(float)n;
            }
            if(e.source < -1 || (e.source>=0 && !sources.insert(e.source).second)) throw std::runtime_error("Invalid source");
            p.items.push_back(std::move(e));
        }
        std::vector<unsigned char> state(p.items.size(),0);
        for(size_t i=0;i<p.items.size();i++) {
            int n=(int)i; std::vector<int> chain;
            while(n>=0 && state[n]==0) { state[n]=1; chain.push_back(n); int next=p.items[n].parent;
                if(next < -1 || next >= (int)p.items.size()) throw std::runtime_error("Invalid parent"); n=next; }
            if(n>=0 && state[n]==1) throw std::runtime_error("Parent cycle");
            for(int k:chain) state[k]=2;
        }
        if(root["maps"].isArr()) {
            std::unordered_set<std::string> ids; std::unordered_set<int> assigned;
            for(const auto& v:root["maps"].arr) {
                MapCollection m; m.id=v["id"].str(); m.name=v["name"].str();
                m.streamingDistance=(float)v["streamingDistance"].num(100);
                if(m.id.empty() || m.name.empty() || !ids.insert(m.id).second ||
                   !std::isfinite(m.streamingDistance) || m.streamingDistance<=0) throw std::runtime_error("Invalid map collection");
                for(const auto& e:v["entities"].arr) {
                    int i=e.i32(-1);
                    if(i<0 || (size_t)i>=p.items.size() || !assigned.insert(i).second) throw std::runtime_error("Invalid map entity reference");
                    m.entities.push_back(i);
                }
                p.maps.push_back(std::move(m));
            }
        }
        if(version>=3) p.collisions=ReadCollisions(root["collisions"],p.items.size());
        return p;
    }
};
}
