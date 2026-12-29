#pragma once
#include "native_collision_instances.h"
namespace native_collision {
class Interiors {
    struct Link { uint32_t physics, asset, name; float matrix[12]; };
    std::vector<Link> links;
    std::future<std::vector<Link>> job;
    std::wstring source;
    double next=0;
    bool loaded=false;
    std::vector<InstanceRequest> nearby;
public:
    std::string status;
    void Append(const std::wstring& file,const Preview& native,const float* cam,float radius,double now,std::vector<InstanceRequest>& out) {
        if(source!=file) {
            if(job.valid() && job.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
            if(job.valid()) { try { job.get(); } catch(...) {} }
            source=file; links.clear(); nearby.clear(); loaded=false; next=0;
            job=std::async(std::launch::async,[file] {
                std::vector<Link> v; std::ifstream f(std::filesystem::path(file),std::ios::binary|std::ios::ate);
                if(!f) return v;
                auto n=f.tellg(); if(n<0 || uint64_t(n)%sizeof(Link) || uint64_t(n)>512ull*1024*1024) return v;
                v.resize(size_t(n)/sizeof(Link)); f.seekg(0); if(!v.empty()) f.read((char*)v.data(),n);
                if(!f) v.clear(); return v;
            });
        }
        if(job.valid()) {
            if(job.wait_for(std::chrono::seconds(0))!=std::future_status::ready) { status="Reading interior placements"; return; }
            try { links=job.get(); } catch(...) { links.clear(); }
            loaded=true; next=0;
        }
        if(!loaded || !native.Ready()) { status="Waiting for collision index"; return; }
        status=std::to_string(links.size())+" interior placements indexed";
        if(now>=next) {
            next=now+.5; nearby.clear();
            std::vector<std::pair<float,size_t>> candidates;
            for(size_t i=0;i<links.size();i++) {
                auto& l=links[i]; float d=0;
                for(int a=0;a<3;a++) { float x=l.matrix[a*4+3]-cam[a]; d+=x*x; }
                if(d<=(radius+500)*(radius+500)) candidates.push_back({d,i});
            }
            std::sort(candidates.begin(),candidates.end());
            for(auto [d,i]:candidates) {
                auto& l=links[i]; auto path=l.physics?native.Resolve(l.physics):std::string{};
                if(path.empty() && l.asset) path=native.Resolve(l.asset);
                if(path.empty() && l.name) path=native.Resolve(l.name);
                if(path.empty()) continue;
                InstanceRequest q; q.path=path; q.entity=-2-(int)i; q.room=-2;
                memcpy(q.transform.data(),l.matrix,48); nearby.push_back(std::move(q));

            }
        }
        status=std::to_string(links.size())+" interior placements | "+std::to_string(nearby.size())+" nearby resolved";
        out.insert(out.end(),nearby.begin(),nearby.end());
    }
};
}
