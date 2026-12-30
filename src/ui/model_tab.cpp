// Model: one model with the world's materials
#include "app_state.h"

namespace app {
// ------------------------------------------------------------------ model viewer
std::string ModelLabel(const WorldModel& m) {
    std::string file = m.path.substr(m.path.rfind('/') + 1);      // npos + 1 = 0: the whole path
    return m.drawable >= 0 && !m.name.empty() && m.name != file ? file + ":" + m.name : file;
}

static void ModelFrame() {
    S.mv.Frame(S.mvMin, S.mvMax, S.mvCam[0], S.mvCam[1]);
    if (S.mvCam[2] > 0) S.mv.orbitDist = S.mvCam[2];
    if (S.mvCamSet) memcpy(S.mv.target, S.mvCam + 3, 12);
}

// (re)loads the chosen model with the chosen LOD and text; reframe: point the camera at it
static void ModelLoad(bool reframe) {
    if (S.mvModel.path.empty()) return;
    int g = ++S.mvGen;
    S.mvLoading++; S.mvErr.clear();
    std::string args = "\"path\":" + json::Quote(S.mvModel.path) + ",\"drawable\":" + std::to_string(S.mvModel.drawable) + ",\"lod\":" + std::to_string(S.mvLod) +
                       (S.mvSign.empty() ? "" : ",\"sign\":" + json::Quote(S.mvSign)) + ",\"sample\":" + std::to_string(S.mvSample) + ",\"text\":" + json::Quote(S.mvText) + (S.mvStandins ? ",\"standins\":true" : "");
    Ask("model_mesh", args, [g, reframe](Reply& r) {
        S.mvLoading--;
        if (g != S.mvGen) return;
        S.mvParts.clear(); S.mvLods.clear(); S.mvDrawables.clear(); S.mvTexts.clear(); S.mvVerts = S.mvTris = 0;
        std::vector<WorldPart> parts;
        try { if (r.ok) parts = ParseParts(r); else S.mvErr = r.error; } catch (std::exception& e) { S.mvErr = e.what(); }
        for (auto& v : r.head["lods"].arr) S.mvLods.push_back(v.i32());
        for (auto& v : r.head["drawables"].arr) S.mvDrawables.push_back(v.str());
        for (auto& v : r.head["texts"].arr) S.mvTexts.push_back(v.str());
        if (!S.mvSign.empty()) { S.mvSign.clear(); S.mvSample = r.head["sample"].i32(); }
        S.mvLodShown = r.head["lod"].i32(); S.mvBoards = r.head["boards"].i32(); S.mvHidden = r.head["hidden"].i32();
        if (parts.empty()) { S.mv.Clear(); if (S.mvErr.empty()) S.mvErr = "No geometry in this model."; return; }
        float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
        for (size_t i = 0; i < parts.size(); i++) {
            auto& p = parts[i]; auto& pi = r.head["parts"].arr[i];
            for (size_t v = 0; v < p.pos.size(); v++) if (std::isfinite(p.pos[v])) { mn[v % 3] = std::min(mn[v % 3], p.pos[v]); mx[v % 3] = std::max(mx[v % 3], p.pos[v]); }
            State::ModelPart q;
            q.shader = pi["shader"].str(); q.verts = pi["vertices"].i32(); q.tris = pi["triangles"].i32(); q.mask = pi["mask"].i32(0xFF);
            std::string txt = pi["text"].str();
            q.what = !txt.empty() ? "text \"" + txt + "\"" : p.layers[0] ? (p.paint ? "paint layers" : "terrain layers") : p.sdf ? "lettering" : p.diffuse ? "diffuse" : "no texture";
            if (p.overlay) q.what += p.overlayMode ? " + overlay blend" : " + overlay";
            if (p.valpha) q.what += " + vertex alpha";
            if (p.tintMasked > 0) q.what += " + masked palette"; else if (pi["palette"].boolean()) q.what += " + palette";
            auto tex = [&](const char* n, uint64_t h) { if (h) { char b[64]; snprintf(b, sizeof b, "%s%-8s %016llx", q.textures.empty() ? "" : "\n", n, (unsigned long long)h); q.textures += b; } };
            tex("diffuse", p.diffuse); for (int l = 0; l < 4; l++) tex("layer", p.layers[l]);
            if (p.twoLayer) for (int l = 0; l < 4; l++) tex(l & 1 ? "mask" : "layer", p.mats[l]);
            tex("overlay", p.overlay); tex("glyphs", p.sdf); tex("mask", p.maskTex); tex("metal", p.metalMap); tex("lookup", p.noise); tex("tint", p.tintTex); tex("tint relief", p.tintBump); tex("translucency", p.thinMap); tex("heights", p.heights); for (uint64_t v : p.farMaps) tex("far", v);
            for (int l = 0; l < 4; l++) tex("normal", p.normals[l]);
            S.mvVerts += q.verts; S.mvTris += q.tris;
            S.mvParts.push_back(std::move(q));
        }
        for (int a = 0; a < 3; a++) if (mn[a] > mx[a]) mn[a] = mx[a] = 0;
        memcpy(S.mvMin, mn, 12); memcpy(S.mvMax, mx, 12);
        std::vector<WorldEntity> ents(1); std::vector<WorldEntitySrc> src(1); std::vector<WorldModel> models(1);
        WorldEntity& e = ents[0]; e = WorldEntity{};
        e.lodDist = 1e9f; e.childLod = 0; e.model = 0; e.parent = -1; e.children = 0; e.lodLevel = 0;
        WorldEntitySrc& q = src[0]; q = WorldEntitySrc{}; q.rot[3] = 1; q.sxy = q.sz = 1; memcpy(q.bmin, mn, 12); memcpy(q.bmax, mx, 12);
        models[0].path = S.mvModel.path; models[0].name = S.mvModel.name; models[0].drawable = S.mvModel.drawable;
        float keep[3] = {S.mv.yaw, S.mv.pitch, 0};
        S.mv.SetWorld(std::move(ents), std::move(src), std::move(models), mn, mx);
        S.mv.yaw = keep[0]; S.mv.pitch = keep[1];
        S.mv.OnMesh(0, std::move(parts), S.mvLodShown);
        if (reframe) ModelFrame();
    }, "model_mesh");
}

static void ModelOpen(const State::ModelRow& row, const std::string& sign = "") {
    S.mvModel = row; S.mvSign = sign; S.mvLod = 0; S.mvSample = 0; S.mvText[0] = 0;
    S.mvCamSet = false; S.mvCam[2] = 0;                    // the command line's camera was for its own model
    ModelLoad(true);
}

void ModelFind(bool openFirst) {
    if (!S.mvFind[0] || S.mvFinding) return;
    S.mvFinding = true; S.mvOpenFirst = openFirst; S.mvFound = "Searching...";
    Ask("model_find", "\"text\":" + json::Quote(S.mvFind) + (S.mvAll ? ",\"all\":true" : ""), [](Reply& r) {
        S.mvFinding = false; S.mvRows.clear();
        if (!r.ok) { S.mvFound = "Search error: " + r.error; return; }
        for (auto& row : r.head["rows"].arr) S.mvRows.push_back({row["name"].str(), row["path"].str(), row["drawable"].i32(-1)});
        S.mvFound = S.mvRows.empty() ? "No model with this name." : std::to_string(S.mvRows.size()) + (r.head["more"].boolean() ? "+ models (first shown)" : " models");
        if (S.mvOpenFirst && !S.mvRows.empty()) {
            State::ModelRow row = S.mvRows[0];
            S.mvModel = row; ModelLoad(true);          // keeps the LOD and text the command line asked for
        }
    }, "model_find");
}

void ModelOpenPath(const std::string& path) {
    size_t sl = path.rfind('/');
    snprintf(S.mvFind, sizeof S.mvFind, "%s", path.substr(sl == std::string::npos ? 0 : sl + 1).c_str());
    ModelOpen({S.mvFind, path, -1});
    S.world.pickNew = false;                // asked for by name: the world view's choice waits for its next click
    g_modelRequest = true;
}

// the object chosen in the world view, alone in the list
void ModelOpenPicked() {
    WorldView& w = S.world;
    w.pickNew = false;
    if (w.hitSel < 0 || w.hitSel >= (int)w.hits.size()) return;
    const WorldModel& m = w.models()[w.hits[w.hitSel].model];
    State::ModelRow row{ModelLabel(m), m.path, m.drawable};
    snprintf(S.mvFind, sizeof S.mvFind, "%s", row.name.c_str());
    S.mvRows.assign(1, row); S.mvFound = "Picked in the World view";
    ModelOpen(row, m.sign);
}

void DrawModelList() {
    SectionTitle("MODEL");
    ImGui::SetNextItemWidth(-60);
    bool go = ImGui::InputTextWithHint("##mfind", "name or full path", S.mvFind, sizeof S.mvFind, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    ImGui::BeginDisabled(!S.files || S.mvFinding);
    if (ImGui::Button("Find") || go) { bool path = strchr(S.mvFind, '/') != nullptr; if (path) { S.mvLod = S.mvSample = 0; S.mvText[0] = 0; } ModelFind(path); }
    ImGui::EndDisabled();
    ImGui::Checkbox("Search every archive", &S.mvAll);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off: only models placed on the map (quick).\nOn: every model of the game; the first search reads all the names (10-30 s).");
    if (!S.mvFound.empty()) ImGui::TextColored(C_DIM, "%s", S.mvFound.c_str());
    ImGui::BeginChild("mrows");
    ImGuiListClipper clip; clip.Begin((int)S.mvRows.size());
    int open = -1;
    while (clip.Step()) for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
        auto& q = S.mvRows[i];
        ImGui::PushID(i);
        if (ImGui::Selectable(q.name.c_str(), q.path == S.mvModel.path && q.drawable == S.mvModel.drawable)) open = i;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", q.path.c_str());
        ImGui::PopID();
    }
    if (open >= 0) { State::ModelRow row = S.mvRows[open]; ModelOpen(row); }
    ImGui::EndChild();
}

void DrawModelView() {
    WorldView& w = S.mv;
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(C_DIM, "LOD"); ImGui::SameLine(); ImGui::SetNextItemWidth(60);
    char b[64]; snprintf(b, sizeof b, "%d", S.mvLodShown);
    if (ImGui::BeginCombo("##mlod", b)) {
        for (int l : S.mvLods) { snprintf(b, sizeof b, "%d", l); if (ImGui::Selectable(b, l == S.mvLodShown)) { S.mvLod = l; ModelLoad(false); } }
        ImGui::EndCombo();
    }
    if (S.mvDrawables.size() > 1) {
        int cur = std::clamp(S.mvModel.drawable, 0, (int)S.mvDrawables.size() - 1);
        ImGui::SameLine(); ImGui::TextColored(C_DIM, "Drawable"); ImGui::SameLine(); ImGui::SetNextItemWidth(140);
        snprintf(b, sizeof b, "%d  %s", cur, S.mvDrawables[cur].c_str());
        if (ImGui::BeginCombo("##mdraw", b)) {
            for (int i = 0; i < (int)S.mvDrawables.size(); i++) {
                snprintf(b, sizeof b, "%d  %s", i, S.mvDrawables[i].c_str());
                if (ImGui::Selectable(b, i == cur)) { S.mvModel.drawable = i; ModelLoad(true); }
            }
            ImGui::EndCombo();
        }
    }
    ImGui::SameLine(); ImGui::Checkbox("Textured", &w.textured);
    ImGui::SameLine(); ImGui::Checkbox("Wireframe", &w.wire);
    ImGui::SameLine(); ImGui::Checkbox("Decals", &w.decals);
    ImGui::SameLine(); ImGui::Checkbox("Normal maps", &w.normalMaps); ImGui::SameLine(); ImGui::Checkbox("Detail", &w.detail);
    ImGui::SameLine(); WearSlider(w);
    ImGui::SameLine(); ImGui::Checkbox("Grid", &w.floorGrid);
    ImGui::SameLine(); if (ImGui::Checkbox("Stand-ins", &S.mvStandins)) ModelLoad(false);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Also show the parts the game does not draw in the main view\n(simplified shapes for shadows, reflections and rain)");
    ImGui::SameLine(); if (ImGui::Button("Fit (F)") || (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F))) w.Frame(S.mvMin, S.mvMax, w.yaw * 57.29578f, w.pitch * 57.29578f);
    if (!S.mvTexts.empty()) {
        ImGui::AlignTextToFramePadding(); const bool sets = S.mvTexts[0].rfind("Colour set", 0) == 0;       // a vehicle prop's paints, not a sign
        ImGui::TextColored(C_DIM, sets ? "Colours" : "Sign text"); ImGui::SameLine(); ImGui::SetNextItemWidth(260);
        int cur = std::clamp(S.mvSample, 0, (int)S.mvTexts.size() - 1);
        if (ImGui::BeginCombo("##msample", S.mvTexts[cur].c_str())) {
            for (int i = 0; i < (int)S.mvTexts.size(); i++) { ImGui::PushID(i); if (ImGui::Selectable(S.mvTexts[i].c_str(), i == cur)) { S.mvSample = i; S.mvText[0] = 0; ModelLoad(false); } ImGui::PopID(); }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Texts the map puts on this model");
        ImGui::SameLine(); ImGui::SetNextItemWidth(260);
        if (ImGui::InputTextWithHint("##mtext", "own text, Enter to apply", S.mvText, sizeof S.mvText, ImGuiInputTextFlags_EnterReturnsTrue)) ModelLoad(false);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("One text a board, separated by |");
    }
    ImVec2 p0 = ImGui::GetCursorScreenPos(), sz = ImGui::GetContentRegionAvail();
    if (sz.x < 20 || sz.y < 20) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (w.empty()) {
        ImGui::Dummy(sz);
        CenterMessage(dl, p0, sz, S.mvLoading ? "Reading model..." : !S.mvErr.empty() ? S.mvErr : "Type a model's name on the left and press Enter.", S.mvErr.empty() ? IM_COL32(200, 205, 215, 255) : IM_COL32(230, 100, 107, 255));
        return;
    }
    w.Draw(sz.x, sz.y);
    char st[256];
    snprintf(st, sizeof st, "%s   LOD %d   %zu vertices   %zu triangles   %.2f x %.2f x %.2f m", S.mvModel.name.c_str(), S.mvLodShown, S.mvVerts, S.mvTris,
             S.mvMax[0] - S.mvMin[0], S.mvMax[1] - S.mvMin[1], S.mvMax[2] - S.mvMin[2]);
    dl->AddText(ImVec2(p0.x + 10, p0.y + 8), IM_COL32(220, 225, 235, 230), st);
    float yd = fmodf(w.yaw * 57.29578f, 360.0f); if (yd < 0) yd += 360;
    snprintf(st, sizeof st, "--model-cam %.0f,%.0f,%.2f,%.2f,%.2f,%.2f", yd, w.pitch * 57.29578f, w.orbitDist, w.target[0], w.target[1], w.target[2]);
    dl->AddText(ImVec2(p0.x + 10, p0.y + 26), IM_COL32(160, 166, 176, 220), st);
    dl->AddText(ImVec2(p0.x + 10, p0.y + sz.y - 24), IM_COL32(160, 166, 176, 200), "Left drag: turn   Right drag (or Shift+left): move   Wheel: zoom   F: fit");
    if (S.mvLoading) CenterMessage(dl, p0, sz, "Reading model...", IM_COL32(230, 235, 245, 255));
}

void DrawModelParts() {
    char t[64]; snprintf(t, sizeof t, "PARTS (%d)", (int)S.mvParts.size());
    SectionTitle(t);
    auto& ms = S.mv.models();
    if (ms.empty() || ms[0].subs.size() != S.mvParts.size()) { ImGui::TextColored(C_DIM, ms.empty() ? "No model loaded." : "Some parts are empty."); return; }
    if (ImGui::SmallButton("All")) for (auto& s : ms[0].subs) s.hidden = false;
    ImGui::SameLine(); if (ImGui::SmallButton("None")) for (auto& s : ms[0].subs) s.hidden = true;
    if (S.mvHidden) { ImGui::SameLine(); ImGui::TextColored(C_DIM, "%d stand-in left out", S.mvHidden); }
    for (size_t i = 0; i < S.mvParts.size(); i++) {
        auto& q = S.mvParts[i]; auto& s = ms[0].subs[i];
        ImGui::PushID((int)i);
        bool on = !s.hidden; if (ImGui::Checkbox("##on", &on)) s.hidden = !on;
        ImGui::SameLine();
        snprintf(t, sizeof t, "%2d  %s  %d tris", (int)i, q.shader.c_str(), q.tris);
        if (ImGui::Selectable(t)) { bool only = true; for (size_t k = 0; k < ms[0].subs.size(); k++) only &= ms[0].subs[k].hidden == (k != i);
                                    for (size_t k = 0; k < ms[0].subs.size(); k++) ms[0].subs[k].hidden = !only && k != i; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click: show only this part, again: all\n%d vertices, render mask %02x\n%s", q.verts, q.mask, q.textures.c_str());
        ImGui::Indent(26); ImGui::PushTextWrapPos(0); ImGui::TextColored(q.mask & 1 ? C_DIM : C_WARN, "%s%s", q.what.c_str(), q.mask & 1 ? "" : "  (stand-in)"); ImGui::PopTextWrapPos(); ImGui::Unindent(26);
        ImGui::PopID();
    }
}
} // namespace app
