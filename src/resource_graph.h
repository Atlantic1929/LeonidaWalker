#pragma once
#include "editor_project.h"
#include <cctype>
#include <map>
#include <set>
#include <cstdio>

namespace editor {
inline uint32_t ResourceNameHash(const std::string& s) {
    uint32_t h=0;
    for(unsigned char c:s) {if(c>='A' && c<='Z') c+=32; h+=c; h+=h<<10; h^=h>>6;}
    h+=h<<3; h^=h>>11; return h+(h<<15);
}
enum class ResourceKind { Entity, Model, Texture, Archetype, Collision, Interior, Room, Portal, Set, Map };
inline const char* ResourceKindName(ResourceKind k) {
    static const char* names[]={"Entity","Model","Texture","Archetype","Collision","Interior","Room","Portal","Entity set","Map"};
    return names[(int)k];
}
struct ResourceNode {
    ResourceKind kind; std::string id,label; uint32_t hash=0;
    bool resolved=false; int index=-1;
    std::vector<size_t> dependencies, users;
};
struct ResourceGraph {
    std::vector<ResourceNode> nodes;
    std::map<std::pair<ResourceKind,std::string>,size_t> lookup;
    size_t Node(ResourceKind kind,const std::string& id,const std::string& label,int index=-1,bool resolved=false) {
        auto [it,fresh]=lookup.emplace(std::make_pair(kind,id),nodes.size());
        auto hash=[](const std::string& s) {
            auto pos=s.find_last_of("/\\"); auto name=pos==std::string::npos?s:s.substr(pos+1);
            auto dot=name.find_last_of('.'); if(dot!=std::string::npos) name.resize(dot);
            if(name.size()==9 && name[0]=='#') {
                char* end=nullptr; auto v=strtoul(name.c_str()+1,&end,16);
                if(end && !*end) return (uint32_t)v;
            }
            return ResourceNameHash(name);
        };
        if(fresh) nodes.push_back({kind,id,label,hash(label),resolved,index,{},{}});
        else if(resolved) {auto& n=nodes[it->second]; n.resolved=true; n.index=index; n.label=label; n.hash=hash(label);}
        return it->second;
    }
    void Link(size_t from,size_t to) {
        auto& d=nodes[from].dependencies;
        if(std::find(d.begin(),d.end(),to)!=d.end()) return;
        d.push_back(to); nodes[to].users.push_back(from);
    }
    explicit ResourceGraph(const Project& p) {
        using K=ResourceKind;
        auto ref=[&](K k,const std::string& id){return Node(k,id,id);};
        for(size_t i=0;i<p.assets.size();++i) {
            const auto& a=*p.assets[i];
            size_t m=Node(K::Model,"project://"+a.id,a.name,(int)i,true);
            for(size_t j=0;j<a.parts.size();++j) {
                const auto& part=a.parts[j];
                const std::string* maps[]={&part.textureReference,&part.normalTexture,&part.roughnessTexture,&part.metallicTexture};
                for(int k=0;k<4;++k) if(!maps[k]->empty()) {
                    const auto& path=*maps[k];
                    bool embedded=path.rfind("data:",0)==0;
                    std::string id=embedded?a.id+"/embedded/"+std::to_string(j)+"/"+std::to_string(k):path;
                    size_t t=Node(K::Texture,id,embedded?"Embedded texture "+std::to_string(k):path,-1,embedded);
                    Link(m,t);
                }
            }
        }
        for(size_t i=0;i<p.archetypes.size();++i) {
            const auto& a=p.archetypes[i]; size_t n=Node(K::Archetype,a.id,a.name,(int)i,true);
            if(!a.model.empty()) Link(n,ref(K::Model,a.model));
            if(!a.collision.empty()) Link(n,ref(K::Collision,a.collision));
        }
        for(size_t i=0;i<p.interiors.size();++i) {
            const auto& a=p.interiors[i]; size_t n=Node(K::Interior,a.id,a.name,(int)i,true);
            for(const auto& r:a.rooms) Link(n,Node(K::Room,a.id+"/"+r.id,r.name,(int)i,true));
            for(const auto& t:a.portals) {
                size_t q=Node(K::Portal,a.id+"/"+t.id,t.id,(int)i,true); Link(n,q);
                Link(q,ref(K::Room,a.id+"/"+t.front)); Link(q,ref(K::Room,a.id+"/"+t.back));
            }
            for(const auto& s:a.sets) Link(n,Node(K::Set,a.id+"/"+s,s,(int)i,true));
        }
        for(size_t i=0;i<p.collisions.size();++i) {
            const auto& c=p.collisions[i];
            size_t n=Node(K::Collision,c.name,c.name,(int)i,true);
            if(!c.interior.empty()) Link(n,ref(K::Interior,c.interior));
            if(!c.room.empty()) Link(n,ref(K::Room,c.interior+"/"+c.room));
        }
        for(size_t i=0;i<p.items.size();++i) {
            const auto& e=p.items[i]; size_t n=Node(K::Entity,std::to_string(i),"Entity "+std::to_string(i),(int)i,true);
            if(!e.path.empty()) Link(n,ref(K::Model,e.path));
            if(!e.archetype.empty()) Link(n,ref(K::Archetype,e.archetype));
            if(!e.interior.empty()) Link(n,ref(K::Interior,e.interior));
            if(!e.room.empty()) Link(n,ref(K::Room,e.interior+"/"+e.room));
            if(!e.entitySet.empty()) Link(n,ref(K::Set,e.interior+"/"+e.entitySet));
            if(!e.collision.empty()) Link(n,ref(K::Collision,e.collision));
            if(e.parent>=0) Link(n,ref(K::Entity,std::to_string(e.parent)));
        }
        for(size_t i=0;i<p.collisions.size();++i) if(p.collisions[i].owner>=0) {
            size_t c=ref(K::Collision,p.collisions[i].name);
            Link(c,ref(K::Entity,std::to_string(p.collisions[i].owner)));
        }
        for(size_t i=0;i<p.maps.size();++i) {
            const auto& m=p.maps[i]; size_t n=Node(K::Map,m.id,m.name,(int)i,true);
            for(int e:m.entities) Link(n,ref(K::Entity,std::to_string(e)));
        }
    }
    std::vector<size_t> Search(std::string query,int kind=-1) const {
        auto lower=[](std::string s){for(char& c:s) if(c>='A' && c<='Z') c+=32; return s;};
        query=lower(query); std::vector<size_t> found;
        for(size_t i=0;i<nodes.size();++i) {
            const auto& n=nodes[i]; if(kind>=0 && (int)n.kind!=kind) continue;
            char hex[16]; snprintf(hex,sizeof hex,"%08x",n.hash);
            if(query.empty() || lower(n.label).find(query)!=std::string::npos ||
               lower(n.id).find(query)!=std::string::npos || std::string(hex).find(query)!=std::string::npos ||
               query==std::string("0x")+hex || query==std::to_string(n.hash)) found.push_back(i);
        }
        return found;
    }
};
}
