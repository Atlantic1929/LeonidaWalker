#pragma once
namespace interior_viewport_ui {
inline editor::Vec Cross(editor::Vec a,editor::Vec b) {
    return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
}
inline editor::Vec Sub(editor::Vec a,editor::Vec b) {
    for(int i=0;i<3;++i) a[i]-=b[i]; return a;
}
inline void Draw(WorldView& w,ImVec2 o,ImVec2 size) {
    struct Drag { int handle=-1,axis=0; ImVec2 mouse{},direction{}; float initial=0;
        editor::Vec vertex{},u{},v{},normal{}; };
    static Drag drag;
    if(!w.interiorTool) {if(drag.handle>=0) w.editorDragging=false; drag.handle=-1; return;}
    auto it=std::find_if(w.project.interiors.begin(),w.project.interiors.end(),[&](const auto& a){return a.id==w.toolInterior;});
    if(it==w.project.interiors.end()) {w.interiorTool=0; drag.handle=-1; w.editorDragging=false; return;}
    auto& a=*it;
    auto room=std::find_if(a.rooms.begin(),a.rooms.end(),[&](const auto& r){return r.id==w.toolRoom;});
    auto portal=std::find_if(a.portals.begin(),a.portals.end(),[&](const auto& p){return p.id==w.toolPortal;});
    auto mouse=ImGui::GetIO().MousePos;
    editor::Vec forward={cosf(w.pitch)*cosf(w.yaw),cosf(w.pitch)*sinf(w.yaw),sinf(w.pitch)};
    editor::Vec right={sinf(w.yaw),-cosf(w.yaw),0}, up={-sinf(w.pitch)*cosf(w.yaw),-sinf(w.pitch)*sinf(w.yaw),cosf(w.pitch)};
    auto project=[&](editor::Vec p,ImVec2& s) {
        editor::Vec d=Sub(p,{w.cam[0],w.cam[1],w.cam[2]});
        float depth=editor::Dot(d,forward); if(depth<.4f) return false;
        float k=size.y/(2*tanf(.5f)*depth);
        s={o.x+size.x/2+editor::Dot(d,right)*k,o.y+size.y/2-editor::Dot(d,up)*k}; return true;
    };
    auto plane=[&](ImVec2 m,editor::Vec point,editor::Vec normal,editor::Vec& result) {
        float k=2*tanf(.5f)/size.y;
        float x=(m.x-o.x-size.x/2)*k,y=-(m.y-o.y-size.y/2)*k;
        editor::Vec ray{},cam={w.cam[0],w.cam[1],w.cam[2]};
        for(int i=0;i<3;++i) ray[i]=forward[i]+right[i]*x+up[i]*y;
        float den=editor::Dot(ray,normal);
        if(fabsf(den)<1e-6f) return false;
        float t=editor::Dot(Sub(point,cam),normal)/den;
        if(t<=0) return false;
        for(int i=0;i<3;++i) result[i]=cam[i]+ray[i]*t; return true;
    };
    auto* dl=ImGui::GetWindowDrawList();
    dl->PushClipRect(o,{o.x+size.x,o.y+size.y},true);
    bool inside=mouse.x>=o.x && mouse.y>=o.y && mouse.x<o.x+size.x && mouse.y<o.y+size.y
        && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    int hover=-1; float nearest=12;
    ImVec2 points[6]{}; bool visible[6]{};
    editor::Matrix frame=a.world;
    int count=0;
    if(w.interiorTool==1 && room!=a.rooms.end()) {
        frame=editor::RoomWorld(a,*room); count=6;
        for(int i=0;i<count;++i) {
            editor::Vec v{}; v[i/2]=room->half[i/2]*(i%2?1.f:-1.f);
            visible[i]=project(editor::TransformPoint(frame,v),points[i]);
        }
    } else if(w.interiorTool==2 && portal!=a.portals.end()) {
        count=4;
        for(int i=0;i<count;++i) visible[i]=project(editor::TransformPoint(frame,portal->vertices[i]),points[i]);
    }
    for(int i=0;i<count;++i) if(visible[i]) {
        float d=hypotf(points[i].x-mouse.x,points[i].y-mouse.y);
        if(d<nearest) {nearest=d; hover=i;}
        dl->AddCircleFilled(points[i],i==drag.handle?7.f:5.f,i==drag.handle?IM_COL32(255,210,60,255):IM_COL32(80,220,255,255));
    }
    if(w.interiorTool==3 && inside && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && a.rooms.size()>=2) {
        editor::Matrix inv;
        auto point=editor::Position(a.world);
        editor::Vec normal={0,0,1},hit;
        // Interior local Z plane, transformed using the inverse transpose.
        if(editor::Inverse(a.world,inv)) {
            normal=editor::Unit({inv[8],inv[9],inv[10]});
            if(plane(mouse,point,normal,hit)) {
                auto local=editor::TransformPoint(inv,hit);
                if(w.interiorSnap>0) for(float& x:local) x=editor::Snap(x,w.interiorSnap);
                editor::Portal p;
                p.id="portal-"+std::to_string(GetTickCount64());
                while(std::any_of(a.portals.begin(),a.portals.end(),[&](const auto& q){return q.id==p.id;})) p.id+="x";
                p.front=a.rooms[0].id; p.back=a.rooms[1].id;
                for(auto& v:p.vertices) for(int j=0;j<3;++j) v[j]+=local[j];
                w.project.Checkpoint(); a.portals.push_back(p); w.toolPortal=p.id; w.interiorTool=2;
                interior_ui::Open(a.id);
            }
        }
    }
    if(drag.handle<0 && hover>=0 && inside && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        Drag d; d.handle=hover; d.mouse=mouse;
        if(w.interiorTool==1) {
            d.axis=hover/2; d.initial=room->half[d.axis];
            editor::Vec v{}; v[d.axis]=hover%2?1.f:-1.f;
            auto p=editor::TransformPoint(frame,{}), q=editor::TransformPoint(frame,v);
            ImVec2 s,t;
            if(!project(p,s) || !project(q,t)) {dl->PopClipRect(); return;}
            d.direction={t.x-s.x,t.y-s.y};
            if(d.direction.x*d.direction.x+d.direction.y*d.direction.y<1) {dl->PopClipRect(); return;}
        } else {
            d.vertex=portal->vertices[hover];
            d.u=editor::Unit(Sub(portal->vertices[1],portal->vertices[0]));
            d.normal=editor::Unit(Cross(d.u,Sub(portal->vertices[3],portal->vertices[0])));
            d.v=editor::Unit(Cross(d.normal,d.u));
            if(editor::Dot(d.normal,d.normal)<.5f) {dl->PopClipRect(); return;}
        }
        drag=d; w.project.Checkpoint(); w.editorDragging=true;
    }
    if(drag.handle>=0) {
        if(w.interiorTool==1 && room!=a.rooms.end()) {
            float n=drag.direction.x*drag.direction.x+drag.direction.y*drag.direction.y;
            float delta=((mouse.x-drag.mouse.x)*drag.direction.x+(mouse.y-drag.mouse.y)*drag.direction.y)/n;
            float h=drag.initial+delta;
            room->half[drag.axis]=std::max(.001f,editor::Snap(h,w.interiorSnap)); w.project.Touch();
        } else if(w.interiorTool==2 && portal!=a.portals.end()) {
            editor::Matrix inv;
            if(editor::Inverse(a.world,inv)) {
                editor::Vec hit;
                auto world=editor::TransformPoint(a.world,drag.vertex);
                auto normal=editor::Unit({inv[0]*drag.normal[0]+inv[4]*drag.normal[1]+inv[8]*drag.normal[2],
                    inv[1]*drag.normal[0]+inv[5]*drag.normal[1]+inv[9]*drag.normal[2],
                    inv[2]*drag.normal[0]+inv[6]*drag.normal[1]+inv[10]*drag.normal[2]});
                if(plane(mouse,world,normal,hit)) {
                    auto delta=Sub(editor::TransformPoint(inv,hit),drag.vertex);
                    float u=editor::Snap(editor::Dot(delta,drag.u),w.interiorSnap);
                    float v=editor::Snap(editor::Dot(delta,drag.v),w.interiorSnap);
                    for(int j=0;j<3;++j) portal->vertices[drag.handle][j]=drag.vertex[j]+u*drag.u[j]+v*drag.v[j];
                    w.project.Touch();
                }
            }
        }
        // Apply the final pointer position even when a short drag releases
        // between frames. Otherwise the last movement can be lost.
        if(!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            drag.handle=-1; w.editorDragging=false; interior_ui::Open(a.id);
        }
    }
    dl->PopClipRect();
}
}
