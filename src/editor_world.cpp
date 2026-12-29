#include "world_view.h"
#include "world_index.h"
#include <iterator>
#include <unordered_map>

void WorldView::BindProject() {
    project.sourceIndexValid=false; project.sources.clear();
    project.undo.clear(); project.redo.clear();
    if(project.items.empty()) { ClearSelection(); return; }
    std::unordered_map<std::string,int> paths;
    for(size_t i=0;i<models_.size();i++) paths.emplace(models_[i].path,(int)i);
    for(auto& q:project.items) {
        q.model=-1;
        auto it=paths.find(q.path);
        if(it==paths.end()) continue;
        if(q.source>=0) {
            if((size_t)q.source>=entityCount()) continue;
            WorldEntity e=Entity(q.source);
            // Multiple catalog entries can share a path. Bind overrides to the
            // source's actual model index after checking its path and signature.
            if(e.model<0 || (size_t)e.model>=models_.size() ||
               models_[e.model].path!=q.path || editor::Signature(e.m,q.path)!=q.signature) continue;
            q.model=e.model;
        } else q.model=it->second;
    }
    ClearSelection();
}

bool WorldView::OpenProject(const std::filesystem::path& path) {
    try {
        std::ifstream f(path,std::ios::binary);
        if(!f) throw std::runtime_error("Cannot open project");
        std::string text((std::istreambuf_iterator<char>(f)),{});
        auto p=editor::Project::Parse(text);
        auto old=std::move(project); project=std::move(p); BindProject();
        for(const auto& q:project.items) if(q.model<0) {
            project=std::move(old); editSelected=-1;
            throw std::runtime_error("Project does not match the loaded world or model catalog");
        }
        hits.clear(); hitSel=-1; projectError.clear(); return true;
    } catch(const std::exception& e) { projectError=e.what(); return false; }
}

int WorldView::EditItem(int entity) {
    if(int p=ProjectIndex(entity);p>=0) return p;
    if(entity<0 || (size_t)entity>=entityCount()) return -1;
    int old=project.FindSource(entity); if(old>=0) return old;
    auto e=Entity(entity);
    if(e.model<0 || (size_t)e.model>=models_.size()) return -1;
    editor::Item q; q.source=entity; q.model=e.model; q.path=models_[e.model].path;
    q.signature=editor::Signature(e.m,q.path); memcpy(q.matrix.data(),e.m,48);
    if(e.inside && e.group && groups && e.group<=groups->hashes.size()) {
        char id[24]; snprintf(id,sizeof id,"%08x",groups->hashes[e.group-1]); q.interior=id;
    }
    project.items.push_back(std::move(q));
    project.RegisterSource(entity,(int)project.items.size()-1);
    editSelected=(int)(entityCount()+project.items.size()-1);
    hits.clear(); hitSel=-1; return (int)project.items.size()-1;
}

int WorldView::DuplicateItem(int entity) {
    editor::Item q;
    if(int p=ProjectIndex(entity);p>=0) q=project.items[p];
    else {
        if(entity<0 || (size_t)entity>=entityCount()) return -1;
        auto e=Entity(entity); if(e.model<0 || (size_t)e.model>=models_.size()) return -1;
        q.model=e.model; q.path=models_[e.model].path; memcpy(q.matrix.data(),e.m,48);
    }
    project.Checkpoint(); q.source=-1; q.signature=0; q.hidden=q.removed=false; q.parent=-1; q.lodChild=false;
    q.matrix[3]+=1;
    project.items.push_back(std::move(q));
    SelectEntity((int)(entityCount()+project.items.size()-1)); hits.clear(); hitSel=-1;
    return (int)project.items.size()-1;
}
