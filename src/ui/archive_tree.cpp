// The archives: the tree on the left, search, extraction
#include "app_state.h"

namespace app {
void ResetTree() {
    S.nodes.clear(); S.roots.clear(); S.rows.clear(); S.rowsDirty = true; S.sel = -1; S.results.clear(); S.searchMode = false;
    S.pv = Preview(); S.mesh.Clear(); S.tex.Release(); S.texFor = -1; S.meshFor = -1;
}
int AddNode(const json::Value& r, int parent) {
    Node n;
    n.bid = r["id"].i32(); n.label = r["label"].str();
    std::string k = r["kind"].str();
    n.kind = k == "root" ? K_ROOT : k == "folder" ? K_FOLDER : k == "archive" ? K_ARCHIVE : K_MEMBER;
    n.size = r["size"].isNum() ? r["size"].i64() : -1;
    n.version = r["version"].isNum() ? r["version"].i32() : -1;
    n.parent = parent;
    if (n.kind == K_ROOT) n.type = "archive"; else if (n.kind == K_FOLDER) n.type = "folder"; else if (n.kind == K_ARCHIVE) n.type = "rpf9";
    if (parent >= 0) { n.depth = S.nodes[parent].depth + 1; n.path = S.nodes[parent].path + "/" + n.label; }
    else n.path = n.label;
    S.nodes.push_back(std::move(n));
    return (int)S.nodes.size() - 1;
}

void LoadChildren(int i) {
    Node& n = S.nodes[i];
    if (n.loaded || n.loading) return;
    n.loading = true;
    Ask("ls", "\"node\":" + std::to_string(n.bid), [i](Reply& r) {
        if (i >= (int)S.nodes.size()) return;
        S.nodes[i].loading = false; S.nodes[i].loaded = true;
        if (!r.ok) { S.status = S.nodes[i].label + ": " + r.error; return; }
        std::vector<int> kids;
        for (auto& row : r.head["rows"].arr) kids.push_back(AddNode(row, i));
        S.nodes[i].kids = std::move(kids);
        S.rowsDirty = true;
    });
}

static int PreferredTab(const Preview& p) {
    if (p.isMesh) return T_3D;
    if (!p.textures.empty()) return T_TEXTURES;
    if (!p.decodedText.empty()) return T_DECODED;
    if (!p.text.empty()) return T_TEXT;
    return T_INFO;
}

void SelectNode(int i) {
    if (i < 0 || i >= (int)S.nodes.size()) return;
    S.sel = i; S.scrollToSel = true;
    Node& n = S.nodes[i];
    if (n.bid < 0) { OpenPath(n.path, i); return; }     // known by its path only
    int g = ++S.gen;
    S.pv = Preview(); S.pv.node = i; S.arrayLimit.clear();
    S.mesh.Clear(); S.meshFor = -1; S.meshErr.clear(); S.lod = 0;
    S.tex.Release(); S.texFor = -1; S.texSel = 0; S.texErr.clear(); S.fitNext = true;
    if (n.kind != K_MEMBER) return;
    S.pv.loading = true;
    std::string args = "\"node\":" + std::to_string(n.bid) + ",\"path\":" + json::Quote(n.path) + ",\"label\":" + json::Quote(n.label);
    Ask("preview", args, [g, i](Reply& r) {
        if (g != S.gen) return;
        Preview& p = S.pv; p.loading = false;
        if (!r.ok) { p.error = r.error; S.forceTab = T_INFO; return; }
        const auto& h = r.head;
        p.ready = true; p.info = h["info"].str(); p.type = h["type"].str(); p.text = h["text"].str();
        p.decodedText = h["decoded"].str(); p.size = h["size"].i64(); p.lods = std::max(1, h["lods"].i32(1));
        p.isMesh = h["is_mesh"].boolean(); p.isScript = h["is_script"].boolean(); p.displayName = h["display_name"].str();
        if (!p.displayName.empty() && p.displayName != S.nodes[i].label) S.nodes[i].alias = p.displayName;
        p.head = std::move(r.bin);
        for (auto& [k, v] : h["errors"].obj) p.errors[k] = v.str();
        for (auto& t : h["textures"].arr)
            p.textures.push_back({t["index"].i32(), t["name"].str(), t["kind"].str(), t["width"].i32(), t["height"].i32(), t["dxgi"].i32(), t["levels"].i32()});
        if (S.nodes[i].type.empty()) S.nodes[i].type = p.type;
        int want = S.cmdTab >= 0 ? S.cmdTab : PreferredTab(p);
        S.cmdTab = -1;
        S.forceTab = want;
        if (want == T_3D) { if (S.cmdLod > 0 && S.cmdLod < p.lods) S.lod = S.cmdLod; S.cmdLod = 0; RequestMesh(); }
        if (want == T_TEXTURES) RequestTexture();
    }, "preview");
}

void OpenPath(const std::string& path, int into) {
    Ask("open_path", "\"path\":" + json::Quote(path), [path, into](Reply& r) {
        if (!r.ok) { S.status = "Could not open: " + r.error; return; }
        int i = into;
        if (i < 0 || i >= (int)S.nodes.size()) { i = AddNode(r.head["row"], -1); S.nodes[i].depth = 0; }
        else {
            const auto& row = r.head["row"];
            S.nodes[i].bid = row["id"].i32();
            std::string k = row["kind"].str();
            S.nodes[i].kind = k == "folder" ? K_FOLDER : k == "archive" ? K_ARCHIVE : K_MEMBER;
        }
        S.nodes[i].path = path;
        if (S.sel == into || into < 0) SelectNode(i);
    }, "open_path");
}

void RequestMesh() {
    if (S.pv.node < 0 || !S.pv.ready || !S.pv.isMesh) return;
    if (S.meshFor == S.pv.node * 64 + S.lod || S.meshLoading) return;
    S.meshLoading = true; S.meshErr.clear();
    int g = S.gen, key = S.pv.node * 64 + S.lod;
    Ask("mesh", "\"node\":" + std::to_string(S.nodes[S.pv.node].bid) + ",\"lod\":" + std::to_string(S.lod), [g, key](Reply& r) {
        S.meshLoading = false;
        if (g != S.gen) { RequestMesh(); return; }
        S.meshFor = key;
        if (!r.ok) { S.meshErr = r.error; S.mesh.Clear(); return; }
        std::vector<MeshPart> parts;
        size_t off = 0; const uint8_t* b = r.bin.data(); size_t n = r.bin.size();
        auto take = [&](std::vector<float>& v, size_t count) {
            if (off + count * 4 > n) throw std::runtime_error("short data");
            v.resize(count); memcpy(v.data(), b + off, count * 4); off += count * 4;
        };
        try {
            for (auto& pi : r.head["parts"].arr) {
                MeshPart p; p.name = pi["name"].str();
                size_t nv = (size_t)pi["vertices"].i64(), nt = (size_t)pi["triangles"].i64();
                p.hasUV = pi["uv"].boolean();
                std::string dh = pi["diffuse"].str();
                if (!dh.empty()) p.diffuse = strtoull(dh.c_str(), nullptr, 16);
                take(p.pos, nv * 3); take(p.nrm, nv * 3);
                if (p.hasUV) take(p.uv, nv * 2);
                if (off + nt * 12 > n) throw std::runtime_error("short index data");
                p.idx.resize(nt * 3); memcpy(p.idx.data(), b + off, nt * 12); off += nt * 12;
                parts.push_back(std::move(p));
            }
        } catch (std::exception& e) { S.meshErr = e.what(); }
        S.mesh.SetParts(std::move(parts));
    }, "mesh");
}

void RequestTexture() {
    Preview& p = S.pv;
    if (p.node < 0 || p.textures.empty() || S.texLoading) return;
    if (S.texFor == p.node * 4096 + S.texSel) return;
    S.texLoading = true; S.texErr.clear();
    int g = S.gen, key = p.node * 4096 + S.texSel, idx = p.textures[std::clamp(S.texSel, 0, (int)p.textures.size() - 1)].index;
    Ask("texture", "\"node\":" + std::to_string(S.nodes[p.node].bid) + ",\"index\":" + std::to_string(idx), [g, key](Reply& r) {
        S.texLoading = false;
        if (g != S.gen || key != S.pv.node * 4096 + S.texSel) { RequestTexture(); return; }
        S.texFor = key;
        if (!r.ok) { S.texErr = r.error; S.tex.Release(); return; }
        S.texW = r.head["width"].i32(); S.texH = r.head["height"].i32();
        S.texRgba = std::move(r.bin);
        if ((size_t)S.texW * S.texH * 4 == S.texRgba.size()) S.tex.Upload(S.texRgba.data(), S.texW, S.texH);
        else S.texErr = "unexpected texture size";
        S.fitNext = true;
    }, "texture");
}

// ------------------------------------------------------------------ dialoglar
std::wstring SaveDialog(const std::wstring& def, const wchar_t* filter, const wchar_t* ext) {
    wchar_t buf[MAX_PATH]; wcsncpy_s(buf, def.c_str(), _TRUNCATE);
    for (wchar_t* c = buf; *c; c++) if (wcschr(L"\\/:*?\"<>|#", *c)) *c = L'_';
    OPENFILENAMEW o = {sizeof o}; o.hwndOwner = g_hwnd; o.lpstrFilter = filter; o.lpstrFile = buf; o.nMaxFile = MAX_PATH;
    o.lpstrDefExt = ext; o.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    return GetSaveFileNameW(&o) ? std::wstring(buf) : std::wstring();
}

void ExtractRaw() {
    if (S.pv.node < 0) return;
    Node& n = S.nodes[S.pv.node];
    std::wstring out = SaveDialog(Wide(n.label), L"All files\0*.*\0", L"");
    if (out.empty()) return;
    Ask("extract", "\"node\":" + std::to_string(n.bid) + ",\"out\":" + json::Quote(Utf8(out)), [out](Reply& r) {
        S.status = r.ok ? "Extracted: " + Utf8(out) + " (" + FmtBytes(r.head["written"].i64()) + ")" : "Extract failed: " + r.error;
    });
}

void SaveObj() {
    if (S.pv.node < 0 || S.mesh.empty()) return;
    std::wstring out = SaveDialog(Wide(S.nodes[S.pv.node].label + "_lod" + std::to_string(S.lod) + ".obj"), L"Wavefront OBJ (*.obj)\0*.obj\0", L"obj");
    if (out.empty()) return;
    S.status = S.mesh.SaveObj(out) ? "Saved: " + Utf8(out) : "Could not save OBJ.";
}

void SaveTexPng() {
    if (S.texRgba.empty() || S.pv.textures.empty()) return;
    std::string name = S.pv.textures[std::clamp(S.texSel, 0, (int)S.pv.textures.size() - 1)].name;
    std::wstring out = SaveDialog(Wide(name + ".png"), L"PNG image (*.png)\0*.png\0", L"png");
    if (out.empty()) return;
    S.status = SavePNG(out, S.texW, S.texH, S.texRgba.data()) ? "Saved: " + Utf8(out) : "Could not save PNG.";
}

// ------------------------------------------------------------------ the panel on the left: the tree
static bool Matches(int i, const std::string& q) { return Lower(S.nodes[i].label).find(q) != std::string::npos; }
static bool SubtreeMatch(int i, const std::string& q, std::vector<int>& out) {
    // filter: those among the loaded nodes that match, and what they are in
    size_t mark = out.size();
    out.push_back(i);
    bool any = Matches(i, q);
    if (S.nodes[i].loaded) for (int k : S.nodes[i].kids) any |= SubtreeMatch(k, q, out);
    if (!any) out.resize(mark);
    return any;
}

static void Flatten(int i, std::vector<int>& out) {
    out.push_back(i);
    if (S.nodes[i].open && S.nodes[i].loaded) for (int k : S.nodes[i].kids) Flatten(k, out);
}
static void RebuildRows() {
    S.rows.clear();
    std::string q = Lower(S.filter);
    if (q.empty()) for (int r : S.roots) Flatten(r, S.rows);
    else for (int r : S.roots) SubtreeMatch(r, q, S.rows);
    S.rowsDirty = false;
}

static void Toggle(int i) {
    Node& n = S.nodes[i];
    if (n.kind == K_MEMBER) return;
    n.open = !n.open;
    if (n.open) LoadChildren(i);
    S.rowsDirty = true;
}

static ImU32 KindColor(const Node& n) {
    switch (n.kind) {
    case K_ROOT: return IM_COL32(232, 178, 82, 255);
    case K_FOLDER: return IM_COL32(200, 170, 110, 255);
    case K_ARCHIVE: return IM_COL32(150, 130, 230, 255);
    }
    if (n.version >= 2 && n.version <= 4) return IM_COL32(90, 200, 150, 255);
    if (n.version == 5) return IM_COL32(90, 170, 255, 255);
    return IM_COL32(140, 146, 156, 255);
}

static void DrawRows(const std::vector<int>& rows, bool tree) {
    std::vector<int> needType;
    ImGuiTableFlags tf = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Resizable;
    if (!ImGui::BeginTable(tree ? "tree" : "results", 4, tf, ImVec2(0, 0))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Type", 0, 62);
    ImGui::TableSetupColumn("Size", 0, 62);
    ImGui::TableSetupColumn("Ver", 0, 24);
    ImGui::TableHeadersRow();
    // klavye
    int selRow = -1;
    for (int r = 0; r < (int)rows.size(); r++) if (rows[r] == S.sel) { selRow = r; break; }
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::GetIO().WantTextInput && !rows.empty()) {
        int d = ImGui::IsKeyPressed(ImGuiKey_DownArrow) ? 1 : ImGui::IsKeyPressed(ImGuiKey_UpArrow) ? -1 : ImGui::IsKeyPressed(ImGuiKey_PageDown) ? 20 : ImGui::IsKeyPressed(ImGuiKey_PageUp) ? -20 : 0;
        if (d) { int n = std::clamp(selRow < 0 ? 0 : selRow + d, 0, (int)rows.size() - 1); SelectNode(rows[n]); selRow = n; }
        if (tree && selRow >= 0) {
            Node& n = S.nodes[rows[selRow]];
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) && n.kind != K_MEMBER && !n.open) Toggle(rows[selRow]);
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) {
                if (n.open) Toggle(rows[selRow]);
                else if (n.parent >= 0) SelectNode(n.parent);
            }
        }
    }
    float rh = ImGui::GetTextLineHeightWithSpacing();
    if (S.scrollToSel && selRow >= 0) {
        float y = selRow * rh, top = ImGui::GetScrollY(), hh = ImGui::GetWindowHeight() - rh * 3;
        if (y < top) ImGui::SetScrollY(y); else if (y > top + hh) ImGui::SetScrollY(y - hh);
        S.scrollToSel = false;
    }
    ImGuiListClipper clip; clip.Begin((int)rows.size());
    while (clip.Step()) for (int r = clip.DisplayStart; r < clip.DisplayEnd; r++) {
        int i = rows[r]; Node& n = S.nodes[i];
        ImGui::TableNextRow(); ImGui::TableNextColumn();
        ImGui::PushID(i);
        float x0 = ImGui::GetCursorPosX();
        float indent = tree ? n.depth * 14.0f : 0;
        if (ImGui::Selectable("##row", i == S.sel, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_AllowOverlap)) {
            ImVec2 mp = ImGui::GetIO().MousePos; float itemX = ImGui::GetItemRectMin().x;
            bool onArrow = tree && mp.x < itemX + indent + 16 && mp.x >= itemX + indent - 2;
            if (onArrow || ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) Toggle(i);
            if (!onArrow) { SelectNode(i); S.scrollToSel = false; }
        }
        if (ImGui::IsItemHovered() && ImGui::GetIO().KeyCtrl) ImGui::SetTooltip("%s", n.path.c_str());
        if (ImGui::BeginPopupContextItem("ctx")) {
            if (n.kind == K_MEMBER) {
                if (ImGui::MenuItem("Preview")) SelectNode(i);
                if (ImGui::MenuItem("Extract raw...")) { SelectNode(i); ExtractRaw(); }
            } else if (ImGui::MenuItem(n.open ? "Collapse" : "Expand")) Toggle(i);
            if (ImGui::MenuItem("Copy path")) ImGui::SetClipboardText(n.path.c_str());
            ImGui::EndPopup();
        }
        ImGui::SameLine(); ImGui::SetCursorPosX(x0 + indent);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos(); float th = ImGui::GetTextLineHeight();
        if (tree && n.kind != K_MEMBER) {
            ImU32 c = IM_COL32(160, 166, 176, 255);
            float cx = p.x + 6, cy = p.y + th / 2;
            if (n.open) dl->AddTriangleFilled(ImVec2(cx - 4, cy - 2), ImVec2(cx + 4, cy - 2), ImVec2(cx, cy + 3), c);
            else dl->AddTriangleFilled(ImVec2(cx - 2, cy - 4), ImVec2(cx - 2, cy + 4), ImVec2(cx + 3, cy), c);
        }
        float ix = p.x + (tree ? 16 : 0);
        dl->AddRectFilled(ImVec2(ix, p.y + th / 2 - 4), ImVec2(ix + 8, p.y + th / 2 + 4), KindColor(n), n.kind == K_MEMBER ? 1.0f : 2.0f);
        ImGui::SetCursorScreenPos(ImVec2(ix + 13, p.y));
        if (tree) ImGui::TextUnformatted(n.label.c_str());
        else ImGui::TextUnformatted(n.path.c_str());
        if (!n.alias.empty()) { ImGui::SameLine(); ImGui::TextColored(C_ACC, "%s", n.alias.c_str()); }
        if (n.loading) { ImGui::SameLine(); ImGui::TextColored(C_DIM, "..."); }
        ImGui::TableNextColumn();
        if (n.type.empty() && n.kind == K_MEMBER) { if (!n.typeAsked) needType.push_back(i); ImGui::TextColored(C_DIM, "-"); }
        else ImGui::TextColored(C_DIM, "%s", n.type.c_str());
        ImGui::TableNextColumn(); if (n.size >= 0) ImGui::TextColored(C_DIM, "%s", FmtBytes(n.size).c_str());
        ImGui::TableNextColumn(); if (n.version >= 0) ImGui::TextColored(C_DIM, "%d", n.version);
        ImGui::PopID();
    }
    ImGui::EndTable();
    if (!needType.empty()) {
        std::string ids;
        for (int i : needType) { S.nodes[i].typeAsked = true; ids += (ids.empty() ? "" : ",") + std::to_string(S.nodes[i].bid); }
        std::map<int, int> back; for (int i : needType) back[S.nodes[i].bid] = i;
        Ask("types", "\"nodes\":[" + ids + "]", [back](Reply& r) {
            if (!r.ok) return;
            for (auto& [k, v] : r.head["types"].obj) {
                auto it = back.find(atoi(k.c_str()));
                if (it != back.end() && it->second < (int)S.nodes.size()) S.nodes[it->second].type = v.str();
            }
        });
    }
}

void RunSearch() {
    if (!S.search[0] || S.searching) return;
    S.searching = true; S.searchMode = true; S.searchInfo = "Searching... (the first search reads every name)";
    std::string q = S.search;
    Ask("search", "\"text\":" + json::Quote(q), [q](Reply& r) {
        S.searching = false;
        if (!r.ok) { S.searchInfo = "Search error: " + r.error; return; }
        S.results.clear();
        for (auto& row : r.head["rows"].arr) {
            Node n; n.path = row["path"].str();
            size_t sl = n.path.rfind('/'); n.label = sl == std::string::npos ? n.path : n.path.substr(sl + 1);
            n.size = row["size"].isNum() ? row["size"].i64() : -1; n.version = row["version"].isNum() ? row["version"].i32() : -1;
            n.kind = row["kind"].str() == "archive" ? K_ARCHIVE : K_MEMBER; if (n.kind == K_ARCHIVE) n.type = "rpf9"; n.bid = row["id"].i32(-1);
            S.nodes.push_back(std::move(n)); S.results.push_back((int)S.nodes.size() - 1);
        }
        char b[160]; snprintf(b, sizeof b, "\"%s\": %d results%s (%s names indexed)", q.c_str(), (int)S.results.size(),
                              S.results.size() >= 5000 ? " (first 5000)" : "", std::to_string(r.head["total_indexed"].i64()).c_str());
        S.searchInfo = b;
    }, "search");
}

void DrawLeft() {
    if (!S.files) {
        ImGui::PushTextWrapPos(0); ImGui::TextColored(C_BAD, "%s", S.filesError.c_str()); ImGui::PopTextWrapPos();
        if (ImGui::Button("Settings...")) S.settingsOpen = true;
        ImGui::SameLine(); if (ImGui::Button("Retry")) StartFiles();
        return;
    }

    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##q", "Search all archives (Enter): ambulance, vehicles_...", S.search, sizeof S.search, ImGuiInputTextFlags_EnterReturnsTrue)) RunSearch();
    if (S.searchMode) {
        if (ImGui::SmallButton("< Back to tree")) S.searchMode = false;
        ImGui::SameLine(); ImGui::TextColored(S.searching ? C_WARN : C_DIM, "%s", S.searchInfo.c_str());
        DrawRows(S.results, false);
        return;
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##f", "Filter expanded folders", S.filter, sizeof S.filter)) S.rowsDirty = true;
    if (S.rowsDirty) RebuildRows();
    DrawRows(S.rows, true);
}
} // namespace app
