#pragma once
#include "resource_graph.h"
#include <iomanip>
#include <sstream>

namespace editor {
inline void WriteJsonValue(std::ostream& out,const json::Value& v) {
    switch(v.type) {
    case json::Value::Null: out<<"null"; break;
    case json::Value::Bool: out<<(v.b?"true":"false"); break;
    case json::Value::Number: out<<std::setprecision(17)<<v.n; break;
    case json::Value::String: out<<Project::Quote(v.s); break;
    case json::Value::Array:
        out<<'['; for(size_t i=0;i<v.arr.size();++i) {if(i) out<<','; WriteJsonValue(out,v.arr[i]);} out<<']'; break;
    case json::Value::Object:
        out<<'{'; for(size_t i=0;i<v.obj.size();++i) {if(i) out<<','; out<<Project::Quote(v.obj[i].first)<<':'; WriteJsonValue(out,v.obj[i].second);} out<<'}'; break;
    }
}
inline std::string DescribeResource(const Project& p,const ResourceGraph& g,size_t index) {
    if(index>=g.nodes.size()) throw std::runtime_error("Invalid resource");
    const auto& n=g.nodes[index]; std::ostringstream out;
    out<<std::setprecision(9)<<"{\"format\":\"LeonidaWalker.ResourceDescription\",\"version\":1,\"kind\":"
       <<Project::Quote(ResourceKindName(n.kind))<<",\"id\":"<<Project::Quote(n.id)
       <<",\"name\":"<<Project::Quote(n.label)<<",\"nameHash\":"<<n.hash
       <<",\"resolved\":"<<(n.resolved?"true":"false")<<",\"dependencies\":[";
    for(size_t j=0;j<n.dependencies.size();++j) {
        if(j) out<<','; const auto& d=g.nodes[n.dependencies[j]];
        out<<"{\"kind\":"<<Project::Quote(ResourceKindName(d.kind))<<",\"id\":"<<Project::Quote(d.id)<<'}';
    }
    out<<"],\"properties\":{";
    if(n.resolved && n.index>=0) {
        size_t i=(size_t)n.index;
        if(n.kind==ResourceKind::Archetype && i<p.archetypes.size()) {
            out<<"\"archetype\":"; WriteArchetype(out,p.archetypes[i]);
        } else if(n.kind==ResourceKind::Interior && i<p.interiors.size()) {
            const auto& a=p.interiors[i];
            out<<"\"world\":"; WriteNumbers(out,a.world.data(),12);
            out<<",\"rooms\":"<<a.rooms.size()<<",\"portals\":"<<a.portals.size()<<",\"entitySets\":"<<a.sets.size();
        } else if(n.kind==ResourceKind::Room && i<p.interiors.size()) {
            for(const auto& r:p.interiors[i].rooms) if(p.interiors[i].id+"/"+r.id==n.id) {
                out<<"\"local\":"; WriteNumbers(out,r.local.data(),12);
                out<<",\"half\":"; WriteNumbers(out,r.half.data(),3);
                out<<",\"lightColor\":"; WriteNumbers(out,r.lightColor.data(),3);
                out<<",\"lightIntensity\":"<<r.lightIntensity<<",\"lightRadius\":"<<r.lightRadius;
                break;
            }
        } else if(n.kind==ResourceKind::Portal && i<p.interiors.size()) {
            for(const auto& t:p.interiors[i].portals) if(p.interiors[i].id+"/"+t.id==n.id) {
                out<<"\"front\":"<<Project::Quote(t.front)<<",\"back\":"<<Project::Quote(t.back)<<",\"vertices\":[";
                for(size_t j=0;j<4;++j) {if(j) out<<','; WriteNumbers(out,t.vertices[j].data(),3);}
                out<<']'; break;
            }
        } else if(n.kind==ResourceKind::Map && i<p.maps.size()) {
            const auto& m=p.maps[i];
            out<<"\"streamingMargin\":"<<m.streamingDistance<<",\"entities\":[";
            for(size_t j=0;j<m.entities.size();++j) {if(j) out<<','; out<<m.entities[j];} out<<']';
        } else if(n.kind==ResourceKind::Entity && i<p.items.size()) {
            out<<"\"model\":"<<Project::Quote(p.items[i].path)<<",\"world\":";
            WriteNumbers(out,p.items[i].matrix.data(),12);
            out<<",\"parent\":"<<p.items[i].parent<<",\"lodChild\":"<<(p.items[i].lodChild?"true":"false");
        } else if(n.kind==ResourceKind::Model && n.id.rfind("project://",0)==0) {
            for(const auto& a:p.assets) if("project://"+a->id==n.id) {
                out<<"\"materialSlots\":"<<a->parts.size();
                break;
            }
        } else if(n.kind==ResourceKind::Collision && i<p.collisions.size()) {
            const auto& c=p.collisions[i];
            out<<"\"owner\":"<<c.owner<<",\"material\":"<<c.material<<",\"transform\":";
            WriteNumbers(out,c.transform.data(),12);
        }
    }
    out<<"}}"; return out.str();
}
// Imported descriptions are inspection documents. Unknown fields survive export.
inline json::Value ReadResourceDescription(const std::string& text) {
    if(text.size()>4*1024*1024) throw std::runtime_error("Description is too large");
    auto v=json::Parse(text);
    if(v["format"].str()!="LeonidaWalker.ResourceDescription" || v["version"].i32()!=1 ||
       !v["kind"].isStr() || !v["id"].isStr() || !v["properties"].isObj() || !v["dependencies"].isArr())
        throw std::runtime_error("Unsupported resource description");
    return v;
}
}
