#pragma once
namespace collision_ui {
inline void Draw(WorldView& w,ImVec2 origin,ImVec2 size) {
    if(!Mode()) return;
    auto* dl=ImGui::GetWindowDrawList();
    ImVec2 end(origin.x+size.x,origin.y+size.y);
    dl->PushClipRect(origin,end,true);
    if(Mode()==2) dl->AddRectFilled(origin,end,IM_COL32(20,24,31,255));
    float f[3]={cosf(w.pitch)*cosf(w.yaw),cosf(w.pitch)*sinf(w.yaw),sinf(w.pitch)};
    float r[3]={sinf(w.yaw),-cosf(w.yaw),0},u[3]={-sinf(w.pitch)*cosf(w.yaw),-sinf(w.pitch)*sinf(w.yaw),cosf(w.pitch)};
    auto project=[&](editor::Vec p,ImVec2& out) {
        float d=0,x=0,y=0;
        for(int a=0;a<3;a++) { float t=p[a]-w.cam[a]; d+=t*f[a]; x+=t*r[a]; y+=t*u[a]; }
        if(d<.4f) return false;
        float k=size.y/(2*tanf(.5f)*d);
        out={origin.x+size.x*.5f+x*k,origin.y+size.y*.5f-y*k}; return true;
    };
    ImVec2 mouse=ImGui::GetIO().MousePos;
    bool click=ImGui::IsMouseReleased(ImGuiMouseButton_Left) && ImGui::GetIO().MouseDragMaxDistanceSqr[0]<16 &&
        ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
        mouse.x>=origin.x && mouse.y>=origin.y && mouse.x<end.x && mouse.y<end.y;
    editor::Vec ray{};
    if(click) {
        float x=(mouse.x-origin.x-size.x*.5f)*2/size.y*tanf(.5f);
        float y=-(mouse.y-origin.y-size.y*.5f)*2/size.y*tanf(.5f);
        for(int a=0;a<3;a++) ray[a]=f[a]+r[a]*x+u[a]*y;
        ray=editor::Unit(ray);
    }
    float best=1e30f; int hit=-1; size_t budget=30000;
    for(size_t i=0;i<w.project.collisions.size();i++) {
        const auto& c=w.project.collisions[i];
        if(c.hidden || !c.geometry) continue;
        if(c.owner>=0 && ((size_t)c.owner>=w.project.items.size() || w.project.items[c.owner].hidden || w.project.items[c.owner].removed)) continue;
        auto m=World(w,c); const auto& g=*c.geometry;
        if(click) {
            editor::Matrix inv;
            if(editor::Inverse(m,inv)) {
                editor::Vec o=editor::TransformPoint(inv,{w.cam[0],w.cam[1],w.cam[2]}),d{};
                for(int a=0;a<3;a++) d[a]=inv[a*4]*ray[0]+inv[a*4+1]*ray[1]+inv[a*4+2]*ray[2];
                if(editor::CollisionRayBox(o,d,g.lo,g.hi)) for(size_t j=0;j<g.indices.size();j+=3) {
                    float t; if(editor::CollisionRay(o,d,g.vertices[g.indices[j]],g.vertices[g.indices[j+1]],g.vertices[g.indices[j+2]],t) && t<best) { best=t; hit=(int)i; }
                }
            }
        }
        if(!budget) continue;
        // Conservative sphere rejection keeps distant project meshes inexpensive.
        auto center=editor::Position(m); float dist=0;
        for(int a=0;a<3;a++) dist+=(center[a]-w.cam[a]) * f[a];
        if(dist< -1000 || dist>10000) continue;
        ImU32 col=(int)i==Selected()?IM_COL32(255,210,65,255):IM_COL32(60,220,240,210);
        for(size_t j=0;j<g.indices.size() && budget;j+=3,--budget) {
            ImVec2 p[3]; bool ok=true;
            for(int a=0;a<3;a++) ok=project(editor::TransformPoint(m,g.vertices[g.indices[j+a]]),p[a]) && ok;
            if(ok) { dl->AddLine(p[0],p[1],col,1); dl->AddLine(p[1],p[2],col,1); dl->AddLine(p[2],p[0],col,1); }
        }
    }
    if(click) Selected()=hit;
    int n=Selected();
    if(n>=0 && (size_t)n<w.project.collisions.size()) {
        const auto& c=w.project.collisions[n];
        if(c.geometry) {
            auto lo=c.geometry->lo,hi=c.geometry->hi;
            {
                auto m=World(w,c); ImVec2 p[8]; bool ok[8];
                for(int i=0;i<8;i++) ok[i]=project(editor::TransformPoint(m,{i&1?hi[0]:lo[0],i&2?hi[1]:lo[1],i&4?hi[2]:lo[2]}),p[i]);
                for(int i=0;i<8;i++) for(int a=0;a<3;a++) if(!(i&(1<<a)) && ok[i] && ok[i|(1<<a)]) dl->AddLine(p[i],p[i|(1<<a)],IM_COL32(255,210,65,255),2);
            }
        }
    }
    dl->PopClipRect();
}
}
