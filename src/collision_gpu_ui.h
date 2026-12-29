#pragma once
namespace collision_ui {
inline void PrepareGpu(WorldView& w,float aspect) {
    static double nextBudget=0;
    double now=ImGui::GetTime();
    if(now>=nextBudget) {
        nextBudget=now+1;
        MEMORYSTATUSEX memory={}; memory.dwLength=sizeof(memory);
        if(GlobalMemoryStatusEx(&memory)) {
            auto gpu=collision_gpu::GetStats();
            size_t cap=gpu.budget ? (size_t)gpu.budget/2 : (384ull<<20);
            native_collision::DecodeBudget()=std::clamp<size_t>(std::min<size_t>(memory.ullAvailPhys/16,cap),64ull<<20,768ull<<20);
        }
    }
    collision_gpu::Options opt; opt.enabled=Mode()!=0 && (!collision_bench::Current().Active() || collision_bench::Current().phase==1); opt.only=Mode()==2;
    opt.xray=Xray(); opt.wire=Wire(); opt.filter=FilterEnabled(); opt.material=MaterialFilter();
    std::vector<collision_gpu::Instance> out;
    if(!opt.enabled) { collision_gpu::SetFrame({},opt); return; }
    struct Variant { std::shared_ptr<const editor::CollisionGeometry> source, filtered; };
    static std::map<std::string,Variant> variants;
    std::set<std::string> used;
    std::set<std::pair<std::string,int>> replacements;
    std::set<std::string> parts;
    for(const auto& c:w.project.collisions) if(!c.nativeSource.empty()) {
        replacements.insert({c.nativeSource,c.owner});
        if(c.nativeSource.find("#part:")!=std::string::npos) parts.insert(c.nativeSource);
    }
    auto visible=[&](const editor::CollisionGeometry& g,const editor::Matrix& m) {
        editor::Vec mid{},ext{},half{};
        for(int a=0;a<3;a++) { mid[a]=(g.lo[a]+g.hi[a])*.5f; half[a]=(g.hi[a]-g.lo[a])*.5f; }
        for(int a=0;a<3;a++) for(int k=0;k<3;k++) ext[a]+=fabsf(m[a*4+k])*half[k];
        mid=editor::TransformPoint(m,mid); float r=sqrtf(editor::Dot(ext,ext)),d=0;
        for(int a=0;a<3;a++) { float x=mid[a]-w.cam[a]; d+=x*x; }
        return sqrtf(d)-r<=Native().radius && native_collision::InView(mid,r,w.cam,w.yaw,w.pitch,aspect);
    };
    for(auto& s:Shapes()) {
        if(!s.geometry || !visible(*s.geometry,s.transform)) continue;
        int owner=s.entity>=0?w.ProjectIndex(s.entity):-1;
        std::string key=s.Key(), source=s.entity>=0?s.record.path:key;
        if(replacements.count({source,owner})) continue;
        if(CurrentRoom() && (w.room<0 || (s.room!=-2 && s.room!=w.room))) continue;
        auto g=s.geometry;
        std::string prefix=key+"#part:";
        auto it=parts.lower_bound(prefix);
        bool cut=it!=parts.end() && it->compare(0,prefix.size(),prefix)==0;
        bool room=CurrentRoom() && s.room==-2;
        if(cut || room || opt.filter) {
            std::string id=std::to_string((uintptr_t)g.get())+":"+key+":"+std::to_string(opt.filter)+":"+std::to_string(opt.material);
            if(cut) for(auto p=it;p!=parts.end() && p->compare(0,prefix.size(),prefix)==0;++p) id+=":"+*p;
            if(room) { id+=":room:"+std::to_string(w.room); id.append((const char*)s.transform.data(),sizeof(float)*12); }
            used.insert(id);
            auto found=variants.find(id);
            if(found==variants.end()) {
                auto f=std::make_shared<editor::CollisionGeometry>(); f->vertices=g->vertices; f->lo=g->lo; f->hi=g->hi;
                for(size_t j=0;j<g->indices.size();j+=3) {
                    int part=native_collision::PartAt(*g,j);
                    if(cut && part>=0 && parts.count(native_collision::PartKey(key,part))) continue;
                    uint64_t mat=g->triangleMaterials.empty()?UINT64_MAX:g->triangleMaterials[j/3];
                    if(opt.filter && mat!=opt.material) continue;
                    if(room) {
                        editor::Vec center{};
                        for(int k=0;k<3;k++) { auto v=editor::TransformPoint(s.transform,g->vertices[g->indices[j+k]]); for(int a=0;a<3;a++) center[a]+=v[a]/3; }
                        if(w.RoomAt(center.data())!=w.room) continue;
                    }
                    f->indices.insert(f->indices.end(),g->indices.begin()+j,g->indices.begin()+j+3);
                    if(!g->triangleMaterials.empty()) f->triangleMaterials.push_back(mat);
                }
                found=variants.emplace(id,Variant{g,f}).first;
            }
            g=found->second.filtered;
        }
        if(!g->indices.empty()) out.push_back({g,s.transform,UINT64_MAX,false});
    }
    for(size_t i=0;i<w.project.collisions.size();i++) {
        const auto& c=w.project.collisions[i];
        if(!w.isolatedInterior.empty() && !c.interior.empty() && (c.interior!=w.isolatedInterior || (!w.isolatedRoom.empty() && c.room!=w.isolatedRoom))) continue;
        if(c.hidden || !c.geometry || (c.owner>=0 && ((size_t)c.owner>=w.project.items.size() || w.project.items[c.owner].hidden || w.project.items[c.owner].removed || !w.ProjectVisible(w.project.items[c.owner])))) continue;
        if(opt.filter && c.geometry->triangleMaterials.empty() && c.material!=opt.material) continue;
        auto m=World(w,c); if(visible(*c.geometry,m)) out.push_back({c.geometry,m,c.material,(int)i==Selected()});
    }
    for(auto it=variants.begin();it!=variants.end();) { if(!used.count(it->first)) it=variants.erase(it); else ++it; }
    collision_gpu::SetFrame(std::move(out),opt);
}
}
