

#pragma once
#include "project_inspection.h"
#include "resource_graph.h"
#include "resource_validation.h"
#include "resource_description.h"

#include <algorithm>
#include <utility>

namespace project_explorer_ui {
struct ImportQueue {
    std::deque<std::filesystem::path> pending;
    std::future<editor::ModelAsset> job;
    std::string status;
    unsigned serial=0;
    uint64_t session=0, jobSession=0;
    void Add(const std::filesystem::path& path) {
        if(pending.size()+(job.valid()?1:0)>=4) {status="Import queue is full (4 assets)."; return;}
        pending.push_back(path); status="Import queued";
    }
};
inline ImportQueue& Imports() { static ImportQueue q; return q; }
inline void TickImports(WorldView& w) {
    auto& q=Imports();
    if(q.session!=w.projectSession) {
        q.pending.clear(); q.session=w.projectSession;
    }
    for(auto& path:g_projectDrops) q.Add(path);
    g_projectDrops.clear();
    if(q.job.valid() && q.job.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        try {
            auto decoded=q.job.get();
            if(q.jobSession!=w.projectSession) {q.status="Import discarded after project switch"; return;}
            auto a=std::make_shared<editor::ModelAsset>(std::move(decoded));
            w.PruneProjectAssets();
            if(w.InstallProjectAsset(*a)<0) throw std::runtime_error("GPU asset budget exceeded");
            w.project.Checkpoint(); w.project.assets.push_back(a);
            q.status="Imported "+a->name;
        } catch(const std::exception& e) {q.status=e.what();}
        return; // At most one GPU upload per frame.
    }
    if(!q.job.valid() && !q.pending.empty()) {
        auto path=q.pending.front(); q.pending.pop_front();
        q.jobSession=w.projectSession;
        auto id=std::to_string(GetTickCount64())+"-import-"+std::to_string(++q.serial);
        q.job=std::async(std::launch::async,[path,id] {return editor::ImportModel(path,id);});
        q.status="Decoding model";
    }
}
enum class Kind { None, Entity, Collision, Model, InteriorRef, CollisionRef, Asset, Archetype, Interior, Room, Portal };
struct Selection { Kind kind=Kind::None; int index=-1; std::string key; };
struct MaterialDraft {
    std::string material,textureReference,normalTexture,roughnessTexture,metallicTexture,alphaMode;
    std::array<float,4> baseColor;
    float metallic,roughness,alphaCutoff;
    explicit MaterialDraft(const editor::AssetPart& p) :
        material(p.material),textureReference(p.textureReference),normalTexture(p.normalTexture),
        roughnessTexture(p.roughnessTexture),metallicTexture(p.metallicTexture),alphaMode(p.alphaMode),
        baseColor(p.baseColor),metallic(p.metallic),roughness(p.roughness),alphaCutoff(p.alphaCutoff) {}
};
inline bool LoadTexturePreview(const std::filesystem::path& path,GpuTex& out) {
    IWICImagingFactory* factory=nullptr; IWICBitmapDecoder* decoder=nullptr;
    IWICBitmapFrameDecode* frame=nullptr; IWICBitmapScaler* scaler=nullptr;
    IWICFormatConverter* converter=nullptr; UINT w=0,h=0;
    std::vector<uint8_t> pixels;
    bool ok=SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) &&
        SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&decoder)) &&
        SUCCEEDED(decoder->GetFrame(0,&frame)) && SUCCEEDED(frame->GetSize(&w,&h)) && w && h;
    if(ok) {
        float scale=std::min(1.f,256.f/std::max(w,h));
        w=std::max(1u,(UINT)(w*scale)); h=std::max(1u,(UINT)(h*scale));
        ok=SUCCEEDED(factory->CreateBitmapScaler(&scaler)) && SUCCEEDED(scaler->Initialize(frame,w,h,WICBitmapInterpolationModeFant)) &&
           SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
           SUCCEEDED(converter->Initialize(scaler,GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
        if(ok) {pixels.resize((size_t)w*h*4); ok=SUCCEEDED(converter->CopyPixels(nullptr,w*4,(UINT)pixels.size(),pixels.data()));}
    }
    if(converter) converter->Release(); if(scaler) scaler->Release(); if(frame) frame->Release();
    if(decoder) decoder->Release(); if(factory) factory->Release();
    if(ok) {out.Upload(pixels.data(),w,h); return out.srv!=nullptr;}
    return false;
}
inline Selection& Selected() { static Selection s; return s; }
inline Selection& EditorRequest() { static Selection s; return s; }
inline bool& OpenEditors() { static bool v=false; return v; }
inline void RequestEditor(Kind kind,const std::string& key) {
    EditorRequest()={kind,-1,key}; OpenEditors()=true;
}
inline bool ContainsFolded(const std::string& text,const char* query) {
    if(!*query) return true;
    auto fold=[](unsigned char c){return (char)(c>='A' && c<='Z' ? c+32 : c);};
    std::string a=text,b=query;
    std::transform(a.begin(),a.end(),a.begin(),fold); std::transform(b.begin(),b.end(),b.begin(),fold);
    return a.find(b)!=std::string::npos;
}
inline std::string Label(const std::string& path) {
    auto pos=path.find_last_of("/\\");
    return pos==std::string::npos ? path : path.substr(pos+1);
}
inline bool Is(Kind k,int i) { auto& s=Selected(); return s.kind==k && s.index==i; }
inline void Pick(Kind k,int i) { Selected()={k,i,{}}; }
inline void PickRef(Kind k,const std::string& key) { Selected()={k,-1,key}; }
inline void EntityRow(const editor::Project& p,int i) {
    std::string name=Label(p.items[i].path);
    if(name.empty()) name="Unnamed";
    name+="  ["+std::to_string(i)+"]";
    if(ImGui::Selectable(name.c_str(),Is(Kind::Entity,i))) Pick(Kind::Entity,i);
}
inline void CollisionRow(const editor::Project& p,int i) {
    std::string name=p.collisions[i].name;
    if(name.empty()) name="Collision";
    name+="  ["+std::to_string(i)+"]";
    if(ImGui::Selectable(name.c_str(),Is(Kind::Collision,i))) Pick(Kind::Collision,i);
}
inline void DrawResourceGraph(WorldView& w) {
    auto& p=w.project;
    static std::unique_ptr<editor::ResourceGraph> graph;
    static uint64_t revision=0;
    static int selected=-1,kind=-1;
    static char search[256]{};
    static std::vector<size_t> found;
    static bool searchDirty=true;
    if(!graph || revision!=p.revision) {
        graph=std::make_unique<editor::ResourceGraph>(p); revision=p.revision;
        selected=-1; searchDirty=true;
    }
    if(ImGui::InputText("Name or hash##resource",search,sizeof search)) searchDirty=true;
    const char* kinds[]={"All types","Entity","Model","Texture","Archetype","Collision","Interior","Room","Portal","Entity set","Map"};
    int choice=kind+1;
    if(ImGui::Combo("Filter type##graph",&choice,kinds,11)) {kind=choice-1; searchDirty=true;}
    if(searchDirty) {found=graph->Search(search,kind); searchDirty=false;}
    static std::string imported,descriptionError;
    auto saveDescription=[&](const std::string& text) {
        try {
            auto path=SaveFileDialog(L"resource.lwdesc",L"Resource description\0*.lwdesc\0\0",L"lwdesc");
            if(path.empty()) return;
            if(std::filesystem::path(path).extension()!=L".lwdesc") throw std::runtime_error("Use .lwdesc");
            HANDLE h=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(h==INVALID_HANDLE_VALUE) throw std::runtime_error("Choose a new description file");
            DWORD written=0; BOOL ok=WriteFile(h,text.data(),(DWORD)text.size(),&written,nullptr); CloseHandle(h);
            if(!ok || written!=text.size()) throw std::runtime_error("Could not write description");
            descriptionError="Description saved";
        } catch(const std::exception& e) {descriptionError=e.what();}
    };
    if(ImGui::Button("Import description")) {
        wchar_t file[MAX_PATH]{}; OPENFILENAMEW dlg{}; dlg.lStructSize=sizeof dlg;
        dlg.lpstrFile=file; dlg.nMaxFile=MAX_PATH; dlg.lpstrFilter=L"Resource descriptions\0*.lwdesc\0\0";
        dlg.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
        if(GetOpenFileNameW(&dlg)) try {
            auto size=std::filesystem::file_size(file);
            if(size>4*1024*1024) throw std::runtime_error("Description too large");
            std::ifstream f(std::filesystem::path(file),std::ios::binary);
            std::string text((std::istreambuf_iterator<char>(f)),{});
            auto value=editor::ReadResourceDescription(text);
            std::ostringstream out; editor::WriteJsonValue(out,value); imported=out.str();
            descriptionError="Imported for inspection";
        } catch(const std::exception& e) {descriptionError=e.what();}
    }
    if(!imported.empty()) {
        auto v=editor::ReadResourceDescription(imported);
        ImGui::TextWrapped("Imported %s: %s",v["kind"].str().c_str(),v["id"].str().c_str());
        if(ImGui::TreeNode("Imported properties")) {ImGui::TextWrapped("%s",imported.c_str()); ImGui::TreePop();}
        if(v["kind"].str()=="Archetype" && ImGui::Button("Create project archetype from description")) try {
            auto a=editor::ReadArchetype(v["properties"]["archetype"]);
            a.id="imported-"+std::to_string(GetTickCount64());
            while(std::any_of(p.archetypes.begin(),p.archetypes.end(),[&](const auto& q){return q.id==a.id;})) a.id+="x";
            p.Checkpoint(); p.archetypes.push_back(a);
            descriptionError="Created a new project archetype; validate its dependencies.";
        } catch(const std::exception& e) {descriptionError=e.what();}
        if(ImGui::Button("Export imported description")) saveDescription(imported);
        ImGui::SameLine(); if(ImGui::Button("Close description")) imported.clear();
    }
    if(!descriptionError.empty()) ImGui::TextWrapped("%s",descriptionError.c_str());
    ImGui::Text("%zu resources",found.size());
    if(ImGui::BeginChild("graphresults",ImVec2(0,130),true)) {
        ImGuiListClipper clip; clip.Begin((int)found.size());
        while(clip.Step()) for(int j=clip.DisplayStart;j<clip.DisplayEnd;++j) {
            size_t i=found[j]; const auto& n=graph->nodes[i];
            ImGui::PushID((int)i);
            std::string label=std::string(editor::ResourceKindName(n.kind))+"  "+n.label;
            if(ImGui::Selectable(label.c_str(),selected==(int)i)) selected=(int)i;
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    if(selected<0 || (size_t)selected>=graph->nodes.size()) return;
    const auto& n=graph->nodes[selected];
    ImGui::TextWrapped("%s",n.label.c_str());
    ImGui::Text("Hash %08X | %s",n.hash,n.resolved?"Project resource":"External or unresolved reference");
    if(ImGui::Button("Export resource description")) saveDescription(editor::DescribeResource(p,*graph,selected));
    if(n.resolved) {
        if(n.kind==editor::ResourceKind::Entity && ImGui::Button("Select entity")) {Pick(Kind::Entity,n.index); w.SelectEntity((int)w.entityCount()+n.index);}
        if(n.kind==editor::ResourceKind::Collision && ImGui::Button("Inspect collision")) Pick(Kind::Collision,n.index);
        if(n.kind==editor::ResourceKind::Collision && n.index>=0 && (size_t)n.index<p.collisions.size() &&
           ImGui::Button("Open collision in Model viewer")) OpenCollisionModel(p.collisions[n.index]);
        if(n.kind==editor::ResourceKind::Model && n.id.rfind("project://",0)==0 && ImGui::Button("Edit model asset"))
            RequestEditor(Kind::Asset,n.id.substr(10));
        if(n.kind==editor::ResourceKind::Archetype && ImGui::Button("Edit archetype")) RequestEditor(Kind::Archetype,n.id);
        if(n.kind==editor::ResourceKind::Interior && ImGui::Button("Edit interior")) RequestEditor(Kind::Interior,n.id);
    }
    if(n.kind==editor::ResourceKind::Model && n.id.rfind("project://",0)!=0) {
        bool known=false;
        for(const auto& m:w.models()) if(m.path==n.id) {known=true; break;}
        if(known && ImGui::Button("Open in Model viewer")) ModelOpenPath(n.id);
    }
    auto links=[&](const char* title,const std::vector<size_t>& list) {
        if(ImGui::TreeNode(title,"%s (%zu)",title,list.size())) {
            for(size_t i:list) {
                const auto& target=graph->nodes[i]; ImGui::PushID((int)i);
                if(ImGui::Selectable((std::string(editor::ResourceKindName(target.kind))+"  "+target.label).c_str())) selected=(int)i;
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
    };
    links("Dependencies",n.dependencies); links("Used by",n.users);
}
inline void DrawMapCollections(WorldView& w) {
    auto& p=w.project;
    static int selected=-1;
    static char name[128]="New map";
    if(ImGui::Button("Add map collection")) {
        editor::MapCollection m; m.id=std::to_string(GetTickCount64());
        while(std::any_of(p.maps.begin(),p.maps.end(),[&](const auto& q){return q.id==m.id;})) m.id+="x";
        m.name=name[0]?name:"New map"; p.Checkpoint(); p.maps.push_back(m); selected=(int)p.maps.size()-1;
    }
    ImGui::SameLine(); ImGui::SetNextItemWidth(130); ImGui::InputText("##mapname",name,sizeof name);
    ImGui::Checkbox("Show map extents",&w.showMapExtents);
    for(size_t i=0;i<p.maps.size();++i) {
        ImGui::PushID((int)i);
        if(ImGui::Selectable(p.maps[i].name.c_str(),selected==(int)i)) selected=(int)i;
        ImGui::PopID();
    }
    if(selected<0 || (size_t)selected>=p.maps.size()) return;
    auto& m=p.maps[selected];
    char edit[128]; snprintf(edit,sizeof edit,"%s",m.name.c_str());
    if(ImGui::InputText("Map name",edit,sizeof edit) && edit[0]) {p.Checkpoint(); m.name=edit;}
    float distance=m.streamingDistance;
    if(ImGui::DragFloat("Streaming margin",&distance,1,1,10000)) {p.Checkpoint(); m.streamingDistance=distance;}
    auto s=Selected();
    if(s.kind==Kind::Entity && s.index>=0 && (size_t)s.index<p.items.size() &&
       ImGui::Button("Move selected entity to map")) {
        p.Checkpoint();
        for(auto& q:p.maps) q.entities.erase(std::remove(q.entities.begin(),q.entities.end(),s.index),q.entities.end());
        m.entities.push_back(s.index);
    }
    for(size_t j=0;j<m.entities.size();++j) {
        ImGui::PushID((int)j);
        if(ImGui::SmallButton("Remove")) {p.Checkpoint(); m.entities.erase(m.entities.begin()+j); ImGui::PopID(); break;}
        ImGui::SameLine(); ImGui::Text("Entity %d",m.entities[j]); ImGui::PopID();
    }
    if(ImGui::Button("Delete map collection")) {p.Checkpoint(); p.maps.erase(p.maps.begin()+selected); selected=-1;}
}
inline void DrawExplorer(WorldView& w) {
    auto& p=w.project;
    auto& s=Selected();

    static std::vector<editor::ProjectIssue> issues;
    static std::unique_ptr<editor::ResourceValidation> resourceValidation;
    static bool checked=false;
    static uint64_t checkedRevision=0;
    static char filter[128]{};
    ImGui::TextUnformatted("Project Explorer");
    static std::string fileValidationReport;
    if(ImGui::Button("Validate .lwresource")) {
        wchar_t file[MAX_PATH]{}; OPENFILENAMEW dlg{}; dlg.lStructSize=sizeof dlg;
        dlg.lpstrFile=file; dlg.nMaxFile=MAX_PATH; dlg.lpstrFilter=L"Editor resources\0*.lwresource\0\0";
        dlg.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
        if(GetOpenFileNameW(&dlg)) fileValidationReport=editor::ResourceValidation::ValidateEditorResource(file);
    }
    if(!fileValidationReport.empty()) {
        ImGui::TextWrapped("%s",fileValidationReport.c_str());
        ImGui::SameLine(); if(ImGui::SmallButton("Dismiss##filevalidation")) fileValidationReport.clear();
    }
    if(ImGui::TreeNode("Project performance")) {
        struct Sample {
            ULONGLONG tick=0,cpu=0; double percent=0;
            size_t ram=0,privateBytes=0;
            PDH_HQUERY query=nullptr; PDH_HCOUNTER counter=nullptr;
            double gpu=0; bool gpuValid=false, initialized=false;
            ~Sample() {if(query) PdhCloseQuery(query);}
        };
        static Sample sample;
        auto now=GetTickCount64();
        if(!sample.tick || now-sample.tick>=1000) {
            FILETIME c,e,k,u;
            if(GetProcessTimes(GetCurrentProcess(),&c,&e,&k,&u)) {
                ULARGE_INTEGER kt,ut; kt.LowPart=k.dwLowDateTime; kt.HighPart=k.dwHighDateTime;
                ut.LowPart=u.dwLowDateTime; ut.HighPart=u.dwHighDateTime;
                auto cpu=kt.QuadPart+ut.QuadPart;
                if(sample.tick && now>sample.tick) sample.percent=(cpu-sample.cpu)/10000.0/(now-sample.tick)*100.0;
                sample.cpu=cpu;
            }
            PROCESS_MEMORY_COUNTERS_EX mem{}; mem.cb=sizeof(mem);
            if(GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&mem,sizeof(mem))) {
                sample.ram=mem.WorkingSetSize; sample.privateBytes=mem.PrivateUsage;
            }
            if(!sample.initialized) {
                sample.initialized=true;
                if(PdhOpenQueryW(nullptr,0,&sample.query)==ERROR_SUCCESS) {
                    if(PdhAddEnglishCounterW(sample.query,L"\\GPU Engine(*)\\Utilization Percentage",0,&sample.counter)!=ERROR_SUCCESS) {
                        PdhCloseQuery(sample.query); sample.query=nullptr;
                    }
                }
            }
            sample.gpuValid=false;
            if(sample.query && PdhCollectQueryData(sample.query)==ERROR_SUCCESS) {
                DWORD bytes=0,count=0;
                if(PdhGetFormattedCounterArrayW(sample.counter,PDH_FMT_DOUBLE,&bytes,&count,nullptr)==PDH_MORE_DATA && bytes) {
                    std::vector<BYTE> storage(bytes);
                    auto items=(PDH_FMT_COUNTERVALUE_ITEM_W*)storage.data();
                    if(PdhGetFormattedCounterArrayW(sample.counter,PDH_FMT_DOUBLE,&bytes,&count,items)==ERROR_SUCCESS) {
                        auto pid=L"pid_"+std::to_wstring(GetCurrentProcessId())+L"_";
                        sample.gpu=0;
                        for(DWORD i=0;i<count;++i) if(items[i].szName && wcsstr(items[i].szName,pid.c_str()) &&
                            items[i].FmtValue.CStatus==ERROR_SUCCESS) {
                            sample.gpu=std::max(sample.gpu,items[i].FmtValue.doubleValue); sample.gpuValid=true;
                        }
                    }
                }
            }
            sample.tick=now;
        }
        ImGui::Text("Frame %.2f ms | %.1f FPS",1000.f/std::max(1.f,ImGui::GetIO().Framerate),ImGui::GetIO().Framerate);
        ImGui::Text("Process CPU %.1f%% (one core)",sample.percent);
        ImGui::Text("RAM %.0f MiB | private %.0f MiB",sample.ram/1048576.,sample.privateBytes/1048576.);
        ImGui::Text("Local GPU memory %.0f MiB",g_card.local/1048576.);
        if(sample.gpuValid) ImGui::Text("Peak process GPU engine %.1f%%",sample.gpu);
        else ImGui::TextDisabled("GPU engine usage unavailable");
        ImGui::Text("World CPU %.2f ms | draws %d",w.cpuMs,w.draws);
        ImGui::TreePop();
    }
    if(ImGui::Button("Undo")) { p.Undo(); w.ClearSelection(); s={}; checked=false; }
    ImGui::SameLine();
    if(ImGui::Button("Redo")) { p.Redo(); w.ClearSelection(); s={}; checked=false; }
    ImGui::SameLine();
    if(ImGui::Button("Validate")) { issues=editor::ValidateProject(p); resourceValidation=std::make_unique<editor::ResourceValidation>(p); checked=true; checkedRevision=p.revision; }

    if(checked && checkedRevision!=p.revision) checked=false;
    if(checked) ImGui::Text("%zu validation issues",issues.size());
    if(checked && resourceValidation && ImGui::TreeNode("Resource validation v1")) {
        for(const auto& f:resourceValidation->findings)
            ImGui::TextWrapped("%s [%s] %s: %s",f.error?"ERROR":"WARN",f.code.c_str(),f.subject.c_str(),f.message.c_str());
        ImGui::TreePop();
    }
    if(checked && ImGui::Button("Export validation report")) {
        try {
            auto file=SaveFileDialog(L"project-validation.txt",L"Text report (*.txt)\0*.txt\0\0",L"txt");
            if(!file.empty()) {
                auto data=resourceValidation?resourceValidation->Report():std::string("No validation report.");
                HANDLE h=CreateFileW(file.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
                if(h==INVALID_HANDLE_VALUE) throw std::runtime_error("Choose a new report file");
                DWORD written=0; BOOL ok=WriteFile(h,data.data(),(DWORD)data.size(),&written,nullptr); CloseHandle(h);
                if(!ok || written!=data.size()) throw std::runtime_error("Could not write complete report");
            }
        } catch(const std::exception& e) {w.projectError=e.what();}
    }
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##projectfilter","Filter resources",filter,sizeof filter);
    auto matches=[&](const std::string& name){return ContainsFolded(name,filter);};
    static float treeFraction=.48f;
    float available=ImGui::GetContentRegionAvail().y;
    float height=std::clamp(available*treeFraction,75.f,std::max(75.f,available-105.f));
    static std::unique_ptr<editor::ProjectTree> cached;
    static uint64_t revision=0;
    static size_t itemCount=0,collisionCount=0;
    if(!cached || revision!=p.revision || itemCount!=p.items.size() || collisionCount!=p.collisions.size()) {
        cached=std::make_unique<editor::ProjectTree>(p);
        revision=p.revision; itemCount=p.items.size(); collisionCount=p.collisions.size();
    }
    const auto& tree=*cached;
    ImGui::BeginChild("projecttree",ImVec2(0,height),true);
    if(ImGui::TreeNode("Resource graph")) {DrawResourceGraph(w); ImGui::TreePop();}
    if(ImGui::TreeNode("Map collections")) {DrawMapCollections(w); ImGui::TreePop();}
    if(ImGui::TreeNode("Entities")) {
        // Iterative traversal avoids overflowing the stack on deep hierarchies.
        struct Row { int index,depth; };
        std::vector<Row> pending;
        for(auto it=tree.roots.rbegin();it!=tree.roots.rend();++it) pending.push_back({*it,0});
        std::vector<unsigned char> seen(p.items.size());
        while(!pending.empty()) {
            auto row=pending.back(); pending.pop_back();
            int i=row.index;
            if(seen[i]++) continue;
            if(filter[0] && !matches(p.items[i].path)) {
                for(auto it=tree.children[i].rbegin();it!=tree.children[i].rend();++it) pending.push_back({*it,row.depth+1});
                continue;
            }
            ImGui::PushID(i);
            float indent=std::min(row.depth,32)*12.f;
            if(indent) ImGui::Indent(indent);
            bool branch=!tree.children[i].empty() || !tree.ownedCollisions[i].empty();
            std::string label=Label(p.items[i].path);
            if(label.empty()) label="Unnamed";
            label+=" ["+std::to_string(i)+"]";
            auto flags=ImGuiTreeNodeFlags_NoTreePushOnOpen|ImGuiTreeNodeFlags_OpenOnArrow|ImGuiTreeNodeFlags_SpanAvailWidth;
            if(!branch) flags|=ImGuiTreeNodeFlags_Leaf;
            if(Is(Kind::Entity,i)) flags|=ImGuiTreeNodeFlags_Selected;
            bool open=ImGui::TreeNodeEx("entity",flags,"%s",label.c_str());
            if(ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) Pick(Kind::Entity,i);
            if(open) {
                for(int c:tree.ownedCollisions[i]) {
                    ImGui::Indent(12); ImGui::PushID(-1-c); CollisionRow(p,c); ImGui::PopID(); ImGui::Unindent(12);
                }
                for(auto it=tree.children[i].rbegin();it!=tree.children[i].rend();++it) pending.push_back({*it,row.depth+1});
            }
            if(indent) ImGui::Unindent(indent);
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    if(ImGui::TreeNode("Archetypes")) {
        for(const auto& a:p.archetypes) {
            ImGui::PushID(a.id.c_str());
            if(ImGui::Selectable(a.name.c_str(),s.kind==Kind::Archetype && s.key==a.id)) PickRef(Kind::Archetype,a.id);
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    if(ImGui::TreeNode("Interiors")) {
        for(size_t i=0;i<p.interiors.size();++i) {
            const auto& a=p.interiors[i]; ImGui::PushID(a.id.c_str());
            bool open=ImGui::TreeNodeEx("interior",ImGuiTreeNodeFlags_OpenOnArrow,"%s",a.name.c_str());
            if(ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) Pick(Kind::Interior,(int)i);
            if(open) {
                for(size_t j=0;j<a.rooms.size();++j) {
                    ImGui::PushID(a.rooms[j].id.c_str());
                    if(ImGui::Selectable(a.rooms[j].name.c_str(),s.kind==Kind::Room && s.key==a.rooms[j].id))
                        s={Kind::Room,(int)i,a.rooms[j].id};
                    ImGui::PopID();
                }
                for(const auto& t:a.portals) {
                    ImGui::PushID(t.id.c_str());
                    if(ImGui::Selectable(("Portal "+t.id).c_str(),s.kind==Kind::Portal && s.key==t.id))
                        s={Kind::Portal,(int)i,t.id};
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    if(ImGui::TreeNode("Models")) {
        for(const auto& a:p.assets) if(matches(a->name)) {
            ImGui::PushID(a->id.c_str());
            if(ImGui::Selectable((a->name+" (project asset)").c_str(),s.kind==Kind::Asset && s.key==a->id)) PickRef(Kind::Asset,a->id);
            ImGui::PopID();
        }
        for(const auto& [key,refs]:tree.models) if(matches(key)) {
            ImGui::PushID(key.c_str());
            if(ImGui::Selectable(key.c_str(),s.kind==Kind::Model && s.key==key)) PickRef(Kind::Model,key);
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    if(ImGui::TreeNode("Collisions")) {
        for(int i:tree.freeCollisions) if(matches(p.collisions[i].name)) {
            ImGui::PushID(i); CollisionRow(p,i); ImGui::PopID();
        }
        ImGui::TextDisabled("Attached collisions appear under entities.");
        ImGui::TreePop();
    }
    if(ImGui::TreeNode("Interior references")) {
        for(const auto& [key,refs]:tree.interiorRefs) if(matches(key)) {
            ImGui::PushID(key.c_str());
            if(ImGui::Selectable(key.c_str(),s.kind==Kind::InteriorRef && s.key==key)) PickRef(Kind::InteriorRef,key);
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    if(ImGui::TreeNode("Collision references")) {
        for(const auto& [key,refs]:tree.collisionRefs) if(matches(key)) {
            ImGui::PushID(key.c_str());
            if(ImGui::Selectable(key.c_str(),s.kind==Kind::CollisionRef && s.key==key)) PickRef(Kind::CollisionRef,key);
            ImGui::PopID();
        }
        ImGui::TreePop();
    }

    ImGui::EndChild();
    ImGui::InvisibleButton("##projectsplitter",ImVec2(-1,6));
    if(ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if(ImGui::IsItemActive() && available>0) treeFraction=std::clamp(treeFraction+ImGui::GetIO().MouseDelta.y/available,.18f,.78f);
    ImGui::SeparatorText("Property inspector");
    ImGui::BeginChild("projectproperties");
    auto matrix=[](const editor::Matrix& m) { ImGui::Text("Position %.3f, %.3f, %.3f",m[3],m[7],m[11]); };
    if(s.kind==Kind::Entity && s.index>=0 && (size_t)s.index<p.items.size()) {
        auto& e=p.items[s.index];
        ImGui::TextWrapped("%s",e.path.c_str());
        ImGui::Text("Entity %d | Parent %d",s.index,e.parent);
        if(e.parent>=0 && (size_t)e.parent<p.items.size() && ImGui::SmallButton("Inspect parent"))
            Pick(Kind::Entity,e.parent);
        if(ImGui::TreeNode("LOD hierarchy")) {
            for(int child:tree.children[s.index]) {
                ImGui::PushID(child);
                std::string label=std::string(p.items[child].lodChild?"LOD child ":"Child ")+std::to_string(child);
                if(ImGui::Selectable(label.c_str())) Pick(Kind::Entity,child);
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        ImGui::SeparatorText("World transform");
        float pos[3],rot[3],scale[3]; world_editor_ui::Decompose(e.matrix.data(),pos,rot,scale);
        bool activated=false;
        bool positionChanged = ImGui::DragFloat3("Position",pos,.1f); activated |= ImGui::IsItemActivated();
        bool rotationChanged = ImGui::DragFloat3("Rotation",rot,.5f); activated |= ImGui::IsItemActivated();
        bool scaleChanged = ImGui::DragFloat3("Scale",scale,.01f,.001f,1000); activated |= ImGui::IsItemActivated();
        if(activated) p.Checkpoint();
        if(rotationChanged || scaleChanged) {world_editor_ui::Compose(e.matrix.data(),pos,rot,scale); p.Touch(); checked=false;} else if(positionChanged) {e.matrix[3]=pos[0]; e.matrix[7]=pos[1]; e.matrix[11]=pos[2]; p.Touch(); checked=false;}
        for(const auto& a:p.interiors) if(a.id==e.interior) for(const auto& r:a.rooms) if(r.id==e.room) {
            editor::Matrix inv;
            if(editor::Inverse(editor::RoomWorld(a,r),inv)) {
                auto local=editor::Multiply(inv,e.matrix);
                float pos[]={local[3],local[7],local[11]};
                bool changed=ImGui::DragFloat3("Room-local position",pos,.1f);
                if(ImGui::IsItemActivated()) p.Checkpoint();
                if(changed) {local[3]=pos[0];local[7]=pos[1];local[11]=pos[2];e.matrix=editor::Multiply(editor::RoomWorld(a,r),local);p.Touch();}
            }
        }
        for(const auto& a:p.interiors) if(a.id==e.interior) {
            if(ImGui::BeginCombo("Entity set",e.entitySet.empty()?"Base":e.entitySet.c_str())) {
                if(ImGui::Selectable("Base",e.entitySet.empty())) {p.Checkpoint(); e.entitySet.clear();}
                for(const auto& set:a.sets) if(ImGui::Selectable(set.c_str(),e.entitySet==set)) {
                    p.Checkpoint(); e.entitySet=set;
                }
                ImGui::EndCombo();
            }
        }
        ImGui::Text("%zu children | %zu collisions",tree.children[s.index].size(),tree.ownedCollisions[s.index].size());
        bool hidden=e.hidden;
        if(ImGui::Checkbox("Hidden",&hidden)) { p.Checkpoint(); e.hidden=hidden; checked=false; w.ClearSelection(); }
        ImGui::BeginDisabled(e.model<0 || e.hidden || e.removed);
        if(ImGui::Button("Select in viewport")) {
            if(e.model>=0 && !e.hidden && !e.removed) w.SelectEntity((int)w.entityCount()+s.index);
        }
        ImGui::SameLine();
        if(ImGui::Button("Focus")) {
            auto b=w.BoundsFor((int)w.entityCount()+s.index);
            editor::Vec lo={1e30f,1e30f,1e30f},hi={-1e30f,-1e30f,-1e30f};
            for(int n=0;n<8;++n) {
                editor::Vec v{}; for(int k=0;k<3;++k) v[k]=(n&(1<<k))?b.bmax[k]:b.bmin[k];
                v=editor::TransformPoint(e.matrix,v);
                for(int k=0;k<3;++k) {lo[k]=std::min(lo[k],v[k]); hi[k]=std::max(hi[k],v[k]);}
            }
            editor::Vec center{},half{};
            for(int k=0;k<3;++k) {center[k]=(lo[k]+hi[k])*.5f; half[k]=(hi[k]-lo[k])*.5f;}
            float d=std::clamp(std::sqrt(editor::Dot(half,half))*2.8f,4.f,1000.f);
            w.SetCamera(center[0]-cosf(w.pitch)*cosf(w.yaw)*d,center[1]-cosf(w.pitch)*sinf(w.yaw)*d,
                        center[2]-sinf(w.pitch)*d,w.yaw*57.2957795f,w.pitch*57.2957795f);
        }
        ImGui::EndDisabled();
        ImGui::TextWrapped("Interior: %s",e.interior.empty()?"None":e.interior.c_str());
        ImGui::TextWrapped("Collision: %s",e.collision.empty()?"None":e.collision.c_str());
    } else if(s.kind==Kind::Collision && s.index>=0 && (size_t)s.index<p.collisions.size()) {
        auto& c=p.collisions[s.index];
        ImGui::TextWrapped("%s",c.name.c_str());
        ImGui::Text("Owner %d | Material %u",c.owner,c.material);
        matrix(c.transform);
        if(c.geometry) ImGui::Text("%zu vertices | %zu triangles",c.geometry->vertices.size(),c.geometry->indices.size()/3);
        if(ImGui::Button("Select collision")) {
            w.ClearSelection(); collision_ui::Selected()=s.index; collision_ui::Mode()=1;
        }
    } else if((s.kind==Kind::Interior || s.kind==Kind::Room || s.kind==Kind::Portal) && s.index>=0 && (size_t)s.index<p.interiors.size()) {
        auto& a=p.interiors[s.index];
        ImGui::TextWrapped("%s",a.name.c_str());
        if(s.kind==Kind::Interior) {
            matrix(a.world); ImGui::Text("%zu rooms | %zu portals | %zu sets",a.rooms.size(),a.portals.size(),a.sets.size());
        } else if(s.kind==Kind::Room) {
            for(auto& r:a.rooms) if(r.id==s.key) {matrix(editor::RoomWorld(a,r)); ImGui::Text("Half extents %.2f %.2f %.2f",r.half[0],r.half[1],r.half[2]);}
        } else {
            for(auto& t:a.portals) if(t.id==s.key) ImGui::TextWrapped("Front %s | Back %s",t.front.c_str(),t.back.c_str());
        }
        if(ImGui::Button("Edit interior")) RequestEditor(Kind::Interior,a.id);
    } else if(s.kind==Kind::Archetype) {
        for(auto& a:p.archetypes) if(a.id==s.key) {
            ImGui::TextWrapped("%s",a.name.c_str()); ImGui::TextWrapped("Model: %s",a.model.c_str());
            ImGui::TextWrapped("Collision: %s",a.collision.c_str()); ImGui::Text("LOD %.2f | Flags %u",a.lodDistance,a.flags);
            if(ImGui::Button("Edit archetype")) RequestEditor(Kind::Archetype,a.id);
        }
    } else if(s.kind==Kind::Asset) {
        for(const auto& a:p.assets) if(a->id==s.key) {
            ImGui::TextWrapped("%s",a->name.c_str());
            ImGui::TextWrapped("%s",a->source.c_str());
            ImGui::Text("%zu material parts",a->parts.size());
            if(ImGui::Button("Edit asset")) RequestEditor(Kind::Asset,a->id);
            for(const auto& part:a->parts) ImGui::TextWrapped("%s | %zu triangles",part.material.c_str(),part.indices.size()/3);
            break;
        }
    } else if(s.kind==Kind::Model || s.kind==Kind::InteriorRef || s.kind==Kind::CollisionRef) {
        ImGui::TextWrapped("%s",s.key.c_str());
        const auto& map=s.kind==Kind::Model?tree.models:s.kind==Kind::InteriorRef?tree.interiorRefs:tree.collisionRefs;
        auto it=map.find(s.key);
        if(it!=map.end()) for(int i:it->second) { ImGui::PushID(i); EntityRow(p,i); ImGui::PopID(); }
    } else ImGui::TextDisabled("Select a project resource.");
    if(checked && ImGui::CollapsingHeader("Validation results")) {
        for(size_t j=0;j<issues.size();++j) {
            auto& issue=issues[j]; ImGui::PushID((int)j);
            const char* type=issue.kind==editor::ProjectIssue::Entity?"Entity ":issue.kind==editor::ProjectIssue::Collision?"Collision ":issue.kind==editor::ProjectIssue::Archetype?"Archetype ":"Interior ";
            std::string label=type+std::to_string(issue.index)+": "+issue.message;
                        if(ImGui::Selectable(label.c_str())) {
                if(issue.kind==editor::ProjectIssue::Entity) Pick(Kind::Entity,(int)issue.index);
                else if(issue.kind==editor::ProjectIssue::Collision) Pick(Kind::Collision,(int)issue.index);
                else if(issue.kind==editor::ProjectIssue::Archetype && issue.index<p.archetypes.size()) PickRef(Kind::Archetype,p.archetypes[issue.index].id);
                else if(issue.kind==editor::ProjectIssue::Interior) ImGui::TextWrapped("Inspect the Interior editor.");
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}
inline void DrawEditors(WorldView& w) {
    auto& p=w.project;
    auto& s=Selected();
    static char importPath[512]{},exportPath[512]{};
    static std::string assetError;
    auto request=EditorRequest(); EditorRequest()={};
    if(request.kind==Kind::Asset) s={Kind::Asset,-1,request.key};
    if(request.kind==Kind::Archetype) s={Kind::Archetype,-1,request.key};
    if(request.kind==Kind::Asset) ImGui::SetNextItemOpen(true);
    if(ImGui::CollapsingHeader("Model assets")) {
        ImGui::SetNextItemWidth(-150);
        ImGui::InputTextWithHint("##importpath","Model file path",importPath,sizeof importPath);
        ImGui::SameLine();
        if(ImGui::Button("Browse")) {
            wchar_t file[32768]{};
            OPENFILENAMEW dlg={sizeof dlg}; dlg.hwndOwner=g_hwnd; dlg.lpstrFile=file; dlg.nMaxFile=32768;
            dlg.lpstrFilter=L"Model files\0*.obj;*.gltf;*.glb;*.lwresource\0All files\0*.*\0";
            dlg.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
            if(GetOpenFileNameW(&dlg)) {
                auto path=Utf8(file);
                if(path.size()<sizeof importPath) strcpy_s(importPath,path.c_str());
                else assetError="Model path is too long for this field.";
            }
        }
        ImGui::SameLine();
        if(ImGui::Button("Import")) {
            if(importPath[0]) Imports().Add(std::filesystem::u8path(importPath));
        }
        if(!Imports().status.empty()) ImGui::TextWrapped("%s",Imports().status.c_str());
        ImGui::TextDisabled("Local OBJ, glTF, GLB or LWResource");
        if(!w.projectUploads.empty())
            ImGui::TextDisabled("Preparing %zu project mesh upload(s)",w.projectUploads.size());
        for(auto& a:p.assets) {
            ImGui::PushID(a->id.c_str());
            if(ImGui::Selectable(a->name.c_str(),s.kind==Kind::Asset && s.key==a->id)) PickRef(Kind::Asset,a->id);
            ImGui::PopID();
        }
        if(s.kind==Kind::Asset) for(auto& a:p.assets) if(a->id==s.key) {
            static char rename[256]{};
            static std::string renameId;
            if(renameId!=a->id) {renameId=a->id; snprintf(rename,sizeof rename,"%s",a->name.c_str());}
            ImGui::InputText("Asset name",rename,sizeof rename);
            if(ImGui::Button("Rename asset") && rename[0]) {
                auto copy=std::make_shared<editor::ModelAsset>(*a); copy->name=rename;
                p.Checkpoint(); a=copy; renameId.clear();
            }
            ImGui::SameLine();
            if(ImGui::Button("Duplicate asset")) {
                auto copy=std::make_shared<editor::ModelAsset>(*a);
                copy->id=std::to_string(GetTickCount64())+"-copy"; copy->name+=" copy";
                while(std::any_of(p.assets.begin(),p.assets.end(),[&](const auto& x){return x->id==copy->id;})) copy->id+="x";
                w.PruneProjectAssets();
                if(w.InstallProjectAsset(*copy)>=0) {
                    p.Checkpoint(); p.assets.push_back(copy); s={Kind::Asset,-1,copy->id}; break;
                } else assetError="GPU asset budget exceeded";
            }
            // Material edits create a new asset revision so undo retains the old GPU mesh.
            static std::string materialId;
            static std::vector<MaterialDraft> materialDraft;
            static int partIndex=0;
            if(materialId!=a->id) {
                materialId=a->id; materialDraft.clear(); partIndex=0;
                for(const auto& part:a->parts) materialDraft.emplace_back(part);
            }
            if(!materialDraft.empty()) {
                partIndex=std::clamp(partIndex,0,(int)materialDraft.size()-1);
                ImGui::SeparatorText("Material editor");
                ImGui::SliderInt("Material slot",&partIndex,0,(int)materialDraft.size()-1);
                auto& mat=materialDraft[partIndex];
                auto field=[](const char* label,std::string& value) {
                    if(editor::ImageDataUri(value)) {
                        ImGui::PushID(label);
                        ImGui::Text("%s: embedded image (%zu bytes)",label,value.size());
                        ImGui::SameLine(); if(ImGui::SmallButton("Clear")) value.clear();
                        ImGui::PopID(); return;
                    }
                    char b[1024]; snprintf(b,sizeof b,"%s",value.c_str());
                    if(ImGui::InputText(label,b,sizeof b)) value=b;
                };
                field("Material assignment",mat.material);
                ImGui::ColorEdit4("Base color",mat.baseColor.data());
                ImGui::SliderFloat("Metallic",&mat.metallic,0,1);
                ImGui::SliderFloat("Roughness",&mat.roughness,0,1);
                field("Diffuse texture",mat.textureReference);
                field("Normal texture",mat.normalTexture);
                field("Roughness texture",mat.roughnessTexture);
                field("Metallic texture",mat.metallicTexture);
                static GpuTex preview;
                static std::string previewPath;
                static uint64_t embeddedPreview=0;
                if(ImGui::TreeNode("Texture previews")) {
                    int slot=0;
                    for(auto* path:{&mat.textureReference,&mat.normalTexture,&mat.roughnessTexture,&mat.metallicTexture}) {
                        const char* names[]={"Diffuse","Normal","Roughness","Metallic"};
                        ImGui::PushID(slot);
                        ImGui::BeginDisabled(path->empty());
                        if(ImGui::Button(names[slot])) {
                            preview.Release(); previewPath.clear();
                            project_tex::Release(embeddedPreview); embeddedPreview=0;
                            if(editor::ImageDataUri(*path)) {
                                embeddedPreview=project_tex::AcquireData(*path,slot==0);
                                previewPath="Embedded image";
                            } else {
                                auto file=std::filesystem::u8path(*path);
                                if(LoadTexturePreview(file,preview)) previewPath=*path;
                                else assetError="Could not decode texture preview";
                            }
                        }
                        ImGui::EndDisabled(); ImGui::PopID(); ImGui::SameLine(); ++slot;
                    }
                    ImGui::NewLine();
                    if(preview.srv) {ImGui::TextWrapped("%s",previewPath.c_str()); ImGui::Image(preview.Ref(),ImVec2((float)preview.w,(float)preview.h));}
                    if(embeddedPreview) {
                        auto* srv=project_tex::Get(embeddedPreview);
                        if(srv) {ImGui::TextUnformatted("Embedded image"); ImGui::Image(ImTextureRef((ImTextureID)(intptr_t)srv),ImVec2(256,256));}
                        else ImGui::TextUnformatted("Loading embedded image or unavailable");
                    }
                    if(ImGui::Button("Close preview")) {preview.Release(); previewPath.clear(); project_tex::Release(embeddedPreview); embeddedPreview=0;}
                    ImGui::TreePop();
                }
                for(const auto* path:{&mat.textureReference,&mat.normalTexture,&mat.roughnessTexture,&mat.metallicTexture}) {
                    if(!path->empty() && !editor::ImageDataUri(*path) && path->find("://")==std::string::npos) {
                        std::error_code ec;
                        if(!std::filesystem::exists(std::filesystem::u8path(*path),ec))
                            ImGui::TextWrapped("Texture not found at current path: %s",path->c_str());
                    }
                }
                const char* modes[]={"OPAQUE","MASK","BLEND"};
                if(ImGui::BeginCombo("Alpha mode",mat.alphaMode.c_str())) {
                    for(auto mode:modes) if(ImGui::Selectable(mode,mat.alphaMode==mode)) mat.alphaMode=mode;
                    ImGui::EndCombo();
                }
                ImGui::SliderFloat("Alpha cutoff",&mat.alphaCutoff,0,1);
                if(ImGui::Button("Apply materials")) {
                    try {
                        auto updated=std::make_shared<editor::ModelAsset>(*a);
                        static unsigned serial=0;
                        updated->id=std::to_string(GetTickCount64())+"-mat-"+std::to_string(++serial);
                        for(size_t k=0;k<updated->parts.size();++k) {
                            auto& dst=updated->parts[k]; const auto& src=materialDraft[k];
                            dst.material=src.material; dst.textureReference=src.textureReference;
                            dst.normalTexture=src.normalTexture; dst.roughnessTexture=src.roughnessTexture;
                            dst.metallicTexture=src.metallicTexture; dst.alphaMode=src.alphaMode;
                            dst.alphaCutoff=src.alphaCutoff; dst.baseColor=src.baseColor;
                            dst.metallic=src.metallic; dst.roughness=src.roughness;
                        }
                        editor::ValidateAsset(*updated);
                        w.PruneProjectAssets();
                        int model=w.InstallProjectAsset(*updated);
                        if(model<0) throw std::runtime_error("Material preview upload exceeded the asset budget");
                        auto oldPath="project://"+a->id, newPath="project://"+updated->id;
                        p.Checkpoint();
                        for(auto& e:p.items) if(e.path==oldPath) {e.path=newPath; e.model=model;}
                        for(auto& ar:p.archetypes) if(ar.model==oldPath) ar.model=newPath;
                        a=updated; s={Kind::Asset,-1,updated->id}; materialId.clear(); assetError.clear();
                    } catch(const std::exception& e) {assetError=e.what();}
                }
                ImGui::TextDisabled("Viewport supports diffuse, normal, roughness, metallic and alpha settings.");
            }
            if(ImGui::Button("Place in world")) {
                int model=w.InstallProjectAsset(*a);
                if(model>=0) {
                    editor::Item q; q.model=model; q.path="project://"+a->id; q.matrix=editor::Identity();
                    q.matrix[3]=w.cam[0]+cosf(w.pitch)*cosf(w.yaw)*10;
                    q.matrix[7]=w.cam[1]+cosf(w.pitch)*sinf(w.yaw)*10;
                    q.matrix[11]=w.cam[2]+sinf(w.pitch)*10;
                    p.Checkpoint(); p.items.push_back(q);
                    w.SelectEntity((int)(w.entityCount()+p.items.size()-1));
                } else assetError="Could not upload model";
            }
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##exportpath","Output file path",exportPath,sizeof exportPath);
            if(ImGui::Button("Export LWResource")) {
                try { editor::WriteProjectResource(*a,std::filesystem::u8path(exportPath)); assetError.clear(); }
                catch(const std::exception& e) { assetError=e.what(); }
            }
            ImGui::SameLine();
            if(ImGui::Button("Export model")) {
                try {
                    auto dest=std::filesystem::u8path(exportPath);
                    if(std::filesystem::exists(dest)) throw std::runtime_error("Choose a new file");
                    if(dest.extension()==L".glb") editor::ExportGlb(*a,dest);
                    else if(dest.extension()==L".gltf") editor::ExportGltf(*a,dest);
                    else if(dest.extension()==L".obj") editor::ExportObj(*a,dest);
                    else throw std::runtime_error("Use .obj, .gltf or .glb");
                    assetError.clear();
                } catch(const std::exception& e) { assetError=e.what(); }
            }
            break;
        }
        if(!assetError.empty()) ImGui::TextWrapped("%s",assetError.c_str());
    }
    if(request.kind==Kind::Archetype) ImGui::SetNextItemOpen(true);
    if(ImGui::CollapsingHeader("Archetype editor")) {
        static char newName[128]="New archetype",modelPath[512]{};
        ImGui::InputText("Name",newName,sizeof newName);
        ImGui::InputText("Model path",modelPath,sizeof modelPath);
        if(ImGui::BeginCombo("Project asset","Choose model")) {
            for(const auto& a:p.assets) {
                if(ImGui::Selectable((a->name+" ["+a->id+"]").c_str()))
                    snprintf(modelPath,sizeof modelPath,"project://%s",a->id.c_str());
            }
            ImGui::EndCombo();
        }
        if(ImGui::Button("Create archetype") && newName[0] && modelPath[0]) {
            editor::Archetype a; a.id=std::to_string(GetTickCount64());
            while(std::any_of(p.archetypes.begin(),p.archetypes.end(),[&](const auto& q){return q.id==a.id;})) a.id+="x";
            a.name=newName; a.model=modelPath;
            p.Checkpoint(); p.archetypes.push_back(a); PickRef(Kind::Archetype,a.id);
        }
        for(const auto& a:p.archetypes) {
            ImGui::PushID(a.id.c_str());
            if(ImGui::Selectable(a.name.c_str(),s.kind==Kind::Archetype && s.key==a.id)) PickRef(Kind::Archetype,a.id);
            ImGui::PopID();
        }
        if(s.kind==Kind::Archetype) for(size_t i=0;i<p.archetypes.size();++i) if(p.archetypes[i].id==s.key) {
            if(ImGui::Button("Duplicate archetype")) {
                auto copy=p.archetypes[i]; copy.id=std::to_string(GetTickCount64())+"-copy"; copy.name+=" copy";
                while(std::any_of(p.archetypes.begin(),p.archetypes.end(),[&](const auto& x){return x.id==copy.id;})) copy.id+="x";
                p.Checkpoint(); p.archetypes.push_back(copy); s={Kind::Archetype,-1,copy.id}; break;
            }
            static editor::Archetype draft; static std::string draftId;
            if(draftId!=s.key || request.kind==Kind::Archetype) {draft=p.archetypes[i]; draftId=s.key;}
            auto edit=[](const char* label,std::string& value) {
                char b[512]; snprintf(b,sizeof b,"%s",value.c_str());
                if(ImGui::InputText(label,b,sizeof b)) value=b;
            };
            edit("Archetype name",draft.name); edit("Resource model",draft.model); edit("Collision reference",draft.collision);
            ImGui::DragFloat3("Bounds min",draft.boundsMin.data(),.1f);
            ImGui::DragFloat3("Bounds max",draft.boundsMax.data(),.1f);
            ImGui::DragFloat3("Sphere center",draft.sphereCenter.data(),.1f);
            ImGui::DragFloat("Sphere radius",&draft.sphereRadius,.1f,.001f,1e6f);
            ImGui::DragFloat("LOD distance",&draft.lodDistance,1,.01f,1e7f);
            ImGui::InputScalar("Flags",ImGuiDataType_U32,&draft.flags);
            auto resolve=[&](const std::string& path) {
                for(size_t m=0;m<w.models().size();++m) if(w.models()[m].path==path) return (int)m;
                return -1;
            };
            int model=resolve(draft.model);
            if(ImGui::Button("Fit bounds to model") && model>=0 && w.models()[model].boundsValid) {
                auto& m=w.models()[model]; float r=0;
                for(int k=0;k<3;++k) {
                    draft.boundsMin[k]=m.boundsMin[k]; draft.boundsMax[k]=m.boundsMax[k];
                    draft.sphereCenter[k]=(m.boundsMin[k]+m.boundsMax[k])*.5f;
                    float h=(m.boundsMax[k]-m.boundsMin[k])*.5f; r+=h*h;
                }
                draft.sphereRadius=std::max(.001f,std::sqrt(r));
            }
            bool valid=editor::ValidArchetype(draft) && model>=0;
            if(!valid) ImGui::TextWrapped("Check model reference and bounds before applying.");
            ImGui::BeginDisabled(!valid);
            if(ImGui::Button("Apply archetype")) {
                p.Checkpoint(); p.archetypes[i]=draft;
                for(auto& e:p.items) if(e.archetype==draft.id) { e.path=draft.model; e.model=model; e.collision=draft.collision; }
            }
            ImGui::SameLine();
            if(ImGui::Button("Place archetype")) {
                editor::Item q; q.archetype=draft.id; q.path=draft.model; q.model=model; q.collision=draft.collision; q.matrix=editor::Identity();
                q.matrix[3]=w.cam[0]+cosf(w.pitch)*cosf(w.yaw)*10;
                q.matrix[7]=w.cam[1]+cosf(w.pitch)*sinf(w.yaw)*10;
                q.matrix[11]=w.cam[2]+sinf(w.pitch)*10;
                p.Checkpoint(); p.items.push_back(q); w.SelectEntity((int)(w.entityCount()+p.items.size()-1));
            }
            ImGui::EndDisabled();
            if(ImGui::Button("Reset draft")) draft=p.archetypes[i];
            break;
        }
    }
    if(request.kind==Kind::Interior) ImGui::SetNextItemOpen(true);
    if(ImGui::CollapsingHeader("Interior editor")) { if(request.kind==Kind::Interior) interior_ui::Open(request.key); interior_ui::Draw(w); }

}
inline void Draw(WorldView& w) {
    if(ImGui::BeginTabBar("projectviews",ImGuiTabBarFlags_FittingPolicyScroll)) {
        if(ImGui::BeginTabItem("Explorer")) { DrawExplorer(w); ImGui::EndTabItem(); }
        if(ImGui::BeginTabItem("Editors",nullptr,std::exchange(OpenEditors(),false)?ImGuiTabItemFlags_SetSelected:0)) {
            ImGui::BeginChild("projecteditors");
            DrawEditors(w);
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}
}
