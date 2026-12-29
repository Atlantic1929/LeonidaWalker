#pragma once
#include "native_mesh.h"
#include "decode.h"
#include "native_bounds_header.h"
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
struct Shape { Record record; std::shared_ptr<const editor::CollisionGeometry> geometry; };
class Preview {
    std::shared_ptr<NativeMeshes> source;
    std::future<std::vector<Record>> scan;
    std::future<std::vector<Shape>> load;
    std::vector<Record> records;
    std::map<std::string,Shape> cache;
    std::set<std::string> failed;
    bool started=false, indexed=false;
    double next=0;
public:
    std::shared_ptr<std::atomic<size_t>> scanned=std::make_shared<std::atomic<size_t>>(0), total=std::make_shared<std::atomic<size_t>>(0);
    bool enabled=false;
    float radius=2000;
    std::string status,selected;
    std::vector<Shape> visible;
    void Tick(const std::shared_ptr<NativeMeshes>& meshes,const world_index::Paths& paths,const float* cam,double now) {
        if(!enabled || !meshes) return;
        if(source && source!=meshes) {
            if((scan.valid() && scan.wait_for(std::chrono::seconds(0))!=std::future_status::ready) ||
               (load.valid() && load.wait_for(std::chrono::seconds(0))!=std::future_status::ready)) {
                status="Finishing previous collision scan..."; return;
            }
            if(scan.valid()) { try { scan.get(); } catch(...) {} }
            if(load.valid()) { try { load.get(); } catch(...) {} }
            source.reset(); records.clear(); cache.clear(); failed.clear(); visible.clear(); selected.clear();
            started=false; indexed=false; next=0; *scanned=0; *total=0;
        }
        if(!started) {
            source=meshes; started=true; status="Indexing static bounds...";
            scan=std::async(std::launch::async,[meshes,paths,done=scanned,all=total] {
                std::vector<Record> out;
                auto& files=meshes->files();
                const std::string stamp=world_index::Stamp(paths)+":native-bounds-1";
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
            try { records=scan.get(); indexed=true; status=std::to_string(records.size())+" static bounds indexed"; }
            catch(const std::exception& e) { status=e.what(); }
        }
        if(load.valid() && load.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            try { for(auto& s:load.get()) { if(s.geometry) cache[s.record.path]=std::move(s); else failed.insert(s.record.path); } }
            catch(const std::exception& e) { status=e.what(); }
        }
        if(!indexed || now<next) return;
        next=now+.35;
        std::vector<std::pair<float,size_t>> nearby;
        for(size_t i=0;i<records.size();i++) { float d=Distance(records[i],cam); if(d<=radius*radius) nearby.push_back({d,i}); }
        std::sort(nearby.begin(),nearby.end());
        visible.clear(); std::set<std::string> wanted; std::vector<Record> pending;
        for(auto [d,i]:nearby) {
            if(wanted.size()>=48) break;
            const auto& r=records[i]; if(failed.count(r.path)) continue;
            wanted.insert(r.path);
            auto it=cache.find(r.path);
            if(it!=cache.end()) visible.push_back(it->second);
            else if(pending.size()<4) pending.push_back(r);
        }
        for(auto it=cache.begin();it!=cache.end();) { if(!wanted.count(it->first)) it=cache.erase(it); else ++it; }
        if(!load.valid() && !pending.empty()) {
            auto meshes_=source;
            load=std::async(std::launch::async,[meshes_,pending] {
                std::vector<Shape> out;
                for(const auto& r:pending) {
                    Shape s; s.record=r;
                    try {
                        auto& files=meshes_->files(); auto bytes=files.Read(r.path);
                        auto m=decode::Collision(bytes,r.entry.system);
                        auto g=std::make_shared<editor::CollisionGeometry>();
                        for(size_t i=0;i+2<m.pos.size();i+=3) g->vertices.push_back({m.pos[i],m.pos[i+1],m.pos[i+2]});
                        g->indices=std::move(m.idx); editor::ValidateGeometry(*g); s.geometry=g;
                    } catch(const std::exception&) {}
                    out.push_back(std::move(s));
                }
                return out;
            });
        }
    }
    bool Ready() const { return indexed; }
    size_t Failed() const { return failed.size(); }
};
}
