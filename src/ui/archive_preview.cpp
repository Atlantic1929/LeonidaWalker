// The archives: what a file holds (info, hex, decoded, text, textures, 3D), and the panel on the right
#include "app_state.h"

namespace app {
// ------------------------------------------------------------------ orta: sekmeler
void DrawInfo() {
    Preview& p = S.pv;
    if (S.sel < 0) { ImGui::TextColored(C_DIM, "Pick an item on the left."); return; }
    Node& n = S.nodes[S.sel];
    if (n.kind != K_MEMBER) {
        ImGui::Text("%s", n.path.c_str());
        ImGui::TextColored(C_DIM, "%s%s", n.kind == K_ROOT ? "archive" : n.kind == K_FOLDER ? "folder" : "nested archive (rpf9)",
                           n.size >= 0 ? (", " + FmtBytes(n.size)).c_str() : "");
        if (n.loaded) ImGui::TextColored(C_DIM, "%d items", (int)n.kids.size());
        return;
    }
    if (p.loading) { ImGui::TextColored(C_DIM, "Loading..."); return; }
    if (!p.error.empty()) { ImGui::PushTextWrapPos(0); ImGui::TextColored(C_BAD, "%s", p.error.c_str()); ImGui::PopTextWrapPos(); return; }
    if (ImGui::BeginTable("inf", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("k", 0, 160); ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
        size_t s = 0; bool first = true;
        while (s < p.info.size()) {
            size_t e = p.info.find('\n', s); if (e == std::string::npos) e = p.info.size();
            std::string line = p.info.substr(s, e - s); s = e + 1;
            if (first) { KV("path", "%s", line.c_str()); first = false; continue; }
            size_t c = line.find(": ");
            if (c == std::string::npos) KV("", "%s", line.c_str()); else KV(line.substr(0, c).c_str(), "%s", line.substr(c + 2).c_str());
        }
        ImGui::EndTable();
    }
    if (!p.errors.empty()) {
        SectionTitle("DECODER ERRORS");
        for (auto& [k, v] : p.errors) { ImGui::TextColored(C_WARN, "%s:", k.c_str()); ImGui::SameLine(); ImGui::TextWrapped("%s", v.c_str()); }
    }
}

void DrawHex() {
    Preview& p = S.pv;
    if (!p.ready) { ImGui::TextColored(C_DIM, p.loading ? "Loading..." : "Pick a member."); return; }
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(C_DIM, "Go to"); ImGui::SameLine(); ImGui::SetNextItemWidth(110);
    if (ImGui::InputTextWithHint("##go", "0x1A00", S.hexGo, sizeof S.hexGo, ImGuiInputTextFlags_EnterReturnsTrue)) S.hexJump = (int)(strtoull(S.hexGo, nullptr, 16) / 16);
    ImGui::SameLine(); ImGui::TextColored(C_DIM, "First %s of the decoded data (total %s)", FmtBytes(p.head.size()).c_str(), FmtBytes(p.size).c_str());
    ImGui::BeginChild("hex", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    PushMono();
    float lh = ImGui::GetTextLineHeightWithSpacing();
    if (S.hexJump >= 0) { ImGui::SetScrollY(S.hexJump * lh); S.hexJump = -1; }
    int lines = (int)((p.head.size() + 15) / 16);
    ImGuiListClipper clip; clip.Begin(lines, lh);
    while (clip.Step()) for (int L = clip.DisplayStart; L < clip.DisplayEnd; L++) {
        size_t o = (size_t)L * 16; char hx[64] = {}, tx[17] = {}; int q = 0;
        for (int k = 0; k < 16; k++) {
            if (o + k < p.head.size()) { uint8_t b = p.head[o + k]; q += snprintf(hx + q, sizeof hx - q, "%02X ", b); tx[k] = (b >= 32 && b < 127) ? (char)b : '.'; }
            else { q += snprintf(hx + q, sizeof hx - q, "   "); tx[k] = ' '; }
            if (k == 7) hx[q++] = ' ';
        }
        ImGui::TextColored(C_DIM, "%08llX", (unsigned long long)o); ImGui::SameLine();
        ImGui::TextUnformatted(hx); ImGui::SameLine();
        ImGui::TextColored(ImVec4(.62f, .72f, .83f, 1), "%s", tx);
    }
    PopMono();
    ImGui::EndChild();
}

static std::string Scalar(const json::Value& v) {
    char b[64];
    switch (v.type) {
    case json::Value::Null: return "null";
    case json::Value::Bool: return v.b ? "true" : "false";
    case json::Value::Number:
        if (v.n == floor(v.n) && fabs(v.n) < 1e15) snprintf(b, sizeof b, "%lld", (long long)v.n); else snprintf(b, sizeof b, "%.6g", v.n);
        return b;
    case json::Value::String: return "\"" + v.s + "\"";
    default: return "";
    }
}

static bool IsSmallNumberArray(const json::Value& v) {
    if (!v.isArr() || v.arr.empty() || v.arr.size() > 6) return false;
    for (auto& x : v.arr) if (!x.isNum()) return false;
    return true;
}

static void JsonNode(const char* key, const json::Value& v) {
    ImGuiTreeNodeFlags leaf = ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (v.isObj() || (v.isArr() && !IsSmallNumberArray(v))) {
        char lbl[64];
        snprintf(lbl, sizeof lbl, v.isObj() ? "{%d}" : "[%d]", (int)v.size());
        bool open = ImGui::TreeNodeEx((const void*)&v, ImGuiTreeNodeFlags_SpanAvailWidth, "%s", key);
        ImGui::SameLine(); ImGui::TextColored(C_DIM, "%s", lbl);
        if (open) {
            if (v.isObj()) for (auto& [k, c] : v.obj) JsonNode(k.c_str(), c);
            else {
                int& lim = S.arrayLimit.try_emplace(&v, 200).first->second;
                int n = std::min((int)v.arr.size(), lim);
                for (int i = 0; i < n; i++) { char k[24]; snprintf(k, sizeof k, "%d", i); ImGui::PushID(i); JsonNode(k, v.arr[i]); ImGui::PopID(); }
                if (n < (int)v.arr.size()) { ImGui::PushID("more"); if (ImGui::SmallButton(("+" + std::to_string(std::min(1000, (int)v.arr.size() - n)) + " more").c_str())) lim += 1000; ImGui::PopID(); }
            }
            ImGui::TreePop();
        }
        return;
    }
    std::string val;
    if (v.isArr()) { val = "["; for (size_t i = 0; i < v.arr.size(); i++) val += (i ? ", " : "") + Scalar(v.arr[i]); val += "]"; }
    else val = Scalar(v);
    ImGui::TreeNodeEx((const void*)&v, leaf, "%s", key);
    ImGui::SameLine(); ImGui::TextColored(v.isStr() ? ImVec4(.62f, .82f, .62f, 1) : ImVec4(.62f, .72f, .9f, 1), "%s", val.c_str());
}

void DrawDecoded() {
    Preview& p = S.pv;
    if (!p.ready) { ImGui::TextColored(C_DIM, p.loading ? "Loading..." : "Pick a member."); return; }
    if (p.decodedText.empty()) {
        auto it = p.errors.find("decoded");
        if (it != p.errors.end()) ImGui::TextColored(C_BAD, "Could not decode: %s", it->second.c_str());
        else ImGui::TextColored(C_DIM, "No reader for this member.");
        return;
    }
    if (!p.decodedParsed) {
        p.decodedParsed = true;
        try { p.decoded = json::Parse(p.decodedText); p.decodedOk = true; } catch (...) { p.decodedOk = false; }   // a long text that was cut
    }
    ImGui::Checkbox("Show as text", &S.decodedAsText);
    ImGui::SameLine(); if (ImGui::SmallButton("Copy")) ImGui::SetClipboardText(p.decodedText.c_str());
    if (!p.decodedOk && !S.decodedAsText) { ImGui::SameLine(); ImGui::TextColored(C_WARN, "(output was truncated; showing text instead of a tree)"); }
    ImGui::BeginChild("dec", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    PushMono();
    if (S.decodedAsText || !p.decodedOk) ImGui::InputTextMultiline("##dt", (char*)p.decodedText.c_str(), p.decodedText.size() + 1, ImVec2(-1, -1), ImGuiInputTextFlags_ReadOnly);
    else if (p.decoded.isObj()) for (auto& [k, c] : p.decoded.obj) JsonNode(k.c_str(), c);
    else if (p.decoded.isArr()) JsonNode("root", p.decoded);
    else ImGui::TextUnformatted(Scalar(p.decoded).c_str());
    PopMono();
    ImGui::EndChild();
}

void DrawText() {
    Preview& p = S.pv;
    if (!p.ready) { ImGui::TextColored(C_DIM, p.loading ? "Loading..." : "Pick a member."); return; }
    if (p.text.empty()) { ImGui::TextColored(C_DIM, "Not text."); return; }
    PushMono();
    ImGui::InputTextMultiline("##tx", (char*)p.text.c_str(), p.text.size() + 1, ImVec2(-1, -1), ImGuiInputTextFlags_ReadOnly);
    PopMono();
}

void DrawTextures() {
    Preview& p = S.pv;
    if (!p.ready) { ImGui::TextColored(C_DIM, p.loading ? "Loading..." : "Pick a member."); return; }
    if (p.textures.empty()) { auto it = p.errors.find("textures"); ImGui::TextColored(it != p.errors.end() ? C_BAD : C_DIM, "%s", it != p.errors.end() ? it->second.c_str() : "This member is not a texture dictionary."); return; }
    RequestTexture();
    float listW = 250;
    ImGui::BeginChild("tl", ImVec2(listW, 0), ImGuiChildFlags_Borders);
    for (int i = 0; i < (int)p.textures.size(); i++) {
        auto& t = p.textures[i];
        char b[256]; snprintf(b, sizeof b, "%s##t%d", t.name.c_str(), i);
        if (ImGui::Selectable(b, i == S.texSel)) { S.texSel = i; RequestTexture(); }
        ImGui::SameLine(listW - 90); ImGui::TextColored(C_DIM, "%dx%d", t.w, t.h);
    }
    if (ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput) {
        int d = ImGui::IsKeyPressed(ImGuiKey_DownArrow) ? 1 : ImGui::IsKeyPressed(ImGuiKey_UpArrow) ? -1 : 0;
        if (d) { S.texSel = std::clamp(S.texSel + d, 0, (int)p.textures.size() - 1); RequestTexture(); }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("tv", ImVec2(0, 0));
    ImGui::SetNextItemWidth(85); ImGui::Combo("##bg", &S.texBg, "Checker\0Black\0Gray\0White\0");
    ImGui::SameLine(); if (ImGui::Button("Fit")) S.fitNext = true;
    ImGui::SameLine(); bool one = ImGui::Button("1:1");
    ImGui::SameLine(); ImGui::BeginDisabled(S.texRgba.empty()); if (ImGui::Button("Save PNG")) SaveTexPng(); ImGui::EndDisabled();
    ImGui::SameLine(); ImGui::TextColored(C_DIM, "%d%%", (int)std::lround(S.zoom * 100));
    ImVec2 p0 = ImGui::GetCursorScreenPos(), sz = ImGui::GetContentRegionAvail();
    if (sz.x < 10 || sz.y < 10) { ImGui::EndChild(); return; }
    ImGui::InvisibleButton("##tvp", sz, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p0, ImVec2(p0.x + sz.x, p0.y + sz.y), true);
    if (S.texBg == 0) {
        dl->AddRectFilled(p0, ImVec2(p0.x + sz.x, p0.y + sz.y), IM_COL32(31, 34, 39, 255));
        const float s = 10;
        for (float y = 0; y < sz.y; y += s) for (float x = (fmodf(y / s, 2) < 1 ? 0 : s); x < sz.x; x += 2 * s)
            dl->AddRectFilled(ImVec2(p0.x + x, p0.y + y), ImVec2(p0.x + x + s, p0.y + y + s), IM_COL32(42, 45, 51, 255));
    } else dl->AddRectFilled(p0, ImVec2(p0.x + sz.x, p0.y + sz.y), S.texBg == 1 ? IM_COL32(0, 0, 0, 255) : S.texBg == 2 ? IM_COL32(128, 128, 128, 255) : IM_COL32_WHITE);
    if (S.tex.srv) {
        float dw = (float)S.texW, dh = (float)S.texH;
        if (S.fitNext) {
            S.zoom = std::min(1.0f, std::min((sz.x - 20) / dw, (sz.y - 20) / dh)); if (S.zoom <= 0) S.zoom = 1;
            S.panX = (sz.x - dw * S.zoom) / 2; S.panY = (sz.y - dh * S.zoom) / 2; S.fitNext = false;
        }
        if (one) { S.zoom = 1; S.panX = (sz.x - dw) / 2; S.panY = (sz.y - dh) / 2; }
        ImVec2 m = ImGui::GetIO().MousePos;
        if (hovered && ImGui::GetIO().MouseWheel != 0) {
            float f = ImGui::GetIO().MouseWheel > 0 ? 1.15f : 1 / 1.15f, nz = std::clamp(S.zoom * f, 0.05f, 64.0f);
            float cx = m.x - p0.x, cy = m.y - p0.y;
            S.panX = cx - (cx - S.panX) * nz / S.zoom; S.panY = cy - (cy - S.panY) * nz / S.zoom; S.zoom = nz;
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0)) { S.panX += ImGui::GetIO().MouseDelta.x; S.panY += ImGui::GetIO().MouseDelta.y; }
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) S.fitNext = true;
        ImVec2 a(p0.x + S.panX, p0.y + S.panY), b(a.x + dw * S.zoom, a.y + dh * S.zoom);
        dl->AddImage(S.tex.Ref(), a, b);
        dl->AddRect(ImVec2(a.x - 1, a.y - 1), ImVec2(b.x + 1, b.y + 1), IM_COL32(0, 0, 0, 120));
        if (hovered) {
            int u = (int)floorf((m.x - a.x) / S.zoom), v = (int)floorf((m.y - a.y) / S.zoom);
            if (u >= 0 && v >= 0 && u < S.texW && v < S.texH) {
                const uint8_t* px = &S.texRgba[((size_t)v * S.texW + u) * 4];
                char t[96]; snprintf(t, sizeof t, "x %d  y %d   R %d  G %d  B %d  A %d", u, v, px[0], px[1], px[2], px[3]);
                ImVec2 ts = ImGui::CalcTextSize(t), q(p0.x + sz.x - ts.x - 14, p0.y + sz.y - ts.y - 12);
                dl->AddRectFilled(ImVec2(q.x - 6, q.y - 4), ImVec2(q.x + ts.x + 6, q.y + ts.y + 4), IM_COL32(0, 0, 0, 190), 4);
                dl->AddText(q, IM_COL32(230, 230, 230, 255), t);
            }
        }
    }
    if (S.texLoading) CenterMessage(dl, p0, sz, "Decoding texture...", IM_COL32(200, 205, 215, 255));
    else if (!S.texErr.empty()) CenterMessage(dl, p0, sz, S.texErr, IM_COL32(230, 100, 107, 255));
    dl->PopClipRect();
    ImGui::EndChild();
}

void Draw3D() {
    Preview& p = S.pv;
    if (!p.ready) { ImGui::TextColored(C_DIM, p.loading ? "Loading..." : "Pick a model, collision bounds (v6) or navmesh (v79)."); return; }
    if (!p.isMesh) { ImGui::TextColored(C_DIM, "This member cannot be shown in 3D (version %d).", S.nodes[p.node].version); return; }
    RequestMesh();
    static bool toModel = GetEnvironmentVariableW(L"TTPF_TO_MODEL", nullptr, 0) > 0;     // testing aid: presses the button
    if (toModel) { toModel = false; ModelOpenPath(S.nodes[p.node].path); }
    // tool bar
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(C_DIM, "LOD"); ImGui::SameLine(); ImGui::SetNextItemWidth(70);
    char lodName[16]; snprintf(lodName, sizeof lodName, "%d / %d", S.lod, p.lods);
    if (ImGui::BeginCombo("##lod", lodName)) {
        for (int i = 0; i < p.lods; i++) { char b[16]; snprintf(b, sizeof b, "%d", i); if (ImGui::Selectable(b, i == S.lod)) { S.lod = i; RequestMesh(); } }
        ImGui::EndCombo();
    }
    ImGui::SameLine(); ImGui::TextColored(C_DIM, "Shading"); ImGui::SameLine(); ImGui::SetNextItemWidth(120);
    ImGui::Combo("##sh", &S.mesh.shade, "Textured\0Plain gray\0Part colors\0Normals\0UV checker\0");
    if (S.mesh.shade == SHADE_TEXTURED) {
        ImGui::SameLine(); ImGui::Checkbox("Alpha test", &S.mesh.alphaTest);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Hide pixels whose diffuse alpha is below 0.3 (decals, grilles, glass edges)");
    }
    ImGui::SameLine(); ImGui::Checkbox("Wireframe", &S.mesh.wire);
    ImGui::SameLine(); ImGui::Checkbox("Grid", &S.mesh.grid);
    ImGui::SameLine(); ImGui::Checkbox("Bounding box", &S.mesh.showBounds);
    ImGui::SameLine(); ImGui::Checkbox("Cull back faces", &S.mesh.backfaceCull);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Hide back faces (to check face orientation)");
    ImGui::SameLine(); if (ImGui::Button("Fit")) S.mesh.Fit();
    if (int v = S.nodes[p.node].version; v == 2 || v == 3 || v == 4) {
        ImGui::SameLine(); if (ImGui::Button("Open in Model viewer")) ModelOpenPath(S.nodes[p.node].path);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("With the materials the World view uses");
    }
    ImGui::SameLine(); ImGui::BeginDisabled(S.mesh.empty()); if (ImGui::Button("Save OBJ")) SaveObj(); ImGui::EndDisabled();

    ImVec2 p0 = ImGui::GetCursorScreenPos(), sz = ImGui::GetContentRegionAvail();
    if (sz.x < 20 || sz.y < 20) return;
    // diffuse textures from the ttdb atlases
    int withTex = 0, loaded = 0, missing = 0;
    for (auto& q : S.mesh.parts()) {
        if (!q.diffuse) continue;
        withTex++;
        q.tex = nullptr;     // asked again every frame: the atlas cache may evict textures nobody draws
        if (!q.texFailed && S.mesh.shade == SHADE_TEXTURED) q.tex = atlas::Get(q.diffuse, &q.texFailed);
        loaded += q.tex != nullptr; missing += q.texFailed;
    }
    S.mesh.Draw(sz.x, sz.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    char st[160];
    snprintf(st, sizeof st, "%d parts   %zu vertices   %zu triangles", (int)S.mesh.parts().size(), S.mesh.totalVerts(), S.mesh.totalTris());
    dl->AddText(ImVec2(p0.x + 10, p0.y + 8), IM_COL32(200, 205, 215, 220), st);
    if (S.mesh.shade == SHADE_TEXTURED && !S.mesh.empty()) {
        auto as = atlas::state();
        if (as == atlas::Scanning) snprintf(st, sizeof st, "Indexing texture atlases (data\\ttdb)...");
        else if (as == atlas::Failed) snprintf(st, sizeof st, "Texture atlases unavailable: %s", atlas::error().c_str());
        else if (!withTex) snprintf(st, sizeof st, "No diffuse texture references in this model");
        else snprintf(st, sizeof st, "Diffuse textures: %d of %d parts%s%s", loaded, withTex,
                      missing ? "   (" : "", missing ? (std::to_string(missing) + " not in the atlases; drawn gray)").c_str() : "");
        dl->AddText(ImVec2(p0.x + 10, p0.y + 26), as == atlas::Failed ? IM_COL32(230, 100, 107, 230) : IM_COL32(150, 156, 166, 220), st);
    }
    dl->AddText(ImVec2(p0.x + 10, p0.y + sz.y - 24), IM_COL32(140, 146, 156, 200), "Left drag: orbit   Right/middle (or Shift+left): pan   Wheel: zoom   Double-click / F: fit");
    if (S.meshLoading) CenterMessage(dl, p0, sz, "Reading model...", IM_COL32(200, 205, 215, 255));
    else if (!S.meshErr.empty()) CenterMessage(dl, p0, sz, "Could not read model: " + S.meshErr, IM_COL32(230, 100, 107, 255));
    else if (S.mesh.empty() && S.meshFor >= 0) CenterMessage(dl, p0, sz, "No geometry at this LOD.", IM_COL32(200, 205, 215, 255));
}

// ------------------------------------------------------------------ the panel on the right
void DrawRight() {
    Preview& p = S.pv;
    if (S.inWorld) {
        WorldView& w = S.world;
        if (static int wait = getenv("TTPF_PLACE") ? 120 : 0; wait && !w.empty() && !S.worldLoading && !--wait) {      // testing aid: place:state,..
            for (const char* v = getenv("TTPF_PLACE"); v && *v;) { int p, s; if (sscanf_s(v, "%d:%d", &p, &s) == 2) S.placeState[p] = s; v = strchr(v, ','); if (v) v++; }
            const auto t = std::chrono::steady_clock::now(); ApplyPlaces(); printf("places set in %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count()); fflush(stdout);
        }
        // a right click shows what was clicked: the Info tab comes up with it
        static int picks = 0; static const bool info = getenv("TTPF_INFO") != nullptr; static bool first = info; const bool show = w.picks != picks || std::exchange(first, false); picks = w.picks;
        if (!ImGui::BeginTabBar("wtabs", ImGuiTabBarFlags_FittingPolicyResizeDown)) return;
        if (ImGui::BeginTabItem("Options")) { ImGui::BeginChild("wopts"); DrawWorldOptions(); ImGui::EndChild(); ImGui::EndTabItem(); }
        static bool places = getenv("TTPF_PLACES") != nullptr;
        if (ImGui::BeginTabItem("Places", nullptr, std::exchange(places, false) ? ImGuiTabItemFlags_SetSelected : 0)) { ImGui::BeginChild("wplaces"); DrawWorldPlaces(); ImGui::EndChild(); ImGui::EndTabItem(); }
        const bool open = ImGui::BeginTabItem("Info", nullptr, show ? ImGuiTabItemFlags_SetSelected : 0);
        if (open) { ImGui::BeginChild("winfo"); DrawWorldInfo(); ImGui::EndChild(); ImGui::EndTabItem(); }
        ImGui::EndTabBar(); return;
    }
    if (S.tab == T_3D && !S.mesh.empty()) {
        char t[48]; snprintf(t, sizeof t, "PARTS (%d)", (int)S.mesh.parts().size());
        SectionTitle(t);
        if (ImGui::SmallButton("All")) for (auto& q : S.mesh.parts()) q.visible = true;
        ImGui::SameLine(); if (ImGui::SmallButton("None")) for (auto& q : S.mesh.parts()) q.visible = false;
        ImGui::SameLine(); if (ImGui::SmallButton("Hide collision")) for (auto& q : S.mesh.parts()) if (q.name.find("collision") != std::string::npos || q.name.find("collision") != std::string::npos) q.visible = false;
        S.mesh.highlight = -1;
        ImGui::BeginChild("parts", ImVec2(0, 0));
        for (int i = 0; i < (int)S.mesh.parts().size(); i++) {
            auto& q = S.mesh.parts()[i];
            ImGui::PushID(i);
            ImGui::Checkbox("##v", &q.visible); ImGui::SameLine();
            ImGui::ColorButton("##c", ImVec4(q.color[0], q.color[1], q.color[2], 1), ImGuiColorEditFlags_NoTooltip, ImVec2(12, 12)); ImGui::SameLine();
            ImGui::TextUnformatted(q.name.c_str());
            ImVec2 rmin = ImGui::GetItemRectMin(), rmax = ImGui::GetItemRectMax();
            if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ImVec2(rmin.x - 60, rmin.y), ImVec2(rmax.x + 400, rmax.y))) {
                S.mesh.highlight = i;
                std::string tx;
                if (q.diffuse) {
                    std::string where = atlas::Where(q.diffuse);
                    tx = "\ndiffuse " + ttpf::Hex(q.diffuse, 16) + "\n" + (where.empty() ? std::string("(not in the ttdb atlases)") : where);
                }
                ImGui::SetTooltip("%zu vertices, %zu triangles%s\nsize: %.2f x %.2f x %.2f%s", q.pos.size() / 3, q.idx.size() / 3, q.hasUV ? ", has UVs" : "",
                                  q.bmax[0] - q.bmin[0], q.bmax[1] - q.bmin[1], q.bmax[2] - q.bmin[2], tx.c_str());
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        return;
    }
    if (S.tab == T_TEXTURES && !p.textures.empty()) {
        auto& t = p.textures[std::clamp(S.texSel, 0, (int)p.textures.size() - 1)];
        SectionTitle("TEXTURE");
        if (ImGui::BeginTable("ti", 2, ImGuiTableFlags_SizingFixedFit)) {
            ImGui::TableSetupColumn("k", 0, 90); ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
            KV("Name", "%s", t.name.c_str()); KV("Size", "%d x %d", t.w, t.h);
            KV("DXGI", "%s (%d)", ttpf::DxgiName(t.dxgi), t.dxgi); KV("Mip", "%d", t.levels); KV("Type", "%s", t.kind.c_str());
            ImGui::EndTable();
        }
        ImGui::TextColored(C_DIM, "%d textures", (int)p.textures.size());
        return;
    }
    SectionTitle("SELECTION");
    if (S.sel < 0) { ImGui::TextColored(C_DIM, "Pick an item on the left."); return; }
    Node& n = S.nodes[S.sel];
    ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(n.path.c_str()); ImGui::PopTextWrapPos();
    if (ImGui::BeginTable("si", 2, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("k", 0, 90); ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
        if (!n.alias.empty()) KV("Internal name", "%s", n.alias.c_str());
        KV("Type", "%s", (p.ready ? p.type : n.type).c_str());
        if (n.size >= 0) KV("Size", "%s", FmtBytes(n.size).c_str());
        if (n.version >= 0) KV("Resource version", "%d", n.version);
        if (p.ready) {
            if (p.isMesh) KV("LOD", "%d", p.lods);
            if (!p.textures.empty()) KV("Textures", "%d", (int)p.textures.size());
        }
        ImGui::EndTable();
    }
    if (n.kind == K_MEMBER && p.ready) {
        SectionTitle("ACTIONS");
        if (ImGui::Button("Extract raw...", ImVec2(-1, 0))) ExtractRaw();
        if (p.isMesh && ImGui::Button("Open in 3D", ImVec2(-1, 0))) S.forceTab = T_3D;
        if (!p.textures.empty() && ImGui::Button("Show textures", ImVec2(-1, 0))) S.forceTab = T_TEXTURES;
    }
    SectionTitle("LEGEND");
    const char* legend[] = {"archive", "folder", "nested archive", "model (v2-4)", "texture dictionary (v5)", "other"};
    ImU32 cols[] = {IM_COL32(232, 178, 82, 255), IM_COL32(200, 170, 110, 255), IM_COL32(150, 130, 230, 255), IM_COL32(90, 200, 150, 255), IM_COL32(90, 170, 255, 255), IM_COL32(140, 146, 156, 255)};
    for (int i = 0; i < 6; i++) { ImGui::ColorButton(legend[i], ImGui::ColorConvertU32ToFloat4(cols[i]), ImGuiColorEditFlags_NoTooltip, ImVec2(10, 10)); ImGui::SameLine(); ImGui::TextColored(C_DIM, "%s", legend[i]); }
}
} // namespace app
