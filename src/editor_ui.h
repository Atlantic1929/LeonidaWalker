// World project controls. Included by rpf9_ui.cpp after its UI helpers.
#pragma once
namespace world_editor_ui {
constexpr float deg=57.2957795f;
inline void Decompose(const float* m,float* pos,float* rot,float* scale) {
    for(int a=0;a<3;a++) {
        pos[a]=m[a*4+3];
        scale[a]=sqrtf(m[a]*m[a]+m[4+a]*m[4+a]+m[8+a]*m[8+a]);
        if(scale[a]<1e-6f) scale[a]=1e-6f;
    }
    float r20=m[8]/scale[0];
    rot[1]=asinf(std::clamp(-r20,-1.0f,1.0f))*deg;
    rot[0]=atan2f(m[9]/scale[1],m[10]/scale[2])*deg;
    rot[2]=atan2f(m[4]/scale[0],m[0]/scale[0])*deg;
}
inline void Compose(float* m,const float* p,const float* r,const float* s) {
    float x=r[0]/deg,y=r[1]/deg,z=r[2]/deg;
    float a=cosf(x),b=sinf(x),c=cosf(y),d=sinf(y),e=cosf(z),f=sinf(z);
    float v[9]={e*c,e*d*b-f*a,e*d*a+f*b, f*c,f*d*b+e*a,f*d*a-e*b, -d,c*b,c*a};
    for(int i=0;i<3;i++) { for(int j=0;j<3;j++) m[i*4+j]=v[i*3+j]*s[j]; m[i*4+3]=p[i]; }
}
inline bool Selected(WorldView& w) {
    return w.editSelected>=0 && (w.ProjectIndex(w.editSelected)>=0 || (size_t)w.editSelected<w.entityCount());
}
inline void ResetSelection(WorldView& w) { w.editSelected=-1; w.hits.clear(); w.hitSel=-1; }
inline int& ModeValue() { static int value=0; return value; }
inline void Controls(WorldView& w) {
    static char path[512]="world.lwproj";
    static char search[96]="";
    int& mode=ModeValue();
    if(!ImGui::CollapsingHeader("World project editor",ImGuiTreeNodeFlags_DefaultOpen)) return;
    ImGui::SetNextItemWidth(300); ImGui::InputText("Project file",path,sizeof path);
    auto file=std::filesystem::u8path(path);
    bool valid=file.extension()==L".lwproj";
    ImGui::SameLine(); ImGui::BeginDisabled(!valid);
    if(ImGui::Button("Save project")) {
        // Only replace existing files that parse as our project format.
        bool ok=true;
        if(std::filesystem::exists(file)) {
            try { std::ifstream f(file,std::ios::binary); std::string t((std::istreambuf_iterator<char>(f)),{}); editor::Project::Parse(t); }
            catch(...) { ok=false; }
        }
        if(!ok) w.projectError="Destination is not a valid project file";
        else { w.projectError.clear(); w.project.Save(file,w.projectError); }
    }
    ImGui::SameLine(); if(ImGui::Button("Open project")) w.OpenProject(file);
    ImGui::EndDisabled();
    ImGui::SameLine(); if(ImGui::Button("New project")) { w.project.Checkpoint(); w.project.items.clear(); ResetSelection(w); }
    ImGui::BeginDisabled(w.project.undo.empty());
    if(ImGui::Button("Undo")) { w.project.Undo(); ResetSelection(w); } ImGui::EndDisabled();
    ImGui::SameLine(); ImGui::BeginDisabled(w.project.redo.empty());
    if(ImGui::Button("Redo")) { w.project.Redo(); ResetSelection(w); } ImGui::EndDisabled();
    if(!w.projectError.empty()) ImGui::TextColored(ImVec4(1,.45f,.3f,1),"%s",w.projectError.c_str());
    ImGui::TextUnformatted("Select an object in the viewport with a click.");
    if(Selected(w)) {
        auto e=w.Entity(w.editSelected);
        if(e.model>=0) ImGui::Text("Selected: %s",w.models()[e.model].path.c_str());
        if(ImGui::Button("Duplicate")) w.DuplicateItem(w.editSelected);
        ImGui::SameLine(); if(ImGui::Button("Hide")) { w.project.Checkpoint(); int p=w.EditItem(w.editSelected); if(p>=0) { w.project.items[p].hidden=true; ResetSelection(w); } }
        ImGui::SameLine(); if(ImGui::Button("Remove")) { w.project.Checkpoint(); int p=w.EditItem(w.editSelected); if(p>=0) { w.project.items[p].removed=true; ResetSelection(w); } }
        const char* modes[]={"Translate","Rotate","Scale"};
        ImGui::RadioButton(modes[0],&mode,0); ImGui::SameLine(); ImGui::RadioButton(modes[1],&mode,1); ImGui::SameLine(); ImGui::RadioButton(modes[2],&mode,2);
        float pos[3],rot[3],scale[3]; Decompose(e.m,pos,rot,scale);
        auto field=[&](const char* label,float* v,float speed,float lo,float hi) {
            bool changed=ImGui::DragFloat3(label,v,speed,lo,hi);
            if(ImGui::IsItemActivated()) { w.project.Checkpoint(); w.EditItem(w.editSelected); }
            if(changed) {
                int p=w.ProjectIndex(w.editSelected);
                if(p>=0) Compose(w.project.items[p].matrix.data(),pos,rot,scale);
            }
        };
        field("Position",pos,.1f,0,0); field("Rotation (degrees)",rot,.5f,0,0); field("Scale",scale,.01f,.001f,1000);
    }
    if(ImGui::TreeNode("Project entities")) {
        for(size_t p=0;p<w.project.items.size();p++) {
            auto& q=w.project.items[p]; ImGui::PushID((int)p);
            std::string label=q.path+(q.removed?" (removed)":q.hidden?" (hidden)":"")+(q.model<0?" (unresolved)":"");
            if(ImGui::Selectable(label.c_str(),w.editSelected==(int)(w.entityCount()+p)) && q.model>=0 && !q.removed && !q.hidden)
                w.editSelected=(int)(w.entityCount()+p);
            if(q.hidden || q.removed) { ImGui::SameLine(); if(ImGui::SmallButton("Restore")) { w.project.Checkpoint(); q.hidden=q.removed=false; } }
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    if(ImGui::TreeNode("Add from model catalog")) {
        ImGui::InputText("Filter",search,sizeof search);
        if(ImGui::BeginChild("catalog",ImVec2(0,110),ImGuiChildFlags_Borders)) {
            for(size_t i=0;i<w.models().size();i++) {
                auto& m=w.models()[i]; if(m.path.find(search)==std::string::npos) continue;
                ImGui::PushID((int)i);
                if(ImGui::Selectable(m.path.c_str())) {
                    editor::Item q; q.model=(int)i; q.path=m.path;
                    q.matrix={1,0,0,w.cam[0]+cosf(w.pitch)*cosf(w.yaw)*10,0,1,0,w.cam[1]+cosf(w.pitch)*sinf(w.yaw)*10,0,0,1,w.cam[2]+sinf(w.pitch)*10};
                    w.project.Checkpoint(); w.project.items.push_back(q);
                    w.editSelected=(int)(w.entityCount()+w.project.items.size()-1); w.hits.clear(); w.hitSel=-1;
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild(); ImGui::TreePop();
    }
}
inline void Gizmo(WorldView& w,ImVec2 origin,ImVec2 size) {
    static int mode=0; // synchronized by shared radio state below
    static int axis=-1;
    static float start[12], direction[2], startMouse[2], units=1;
    static int dragEntity=-1;
    if(!Selected(w)) { axis=-1; w.editorDragging=false; return; }
    // Mode buttons use the shared ImGui radio value.
    mode=ModeValue();
    auto e=w.Entity(w.editSelected);
    float f[3]={cosf(w.pitch)*cosf(w.yaw),cosf(w.pitch)*sinf(w.yaw),sinf(w.pitch)};
    float r[3]={sinf(w.yaw),-cosf(w.yaw),0},u[3]={-sinf(w.pitch)*cosf(w.yaw),-sinf(w.pitch)*sinf(w.yaw),cosf(w.pitch)};
    auto project=[&](const float* p,ImVec2& out) {
        float d=0,x=0,y=0;
        for(int a=0;a<3;a++) { float t=p[a]-w.cam[a]; d+=t*f[a]; x+=t*r[a]; y+=t*u[a]; }
        if(d<.4f) return false;
        float k=size.y/(2*tanf(.5f)*d);
        out=ImVec2(origin.x+size.x/2+x*k,origin.y+size.y/2-y*k); return true;
    };
    float p[3]={e.px(),e.py(),e.pz()}; ImVec2 center;
    if(!project(p,center)) { axis=-1; return; }
    float d=0; for(int a=0;a<3;a++) d+=(p[a]-w.cam[a])*f[a];
    float length=std::max(.05f,d*2*tanf(.5f)*75/size.y);
    ImDrawList* dl=ImGui::GetWindowDrawList();
    dl->PushClipRect(origin,ImVec2(origin.x+size.x,origin.y+size.y),true);
    const ImU32 colors[3]={IM_COL32(245,78,75,255),IM_COL32(80,225,100,255),IM_COL32(80,150,255,255)};
    float best=9; int hover=-1; ImVec2 ends[3];
    auto mouse=ImGui::GetIO().MousePos;
    for(int a=0;a<3;a++) {
        float q[3]={p[0],p[1],p[2]}; q[a]+=length;
        if(!project(q,ends[a])) { ends[a]=center; continue; }
        float vx=ends[a].x-center.x,vy=ends[a].y-center.y,n=vx*vx+vy*vy;
        float t=n>1 ? std::clamp(((mouse.x-center.x)*vx+(mouse.y-center.y)*vy)/n,.2f,1.f):0;
        float dist=hypotf(mouse.x-center.x-t*vx,mouse.y-center.y-t*vy);
        if(dist<best) { best=dist; hover=a; }
        dl->AddLine(center,ends[a],colors[a],3);
        if(mode==2) dl->AddRectFilled(ImVec2(ends[a].x-4,ends[a].y-4),ImVec2(ends[a].x+4,ends[a].y+4),colors[a]);
        else dl->AddCircleFilled(ends[a],mode==1?5.0f:4.0f,colors[a]);
    }
    dl->PopClipRect();
    if(axis<0 && hover>=0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && mouse.x>=origin.x && mouse.y>=origin.y && mouse.x<origin.x+size.x && mouse.y<origin.y+size.y) {
        w.project.Checkpoint(); int pidx=w.EditItem(w.editSelected);
        if(pidx>=0) {
            axis=hover; dragEntity=w.editSelected;
            memcpy(start,w.project.items[pidx].matrix.data(),48);
            float vx=ends[axis].x-center.x,vy=ends[axis].y-center.y,n=hypotf(vx,vy);
            if(n<1) { axis=-1; return; }
            direction[0]=vx/n; direction[1]=vy/n; units=length/n;
            startMouse[0]=mouse.x; startMouse[1]=mouse.y; w.editorDragging=true;
        }
    }
    if(axis>=0) {
        int idx=w.ProjectIndex(dragEntity);
        if(idx<0 || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) { axis=-1; w.editorDragging=false; return; }
        float delta=(mouse.x-startMouse[0])*direction[0]+(mouse.y-startMouse[1])*direction[1];
        auto& m=w.project.items[idx].matrix; memcpy(m.data(),start,48);
        if(mode==0) m[axis*4+3]+=delta*units;
        else {
            float pos[3],rot[3],sc[3]; Decompose(start,pos,rot,sc);
            if(mode==1) rot[axis]+=delta*.7f;
            else sc[axis]=std::clamp(sc[axis]*expf(delta*.01f),.001f,1000.f);
            Compose(m.data(),pos,rot,sc);
        }
    }
}
}
