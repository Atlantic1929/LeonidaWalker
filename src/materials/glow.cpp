// What glows by itself: lamps, neon, lit signs, screens
#include "part_maker.h"

#include <algorithm>
#include <cmath>

using namespace hash;

void PartMaker::Glow() {
    if (shader == VEHICLE_ADVERTS) part.set("advert", Yes(true));
    const bool glowPlain = In(shader, GLOW_IS_PLAIN), glowSign = In(shader, GLOW_IS_SIGN);
    if (!part.has("layers") && !part.has("water") && !part.has("flow") && hasUV && (has(GLOW_MAP) || glowPlain || glowSign)) {
        json::Value map;
        if (glowPlain && has(DIFFUSE)) { map = Hex(id(DIFFUSE)); glow = s.get(GLOW_PLAIN[1], {1, 1, 1}); Add(glow, {s.one(GLOW_PLAIN[0], 0), 1, 1, 1, 0, 0, 1, 0, -1}); }
        else if (glowSign && part.has("diffuse")) { map = part.v["diffuse"]; glow = {1, 1, 1, std::min(s.one(GLOW_SIGN, 0), 2000.0), 1, 1, 1, 0, 0, 1, 0, -1}; }
        else if (s.find(GLOW_colour) && has(GLOW_MAP)) {
            map = Hex(id(GLOW_MAP)); glow = s.get(GLOW_colour); glow.resize(std::min<size_t>(glow.size(), 3)); glow.push_back(s.one(GLOW_strength, 0));
            Vals p = s.get(GLOW_power, {1, 1, 1}); p.resize(std::min<size_t>(p.size(), 3)); Add(glow, p); Add(glow, {s.one(GLOW_view, 0), nearbyint(s.one(GLOW_uv, 0))});
            Vals t = s.get(GLOW_turn, {1, 0}); t.resize(std::min<size_t>(t.size(), 2)); Add(glow, t); glow.push_back(s.one(GLOW_day, -1));
            if (const Stream* c = Wide(g.get(COLOUR1), 3); c && tint.empty()) {      // the second vertex colour is the light's: neon tubes, rooms behind windows
                tint.assign(n * 4, 255); for (size_t i = 0; i < n; i++) for (int k = 0; k < 3; k++) tint[i * 4 + k] = Byte(c->at(i, k));
                if (std::all_of(tint.begin(), tint.end(), [](uint8_t v) { return v == 255; })) tint.clear(); else part.set("glowtint", Yes(true));
            }
            if (glow.size() == 12 && In(shader, GLOW_SCREEN_SHADERS) && has(GLOW_SCREEN) && g.get(UV1)) {
                glow[8] = 2; part.set("glowscreen", Hex(id(GLOW_SCREEN)));
                if (has(GLOW_OVER) && g.get(UV2)) {
                    Vals v = s.get(GLOW_OVER_SPEED, {0, 0}); v.resize(2); v.push_back(nearbyint(s.one(GLOW_OVER_MODE, 0)));
                    part.set("glowover", Hex(id(GLOW_OVER))); part.set("glowslide", Nums(v));
                }
            }
        }
        if (!glow.empty()) {
            if (glow.size() != 12) throw NotHere("glow constants");
            if (std::all_of(glow.begin(), glow.end(), [](double v) { return std::isfinite(v); }) && std::max(glow[3], glow[11]) > 0) { part.set("glowmap", map); part.set("glow", Nums(glow)); } else glow.clear();
        }
    }
}
