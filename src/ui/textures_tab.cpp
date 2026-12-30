// TTPF textures: the list, the picture, the grid, hex, the file's structure
#include "textures_state.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstring>

namespace textures {
static void SectionTitle(const char* s) { ImGui::PushStyleColor(ImGuiCol_Text, C_DIM); ImGui::SeparatorText(s); ImGui::PopStyleColor(); }
static void KV(const char* k, const char* fmt, ...) {
    ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextColored(C_DIM, "%s", k); ImGui::TableNextColumn();
    va_list a; va_start(a, fmt); ImGui::TextWrappedV(fmt, a); va_end(a);
}
static void PushMono() { if (A.mono) ImGui::PushFont(A.mono, ImGui::GetStyle().FontSizeBase - 2.5f); }
static void PopMono() { if (A.mono) ImGui::PopFont(); }
static void Mono(const char* fmt, ...) {
    PushMono();
    va_list a; va_start(a, fmt); ImGui::TextV(fmt, a); va_end(a);
    PopMono();
}

static void CenterMessage(ImDrawList* dl, ImVec2 p0, ImVec2 sz, const std::string& msg, ImU32 col) {
    float wrap = std::min(560.0f, sz.x - 40);
    ImVec2 ts = ImGui::CalcTextSize(msg.c_str(), nullptr, false, wrap);
    ImVec2 c(p0.x + (sz.x - ts.x) / 2, p0.y + (sz.y - ts.y) / 2);
    dl->AddRectFilled(ImVec2(c.x - 16, c.y - 12), ImVec2(c.x + ts.x + 16, c.y + ts.y + 12), IM_COL32(0, 0, 0, 170), 8);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), c, col, msg.c_str(), nullptr, wrap);
}

// ---- sol panel ----
void DrawLeft() {
    SectionTitle("FILES");
    float fh = std::min(140.0f, std::max(1, (int)A.files.size()) * ImGui::GetTextLineHeightWithSpacing() + 8);
    ImGui::BeginChild("files", ImVec2(0, fh));
    if (A.files.empty()) ImGui::TextColored(C_DIM, "No file opened yet.");
    for (int i = 0; i < (int)A.files.size(); i++) {
        auto& f = *A.files[i];
        ImGui::PushID(i);
        float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        if (ImGui::Selectable(f.name.c_str(), i == A.cur, ImGuiSelectableFlags_AllowOverlap)) SelectFile(i);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s%s%s", Utf8(f.path).c_str(), f.error.empty() ? "" : "\nError: ", f.error.c_str());
        if (!f.error.empty()) { const char* s = "error"; ImGui::SameLine(right - ImGui::CalcTextSize(s).x); ImGui::TextColored(C_BAD, "%s", s); }
        else if (f.archive) { char b[32]; snprintf(b, sizeof b, "%u textures", (unsigned)f.archive->textures.size()); ImGui::SameLine(right - ImGui::CalcTextSize(b).x); ImGui::TextColored(C_DIM, "%s", b); }
        ImGui::PopID();
    }
    ImGui::EndChild();

    SectionTitle("TEXTURES");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##s", "Search: index, 1024x512, 0x23B, BC7...", A.search, sizeof A.search)) A.rowsDirty = true;
    float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2;
    ImGui::SetNextItemWidth(half);
    if (ImGui::Combo("##c", &A.fCodec, "All formats\0BC1\0BC3\0BC5\0BC6H\0BC7\0BC4\0Uncompressed\0")) A.rowsDirty = true;
    ImGui::SameLine(); ImGui::SetNextItemWidth(half);
    if (ImGui::Combo("##z", &A.fSize, "All sizes\0>= 2048\0>= 1024\0>= 512\0< 256\0")) A.rowsDirty = true;
    if (ImGui::Checkbox("Decodable only", &A.fSupported)) A.rowsDirty = true;
    if (A.rowsDirty) RebuildRows();

    Archive* ar = CurArchive();
    ImGuiTableFlags tf = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Sortable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
    if (ImGui::BeginTable("tex", 5, tf, ImVec2(0, 0))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_DefaultSort, 48);
        ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Code", 0, 46);
        ImGui::TableSetupColumn("Type", 0, 40);
        ImGui::TableSetupColumn("Ch", 0, 22);
        ImGui::TableHeadersRow();
        if (ImGuiTableSortSpecs* ss = ImGui::TableGetSortSpecs()) if (ss->SpecsDirty && ss->SpecsCount) {
            A.sortCol = ss->Specs[0].ColumnIndex; A.sortAsc = ss->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
            ss->SpecsDirty = false; RebuildRows();
        }
        // moving with the keyboard
        int selRow = -1;
        for (int i = 0; i < (int)A.rows.size(); i++) if (A.rows[i] == A.sel) { selRow = i; break; }
        if (ar && ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::GetIO().WantTextInput && !A.rows.empty()) {
            int d = ImGui::IsKeyPressed(ImGuiKey_DownArrow) ? 1 : ImGui::IsKeyPressed(ImGuiKey_UpArrow) ? -1 : ImGui::IsKeyPressed(ImGuiKey_PageDown) ? 20 : ImGui::IsKeyPressed(ImGuiKey_PageUp) ? -20 : 0;
            if (d) { int n = std::clamp(selRow < 0 ? 0 : selRow + d, 0, (int)A.rows.size() - 1); SelectTex(A.rows[n]); selRow = n; }
        }
        if (ar) {
            if (A.scrollToSel && selRow >= 0) {
                float rh = ImGui::GetTextLineHeightWithSpacing();
                float y = selRow * rh, top = ImGui::GetScrollY(), hh = ImGui::GetWindowHeight() - rh * 2;
                if (y < top) ImGui::SetScrollY(y); else if (y > top + hh) ImGui::SetScrollY(y - hh);
                A.scrollToSel = false;
            }
            PushMono();
            ImGuiListClipper clip; clip.Begin((int)A.rows.size());
            while (clip.Step()) for (int r = clip.DisplayStart; r < clip.DisplayEnd; r++) {
                const Texture& t = ar->textures[A.rows[r]];
                ImGui::TableNextRow(); ImGui::TableNextColumn();
                char id[32]; snprintf(id, sizeof id, "%d##r", t.index);
                if (ImGui::Selectable(id, t.index == A.sel, ImGuiSelectableFlags_SpanAllColumns)) { SelectTex(t.index); A.scrollToSel = false; }
                ImGui::TableNextColumn(); ImGui::Text("%dx%d", t.width, t.height);
                ImGui::TableNextColumn(); ImGui::Text("%03X", t.fmt);
                ImGui::TableNextColumn(); if (t.supported) ImGui::TextUnformatted(CodecName(t.guess)); else ImGui::TextColored(C_BAD, "%s", CodecName(t.guess));
                ImGui::TableNextColumn(); ImGui::Text("%d", (int)t.chunks.size());
            }
            PopMono();
        }
        ImGui::EndTable();
    }
}

// ---- preview ----
void DrawPreview() {
    Archive* ar = CurArchive();
    bool have = ar && A.sel >= 0;
    ImGui::BeginDisabled(!have);
    // row 1
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(C_DIM, "Mip"); ImGui::SameLine();
    ImGui::SetNextItemWidth(150);
    char prev[64] = "-";
    if (have && A.mipSel < (int)A.img.mips.size()) snprintf(prev, sizeof prev, "%d: %dx%d", A.mipSel, A.img.mips[A.mipSel].w, A.img.mips[A.mipSel].h);
    if (ImGui::BeginCombo("##mip", prev)) {
        for (auto& m : A.img.mips) {
            char b[64]; snprintf(b, sizeof b, "%d: %dx%d%s", m.level, m.w, m.h, m.packed ? "  (tail)" : "");
            ImGui::BeginDisabled(m.chunk < 0);
            if (ImGui::Selectable(b, m.level == A.mipSel)) { A.mipSel = m.level; DecodeCurrent(true); }
            ImGui::EndDisabled();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine(); ImGui::TextColored(C_DIM, "Decoder"); ImGui::SameLine(); ImGui::SetNextItemWidth(105);
    if (ImGui::Combo("##codec", &A.codecSel, "Auto\0BC1\0BC3\0BC4\0BC5\0BC7\0")) DecodeCurrent(false);
    ImGui::SameLine(); ImGui::TextColored(C_DIM, "Swizzle"); ImGui::SameLine(); ImGui::SetNextItemWidth(120);
    if (ImGui::Combo("##swz", &A.swzSel, "Auto\0None (linear)\0Custom pattern\0")) DecodeCurrent(false);
    if (A.swzSel == 2) {
        ImGui::SameLine(); ImGui::SetNextItemWidth(200);
        PushMono();
        if (ImGui::InputText("##pat", A.customPat, sizeof A.customPat, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsNoBlank)) DecodeCurrent(false);
        PopMono();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Block index bits, lowest first: x or y. Press Enter to apply.");
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!A.hasImg && !A.finding);
    if (A.finding) { if (ImGui::Button("Stop")) A.findCancel = true; }
    else if (ImGui::Button("Find pattern")) StartFind();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Tries to find the block order by looking at the image.\nThe pattern found is saved for textures of the same size and tile mode.");

    // row 2
    const char* cn[4] = {"R", "G", "B", "A"};
    const ImVec4 cc[4] = {ImVec4(1, .48f, .48f, 1), ImVec4(.48f, 1, .61f, 1), ImVec4(.48f, .72f, 1, 1), ImVec4(1, 1, 1, 1)};
    for (int c = 0; c < 4; c++) {
        if (c) ImGui::SameLine(0, 3);
        ImGui::PushStyleColor(ImGuiCol_Text, A.chans[c] ? cc[c] : C_DIM);
        ImGui::PushStyleColor(ImGuiCol_Button, A.chans[c] ? ImVec4(.15f, .25f, .37f, 1) : ImGui::GetStyle().Colors[ImGuiCol_Button]);
        if (ImGui::Button(cn[c], ImVec2(28, 0))) {
            if (ImGui::GetIO().KeyShift || ImGui::GetIO().KeyCtrl) for (int k = 0; k < 4; k++) A.chans[k] = k == c;
            else A.chans[c] = !A.chans[c];
            A.texDirty = true;
        }
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click: toggle channel\nShift+click: show only this channel as grayscale");
    }
    ImGui::SameLine(); ImGui::SetNextItemWidth(85); ImGui::Combo("##bg", &A.bg, "Checker\0Black\0Gray\0White\0");
    ImGui::SameLine(0, 14);
    bool zoomOut = ImGui::Button("-"); ImGui::SameLine(0, 3);
    ImGui::AlignTextToFramePadding(); ImGui::Text("%4d%%", (int)std::lround(A.zoom * 100)); ImGui::SameLine(0, 3);
    bool zoomIn = ImGui::Button("+"); ImGui::SameLine();
    if (ImGui::Button("Fit")) A.fitNext = true; ImGui::SameLine();
    bool one = ImGui::Button("1:1"); ImGui::SameLine();
    if (ImGui::Button("Rotate")) { A.rot = (A.rot + 1) % 4; A.fitNext = true; } ImGui::SameLine();
    if (ImGui::Button(A.flip ? "Flip *" : "Flip")) A.flip = !A.flip; ImGui::SameLine(0, 14);
    ImGui::BeginDisabled(!A.hasImg); if (ImGui::Button("Save PNG")) ExportPNG(); ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (A.texDirty) UploadDisplay();

    // progress bar
    if (A.finding) { ImGui::ProgressBar(A.findProg, ImVec2(-1, 3), ""); } else ImGui::Dummy(ImVec2(0, 3));

    // the picture
    ImVec2 p0 = ImGui::GetCursorScreenPos(), sz = ImGui::GetContentRegionAvail();
    if (sz.x < 10 || sz.y < 10) return;
    ImGui::InvisibleButton("##vp", sz, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p0, ImVec2(p0.x + sz.x, p0.y + sz.y), true);
    // arka plan
    if (A.bg == 0) {
        dl->AddRectFilled(p0, ImVec2(p0.x + sz.x, p0.y + sz.y), IM_COL32(31, 34, 39, 255));
        const float s = 10;
        for (float y = 0; y < sz.y; y += s) for (float x = (fmodf(y / s, 2) < 1 ? 0 : s); x < sz.x; x += 2 * s)
            dl->AddRectFilled(ImVec2(p0.x + x, p0.y + y), ImVec2(p0.x + x + s, p0.y + y + s), IM_COL32(42, 45, 51, 255));
    } else {
        ImU32 c = A.bg == 1 ? IM_COL32(0, 0, 0, 255) : A.bg == 2 ? IM_COL32(128, 128, 128, 255) : IM_COL32(255, 255, 255, 255);
        dl->AddRectFilled(p0, ImVec2(p0.x + sz.x, p0.y + sz.y), c);
    }
    bool r90 = A.rot % 2 == 1;
    float dw = (float)(r90 ? A.img.height : A.img.width), dh = (float)(r90 ? A.img.width : A.img.height);
    if (A.hasImg && A.tex.srv) {
        if (A.fitNext) {
            A.zoom = std::min(1.0f, std::min((sz.x - 20) / dw, (sz.y - 20) / dh));
            if (A.zoom <= 0) A.zoom = 1;
            A.panX = (sz.x - dw * A.zoom) / 2; A.panY = (sz.y - dh * A.zoom) / 2; A.fitNext = false;
        }
        auto zoomAt = [&](float f, float cx, float cy) {
            float nz = std::clamp(A.zoom * f, 0.05f, 64.0f);
            A.panX = cx - (cx - A.panX) * nz / A.zoom; A.panY = cy - (cy - A.panY) * nz / A.zoom; A.zoom = nz;
        };
        if (zoomIn) zoomAt(1.25f, sz.x / 2, sz.y / 2);
        if (zoomOut) zoomAt(0.8f, sz.x / 2, sz.y / 2);
        if (one) { A.zoom = 1; A.panX = (sz.x - dw) / 2; A.panY = (sz.y - dh) / 2; }
        ImVec2 m = ImGui::GetIO().MousePos;
        if (hovered && ImGui::GetIO().MouseWheel != 0) zoomAt(ImGui::GetIO().MouseWheel > 0 ? 1.15f : 1 / 1.15f, m.x - p0.x, m.y - p0.y);
        if (ImGui::IsItemActive() && (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0))) {
            A.panX += ImGui::GetIO().MouseDelta.x; A.panY += ImGui::GetIO().MouseDelta.y;
        }
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) A.fitNext = true;

        ImVec2 a(p0.x + A.panX, p0.y + A.panY), b(a.x + dw * A.zoom, a.y + dh * A.zoom);
        ImVec2 corners[4] = {a, ImVec2(b.x, a.y), b, ImVec2(a.x, b.y)};
        ImVec2 base[4] = {ImVec2(0, 0), ImVec2(1, 0), ImVec2(1, 1), ImVec2(0, 1)};
        ImVec2 uv[4];
        for (int i = 0; i < 4; i++) uv[i] = base[((i - A.rot) % 4 + 4) % 4];
        if (A.flip) { std::swap(uv[0], uv[1]); std::swap(uv[2], uv[3]); }
        // smooth when made smaller, sharp when made larger
        static ID3D11SamplerState* pointSampler = nullptr;
        if (!pointSampler) {
            D3D11_SAMPLER_DESC sd = {}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
            sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
            g_dev->CreateSamplerState(&sd, &pointSampler);
        }
        if (A.zoom >= 1.0f) dl->AddCallback([](const ImDrawList*, const ImDrawCmd*) { g_ctx->PSSetSamplers(0, 1, &pointSampler); }, nullptr);
        dl->AddImageQuad(A.tex.Ref(), corners[0], corners[1], corners[2], corners[3], uv[0], uv[1], uv[2], uv[3]);
        if (A.zoom >= 1.0f) dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
        dl->AddRect(ImVec2(a.x - 1, a.y - 1), ImVec2(b.x + 1, b.y + 1), IM_COL32(0, 0, 0, 120));

        // piksel bilgisi
        if (hovered) {
            int u = (int)floorf((m.x - a.x) / A.zoom), v = (int)floorf((m.y - a.y) / A.zoom);
            int W = (int)dw, Hh = (int)dh, w = A.img.width, h = A.img.height;
            if (u >= 0 && v >= 0 && u < W && v < Hh) {
                if (A.flip) u = W - 1 - u;
                int x, y;
                switch (A.rot) { case 1: x = v; y = h - 1 - u; break; case 2: x = w - 1 - u; y = h - 1 - v; break; case 3: x = w - 1 - v; y = u; break; default: x = u; y = v; }
                const uint8_t* px = &A.img.rgba[((size_t)y * w + x) * 4];
                char b2[96]; snprintf(b2, sizeof b2, "x %d  y %d   R %d  G %d  B %d  A %d", x, y, px[0], px[1], px[2], px[3]);
                ImVec2 ts = ImGui::CalcTextSize(b2);
                ImVec2 q(p0.x + sz.x - ts.x - 14, p0.y + sz.y - ts.y - 12);
                dl->AddRectFilled(ImVec2(q.x - 6, q.y - 4), ImVec2(q.x + ts.x + 6, q.y + ts.y + 4), IM_COL32(0, 0, 0, 190), 4);
                dl->AddText(q, IM_COL32(230, 230, 230, 255), b2);
            }
        }
    }
    if (A.finding) {
        std::string pat; { std::lock_guard<std::mutex> l(A.findMutex); pat = A.findPat; }
        char b[160]; snprintf(b, sizeof b, "Searching pattern... %%%d\n%s", (int)(A.findProg * 100), pat.c_str());
        CenterMessage(dl, p0, sz, b, IM_COL32(220, 225, 235, 255));
    } else if (!ar) {
        CenterMessage(dl, p0, sz, "LeonidaWalker\n\nUse \"Open file\" above to pick a .ttpf file (e.g. game\\data\\ttdb\\props\\ttdb_props_0_3.ttpf),\n"
            "\"Open folder\" to load every .ttpf file in a folder, or drop files onto the window.\n\n"
            "Mouse wheel: zoom  -  drag: pan  -  double-click: fit  -  up/down arrows: browse textures", IM_COL32(200, 205, 215, 255));
    } else if (A.sel < 0) CenterMessage(dl, p0, sz, "Pick a texture from the list on the left.", IM_COL32(200, 205, 215, 255));
    else if (!A.err.empty()) CenterMessage(dl, p0, sz, A.err, IM_COL32(230, 100, 107, 255));
    dl->PopClipRect();
}

// ---- grid ----
void DrawGrid() {
    Archive* ar = CurArchive();
    if (!ar) { ImGui::TextColored(C_DIM, "Open a file."); return; }
    PumpThumbResults();
    ImGui::TextColored(C_DIM, "%d textures. Visible thumbnails decode in the background; click one to open it in Preview.", (int)A.rows.size());
    ImGui::BeginChild("grid", ImVec2(0, 0));
    const float cw = 150, ch = 172, sp = 8;
    int cols = std::max(1, (int)((ImGui::GetContentRegionAvail().x + sp) / (cw + sp)));
    int nrows = ((int)A.rows.size() + cols - 1) / cols;
    ImGuiListClipper clip; clip.Begin(nrows, ch + sp);
    while (clip.Step()) for (int r = clip.DisplayStart; r < clip.DisplayEnd; r++) {
        for (int c = 0; c < cols; c++) {
            int i = r * cols + c; if (i >= (int)A.rows.size()) break;
            const Texture& t = ar->textures[A.rows[i]];
            if (c) ImGui::SameLine(0, sp);
            ImGui::PushID(t.index);
            ImVec2 p = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("cell", ImVec2(cw, ch))) { SelectTex(t.index); A.forceTab = TAB_PREVIEW; }
            bool hov = ImGui::IsItemHovered();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(p, ImVec2(p.x + cw, p.y + ch), t.index == A.sel ? IM_COL32(38, 64, 95, 255) : IM_COL32(27, 30, 36, 255), 6);
            dl->AddRect(p, ImVec2(p.x + cw, p.y + ch), hov || t.index == A.sel ? IM_COL32(78, 161, 255, 255) : IM_COL32(46, 51, 60, 255), 6);
            ImVec2 ip(p.x + 7, p.y + 7), is(cw - 14, 128);
            dl->AddRectFilled(ip, ImVec2(ip.x + is.x, ip.y + is.y), IM_COL32(36, 39, 45, 255), 4);
            RequestThumb(t.index);
            Thumb& th = A.thumbs[t.index];
            if (th.state == 1 && th.tex.srv) {
                float s = std::min(is.x / th.tex.w, is.y / th.tex.h);
                float w = th.tex.w * s, h = th.tex.h * s;
                ImVec2 q(ip.x + (is.x - w) / 2, ip.y + (is.y - h) / 2);
                dl->AddImage(th.tex.Ref(), q, ImVec2(q.x + w, q.y + h));
            } else {
                const char* m = th.state == 2 ? (th.err.size() < 24 ? th.err.c_str() : "failed") : "...";
                ImVec2 ts = ImGui::CalcTextSize(m);
                dl->AddText(ImVec2(ip.x + (is.x - ts.x) / 2, ip.y + (is.y - ts.y) / 2), th.state == 2 ? IM_COL32(230, 100, 107, 255) : IM_COL32(140, 145, 155, 255), m);
            }
            char l1[32], l2[48]; snprintf(l1, sizeof l1, "#%d", t.index); snprintf(l2, sizeof l2, "%dx%d %s", t.width, t.height, CodecName(t.guess));
            dl->AddText(ImVec2(p.x + 8, p.y + 140), IM_COL32(215, 219, 226, 255), l1);
            dl->AddText(ImVec2(p.x + 8, p.y + 155 - 2), IM_COL32(140, 145, 155, 255), l2);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}

// ---- hex ----
static void LoadHex() {
    A.hexDirty = false; A.hexData.clear(); A.hexErr.clear(); A.hexBase = 0;
    Archive* ar = CurArchive(); if (!ar || A.sel < 0) return;
    const Texture& t = ar->textures[A.sel];
    if (A.hexSrc == -2) A.hexSrc = t.chunks.empty() ? -1 : (int)t.chunks.size() - 1;
    try {
        if (A.hexSrc < 0) { A.hexData.assign(t.raw, t.raw + 16); A.hexBase = ar->etpf.offset + 16 + (uint64_t)t.index * 16; }
        else {
            const Chunk& c = ar->chunks[t.chunks[A.hexSrc]];
            if (A.hexRaw || !c.zlib) { A.hexData = ar->ReadRaw(c.offset, (size_t)std::min<uint64_t>(c.csize, 64ull << 20)); A.hexBase = c.offset; }
            else { auto d = ar->ReadChunk(t.chunks[A.hexSrc]); A.hexData = *d; }
        }
    } catch (std::exception& e) { A.hexErr = e.what(); }
}

void DrawHex() {
    Archive* ar = CurArchive();
    if (!ar || A.sel < 0) { ImGui::TextColored(C_DIM, "Pick a texture."); return; }
    const Texture& t = ar->textures[A.sel];
    if (A.hexDirty) LoadHex();
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(C_DIM, "Source"); ImGui::SameLine(); ImGui::SetNextItemWidth(300);
    auto label = [&](int s) {
        if (s < 0) return std::string("ETPF record (16 bytes)");
        const Chunk& c = ar->chunks[t.chunks[s]];
        return "Chunk " + std::to_string(s) + " @ " + Hex(c.offset) + (c.zlib ? "" : std::string("  (") + ChunkCodecName(c.flags) + ")");
    };
    if (ImGui::BeginCombo("##hs", label(A.hexSrc).c_str())) {
        for (int s = -1; s < (int)t.chunks.size(); s++) if (ImGui::Selectable(label(s).c_str(), s == A.hexSrc)) { A.hexSrc = s; A.hexDirty = true; }
        ImGui::EndCombo();
    }
    ImGui::SameLine(); if (ImGui::Checkbox("Compressed raw bytes", &A.hexRaw)) A.hexDirty = true;
    ImGui::SameLine(); ImGui::TextColored(C_DIM, "Go to"); ImGui::SameLine(); ImGui::SetNextItemWidth(100);
    if (ImGui::InputTextWithHint("##go", "0x1A00", A.hexGo, sizeof A.hexGo, ImGuiInputTextFlags_EnterReturnsTrue)) {
        unsigned long long v = strtoull(A.hexGo, nullptr, 16);
        if (v >= A.hexBase) v -= A.hexBase;
        A.hexJump = (int)(v / 16);
    }
    ImGui::SameLine(); ImGui::TextColored(C_DIM, "%s", FmtBytes(A.hexData.size()).c_str());
    if (!A.hexErr.empty()) { ImGui::TextColored(C_BAD, "%s", A.hexErr.c_str()); return; }
    ImGui::BeginChild("hex", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    PushMono();
    float lh = ImGui::GetTextLineHeightWithSpacing();
    if (A.hexJump >= 0) { ImGui::SetScrollY(A.hexJump * lh); A.hexJump = -1; }
    int lines = (int)((A.hexData.size() + 15) / 16);
    ImGuiListClipper clip; clip.Begin(lines, lh);
    while (clip.Step()) for (int L = clip.DisplayStart; L < clip.DisplayEnd; L++) {
        size_t o = (size_t)L * 16;
        char hx[64] = {}, tx[17] = {}; int p = 0;
        for (int k = 0; k < 16; k++) {
            if (o + k < A.hexData.size()) { uint8_t b = A.hexData[o + k]; p += snprintf(hx + p, sizeof hx - p, "%02X ", b); tx[k] = (b >= 32 && b < 127) ? (char)b : '.'; }
            else { p += snprintf(hx + p, sizeof hx - p, "   "); tx[k] = ' '; }
            if (k == 7) hx[p++] = ' ';
        }
        ImGui::TextColored(C_DIM, "%08llX", (unsigned long long)(A.hexBase + o)); ImGui::SameLine();
        ImGui::TextUnformatted(hx); ImGui::SameLine();
        ImGui::TextColored(ImVec4(.62f, .72f, .83f, 1), "%s", tx);
    }
    PopMono();
    ImGui::EndChild();
}

// ---- the file's structure ----
void DrawStruct() {
    Archive* ar = CurArchive();
    if (A.cur >= 0 && !A.files[A.cur]->error.empty()) { ImGui::TextColored(C_BAD, "Could not open file: %s", A.files[A.cur]->error.c_str()); return; }
    if (!ar) { ImGui::TextColored(C_DIM, "Open a file."); return; }
    ImGui::BeginChild("st", ImVec2(0, 0));
    ImGui::Text("%s", A.files[A.cur]->name.c_str()); ImGui::SameLine(); ImGui::TextColored(C_DIM, "%s", FmtBytes(ar->fileSize).c_str());
    // bar of what lies where
    uint64_t tblEnd = 0x18 + (uint64_t)ar->header.count * 8, eEnd = ar->etpf.offset + ar->etpf.size, dStart = UINT64_MAX;
    for (auto& c : ar->chunks) dStart = std::min(dStart, c.offset);
    struct Seg { const char* n; uint64_t a, b; ImU32 c; } segs[3] = {
        {"Header + directory", 0, tblEnd, IM_COL32(91, 75, 138, 255)}, {"ETPF", ar->etpf.offset, eEnd, IM_COL32(47, 122, 90, 255)}, {"Data chunks", dStart, ar->fileSize, IM_COL32(47, 95, 149, 255)}};
    ImVec2 p = ImGui::GetCursorScreenPos(); float W = ImGui::GetContentRegionAvail().x, H = 30, x = p.x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (auto& s : segs) {
        float w = std::max(4.0f, (float)((double)(s.b - s.a) / ar->fileSize * W));
        if (&s == &segs[2]) w = p.x + W - x;
        dl->AddRectFilled(ImVec2(x, p.y), ImVec2(x + w, p.y + H), s.c);
        if (w > 120) dl->AddText(ImVec2(x + 8, p.y + 7), IM_COL32_WHITE, s.n);
        x += w;
    }
    ImGui::Dummy(ImVec2(W, H + 4));
    for (auto& s : segs) { ImGui::ColorButton(s.n, ImGui::ColorConvertU32ToFloat4(s.c), ImGuiColorEditFlags_NoTooltip, ImVec2(10, 10)); ImGui::SameLine(); ImGui::TextColored(C_DIM, "%s (%s, %s)", s.n, Hex(s.a).c_str(), FmtBytes(s.b - s.a).c_str()); ImGui::SameLine(0, 16); }
    ImGui::NewLine();

    auto table = [](const char* id) { return ImGui::BeginTable(id, 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit); };
    SectionTitle("RDS5 HEADER");
    if (table("h")) {
        ImGui::TableSetupColumn("k", 0, 170); ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
        KV("Signature", "\"RDS5\""); KV("Directory entries", "%u  (last entry zero = end)", ar->header.count);
        KV("Virtual size", "%s  (+0x08 low 32 bits, +0x0C high 24 bits)", FmtBytes(ar->header.unk08 | ((uint64_t)(ar->header.unk0C & 0xFFFFFF) << 32)).c_str());
        KV("ETPF offset", "%s  (value at +0x10 x 256)", Hex(ar->etpf.offset).c_str());
        ImGui::EndTable();
    }
    SectionTitle("DIRECTORY ENTRY (64 BIT)");
    if (table("d")) {
        ImGui::TableSetupColumn("k", 0, 170); ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
        KV("Bit 0-25", "File offset / 256"); KV("Bit 26-29", "Codec (24-29 & 0x3C): 0x00 raw, 0x20 zlib, 0x04-0x1C BCPack (BC1..BC7)");
        KV("Bit 30-51", "Virtual address of the unpacked data (4 KB pages)"); KV("Bit 52-63", "Trailing zero padding (bytes)");
        KV("Length", "Each entry runs up to the next; the last entry marks the end");
        ImGui::EndTable();
    }
    SectionTitle("ETPF BLOCK");
    if (table("e")) {
        ImGui::TableSetupColumn("k", 0, 170); ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
        KV("Texture count", "%u", ar->etpf.count); KV("+0x04", "%u  (unknown)", ar->etpf.unk04); KV("Block size", "%s", FmtBytes(ar->etpf.size).c_str());
        KV("Hash section", "%u x 8 bytes  (the first %u map to the textures in order; likely name hashes)", ar->etpf.hashCount, ar->etpf.count);
        KV("Texture record", "A: width-1 (14 bits), height-1 (14 bits), tail mip count (4 bits)  |  B: non-tail mips (3 bits), DXGI format (7 bits), array size-1 (11 bits), dimension (2 bits), tile mode (4 bits)  |  P: virtual page (21 bits)  |  Q: unknown");
        ImGui::EndTable();
    }
    SectionTitle("CHUNKS");
    if (table("p")) {
        ImGui::TableSetupColumn("k", 0, 170); ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
        KV("Total", "%d", (int)ar->chunks.size()); KV("zlib", "%d", ar->stats.zlib); KV(HaveBCPack() ? "BCPack" : "BCPack (cannot decode)", "%d", ar->stats.other); KV("Not linked to a texture", "%d", ar->stats.orphan);
        ImGui::EndTable();
    }
    SectionTitle("FORMAT CODES");
    std::map<std::pair<int, int>, int> cnt;
    for (auto& t : ar->textures) cnt[{t.fmt, (int)t.guess}]++;
    std::vector<std::pair<int, std::pair<int, int>>> v; for (auto& [k, n] : cnt) v.push_back({n, k});
    std::sort(v.rbegin(), v.rend());
    if (ImGui::BeginTable("f", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Code", 0, 80); ImGui::TableSetupColumn("Guess", 0, 80); ImGui::TableSetupColumn("Count", 0, 80); ImGui::TableHeadersRow();
        for (auto& [n, k] : v) { ImGui::TableNextRow(); ImGui::TableNextColumn(); Mono("%s", Hex(k.first, 3).c_str()); ImGui::TableNextColumn(); ImGui::TextUnformatted(CodecName((Codec)k.second)); ImGui::TableNextColumn(); ImGui::Text("%d", n); }
        ImGui::EndTable();
    }
    ImGui::EndChild();
}

// ---- the panel on the right ----
void DrawRight() {
    Archive* ar = CurArchive();
    if (!ar || A.sel < 0) { SectionTitle("TEXTURE INFO"); ImGui::TextColored(C_DIM, "Pick a texture from the list."); return; }
    const Texture& t = ar->textures[A.sel];
    char title[48]; snprintf(title, sizeof title, "TEXTURE #%d", t.index);
    SectionTitle(title);
    if (ImGui::BeginTable("info", 2, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("k", 0, 112); ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
        KV("Size", "%d x %d", t.width, t.height);
        KV("Format code", "%s", Hex(t.fmt, 3).c_str());
        KV("DXGI format", "%s  (%d)", DxgiName(t.dxgi), t.dxgi);
        ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextColored(C_DIM, "Type"); ImGui::TableNextColumn();
        ImGui::Text("%s ", CodecName(t.guess)); ImGui::SameLine(0, 0);
        if (t.supported) ImGui::TextColored(C_OK, "(decodable)"); else ImGui::TextColored(C_BAD, CodecSupported(t.guess) ? "(some chunks BCPack)" : "(no decoder)");
        if (A.hasImg) {
            KV("Used", "%s, %d bytes/block", CodecName(A.img.codec), A.img.bb);
            KV("Swizzle", "%s", A.img.pattern.empty() ? "linear" : A.img.pattern.c_str());
        }
        KV("Tile mode", "%d  (%s)", t.bTop, t.bTop == 0 ? "64 KB tiles" : t.bTop <= 3 ? "4 KB tiles" : "cube/other");
        KV("Mip count", "%d  (%d non-tail + %d)", t.mipCount, t.nonTail, t.aTop);
        if (t.arraySize > 1) KV("Array size", "%d", t.arraySize);
        KV("Hash", "%s", Hex(t.hash, 16).c_str());
        KV("Virtual page", "%s  (x 4 KB)", Hex(t.vpage).c_str());
        ImGui::EndTable();
    }
    SectionTitle("RAW ETPF RECORD (16 BYTES)");
    const ImVec4 fc[4] = {ImVec4(.75f, .62f, 1, 1), ImVec4(.45f, .85f, .62f, 1), ImVec4(.45f, .7f, 1, 1), ImVec4(1, .72f, .4f, 1)};
    PushMono();
    for (int i = 0; i < 16; i++) { if (i % 8) ImGui::SameLine(0, 5); ImGui::TextColored(fc[i / 4], "%02X", t.raw[i]); }
    PopMono();
    ImGui::TextColored(fc[0], "A"); ImGui::SameLine(); ImGui::TextColored(C_DIM, "dimensions"); ImGui::SameLine(0, 12);
    ImGui::TextColored(fc[1], "B"); ImGui::SameLine(); ImGui::TextColored(C_DIM, "format+tiling");
    ImGui::TextColored(fc[2], "P"); ImGui::SameLine(); ImGui::TextColored(C_DIM, "virtual page"); ImGui::SameLine(0, 12);
    ImGui::TextColored(fc[3], "Q"); ImGui::SameLine(); ImGui::TextColored(C_DIM, "unknown");

    char pt[48]; snprintf(pt, sizeof pt, "CHUNKS (%d)", (int)t.chunks.size());
    SectionTitle(pt);
    if (ImGui::BeginTable("ch", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("#"); ImGui::TableSetupColumn("Offset"); ImGui::TableSetupColumn("Packed"); ImGui::TableSetupColumn("Unpacked"); ImGui::TableSetupColumn("Codec");
        ImGui::TableHeadersRow();
        int used = A.hasImg && A.img.level < (int)A.img.mips.size() ? A.img.mips[A.img.level].chunk : -2;
        for (int i = 0; i < (int)t.chunks.size(); i++) {
            const Chunk& c = ar->chunks[t.chunks[i]];
            ImGui::TableNextRow(); ImGui::TableNextColumn();
            char id[24]; snprintf(id, sizeof id, "%d%s##c%d", i, t.chunks[i] == used ? " <" : "", i);
            if (ImGui::Selectable(id, false, ImGuiSelectableFlags_SpanAllColumns)) { A.hexSrc = i; A.hexDirty = true; A.forceTab = TAB_HEX; }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open in Hex");
            ImGui::TableNextColumn(); Mono("%s", Hex(c.offset).c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(FmtBytes(c.csize).c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(c.usize >= 0 ? FmtBytes(c.usize).c_str() : "-");
            ImGui::TableNextColumn(); if (c.zlib) ImGui::TextUnformatted(ChunkCodecName(c.flags)); else ImGui::TextColored(C_BAD, "%s", ChunkCodecName(c.flags));
        }
        ImGui::EndTable();
    }
    ImGui::PushTextWrapPos(0); ImGui::TextColored(C_DIM, "In virtual address order: first the tail tile shared by the small mips, then the other mips from small to large. The largest mip is last."); ImGui::PopTextWrapPos();
    if (!A.img.mips.empty()) {
        SectionTitle("MIP LEVELS");
        if (ImGui::BeginTable("mp", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
            ImGui::TableSetupColumn("Lv"); ImGui::TableSetupColumn("Size"); ImGui::TableSetupColumn("Bytes"); ImGui::TableSetupColumn("Location");
            ImGui::TableHeadersRow();
            for (auto& m : A.img.mips) {
                ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::Text("%d", m.level);
                ImGui::TableNextColumn(); ImGui::Text("%dx%d", m.w, m.h);
                ImGui::TableNextColumn(); ImGui::TextUnformatted(FmtBytes(m.bytes).c_str());
                ImGui::TableNextColumn();
                int ci = -1; for (int k = 0; k < (int)t.chunks.size(); k++) if (t.chunks[k] == m.chunk) ci = k;
                if (m.chunk < 0) ImGui::TextColored(C_DIM, "-");
                else if (m.packed) ImGui::Text("chunk %d, tail (%d,%d)", ci, m.ox, m.oy);
                else ImGui::Text("chunk %d", ci);
            }
            ImGui::EndTable();
        }
    }
}
} // namespace textures
