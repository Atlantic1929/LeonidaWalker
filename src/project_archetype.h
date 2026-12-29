#pragma once
#include "editor_transform.h"
#include "json.h"
#include <string>
#include <ostream>
namespace editor {
struct Archetype {
    std::string id,name,model,collision;
    Vec boundsMin={-1,-1,-1},boundsMax={1,1,1},sphereCenter={0,0,0};
    float sphereRadius=1.732051f,lodDistance=1500;
    uint32_t flags=0;
};
inline bool ValidArchetype(const Archetype& a) {
    if(a.id.empty() || a.name.empty() || a.model.empty() || !std::isfinite(a.sphereRadius) || a.sphereRadius<=0 ||
       !std::isfinite(a.lodDistance) || a.lodDistance<=0) return false;
    for(int i=0;i<3;++i) if(!std::isfinite(a.boundsMin[i]) || !std::isfinite(a.boundsMax[i]) ||
        !std::isfinite(a.sphereCenter[i]) || a.boundsMin[i]>a.boundsMax[i]) return false;
    return true;
}
inline void WriteArchetype(std::ostream& o,const Archetype& a) {
    o<<"{\"id\":"<<json::Quote(a.id)<<",\"name\":"<<json::Quote(a.name)<<",\"model\":"<<json::Quote(a.model)
     <<",\"collision\":"<<json::Quote(a.collision)<<",\"min\":["<<a.boundsMin[0]<<','<<a.boundsMin[1]<<','<<a.boundsMin[2]
     <<"],\"max\":["<<a.boundsMax[0]<<','<<a.boundsMax[1]<<','<<a.boundsMax[2]<<"],\"center\":["<<a.sphereCenter[0]<<','<<a.sphereCenter[1]<<','<<a.sphereCenter[2]
     <<"],\"radius\":"<<a.sphereRadius<<",\"lod\":"<<a.lodDistance<<",\"flags\":"<<a.flags<<'}';
}
inline Archetype ReadArchetype(const json::Value& v) {
    Archetype a; a.id=v["id"].str(); a.name=v["name"].str(); a.model=v["model"].str(); a.collision=v["collision"].str();
    for(int i=0;i<3;++i) {
        a.boundsMin[i]=(float)v["min"][(size_t)i].num(NAN); a.boundsMax[i]=(float)v["max"][(size_t)i].num(NAN);
        a.sphereCenter[i]=(float)v["center"][(size_t)i].num(NAN);
    }
    a.sphereRadius=(float)v["radius"].num(NAN); a.lodDistance=(float)v["lod"].num(NAN); a.flags=(uint32_t)v["flags"].i64();
    if(!ValidArchetype(a)) throw std::runtime_error("Invalid archetype");
    return a;
}
}
