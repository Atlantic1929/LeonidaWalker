#pragma once
#include "editor_collision_import.h"
#include "decode.h"
#include <future>
namespace collision_ui {
inline native_collision::Preview& Native() { static native_collision::Preview p; return p; }
inline bool& ShowNative() { static bool show=true; return show; }
inline int& Mode() { static int v=0; return v; }
inline int& Selected() { static int v=-1; return v; }
inline editor::Matrix Owner(WorldView& w,int slot) { return slot>=0 && (size_t)slot<w.project.items.size() ? w.project.items[slot].matrix : editor::Identity(); }
inline editor::Matrix World(WorldView& w,const editor::Collision& c) { return editor::Multiply(Owner(w,c.owner),c.transform); }
inline void Controls(WorldView& w,const std::shared_ptr<NativeMeshes>& meshes) {
    static char obj[512]="",native[512]="",name[128]="Collision";
    static float dims[3]={2,2,2};
    static std::string error;
    static std::future<std::shared_ptr<const editor::CollisionGeometry>> job;
    if(job.valid() && job.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        try {
            auto g=job.get(); w.project.Checkpoint(); editor::Collision c; c.name=name; c.geometry=g;
            for(int a=0;a<3;a++) c.transform[a*4+3]=w.cam[a]+(a==0?cosf(w.pitch)*cosf(w.yaw)*10:a==1?cosf(w.pitch)*sinf(w.yaw)*10:sinf(w.pitch)*10);
            w.project.collisions.push_back(std::move(c)); Selected()=(int)w.project.collisions.size()-1; Mode()=1; error.clear();
        } catch(const std::exception& e) { error=e.what(); }
    }
    if(!ImGui::CollapsingHeader("Collision inspector")) { w.collisionPicking=Mode()!=0; return; }
    const char* modes[]={"Off","Overlay","Collision only"};
    ImGui::Combo("Collision display",&Mode(),modes,3);
    ImGui::Checkbox("Show native world bounds",&ShowNative());
    ImGui::DragFloat("Native collision range",&Native().radius,5,50,5000,"%.0f m");
    if(Mode() && ShowNative()) {
        ImGui::TextWrapped("%s | %zu nearby loaded | %zu unavailable",Native().status.c_str(),Native().visible.size(),Native().Failed());
        if(!Native().Ready() && Native().total->load()) ImGui::Text("Bounds headers %zu / %zu",Native().scanned->load(),Native().total->load());
        if(!Native().selected.empty()) {
            ImGui::TextWrapped("Native bound: %s",Native().selected.c_str());
            for(const auto& s:Native().visible) if(s.record.path==Native().selected && s.geometry) {
                if(ImGui::Button("Copy native bound to project")) {
                    w.project.Checkpoint(); editor::Collision c; c.name=s.record.path; c.geometry=s.geometry;
                    w.project.collisions.push_back(std::move(c)); Selected()=(int)w.project.collisions.size()-1;
                    Native().selected.clear();
                }
                break;
            }
        }
    }
    ImGui::InputText("Collision name",name,sizeof name);
    ImGui::DragFloat3("Box dimensions",dims,.1f,.001f,100000.f);
    if(ImGui::Button("Add box")) {
        try {
            auto g=editor::CollisionBox(dims[0],dims[1],dims[2]);
            editor::Collision c; c.name=name; c.geometry=g;
            for(int a=0;a<3;a++) c.transform[a*4+3]=w.cam[a]+(a==0?cosf(w.pitch)*cosf(w.yaw)*10:a==1?cosf(w.pitch)*sinf(w.yaw)*10:sinf(w.pitch)*10);
            w.project.Checkpoint(); w.project.collisions.push_back(c); Selected()=(int)w.project.collisions.size()-1; Mode()=1; error.clear();
        } catch(const std::exception& e) { error=e.what(); }
    }
    ImGui::InputText("Original OBJ path",obj,sizeof obj);
    ImGui::BeginDisabled(job.valid());
    if(ImGui::Button("Import OBJ") && obj[0]) {
        auto path=std::filesystem::u8path(obj);
        job=std::async(std::launch::async,[path] { return editor::ReadCollisionObj(path); });
    }
    ImGui::InputText("Archive collision path",native,sizeof native);
    if(ImGui::Button("Read collision resource") && native[0] && meshes) {
        std::string path=native;
        job=std::async(std::launch::async,[meshes,path]()->std::shared_ptr<const editor::CollisionGeometry> {
            rpf9::Entry e; auto bytes=meshes->files().Read(path,&e); decode::Mesh m;
            if(e.version==6) m=decode::Collision(bytes,e.system);
            else if(e.version==3) { if(!decode::HolderCollision(bytes,e.system,m)) throw std::runtime_error("Resource has no collision"); }
            else throw std::runtime_error("Expected resource type 6 or 3");
            auto g=std::make_shared<editor::CollisionGeometry>();
            for(size_t i=0;i+2<m.pos.size();i+=3) g->vertices.push_back({m.pos[i],m.pos[i+1],m.pos[i+2]});
            g->indices=std::move(m.idx); editor::ValidateGeometry(*g); return g;
        });
    }
    ImGui::EndDisabled();
    if(job.valid()) ImGui::TextUnformatted("Reading collision...");
    if(!error.empty()) ImGui::TextColored(ImVec4(1,.4f,.3f,1),"%s",error.c_str());
    if(ImGui::TreeNode("Project collisions")) {
        ImGui::BeginChild("collision-list",ImVec2(0,100),ImGuiChildFlags_Borders);
        ImGuiListClipper clip; clip.Begin((int)w.project.collisions.size());
        while(clip.Step()) for(int i=clip.DisplayStart;i<clip.DisplayEnd;i++) {
            auto& c=w.project.collisions[i]; ImGui::PushID(i);
            if(ImGui::Selectable((c.name+(c.hidden?" (hidden)":"")).c_str(),Selected()==i)) { Selected()=i; if(!Mode()) Mode()=1; }
            ImGui::PopID();
        }
        ImGui::EndChild(); ImGui::TreePop();
    }
    int n=Selected();
    if(n>=0 && (size_t)n<w.project.collisions.size()) {
        auto& c=w.project.collisions[n];
        char buf[128]; snprintf(buf,sizeof buf,"%s",c.name.c_str());
        bool changed=ImGui::InputText("Object name",buf,sizeof buf);
        if(ImGui::IsItemActivated()) w.project.Checkpoint();
        if(changed) c.name=buf;
        unsigned material=c.material;
        changed=ImGui::InputScalar("Material ID",ImGuiDataType_U32,&material);
        if(ImGui::IsItemActivated()) w.project.Checkpoint();
        if(changed) c.material=material;
        bool hidden=c.hidden;
        if(ImGui::Checkbox("Hide collision",&hidden)) { w.project.Checkpoint(); c.hidden=hidden; }
        int slot=w.ProjectIndex(w.editSelected);
        ImGui::Text("Owner project slot %d",c.owner);
        ImGui::BeginDisabled(w.editSelected<0);
        if(ImGui::Button("Attach to selected entity")) {
            auto world=World(w,c); w.project.Checkpoint();
            if(slot<0) slot=w.EditItem(w.editSelected);
            if(slot>=0 && !editor::CollisionAttach(c,slot,Owner(w,slot),world)) error="Entity transform is singular";
        }
        ImGui::EndDisabled(); ImGui::SameLine();
        if(ImGui::Button("Detach")) { auto world=World(w,c); w.project.Checkpoint(); editor::CollisionAttach(c,-1,editor::Identity(),world); }
        float pos[3],rot[3],scale[3]; world_editor_ui::Decompose(c.transform.data(),pos,rot,scale);
        auto field=[&](const char* label,float* v,float speed,float lo,float hi) {
            bool edit=ImGui::DragFloat3(label,v,speed,lo,hi);
            if(ImGui::IsItemActivated()) w.project.Checkpoint();
            if(edit) world_editor_ui::Compose(c.transform.data(),pos,rot,scale);
        };
        field("Collision position",pos,.1f,0,0); field("Collision rotation",rot,.5f,0,0); field("Collision scale",scale,.01f,.001f,1000);
        if(c.geometry) {
            static std::shared_ptr<const editor::CollisionGeometry> boundsGeometry;
            static editor::Matrix boundsMatrix{};
            static editor::Vec lo{},hi{};
            auto matrix=World(w,c);
            if(boundsGeometry!=c.geometry || boundsMatrix!=matrix) {
                editor::CollisionBounds(*c.geometry,matrix,lo,hi);
                boundsGeometry=c.geometry; boundsMatrix=matrix;
            }
            ImGui::Text("World bounds %.2f %.2f %.2f to %.2f %.2f %.2f",lo[0],lo[1],lo[2],hi[0],hi[1],hi[2]);
            if(ImGui::TreeNode("Triangle editor")) {
                static int triangle=0;
                static int proposed[3]={0,1,2};
                int count=(int)c.geometry->indices.size()/3;
                triangle=std::clamp(triangle,0,count-1);
                ImGui::SliderInt("Triangle",&triangle,0,count-1);
                int corners[3];
                for(int a=0;a<3;a++) corners[a]=(int)c.geometry->indices[triangle*3+a];
                if(ImGui::InputInt3("Triangle vertices",corners)) {
                    try {
                        auto g=std::make_shared<editor::CollisionGeometry>(*c.geometry);
                        for(int a=0;a<3;a++) g->indices[triangle*3+a]=(uint32_t)corners[a];
                        editor::ValidateGeometry(*g); w.project.Checkpoint(); c.geometry=g; error.clear();
                    } catch(const std::exception& e) { error=e.what(); }
                }
                ImGui::InputInt3("New triangle vertices",proposed);
                if(ImGui::Button("Add triangle")) {
                    try {
                        auto g=std::make_shared<editor::CollisionGeometry>(*c.geometry);
                        for(int a:proposed) g->indices.push_back((uint32_t)a);
                        editor::ValidateGeometry(*g); w.project.Checkpoint(); c.geometry=g; triangle=count; error.clear();
                    } catch(const std::exception& e) { error=e.what(); }
                }
                ImGui::SameLine(); ImGui::BeginDisabled(count<=1);
                if(ImGui::Button("Remove triangle")) {
                    auto g=std::make_shared<editor::CollisionGeometry>(*c.geometry);
                    g->indices.erase(g->indices.begin()+triangle*3,g->indices.begin()+triangle*3+3);
                    editor::ValidateGeometry(*g); w.project.Checkpoint(); c.geometry=g;
                }
                ImGui::EndDisabled(); ImGui::TreePop();
            }
            if(ImGui::TreeNode("Vertex editor")) {
                static int vertex=0;
                vertex=std::clamp(vertex,0,(int)c.geometry->vertices.size()-1);
                ImGui::SliderInt("Vertex",&vertex,0,(int)c.geometry->vertices.size()-1);
                auto v=c.geometry->vertices[vertex];
                bool vertexChanged=ImGui::DragFloat3("Vertex position",v.data(),.05f);
                if(ImGui::IsItemActivated()) w.project.Checkpoint();
                if(vertexChanged) {
                    try { auto g=std::make_shared<editor::CollisionGeometry>(*c.geometry); g->vertices[vertex]=v; editor::ValidateGeometry(*g); c.geometry=g; error.clear(); } catch(const std::exception& e) { error=e.what(); }
                }
                ImGui::TreePop();
            }
        }
        if(ImGui::Button("Duplicate collision")) { auto copy=c; copy.name+=" copy"; w.project.Checkpoint(); w.project.collisions.push_back(copy); Selected()=(int)w.project.collisions.size()-1; }
        ImGui::SameLine();
        if(ImGui::Button("Remove collision")) { w.project.Checkpoint(); w.project.collisions.erase(w.project.collisions.begin()+n); Selected()=-1; }
    }
    w.collisionPicking=Mode()!=0;
}
}
