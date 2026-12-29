#pragma once
#include "resource_graph.h"
#include "project_inspection.h"
#include "project_resource.h"
#include <sstream>

namespace editor {
struct ResourceValidation {
    static constexpr int Version=1;
    struct Finding {std::string code,subject,message; bool error=false;};
    std::vector<Finding> findings;
    void Add(std::string code,std::string subject,std::string message,bool error=false) {
        findings.push_back({std::move(code),std::move(subject),std::move(message),error});
    }
    static bool Contains(const Matrix& inverse,Vec half,Vec world,float tolerance=.05f) {
        auto local=TransformPoint(inverse,world);
        for(int k=0;k<3;++k) if(std::abs(local[k])>half[k]+tolerance) return false;
        return true;
    }
    explicit ResourceValidation(const Project& p) {
        for(const auto& i:ValidateProject(p)) Add("project",std::to_string(i.index),i.message,true);
        ResourceGraph graph(p);
        for(const auto& n:graph.nodes) if(!n.resolved && n.id.rfind("project://",0)==0)
            Add("missing-project-resource",n.id,"Project resource is unresolved.",true);
        std::set<int> assigned; std::set<std::string> mapIds,collisionNames;
        for(const auto& m:p.maps) {
            if(m.id.empty() || !mapIds.insert(m.id).second || !std::isfinite(m.streamingDistance) || m.streamingDistance<=0)
                Add("map",m.name,"Invalid map collection.",true);
            for(int i:m.entities) if(i<0 || (size_t)i>=p.items.size() || !assigned.insert(i).second)
                Add("map-reference",m.name,"Invalid or duplicate entity membership.",true);
        }
        for(const auto& c:p.collisions) if(!collisionNames.insert(c.name).second)
            Add("ambiguous-collision",c.name,"Collision name is duplicated.",true);
        std::map<std::string,size_t> placements;
        for(size_t i=0;i<p.items.size();++i) {
            const auto& e=p.items[i]; if(e.removed) continue;
            std::string key=e.path; key.push_back(0);
            key.append((const char*)e.matrix.data(),sizeof(float)*12);
            auto [it,fresh]=placements.emplace(std::move(key),i);
            if(!fresh) Add("duplicate-placement",std::to_string(i),
                "Same model and transform as entity "+std::to_string(it->second)+".");
        }
        for(const auto& a:p.interiors) {
            std::map<std::string,Matrix> inverse;
            std::map<std::string,const Room*> rooms;
            std::map<std::string,std::vector<std::string>> adjacent;
            for(const auto& r:a.rooms) {
                Matrix inv; if(Inverse(RoomWorld(a,r),inv)) {inverse[r.id]=inv; rooms[r.id]=&r;}
            }
            for(const auto& t:a.portals) {
                if(!rooms.count(t.front) || !rooms.count(t.back)) continue;
                adjacent[t.front].push_back(t.back); adjacent[t.back].push_back(t.front);
                Vec center{};
                for(auto v:t.vertices) for(int k=0;k<3;++k) center[k]+=v[k]*.25f;
                center=TransformPoint(a.world,center);
                if(!Contains(inverse[t.front],rooms[t.front]->half,center) ||
                   !Contains(inverse[t.back],rooms[t.back]->half,center))
                    Add("portal-containment",a.id+"/"+t.id,"Portal center is outside one or both connected rooms.");
            }
            std::set<std::string> visited;
            if(!a.rooms.empty()) {
                std::vector<std::string> todo{a.rooms[0].id};
                while(!todo.empty()) {auto id=todo.back(); todo.pop_back(); if(!visited.insert(id).second) continue;
                    for(auto& next:adjacent[id]) todo.push_back(next);}
                for(const auto& r:a.rooms) if(!visited.count(r.id)) Add("disconnected-room",a.id+"/"+r.id,"Room is disconnected from the first room.");
            }
            for(size_t i=0;i<p.items.size();++i) {
                const auto& e=p.items[i]; if(e.interior!=a.id || e.room.empty() || !rooms.count(e.room) || e.removed) continue;
                if(!Contains(inverse[e.room],rooms[e.room]->half,Position(e.matrix)))
                    Add("entity-containment",std::to_string(i),"Entity origin is outside its assigned room.");
            }
            for(const auto& c:p.collisions) {
                if(c.interior!=a.id || !rooms.count(c.room) || !c.geometry) continue;
                Matrix world=c.transform;
                if(c.owner>=0 && (size_t)c.owner<p.items.size()) world=Multiply(p.items[c.owner].matrix,world);
                bool outside=false;
                for(auto v:c.geometry->vertices) if(!Contains(inverse[c.room],rooms[c.room]->half,TransformPoint(world,v))) {outside=true; break;}
                if(outside) Add("collision-containment",c.name,"Collision extends outside its assigned room.");
            }
        }
    }
    std::string Report() const {
        std::ostringstream out; out<<"Resource validation v"<<Version<<"\n";
        for(const auto& f:findings) out<<(f.error?"ERROR":"WARN")<<" ["<<f.code<<"] "<<f.subject<<": "<<f.message<<"\n";
        if(findings.empty()) out<<"No issues found.\n";
        return out.str();
    }
    // LWRS v1 has five 32-bit header words, with a four-byte aligned JSON payload.
    // Reading also checks the version, type, length, CRC and asset bounds.
    static std::string ValidateEditorResource(const std::filesystem::path& path) {
        std::ostringstream out; out<<"Resource validation v"<<Version<<"\n";
        try {
            constexpr size_t payloadOffset=20, alignment=4;
            static_assert(payloadOffset%alignment==0);
            auto asset=ReadProjectResource(path,"validation");
            ValidateAsset(asset);
            out<<"PASS LWRS v1 | aligned header and payload | checksum and asset bounds valid\n";
        } catch(const std::exception& e) {
            out<<"ERROR LWRS: "<<e.what()<<"\n";
        }
        return out.str();
    }
};
}
