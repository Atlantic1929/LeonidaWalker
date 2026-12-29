#pragma once
namespace interior_ui {
inline std::string Id(const char* prefix) {
    static unsigned long long n=0; return std::string(prefix)+std::to_string(GetTickCount64())+"-"+std::to_string(++n);
}
inline void StringField(const char* label,std::string& value) {
    char b[256]; snprintf(b,sizeof b,"%s",value.c_str()); if(ImGui::InputText(label,b,sizeof b)) value=b;
}
inline bool RoomChoice(const char* label,const editor::Interior& a,std::string& id) {
    bool changed=false;
    if(ImGui::BeginCombo(label,id.empty()?"Choose room":id.c_str())) {
        for(const auto& r:a.rooms) if(ImGui::Selectable((r.name+" ["+r.id+"]").c_str(),id==r.id)) {id=r.id; changed=true;}
        ImGui::EndCombo();
    }
    return changed;
}
inline void PositionField(const char* label,editor::Matrix& m) {
    float p[]={m[3],m[7],m[11]}; if(ImGui::DragFloat3(label,p,.1f)) {m[3]=p[0];m[7]=p[1];m[11]=p[2];}
}
inline void TransformField(const char* label,editor::Matrix& m) {
    ImGui::PushID(label); ImGui::TextUnformatted(label);
    float pos[3],rot[3],scale[3]; world_editor_ui::Decompose(m.data(),pos,rot,scale);
    bool changed=ImGui::DragFloat3("Position",pos,.1f);
    changed |= ImGui::DragFloat3("Rotation",rot,.5f);
    changed |= ImGui::DragFloat3("Scale",scale,.01f,.001f,1000);
    if(changed) world_editor_ui::Compose(m.data(),pos,rot,scale);
    ImGui::PopID();
}
inline std::string& OpenRequest() { static std::string id; return id; }
inline void Open(const std::string& id) { OpenRequest()=id; }
inline void Draw(WorldView& w) {
    auto& p=w.project;
    static std::string selected, draftId, placeRoom, placeSet;
    static editor::Interior draft;
    static int roomIndex=0,portalIndex=0,archetypeIndex=0;
    if(!OpenRequest().empty()) {selected=OpenRequest(); draftId.clear(); OpenRequest().clear();}
    if(ImGui::Button("Create interior")) {
        editor::Interior a; a.id=Id("interior-"); a.name="Interior";
        a.world[3]=w.cam[0]+cosf(w.yaw)*10; a.world[7]=w.cam[1]+sinf(w.yaw)*10; a.world[11]=w.cam[2];
        editor::Room r; r.id=Id("room-"); r.name="Room"; a.rooms.push_back(r);
        p.Checkpoint(); p.interiors.push_back(a); selected=a.id; draftId.clear();
    }
    for(const auto& a:p.interiors) {
        ImGui::PushID(a.id.c_str());
        if(ImGui::Selectable(a.name.c_str(),selected==a.id)) {selected=a.id; draftId.clear();}
        ImGui::PopID();
    }
    for(size_t i=0;i<p.interiors.size();++i) if(p.interiors[i].id==selected) {
        if(ImGui::Button("Duplicate interior")) {
            auto copy=p.interiors[i]; auto oldId=copy.id;
            copy.id=Id("interior-"); copy.name+=" copy"; copy.world[3]+=10;
            p.Checkpoint();
            std::unordered_map<int,int> slots;
            size_t count=p.items.size();
            for(size_t j=0;j<count;++j) if(p.items[j].interior==oldId) {
                auto e=p.items[j]; e.interior=copy.id; e.source=-1; e.signature=0; e.matrix[3]+=10;
                slots[(int)j]=(int)p.items.size(); p.items.push_back(e);
            }
            for(auto [oldSlot,newSlot]:slots) {
                auto& e=p.items[newSlot]; auto parent=slots.find(e.parent);
                e.parent=parent==slots.end()?-1:parent->second;
            }
            count=p.collisions.size();
            for(size_t j=0;j<count;++j) {
                auto c=p.collisions[j]; auto owner=slots.find(c.owner);
                if(owner!=slots.end()) {
                    c.owner=owner->second;
                    if(c.interior==oldId) c.interior=copy.id;
                    p.collisions.push_back(c);
                }
                else if(c.owner<0 && c.interior==oldId) {
                    c.interior=copy.id; c.transform[3]+=10; p.collisions.push_back(c);
                }
            }
            selected=copy.id; draftId.clear(); p.interiors.push_back(std::move(copy)); return;
        }
        if(draftId!=selected) {draft=p.interiors[i]; draftId=selected; roomIndex=portalIndex=0;}
        StringField("Interior name",draft.name); TransformField("Interior transform",draft.world);
        ImGui::Checkbox("Show room and portal guides",&w.showInteriorGuides);
        ImGui::Checkbox("Show portal normals",&w.showPortalNormals);
        if(ImGui::TreeNode("Room adjacency")) {
            for(const auto& r:draft.rooms) {
                ImGui::Text("%s",r.name.c_str());
                for(const auto& t:draft.portals) if(t.front==r.id || t.back==r.id)
                    ImGui::BulletText("%s -> %s",t.id.c_str(),(t.front==r.id?t.back:t.front).c_str());
            }
            ImGui::TreePop();
        }
        if(ImGui::Button("Add room")) { editor::Room r; r.id=Id("room-"); r.name="Room "+std::to_string(draft.rooms.size()+1); draft.rooms.push_back(r); roomIndex=(int)draft.rooms.size()-1; }
        if(!draft.rooms.empty()) {
            roomIndex=std::clamp(roomIndex,0,(int)draft.rooms.size()-1);
            if(ImGui::BeginCombo("Room",draft.rooms[roomIndex].name.c_str())) {
                for(size_t j=0;j<draft.rooms.size();++j) if(ImGui::Selectable(draft.rooms[j].name.c_str(),roomIndex==(int)j)) roomIndex=(int)j;
                ImGui::EndCombo();
            }
            auto& r=draft.rooms[roomIndex]; StringField("Room name",r.name);
            TransformField("Room-local transform",r.local);
            ImGui::DragFloat3("Room half extents",r.half.data(),.1f,.001f,1e5f);
            ImGui::ColorEdit3("Preview light color",r.lightColor.data());
            ImGui::DragFloat("Preview light intensity",&r.lightIntensity,.05f,0,100);
            ImGui::DragFloat("Preview light radius",&r.lightRadius,.1f,.01f,10000);
        }
        if(draft.rooms.size()>=2 && ImGui::Button("Add portal")) {
            editor::Portal t; t.id=Id("portal-"); t.front=draft.rooms[0].id; t.back=draft.rooms[1].id;
            draft.portals.push_back(t); portalIndex=(int)draft.portals.size()-1;
        }
        if(!draft.portals.empty()) {
            portalIndex=std::clamp(portalIndex,0,(int)draft.portals.size()-1);
            if(ImGui::BeginCombo("Portal",draft.portals[portalIndex].id.c_str())) {
                for(size_t j=0;j<draft.portals.size();++j) if(ImGui::Selectable(draft.portals[j].id.c_str(),portalIndex==(int)j)) portalIndex=(int)j;
                ImGui::EndCombo();
            }
            auto& t=draft.portals[portalIndex]; RoomChoice("Front room",draft,t.front); RoomChoice("Back room",draft,t.back);
            for(int j=0;j<4;++j) {ImGui::PushID(j); ImGui::DragFloat3("Vertex (interior local)",t.vertices[j].data(),.1f); ImGui::PopID();}
            if(ImGui::Button("Remove portal")) {draft.portals.erase(draft.portals.begin()+portalIndex); portalIndex=0;}
        }
        static char setName[128]{};
        ImGui::InputText("Entity set name",setName,sizeof setName); ImGui::SameLine();
        if(ImGui::Button("Add set") && setName[0] && std::find(draft.sets.begin(),draft.sets.end(),setName)==draft.sets.end()) draft.sets.emplace_back(setName);
        bool valid=editor::ValidInterior(draft);
        ImGui::BeginDisabled(!valid);
        if(ImGui::Button("Apply interior")) {
            auto old=p.interiors[i]; p.Checkpoint();
            for(auto& e:p.items) if(e.interior==old.id) {
                for(auto& r:old.rooms) if(r.id==e.room) for(auto& nr:draft.rooms) if(nr.id==r.id) {
                    editor::Matrix inv;
                    if(editor::Inverse(editor::RoomWorld(old,r),inv)) e.matrix=editor::Multiply(editor::Multiply(editor::RoomWorld(draft,nr),inv),e.matrix);
                }
            }
            for(auto& c:p.collisions) if(c.owner<0 && c.interior==old.id) {
                for(auto& r:old.rooms) if(r.id==c.room) for(auto& nr:draft.rooms) if(nr.id==r.id) {
                    editor::Matrix inv;
                    if(editor::Inverse(editor::RoomWorld(old,r),inv)) c.transform=editor::Multiply(editor::Multiply(editor::RoomWorld(draft,nr),inv),c.transform);
                }
            }
            for(auto& e:p.items) if(e.interior==old.id && !e.entitySet.empty() &&
                std::find(draft.sets.begin(),draft.sets.end(),e.entitySet)==draft.sets.end()) e.entitySet.clear();
            p.interiors[i]=draft;
        }
        ImGui::EndDisabled();
        if(!valid) ImGui::TextWrapped("Check room bounds and portal room connections.");
        if(ImGui::Button("Reset interior draft")) draft=p.interiors[i];
        const auto& a=p.interiors[i];
        static int setIndex=0;
        static char renameSet[128]{};
        if(!a.sets.empty() && ImGui::TreeNode("Manage entity sets")) {
            setIndex=std::clamp(setIndex,0,(int)a.sets.size()-1);
            if(ImGui::BeginCombo("Set",a.sets[setIndex].c_str())) {
                for(size_t j=0;j<a.sets.size();++j) if(ImGui::Selectable(a.sets[j].c_str(),setIndex==(int)j)) setIndex=(int)j;
                ImGui::EndCombo();
            }
            ImGui::InputText("New set name",renameSet,sizeof renameSet);
            bool unique=renameSet[0] && std::find(a.sets.begin(),a.sets.end(),renameSet)==a.sets.end();
            ImGui::BeginDisabled(!unique);
            bool rename=ImGui::Button("Rename set");
            ImGui::EndDisabled(); ImGui::SameLine();
            bool remove=ImGui::Button("Remove set");
            ImGui::TreePop();
            if(rename || remove) {
                auto old=a.sets[setIndex]; p.Checkpoint();
                for(auto& e:p.items) if(e.interior==a.id && e.entitySet==old) e.entitySet=rename?renameSet:"";
                if(rename) p.interiors[i].sets[setIndex]=renameSet;
                else p.interiors[i].sets.erase(p.interiors[i].sets.begin()+setIndex);
                renameSet[0]=0; draftId.clear(); return;
            }
        }
        ImGui::Separator();
        ImGui::DragFloat("Viewport snap (m)",&w.interiorSnap,.01f,0,100);
        auto startTool=[&](int mode) {
            w.toolInterior=a.id; w.interiorTool=mode; w.showInteriorGuides=true;
            if(roomIndex>=0 && roomIndex<(int)a.rooms.size()) w.toolRoom=a.rooms[roomIndex].id;
            if(portalIndex>=0 && portalIndex<(int)a.portals.size()) w.toolPortal=a.portals[portalIndex].id;
        };
        if(ImGui::Button("Edit room bounds in viewport") && roomIndex<(int)a.rooms.size()) startTool(1);
        ImGui::BeginDisabled(portalIndex>=(int)a.portals.size());
        if(ImGui::Button("Edit portal vertices in viewport")) startTool(2);
        ImGui::EndDisabled();
        ImGui::BeginDisabled(a.rooms.size()<2);
        if(ImGui::Button("Place portal in viewport")) startTool(3);
        ImGui::EndDisabled();
        if(w.interiorTool && w.toolInterior==a.id) {
            ImGui::TextWrapped("Drag cyan handles in the viewport. Portal placement uses the interior local XY plane.");
            if(ImGui::Button("Finish viewport editing")) {w.interiorTool=0; w.editorDragging=false;}
        }
        if(std::none_of(a.rooms.begin(),a.rooms.end(),[&](const auto& r){return r.id==placeRoom;})) placeRoom=a.rooms.empty()?"":a.rooms.front().id;
        if(std::find(a.sets.begin(),a.sets.end(),placeSet)==a.sets.end()) placeSet.clear();
        RoomChoice("Placement room",a,placeRoom);
        if(ImGui::BeginCombo("Visible set",placeSet.empty()?"Base only":placeSet.c_str())) {
            if(ImGui::Selectable("Base only")) placeSet.clear();
            for(auto& set:a.sets) if(ImGui::Selectable(set.c_str(),set==placeSet)) placeSet=set;
            ImGui::EndCombo();
        }
        bool isolated=w.isolatedInterior==a.id;
        if(ImGui::Checkbox("Isolate interior / room",&isolated)) {
            w.isolatedInterior=isolated?a.id:""; w.isolatedRoom=isolated?placeRoom:""; w.visibleEntitySet=placeSet;
        }
        if(isolated) {w.isolatedRoom=placeRoom; w.visibleEntitySet=placeSet;}
        bool light=w.previewInteriorLight && w.previewLightInterior==a.id;
        if(ImGui::Checkbox("Preview room light (applied settings)",&light)) {
            w.previewInteriorLight=light; w.previewLightInterior=light?a.id:"";
        }
        if(light) w.previewLightRoom=placeRoom;
        if(!placeRoom.empty() && ImGui::BeginCombo("Room collision","Associate project collision")) {
            for(size_t j=0;j<p.collisions.size();++j) {
                auto& c=p.collisions[j]; if(c.owner>=0) continue;
                if(ImGui::Selectable((c.name+" ["+std::to_string(j)+"]").c_str())) {
                    p.Checkpoint(); c.interior=a.id; c.room=placeRoom;
                }
            }
            ImGui::EndCombo();
        }
        if(!p.archetypes.empty() && !a.rooms.empty()) {
            archetypeIndex=std::clamp(archetypeIndex,0,(int)p.archetypes.size()-1);
            if(ImGui::BeginCombo("Place archetype",p.archetypes[archetypeIndex].name.c_str())) {
                for(size_t j=0;j<p.archetypes.size();++j) if(ImGui::Selectable(p.archetypes[j].name.c_str(),archetypeIndex==(int)j)) archetypeIndex=(int)j;
                ImGui::EndCombo();
            }
            if(ImGui::Button("Place in room")) {
                auto& ar=p.archetypes[archetypeIndex]; int model=-1;
                for(size_t j=0;j<w.models().size();++j) if(w.models()[j].path==ar.model) {model=(int)j;break;}
                for(auto& r:a.rooms) if(r.id==placeRoom && model>=0) {
                    editor::Item q; q.model=model; q.path=ar.model; q.archetype=ar.id; q.collision=ar.collision;
                    q.interior=a.id; q.room=r.id; q.entitySet=placeSet; q.matrix=editor::RoomWorld(a,r);
                    p.Checkpoint(); p.items.push_back(q); w.SelectEntity((int)(w.entityCount()+p.items.size()-1)); break;
                }
            }
        }
        break;
    }
}
}
