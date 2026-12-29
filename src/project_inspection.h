#pragma once
#include "editor_project.h"
#include <map>
#include <string>
#include <vector>

namespace editor {
struct ProjectIssue {
    enum Kind { Entity, Collision, Archetype, Interior } kind;
    size_t index;
    std::string message;
};

// A project-only index. No archive reads or renderer dependencies.
struct ProjectTree {
    std::vector<std::vector<int>> children, ownedCollisions;
    std::vector<int> roots, freeCollisions;
    std::map<std::string,std::vector<int>> models, interiorRefs, collisionRefs;
    explicit ProjectTree(const Project& p) : children(p.items.size()), ownedCollisions(p.items.size()) {
        for(size_t i=0;i<p.items.size();++i) {
            const auto& e=p.items[i];
            if(e.parent>=0 && (size_t)e.parent<p.items.size() && e.parent!=(int)i) children[e.parent].push_back((int)i);
            else roots.push_back((int)i);
            if(!e.path.empty()) models[e.path].push_back((int)i);
            if(!e.interior.empty()) interiorRefs[e.interior].push_back((int)i);
            if(!e.collision.empty()) collisionRefs[e.collision].push_back((int)i);
        }
        for(size_t i=0;i<p.collisions.size();++i) {
            int owner=p.collisions[i].owner;
            if(owner>=0 && (size_t)owner<children.size()) ownedCollisions[owner].push_back((int)i);
            else freeCollisions.push_back((int)i);
        }
    }
};

inline std::vector<ProjectIssue> ValidateProject(const Project& p) {
    std::vector<ProjectIssue> issues;
    auto entity=[&](size_t i,const char* msg){issues.push_back({ProjectIssue::Entity,i,msg});};
    auto collision=[&](size_t i,const char* msg){issues.push_back({ProjectIssue::Collision,i,msg});};
    std::unordered_set<std::string> assets,archetypes,interiors;
    for(const auto& a:p.assets) assets.insert("project://"+a->id);
    for(size_t i=0;i<p.archetypes.size();++i) {
        const auto& a=p.archetypes[i];
        if(!ValidArchetype(a) || !archetypes.insert(a.id).second || (a.model.rfind("project://",0)==0 && !assets.count(a.model)))
            issues.push_back({ProjectIssue::Archetype,i,"Invalid archetype or missing model asset."});
    }
    for(size_t i=0;i<p.interiors.size();++i) {
        const auto& a=p.interiors[i];
        if(!ValidInterior(a) || !interiors.insert(a.id).second) issues.push_back({ProjectIssue::Interior,i,"Invalid interior."});
    }
    std::unordered_set<int> sources;
    std::vector<unsigned char> state(p.items.size());
    for(size_t i=0;i<p.items.size();++i) {
        const auto& e=p.items[i];
        if(!e.archetype.empty() && !archetypes.count(e.archetype)) entity(i,"Missing archetype.");
        if(e.path.rfind("project://",0)==0 && !assets.count(e.path)) entity(i,"Missing project model asset.");
        if(!e.room.empty() || !e.entitySet.empty()) {
            const Interior* interior=nullptr;
            for(const auto& a:p.interiors) if(a.id==e.interior) {interior=&a;break;}
            if(!interior) entity(i,"Missing interior.");
            else {
                bool room=false,set=e.entitySet.empty();
                for(auto& r:interior->rooms) room |= r.id==e.room;
                for(auto& n:interior->sets) set |= n==e.entitySet;
                if(!room || !set) entity(i,"Missing room or entity set.");
            }
        }
        if(e.path.empty()) entity(i,"Missing model reference.");
        else if(e.model<0 && !e.removed) entity(i,"Model is not resolved in the loaded world.");
        if(e.source< -1 || (e.source>=0 && !sources.insert(e.source).second)) entity(i,"Invalid or duplicate source.");
        if(e.parent< -1 || (e.parent>=0 && (size_t)e.parent>=p.items.size())) entity(i,"Invalid parent.");
        Matrix inv;
        bool finite=true; for(float v:e.matrix) finite &= std::isfinite(v);
        if(!finite || !Inverse(e.matrix,inv)) entity(i,"Invalid or singular transform.");
    }
    for(size_t i=0;i<p.items.size();++i) {
        int n=(int)i; std::vector<int> chain;
        while(n>=0 && (size_t)n<p.items.size() && !state[n]) { state[n]=1; chain.push_back(n); n=p.items[n].parent; }
        if(n>=0 && (size_t)n<p.items.size() && state[n]==1) entity((size_t)n,"Parent cycle.");
        for(int j:chain) state[j]=2;
    }
    for(size_t i=0;i<p.collisions.size();++i) {
        const auto& c=p.collisions[i];
        if(c.owner< -1 || (c.owner>=0 && (size_t)c.owner>=p.items.size())) collision(i,"Invalid owner.");
        if(!c.interior.empty() || !c.room.empty()) {
            const Interior* interior=nullptr;
            for(const auto& a:p.interiors) if(a.id==c.interior) {interior=&a; break;}
            bool room=c.room.empty();
            if(interior) for(const auto& r:interior->rooms) room |= r.id==c.room;
            if(!interior || !room) collision(i,"Missing collision interior or room.");
        }
        Matrix inv; bool finite=true; for(float v:c.transform) finite &= std::isfinite(v);
        if(!finite || !Inverse(c.transform,inv)) collision(i,"Invalid or singular transform.");
        if(!c.geometry) { collision(i,"Missing geometry."); continue; }
        const auto& g=*c.geometry;
        bool valid=!g.vertices.empty() && !g.indices.empty() && g.indices.size()%3==0 &&
            (g.triangleMaterials.empty() || g.triangleMaterials.size()==g.indices.size()/3);
        for(auto v:g.vertices) for(float x:v) valid &= std::isfinite(x) && std::abs(x)<=1e8f;
        for(size_t j=0;j+2<g.indices.size();j+=3) {
            auto a=g.indices[j],b=g.indices[j+1],d=g.indices[j+2];
            valid &= a<g.vertices.size() && b<g.vertices.size() && d<g.vertices.size() && a!=b && b!=d && a!=d;
        }
        if(!valid) collision(i,"Invalid collision geometry.");
    }
    return issues;
}
}
