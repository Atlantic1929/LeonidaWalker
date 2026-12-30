// Settings: kept in rpf9_settings.ini, their window, what a first start needs
#include "app_state.h"

namespace app {
// ------------------------------------------------------------------ settings
std::wstring EnvW(const wchar_t* k) { wchar_t b[2048]; DWORD n = GetEnvironmentVariableW(k, b, 2048); return n && n < 2048 ? std::wstring(b, n) : L""; }
static std::wstring FirstExisting(std::initializer_list<fs::path> c) { for (auto& p : c) { std::error_code ec; if (fs::exists(p, ec)) return fs::weakly_canonical(p, ec).wstring(); } return L""; }
void LoadSettings() {
    auto& b = S.cfg.b;
    fs::path exe = S.exeDir, up = exe.parent_path();
    S.cfg.file = (exe / L"rpf9_settings.ini").wstring();
    // defaults: environment variables, then the folders beside the program
    b.lists = EnvW(L"OPENVI_DIR"); if (!b.lists.empty()) b.lists = (fs::path(b.lists) / L"data").wstring(); else b.lists = FirstExisting({exe / L"data", exe / L"names", up / L"names", exe / L"OpenVI" / L"data", up / L"OpenVI" / L"data"});
    b.game = EnvW(L"RPF9_GAME");
    b.exe = EnvW(L"RPF9_EXE");
    b.keybank = EnvW(L"RPF9_KEYBANK"); if (b.keybank.empty()) b.keybank = FirstExisting({up / L"openvi_keys" / L"keybank", exe / L"openvi_keys" / L"keybank"});
    b.cryptCfg = EnvW(L"RPF9_CRYPT_CFG"); if (b.cryptCfg.empty()) b.cryptCfg = FirstExisting({up / L"openvi_keys" / L"crypt.cfg", exe / L"openvi_keys" / L"crypt.cfg"});
    std::ifstream f{fs::path(S.cfg.file)};
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('='); if (eq == std::string::npos || line[0] == '#') continue;
        std::string k = line.substr(0, eq); std::wstring v = Wide(line.substr(eq + 1));
        if (k == "names") b.lists = v; else if (k == "openvi") b.lists = (fs::path(v) / L"data").wstring();          // (openvi: files of older versions)
        else if (k == "game") b.game = v; else if (k == "exe") b.exe = v; else if (k == "keybank") b.keybank = v; else if (k == "crypt_cfg") b.cryptCfg = v;
        else if (k == "screen") S.cfg.screen = std::clamp(_wtoi(v.c_str()), 0, 16);
        else if (k == "load_threads") S.cfg.loadThreads = std::clamp(_wtoi(v.c_str()), 0, 64);
    }
    std::error_code ec; if (!fs::exists(fs::path(b.lists) / L"rpf9_names.tsv", ec) && fs::exists(exe / L"data" / L"rpf9_names.tsv", ec)) b.lists = (exe / L"data").wstring();       // (the program was moved)
    if (b.exe.empty() && !b.game.empty()) b.exe = (fs::path(b.game) / L"game_scarlett_master.exe").wstring();
}

void SaveSettings() {
    auto& b = S.cfg.b;
    std::ofstream f{fs::path(S.cfg.file)};
    f << "# LeonidaWalker - settings\n";
    f << "names=" << Utf8(b.lists) << "\ngame=" << Utf8(b.game)
      << "\nexe=" << Utf8(b.exe) << "\nkeybank=" << Utf8(b.keybank) << "\ncrypt_cfg=" << Utf8(b.cryptCfg) << "\n";
    if (S.cfg.screen > 0) f << "screen=" << S.cfg.screen << "\n";
    if (S.cfg.loadThreads > 0) f << "load_threads=" << S.cfg.loadThreads << "\n";
}

static void CopyField(char* dst, const std::wstring& v) { strncpy_s(dst, 512, Utf8(v).c_str(), _TRUNCATE); }
// What a first start needs, and which of it is there
struct SetupState { std::string key; double when = -1; bool game = false, names = false; int archives = 0; std::vector<std::string> missing; } g_setup;
static void LookAtSetup() {
    const std::string key = std::string(S.sGame) + "|" + S.sLists; SetupState& s = g_setup;
    if (s.key == key && s.when >= 0 && ImGui::GetTime() - s.when < 2) return;
    s = SetupState(); s.key = key; s.when = ImGui::GetTime(); std::error_code ec;
    s.names = S.sLists[0] && fs::is_regular_file(fs::path(Wide(S.sLists)) / L"rpf9_names.tsv", ec);
    s.game = S.sGame[0] && fs::is_regular_file(fs::path(Wide(S.sGame)) / L"common.rpf", ec); if (!s.game) return;
    for (auto& [name, path] : ArchivesIn(Wide(S.sGame))) { s.archives++; if (!TableThere(name, path)) s.missing.push_back(name); }
}

void DrawSettings() {
    if (S.settingsOpen) {
        auto& b = S.cfg.b;
        CopyField(S.sLists, b.lists); CopyField(S.sGame, b.game.empty() ? b.game : Nearby(b.game, L"common.rpf", {L"game", L"Content"}));
        CopyField(S.sExe, b.exe); CopyField(S.sKeybank, b.keybank); CopyField(S.sCrypt, b.cryptCfg);
        g_setup.when = -1; ImGui::OpenPopup("Set up"); S.settingsOpen = false;
    }
    ImGui::SetNextWindowSize(ImVec2(860, 0), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("Set up", nullptr)) return;
    LookAtSetup(); const SetupState& s = g_setup; const bool crypt = crypt::Ready(), tables = s.game && (crypt || s.missing.empty()); std::wstring pick;
    auto text = [](const ImVec4& c, const std::string& t) { ImGui::PushTextWrapPos(0); ImGui::TextColored(c, "%s", t.c_str()); ImGui::PopTextWrapPos(); };
    auto field = [&](const char* label, char* buf, const wchar_t* title) {
        ImGui::PushID(label); const float w = ImGui::CalcTextSize("Browse...").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetStyle().ItemSpacing.x; bool chosen = false;
        ImGui::SetNextItemWidth(title ? -w : -1); ImGui::InputText("##", buf, 512);
        if (title) { ImGui::SameLine(); if (ImGui::Button("Browse...")) { pick = PickFolderDialog(title); chosen = !pick.empty(); } }
        ImGui::PopID(); return chosen;
    };
    text(C_DIM, "The map and the models are read from your own copy of the game: show where it is, the rest happens by itself. Texture packs (.ttpf) open without it: \"TTPF textures\", top right.");

    ImGui::Spacing(); ImGui::SeparatorText("The game's folder");
    if (field("game", S.sGame, L"Choose the game's folder")) CopyField(S.sGame, Nearby(pick, L"common.rpf", {L"game", L"Content"}));
    text(s.game ? C_OK : C_BAD, s.game ? "OK: " + std::to_string(s.archives) + " archives. The first start takes about a minute and some 6 GB on the disk of your user folder." : S.sGame[0] ? "common.rpf is not in this folder." : "Choose the folder that holds common.rpf and the other .rpf archives of your own copy of the game.");

    static bool askNames = false; if (ImGui::IsWindowAppearing()) askNames = !s.names;       // they come with the program
    if (askNames) {
    ImGui::Spacing(); ImGui::SeparatorText("The lists of names, from OpenVI");
    if (field("names", S.sLists, L"Choose OpenVI's folder")) CopyField(S.sLists, Nearby(pick, L"rpf9_names.tsv", {L"data", L"OpenVI\\data"}));
    text(s.names ? C_OK : C_BAD, s.names ? "OK" : "rpf9_names.tsv is not here. Download OpenVI (Code > Download ZIP), unpack it and choose its folder.");
    if (!s.names && ImGui::Button("Open OpenVI's page")) ShellExecuteW(g_hwnd, L"open", L"https://github.com/PhialsBasement/OpenVI", nullptr, nullptr, SW_SHOWNORMAL);
    }

    if (s.game && !crypt && !s.missing.empty()) {
        ImGui::Spacing(); ImGui::SeparatorText("Another version of the game");
        text(C_BAD, std::to_string(s.missing.size()) + " of " + std::to_string(s.archives) + " archives are of another version than the program knows. Look for a newer LeonidaWalker first.");
        text(C_DIM, "Or have OpenVI make their tables of contents, which are encrypted; this program does not decrypt. Set OpenVI up as its README says, then run this in PowerShell. This window sees by itself when they are there.");
        static std::string cmd; const fs::path here = fs::path(S.exeDir), script = fs::exists(here / L"make_tables.py") ? here / L"make_tables.py" : here / L"tools" / L"make_tables.py";
        cmd = "python \"" + Utf8(script.wstring()) + "\" \"" + (s.names ? Utf8(fs::path(Wide(S.sLists)).parent_path().wstring()) : "<OpenVI's folder>") + "\" \"" + S.sGame + "\"";
        ImGui::PushID("cmd"); const float w = ImGui::CalcTextSize("Copy").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetStyle().ItemSpacing.x; ImGui::SetNextItemWidth(-w);
        ImGui::InputText("##", cmd.data(), cmd.size() + 1, ImGuiInputTextFlags_ReadOnly); ImGui::SameLine(); if (ImGui::Button("Copy")) ImGui::SetClipboardText(cmd.c_str()); ImGui::PopID();
    }
    if (crypt) {
        ImGui::Spacing(); ImGui::SeparatorText("Encrypted files");
        text(C_DIM, "Opened with the game's own program file and your key files. OpenVI's README says how those are recovered (find_keybank, cryptfind, rpf9_roles).");
        ImGui::TextColored(C_DIM, "Game executable (RPF9_EXE)"); field("exe", S.sExe, nullptr);
        ImGui::TextColored(C_DIM, "Key packages (RPF9_KEYBANK)"); field("keys", S.sKeybank, nullptr);
        ImGui::TextColored(C_DIM, "Crypt config (RPF9_CRYPT_CFG)"); field("cfg", S.sCrypt, nullptr);
    }
    ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
    ImGui::BeginDisabled(!tables || !s.names);
    if (ImGui::Button("Save and start")) {
        auto& b = S.cfg.b;
        if (b.game != Wide(S.sGame) && b.exe == Wide(S.sExe)) CopyField(S.sExe, (fs::path(Wide(S.sGame)) / L"game_scarlett_master.exe").wstring());
        b.lists = Wide(S.sLists); b.game = Wide(S.sGame);
        b.exe = Wide(S.sExe); b.keybank = Wide(S.sKeybank); b.cryptCfg = Wide(S.sCrypt);
        SaveSettings(); StartFiles(); S.worldAuto = S.worldAuto || S.inWorld; ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine(); if (ImGui::Button("Save and close")) { S.cfg.b.lists = Wide(S.sLists); S.cfg.b.game = Wide(S.sGame); S.cfg.b.exe = Wide(S.sExe); S.cfg.b.keybank = Wide(S.sKeybank); S.cfg.b.cryptCfg = Wide(S.sCrypt); SaveSettings(); ImGui::CloseCurrentPopup(); }
    ImGui::SameLine(); if (ImGui::Button("Cancel")) { if (!fs::exists(S.cfg.file)) SaveSettings(); ImGui::CloseCurrentPopup(); }      // (not asked again)
    ImGui::SameLine(); ImGui::TextColored(C_DIM, "kept in rpf9_settings.ini beside the program");
    ImGui::EndPopup();
}
} // namespace app
