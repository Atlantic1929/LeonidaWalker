#include "world_view.h"
#include "world_index.h"
#include <unordered_set>
#include <unordered_map>
#include <functional>

void WorldView::ClearSelection() {
    editSelection.clear(); editSelected=-1; hits.clear(); hitSel=-1; editorDragging=false;
}

void WorldView::SelectEntity(int i,bool toggle) {
    if(i<0 || (ProjectIndex(i)<0 && (size_t)i>=entityCount())) { if(!toggle) ClearSelection(); return; }
    if(ProjectIndex(i)<0) if(int p=project.FindSource(i);p>=0) i=(int)entityCount()+p;
    auto at=std::find(editSelection.begin(),editSelection.end(),i);
    if(toggle) {
        if(at!=editSelection.end()) editSelection.erase(at); else editSelection.push_back(i);
    } else { editSelection.clear(); editSelection.push_back(i); }
    editSelected=editSelection.empty() ? -1 : editSelection.back();
}

WorldEntitySrc WorldView::BoundsFor(int i) const {
    WorldEntitySrc b{};
    int p=ProjectIndex(i);
    int source=p>=0 ? project.items[p].source : i;
    int model=p>=0 ? project.items[p].model : source>=0 && (size_t)source<entityCount() ? ModelOf(source) : -1;
    if(p>=0 && !project.items[p].archetype.empty()) {
        for(const auto& a:project.archetypes) if(a.id==project.items[p].archetype) {
            memcpy(b.bmin,a.boundsMin.data(),12); memcpy(b.bmax,a.boundsMax.data(),12); return b;
        }
    }
    if(model>=0 && (size_t)model<models_.size() && models_[model].boundsValid) {
        memcpy(b.bmin,models_[model].boundsMin,12); memcpy(b.bmax,models_[model].boundsMax,12);
    } else if(source>=0 && (size_t)source<src_.size()) {
        b=src_[source];
    } else {
        float r=model>=0 && (size_t)model<models_.size() ? std::max(.1f,models_[model].radius) : 1;
        for(int a=0;a<3;a++) { b.bmin[a]=-r; b.bmax[a]=r; }
    }
    return b;
}

std::vector<WorldView::TransformEntry> WorldView::BeginTransform(bool linkLod) {
    std::vector<TransformEntry> out;
    if(editSelection.empty()) return out;
    std::vector<int> selected=editSelection, queue=selected;
    std::unordered_set<int> visited;
    std::unordered_map<int,int> slots;
    std::vector<std::pair<int,int>> links;
    // Existing project children are always carried with their parent.
    std::unordered_map<int,std::vector<int>> children;
    for(size_t p=0;p<project.items.size();p++) if(project.items[p].parent>=0)
        children[project.items[p].parent].push_back((int)p);
    auto canonical=[&](int id) {
        if(id>=0 && ProjectIndex(id)<0) if(int p=project.FindSource(id);p>=0) return (int)entityCount()+p;
        return id;
    };
    for(auto& id:queue) id=canonical(id);
    selected=queue;
    if(linkLod) for(int id:selected) {
        int current=id, source=ProjectIndex(id)>=0 ? project.items[ProjectIndex(id)].source : id;
        std::unordered_set<int> chain;
        while(source>=0 && (size_t)source<ents_.size() && chain.insert(source).second) {
            int parent=ents_[source].parent; if(parent<0 || (size_t)parent>=ents_.size()) break;
            int parentId=canonical(parent); queue.push_back(parentId); links.push_back({parentId,current});
            current=parentId; source=parent;
        }
    }
    std::vector<int> order;
    for(size_t n=0;n<queue.size();n++) {
        int id=canonical(queue[n]); if(id<0 || !visited.insert(id).second) continue;
        int p=ProjectIndex(id);
        if(p<0 && (size_t)id>=entityCount()) continue;
        order.push_back(id);
        if(p>=0) for(int c:children[p]) queue.push_back((int)entityCount()+c);
        int source=p>=0 ? project.items[p].source : id;
        if(linkLod && source>=0 && (size_t)source<ents_.size() && kidStart_.size()>=(size_t)source+2) {
            for(int k=kidStart_[source];k<kidStart_[source+1];k++) {
                int child=canonical(kids_[k]); queue.push_back(child); links.push_back({id,child});
            }
        }
    }
    if(order.empty()) return out;
    project.Checkpoint();
    for(int id:order) {
        int p=EditItem(id); if(p<0) continue;
        slots[id]=p; out.push_back({p,project.items[p].matrix});
    }
    for(auto [a,b]:links) {
        auto x=slots.find(a), y=slots.find(b);
        if(x!=slots.end() && y!=slots.end() && x->second!=y->second && project.items[y->second].parent<0) {
            project.items[y->second].parent=x->second; project.items[y->second].lodChild=true;
        }
    }
    editSelection.clear();
    for(int id:selected) if(auto it=slots.find(id);it!=slots.end())
        editSelection.push_back((int)entityCount()+it->second);
    editSelected=editSelection.empty() ? -1 : editSelection.back();
    return out;
}

void WorldView::ApplyTransform(const std::vector<TransformEntry>& entries,const editor::Matrix& delta) {
    for(const auto& e:entries) if(e.slot>=0 && (size_t)e.slot<project.items.size())
        project.items[e.slot].matrix=editor::Multiply(delta,e.start);
    project.Touch();
}

bool WorldView::ParentSelection() {
    if(editSelection.size()<2) return false;
    int parent=editSelection.back();
    project.Checkpoint();
    int p=EditItem(parent);
    if(p<0) return false;
    std::vector<int> child;
    for(size_t k=0;k+1<editSelection.size();k++) { int c=EditItem(editSelection[k]); if(c>=0 && c!=p) child.push_back(c); }
    for(int c:child) {
        for(int a=p;a>=0;a=project.items[a].parent) if(a==c) {
            project.Undo(); ClearSelection(); projectError="Parenting would create a cycle"; return false;
        }
    }
    for(int c:child) { project.items[c].parent=p; project.items[c].lodChild=false; }
    editSelection.clear(); for(int c:child) editSelection.push_back((int)entityCount()+c);
    editSelection.push_back((int)entityCount()+p); editSelected=editSelection.back();
    projectError.clear(); return true;
}

void WorldView::RequestGround() { if(editSelected>=0) { groundPending=true; groundReady=false; } }
