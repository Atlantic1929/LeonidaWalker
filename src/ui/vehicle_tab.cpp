// Vehicles: one vehicle put together from its parts, with its looks, its paint and what can be bolted on
#include <atomic>
#include <set>

#include "app_state.h"
#include "garage_data.h"
#include "garage_glb.h"

namespace app {
namespace {
struct Piece { garage::Item item; std::vector<WorldPart> parts; };                    // as the files have it, before it is put in its place
struct Ready { int gen = 0; garage::Built built; std::vector<std::shared_ptr<Piece>> pieces; std::string error; };
struct Garage {
    WorldView view; bool init = false;
    std::future<std::shared_ptr<garage::Library>> loading; std::shared_ptr<garage::Library> lib; std::atomic<int> steps[2] = {}; std::string error; bool failed = false;
    char find[64] = ""; int chosen = -1, preset = -1; std::vector<uint32_t> parts;      // place in lib->vehicles, which of its looks, names of its parts
    std::future<Ready> reading; bool again = false, frame = true; int gen = 0;
    std::map<std::string, std::shared_ptr<Piece>> kept;
    garage::Built built; std::vector<WorldPart> whole; std::vector<std::pair<int, std::string>> from;      // each part's place among the built items and its shader
    std::vector<float> materials; bool ownPaint = false, ownDirt = false; int worn = -1; bool turning = false, rotors = false;      // rotors: it has some; -1: as the look has it
    garage::Dirt dirt; bool askDirt = false; float paint[3] = {0.5f, 0.5f, 0.5f}, main[3] = {};
    float lo[3] = {}, hi[3] = {}; size_t verts = 0, tris = 0; std::string said;
    std::string askName; int askPreset = 0; float cam[6] = {145, -12, 0}; bool camSet = false; std::wstring askSave; std::set<std::string> askParts;
    std::vector<uint64_t> adverts; float change[2] = {3, 5}; size_t shown = 0; double turnAt = 0;      // what a taxi's screen shows, one after the other
    std::set<std::string> lit;                                                           // kinds of lamps that burn; "all"
} G;

std::string Title(const std::string& n) { std::string o = n; if (!o.empty()) o[0] = (char)toupper((unsigned char)o[0]); for (size_t i = 1; i < o.size(); i++) if (o[i] == '_') { o[i] = ' '; if (i + 1 < o.size()) o[i + 1] = (char)toupper((unsigned char)o[i + 1]); } return o; }
const garage::Vehicle* Now() { return G.lib && G.chosen >= 0 ? &G.lib->vehicles[G.chosen] : nullptr; }

// what a part is called: its first model, else its number
std::string PartName(uint32_t name) {
    auto p = G.lib->parts.find(name); if (p == G.lib->parts.end()) return "?";
    for (uint32_t c : p->second.components) if (auto k = G.lib->components.find(c); k != G.lib->components.end()) if (auto m = G.lib->models.find(k->second.model); m != G.lib->models.end()) { const std::string n = m->second.substr(m->second.rfind('/') + 1); if (n[0] != '#') return n; }
    char b[16]; snprintf(b, sizeof b, "#%08x", name); return b;
}

void Place(WorldPart& p, const float* m) {
    for (size_t v = 0; v + 2 < p.pos.size(); v += 3) {
        float a[3], b[3]; memcpy(a, &p.pos[v], 12); memcpy(b, &p.nrm[v], 12);
        for (int r = 0; r < 3; r++) { p.pos[v + r] = m[r * 4] * a[0] + m[r * 4 + 1] * a[1] + m[r * 4 + 2] * a[2] + m[r * 4 + 3]; p.nrm[v + r] = m[r * 4] * b[0] + m[r * 4 + 1] * b[1] + m[r * 4 + 2] * b[2]; }
    }
    for (auto* t : {&p.tangents, &p.first}) for (size_t v = 0; v + 3 < t->size(); v += 4) {
        float a[3]; for (int k = 0; k < 3; k++) a[k] = (*t)[v + k]; for (int r = 0; r < 3; r++) (*t)[v + r] = (int8_t)std::clamp(lrintf(m[r * 4] * a[0] + m[r * 4 + 1] * a[1] + m[r * 4 + 2] * a[2]), -127l, 127l);
    }
    if (m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) + m[2] * (m[4] * m[9] - m[5] * m[8]) < 0) {      // mirrored: the triangles turn round
        for (size_t i = 0; i + 2 < p.idx.size(); i += 3) std::swap(p.idx[i + 1], p.idx[i + 2]);
        for (auto* t : {&p.tangents, &p.first}) for (size_t v = 3; v < t->size(); v += 4) (*t)[v] = (int8_t)std::clamp(-(int)(*t)[v], -127, 127);
    }
}
std::string KeyOf(const garage::Item& i) { std::string k = i.path; for (uint16_t b : i.without) k += "," + std::to_string(b); k += i.sign; if (i.turning) k += "~"; if (i.radius > 0) { char b[60]; snprintf(b, sizeof b, "|%.4f|%.4f|%.4f|%.4f", i.rim, i.radius, i.across, i.wider); k += b; } return k; }

Ready Read(int gen, std::shared_ptr<NativeMeshes> meshes, std::shared_ptr<garage::Library> lib, int vehicle, std::vector<uint32_t> parts, bool turning, std::map<std::string, std::shared_ptr<Piece>> kept) {
    Ready r; r.gen = gen;
    try {
        r.built = garage::Assemble(*meshes, *lib, lib->vehicles[vehicle], parts); for (auto& i : r.built.items) i.turning = turning; std::vector<std::string> todo; std::map<std::string, const garage::Item*> of;
        for (auto& i : r.built.items) { const std::string k = KeyOf(i); if (!kept.count(k) && of.emplace(k, &i).second) todo.push_back(k); }
        std::vector<std::shared_ptr<Piece>> got(todo.size()); std::vector<std::string> bad(todo.size()); std::atomic<size_t> next{0}; std::vector<std::thread> t;
        for (size_t w = 0; w < std::min<size_t>(todo.size(), LoadThreads()); w++) t.emplace_back([&] { for (size_t i; (i = next++) < todo.size();) try {
            auto p = std::make_shared<Piece>(); p->item = *of[todo[i]]; NativeMeshes::Want want; want.path = p->item.path; want.detail = want.vehicle = true; want.without = p->item.without; want.sign = p->item.sign; want.turning = p->item.turning; want.wheel[0] = p->item.rim; want.wheel[1] = p->item.radius; want.wheel[2] = p->item.across; want.wheel[3] = p->item.wider;
            Reply m = meshes->Mesh(want); p->parts = ParseParts(m); got[i] = std::move(p);
        } catch (std::exception& e) { bad[i] = e.what(); } });
        for (auto& x : t) x.join();
        for (size_t i = 0; i < todo.size(); i++) { if (got[i]) kept[todo[i]] = got[i]; else r.built.notes.push_back(of[todo[i]]->path.substr(of[todo[i]]->path.rfind('/') + 1) + ": " + bad[i]); }
        for (auto& i : r.built.items) { auto k = kept.find(KeyOf(i)); r.pieces.push_back(k == kept.end() ? nullptr : k->second); }
    } catch (std::exception& e) { r.error = e.what(); }
    return r;
}

void Colour() {             // the materials anew, the shapes as they are
    const garage::Vehicle* v = Now(); if (!v) return;
    garage::Worn worn; const bool liveried = garage::Liveries(*G.lib, G.parts, worn);
    G.materials = garage::Materials(*G.lib, *v, G.parts, G.ownPaint ? G.paint : nullptr, G.main, liveried ? &worn : nullptr, (G.ownDirt || (G.dirt = {}, garage::DirtOf(*G.lib, G.parts, G.dirt))) ? &G.dirt : nullptr, G.worn); if (!G.ownPaint) memcpy(G.paint, G.main, 12); if (G.whole.empty() || G.view.models().empty()) return;
    const auto tints = garage::Tints(*G.lib, G.parts); std::vector<WorldPart> parts = G.whole;
    for (auto& p : parts) { if (p.plain && p.vehicleMaps[0] || p.flow == 5 && p.dirt[0]) p.vehicle = G.materials; if (p.flow == 5) for (int z = 0; z < 15; z++) p.terrain[32 + 2 * z] = float(tints[z] & 0xFFFFFF), p.terrain[33 + 2 * z] = float(tints[z] >> 24); }
    std::vector<char> hidden; for (auto& s : G.view.models()[0].subs) hidden.push_back(s.hidden);
    G.view.OnMesh(0, std::move(parts), 0); auto& subs = G.view.models()[0].subs; if (subs.size() == hidden.size()) for (size_t i = 0; i < subs.size(); i++) subs[i].hidden = hidden[i] != 0;
}
void Burn() {              // the lamps that are on
    std::vector<Lamp> l; std::vector<float> cuts; auto& beams = G.view.beams; beams.clear();
    for (auto& s : G.built.lamps) if (s.beam && std::find(beams.begin(), beams.end(), s.beam) == beams.end()) beams.push_back(s.beam);
    for (auto& s : G.built.lamps) if (G.lit.count(s.kind) || G.lit.count("all")) {
        Lamp a = s.lamp; a.planes = uint32_t(cuts.size() / 5) << 4 | uint32_t(s.cuts.size() / 5); cuts.insert(cuts.end(), s.cuts.begin(), s.cuts.end()); if (!(a.hours & Lamps::kDisc)) a.picture = 0;
        a.hours &= ~Lamps::kBeam; if (s.beam) { a.hours |= Lamps::kBeam; a.picture = (a.picture & 0xFFFFFFFF) | uint64_t(std::find(beams.begin(), beams.end(), s.beam) - beams.begin()) << 32; }
        l.push_back(a);
    }
    std::vector<uint8_t> b(l.size() * sizeof(Lamp) + cuts.size() * 4); if (!l.empty()) memcpy(b.data(), l.data(), l.size() * sizeof(Lamp)); if (!cuts.empty()) memcpy(b.data() + l.size() * sizeof(Lamp), cuts.data(), cuts.size() * 4);
    G.view.lamps.Set(b.data(), b.size(), l.size(), cuts.size() / 5);
}
void Fit() { G.view.Frame(G.lo, G.hi, G.view.yaw * 57.29578f, G.view.pitch * 57.29578f); }

void Take(Ready&& r) {
    if (!r.error.empty()) { G.error = r.error; G.view.Clear(); G.whole.clear(); return; }
    G.error.clear(); G.built = std::move(r.built); G.rotors = false; for (auto& b : G.built.bones) { std::string n = b.name; for (char& c : n) c = (char)tolower(c); G.rotors |= n.find("_fast") != std::string::npos; } G.whole.clear(); G.from.clear(); G.kept.clear(); G.verts = G.tris = 0;
    for (int a = 0; a < 3; a++) G.lo[a] = 1e30f, G.hi[a] = -1e30f;
    std::array<uint64_t, 3> tyres[2][2] = {}; if (G.lib) garage::TyrePictures(*G.lib, G.parts, tyres);
    G.adverts.clear(); G.shown = 0; if (G.lib) G.adverts = garage::Adverts(*G.lib, G.parts, G.change); G.turnAt = ImGui::GetTime() + (G.change[0] + G.change[1]) / 2;
    for (size_t i = 0; i < r.pieces.size(); i++) if (r.pieces[i]) {
        G.kept[KeyOf(G.built.items[i])] = r.pieces[i];
        for (auto& q : r.pieces[i]->parts) if (!q.pos.empty() && !q.idx.empty()) {
            WorldPart p = q; const garage::Item& item = G.built.items[i]; Place(p, item.m);
            if (p.tyre) if (const auto& t = tyres[item.rear][p.tyre - 1]; t[0]) { p.vehicleMaps[0] = t[0]; if (t[1]) p.vehicleMaps[1] = t[1]; if (t[2]) p.normals[0] = t[2]; }
            if (p.advert && !G.adverts.empty()) p.diffuse = p.glowMap = G.adverts[0];
            for (uint32_t v : p.idx) for (int k = 0; k < 3; k++) G.lo[k] = std::min(G.lo[k], p.pos[v * 3 + k]), G.hi[k] = std::max(G.hi[k], p.pos[v * 3 + k]);
            G.verts += p.pos.size() / 3; G.tris += p.idx.size() / 3; G.from.push_back({(int)i, item.path.substr(item.path.rfind('/') + 1)}); G.whole.push_back(std::move(p));
        }
    }
    if (G.whole.empty()) { G.error = "No geometry in this vehicle."; G.view.Clear(); return; }
    std::vector<WorldEntity> ents(1); std::vector<WorldEntitySrc> src(1); std::vector<WorldModel> models(1);
    WorldEntity& e = ents[0]; e = WorldEntity{}; e.lodDist = 1e9f; e.childLod = 0; e.model = 0; e.parent = -1; e.children = 0; e.lodLevel = 0;
    WorldEntitySrc& q = src[0]; q = WorldEntitySrc{}; q.rot[3] = 1; q.sxy = q.sz = 1; memcpy(q.bmin, G.lo, 12); memcpy(q.bmax, G.hi, 12);
    models[0].path = G.built.items[0].path; models[0].name = Now() ? Now()->name : ""; models[0].drawable = -1;
    const float yaw = G.view.yaw, pitch = G.view.pitch, far_ = G.view.orbitDist; float at[3]; memcpy(at, G.view.target, 12);
    G.view.SetWorld(std::move(ents), std::move(src), std::move(models), G.lo, G.hi); G.view.yaw = yaw; G.view.pitch = pitch; G.view.orbitDist = far_; memcpy(G.view.target, at, 12);
    if (garage::Worn worn; garage::Liveries(*G.lib, G.parts, worn)) for (auto& p : G.whole) if (p.plain && p.vehicleMaps[0] && !p.faint) garage::Wear(p, worn);
    const size_t bare = G.whole.size(); const auto plate = garage::NumberPlate(*G.lib, G.parts); for (size_t i = 0; i < bare; i++) { WorldPart p; if (G.whole[i].plate && garage::Lettered(G.whole[i], plate, p)) { G.from.push_back(G.from[i]); G.whole.push_back(std::move(p)); } }
    for (auto& s : garage::Stickers(*G.lib, G.parts)) for (size_t i = 0; i < bare; i++) { WorldPart p; if (!G.whole[i].faint && garage::Stick(G.whole[i], s, p)) { G.from.push_back(G.from[i]); G.whole.push_back(std::move(p)); } }
    for (auto& p : G.whole) { std::vector<float>().swap(p.sheets); std::vector<uint8_t>().swap(p.panel); }
    G.view.OnMesh(0, {}, 0); Colour(); Burn();
    if (G.frame) { G.frame = false; G.view.Frame(G.lo, G.hi, G.cam[0], G.cam[1]); if (G.cam[2] > 0) G.view.orbitDist = G.cam[2]; if (G.camSet) memcpy(G.view.target, G.cam + 3, 12); G.cam[2] = 0; G.camSet = false; }
    if (!G.askSave.empty()) { garage::SaveGlb(G.askSave, Now()->name, G.whole, G.from, G.materials, G.said); G.askSave.clear(); }
}
void Build() {
    if (!Now()) return; if (G.reading.valid()) { G.again = true; return; }
    G.again = false; G.reading = std::async(std::launch::async, Read, ++G.gen, S.meshes, G.lib, G.chosen, G.parts, G.turning, G.kept);
}
void Wear(int preset) {     // one of its looks
    const garage::Vehicle* v = Now(); if (!v) return; G.ownPaint = false; G.worn = -1; if (!G.askDirt) G.ownDirt = false; G.askDirt = false; G.preset = v->presets.empty() ? -1 : std::clamp(preset, 0, (int)v->presets.size() - 1);
    G.parts.clear(); if (G.preset >= 0) G.parts = G.lib->presets[v->presets[G.preset]].parts;
    for (uint32_t m : v->mods) if (G.askParts.count(PartName(m))) { const uint32_t slot = G.lib->parts.at(m).slot; G.parts.erase(std::remove_if(G.parts.begin(), G.parts.end(), [&](uint32_t n) { auto p = G.lib->parts.find(n); return p != G.lib->parts.end() && p->second.slot == slot; }), G.parts.end()); G.parts.push_back(m); }
    Build();
}
void Choose(int i) { G.chosen = i; G.frame = true; G.said.clear(); Wear(0); }

void DrawList() {
    SectionTitle("VEHICLES"); ImGui::SetNextItemWidth(-1); ImGui::InputTextWithHint("##vfind", "name", G.find, sizeof G.find); if (!G.lib) return;
    const std::string want = Lower(G.find); ImGui::BeginChild("vrows"); auto& all = G.lib->vehicles;
    for (size_t i = 0; i < all.size();) {
        size_t e = i; int shown = 0; for (; e < all.size() && all[e].kind == all[i].kind; e++) shown += want.empty() || Lower(all[e].name).find(want) != std::string::npos;
        if (shown) {
            if (!want.empty()) ImGui::SetNextItemOpen(true); else if (Now() && Now()->kind == all[i].kind && G.frame) ImGui::SetNextItemOpen(true); char t[120]; snprintf(t, sizeof t, "%s (%d)###%s", Title(all[i].kind).c_str(), shown, all[i].kind.c_str());
            if (ImGui::TreeNodeEx(t, ImGuiTreeNodeFlags_SpanAvailWidth)) {
                for (size_t k = i; k < e; k++) if (want.empty() || Lower(all[k].name).find(want) != std::string::npos) { if (ImGui::Selectable(all[k].name.c_str(), (int)k == G.chosen)) Choose((int)k); if (ImGui::IsItemHovered()) ImGui::SetTooltip("%d looks, %d parts", (int)all[k].presets.size(), (int)all[k].mods.size()); }
                ImGui::TreePop();
            }
        }
        i = e;
    }
    ImGui::EndChild();
}

// A taxi's screen goes on to its next advert once that is here. The game draws a time between two bounds by lot, here it is the middle
void NextAdvert() {
    if (G.adverts.size() < 2 || ImGui::GetTime() < G.turnAt) return;
    const uint64_t old = G.adverts[G.shown], now = G.adverts[(G.shown + 1) % G.adverts.size()]; if (!atlas::Get(now)) return;
    for (auto& m : G.view.models()) for (auto& s : m.subs) { if (s.diffuse == old) s.diffuse = now; if (s.glowMap == old) s.glowMap = now; }
    G.shown = (G.shown + 1) % G.adverts.size(); G.turnAt = ImGui::GetTime() + (G.change[0] + G.change[1]) / 2;
}
void DrawView() {
    WorldView& w = G.view; NextAdvert();
    ImGui::AlignTextToFramePadding(); ImGui::Checkbox("Textured", &w.textured); ImGui::SameLine(); ImGui::Checkbox("Wireframe", &w.wire); ImGui::SameLine(); ImGui::Checkbox("Normal maps", &w.normalMaps); if (G.rotors) { ImGui::SameLine(); if (ImGui::Checkbox("Rotors turning", &G.turning)) Build(); if (ImGui::IsItemHovered()) ImGui::SetTooltip("Blurred blades, as the game shows them at speed"); }
    ImGui::SameLine(); ImGui::Checkbox("Grid", &w.floorGrid); ImGui::SameLine(); if (ImGui::Button("Fit (F)") || (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F))) Fit();
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), sz = ImGui::GetContentRegionAvail(); if (sz.x < 20 || sz.y < 20) return; ImDrawList* dl = ImGui::GetWindowDrawList();
    if (w.empty()) {
        ImGui::Dummy(sz); std::string t = !S.filesError.empty() ? S.filesError : !G.error.empty() ? G.error : G.reading.valid() ? "Reading the vehicle..." : G.lib ? "Choose a vehicle on the left." : "Reading the game's vehicles...";
        if (!G.lib && G.error.empty() && G.steps[1] > 0) t += " " + std::to_string(G.steps[0] * 100 / G.steps[1]) + " %"; CenterMessage(dl, p0, sz, t, G.error.empty() ? IM_COL32(200, 205, 215, 255) : IM_COL32(230, 100, 107, 255)); return;
    }
    w.Draw(sz.x, sz.y); char st[256];
    snprintf(st, sizeof st, "%s   %zu vertices   %zu triangles   %.2f x %.2f x %.2f m", Now() ? Now()->name.c_str() : "", G.verts, G.tris, G.hi[0] - G.lo[0], G.hi[1] - G.lo[1], G.hi[2] - G.lo[2]); dl->AddText(ImVec2(p0.x + 10, p0.y + 8), IM_COL32(220, 225, 235, 230), st);
    float yd = fmodf(w.yaw * 57.29578f, 360.0f); if (yd < 0) yd += 360;
    snprintf(st, sizeof st, "--vehicle-cam %.0f,%.0f,%.2f,%.2f,%.2f,%.2f", yd, w.pitch * 57.29578f, w.orbitDist, w.target[0], w.target[1], w.target[2]); dl->AddText(ImVec2(p0.x + 10, p0.y + 26), IM_COL32(160, 166, 176, 220), st);
    dl->AddText(ImVec2(p0.x + 10, p0.y + sz.y - 24), IM_COL32(160, 166, 176, 200), "Left drag: turn   Right drag (or Shift+left): move   Wheel: zoom   F: fit");
    if (G.reading.valid()) CenterMessage(dl, p0, sz, "Reading the vehicle...", IM_COL32(230, 235, 245, 255));
}

void DrawOptions() {
    const garage::Vehicle* v = Now(); if (!v) { SectionTitle("LOOK"); return; } char t[160];
    snprintf(t, sizeof t, "LOOKS (%d)", (int)v->presets.size()); SectionTitle(t);
    const float side = 26, room = ImGui::GetContentRegionAvail().x; float x = 0;
    for (int i = 0; i < (int)v->presets.size(); i++) {
        const auto& p = G.lib->presets[v->presets[i]]; ImGui::PushID(i); if (x > 0 && x + side < room) ImGui::SameLine(0, 4); else x = 0; x += side + 4;
        if (i == G.preset) { ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(255, 255, 255, 255)); ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2); }
        if (ImGui::ColorButton("##look", ImVec4(p.sample[0] / 255.0f, p.sample[1] / 255.0f, p.sample[2] / 255.0f, 1), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop, ImVec2(side, side))) { if (i == G.preset) { ImGui::PopStyleVar(); ImGui::PopStyleColor(); } Wear(i); ImGui::PopID(); break; }
        if (i == G.preset) { ImGui::PopStyleVar(); ImGui::PopStyleColor(); } if (ImGui::IsItemHovered()) ImGui::SetTooltip("Look %d of %d, as the game drives it about", i + 1, (int)v->presets.size()); ImGui::PopID();
    }
    SectionTitle("PAINT"); if (ImGui::ColorEdit3("Main paint", G.paint, ImGuiColorEditFlags_NoInputs)) { G.ownPaint = true; Colour(); } if (G.ownPaint) { ImGui::SameLine(); if (ImGui::SmallButton("Its own")) { G.ownPaint = false; Colour(); } }
    SectionTitle("WEAR"); static const char* STATES[] = {"As the look has it", "0  Hardly", "1", "2", "3", "4", "5  Badly"};
    ImGui::SetNextItemWidth(room * 0.5f); if (int w = G.worn + 1; ImGui::SliderInt("State", &w, 0, 6, STATES[std::clamp(G.worn + 1, 0, 6)], ImGuiSliderFlags_NoInput)) { G.worn = w - 1; Colour(); }
    ImGui::SetNextItemWidth(room * 0.5f); ImGui::SliderFloat("Within it", &G.view.wear, 0, 1, "%.2f"); if (ImGui::IsItemHovered()) ImGui::SetTooltip("The game gives every vehicle a little more or less than its state says");
    SectionTitle("DIRT"); bool soil = false;
    for (auto& [label, to] : {std::pair<const char*, float*>{"Dirt", &G.dirt.dirt}, {"Streaks of rain", &G.dirt.rain}, {"Mud", &G.dirt.mud}}) { ImGui::SetNextItemWidth(room * 0.5f); soil |= ImGui::SliderFloat(label, to, 0, 1, "%.2f"); }
    if (soil) { G.ownDirt = true; Colour(); } if (G.ownDirt && ImGui::SmallButton("As the look has it")) { G.ownDirt = false; Colour(); }
    if (std::set<std::string> kinds; !G.built.lamps.empty()) {
        for (auto& s : G.built.lamps) kinds.insert(s.kind); SectionTitle("LAMPS"); if (G.lit.erase("all")) G.lit = kinds; int n = 0;
        for (auto& k : kinds) { bool on = G.lit.count(k) != 0; if (n++ % 2) ImGui::SameLine(room * 0.5f); if (ImGui::Checkbox(Title(k).c_str(), &on)) { if (on) G.lit.insert(k); else G.lit.erase(k); Burn(); } }
        ImGui::SetNextItemWidth(room * 0.5f); ImGui::SliderFloat("Studio light", &G.view.studio, 0.02f, 1, "%.2f"); if (ImGui::IsItemHovered()) ImGui::SetTooltip("The light around the vehicle: less of it, and its lamps stand out");
    }
    SectionTitle("PARTS"); ImGui::BeginChild("vparts", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * 2.2f));
    std::map<std::string, std::pair<uint32_t, std::vector<uint32_t>>> slots;         // what can be changed, by the slot's name
    for (uint32_t m : v->mods) if (auto p = G.lib->parts.find(m); p != G.lib->parts.end() && !p->second.components.empty() && p->second.slot != garage::SLOT_CHASSIS) {
        auto s = G.lib->slots.find(p->second.slot); char h[16]; snprintf(h, sizeof h, "%08x", p->second.slot); auto& q = slots[s == G.lib->slots.end() || s->second.empty() ? h : s->second]; q.first = p->second.slot; q.second.push_back(m);
    }
    for (auto& [name, q] : slots) {
        uint32_t on = 0; for (uint32_t n : G.parts) if (auto p = G.lib->parts.find(n); p != G.lib->parts.end() && p->second.slot == q.first) on = n;
        ImGui::PushID((int)q.first); ImGui::TextColored(C_DIM, "%s", name.c_str()); ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##slot", on ? PartName(on).c_str() : "none")) {
            auto put = [&](uint32_t n) { const uint32_t slot = q.first; G.parts.erase(std::remove_if(G.parts.begin(), G.parts.end(), [&](uint32_t o) { auto p = G.lib->parts.find(o); return p != G.lib->parts.end() && p->second.slot == slot; }), G.parts.end()); if (n) G.parts.push_back(n); Build(); };
            if (ImGui::Selectable("none", !on)) put(0);
            for (uint32_t n : q.second) { ImGui::PushID((int)n); if (ImGui::Selectable(PartName(n).c_str(), n == on)) put(n); ImGui::PopID(); } ImGui::EndCombo();
        }
        ImGui::PopID();
    }
    if (slots.empty()) ImGui::TextColored(C_DIM, "Nothing to change on this one.");
    if (!G.view.models().empty() && G.view.models()[0].subs.size() == G.from.size()) {
        snprintf(t, sizeof t, "PIECES (%d)", (int)G.built.items.size()); SectionTitle(t); auto& subs = G.view.models()[0].subs;
        for (int i = 0; i < (int)G.built.items.size(); i++) {
            bool on = false, any = false; for (size_t k = 0; k < subs.size(); k++) if (G.from[k].first == i) any = true, on |= !subs[k].hidden; if (!any) continue;
            ImGui::PushID(1000 + i); const std::string& path = G.built.items[i].path; if (ImGui::Checkbox(path.substr(path.rfind('/') + 1).c_str(), &on)) for (size_t k = 0; k < subs.size(); k++) if (G.from[k].first == i) subs[k].hidden = !on; if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", path.c_str()); ImGui::PopID();
        }
    }
    for (auto& n : G.built.notes) ImGui::TextColored(C_WARN, "%s", n.c_str());
    ImGui::EndChild();
    ImGui::BeginDisabled(G.whole.empty() || G.reading.valid());
    if (ImGui::Button("Save as GLB...", ImVec2(-1, 0))) if (const std::wstring to = SaveFileDialog(Wide(v->name) + L".glb", L"glTF model (*.glb)\0*.glb\0", L"glb"); !to.empty()) garage::SaveGlb(to, v->name, G.whole, G.from, G.materials, G.said);
    ImGui::EndDisabled(); if (!G.said.empty()) ImGui::TextWrapped("%s", G.said.c_str());
}
}

void VehiclesDraw(float h) {
    if (!G.init) { G.view.Init(g_dev, g_ctx); G.init = true; G.view.orbit = true; G.view.allowRt = G.view.rtShadows = false; G.view.fog = G.view.water = G.view.grass = false; }
    if (!G.lib && !G.failed && !G.loading.valid() && S.meshes) G.loading = std::async(std::launch::async, [m = S.meshes, p = IndexPaths()] { return garage::Load(m->files(), p, G.steps); });
    if (G.loading.valid() && G.loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try { G.lib = G.loading.get(); } catch (std::exception& e) { G.error = e.what(); G.failed = true; }
        if (G.lib && !G.askName.empty()) { for (size_t i = 0; i < G.lib->vehicles.size(); i++) if (G.lib->vehicles[i].name == G.askName) { G.chosen = (int)i; G.frame = true; Wear(G.askPreset); } if (G.chosen < 0) G.error = "No vehicle called " + G.askName; G.askName.clear(); G.askParts.clear(); }
    }
    if (G.reading.valid() && G.reading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) { Ready r = G.reading.get(); if (G.again) Build(); else Take(std::move(r)); }
    const float leftW = 250, rightW = 330, sp = ImGui::GetStyle().ItemSpacing.x;
    ImGui::BeginChild("vleft", ImVec2(leftW, h), ImGuiChildFlags_Borders); DrawList(); ImGui::EndChild(); ImGui::SameLine();
    ImGui::BeginChild("vcenter", ImVec2(ImGui::GetContentRegionAvail().x - rightW - sp, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse); DrawView(); ImGui::EndChild(); ImGui::SameLine();
    ImGui::BeginChild("vright", ImVec2(rightW, h), ImGuiChildFlags_Borders); DrawOptions(); ImGui::EndChild();
}
bool VehiclesBusy() { return G.loading.valid() || G.reading.valid() || (!G.lib && !G.failed) || !G.askName.empty() || (G.view.textured && atlas::Busy()); }
void VehiclesShutdown() { if (G.loading.valid()) G.loading.wait(); if (G.reading.valid()) G.reading.wait(); if (G.init) G.view.Shutdown(); }
} // namespace app

void Rpf9VehicleCommandLine(const std::wstring& name, const std::wstring& parts, const std::wstring& cam, const std::wstring& save, const std::wstring& lamps, const std::wstring& dirt, bool turning, float studio) {
    app::G.turning = turning; app::G.view.studio = std::clamp(studio, 0.02f, 1.0f);
    if (!dirt.empty()) { auto& d = app::G.dirt; swscanf_s(dirt.c_str(), L"%f,%f,%f", &d.dirt, &d.rain, &d.mud); app::G.ownDirt = app::G.askDirt = true; }       // name, or name,look
    using app::G; std::string n = Utf8(name); if (const size_t c = n.find(','); c != std::string::npos) { G.askPreset = atoi(n.c_str() + c + 1); n.resize(c); } G.askName = n; G.askSave = save;
    std::string l = Utf8(parts); for (size_t a = 0; a < l.size();) { const size_t e = std::min(l.find(',', a), l.size()); G.askParts.insert(l.substr(a, e - a)); a = e + 1; }
    l = Utf8(lamps); for (size_t a = 0; a < l.size();) { const size_t e = std::min(l.find(',', a), l.size()); G.lit.insert(l.substr(a, e - a)); a = e + 1; }
    if (!cam.empty()) G.camSet = swscanf_s(cam.c_str(), L"%f,%f,%f,%f,%f,%f", &G.cam[0], &G.cam[1], &G.cam[2], &G.cam[3], &G.cam[4], &G.cam[5]) == 6;
}
