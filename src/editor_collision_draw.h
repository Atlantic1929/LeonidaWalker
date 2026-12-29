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
    std::string nativeHit;
    if(ShowNative()) {
        struct Face { ImVec2 p[3]; float depth; ImU32 color; };
        static std::vector<Face> faces;
        static std::array<float,9> lastView{};
        static std::vector<const editor::CollisionGeometry*> lastShapes;
        static std::string lastSelection;
        std::array<float,9> view={w.cam[0],w.cam[1],w.cam[2],w.yaw,w.pitch,origin.x,origin.y,size.x,size.y};
        std::vector<const editor::CollisionGeometry*> shapes;
        for(const auto& s:Native().visible) shapes.push_back(s.geometry.get());
        bool rebuild=view!=lastView || shapes!=lastShapes || lastSelection!=Native().selected;
        if(rebuild) { faces.clear(); faces.reserve(20000); lastView=view; lastShapes=shapes; lastSelection=Native().selected; }
        for(const auto& s:Native().visible) {
            if(!s.geometry) continue;
            const auto& g=*s.geometry;
            if(click) {
                editor::Vec o={w.cam[0],w.cam[1],w.cam[2]};
                if(editor::CollisionRayBox(o,ray,g.lo,g.hi)) for(size_t j=0;j<g.indices.size();j+=3) {
                    float t; if(editor::CollisionRay(o,ray,g.vertices[g.indices[j]],g.vertices[g.indices[j+1]],g.vertices[g.indices[j+2]],t) && t<best) {
                        best=t; nativeHit=s.record.path;
                    }
                }
            }
            if(!rebuild) continue;
            unsigned hash=2166136261u; for(unsigned char ch:s.record.path) hash=(hash^ch)*16777619u;
            const ImU32 palette[]={IM_COL32(220,75,205,255),IM_COL32(90,205,130,255),IM_COL32(90,180,220,255),IM_COL32(235,190,80,255),IM_COL32(160,135,225,255)};
            ImU32 base=palette[hash%5];
            if(Native().selected==s.record.path) base=IM_COL32(255,210,65,255);
            for(size_t j=0;j<g.indices.size() && faces.size()<20000;j+=3) {
                Face face{}; bool ok=true; editor::Vec v[3]; float depth=0;
                for(int a=0;a<3;a++) {
                    v[a]=g.vertices[g.indices[j+a]]; ok=project(v[a],face.p[a]) && ok;
                    for(int k=0;k<3;k++) depth+=(v[a][k]-w.cam[k])*f[k]/3;
                }
                if(!ok) continue;
                if((face.p[0].x<origin.x && face.p[1].x<origin.x && face.p[2].x<origin.x) ||
                   (face.p[0].x>end.x && face.p[1].x>end.x && face.p[2].x>end.x) ||
                   (face.p[0].y<origin.y && face.p[1].y<origin.y && face.p[2].y<origin.y) ||
                   (face.p[0].y>end.y && face.p[1].y>end.y && face.p[2].y>end.y)) continue;
                editor::Vec a{},b{}; for(int k=0;k<3;k++) { a[k]=v[1][k]-v[0][k]; b[k]=v[2][k]-v[0][k]; }
                editor::Vec normal={a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
                float len=sqrtf(editor::Dot(normal,normal));
                float shade=len>1e-8f ? .55f+.45f*std::abs(normal[2])/len : .55f;
                face.color=IM_COL32((int)((base & 255)*shade),(int)(((base>>8)&255)*shade),(int)(((base>>16)&255)*shade),230);
                face.depth=depth; faces.push_back(face);
            }
        }
        if(rebuild) std::sort(faces.begin(),faces.end(),[](const Face& a,const Face& b){ return a.depth>b.depth; });
        for(const auto& face:faces) dl->AddTriangleFilled(face.p[0],face.p[1],face.p[2],face.color);
    }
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
    if(click) { Selected()=hit; Native().selected=hit<0 ? nativeHit : std::string{}; }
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
