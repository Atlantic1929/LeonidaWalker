#pragma once
#include "collision_stream_budget.h"
#include "native_mesh.h"
#include "native_collision_view.h"
#include "decode.h"
#include "native_bounds_header.h"
#include "native_collision_decode.h"
#include "world_index.h"
#include <future>
#include <set>
#include <chrono>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <atomic>

namespace native_collision {
struct Record {
    std::string path;
    rpf9::Entry entry;
    editor::Vec lo{},hi{};
};

inline float Distance(const Record& r,const float* cam) {
    float d=0; for(int a=0;a<3;a++) { float t=std::max({r.lo[a]-cam[a],0.f,cam[a]-r.hi[a]}); d+=t*t; } return d;
}
inline size_t GeometryBytes(const editor::CollisionGeometry& g) {
    return g.vertices.size()*sizeof(editor::Vec)+g.indices.size()*sizeof(uint32_t)+g.triangleMaterials.size()*sizeof(uint64_t)+g.parts.size()*sizeof(editor::CollisionPart);
}
inline bool InView(const Record& r,const float* cam,float yaw,float pitch,float aspect) {
    editor::Vec c{},d{};
    for(int a=0;a<3;a++) { c[a]=(r.lo[a]+r.hi[a])*.5f; d[a]=(r.hi[a]-r.lo[a])*.5f; }
    return InView(c,sqrtf(editor::Dot(d,d)),cam,yaw,pitch,aspect);
}
struct Shape {
    Record record;
    std::shared_ptr<const editor::CollisionGeometry> geometry;
    editor::Matrix transform=editor::Identity();
    int entity=-1, room=-1;
    std::string Key() const { return entity==-1?record.path:record.path+"@"+std::to_string(entity); }
};
inline std::shared_ptr<const editor::CollisionGeometry> ReadGeometry(std::vector<uint8_t> bytes,uint32_t system,int version,int drawable=-1) {
    rpf9::Resource r(std::move(bytes),system); size_t at=0;
    if(version==3) { size_t p=r.deref(0x10); if(p==SIZE_MAX) throw std::runtime_error("No fragment physics"); at=r.deref(p+0x20); }
    else if(version==2) at=r.deref(0xc8);
    else if(version==4) { auto ds=r.array(0x30); if(drawable<0) drawable=0; if((size_t)drawable>=ds.size() || ds[drawable]==SIZE_MAX) throw std::runtime_error("No drawable"); at=r.deref(ds[drawable]+0xc8); }
    else if(version!=6) throw std::runtime_error("Unsupported collision resource");
    if(at==SIZE_MAX) throw std::runtime_error("No embedded bound");
    return BoundDecoder<rpf9::Resource>(r).Decode(at);
}
class Preview {
    std::shared_ptr<NativeMeshes> source;
    std::future<std::vector<Record>> scan;
    std::future<std::vector<Shape>> load;
    std::vector<Record> records;
    std::map<uint32_t,std::string> byName;
    std::map<std::string,Shape> cache;
    std::map<std::string,size_t> sizes;
    std::set<std::string> failed;
    bool started=false, indexed=false;
    double next=0;
public:
    std::shared_ptr<std::atomic<size_t>> scanned=std::make_shared<std::atomic<size_t>>(0), total=std::make_shared<std::atomic<size_t>>(0);
    bool enabled=false;
    float radius=2000;
    std::string status,selected;
    std::vector<Shape> visible;
    void Tick(const std::shared_ptr<NativeMeshes>& meshes,const world_index::Paths& paths,const float* cam,double now,float yaw,float pitch,float aspect) {
        if(!enabled || !meshes) return;
        if(source && source!=meshes) {
            if((scan.valid() && scan.wait_for(std::chrono::seconds(0))!=std::future_status::ready) ||
               (load.valid() && load.wait_for(std::chrono::seconds(0))!=std::future_status::ready)) {
                status="Finishing previous collision scan..."; return;
            }
            if(scan.valid()) { try { scan.get(); } catch(...) {} }
            if(load.valid()) { try { load.get(); } catch(...) {} }
            source.reset(); records.clear(); byName.clear(); cache.clear(); sizes.clear(); failed.clear(); visible.clear(); selected.clear();
            started=false; indexed=false; next=0; *scanned=0; *total=0;
        }
        if(!started) {
            source=meshes; started=true; status="Indexing static bounds...";
            scan=std::async(std::launch::async,[meshes,paths,done=scanned,all=total] {
                std::vector<Record> out;
                auto& files=meshes->files();
                const std::string stamp=world_index::Stamp(paths)+":native-bounds-2";
                const auto file=std::filesystem::path(paths.cache)/L"native_collision_bounds.bin";
                {
                    std::ifstream in(file,std::ios::binary); std::string saved;
                    if(in && std::getline(in,saved) && saved==stamp) {
                        uint32_t count=0; in.read((char*)&count,4);
                        if(in && count<=2000000) {
                            for(uint32_t i=0;i<count && in;i++) {
                                Record r; uint32_t len=0; in.read((char*)&len,4);
                                if(!in || !len || len>8192) { in.setstate(std::ios::failbit); break; }
                                r.path.resize(len); in.read(r.path.data(),len);
                                in.read((char*)&r.entry.system,4); in.read((char*)r.lo.data(),12); in.read((char*)r.hi.data(),12);
                                if(in) out.push_back(std::move(r));
                            }
                            if(in && out.size()==count) return out;
                            out.clear();
                        }
                    }
                }
                auto rows=files.All({6},paths.names); *all=rows.size();
                for(auto& row:rows) {
                    try {
                        auto h=files.Head(row.archive(),row.e);
                        Record r; r.path=row.path; r.entry=row.e;
                        if(Bounds(h,r.lo,r.hi)) out.push_back(std::move(r));
                    } catch(const std::exception&) {}
                    ++*done;
                }
                try {
                    const auto tmp=file.wstring()+L".tmp";
                    std::ofstream f(tmp,std::ios::binary|std::ios::trunc);
                    f << stamp << '\n'; uint32_t count=(uint32_t)out.size(); f.write((const char*)&count,4);
                    for(const auto& r:out) {
                        uint32_t len=(uint32_t)r.path.size(); f.write((const char*)&len,4); f.write(r.path.data(),len);
                        f.write((const char*)&r.entry.system,4); f.write((const char*)r.lo.data(),12); f.write((const char*)r.hi.data(),12);
                    }
                    f.close();
                    if(f) { std::error_code ec; std::filesystem::remove(file,ec); std::filesystem::rename(tmp,file,ec); }
                } catch(const std::exception&) {}
                return out;
            });
        }
        if(scan.valid() && scan.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            try { records=scan.get();
                for(auto& r:records) {
                    auto slash=r.path.find_last_of("/\\"); std::string name=r.path.substr(slash==std::string::npos?0:slash+1);
                    auto dot=name.find_last_of('.'); if(dot!=std::string::npos) name.resize(dot);
                    if(name.empty() || name[0]=='#' || name[0]=='@') continue;
                    uint32_t h=rpf9::Joaat(name); auto [it,fresh]=byName.emplace(h,r.path);
                    if(!fresh && it->second!=r.path) it->second.clear();
                }
                indexed=true; status=std::to_string(records.size())+" static bounds indexed"; }
            catch(const std::exception& e) { status=e.what(); }
        }
        if(load.valid() && load.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            try {
                size_t used=0; for(auto& p:cache) used+=GeometryBytes(*p.second.geometry);
                for(auto& s:load.get()) {
                    if(!s.geometry) { failed.insert(s.record.path); continue; }
                    size_t n=GeometryBytes(*s.geometry); sizes[s.record.path]=n;
                    if(n>DecodeBudget()) continue;
                    if(used+n<=DecodeBudget()) { used+=n; cache[s.record.path]=std::move(s); }
                }
            }
            catch(const std::exception& e) { status=e.what(); }
        }
        if(!indexed || now<next) return;
        next=now+.35;
        std::vector<std::pair<float,size_t>> nearby;
        for(size_t i=0;i<records.size();i++) { float d=Distance(records[i],cam); if(d<=radius*radius && InView(records[i],cam,yaw,pitch,aspect)) nearby.push_back({d,i}); }
        std::sort(nearby.begin(),nearby.end());

        visible.clear(); std::set<std::string> wanted; std::vector<Record> pending;
        size_t planned=0, pendingBytes=0;
        for(auto [d,i]:nearby) {
            const auto& r=records[i]; if(failed.count(r.path)) continue;
            size_t n=sizes.count(r.path)?sizes[r.path]:256*1024;
            if(planned>=DecodeBudget() || n>DecodeBudget()-planned) continue;
            planned+=n; wanted.insert(r.path);
            auto it=cache.find(r.path);
            if(it!=cache.end()) visible.push_back(it->second);
            else if(pending.empty() || pendingBytes+n<=DecodeBatchBudget()) { pending.push_back(r); pendingBytes+=n; }
        }
        for(auto it=cache.begin();it!=cache.end();) { if(!wanted.count(it->first)) it=cache.erase(it); else ++it; }
        visible.clear(); for(auto [d,i]:nearby) { auto it=cache.find(records[i].path); if(it!=cache.end()) visible.push_back(it->second); }
        if(!load.valid() && !pending.empty()) {
            auto meshes_=source;
            load=std::async(std::launch::async,[meshes_,pending] {
                std::vector<Shape> out;
                for(const auto& r:pending) {
                    Shape s; s.record=r;
                    try {
                        auto& files=meshes_->files(); auto bytes=files.Read(r.path);
                        s.geometry=ReadGeometry(std::move(bytes),r.entry.system,6);
                    } catch(const std::exception&) {}
                    out.push_back(std::move(s));
                }
                return out;
            });
        }
    }
    std::string Resolve(uint32_t hash) const { auto i=byName.find(hash); return i==byName.end()?std::string{}:i->second; }
    bool Ready() const { return indexed; }
    size_t Failed() const { return failed.size(); }
};
}
