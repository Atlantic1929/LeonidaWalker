#pragma once
#include "editor_collision_import.h"
#include "decode.h"
#include <future>
namespace collision_ui {
inline native_collision::Preview& Native() { static native_collision::Preview p; return p; }
inline native_collision::Instances& Embedded() { static native_collision::Instances p; return p; }
inline int& Mode() { static int v=0; return v; }
inline bool& ShowInterior() { static bool show=true; return show; }
inline native_collision::Interiors& Interior() { static native_collision::Interiors p; return p; }
inline bool& ShowEmbedded() { static bool show=true; return show; }
inline bool& Xray() { static bool v=false; return v; }
inline bool& Wire() { static bool v=false; return v; }
inline bool& CurrentRoom() { static bool show=false; return show; }
inline ImU32 SurfaceColor(uint64_t id) {
    const ImU32 palette[]={IM_COL32(220,75,205,255),IM_COL32(90,205,130,255),IM_COL32(90,180,220,255),IM_COL32(235,190,80,255),IM_COL32(160,135,225,255)};
    uint64_t h=id^(id>>32); h*=11400714819323198485ull; return palette[(h>>32)%5];
}
inline uint64_t& MaterialFilter() { static uint64_t id=UINT64_MAX; return id; }
inline bool& FilterEnabled() { static bool enabled=false; return enabled; }
inline bool& ShowNative();
inline std::vector<native_collision::Shape> Shapes() {
    std::vector<native_collision::Shape> out;
    if(ShowNative()) out=Native().visible;
    if(ShowEmbedded() || ShowInterior()) for(auto& s:Embedded().visible)
        if((s.entity>=0 && ShowEmbedded()) || (s.entity< -1 && ShowInterior())) out.push_back(s);
    return out;
}
inline void UpdateInstances(WorldView& w,const std::shared_ptr<NativeMeshes>& meshes,const std::wstring& cache,double now) {
    if(!w.collectCollisionCandidates && !(Mode()!=0 && ShowInterior())) return;
    std::vector<native_collision::InstanceRequest> requests;
    for(int id:w.collisionCandidates) {
        auto e=w.Entity(id);
        if(e.model<0 || (size_t)e.model>=w.models().size()) continue;
        auto& model=w.models()[e.model]; if(model.path.empty()) continue;
        float d=0; for(int a=0;a<3;a++) { float x=e.center[a]-w.cam[a]; d+=x*x; }
        if(d>Native().radius*Native().radius) continue;
        native_collision::InstanceRequest q; q.path=model.path; q.drawable=model.drawable; q.entity=id;
        memcpy(q.transform.data(),e.m,48);
        q.room=e.inside?w.RoomAt(e.center):-1;
        requests.push_back(std::move(q));
    }
    if(Mode()!=0 && ShowInterior()) Interior().Append((std::filesystem::path(cache)/L"native_all.interior_collision").wstring(),Native(),w.cam,Native().radius,now,requests);
    Embedded().Tick(meshes,requests,now);
}
inline bool& ShowNative() { static bool show=true; return show; }
inline bool& RequestInfo() { static bool v=false; return v; }
inline int& Selected() { static int v=-1; return v; }
inline int& AnchorIndex() { static int v=-1; return v; }
inline editor::Vec& AnchorPoint() { static editor::Vec v{}; return v; }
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
    if(!ImGui::CollapsingHeader("Collision inspector",ImGuiTreeNodeFlags_DefaultOpen)) { w.collisionPicking=Mode()!=0; return; }
    const char* modes[]={"Off","Overlay","Collision only"};
    ImGui::Combo("Collision display",&Mode(),modes,3);
    auto& bench=collision_bench::Current();
    if(!bench.Active()) {
        if(ImGui::Button("Benchmark collision at current camera")) {
            bench.Start(w.cam,w.yaw,w.pitch,Mode()); if(!Mode()) Mode()=1;
        }
    } else {
        ImGui::Text("Benchmark %s, frame %d / 330",bench.phase?"enabled":"disabled",bench.frame);
        if(ImGui::Button("Cancel benchmark")) { Mode()=bench.oldMode; bench.Stop(); }
    }
    if(Mode()) {
        ImGui::Checkbox("X-ray",&Xray()); ImGui::SameLine(); ImGui::Checkbox("Wireframe",&Wire());
        auto g=collision_gpu::GetStats();
        if(g.available) ImGui::Text("GPU collision: %llu draws, %llu instances, %llu triangles, %.0f / %.0f MiB, %llu pending",
            g.draws,g.instances,g.triangles,g.bytes/1048576.,g.budget/1048576.,g.pending);
        if(!dx12::On()) ImGui::TextColored(C_DIM,"Collision rendering requires DirectX 12.");
    }
    ImGui::Checkbox("Show native world bounds",&ShowNative());
    ImGui::Checkbox("Show embedded model bounds",&ShowEmbedded());
    ImGui::Checkbox("Show interior bounds",&ShowInterior());
    if(ShowInterior() && Mode()) ImGui::TextWrapped("%s",Interior().status.c_str());
    if(Mode() && (ShowEmbedded() || ShowInterior())) {
        size_t models=0, interiors=0;
        for(auto& s:Embedded().visible) { if(s.entity>=0) ++models; else ++interiors; }
        ImGui::Text("Decoded instances: %zu models, %zu interiors",models,interiors);
    }
    ImGui::Checkbox("Filter to current room",&CurrentRoom());
    if(CurrentRoom()) ImGui::Text("Current room %d",w.room);
    ImGui::Checkbox("Filter by surface ID",&FilterEnabled());
    if(FilterEnabled()) {
        uint64_t id=MaterialFilter();
        if(ImGui::InputScalar("Surface ID",ImGuiDataType_U64,&id)) MaterialFilter()=id;
    }
    if(Mode() && ImGui::TreeNode("Native surface legend")) {
        static std::vector<const editor::CollisionGeometry*> previous;
        static std::map<uint64_t,size_t> ids;
        std::set<const editor::CollisionGeometry*> seen;
        std::vector<const editor::CollisionGeometry*> current;
        auto shapes=Shapes();
        for(auto& s:shapes) if(s.geometry && seen.insert(s.geometry.get()).second) current.push_back(s.geometry.get());
        if(current!=previous) {
            ids.clear(); previous=current;
            for(auto g:current) for(auto id:g->triangleMaterials) ++ids[id];
        }
        size_t shown=0;
        for(auto [id,count]:ids) {
            if(shown++>=128) { ImGui::TextUnformatted("Showing first 128 IDs"); break; }
            ImGui::PushID((int)shown);
            auto p=ImGui::GetCursorScreenPos(); float h=ImGui::GetTextLineHeight();
            ImGui::GetWindowDrawList()->AddRectFilled(p,ImVec2(p.x+h,p.y+h),SurfaceColor(id));
            ImGui::Dummy(ImVec2(h,h)); ImGui::SameLine();
            char label[100]; snprintf(label,sizeof label,"ID %016llX | key %u | name unknown (%zu)",(unsigned long long)id,(unsigned)native_collision::MaterialKey(id),count);
            if(ImGui::Selectable(label,FilterEnabled() && MaterialFilter()==id)) { MaterialFilter()=id; FilterEnabled()=true; }
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    ImGui::DragFloat("Native collision range",&Native().radius,5,50,5000,"%.0f m");
    if(Mode() && ShowNative()) {
        ImGui::TextWrapped("%s | %zu nearby loaded | %zu unavailable",Native().status.c_str(),Native().visible.size(),Native().Failed());
        if(!Native().Ready() && Native().total->load()) ImGui::Text("Bounds headers %zu / %zu",Native().scanned->load(),Native().total->load());
        }
    if(Mode() && !Native().selected.empty()) {
            ImGui::TextWrapped("Native bound: %s",Native().selected.c_str());
            for(const auto& s:Shapes()) if(s.Key()==Native().selected && s.geometry) {
                if(ImGui::Button("Copy native bound to project")) {
                    w.project.Checkpoint(); editor::Collision c; c.name=s.record.path; c.geometry=s.geometry; c.nativeSource=s.entity>=0?s.record.path:s.Key();
                    c.transform=s.transform;
                    if(s.entity>=0) {
                        int slot=w.ProjectIndex(s.entity); if(slot<0) slot=w.EditItem(s.entity);
                        if(slot>=0) editor::CollisionAttach(c,slot,Owner(w,slot),s.transform);
                    }
                    w.project.collisions.push_back(std::move(c)); Selected()=(int)w.project.collisions.size()-1;
                    Native().selected.clear();
                }
                break;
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
            rpf9::Entry e; auto bytes=meshes->files().Read(path,&e);
            return native_collision::ReadGeometry(std::move(bytes),e.system,e.version);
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
        ImGui::TextUnformatted("Collision gizmo");
        ImGui::RadioButton("Translate##collision",&world_editor_ui::Mode(),0); ImGui::SameLine();
        ImGui::RadioButton("Rotate##collision",&world_editor_ui::Mode(),1); ImGui::SameLine();
        ImGui::RadioButton("Scale##collision",&world_editor_ui::Mode(),2); ImGui::SameLine();
        ImGui::Checkbox("Local##collision",&world_editor_ui::Local()); ImGui::SameLine();
        ImGui::Checkbox("Grid snap##collision",&world_editor_ui::Grid());
        ImGui::DragFloat("Grid step##collision",&world_editor_ui::GridStep(),.1f,.01f,1000.f);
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
            if(ImGui::Button("Focus collision")) {
                editor::Vec center{},half{};
                for(int a=0;a<3;a++) { center[a]=(lo[a]+hi[a])*.5f; half[a]=(hi[a]-lo[a])*.5f; }
                float distance=std::clamp(sqrtf(editor::Dot(half,half))*2.8f,4.f,1000.f);
                float f[3]={cosf(w.pitch)*cosf(w.yaw),cosf(w.pitch)*sinf(w.yaw),sinf(w.pitch)};
                w.SetCamera(center[0]-f[0]*distance,center[1]-f[1]*distance,center[2]-f[2]*distance,w.yaw*57.2957795f,w.pitch*57.2957795f);
            }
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
                        if(!g->triangleMaterials.empty()) g->triangleMaterials.push_back(UINT64_MAX);
                        editor::ValidateGeometry(*g); w.project.Checkpoint(); c.geometry=g; triangle=count; error.clear();
                    } catch(const std::exception& e) { error=e.what(); }
                }
                ImGui::SameLine(); ImGui::BeginDisabled(count<=1);
                if(ImGui::Button("Remove triangle")) {
                    auto g=std::make_shared<editor::CollisionGeometry>(*c.geometry);
                    g->indices.erase(g->indices.begin()+triangle*3,g->indices.begin()+triangle*3+3);
                    if(!g->triangleMaterials.empty()) g->triangleMaterials.erase(g->triangleMaterials.begin()+triangle);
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
        if(ImGui::Button("Export collision GLB") && c.geometry) {
            auto path=SaveDialog(L"collision.glb",L"glTF binary (*.glb)\0*.glb\0",L"glb");
            if(!path.empty()) try {
                if(std::filesystem::exists(path)) throw std::runtime_error("Choose a new GLB file");
                editor::ModelAsset a; a.id="collision"; a.name=c.name; a.source="project collision";
                editor::AssetPart p; p.material="collision_"+std::to_string(c.material);
                for(auto v:c.geometry->vertices) {editor::AssetVertex q; q.position=v; p.vertices.push_back(q);}
                p.indices=c.geometry->indices;
                for(size_t j=0;j+2<p.indices.size();j+=3) {
                    auto& a0=p.vertices[p.indices[j]]; auto& b=p.vertices[p.indices[j+1]]; auto& d=p.vertices[p.indices[j+2]];
                    editor::Vec u{},v{}; for(int k=0;k<3;++k) {u[k]=b.position[k]-a0.position[k]; v[k]=d.position[k]-a0.position[k];}
                    editor::Vec n=editor::Unit({u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]});
                    for(auto idx:{p.indices[j],p.indices[j+1],p.indices[j+2]}) p.vertices[idx].normal=n;
                }
                a.parts.push_back(std::move(p)); editor::ExportGlb(a,path);
            } catch(const std::exception& e) { error=e.what(); }
        }
        if(ImGui::Button("Duplicate collision")) { auto copy=c; copy.name+=" copy"; w.project.Checkpoint(); w.project.collisions.push_back(copy); Selected()=(int)w.project.collisions.size()-1; }
        ImGui::SameLine();
        if(ImGui::Button("Remove collision")) { w.project.Checkpoint(); w.project.collisions.erase(w.project.collisions.begin()+n); Selected()=-1; }
    }
    w.collisionPicking=Mode()!=0;
}
}
