// World: the panel on the right (options, info, places, what was clicked)
#include "app_state.h"

namespace app {
void WearSlider(WorldView& w) {
    ImGui::SetNextItemWidth(130);
    ImGui::SliderFloat("##wear", &w.wear, 0, 1, "Vehicle wear %.2f");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How worn boats, wrecks and car parts look.\nThe game rolls this for each vehicle; the map files do not store it.");
}

static void DrawPicked() {
    WorldView& w = S.world;
    SectionTitle("SELECTED OBJECT");
    if (w.hitSel < 0 || w.hitSel >= (int)w.hits.size()) {
        ImGui::PushTextWrapPos(0); ImGui::TextColored(C_DIM, "Right click an object to see what it is."); ImGui::PopTextWrapPos();
        return;
    }
    const WorldHit& q = w.hits[w.hitSel];
    const WorldModel& m = w.models()[q.model];
    std::string name = ModelLabel(m);
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(C_ACC, "%s", name.c_str());
    ImGui::TextColored(C_DIM, "%s", m.path.c_str());
    ImGui::PopTextWrapPos();
    if (ImGui::Button("Open in Model viewer")) { w.pickNew = true; g_modelRequest = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The Model tab shows it too");
    ImGui::SameLine(); if (ImGui::Button("Copy name")) ImGui::SetClipboardText(name.c_str());
    ImGui::SameLine(); bool clear = ImGui::Button("Clear");
    float sc[3];
    for (int c = 0; c < 3; c++) sc[c] = sqrtf(q.m[c] * q.m[c] + q.m[4 + c] * q.m[4 + c] + q.m[8 + c] * q.m[8 + c]);
    WorldEntity own; const WorldEntity* e = nullptr; if (q.entity >= 0 && q.entity < (int)w.entityCount()) { own = w.Entity(q.entity); e = &own; }
    if (ImGui::BeginTable("picked", 2)) {
        ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed, 80); ImGui::TableSetupColumn("v");
        KV("Type", "%s", !e ? "grass batch plant" : e->hasM && e->lodLevel == 0 ? "a lamp's bulb" : e->hasM ? m.batch ? "instance, batch LOD" : "instance" : e->inside ? "interior" : "map entity");
        if (e) KV("LOD level", "%s", kLodLevelNames[std::clamp((int)e->lodLevel, 0, 6)]);
        if (e && e->group && w.groups && e->group <= w.groups->hashes.size()) {
            const std::string& known = w.groups->names[e->group - 1]; char id[16]; snprintf(id, sizeof id, "#%08x", w.groups->hashes[e->group - 1]);
            KV(e->script ? "Script group" : "Room set", "%s", known.empty() ? id : known.c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(e->script ? e->script == 2 ? "There now, as the states of places say (tab Places); scripts of the game can take it away" : "Not there as places stand now: a script of the game loads it" : "Only there when a script of the game switches this set on");
        }
        if (e && e->script && w.groups && e->group && e->group <= w.groups->layers.size() && !w.groups->layers[e->group - 1].empty()) KV("Layer", "%s", w.groups->layers[e->group - 1].c_str());
        KV("Position", "%.2f, %.2f, %.2f", q.m[3], q.m[7], q.m[11]);
        KV("Rotation", "%.1f\xC2\xB0 about z", atan2f(q.m[4], q.m[0]) * 57.29578f);
        if (fabsf(sc[0] - 1) > 0.005f || fabsf(sc[1] - 1) > 0.005f || fabsf(sc[2] - 1) > 0.005f) KV("Scale", "%.2f, %.2f, %.2f", sc[0], sc[1], sc[2]);
        KV("Size", "%.2f x %.2f x %.2f m", (q.mx[0] - q.mn[0]) * sc[0], (q.mx[1] - q.mn[1]) * sc[1], (q.mx[2] - q.mn[2]) * sc[2]);
        KV("Distance", "%.1f m", q.dist);
        if (e) {
            KV("Drawn", "%.0f to %.0f m", e->nearDist, e->lodDist);
            if (e->children > 0) KV("Children", "%d, within %.0f m", e->children, e->childLod);
            if (e->parent >= 0 && e->parent < (int)w.entityCount())
                if (const int m = w.Entity(e->parent).model; m >= 0) KV("Parent", "%s", ModelLabel(w.models()[m]).c_str());
        }
        KV("Mesh", "LOD %d, %d parts, %.0f KB", q.lod, q.subs, q.bytes / 1024.0);
        KV("", "%d triangles, %d vertices", q.tris, q.verts);
        KV("Clicked", "part %d (%s)", q.sub, q.blend == 1 ? "terrain layers" : q.blend == 2 ? "paint layers" : "one texture");
        if (q.tex) {
            KV("Texture", "%016llx", (unsigned long long)q.tex);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to copy");
            if (ImGui::IsItemClicked()) { char b[24]; snprintf(b, sizeof b, "%016llx", (unsigned long long)q.tex); ImGui::SetClipboardText(b); }
        }
        ImGui::EndTable();
    }
    if (w.hits.size() > 1) {
        ImGui::TextColored(C_DIM, "Also under the cursor:");
        for (int i = 0; i < (int)w.hits.size(); i++) {
            const WorldHit& o = w.hits[i];
            char t[200]; snprintf(t, sizeof t, "%.1f m  %s%s##hit%d", o.dist, ModelLabel(w.models()[o.model]).c_str(), o.soft ? "  (see-through)" : "", i);
            if (ImGui::Selectable(t, i == w.hitSel)) { w.hitSel = i; w.pickNew = true; }
        }
    }
    if (clear) { w.hits.clear(); w.hitSel = -1; w.pickNew = false; }
}

// The world's settings, by what they are about: two columns of boxes, sliders below them
void DrawWorldOptions() {
    WorldView& w = S.world; int col = 0; const float half = ImGui::GetContentRegionAvail().x / 2;
    auto title = [&](const char* t) { col = 0; SectionTitle(t); };
    auto box = [&](const char* label, bool* on, const char* tip) {
        if (col++ & 1) ImGui::SameLine(half); const bool hit = ImGui::Checkbox(label, on);
        if (*tip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tip); return hit;
    };
    auto label = [&](const char* t) { col = 0; ImGui::AlignTextToFramePadding(); ImGui::TextColored(C_DIM, "%s", t); ImGui::SameLine(110); ImGui::SetNextItemWidth(-1); };

    title("MAP");
    box("Interiors", &w.interiors, "Rooms and furniture inside buildings, loaded as you get near");
    box("Rocks and plants", &w.instances, "Instanced rocks, plants and small props");
    box("Grass", &w.grass, "Grass, weeds and ground litter from the maps' grass batches,\nfaded out at the batches' own distances");
    box("Water", &w.water, "The sea, lakes and canals");
    box("Decals", &w.decals, "Blend soft-alpha parts (stains, puddles, tyre marks) over the ground instead of cutting them");
    box("Particles", &w.particlesOn, "Falling and splashing water");

    title("LOADED BY SCRIPTS");
    auto again = [&] { const float c[5] = {w.cam[0], w.cam[1], w.cam[2], w.yaw * 57.29578f, w.pitch * 57.29578f}; memcpy(S.stayAt, c, sizeof c); S.stay = true; LoadWorld(false); };
    static int toggle = getenv("TTPF_TOGGLE_SETS") ? 200 : 0; if (toggle && !w.empty() && !--toggle) { w.yaw += 0.5f; w.roomSets = !w.roomSets; again(); }      // testing aid
    ImGui::BeginDisabled(!S.groups);
    ImGui::SetNextItemWidth(-1); ImGui::Combo("##scripts", &w.scripts, "Only what is always there\0As in a new game\0Every state at once\0");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Parts of the map that the game loads and drops: for missions, races and events, and for the states of a\nplace (intact, burnt ..). As in a new game: each place in the state the game's own files give it at first.\nEvery state at once: things stand in each other.");
    ImGui::EndDisabled(); col = 0;
    ImGui::BeginDisabled(!S.groups || S.worldLoading);
    if (box("Other furniture in rooms", &w.roomSets, "The sets of furniture that scripts switch on in rooms (stages of a story, shops, damage). All of them at\nonce, so they stand in each other. Loads the map again and takes some 300 MB more memory.\nThe lamps of these sets are not lit.")) again();
    ImGui::EndDisabled();
    if (S.groups) ImGui::TextColored(C_DIM, "%d groups; right click a thing for its group", (int)S.groups->scripts);

    title("LIGHT AND WEATHER");
    box("Lamps", &w.lampsOn, "Street lamps, room lamps and lit signs. They matter after sunset and indoors");
    box("Fog", &w.fog, "The haze of this weather and hour");
    box("Clouds", &w.cloudsOn, "The game's clouds for this weather, with their shadows");
    box("Rain", &w.rainOn, "Falling drops, wet ground and puddles in the weathers that have rain");
    box("Wind", &w.windOn, "Trees, plants and hanging cloth move in the wind of this weather, with its gusts");
    box("Occlusion", &w.aoOn, "Corners and what lies under things get less of the sky's light");
    const std::string rays = std::string("Ray traced sun shadows (Direct3D 12, DXR 1.1): ") + rt::Status();
    ImGui::BeginDisabled(!rt::Available()); box("RT shadows", &w.rtShadows, rays.c_str()); ImGui::EndDisabled();

    title("MATERIALS");
    box("Textured", &w.textured, "Off: plain shapes");
    box("Normal maps", &w.normalMaps, "The fine relief of surfaces");
    box("Close-up detail", &w.detail, "The small textures that are added to surfaces near the camera");
    label("Vehicle wear"); ImGui::SliderFloat("##wear", &w.wear, 0, 1, "%.2f");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How worn boats, wrecks and car parts look.\nThe game rolls this for each vehicle; the map files do not store it.");

    title("LEVEL OF DETAIL");
    box("Lighter models far off", &w.modelLevels, "Plants, rocks and props change to their own lighter models with the distance, where the game's files say.\nOff: always the most detailed one (slower).");
    label("LOD distance"); ImGui::SliderFloat("##lods", &w.lodScale, 0.25f, 4.0f, "x%.2f", ImGuiSliderFlags_Logarithmic);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Multiplies every lodDist / childLodDist: higher = more detail further away");
    label("Finest level"); ImGui::Combo("##finest", &w.finestLevel, "HD\0LOD\0SLOD1\0SLOD2\0SLOD3\0");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Most detailed LOD level to switch to (coarser levels stay in place of finer ones)");

    title("LOADING");
    {
        int lt = LoadThreads(), maxT = std::max(2, (int)std::thread::hardware_concurrency()); label("Threads");
        if (ImGui::SliderInt("##loadthreads", &lt, 1, maxT)) { S.cfg.loadThreads = lt; g_loadThreadsArg = 0; }
        if (ImGui::IsItemDeactivatedAfterEdit()) SaveSettings();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Models are read by this many threads at once (%d CPU threads).\n%d read so far, %d could not be read.", (int)std::thread::hardware_concurrency(), S.nativeDone, S.nativeFailed);
    }

    title("FOR TESTING");
    box("Wireframe", &w.wire, "Edges of the triangles only");
    box("Boxes for missing", &w.showMissing, "Draws the archetype box of entities whose model is still loading (gray) or was not found (red)");
    if (box("Invert rotations", &w.invertRot, "On is right: the map stores its rotations inverted")) w.Derive();
}

// What is there: the clicked object, the light, the numbers
void DrawWorldInfo() {
    WorldView& w = S.world;
    if (!w.empty()) DrawPicked();
    SectionTitle("LIGHT");
    const float* sd = w.timecycle.lightDir();
    ImGui::Text("%s %.0f deg above the horizon", w.timecycle.consts().sunDir[2] < -0.02f ? "moon" : "sun", asinf(std::clamp(sd[2], -1.0f, 1.0f)) * 57.29578f);
    if (w.room >= 0) {
        ImGui::TextUnformatted("inside a room; its timecycle modifiers:");
        for (float m : w.rooms[w.room].mod) if (m >= 0 && m < w.timecycle.modifiers.size()) {
            auto& mod = w.timecycle.modifiers[(size_t)m];
            ImGui::TextColored(C_DIM, "%s", mod.name.c_str());
            if (ImGui::IsItemHovered() && ImGui::BeginTooltip()) {
                ImGui::TextUnformatted("Used now: sky, sun, haze, water, the lamps' tint and strength. Not yet: exposure curves, contrast.");
                for (auto& [k, v] : mod.v) ImGui::Text("%s  %g", k.c_str(), v);
                ImGui::EndTooltip();
            }
        }
    } else ImGui::TextColored(C_DIM, "outside");
    ImGui::Text("%d lamps in view (%.1f ms)", w.lamps.lit, w.lamps.ms);
    if (w.particles.emitters) ImGui::TextUnformatted((std::to_string(w.particles.alive) + " particles from " + std::to_string(w.particles.emitters) + " emitters (" + std::to_string(w.particles.ms).substr(0, 4) + " ms)").c_str());
    ImGui::TextColored(C_DIM, "sky computed in %.0f ms", w.timecycle.ms);
    SectionTitle("WORLD");
    ImGui::TextWrapped("%s", S.worldTile);
    if (!S.worldInfo.empty()) { ImGui::PushTextWrapPos(0); ImGui::TextColored(C_DIM, "%s", S.worldInfo.c_str()); ImGui::PopTextWrapPos(); }
    SectionTitle("DRAWN BY LOD LEVEL");
    for (int i = 0; i < 7; i++) ImGui::Text("%-9s %d", kLodLevelNames[i], w.levelCount[i]);
    if (w.grassBatches()) ImGui::Text("%-9s %d", "grass", w.grassDrawn);
    SectionTitle("TEXTURES");
    auto as = atlas::state();
    ImGui::TextColored(as == atlas::Ready ? C_OK : as == atlas::Failed ? C_BAD : C_WARN, "%s",
                       as == atlas::Ready ? "atlas index ready" : as == atlas::Failed ? atlas::error().c_str() : "indexing atlases...");
    ImGui::Text("%.0f MB on the GPU", atlas::GpuBytes() / 1048576.0);
    int tr = 0, tb = 0, tm = 0; atlas::Counts(tr, tb, tm);
    ImGui::Text("%d loaded, %d failed, %d not in atlases", tr, tb, tm);
    SectionTitle("RENDERER");
    ImGui::TextWrapped("%s on %s", g_apiName.c_str(), g_gpuName.c_str());
    ImGui::PushTextWrapPos(0); ImGui::TextColored(rt::Available() ? C_OK : C_DIM, "ray tracing: %s", rt::Status()); ImGui::PopTextWrapPos();
    ImGui::Text("world view %.1f ms CPU (ray tracing %.1f ms)", w.cpuMs, w.rtMs);
    if (rt::Available()) { float gb, gr; rt::GpuTimes(gb, gr); ImGui::Text("GPU: structures %.2f ms, shadow rays %.2f ms", gb, gr); }
    if (rt::Available()) {
        ImGui::Text("%s, %d casters within %.0f m", w.rtActive ? "shadows on" : "shadows off", w.rtInstances, w.rtDistance);
        ImGui::Text("%.0f MB of structures, %d models waiting", rt::Bytes() / 1048576.0, rt::Pending());
    }
    SectionTitle("HOW IT WORKS");
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(C_DIM, "Entities come from the tile's map data (pres.v73). An entity is drawn while the camera is "
                              "within its lodDist, unless it has children and the camera is within its childLodDist: "
                              "then its more detailed children are drawn instead (HD < LOD < SLOD1 < SLOD2 ...). "
                              "Models are requested nearest first and dropped when GPU memory runs over budget.");
    ImGui::PopTextWrapPos();
}

// The places near the camera whose state can be chosen
void DrawWorldPlaces() {
    WorldView& w = S.world; static char find[64] = ""; static std::vector<std::pair<float, int>> list; const bool ready = S.groups && !S.worldLoading && !w.empty();
    ImGui::PushTextWrapPos(0); ImGui::TextColored(C_DIM, "Places the game's scripts put into another state: a door, a stage of building, a wreck. Choose one to see it."); ImGui::PopTextWrapPos();
    if (S.places.empty()) { ImGui::TextColored(C_DIM, ready ? "The game files tell of none" : "Loading.."); return; }
    ImGui::SetNextItemWidth(-1); ImGui::InputTextWithHint("##find", "Find anywhere: bk_04, motel, shutters", find, sizeof find);
    ImGui::BeginDisabled(S.placeState.empty() || !ready); if (ImGui::Button("As in a new game")) { S.placeState.clear(); ApplyPlaces(); } ImGui::EndDisabled();
    ImGui::SameLine(); ImGui::TextColored(C_DIM, "%d changed", (int)S.placeState.size());
    if (w.scripts != 1) { ImGui::PushTextWrapPos(0); ImGui::TextColored(C_DIM, "Options, \"Loaded by scripts\" is not on \"As in a new game\": choosing a state sets it to that."); ImGui::PopTextWrapPos(); }
    if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {        // (the list stays as it is while one is being chosen)
        list.clear(); std::string q = find; for (char& c : q) c = (char)tolower((uint8_t)c);
        for (int i = 0; i < (int)S.places.size(); i++) {
            auto& p = S.places[i]; const float d = sqrtf((p.at[0] - w.cam[0]) * (p.at[0] - w.cam[0]) + (p.at[1] - w.cam[1]) * (p.at[1] - w.cam[1]) + (p.at[2] - w.cam[2]) * (p.at[2] - w.cam[2]));
            if (p.active && p.states.size() < 2) continue;
            if (q.empty()) { if (d > 1000 && !S.placeState.count(i)) continue; }
            else { std::string all = p.name + " " + p.layer; for (auto& s : p.states) all += " " + s.name + " " + s.what; for (char& c : all) c = (char)tolower((uint8_t)c); if (all.find(q) == std::string::npos) continue; }
            list.push_back({d, i});
        }
        std::sort(list.begin(), list.end());
    }
    ImGui::SeparatorText(find[0] ? "FOUND" : "WITHIN 1 KM"); if (list.empty()) ImGui::TextColored(C_DIM, "None");
    ImGui::BeginChild("places"); ImGui::BeginDisabled(!ready);
    for (size_t n = 0; n < std::min<size_t>(list.size(), 60); n++) {
        const auto [d, i] = list[n]; auto& p = S.places[i]; auto it = S.placeState.find(i); const bool changed = it != S.placeState.end(); const int now = changed ? it->second : p.active ? p.first : -1;
        ImGui::PushID(i);
        auto called = [&](int s) { if (s < 0) return std::string("not loaded"); auto& t = p.states[s]; std::string o = t.name; if (o[0] == '#') o = "state " + std::to_string(s + 1) + (t.what.empty() ? "" : ": " + t.what.substr(0, t.what.find('\n'))); return o; };
        ImGui::TextColored(changed ? C_ACC : ImGui::GetStyleColorVec4(ImGuiCol_Text), "%s", p.name.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Layer: %s\n%.0f, %.0f, %.0f%s", p.layer.c_str(), p.at[0], p.at[1], p.at[2], p.active ? "" : "\nIts layer is loaded by a script: not there in a new game");
        ImGui::SameLine(); ImGui::TextColored(C_DIM, d < 1000 ? "%.0f m" : "%.1f km", d < 1000 ? d : d / 1000);
        const float bw = ImGui::CalcTextSize("Go").x + ImGui::GetStyle().FramePadding.x * 2; ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - bw - ImGui::GetStyle().ItemSpacing.x);
        if (ImGui::BeginCombo("##state", called(now).c_str(), ImGuiComboFlags_HeightLarge)) {
            for (int s = p.active ? 0 : -1; s < (int)p.states.size(); s++) {
                const bool first = s == (p.active ? p.first : -1); ImGui::PushID(s);
                if (ImGui::Selectable((called(s) + (first ? "  (new game)" : "")).c_str(), s == now)) { if (first) S.placeState.erase(i); else S.placeState[i] = s; w.scripts = 1; ApplyPlaces(); }
                if (s >= 0 && ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s", p.states[s].name.c_str(), p.states[s].what.empty() ? p.states[s].on.empty() ? "takes things away" : "things without a name" : p.states[s].what.c_str());
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine(); if (ImGui::Button("Go")) w.SetCamera(p.at[0] - 35, p.at[1] - 35, p.at[2] + 25, 45, -25);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Fly there");
        ImGui::PopID();
    }
    ImGui::EndDisabled(); if (list.size() > 60) ImGui::TextColored(C_DIM, "and %d more", (int)list.size() - 60);
    ImGui::EndChild();
}
} // namespace app
