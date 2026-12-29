#pragma once
#include "native_collision_preview.h"
namespace native_collision {
struct InstanceRequest {
    std::string path;
    int drawable=-1, entity=-1, room=-1;
    editor::Matrix transform=editor::Identity();
};
class Instances {
    using Key=std::pair<std::string,int>;
    using Result=std::pair<Key,std::shared_ptr<const editor::CollisionGeometry>>;
    struct Cached { std::shared_ptr<const editor::CollisionGeometry> geometry; size_t bytes=0; };
    std::map<Key,Cached> cache;
    std::map<Key,size_t> sizes;
    std::future<std::vector<Result>> job;
    std::shared_ptr<NativeMeshes> source;
    
public:
    std::vector<Shape> visible;
    size_t bytes=0;
    void Tick(const std::shared_ptr<NativeMeshes>& meshes,const std::vector<InstanceRequest>& requests,double now) {
        if(source!=meshes) {
            if(job.valid() && job.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
            if(job.valid()) { try { job.get(); } catch(...) {} }
            source=meshes; cache.clear(); sizes.clear(); visible.clear(); bytes=0;
        }
        if(!source) return;
        if(job.valid() && job.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            try {
                for(auto& item:job.get()) {
                    size_t n=item.second?GeometryBytes(*item.second):0;
                    sizes[item.first]=n>DecodeBudget()?DecodeBudget()+1:n;
                    if(n>DecodeBudget() || bytes>=DecodeBudget() || n>DecodeBudget()-bytes) continue;
                    auto old=cache.find(item.first); if(old!=cache.end()) bytes-=old->second.bytes;
                    cache[item.first]={item.second,n}; bytes+=n;
                }
            } catch(...) {}
        }
        visible.clear();
        std::vector<Key> pending; std::set<Key> wanted;
        size_t planned=0, pendingBytes=0;
        for(const auto& q:requests) {
            Key key={q.path,q.drawable};
            if(!wanted.count(key)) {
                auto sz=sizes.find(key); size_t n=sz==sizes.end()?256*1024:sz->second;
                if(planned>=DecodeBudget() || n>DecodeBudget()-planned) continue;
                planned+=n; wanted.insert(key);
                if(!cache.count(key) && (pending.empty() || pendingBytes+n<=DecodeBatchBudget())) { pending.push_back(key); pendingBytes+=n; }
            }
            auto it=cache.find(key);
            if(it!=cache.end() && it->second.geometry) {
                Shape s; s.record.path=q.path; s.geometry=it->second.geometry;
                s.entity=q.entity; s.room=q.room; s.transform=q.transform; visible.push_back(std::move(s));
            }
        }
        for(auto it=cache.begin();it!=cache.end();) {
            if(!wanted.count(it->first)) { bytes-=it->second.bytes; it=cache.erase(it); } else ++it;
        }
        if(sizes.size()>200000) {
            for(auto it=sizes.begin();it!=sizes.end() && sizes.size()>150000;) {
                if(!wanted.count(it->first)) it=sizes.erase(it); else ++it;
            }
        }
        if(!job.valid() && !pending.empty()) {
            auto m=source;
            job=std::async(std::launch::async,[m,pending] {
                std::vector<Result> out;
                for(auto key:pending) {
                    std::shared_ptr<const editor::CollisionGeometry> g;
                    try { rpf9::Entry e; auto b=m->files().Read(key.first,&e); g=ReadGeometry(std::move(b),e.system,e.version,key.second); } catch(const std::exception&) {}
                    out.push_back({key,g});
                }
                return out;
            });
        }
    }
};
}
