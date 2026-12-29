// World project controls. Included by rpf9_ui.cpp.
#pragma once
namespace world_editor_ui {
constexpr float deg=57.2957795f;
inline int& Mode() { static int m=0; return m; }
inline bool& Local() { static bool v=false; return v; }
inline bool& LinkLod() { static bool v=false; return v; }
inline bool& Grid() { static bool v=false; return v; }
inline float& GridStep() { static float v=1; return v; }
inline void Decompose(const float* m,float* pos,float* rot,float* scale) {
    for(int a=0;a<3;a++) {
        pos[a]=m[a*4+3]; scale[a]=sqrtf(m[a]*m[a]+m[4+a]*m[4+a]+m[8+a]*m[8+a]);
        scale[a]=std::max(scale[a],1e-6f);
    }
    rot[1]=asinf(std::clamp(-m[8]/scale[0],-1.f,1.f))*deg;
    rot[0]=atan2f(m[9]/scale[1],m[10]/scale[2])*deg;
    rot[2]=atan2f(m[4]/scale[0],m[0]/scale[0])*deg;
}
inline void Compose(float* m,const float* p,const float* r,const float* s) {
    float x=r[0]/deg,y=r[1]/deg,z=r[2]/deg;
    float a=cosf(x),b=sinf(x),c=cosf(y),d=sinf(y),e=cosf(z),f=sinf(z);
    float v[9]={e*c,e*d*b-f*a,e*d*a+f*b, f*c,f*d*b+e*a,f*d*a-e*b, -d,c*b,c*a};
    for(int i=0;i<3;i++) { for(int j=0;j<3;j++) m[i*4+j]=v[i*3+j]*s[j]; m[i*4+3]=p[i]; }
}
inline editor::Matrix MatrixOf(const WorldEntity& e) { editor::Matrix m; memcpy(m.data(),e.m,48); return m; }
inline editor::Vec Pivot(WorldView& w) {
    editor::Vec p{}; if(w.editSelection.empty()) return p;
    for(int id:w.editSelection) { auto e=w.Entity(id); for(int a=0;a<3;a++) p[a]+=e.m[a*4+3]; }
    for(float& v:p) v/=(float)w.editSelection.size(); return p;
}
inline void Tick(WorldView& w) {
    if(w.groundReady && w.editSelected>=0) {
        w.groundReady=false; auto e=w.Entity(w.editSelected); float dz=w.groundZ-e.pz();
        auto entries=w.BeginTransform(LinkLod()); w.ApplyTransform(entries,editor::Delta({}, {0,0,1},dz,0));
    }
}
inline void Controls(WorldView& w) {
    static char path[512]="world.lwproj",search[96]="";
    static std::vector<WorldView::TransformEntry> fieldEntries;
    static editor::Matrix fieldStart{};
    if(!ImGui::CollapsingHeader("World project editor",ImGuiTreeNodeFlags_DefaultOpen)) return;
    ImGui::SetNextItemWidth(300); ImGui::InputText("Project file",path,sizeof path);
    auto file=std::filesystem::u8path(path); bool valid=file.extension()==L".lwproj";
    ImGui::SameLine(); ImGui::BeginDisabled(!valid);
    if(ImGui::Button("Save project")) {
        std::error_code ec; bool exists=std::filesystem::exists(file,ec),ok=!ec;
        if(exists) { try { std::ifstream f(file,std::ios::binary); std::string t((std::istreambuf_iterator<char>(f)),{}); editor::Project::Parse(t); } catch(...) { ok=false; } }
        if(!ok) w.projectError="Destination is not a valid project file";
        else { w.projectError.clear(); if(recovery_ui::ProjectRecovery::Backup(file,w.projectError)) w.project.Save(file,w.projectError); }
    }
    ImGui::SameLine(); if(ImGui::Button("Open project")) w.OpenProject(file);
    ImGui::EndDisabled();
    ImGui::SameLine(); if(ImGui::Button("New project")) { ++w.projectSession; w.project.Checkpoint(); w.project.items.clear(); w.project.collisions.clear(); w.project.assets.clear(); w.project.archetypes.clear(); w.project.interiors.clear(); w.project.maps.clear(); w.isolatedInterior.clear(); w.isolatedRoom.clear(); w.previewInteriorLight=false; w.ClearSelection(); }
    ImGui::BeginDisabled(w.project.undo.empty());
    if(ImGui::Button("Undo")) { w.project.Undo(); w.ClearSelection(); } ImGui::EndDisabled();
    ImGui::SameLine(); ImGui::BeginDisabled(w.project.redo.empty());
    if(ImGui::Button("Redo")) { w.project.Redo(); w.ClearSelection(); } ImGui::EndDisabled();
    if(!w.projectError.empty()) ImGui::TextColored(ImVec4(1,.45f,.3f,1),"%s",w.projectError.c_str());
    if(ImGui::TreeNode("Recovery snapshots")) {
        auto& recovery=recovery_ui::Recovery();
        if(!recovery.error.empty()) ImGui::TextWrapped("%s",recovery.error.c_str());
        static std::vector<std::filesystem::path> candidates;
        if(ImGui::Button("Refresh snapshots")) candidates=recovery.Candidates();
        for(const auto& candidate:candidates) {
            auto label=candidate.filename().u8string();
            ImGui::PushID(label.c_str());
            if(ImGui::Button("Open snapshot")) w.OpenProject(candidate);
            ImGui::SameLine(); ImGui::TextUnformatted(label.c_str()); ImGui::PopID();
        }
        ImGui::TextDisabled("Snapshots every 60 seconds while the world is open.");
        ImGui::TreePop();
    }
    ImGui::TextUnformatted("Click to select. Ctrl+click toggles objects.");
    if(w.editSelected>=0) {
        auto e=w.Entity(w.editSelected);
        ImGui::Text("%zu selected | %s",w.editSelection.size(),e.model>=0 ? w.models()[e.model].path.c_str() : "Unknown");
        if(ImGui::Button("Duplicate")) {
            auto selected=w.editSelection; std::vector<int> copies;
            for(int id:selected) if(w.DuplicateItem(id)>=0) copies.push_back(w.editSelected);
            w.ClearSelection(); for(int id:copies) { w.editSelection.push_back(id); w.editSelected=id; }
        }
        auto visibility=[&](bool remove) {
            auto ids=w.editSelection; w.project.Checkpoint();
            for(int id:ids) if(int p=w.EditItem(id);p>=0) {
                if(remove) w.project.items[p].removed=true; else w.project.items[p].hidden=true;
            }
            w.ClearSelection();
        };
        ImGui::SameLine(); if(ImGui::Button("Hide")) visibility(false);
        ImGui::SameLine(); if(ImGui::Button("Remove")) visibility(true);
        ImGui::SameLine(); ImGui::BeginDisabled(w.editSelection.size()<2);
        if(ImGui::Button("Parent to active")) w.ParentSelection(); ImGui::EndDisabled();
        ImGui::SameLine(); if(ImGui::Button("Unparent")) {
            auto ids=w.editSelection; w.project.Checkpoint();
            for(int id:ids) if(int p=w.EditItem(id);p>=0) { w.project.items[p].parent=-1; w.project.items[p].lodChild=false; }
            w.ClearSelection();
        }
        ImGui::RadioButton("Translate",&Mode(),0); ImGui::SameLine(); ImGui::RadioButton("Rotate",&Mode(),1);
        ImGui::SameLine(); ImGui::RadioButton("Scale",&Mode(),2); ImGui::SameLine();
        ImGui::Checkbox("Local",&Local()); ImGui::SameLine(); ImGui::Checkbox("Link LOD family",&LinkLod());
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Transforms the full source LOD family, including siblings. This can affect many objects.");
        ImGui::Checkbox("Grid snap",&Grid()); ImGui::SameLine(); ImGui::SetNextItemWidth(95);
        ImGui::DragFloat("Grid step",&GridStep(),.1f,.01f,1000.f);
        ImGui::SameLine(); if(ImGui::Button("Snap to ground")) w.RequestGround();
        float pos[3],rot[3],scale[3]; Decompose(e.m,pos,rot,scale);
        auto field=[&](const char* label,float* v,float speed,float lo,float hi) {
            bool changed=ImGui::DragFloat3(label,v,speed,lo,hi);
            if(ImGui::IsItemActivated()) { fieldStart=MatrixOf(e); fieldEntries=w.BeginTransform(LinkLod()); }
            if(changed && !fieldEntries.empty()) {
                editor::Matrix target,inv; Compose(target.data(),pos,rot,scale);
                if(editor::Inverse(fieldStart,inv)) w.ApplyTransform(fieldEntries,editor::Multiply(target,inv));
            }
        };
        field("Position",pos,.1f,0,0); field("Rotation (degrees)",rot,.5f,0,0); field("Scale",scale,.01f,.001f,1000);
        if(ImGui::TreeNode("Associations")) {
            int p=w.ProjectIndex(w.editSelected);
            if(p<0) { if(ImGui::Button("Create project metadata")) { w.project.Checkpoint(); w.EditItem(w.editSelected); w.SelectEntity(w.editSelected); } }
            else {
                auto& q=w.project.items[p];
                auto assoc=[&](const char* label,std::string& value) {
                    char buf[512]; snprintf(buf,sizeof buf,"%s",value.c_str());
                    bool changed=ImGui::InputText(label,buf,sizeof buf);
                    if(ImGui::IsItemActivated()) w.project.Checkpoint();
                    if(changed) { value=buf; w.project.Touch(); }
                };
                assoc("Interior reference",q.interior); assoc("Collision reference",q.collision);
                ImGui::Text("Parent project slot: %d",q.parent);
            }
            ImGui::TreePop();
        }
    }
    if(ImGui::TreeNode("Project entities")) {
        static bool toggleList=false;
        ImGui::Checkbox("Toggle list selection",&toggleList);
        ImGui::BeginChild("project-list",ImVec2(0,160),ImGuiChildFlags_Borders);
        ImGuiListClipper clipper; clipper.Begin((int)w.project.items.size());
        while(clipper.Step()) for(int p=clipper.DisplayStart;p<clipper.DisplayEnd;p++) {
            auto& q=w.project.items[p]; ImGui::PushID((int)p);
            std::string label=q.path+(q.removed?" (removed)":q.hidden?" (hidden)":"")+(q.model<0?" (unresolved)":"");
            int id=(int)(w.entityCount()+p);
            if(ImGui::Selectable(label.c_str(),std::find(w.editSelection.begin(),w.editSelection.end(),id)!=w.editSelection.end(),ImGuiSelectableFlags_AllowOverlap) && q.model>=0 && !q.removed && !q.hidden)
                w.SelectEntity(id,toggleList || ImGui::GetIO().KeyCtrl);
            if(q.hidden || q.removed) { ImGui::SameLine(); if(ImGui::SmallButton("Restore")) { w.project.Checkpoint(); q.hidden=q.removed=false; } }
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::TreePop();
    }
    if(ImGui::TreeNode("Add from model catalog")) {
        ImGui::InputText("Filter",search,sizeof search);
        if(ImGui::BeginChild("catalog",ImVec2(0,110),ImGuiChildFlags_Borders)) {
            static std::string lastSearch;
            static size_t lastCount=SIZE_MAX;
            static std::vector<size_t> matches;
            if(lastSearch!=search || lastCount!=w.models().size()) {
                lastSearch=search; lastCount=w.models().size(); matches.clear();
                for(size_t i=0;i<lastCount;i++) if(w.models()[i].path.find(search)!=std::string::npos) matches.push_back(i);
            }
            ImGuiListClipper catalogClipper; catalogClipper.Begin((int)matches.size());
            while(catalogClipper.Step()) for(int row=catalogClipper.DisplayStart;row<catalogClipper.DisplayEnd;row++) {
                size_t i=matches[row]; auto& m=w.models()[i];
                ImGui::PushID((int)i);
                if(ImGui::Selectable(m.path.c_str())) {
                    editor::Item q; q.model=(int)i; q.path=m.path; q.matrix=editor::Identity();
                    q.matrix[3]=w.cam[0]+cosf(w.pitch)*cosf(w.yaw)*10; q.matrix[7]=w.cam[1]+cosf(w.pitch)*sinf(w.yaw)*10; q.matrix[11]=w.cam[2]+sinf(w.pitch)*10;
                    w.project.Checkpoint(); w.project.items.push_back(q);
                    w.SelectEntity((int)(w.entityCount()+w.project.items.size()-1));
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild(); ImGui::TreePop();
    }
}
inline editor::Vec Cross(editor::Vec a,editor::Vec b) { return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]}; }
inline void Gizmo(WorldView& w,ImVec2 origin,ImVec2 size,int collision=-1,const editor::Vec* anchor=nullptr) {
    struct Drag { int axis=-1,mode=0; editor::Vec pivot{},dir{},radial{}; ImVec2 mouse{},screenDir{};
        float units=1; int collision=-1; editor::Matrix start=editor::Identity(), inverseOwner=editor::Identity(); std::vector<WorldView::TransformEntry> entries; };
    static Drag drag;
    bool collisionValid=collision>=0 && (size_t)collision<w.project.collisions.size();
    if(!collisionValid && (collision>=0 || w.editSelected<0 || w.editSelection.empty())) { drag.axis=-1; w.editorDragging=false; return; }
    editor::Matrix mat; editor::Vec pivot;
    if(collisionValid) {
        const auto& c=w.project.collisions[collision];
        mat=c.transform;
        if(c.owner>=0 && (size_t)c.owner<w.project.items.size()) mat=editor::Multiply(w.project.items[c.owner].matrix,mat);
        pivot=editor::Position(mat);
        if(anchor) pivot=editor::TransformPoint(mat,*anchor);
        else if(c.geometry) { editor::Vec mid{}; for(int a=0;a<3;a++) mid[a]=(c.geometry->lo[a]+c.geometry->hi[a])*.5f; pivot=editor::TransformPoint(mat,mid); }
    } else { auto e=w.Entity(w.editSelected); mat=MatrixOf(e); pivot=Pivot(w); }
    if(drag.axis>=0 && drag.collision!=collision) { drag.axis=-1; w.editorDragging=false; }
    if(drag.axis>=0) pivot=drag.pivot;
    editor::Matrix basis=Local() ? editor::Basis(mat) : editor::Identity();
    float f[3]={cosf(w.pitch)*cosf(w.yaw),cosf(w.pitch)*sinf(w.yaw),sinf(w.pitch)};
    float r[3]={sinf(w.yaw),-cosf(w.yaw),0},u[3]={-sinf(w.pitch)*cosf(w.yaw),-sinf(w.pitch)*sinf(w.yaw),cosf(w.pitch)};
    auto project=[&](editor::Vec p,ImVec2& out) {
        float d=0,x=0,y=0; for(int a=0;a<3;a++) { float t=p[a]-w.cam[a]; d+=t*f[a]; x+=t*r[a]; y+=t*u[a]; }
        if(d<.4f) return false;
        float k=size.y/(2*tanf(.5f)*d); out=ImVec2(origin.x+size.x/2+x*k,origin.y+size.y/2-y*k); return true;
    };
    auto rayPlane=[&](ImVec2 mouse,editor::Vec axis,editor::Vec& radial) {
        float ty=tanf(.5f),x=((mouse.x-origin.x-size.x/2)*2/size.y)*ty,y=(-(mouse.y-origin.y-size.y/2)*2/size.y)*ty;
        editor::Vec ray{},to{}; for(int a=0;a<3;a++) { ray[a]=f[a]+r[a]*x+u[a]*y; to[a]=pivot[a]-w.cam[a]; }
        float den=editor::Dot(ray,axis); if(fabsf(den)<1e-4f) return false;
        float t=editor::Dot(to,axis)/den; if(t<=0) return false;
        for(int a=0;a<3;a++) radial[a]=w.cam[a]+ray[a]*t-pivot[a];
        radial=editor::Unit(radial); return editor::Dot(radial,radial)>.5f;
    };
    ImVec2 center; if(!project(pivot,center)) { drag.axis=-1; w.editorDragging=false; return; }
    float depth=0; for(int a=0;a<3;a++) depth+=(pivot[a]-w.cam[a])*f[a];
    float length=std::max(.05f,depth*2*tanf(.5f)*80/size.y);
    auto mouse=ImGui::GetIO().MousePos;
    const ImU32 colors[3]={IM_COL32(245,78,75,255),IM_COL32(80,225,100,255),IM_COL32(80,150,255,255)};
    ImDrawList* dl=ImGui::GetWindowDrawList(); dl->PushClipRect(origin,ImVec2(origin.x+size.x,origin.y+size.y),true);
    float best=9; int hover=-1; ImVec2 ends[3]{};
    auto segment=[&](ImVec2 a,ImVec2 b,int axis) {
        float vx=b.x-a.x,vy=b.y-a.y,n=vx*vx+vy*vy;
        float t=n>1 ? std::clamp(((mouse.x-a.x)*vx+(mouse.y-a.y)*vy)/n,0.f,1.f) : 0;
        float dist=hypotf(mouse.x-a.x-t*vx,mouse.y-a.y-t*vy);
        if(dist<best) { best=dist; hover=axis; }
        dl->AddLine(a,b,colors[axis],2.5f);
    };
    for(int axis=0;axis<3;axis++) {
        editor::Vec dir={basis[axis],basis[4+axis],basis[8+axis]};
        if(Mode()==1) {
            editor::Vec b={basis[(axis+1)%3],basis[4+(axis+1)%3],basis[8+(axis+1)%3]};
            editor::Vec c=Cross(dir,b); ImVec2 prev{}; bool have=false;
            for(int k=0;k<=64;k++) {
                float t=k*6.2831853f/64; editor::Vec v{};
                for(int a=0;a<3;a++) v[a]=pivot[a]+length*(b[a]*cosf(t)+c[a]*sinf(t));
                ImVec2 next; bool ok=project(v,next);
                if(ok && have) segment(prev,next,axis); prev=next; have=ok;
            }
        } else {
            editor::Vec q=pivot; for(int a=0;a<3;a++) q[a]+=dir[a]*length;
            if(!project(q,ends[axis])) continue;
            segment(center,ends[axis],axis);
            if(Mode()==2) dl->AddRectFilled(ImVec2(ends[axis].x-5,ends[axis].y-5),ImVec2(ends[axis].x+5,ends[axis].y+5),colors[axis]);
            else dl->AddCircleFilled(ends[axis],4,colors[axis]);
        }
    }
    dl->PopClipRect();
    bool inside=mouse.x>=origin.x && mouse.y>=origin.y && mouse.x<origin.x+size.x && mouse.y<origin.y+size.y;
    if(drag.axis<0 && hover>=0 && inside && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        drag=Drag{}; drag.axis=hover; drag.mode=Mode(); drag.pivot=pivot; drag.mouse=mouse;
        drag.dir={basis[hover],basis[4+hover],basis[8+hover]};
        if(drag.mode==1) {
            if(!rayPlane(mouse,drag.dir,drag.radial)) { drag.axis=-1; return; }
        } else {
            float x=ends[hover].x-center.x,y=ends[hover].y-center.y,n=hypotf(x,y);
            if(n<1) { drag.axis=-1; return; }
            drag.screenDir=ImVec2(x/n,y/n); drag.units=length/n;
        }
        drag.collision=collision;
        if(collisionValid) {
            const auto& c=w.project.collisions[collision];
            drag.start=mat; drag.inverseOwner=editor::Identity();
            if(c.owner>=0 && (size_t)c.owner<w.project.items.size() && !editor::Inverse(w.project.items[c.owner].matrix,drag.inverseOwner)) { drag.axis=-1; return; }
            w.project.Checkpoint(); w.editorDragging=true;
        } else { drag.entries=w.BeginTransform(LinkLod()); w.editorDragging=!drag.entries.empty(); }
        if(!w.editorDragging) drag.axis=-1;
    }
    if(drag.axis>=0) {
        bool released=!ImGui::IsMouseDown(ImGuiMouseButton_Left);
        float amount=0;
        if(drag.mode==1) {
            editor::Vec radial;
            if(!rayPlane(mouse,drag.dir,radial)) { if(released) { drag.axis=-1; w.editorDragging=false; } return; }
            amount=atan2f(editor::Dot(drag.dir,Cross(drag.radial,radial)),editor::Dot(drag.radial,radial));
            if(Grid()) amount=editor::Snap(amount,15/deg);
        } else {
            float px=(mouse.x-drag.mouse.x)*drag.screenDir.x+(mouse.y-drag.mouse.y)*drag.screenDir.y;
            if(drag.mode==0) { amount=px*drag.units; if(Grid()) amount=editor::Snap(amount,GridStep()); }
            else { amount=expf(std::clamp(px*.01f,-6.f,6.f)); if(Grid()) amount=std::max(.001f,editor::Snap(amount,.1f)); }
        }
        auto delta=editor::Delta(drag.pivot,drag.dir,amount,drag.mode);
        if(collisionValid) w.project.collisions[collision].transform=editor::Multiply(drag.inverseOwner,editor::Multiply(delta,drag.start));
        else w.ApplyTransform(drag.entries,delta);
        if(released) { drag.axis=-1; w.editorDragging=false; }
    }
}
}
