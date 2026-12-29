#pragma once
#include "editor_transform.h"
#include "json.h"
#include <string>
#include <vector>
#include <unordered_set>
#include <ostream>
namespace editor {
struct Room {
    std::string id,name;
    Matrix local=Identity();
    Vec half={2,2,2};
    // Editor-owned point light, positioned at the room origin.
    Vec lightColor={1,1,1};
    float lightIntensity=0, lightRadius=5;
};
struct Portal { std::string id,front,back; std::array<Vec,4> vertices={Vec{-1,0,0},Vec{1,0,0},Vec{1,0,2},Vec{-1,0,2}}; };
struct Interior {
    std::string id,name; Matrix world=Identity();
    std::vector<Room> rooms; std::vector<Portal> portals; std::vector<std::string> sets;
};
inline Matrix ReadMatrix(const json::Value& v) {
    Matrix m; for(size_t i=0;i<12;++i) {m[i]=(float)v[i].num(NAN); if(!std::isfinite(m[i])) throw std::runtime_error("Invalid interior transform");}
    Matrix inv; if(!Inverse(m,inv)) throw std::runtime_error("Singular interior transform"); return m;
}
inline void WriteNumbers(std::ostream& o,const float* v,size_t n) { o<<'['; for(size_t i=0;i<n;++i) {if(i) o<<','; o<<v[i];} o<<']'; }
inline bool ValidInterior(const Interior& a) {
    if(a.id.empty() || a.name.empty()) return false;
    std::unordered_set<std::string> rooms,portals,sets;
    for(auto& r:a.rooms) {
        Matrix inv; if(r.id.empty() || !rooms.insert(r.id).second || !Inverse(r.local,inv)) return false;
        for(float h:r.half) if(!std::isfinite(h) || h<=0) return false;
        for(float c:r.lightColor) if(!std::isfinite(c) || c<0 || c>1) return false;
        if(!std::isfinite(r.lightIntensity) || r.lightIntensity<0 ||
           !std::isfinite(r.lightRadius) || r.lightRadius<=0) return false;
    }
    for(auto& p:a.portals) {
        if(p.id.empty() || !portals.insert(p.id).second || p.front==p.back || !rooms.count(p.front) || !rooms.count(p.back)) return false;
        for(auto v:p.vertices) for(float x:v) if(!std::isfinite(x)) return false;
        Vec u{},v{},n{};
        for(int k=0;k<3;++k) {u[k]=p.vertices[1][k]-p.vertices[0][k]; v[k]=p.vertices[2][k]-p.vertices[0][k];}
        n={u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]};
        float length=std::sqrt(Dot(n,n)); if(length<1e-6f) return false;
        Vec d{}; for(int k=0;k<3;++k) d[k]=p.vertices[3][k]-p.vertices[0][k];
        if(std::abs(Dot(n,d))/length>1e-3f) return false;
    }
    for(auto& s:a.sets) if(s.empty() || !sets.insert(s).second) return false;
    Matrix inv; return Inverse(a.world,inv);
}
inline void WriteInterior(std::ostream& o,const Interior& a) {
    o<<"{\"id\":"<<json::Quote(a.id)<<",\"name\":"<<json::Quote(a.name)<<",\"world\":"; WriteNumbers(o,a.world.data(),12);
    o<<",\"rooms\":[";
    for(size_t i=0;i<a.rooms.size();++i) {if(i) o<<','; auto& r=a.rooms[i];
        o<<"{\"id\":"<<json::Quote(r.id)<<",\"name\":"<<json::Quote(r.name)<<",\"local\":"; WriteNumbers(o,r.local.data(),12);
        o<<",\"half\":"; WriteNumbers(o,r.half.data(),3);
        o<<",\"lightColor\":"; WriteNumbers(o,r.lightColor.data(),3);
        o<<",\"lightIntensity\":"<<r.lightIntensity<<",\"lightRadius\":"<<r.lightRadius<<'}';}
    o<<"],\"portals\":[";
    for(size_t i=0;i<a.portals.size();++i) {if(i) o<<','; auto& p=a.portals[i];
        o<<"{\"id\":"<<json::Quote(p.id)<<",\"front\":"<<json::Quote(p.front)<<",\"back\":"<<json::Quote(p.back)<<",\"vertices\":[";
        for(size_t j=0;j<4;++j) {if(j) o<<','; WriteNumbers(o,p.vertices[j].data(),3);} o<<"]}";}
    o<<"],\"sets\":["; for(size_t i=0;i<a.sets.size();++i) {if(i) o<<','; o<<json::Quote(a.sets[i]);} o<<"]}";
}
inline Interior ReadInterior(const json::Value& v) {
    Interior a; a.id=v["id"].str(); a.name=v["name"].str(); a.world=ReadMatrix(v["world"]);
    for(auto& q:v["rooms"].arr) { Room r; r.id=q["id"].str(); r.name=q["name"].str(); r.local=ReadMatrix(q["local"]);
        for(size_t i=0;i<3;++i) {
            r.half[i]=(float)q["half"][i].num(NAN);
            if(q["lightColor"].isArr()) r.lightColor[i]=(float)q["lightColor"][i].num(NAN);
        }
        r.lightIntensity=(float)q["lightIntensity"].num(0);
        r.lightRadius=(float)q["lightRadius"].num(5);
        a.rooms.push_back(r); }
    for(auto& q:v["portals"].arr) { Portal p; p.id=q["id"].str(); p.front=q["front"].str(); p.back=q["back"].str();
        for(size_t j=0;j<4;++j) for(size_t i=0;i<3;++i) p.vertices[j][i]=(float)q["vertices"][j][i].num(NAN); a.portals.push_back(p); }
    for(auto& q:v["sets"].arr) a.sets.push_back(q.str());
    if(!ValidInterior(a)) throw std::runtime_error("Invalid interior"); return a;
}
inline Matrix RoomWorld(const Interior& a,const Room& r) { return Multiply(a.world,r.local); }
}
