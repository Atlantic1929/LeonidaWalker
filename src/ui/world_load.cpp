// Loads the map: index, entities, lamps, windows, places; put together on a thread
#include "app_state.h"

namespace app {
// testing aid: TTPF_START_LOG=<file> gets the seconds since the program's start at which each step of opening the map was done
void StartLog(const char* what) {
    static FILE* f = [] { const char* v = getenv("TTPF_START_LOG"); return v ? fopen(v, "w") : nullptr; }();
    if (!f) return;
    FILETIME a, b, c, d, n; GetProcessTimes(GetCurrentProcess(), &a, &b, &c, &d); GetSystemTimeAsFileTime(&n);
    auto t = [](FILETIME x) { return ((uint64_t)x.dwHighDateTime << 32 | x.dwLowDateTime) / 1e7; };
    fprintf(f, "%6.2f  %s\n", t(n) - t(a), what); fflush(f);
}

// The areas of the tiles in the field (metres; the names say them: n01_e01_n04_e04 = rows and columns of 512 m); none: the whole map
struct Area { float lo[2], hi[2]; };
static std::vector<Area> ChosenAreas() {
    std::vector<Area> o; std::string s = std::string(S.worldTile) + ";";
    for (size_t at = 0, e; (e = s.find(';', at)) != std::string::npos; at = e + 1) {
        std::string t = s.substr(at, e - at); while (!t.empty() && (t.back() == ' ' || t.back() == '/')) t.pop_back(); t = t.substr(t.rfind('/') + 1); char c[4]; int v[4];
        if (sscanf(t.c_str(), "%1c%d_%1c%d_%1c%d_%1c%d", &c[0], &v[0], &c[1], &v[1], &c[2], &v[2], &c[3], &v[3]) != 8) continue; Area a;
        for (int k = 0; k < 2; k++) { const bool up = c[1 - k] == 'n' || c[1 - k] == 'e'; a.lo[k] = (up ? v[1 - k] - 1 : -v[3 - k]) * 512.0f; a.hi[k] = (up ? v[3 - k] : 1 - v[1 - k]) * 512.0f; } o.push_back(a);
    }
    return o;
}

// Which of n things of a kind scripts of the game load (Groups::Mark; 0: none)
static std::vector<uint8_t> ScriptMarks(world_index::Span::Of of, size_t n) {
    std::vector<uint8_t> o(n);
    if (S.groups) for (auto& s : S.groups->spans) if (s.of == of) for (size_t i = s.first; i < std::min(n, (size_t)s.first + s.count); i++) o[i] = S.groups->Mark(s);
    return o;
}

static void LoadFarLamps() {
    std::vector<world_index::Far> f; if (S.world.HasFarLamps() || !world_index::ReadFar(IndexPaths(), f)) return;
    const auto script = ScriptMarks(world_index::Span::FarLamp, f.size()); std::vector<world_index::Far> last[2]; size_t k = 0;
    for (size_t i = 0; i < f.size(); i++) if (script[i]) last[script[i] == 1].push_back(f[i]); else f[k++] = f[i];
    for (auto& l : last) k = std::copy(l.begin(), l.end(), f.begin() + k) - f.begin(); S.world.SetFarLamps(f.data(), f.size(), sizeof f[0], last[0].size(), last[1].size());
}

// A place was put into another state: what is there changes at once, nothing is loaded again
void ApplyPlaces() {
    if (!S.groups || S.places.empty()) return;
    auto q = std::make_shared<world_index::Groups>(*S.groups); q->start = world_index::InStates(q->hashes.size(), S.places, S.placeState);
    std::vector<uint8_t> changed(q->start.size()); for (size_t i = 0; i < changed.size() && i < S.groups->start.size(); i++) changed[i] = q->start[i] != S.groups->start[i];
    bool lamps = false, far_ = false, fx = false; using world_index::Span;
    for (auto& s : q->spans) if (s.group < changed.size() && changed[s.group]) { lamps |= s.of == Span::Lamp; far_ |= s.of == Span::FarLamp; fx |= s.of == Span::Effect; }
    S.groups = q; S.world.SetStates(q); auto count = [&](Span::Of of) { size_t n = 0; for (auto& s : q->spans) if (s.of == of) n = std::max(n, (size_t)s.first + s.count); return n; };
    if (lamps) S.world.lamps.Mark(ScriptMarks(Span::Lamp, count(Span::Lamp)));
    if (fx) S.world.particles.Mark(ScriptMarks(Span::Effect, count(Span::Effect)));
    if (far_ && S.world.HasFarLamps()) { S.world.DropFarLamps(); LoadFarLamps(); }
}

void LoadWorld(bool rebuild) {
    StartLog("asked for the map");
    if (S.worldLoading) return;
    if (!S.worldTile[0]) snprintf(S.worldTile, sizeof S.worldTile, "%s", kDefaultTile);
    S.worldLoading = true; S.worldErr.clear(); S.worldGen++; S.worldInflight = 0;
    int g = S.worldGen;
    auto later = [] {       // what the map can do without for a moment: asked for after it
    if (!S.world.HasWaterMap()) Ask("world_water", "", [](Reply& r) {
        if (r.ok) S.world.SetWaterMap(r.bin.data(), r.bin.size(), (int)r.head["width"].i64(), (int)r.head["height"].i64());
    });
    using world_index::Span;
    if (world_index::Lights l; S.world.lamps.empty() && world_index::ReadLights(IndexPaths(), l)) {
        const auto script = ScriptMarks(Span::Lamp, l.lights); for (size_t i = 0; i < l.lights; i++) { uint32_t h; uint8_t* at = &l.data[i * sizeof(Lamp) + offsetof(Lamp, hours)]; memcpy(&h, at, 4); h = (h & 0xFFFFFF) | (uint32_t)script[i] << 30; memcpy(at, &h, 4); }
        S.world.lamps.Set(l.data.data(), l.data.size(), l.lights, l.cuts);
    }
    LoadFarLamps();
    if (world_index::Windows w; !S.world.HasWindows() && world_index::ReadWindows(IndexPaths(), w)) { S.world.SetWindows(std::move(w)); if (S.groups) S.world.SetGroups(S.groups); }
    if (world_index::Rooms q; S.world.rooms.empty() && world_index::ReadRooms(IndexPaths(), q) && !q.names.empty()) {
        std::set<uint32_t> want; for (size_t i = 0; i < q.names.size(); i++) if (i % 3 < 2 && q.names[i]) want.insert(q.names[i]);
        std::string list; for (uint32_t h : want) list += (list.empty() ? "" : ",") + std::to_string(h);
        FromFiles("modifiers", "\"hashes\":[" + list + "]", [hashes = std::vector<uint32_t>(want.begin(), want.end())](rpf9::Archives& a, const world_index::Paths& p) { return timecycle_files::Modifiers(a, p.names, hashes); }, [q = std::move(q)](Reply& r) {
            if (!r.ok) return;
            auto& w = S.world; std::unordered_map<uint32_t, int> at; w.timecycle.modifiers.clear();
            for (auto& m : r.head["mods"].arr) {
                Sky::Modifier x; x.name = m["name"].str(); at[(uint32_t)m["hash"].i64()] = (int)w.timecycle.modifiers.size();
                for (auto& [k, v] : m["v"].obj) x.v[k] = (float)v.num();
                w.timecycle.modifiers.push_back(std::move(x));
            }
            static_assert(sizeof(WorldView::Room) == 80); const size_t n = q.names.size() / 3; w.rooms.resize(n);
            for (size_t i = 0; i < n; i++) {
                float f[20]; memcpy(f, &q.rows[i * 18], 72);
                for (int k = 0; k < 2; k++) { auto it = at.find(q.names[i * 3 + k]); f[18 + k] = it == at.end() ? -1.0f : (float)it->second; }
                memcpy((void*)&w.rooms[i], f, 80);
            }
        });
    }
    };
    if (S.world.timecycle.names().empty()) FromFiles("timecycle", "regions 11", [](rpf9::Archives& a, const world_index::Paths& p) { return timecycle_files::Weathers(a, p.names); }, [](Reply& r) {
        if (!r.ok) return;
        auto& w = S.world; w.timecycle.Load(r.head);
        char want[64] = "Sunny", t[16] = "";
        GetEnvironmentVariableA("TTPF_WEATHER", want, sizeof want);          // testing aids
        if (GetEnvironmentVariableA("TTPF_HOUR", t, sizeof t)) w.hour = (float)atof(t);
        if (GetEnvironmentVariableA("TTPF_LOD", t, sizeof t)) w.lodScale = (float)atof(t);
        for (size_t i = 0; i < w.timecycle.names().size(); i++) if (!_stricmp(w.timecycle.names()[i].c_str(), want)) w.weather = (int)i;
    });
    if (!S.world.wind.Ready()) {
        auto data = std::make_shared<std::shared_ptr<Wind::Data>>();
        S.fromFiles.push_back({std::async(std::launch::async, [p = IndexPaths(), data] { Reply r; try { rpf9::Archives a; a.Open(p.game, p.toc); a.Refresh(); *data = Wind::Read(a); r.ok = true; } catch (std::exception& e) { r.ok = false; r.error = e.what(); } return r; }),
            [data](Reply& r) { StartLog(r.ok ? "wind read" : r.error.c_str()); if (r.ok) S.world.wind.Set(*data); else S.status = "Could not read the wind: " + r.error; }});
    }
    if (!S.world.ocean.Ready()) {
        auto data = std::make_shared<std::shared_ptr<Ocean::Data>>();
        S.fromFiles.push_back({std::async(std::launch::async, [p = IndexPaths(), data] { Reply r; try { rpf9::Archives a; a.Open(p.game, p.toc); a.Refresh(); *data = Ocean::Read(a); r.ok = true; } catch (std::exception& e) { r.ok = false; r.error = e.what(); } return r; }),
            [data](Reply& r) { StartLog(r.ok ? "sea read" : r.error.c_str()); if (r.ok) S.world.ocean.Set(*data); else S.status = "Could not read the sea: " + r.error; }});
    }
    if (!S.world.shore.Ready()) {
        auto data = std::make_shared<std::shared_ptr<Shore::Data>>();
        S.fromFiles.push_back({std::async(std::launch::async, [p = IndexPaths(), data] { Reply r; try { rpf9::Archives a; a.Open(p.game, p.toc); a.Refresh(); *data = Shore::Read(a); r.ok = true; } catch (std::exception& e) { r.ok = false; r.error = e.what(); } return r; }),
            [data](Reply& r) { StartLog(r.ok ? "shore read" : r.error.c_str()); if (r.ok) S.world.shore.Set(*data); else S.status = "Could not read the shore: " + r.error; }});
    }
    if (!S.world.clouds.Ready()) {
        auto data = std::make_shared<std::shared_ptr<Clouds::Data>>();
        S.fromFiles.push_back({std::async(std::launch::async, [p = IndexPaths(), data] { Reply r; try { rpf9::Archives a; a.Open(p.game, p.toc); a.Refresh(); *data = Clouds::Read(a); r.ok = true; } catch (std::exception& e) { r.ok = false; r.error = e.what(); } return r; }),
            [data](Reply& r) { StartLog(r.ok ? "clouds read" : r.error.c_str()); if (r.ok) S.world.clouds.Set(*data); else S.status = "Could not read the clouds: " + r.error; }});
    }
    auto put = [g](Reply& reply) {
        if (g != S.worldGen) return;
        if (!reply.ok) { S.worldLoading = false; S.worldErr = reply.error; return; }
        // 27 million records: put together on threads, the window stays alive
        auto kept = std::make_shared<Reply>(std::move(reply));
        const bool turned = S.world.invertRot;
        S.worldBuild = std::async(std::launch::async, [kept, g, turned, areas = ChosenAreas(), meshes = S.meshes, withSets = S.world.roomSets, groups = S.groups]() -> std::function<void()> {
        Reply& r = *kept;
        StartLog("map's index came");
        std::vector<WorldModel> models;
        for (auto& m : r.head["models"].arr) {
            WorldModel wm; wm.path = m["path"].str(); wm.name = m["name"].str(); wm.drawable = (int)m["drawable"].i64(); wm.sign = m["sign"].str();
            models.push_back(std::move(wm));
        }
        if (meshes) {
            auto base = [](const std::string& p) { return p.substr(p.rfind('/') + 1); };
            NativeMeshes::PlantPaths plants;
            for (auto& m : models) if (m.path.size() > 9 && !m.path.compare(m.path.size() - 9, 9, "_imposter")) { std::string x = base(m.path); x.resize(x.size() - 9); plants[x]; }
            for (auto& m : models) if (auto it = plants.find(base(m.path)); it != plants.end() && it->second.first.empty()) it->second = {m.path, m.drawable};
            for (auto it = plants.begin(); it != plants.end();) it = it->second.first.empty() ? plants.erase(it) : std::next(it);
            meshes->Plants(std::move(plants));
        }
        const size_t rec = 84;     // openvi_world.ENTITY: 17 floats + 4 ints
        const size_t irec = 80;    // openvi_world.INSTANCE: 12 + 1 + 6 floats + 1 int
        size_t n = (size_t)r.head["entities"].i64(), ni = (size_t)r.head["instances"].i64();
        // the index comes as its cache file (mapped, read once) or, as the reply's data
        struct Mapped {
            HANDLE fh = INVALID_HANDLE_VALUE, mh = nullptr; void* view = nullptr; size_t size = 0;
            void Open(const std::string& file) {
                if (file.empty()) return;
                fh = CreateFileW(Wide(file).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
                LARGE_INTEGER fsz{};
                if (fh != INVALID_HANDLE_VALUE && GetFileSizeEx(fh, &fsz) && fsz.QuadPart > 0) {
                    mh = CreateFileMappingW(fh, nullptr, PAGE_READONLY, 0, 0, nullptr);
                    if (mh) view = MapViewOfFile(mh, FILE_MAP_READ, 0, 0, 0);
                    if (view) size = (size_t)fsz.QuadPart;
                }
            }
            void Close() { if (view) UnmapViewOfFile(view); if (mh) CloseHandle(mh); if (fh != INVALID_HANDLE_VALUE) CloseHandle(fh); view = nullptr; mh = nullptr; fh = INVALID_HANDLE_VALUE; }
        } index, inner, bulbs, sets;
        std::string file = r.head["file"].str();
        const uint8_t* data = r.bin.data(); size_t size = r.bin.size();
        if (!file.empty()) { index.Open(file); data = (const uint8_t*)index.view; size = index.size; }
        // the interiors' entities, a file of their own: placed after the map's, before the instances
        inner.Open(r.head["interiors"]["file"].str());
        size_t nx = inner.view ? std::min((size_t)r.head["interiors"]["entities"].i64(), inner.size / rec) : 0;
        // ... and the lamps' bulbs (openvi_lights.BULB): matrix, lodDist, box, model, colour, inside
        const size_t brec = 88;
        bulbs.Open(r.head["bulbs"]["file"].str());
        size_t nb = bulbs.view ? std::min((size_t)r.head["bulbs"]["count"].i64(), bulbs.size / brec) : 0;
        // ... and what stands in the rooms' sets that are off, if asked for
        if (withSets) sets.Open(r.head["sets"]["file"].str());
        const size_t ns = sets.view ? std::min((size_t)r.head["sets"]["entities"].i64(), sets.size / rec) : 0;
        const size_t nmap = n, nin = n + nx, nrec = nin + ns; n += nx + ns + nb;
        std::vector<uint32_t> bulbColour(nb);
        auto unmap = [&] { index.Close(); inner.Close(); bulbs.Close(); sets.Close(); };
        if (!data || nmap * rec + ni * irec > size) { unmap(); return [file] { S.worldErr = file.empty() ? "short world data" : "could not read " + file; }; }
        std::vector<WorldEntity> ents(n); std::vector<WorldInstance> insts(ni); InstanceFile irecs;
        std::vector<WorldEntitySrc> src(n);
        ParallelRanges(nb, [&](size_t from, size_t to) { for (size_t i = from; i < to; i++) {
            const uint8_t* b = (const uint8_t*)bulbs.view + i * brec;
            WorldEntity& e = ents[nrec + i];
            float f[19]; int32_t k[3];
            memcpy(f, b, 76); memcpy(k, b + 76, 12);
            memcpy(e.m, f, 48); e.hasM = true; e.inside = k[2] != 0;
            e.lodDist = f[12]; e.childLod = 0; WorldInstanceBounds(e, f + 13, f + 16);
            e.model = k[0] < (int)models.size() ? k[0] : -1; e.children = 0; e.lodLevel = 0; e.parent = -1;
            bulbColour[i] = ((uint32_t)k[1] & 0xFFFFFFu) | (k[2] ? 2u : 1u) << 24;
        } });
        ParallelRanges(nrec, [&](size_t from, size_t to) { for (size_t i = from; i < to; i++) {
            const uint8_t* b = i < nmap ? data + i * rec : i < nin ? (const uint8_t*)inner.view + (i - nmap) * rec : (const uint8_t*)sets.view + (i - nin) * rec;
            WorldEntity& e = ents[i]; WorldEntitySrc& q = src[i];
            float f[17]; int32_t k[4];
            memcpy(f, b, 68); memcpy(k, b + 68, 16);
            memcpy(q.pos, f, 12); memcpy(q.rot, f + 3, 16); q.sxy = f[7]; q.sz = f[8]; e.lodDist = f[9]; e.childLod = f[10];
            memcpy(q.bmin, f + 11, 12); memcpy(q.bmax, f + 14, 12);
            e.m[3] = f[0]; e.m[7] = f[1]; e.m[11] = f[2];       // the rest of m: Derive
            e.model = k[0] < (int)models.size() ? k[0] : -1; e.children = k[1]; e.lodLevel = (int16_t)k[2]; e.parent = k[3];
            e.inside = i >= nmap;
        } });
        if (groups) for (auto& s : groups->spans) {
            using world_index::Span; const bool of = s.of == Span::Entity || s.of == Span::Bulb || (s.of == Span::Set && ns); if (!of) continue;
            const size_t at = s.first + (s.of == Span::Bulb ? nrec : s.of == Span::Set ? nin : 0), end = std::min(at + s.count, s.of == Span::Entity ? nin : s.of == Span::Set ? nrec : n);
            for (size_t i = at; i < end; i++) { ents[i].group = (uint16_t)(s.group + 1); ents[i].script = s.of == Span::Set ? 0 : groups->Mark(s); }
        }
        // the instances' matrices stay in the file
        if (file.empty()) { auto kept = std::make_shared<std::vector<uint8_t>>(std::move(r.bin)); data = kept->data(); irecs.held = kept; }
        else irecs.held = std::shared_ptr<void>(new Mapped(index), [](void* p) { ((Mapped*)p)->Close(); delete (Mapped*)p; });
        irecs.rec = data + nmap * rec; static_assert(InstanceFile::kRecord == 80);
        ParallelRanges(ni, [&](size_t from, size_t to) { for (size_t i = from; i < to; i++) {
            const uint8_t* b = data + nmap * rec + i * irec;
            WorldEntity e; WorldInstance& q = insts[i]; float box[6]; int32_t mi;
            irecs.Read(i, e.m, box); WorldInstanceBounds(e, box, box + 3); memcpy(&q.lodDist, b + 48, 4); memcpy(&mi, b + 76, 4);
            q.pos[0] = e.px(); q.pos[1] = e.py(); q.pos[2] = e.pz(); q.radius = e.radius; q.nearDist = 0; q.reach = MatrixReach(e.m);
            q.model = mi < (int)models.size() ? mi : -1;
        } });
        inner.Close(); bulbs.Close(); sets.Close();
        if (!file.empty()) VirtualUnlock((void*)data, size);          // read through once: out of the program's memory again (what is drawn comes back)
        for (auto& q : r.head["signs"].arr) {        // entities with texts of their own: a model each
            size_t e = (size_t)q[0].i64(); int m = (int)q[1].i64();
            if (e < n && m >= 0 && m < (int)models.size()) ents[e].model = m;
        }
        StartLog("records read");
        size_t bulbAt = nrec;
        if (!areas.empty()) {                        // only some tiles: what stands in them, and what stands for it from far away
            std::vector<uint8_t> in(ents.size()); std::vector<int32_t> to(ents.size(), -1); size_t k = 0, nk = 0, bk = 0;
            for (size_t i = 0; i < ents.size(); i++) for (auto& a : areas) if (ents[i].m[3] >= a.lo[0] && ents[i].m[3] < a.hi[0] && ents[i].m[7] >= a.lo[1] && ents[i].m[7] < a.hi[1]) in[i] = 1;
            for (size_t i = 0; i < ents.size(); i++) if (in[i]) for (int p = ents[i].parent; p >= 0 && p < (int)ents.size() && in[p] != 2; p = ents[p].parent) in[p] = 2;
            for (size_t i = 0; i < ents.size(); i++) {
                if (i == nrec) bk = k; if (!in[i]) continue; if (i >= nrec) bulbColour[k - bk] = bulbColour[i - nrec];
                to[i] = (int32_t)k; src[k] = src[i]; ents[k++] = ents[i];
            }
            nk = k; if (nrec == n) bk = k; bulbAt = bk; bulbColour.resize(nk - bk); src.resize(nk); ents.resize(k); for (auto& e : ents) e.children = 0;
            for (auto& e : ents) if (e.parent >= 0) { e.parent = to[e.parent]; if (e.parent >= 0) ents[e.parent].children++; }
            size_t ik = 0;
            for (size_t i = 0; i < ni; i++) for (auto& a : areas) if (insts[i].pos[0] >= a.lo[0] && insts[i].pos[0] < a.hi[0] && insts[i].pos[1] >= a.lo[1] && insts[i].pos[1] < a.hi[1]) { insts[ik++] = insts[i]; irecs.which.push_back((uint32_t)i); break; }
            insts.resize(ik); insts.shrink_to_fit(); ents.shrink_to_fit(); src.shrink_to_fit();
            n = nk; ni = ik;
        }
        BatchLodBands({ents, insts}, models);
        StartLog("distance bands");
        float mn[3], mx[3];
        for (int a = 0; a < 3; a++) { mn[a] = (float)r.head["min"][a].num(); mx[a] = (float)r.head["max"][a].num(); }
        if (r.head["area"].arr.size() == 2)          // home / outline: the tile itself, not every district map around it
            for (int a = 0; a < 2; a++) { mn[a] = (float)r.head["area"][0][a].num(); mx[a] = (float)r.head["area"][1][a].num(); }
        for (size_t i = 0; i < areas.size(); i++) for (int a = 0; a < 2; a++) { mn[a] = i ? std::min(mn[a], areas[i].lo[a]) : areas[i].lo[a]; mx[a] = i ? std::max(mx[a], areas[i].hi[a]) : areas[i].hi[a]; }
        auto built = std::make_shared<WorldView>();
        built->invertRot = turned;
        built->SetWorld(std::move(ents), std::move(src), std::move(models), mn, mx, std::move(insts), std::move(irecs));
        built->bulbFirst = bulbAt; built->bulbs = std::move(bulbColour);
        StartLog("tree and grid");
        return [kept, built, g, n, ni, nx, areas, groups] {
        if (g != S.worldGen) return;
        Reply& r = *kept;
        S.world.groups = groups; S.world.Adopt(*built);
        StartLog("map there");
        if (std::vector<effects::Placed> fx; S.meshes && effects::Read(IndexPaths(), fx)) {
            const size_t nfx = fx.size(); std::vector<std::string> paths; std::vector<int> which; for (auto& m : r.head["models"].arr) { paths.push_back(m["path"].str()); which.push_back((int)m["drawable"].i64()); }
            S.world.particles.Start(S.meshes); S.world.particles.Set(std::move(fx), std::move(paths), std::move(which), ScriptMarks(world_index::Span::Effect, nfx));
        }
        if (static bool first = true; std::exchange(first, false) && !S.worldCamSet && areas.empty()) S.world.SetCamera(-1100, -1130, 960, 46, -31);      // over the city, not over the whole state
        if (S.worldCamSet) S.world.SetCamera(S.worldCam[0], S.worldCam[1], S.worldCam[2], S.worldCam[3], S.worldCam[4]);
        if (std::exchange(S.stay, false)) S.world.SetCamera(S.stayAt[0], S.stayAt[1], S.stayAt[2], S.stayAt[3], S.stayAt[4]);
        std::string gfile = r.head["grass_file"].str();
        if (!gfile.empty()) { S.world.SetGrassFile(Wide(gfile)); std::vector<float> boxes; for (auto& a : areas) boxes.insert(boxes.end(), {a.lo[0], a.lo[1], a.hi[0], a.hi[1]}); S.world.KeepGrass(boxes); S.world.SetGroups(groups); }
        char t[160]; snprintf(t, sizeof t, "%zu entities, %zu instances, %zu models, %d maps%s", n, ni, S.world.models().size(),
                              (int)r.head["maps"].i64(), r.head["cached"].boolean() ? " (index from cache)" : "");
        S.worldInfo = t;
        if (nx) S.worldInfo += ", " + std::to_string(r.head["interiors"]["count"].i64()) + " interiors";
        if (S.world.grassBatches()) S.worldInfo += ", " + std::to_string(S.world.grassBatches()) + " grass batches";
        std::string ds;
        for (auto& d : r.head["districts"].arr) ds += (ds.empty() ? "" : ", ") + d.str();
        if (!ds.empty()) S.worldInfo += "\ndistricts: " + ds;
        };
        });
    };
    S.worldSteps.all = S.worldSteps.done = S.worldSteps.part = 0; S.worldSince = ImGui::GetTime();
    const world_index::Paths paths = IndexPaths(); std::error_code ec;
    if (!S.files || !fs::exists(paths.names, ec)) { S.worldLoading = false; S.worldErr = !S.files ? S.filesError : "The list of names (rpf9_names.tsv) is missing: set its folder in the settings."; return; }
    S.worldIndex = std::async(std::launch::async, [paths, rebuild]() -> Reply {
        Reply r;
        try { if (!rebuild) r = world_index::Kept(paths); if (!r.ok) r = world_index::Build(paths, &S.worldSteps); } catch (std::exception& e) { r = {}; r.error = e.what(); }
        return r;
    });
    S.worldIndexed = [g, put, later](Reply& r) { if (g != S.worldGen) return; const bool ok = r.ok; if (auto q = std::make_shared<world_index::Groups>(); ok && world_index::ReadGroups(IndexPaths(), *q)) {
            std::vector<world_index::Spot> places; world_index::ReadPlaces(IndexPaths(), places); if (places.size() != S.places.size()) S.placeState.clear(); S.places = std::move(places);
            if (!S.placeState.empty()) q->start = world_index::InStates(q->hashes.size(), S.places, S.placeState);
            S.groups = q;
        }
        put(r); if (ok) later(); };
}
} // namespace app
