#pragma once
namespace collision_ui {
inline void Draw(WorldView& w,ImVec2 origin,ImVec2 size) {
    if(!Mode()) return;
    auto* dl=ImGui::GetWindowDrawList(); ImVec2 end(origin.x+size.x,origin.y+size.y);
    float f[3]={cosf(w.pitch)*cosf(w.yaw),cosf(w.pitch)*sinf(w.yaw),sinf(w.pitch)};
    float r[3]={sinf(w.yaw),-cosf(w.yaw),0},u[3]={-sinf(w.pitch)*cosf(w.yaw),-sinf(w.pitch)*sinf(w.yaw),cosf(w.pitch)};
    auto project=[&](editor::Vec p,ImVec2& out) {
        float d=0,x=0,y=0; for(int a=0;a<3;a++) { float t=p[a]-w.cam[a]; d+=t*f[a]; x+=t*r[a]; y+=t*u[a]; }
        if(d<.4f) return false;
        float k=size.y/(2*tanf(.5f)*d); out={origin.x+size.x*.5f+x*k,origin.y+size.y*.5f-y*k}; return true;
    };
    ImVec2 mouse=ImGui::GetIO().MousePos;
    bool click=w.collisionClick && mouse.x>=origin.x && mouse.y>=origin.y && mouse.x<end.x && mouse.y<end.y;
    if(click) {
        editor::Vec ray{};
        float x=(mouse.x-origin.x-size.x*.5f)*2/size.y*tanf(.5f), y=-(mouse.y-origin.y-size.y*.5f)*2/size.y*tanf(.5f);
        for(int a=0;a<3;a++) ray[a]=f[a]+r[a]*x+u[a]*y;
        ray=editor::Unit(ray);
        float best=1e30f; int hit=-1,part=-1; std::string nativeHit;
        auto pick=[&](const editor::CollisionGeometry& g,const editor::Matrix& m,auto accept,auto record) {
            editor::Matrix inv; if(!editor::Inverse(m,inv)) return;
            auto o=editor::TransformPoint(inv,{w.cam[0],w.cam[1],w.cam[2]}); editor::Vec d{};
            for(int a=0;a<3;a++) d[a]=inv[a*4]*ray[0]+inv[a*4+1]*ray[1]+inv[a*4+2]*ray[2];
            if(!editor::CollisionRayBox(o,d,g.lo,g.hi)) return;
            for(size_t j=0;j<g.indices.size();j+=3) {
                float t; if(accept(j) && editor::CollisionRay(o,d,g.vertices[g.indices[j]],g.vertices[g.indices[j+1]],g.vertices[g.indices[j+2]],t) && t<best) {
                    best=t; record(j);
                }
            }
        };
        std::set<std::pair<std::string,int>> replacements; std::set<std::string> parts;
        for(auto& c:w.project.collisions) if(!c.nativeSource.empty()) { replacements.insert({c.nativeSource,c.owner}); parts.insert(c.nativeSource); }
        for(auto& s:Shapes()) {
            if(!s.geometry) continue;
            int owner=s.entity>=0?w.ProjectIndex(s.entity):-1;
            if(replacements.count({s.entity>=0?s.record.path:s.Key(),owner})) continue;
            if(CurrentRoom() && (w.room<0 || (s.room!=-2 && s.room!=w.room))) continue;
            auto& g=*s.geometry;
            pick(g,s.transform,[&](size_t j) {
                int p=native_collision::PartAt(g,j);
                if(p>=0 && parts.count(native_collision::PartKey(s.Key(),p))) return false;
                if(FilterEnabled() && (g.triangleMaterials.empty() || g.triangleMaterials[j/3]!=MaterialFilter())) return false;
                if(CurrentRoom() && s.room==-2) {
                    editor::Vec center{};
                    for(int k=0;k<3;k++) { auto v=editor::TransformPoint(s.transform,g.vertices[g.indices[j+k]]); for(int a=0;a<3;a++) center[a]+=v[a]/3; }
                    if(w.RoomAt(center.data())!=w.room) return false;
                }
                return true;
            },[&](size_t j) { hit=-1; nativeHit=s.Key(); part=native_collision::PartAt(g,j); });
        }
        for(size_t i=0;i<w.project.collisions.size();i++) {
            auto& c=w.project.collisions[i];
            if(c.hidden || !c.geometry || (c.owner>=0 && ((size_t)c.owner>=w.project.items.size() || w.project.items[c.owner].hidden || w.project.items[c.owner].removed))) continue;
            auto& g=*c.geometry;
            pick(g,World(w,c),[&](size_t j) { return !FilterEnabled() || (g.triangleMaterials.empty()?c.material:g.triangleMaterials[j/3])==MaterialFilter(); },
                [&](size_t) { hit=(int)i; nativeHit.clear(); });
        }
        Selected()=hit; Native().selected.clear();
        if(hit<0 && !nativeHit.empty()) for(const auto& s:Shapes()) if(s.Key()==nativeHit && s.geometry) {
            auto p=native_collision::ExtractPart(*s.geometry,part);
            w.project.Checkpoint(); editor::Collision c; c.name=s.record.path; c.geometry=p?p:s.geometry;
            c.nativeSource=p?native_collision::PartKey(s.Key(),part):(s.entity>=0?s.record.path:s.Key()); c.transform=s.transform;
            if(s.entity>=0) { int slot=w.ProjectIndex(s.entity); if(slot<0) slot=w.EditItem(s.entity);
                if(slot>=0) editor::CollisionAttach(c,slot,Owner(w,slot),s.transform); }
            w.project.collisions.push_back(std::move(c)); Selected()=(int)w.project.collisions.size()-1; break;
        }
        if(Selected()>=0) RequestInfo()=true;
        AnchorIndex()=-1;
        if(Selected()>=0 && best<1e29f) {
            auto m=World(w,w.project.collisions[Selected()]); editor::Matrix inv;
            if(editor::Inverse(m,inv)) { editor::Vec p{}; for(int a=0;a<3;a++) p[a]=w.cam[a]+ray[a]*best;
                AnchorPoint()=editor::TransformPoint(inv,p); AnchorIndex()=Selected(); }
        }
    }
    int n=Selected();
    if(n>=0 && (size_t)n<w.project.collisions.size()) {
        const auto& c=w.project.collisions[n];
        if(c.geometry) {
            auto lo=c.geometry->lo,hi=c.geometry->hi; auto m=World(w,c); ImVec2 p[8]; bool ok[8];
            dl->PushClipRect(origin,end,true);
            for(int i=0;i<8;i++) ok[i]=project(editor::TransformPoint(m,{i&1?hi[0]:lo[0],i&2?hi[1]:lo[1],i&4?hi[2]:lo[2]}),p[i]);
            for(int i=0;i<8;i++) for(int a=0;a<3;a++) if(!(i&(1<<a)) && ok[i] && ok[i|(1<<a)]) dl->AddLine(p[i],p[i|(1<<a)],IM_COL32(255,210,65,255),2);
            dl->PopClipRect();
        }
    }
}
}
