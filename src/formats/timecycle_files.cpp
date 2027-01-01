#include "timecycle_files.h"
#include "texdict.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_map>

namespace timecycle_files {
using json::Value;
static const char* const kFolder = "common/data/timecycle/";
// the settings the world view reads (sky.cpp names the same ones; tools/python_reference/openvi_timecycle.py has the same list)
static const char* const kWanted =
    "light_dir_col_r light_dir_col_g light_dir_col_b light_dir_mult gpu_fx_density gpu_fx_heaviness minimum_wetness maximum_wetness "
    "sky_new_planet_radius sky_new_karman_line sky_new_intensity_multiscattering sky_new_multiscattering_angle_offset "
    "sky_new_multiscattering_extra_boost sky_new_ray_density_scale sky_new_ray_scattering_intensity sky_new_ray_scattering_col_r "
    "sky_new_ray_scattering_col_g sky_new_ray_scattering_col_b sky_new_mie_density_scale sky_new_mie_phase_eccentricity "
    "sky_new_mie_scattering_intensity sky_new_mie_scattering_col_r sky_new_mie_scattering_col_g sky_new_mie_scattering_col_b "
    "sky_new_mie_absorption_intensity sky_new_mie_absorption_col_r sky_new_mie_absorption_col_g sky_new_mie_absorption_col_b "
    "sky_new_ozo_0_width sky_new_ozo_0_constant sky_new_ozo_0_linear sky_new_ozo_1_constant sky_new_ozo_1_linear "
    "sky_new_ozo_extinction_intensity sky_new_ozo_extinction_col_r sky_new_ozo_extinction_col_g sky_new_ozo_extinction_col_b "
    "sky_scattering_sun_illuminance sky_scattering_sun_intensity_multiplier sky_scattering_moon_illuminance "
    "sky_scattering_moon_intensity_multiplier sky_scattering_sun_col_r sky_scattering_sun_col_g sky_scattering_sun_col_b "
    "sky_scattering_moon_col_r sky_scattering_moon_col_g sky_scattering_moon_col_b "
    "sky_air_glow_base_color_r sky_air_glow_base_color_g sky_air_glow_base_color_b sky_air_glow_base_intensity "
    "sky_sun_disc_size sky_moon_disc_size sky_moon_col_r sky_moon_col_g sky_moon_col_b "
    "local_atmosphere_fog_density local_atmosphere_fog_height local_atmosphere_fog_falloff local_atmosphere_haze_phase_anisotropy "
    "local_atmosphere_cloud_height local_atmosphere_cloud_height_top local_atmosphere_cloud_sphere_radius_scale local_atmosphere_cloud_shadow_alpha "
    "local_atmosphere_cloud_multi_scatter_radiance_scale "
    "local_atmosphere_cloud_cirrus_density_x local_atmosphere_cloud_cirrus_density_y local_atmosphere_cloud_cirrostratus_density local_atmosphere_cloud_cirrostratus_falloff local_atmosphere_cloud_cirrus_height local_atmosphere_anisotropy_cirrus local_atmosphere_phase_min_cirrus "
    "local_atmosphere_light_pollution_intensity local_atmosphere_light_pollution_color_r local_atmosphere_light_pollution_color_g local_atmosphere_light_pollution_color_b local_atmosphere_light_pollution_height_bottom local_atmosphere_light_pollution_height_top local_atmosphere_light_pollution_falloff local_atmosphere_light_pollution_cone "
    "postfx_grad_top_col_r postfx_grad_top_col_g postfx_grad_top_col_b postfx_grad_top_col_mult postfx_grad_middle_col_r postfx_grad_middle_col_g postfx_grad_middle_col_b postfx_grad_middle_col_mult "
    "postfx_grad_bottom_col_r postfx_grad_bottom_col_g postfx_grad_bottom_col_b postfx_grad_bottom_col_mult postfx_grad_midpoint postfx_intensity_bloom sky_scattering_sun_disk_intensity_multiplier "
    "postfx_scotopic_col_r postfx_scotopic_col_g postfx_scotopic_col_b postfx_scotopic_blue_shift_intensity postfx_scotopic_weight_scale postfx_scotopic_weight_bias water_ocean_beaufort_scale water_ocean_fetch";

static Value Num(double n) { Value v; v.type = Value::Number; v.n = n; return v; }
static Value Str(std::string s) { Value v; v.type = Value::String; v.s = std::move(s); return v; }
static Value List() { Value v; v.type = Value::Array; return v; }
static Value Obj() { Value v; v.type = Value::Object; return v; }
static bool Word(char c) { return isalnum((unsigned char)c) || c == '_'; }
static std::string Lower(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }
static std::string Text(rpf9::Archives& f, const std::string& path) { const auto d = f.Read(path); return std::string(d.begin(), d.end()); }
static std::string Attribute(const std::string& tag, const char* name) {
    const std::string k = std::string(name) + "=\""; const size_t a = tag.find(k); if (a == std::string::npos) return "";
    const size_t b = tag.find('"', a + k.size()); return b == std::string::npos ? "" : tag.substr(a + k.size(), b - a - k.size());
}
// f(name, text) for every <name>text</ with no element inside
template <class F> static void Elements(const std::string& t, F f) {
    for (size_t p = 0; (p = t.find('<', p)) != std::string::npos;) {
        size_t e = p + 1; while (e < t.size() && Word(t[e])) e++;
        if (e == p + 1 || e >= t.size() || t[e] != '>') { p++; continue; }
        const size_t end = t.find('<', e + 1); if (end == std::string::npos) return;
        if (end + 1 < t.size() && t[end + 1] == '/') { f(t.substr(p + 1, e - p - 1), t.substr(e + 1, end - e - 1)); p = end + 2; } else p++;
    }
}

// The modules that hold everywhere and always (group "base" or "weather low", bit 8 of userFlags) and set something we read
static Value Modules(rpf9::Archives& files, const std::vector<std::string>& wanted) {
    const std::string t = Text(files, std::string(kFolder) + "tc_mods_weather_modules.xml"); struct Found { int group, index; Value v; }; std::vector<Found> found;
    auto numbers = [](const std::string& s) { Value a = List(); const char* c = s.c_str(); for (char* e;; c = e) { const double x = strtod(c, &e); if (e == c) break; a.arr.push_back(Num(x)); } return a; };
    for (size_t p = 0; (p = t.find("<modifier", p)) != std::string::npos;) {
        if (p + 9 >= t.size() || !isspace((unsigned char)t[p + 9])) { p++; continue; }
        const size_t e = t.find('>', p), end = t.find("</modifier>", p); if (e != std::string::npos && t[e - 1] == '/') { p = e; continue; }
        if (e == std::string::npos || end == std::string::npos) break; const std::string tag = t.substr(p, e - p), body = t.substr(e + 1, end - e - 1), group = Lower(Attribute(tag, "groupApplyTag")); p = end;
        if (!(atoi(Attribute(tag, "userFlags").c_str()) & 8) || (group != "base" && group != "weather low")) continue;
        Value m = Obj(), axes = List(), at = List(), alpha = List(), v = Obj(); auto take = [&](const std::string& part, bool plain) {
            Elements(part, [&](const std::string& k, const std::string& text) {
                Value n = numbers(text); if (n.arr.empty()) return; if (plain) n.arr.resize(1);       // (value, a second number)
                if (k == "keyframe_t_value") at = n; else if (k == "keyframe_alpha_value") alpha.arr.push_back(n);
                else if (std::find(wanted.begin(), wanted.end(), k) != wanted.end()) { Value* row = nullptr; for (auto& [name, x] : v.obj) if (name == k) row = &x; if (!row) { v.obj.push_back({k, List()}); row = &v.obj.back().second; } row->arr.push_back(n); }
            });
        };
        size_t a = 0; bool any = false; while ((a = body.find("<axis", a)) != std::string::npos) {
            const size_t q = body.find('>', a), z = body.find("</axis>", a); if (q == std::string::npos || z == std::string::npos) break; const std::string x = body.substr(a, q - a), lo = Attribute(x, "input_min"), hi = Attribute(x, "input_max"); any = true;
            Value o = Obj(); o.obj = {{"by", Str(Lower(Attribute(x, "controlValue")))}, {"lo", Num(lo.empty() ? 0 : atof(lo.c_str()))}, {"hi", Num(hi.empty() ? 1 : atof(hi.c_str()))}}; axes.arr.push_back(o); take(body.substr(q + 1, z - q - 1), false); a = z;
        }
        if (!any) take(body, true); if (v.obj.empty()) continue;
        m.obj = {{"name", Str(Attribute(tag, "name"))}, {"axes", axes}, {"t", at}, {"alpha", alpha}, {"v", v}}; found.push_back({group == "base" ? 0 : 1, atoi(Attribute(tag, "localApplyIndex").c_str()), m});
    }
    std::stable_sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.group != b.group ? a.group < b.group : a.index < b.index; }); Value out = List(); for (auto& f : found) out.arr.push_back(std::move(f.v)); return out;
}

// The masks the modules ask for. Where each lies is said by a table that is encrypted: data/weathermaps.bin (tools/make_weathermaps.py)
// has its numbers for those who cannot read it. The pictures are the game's
static Value Masks(rpf9::Archives& files, const std::wstring& names, const Value& modules) {
    struct Row { uint32_t name, tex, ch[4]; float low[4], high[4], box[4], outside[4]; }; static_assert(sizeof(Row) == 88); std::vector<Row> rows;
    try {
        const auto d = files.Read("data/data/weathermaps");
        for (size_t at = 0x50; at + 0xA0 <= d.size(); at += 0xA0) { Row r; float f[34]; memcpy(&r, &d[at], 24); memcpy(f, &d[at + 24], sizeof f); if (!r.name || f[6] != 1 || !(f[22] > f[18])) break; memcpy(r.low, f + 10, 32); r.box[0] = f[18]; r.box[1] = f[19]; r.box[2] = f[22]; r.box[3] = f[23]; memcpy(r.outside, f + 26, 16); rows.push_back(r); }
        if (rows.empty()) throw std::runtime_error("table of weather maps");
    } catch (std::exception&) {
        std::ifstream f(std::filesystem::path(names).parent_path() / L"weathermaps.bin", std::ios::binary); char mark[4]; uint32_t n = 0; Row r;
        if (f.read(mark, 4) && !memcmp(mark, "LWW1", 4) && f.read((char*)&n, 4)) while (n-- && f.read((char*)&r, sizeof r)) rows.push_back(r);
    }
    Value out = List(); if (rows.empty()) return out; rpf9::Entry e; const auto d = files.Read("textures/textures/weathermaps/weathermaps", &e); const auto list = texdict::List(d, e.system);
    std::vector<std::string> asked; for (auto& m : modules.arr) for (auto& a : m["axes"].arr) { const std::string by = a["by"].str(); if (by.find('.') != std::string::npos && std::find(asked.begin(), asked.end(), by) == asked.end()) asked.push_back(by); }
    for (auto& by : asked) for (auto& r : rows) {
        int c = -1; for (int k = 0; k < 4; k++) if (r.ch[k] == rpf9::Joaat(by)) c = k; if (c < 0) continue; const int as = std::string("rgba").find(by.back()) == std::string::npos ? 0 : (int)std::string("rgba").find(by.back());
        for (auto& t : list) if (t.hash == r.tex) {
            const auto p = texdict::Show(d, t); const int s = std::max(1, std::max(p.width, p.height) / 128), w = p.width / s, h = p.height / s; std::string px;
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { int sum = 0; for (int j = 0; j < s; j++) for (int i = 0; i < s; i++) sum += p.rgba[((size_t)(y * s + j) * p.width + x * s + i) * 4 + c]; char b[9]; snprintf(b, sizeof b, "%02x", sum / (s * s)); for (int k = 0; k < 4; k++) px += k == as ? b : "00"; }
            auto four = [](const float* f) { Value a = List(); for (int k = 0; k < 4; k++) a.arr.push_back(Num(f[k])); return a; }; auto moved = [&](const float* f) { float o[4] = {}; o[as] = f[c]; return four(o); };
            Value m = Obj(); m.obj = {{"name", Str(by)}, {"w", Num(w)}, {"h", Num(h)}, {"low", moved(r.low)}, {"high", moved(r.high)}, {"box", four(r.box)}, {"outside", moved(r.outside)}, {"px", Str(px)}}; out.arr.push_back(std::move(m)); break;
        }
        break;
    }
    return out;
}

// Whether it rains in a weather (how much: gpu_fx_heaviness, which its own Rain_Heaviness sets) and how it blows. A few have no rain of their own but are never used without it (the tropical storm): the game adds it
// with a modifier (tc_mods_weather_modifcations.xml, gpu_fx_heaviness: heavy rain 1, rain 0.5, drizzle 0)
static std::vector<std::pair<std::string, double>> Rain(const std::string& list, const std::string& name) {
    std::vector<std::pair<std::string, double>> out; const size_t from = list.find("<weathertypedatas>"); if (from == std::string::npos) return out;
    size_t a = list.find("<name>" + name + "</name>", from); if (a == std::string::npos) return out; const std::string item = list.substr(a, list.find("</item>", a) - a);
    auto value = [&](const char* k) { const size_t p = item.find(std::string("<") + k + " value=\""); return p == std::string::npos ? 0.0 : atof(item.c_str() + p + strlen(k) + 9); };
    const bool own = value("rain") > 0; double least = 1; bool any = false;
    for (size_t p = from; (p = list.find("<dataname>" + name + "</dataname>", p)) != std::string::npos; p++) {
        const std::string use = list.substr(p, list.find("</item>", p) - p); const size_t m = use.find("<modprecipitation>w_mod_precip_"); if (m == std::string::npos) continue;
        const std::string mod = use.substr(m + 18, use.find('<', m + 18) - m - 18); any = true; least = std::min(least, mod.find("heavyrain") != std::string::npos ? 1.0 : mod.find("rain") != std::string::npos ? 0.5 : 0.0);
    }
    const bool added = !own && any && least > 0; out = {{"rain.on", own || added ? 1.0 : 0.0}, {"rain.added", added ? least : -1.0}, {"rain.wind", (value("windmin") + value("windmax")) / 2}, {"rain.angle", value("windangle")}, {"wind.least", value("windmin")}, {"wind.most", value("windmax")}, {"gust.chance", value("windgustschance")},
        {"gust.speed0", value("windgustsspeedmin")}, {"gust.speed1", value("windgustsspeedmax")}, {"gust.time0", value("windgustsdurationmin")}, {"gust.time1", value("windgustsdurationmax")},
        {"gust.up0", value("windgustsfadeinratiomin")}, {"gust.up1", value("windgustsfadeinratiomax")}, {"gust.down0", value("windgustsfadeoutratiomin")}, {"gust.down1", value("windgustsfadeoutratiomax")}}; return out;
}

Value Weathers(rpf9::Archives& files, const std::wstring& namesFile) {
    std::vector<std::string> wanted; for (std::string w = kWanted; !w.empty();) { const size_t s = w.find(' '); wanted.push_back(w.substr(0, s)); w = s == std::string::npos ? "" : w.substr(s + 1); }
    Value out = Obj(), hours = List(), ease = List(), fields = List(), weathers = List();
    const std::string time = Text(files, "common/data/levels/americas/time.xml");
    for (size_t p = 0; (p = time.find("<sample ", p)) != std::string::npos; p++) {
        const std::string tag = time.substr(p, time.find('>', p) - p), h = Attribute(tag, "hour"), i = Attribute(tag, "interpolation_type");
        if (!h.empty() && !i.empty()) { hours.arr.push_back(Num(atoi(h.c_str()))); ease.arr.push_back(Str(i)); }
    }
    for (auto& w : wanted) fields.arr.push_back(Str(w));
    const std::string list = Lower(Text(files, "common/data/levels/americas/weather.xml")); std::vector<std::string> names;
    for (size_t p = 0; (p = list.find("timecycle/w_", p)) != std::string::npos; p++) {
        size_t e = p + 10; while (e < list.size() && Word(list[e])) e++;
        if (list.compare(e, 4, ".xml")) continue;
        const std::string n = list.substr(p + 10, e - p - 10); if (n != "w_calibration" && std::find(names.begin(), names.end(), n) == names.end()) names.push_back(n);
    }
    for (auto& n : names) {
        std::string body; try { body = Text(files, kFolder + n + ".xml"); } catch (rpf9::NotHere&) { throw; } catch (std::exception&) { continue; }       // listed but not in the archives
        const size_t a = body.find("<region name=\"GLOBAL\">"), b = body.find("</region>", a); if (a == std::string::npos || b == std::string::npos) throw std::runtime_error("no GLOBAL region in " + n);
        std::unordered_map<std::string, std::vector<double>> got;
        Elements(body.substr(a, b - a), [&](const std::string& k, const std::string& v) {
            std::vector<double> d; const char* c = v.c_str(); for (char* e;; c = e) { const double x = strtod(c, &e); if (e == c) break; d.push_back(x); } got[k] = std::move(d);
        });
        Value v = List(); for (auto& w : wanted) { Value row = List(); for (double x : got[w]) row.arr.push_back(Num(x)); if (row.arr.size() == hours.arr.size()) v.arr.push_back(std::move(row)); }
        if (v.arr.size() != wanted.size()) continue;
        std::string title = n.substr(2); std::replace(title.begin(), title.end(), '_', ' '); if (!title.empty()) title[0] = (char)toupper((unsigned char)title[0]);
        Value vars = Obj(); if (const size_t q = body.find("<High_Level_Vars>"), z = body.find("</High_Level_Vars>"); q != std::string::npos && z != std::string::npos && z > q)
            Elements(body.substr(q, z - q), [&](const std::string& k, const std::string& x) { vars.obj.push_back({Lower(k), Num(atof(x.c_str()))}); });
        for (auto& [k, x] : Rain(list, n.substr(2))) vars.obj.push_back({k, Num(x)});
        Value w = Obj(); w.obj = {{"name", Str(title)}, {"vars", std::move(vars)}, {"v", std::move(v)}}; weathers.arr.push_back(std::move(w));
    }
    if (weathers.arr.empty()) throw std::runtime_error("no weathers");
    out.obj = {{"hours", hours}, {"ease", ease}, {"fields", fields}, {"weathers", weathers}}; Value mods = Modules(files, wanted), masks = Masks(files, namesFile, mods); out.obj.push_back({"modules", std::move(mods)}); out.obj.push_back({"masks", std::move(masks)}); return out;
}

using Settings = std::vector<std::pair<std::string, double>>;
static void Put(Settings& s, const std::string& k, double v) { for (auto& x : s) if (x.first == k) { x.second = v; return; } s.push_back({k, v}); }

Value Modifiers(rpf9::Archives& files, const std::wstring& names, const std::vector<uint32_t>& wanted) {
    std::vector<rpf9::Archives::Row> list;
    for (auto& r : files.All({-1}, names, "common")) { const std::string p = Lower(r.path); if (!p.compare(0, strlen(kFolder), kFolder) && p.find("mods") != std::string::npos && p.size() > 4 && !p.compare(p.size() - 4, 4, ".xml")) list.push_back(std::move(r)); }
    std::sort(list.begin(), list.end(), [](auto& a, auto& b) { return a.path < b.path; });
    std::unordered_map<uint32_t, std::pair<std::string, std::string>> rows;
    for (auto& r : list) {
        const auto d = files.Read("common", r.e); const std::string t(d.begin(), d.end());
        for (size_t p = 0; (p = t.find("<modifier", p)) != std::string::npos;) {
            const size_t e = t.find('>', p); if (e == std::string::npos) break;
            const std::string tag = t.substr(p, e - p), name = Attribute(tag, "name"); if (!isspace((unsigned char)t[p + 9]) || name.empty()) { p++; continue; }
            if (tag.back() == '/') { rows[rpf9::Joaat(name)] = {name, ""}; p = e; continue; }
            const size_t end = t.find("</modifier>", e); if (end == std::string::npos) break;
            rows[rpf9::Joaat(name)] = {name, t.substr(e + 1, end - e - 1)}; p = end;
        }
    }
    // what a modifier sets: first the modifiers it lists, then its own. Settings that change with the season (<axis>) are left out
    auto flat = [&](auto& self, uint32_t h, std::vector<uint32_t> above) -> Settings {
        Settings out; auto it = rows.find(h); if (it == rows.end() || std::find(above.begin(), above.end(), h) != above.end()) return out;
        above.push_back(h); std::string body = it->second.second;
        Elements(body, [&](const std::string& k, std::string v) {
            if (k != "item") return; const char* ws = " \t\r\n"; const size_t a = v.find_first_not_of(ws); if (a == std::string::npos) return; v = v.substr(a, v.find_last_not_of(ws) - a + 1);
            for (auto& [n, x] : self(self, rpf9::Joaat(v), above)) Put(out, n, x);
        });
        for (size_t a; (a = body.find("<axis")) != std::string::npos;) { const size_t b = body.find("</axis>", a); if (b == std::string::npos) break; body.erase(a, b + 7 - a); }
        Elements(body, [&](const std::string& k, const std::string& v) {
            if (k[0] < 'a' || k[0] > 'z') return; size_t a = 0; while (a < v.size() && isspace((unsigned char)v[a])) a++;
            size_t e = a + (a < v.size() && v[a] == '-'); const size_t digits = e; while (e < v.size() && (isdigit((unsigned char)v[e]) || v[e] == '.')) e++;
            if (e != digits && v.find_first_not_of("-0123456789. ", e) == std::string::npos) Put(out, k, strtod(v.substr(a, e - a).c_str(), nullptr));
        });
        return out;
    };
    Value mods = List();
    for (uint32_t h : wanted) if (auto it = rows.find(h); it != rows.end()) {
        Value v = Obj(), m = Obj(); for (auto& [k, x] : flat(flat, h, {})) v.obj.push_back({k, Num(x)});
        m.obj = {{"hash", Num(h)}, {"name", Str(it->second.first)}, {"v", std::move(v)}}; mods.arr.push_back(std::move(m));
    }
    Value out = Obj(); out.obj = {{"mods", std::move(mods)}}; return out;
}
}
