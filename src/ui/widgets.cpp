// Small things every panel uses
#include "app_state.h"

namespace app {
void PushMono() { if (MonoFont()) ImGui::PushFont(MonoFont(), ImGui::GetStyle().FontSizeBase - 2.5f); }
void PopMono() { if (MonoFont()) ImGui::PopFont(); }
void SectionTitle(const char* s) { ImGui::PushStyleColor(ImGuiCol_Text, C_DIM); ImGui::SeparatorText(s); ImGui::PopStyleColor(); }
void KV(const char* k, const char* fmt, ...) {
    ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextColored(C_DIM, "%s", k); ImGui::TableNextColumn();
    va_list a; va_start(a, fmt); ImGui::TextWrappedV(fmt, a); va_end(a);
}
void CenterMessage(ImDrawList* dl, ImVec2 p0, ImVec2 sz, const std::string& msg, ImU32 col) {
    float wrap = std::min(600.0f, sz.x - 40);
    ImVec2 ts = ImGui::CalcTextSize(msg.c_str(), nullptr, false, wrap);
    ImVec2 c(p0.x + (sz.x - ts.x) / 2, p0.y + (sz.y - ts.y) / 2);
    dl->AddRectFilled(ImVec2(c.x - 16, c.y - 12), ImVec2(c.x + ts.x + 16, c.y + ts.y + 12), IM_COL32(0, 0, 0, 170), 8);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), c, col, msg.c_str(), nullptr, wrap);
}

std::string Lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
} // namespace app
