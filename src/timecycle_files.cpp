#include "timecycle_files.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace timecycle_files {
using json::Value;
static const char* const kFolder = "common/data/timecycle/";
// the settings the world view reads (sky.cpp names the same ones; scripts/openvi_timecycle.py has the same list)
static const char* const kWanted =
    "light_dir_col_r light_dir_col_g light_dir_col_b light_dir_mult "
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
    "local_atmosphere_fog_density local_atmosphere_fog_height local_atmosphere_fog_falloff local_atmosphere_haze_phase_anisotropy";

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

Value Weathers(rpf9::Archives& files) {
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
        Value w = Obj(); w.obj = {{"name", Str(title)}, {"v", std::move(v)}}; weathers.arr.push_back(std::move(w));
    }
    if (weathers.arr.empty()) throw std::runtime_error("no weathers");
    out.obj = {{"hours", hours}, {"ease", ease}, {"fields", fields}, {"weathers", weathers}}; return out;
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
