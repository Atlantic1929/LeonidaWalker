// World: the picture with its texts, the choice of tiles
#include "app_state.h"

namespace app {
// A map of the terrain tiles: click to choose which ones the world index covers.
static void DrawTilePicker() {
    if (S.tilesOpen) { ImGui::OpenPopup("Tiles"); S.tilesOpen = false; }
    ImGui::SetNextWindowSize(ImVec2(620, 640), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Tiles", nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
    if (S.tiles.empty()) {
        ImGui::TextColored(C_DIM, S.tilesAsked ? "Reading the tile list..." : "No tiles");
    } else {
        // mark the tiles of the current field
        std::string cur = S.worldTile;
        float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
        for (auto& t : S.tiles) for (int a = 0; a < 2; a++) { lo[a] = std::min(lo[a], t.mn[a]); hi[a] = std::max(hi[a], t.mx[a]); }
        ImVec2 avail = ImGui::GetContentRegionAvail(); avail.y = std::max(100.0f, avail.y - 130);
        float sc = std::min(avail.x / (hi[0] - lo[0]), avail.y / (hi[1] - lo[1]));
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        int maxMaps = 1; for (auto& t : S.tiles) maxMaps = std::max(maxMaps, t.maps);
        int selMaps = 0, selCount = 0;
        float bottom = p0.y;
        for (size_t i = 0; i < S.tiles.size(); i++) {
            auto& t = S.tiles[i];
            ImVec2 a(p0.x + (t.mn[0] - lo[0]) * sc + 1, p0.y + (hi[1] - t.mx[1]) * sc + 1), b(p0.x + (t.mx[0] - lo[0]) * sc - 1, p0.y + (hi[1] - t.mn[1]) * sc - 1);
            ImGui::SetCursorScreenPos(a);
            ImGui::PushID((int)i);
            if (ImGui::InvisibleButton("t", ImVec2(b.x - a.x, b.y - a.y))) t.sel = !t.sel;
            bool hov = ImGui::IsItemHovered();
            if (hov) ImGui::SetTooltip("%s\n%d maps\nx %.0f..%.0f  y %.0f..%.0f", t.name.c_str() + t.name.rfind('/') + 1, t.maps, t.mn[0], t.mx[0], t.mn[1], t.mx[1]);
            ImGui::PopID();
            float k = 0.25f + 0.75f * t.maps / (float)maxMaps;
            ImU32 fill = t.sel ? IM_COL32(70, 150, 230, 255) : IM_COL32((int)(40 + 50 * k), (int)(60 + 90 * k), (int)(50 + 40 * k), 255);
            dl->AddRectFilled(a, b, fill);
            if (hov) dl->AddRect(a, b, IM_COL32(255, 255, 255, 200), 0.0f, 0, 2.0f);
            if (t.sel) { selMaps += t.maps; selCount++; }
            bottom = std::max(bottom, b.y);
        }
        // origin cross: the city is around (0, 0)
        ImVec2 o(p0.x + (0 - lo[0]) * sc, p0.y + (hi[1] - 0) * sc);
        dl->AddLine(ImVec2(o.x - 6, o.y), ImVec2(o.x + 6, o.y), IM_COL32(255, 200, 80, 255), 2.0f);
        dl->AddLine(ImVec2(o.x, o.y - 6), ImVec2(o.x, o.y + 6), IM_COL32(255, 200, 80, 255), 2.0f);
        ImGui::SetCursorScreenPos(ImVec2(p0.x, bottom + 10));
        ImGui::Text("%d tiles selected, %d terrain maps (the city districts over them are added too)", selCount, selMaps);
        ImGui::TextColored(C_DIM, "Building an index reads every map once: 4 central tiles take about 3 minutes and 5 GB of memory.");
        ImGui::BeginDisabled(selCount == 0);
        if (ImGui::Button("Load selected", ImVec2(140, 0))) {
            std::string list;
            for (auto& t : S.tiles) if (t.sel) list += (list.empty() ? "" : ";") + t.name;
            snprintf(S.worldTile, sizeof S.worldTile, "%s", list.c_str());
            ImGui::CloseCurrentPopup();
            LoadWorld(false);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Load all tiles", ImVec2(140, 0))) {
            snprintf(S.worldTile, sizeof S.worldTile, "all");
            ImGui::CloseCurrentPopup();
            LoadWorld(false);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Every terrain tile and city district. The first build takes about a minute; then it loads\n"
                              "from the cache (6 GB on the disk). The viewer holds ~2 GB for it.");
        ImGui::SameLine();
        if (ImGui::Button("Clear")) for (auto& t : S.tiles) t.sel = false;
        ImGui::SameLine();
    }
    if (ImGui::Button("Close")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

static void OpenTilePicker() {
    S.tilesOpen = true;
    auto mark = [] {
        std::string cur = std::string(";") + S.worldTile + ";";
        bool all = cur == ";all;";
        for (auto& t : S.tiles) t.sel = all || cur.find(";" + t.name + ";") != std::string::npos;
    };
    if (!S.tiles.empty()) { mark(); return; }
    if (S.tilesAsked) return;
    S.tilesAsked = true;
    Ask("world_tiles", "", [mark](Reply& r) {
        S.tilesAsked = false;
        if (!r.ok) return;
        for (auto& t : r.head["tiles"].arr) {
            State::TileInfo ti;
            ti.name = t["name"].str(); ti.maps = (int)t["maps"].i64(); ti.sel = false;
            for (int a = 0; a < 2; a++) { ti.mn[a] = (float)t["min"][a].num(); ti.mx[a] = (float)t["max"][a].num(); }
            S.tiles.push_back(ti);
        }
        mark();
    });
}

void DrawWorld() {
    WorldView& w = S.world;
    if (!S.worldTile[0]) snprintf(S.worldTile, sizeof S.worldTile, "%s", kDefaultTile);
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(C_DIM, "Tile"); ImGui::SameLine();
    ImGui::SetNextItemWidth(380); ImGui::InputText("##tile", S.worldTile, sizeof S.worldTile);
    ImGui::SameLine(); ImGui::BeginDisabled(S.worldLoading || !S.files);
    if (ImGui::Button("Tiles...")) OpenTilePicker();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Choose the terrain tiles to load on a map");
    ImGui::SameLine();
    if (ImGui::Button(w.empty() ? "Load" : "Reload")) LoadWorld(false);
    ImGui::SameLine(); if (ImGui::Button("Rebuild index")) LoadWorld(true);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Reads the tile's map data again instead of the cached index");
    ImGui::EndDisabled();
    static bool pickerEnv = GetEnvironmentVariableW(L"TTPF_OPEN_TILES", nullptr, 0) > 0;   // testing aid
    if (pickerEnv && S.files && !w.empty()) { pickerEnv = false; OpenTilePicker(); }
    DrawTilePicker();
    ImGui::SameLine(); ImGui::TextColored(C_DIM, "Time"); ImGui::SameLine(); ImGui::SetNextItemWidth(220);
    {
        char clock[16]; int mins = std::clamp((int)(w.hour * 60 + 0.5f), 0, 1439); snprintf(clock, sizeof clock, "%02d:%02d", mins / 60, mins % 60);
        ImGui::SliderFloat("##hour", &w.hour, 0, 23.99f, clock);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Time of day: the game's own sky, sun and haze settings for this hour");
        auto& names = w.timecycle.names();
        ImGui::SameLine(); ImGui::TextColored(C_DIM, "Weather"); ImGui::SameLine(); ImGui::SetNextItemWidth(200);
        ImGui::BeginDisabled(names.empty());
        if (ImGui::BeginCombo("##weather", w.weather < (int)names.size() ? names[w.weather].c_str() : "-")) {
            for (int i = 0; i < (int)names.size(); i++) if (ImGui::Selectable(names[i].c_str(), i == w.weather)) w.weather = i;
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Light, sky, clouds, rain and wet ground of one of the game's weathers");
    }
    ImGui::SameLine(); if (ImGui::Button("Home (H)")) w.Home();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Above the middle of what is loaded, looking down at it");

    ImVec2 p0 = ImGui::GetCursorScreenPos(), sz = ImGui::GetContentRegionAvail();
    if (sz.x < 20 || sz.y < 20) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (w.empty()) {
        ImGui::Dummy(sz);
        std::string msg = S.worldLoading ? "Opening the map..."
                        : !S.worldErr.empty() ? "Could not load the tile: " + S.worldErr
                        : "Press Load to stream this tile's map. Models are placed from the tile's map data (pres.v73).";
        if (const int part = S.worldSteps.part, all = std::max(1, (int)S.worldSteps.all), done = S.worldSteps.done; S.worldLoading && part) {       // the first start with this version of the game
            const char* what[3] = {"Step 1 of 3: listing the game's files", "Step 2 of 3: reading the map", "Step 3 of 3: writing the index"};
            msg = std::string("Preparing the map. This is done once and takes about a minute.\n\n") + what[std::clamp(part, 1, 3) - 1] + (part == 2 ? "  " + std::to_string(done * 100ll / all) + "%" : "") + "\n" + std::to_string((int)(ImGui::GetTime() - S.worldSince)) + " s";
            ImGui::SetCursorScreenPos(ImVec2(p0.x + sz.x / 2 - 200, p0.y + sz.y / 2 + 60)); ImGui::ProgressBar(part == 2 ? (float)done / all : -1.0f * (float)ImGui::GetTime(), ImVec2(400, 10), "");
        }
        CenterMessage(dl, p0, sz, msg, S.worldErr.empty() ? IM_COL32(200, 205, 215, 255) : IM_COL32(230, 100, 107, 255));
        return;
    }
    w.Draw(sz.x, sz.y); static const bool film = getenv("TTPF_FILM") != nullptr; if (film) return;      // (no text in the picture)
    char st[256];
    snprintf(st, sizeof st, "%d visible   %d drawn   %d loading   %d draw calls   models %d / %zu loaded (%d failed)   %.0f MB",
             w.visible, w.drawn, w.waiting, w.draws, w.loaded, w.models().size(), w.failed, w.gpuBytes / 1048576.0);
    auto shadowText = [&](ImVec2 at, ImU32 c, const char* t) { dl->AddText(ImVec2(at.x + 1, at.y + 1), IM_COL32(0, 0, 0, 160), t); dl->AddText(at, c, t); };
    shadowText(ImVec2(p0.x + 10, p0.y + 8), IM_COL32(235, 238, 242, 255), st);
    {   // yaw / pitch as --world-cam takes them; compass heading clockwise from north (+y)
        float yd = w.yaw * 57.29578f, pd = w.pitch * 57.29578f;
        yd = fmodf(fmodf(yd, 360.0f) + 360.0f, 360.0f);
        float hd = fmodf(450.0f - yd, 360.0f);
        static const char* dirs[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
        snprintf(st, sizeof st, "camera %.0f, %.0f, %.0f   heading %.0f\xC2\xB0 %s   pitch %.0f\xC2\xB0   speed %.0f m/s   LOD x%.2f   %.0f fps   (--world-cam %.0f,%.0f,%.0f,%.0f,%.0f)",
                 w.cam[0], w.cam[1], w.cam[2], hd, dirs[(int)((hd + 22.5f) / 45.0f) % 8], pd, w.speed, w.lodScale, ImGui::GetIO().Framerate,
                 w.cam[0], w.cam[1], w.cam[2], yd, pd);
    }
    shadowText(ImVec2(p0.x + 10, p0.y + 26), IM_COL32(220, 225, 232, 230), st);
    shadowText(ImVec2(p0.x + 10, p0.y + sz.y - 24), IM_COL32(225, 230, 236, 220),
               "Drag: look   Right click: what is this   WASD / arrows: move   E/Space, Q: up, down   Shift: fast   Ctrl: slow   Wheel: speed   H: home");
}
} // namespace app
