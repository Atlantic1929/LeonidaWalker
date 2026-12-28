// The whole map's index made by the program itself: entities, instances, grass, sign texts, interiors with their rooms, and lamps, all
// from one pass over the map files. What the scripts openvi_world.build_all, openvi_interiors and openvi_lights do in three.
#pragma once
#include <atomic>
#include <string>

#include "reply.h"

namespace world_index {
struct Progress { std::atomic<int> done{0}, all{0}, part{0}; std::atomic<bool> stop{false}; };
struct Paths { std::wstring game, toc, names, cache; };        // names: OpenVI's data/rpf9_names.tsv; cache: ~/.cache/openvi/world
struct Lights { std::vector<uint8_t> data; size_t lights = 0, cuts = 0; };
struct Far { float pos[3]; uint32_t rgb; float power; uint32_t bits, pace, way; };       // a lamp seen from far; rgb: a the number of its direction, 255 all round; bits: hours, class << 24;
                                              // how it blinks: speed and delay, row and pattern << 16 (halves, a whole number)
struct Rooms { std::vector<float> rows; std::vector<uint32_t> names; };          // 18 floats, 3 hashes each (openvi_interiors.rooms)

std::string Stamp(const Paths& p);           // changes with the game's archives
// What is in the cache if it was made from these game files; else nothing (ok == false)
Reply Kept(const Paths& p);
// Makes the index and its files. Throws. threads: 0: all but two of the processor's
Reply Build(const Paths& p, Progress* progress = nullptr, int threads = 0);
bool ReadLights(const Paths& p, Lights& out);
bool ReadFar(const Paths& p, std::vector<Far>& out);
bool ReadRooms(const Paths& p, Rooms& out);
}
