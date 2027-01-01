// The whole map's index made by the program itself: entities, instances, grass, sign texts, interiors with their rooms, and lamps, all
// from one pass over the map files. What the scripts openvi_world.build_all, openvi_interiors and openvi_lights do in three.
#pragma once
#include <atomic>
#include <map>
#include <string>
#include <vector>

#include "reply.h"

namespace world_index {
struct Progress { std::atomic<int> done{0}, all{0}, part{0}; std::atomic<bool> stop{false}; };
struct Paths { std::wstring game, toc, names, cache; };        // names: OpenVI's data/rpf9_names.tsv; cache: ~/.cache/openvi/world
struct Lights { std::vector<uint8_t> data; size_t lights = 0, cuts = 0; };
struct Far { float pos[3]; uint32_t rgb; float power; uint32_t bits, pace, way; };       // a lamp seen from far; rgb: a the number of its direction, 255 all round; bits: hours, class << 24;
                                              // how it blinks: speed and delay, row and pattern << 16 (halves, a whole number)
// The windows seen from far (map member 0xccc6411f): each a flat picture out of an atlas, in groups that are switched together
struct Window { float pos[3]; uint16_t edge[6]; uint32_t group, flags; };              // middle; two edges (halves); flags: the game's, the cell of the atlas in bits 16 - 23
struct WindowGroup { float mid[3], reach[6], lo[3], hi[3]; uint32_t seed; int32_t type; uint32_t first, count; };       // reach: of each level of detail; type: -1 always on
struct WindowState { uint32_t minute, spread; float light; uint32_t rgb; };             // from this minute on, each window at its own time within the spread
struct Windows { std::vector<Window> list; std::vector<WindowGroup> groups; std::vector<uint32_t> types; std::vector<WindowState> states; };      // types: first state of each, and the end
// What the game's scripts switch on and off: whole map files that belong to a named group (intact, burnt ..), and sets of furniture in rooms
struct Span { enum Of : uint32_t { Entity, Instance, Grass, Lamp, FarLamp, Windows, Effect, Bulb, Room, Set } of; uint32_t first, count, group; };      // Entity: the map's, then the
                                              // interiors'; Set: in native_all.sets, its group the set's name; group: a place in names
struct Groups { std::vector<uint32_t> hashes; std::vector<std::string> names; std::vector<Span> spans; size_t scripts = 0;
                std::vector<uint8_t> start; std::vector<std::string> layers;      // of each: there in a new game; the layers whose places have it
                uint8_t Mark(const Span& s) const { return s.group < start.size() && start[s.group] ? 2 : 1; } };      // 1: a script's that is not there, 2: one that is (from the start, or by the states chosen)      // names: empty where unknown; scripts: how many are map groups
// A place with states, one of which holds: each loads some groups and drops others
struct Spot {
    struct State { std::string name, what; std::vector<uint32_t> on, off; };      // what: models it brings; on, off: places in Groups::names
    std::string name, layer; float at[3] = {}; bool active = false; int first = 0; std::vector<State> states;       // active: its layer loads by itself; first: the default state
};
struct Rooms { std::vector<float> rows; std::vector<uint32_t> names; };          // 18 floats, 3 hashes each (openvi_interiors.rooms)

std::string Stamp(const Paths& p);           // changes with the game's archives
// What is in the cache if it was made from these game files; else nothing (ok == false)
Reply Kept(const Paths& p);
// Makes the index and its files. Throws. threads: 0: all but two of the processor's
Reply Build(const Paths& p, Progress* progress = nullptr, int threads = 0);
bool ReadLights(const Paths& p, Lights& out);
bool ReadFar(const Paths& p, std::vector<Far>& out);
bool ReadWindows(const Paths& p, Windows& out);
bool ReadGroups(const Paths& p, Groups& out);
bool ReadPlaces(const Paths& p, std::vector<Spot>& out);
// Which groups are there with the places in these states (place -> state; the others in their default one)
std::vector<uint8_t> InStates(size_t groups, const std::vector<Spot>& places, const std::map<int, int>& chosen);
bool ReadRooms(const Paths& p, Rooms& out);
// The lights that the archetypes of one file name as variants, in their own space: archetype -> variant -> as bytes: a Lamp (render/lamps.h; planes: how many),
// eight planes that stop its light (normal, distance, how soft), the picture its light makes (u64)
std::map<uint64_t, std::map<uint32_t, std::vector<uint8_t>>> LightKinds(const std::vector<uint8_t>& file, size_t system);
}
