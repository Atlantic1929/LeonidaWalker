// The vehicles of the game as its metadata describes them: the models, their looks (lists of parts), what can be bolted on, and the table of
// 256 materials that gives every corner of them its colour. See docs/TECHNICAL.md, "Vehicles".
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "lamps.h"
#include "native_mesh.h"
#include "raw_models.h"
#include "special.h"
#include "stickers.h"
#include "world_index.h"

namespace garage {

enum : uint32_t { SLOT_RIMS = 0x5FBD8E4D, SLOT_RIMS_REAR = 0xCD3C05E8, SLOT_TYRES = 0x85BE39BE, SLOT_TYRES_REAR = 0xCDAD26D9, SLOT_CALIPERS = 0xE2F7859B, SLOT_CALIPERS_REAR = 0xC98DBEA6, SLOT_DISCS = 0x814A6407, SLOT_DISCS_REAR = 0xEE557CC2, SLOT_PLATES = 0xA239AC32, SLOT_PLATE_BASE = 0xE6190438, SLOT_CHASSIS = 0xD418625E };

struct Region { uint32_t name = 0; int depth = 0; std::vector<uint8_t> numbers; };             // material numbers with a name; a deeper one is a smaller area
struct Link { uint32_t region = 0, finish = 0, sets = 0; float order = 0; };                     // gives a region a finish; sets: 1 colour, 4 coat, 8 surface, 16 how worn
struct Finish {
    uint32_t key = 0, kind = 0; uint64_t colour = 0, coat = 0, surface = 0; bool paint = false; int worn = -1;  // 0: does not say; kind: which of `others` of the same key counts
    std::vector<std::pair<uint32_t, uint64_t>> others;
};
struct Choice { uint32_t when = 0, also = 0, component = 0; };                                  // a component that depends on something
struct Wheels { uint32_t axle = 0; bool add = false; float rim = 0, radius = 0, width = 0, spacing = 0; };      // for an axle (0xEF63F093 all, 0x49129242 front, 0xED62EA69 rear, 0x6D54E66C middle); rim: its radius as a share of the wheel's; the others metres; add: on top of what is there
struct Seat { uint32_t bone = 0; float turn[4] = {0, 0, 1, 0}; bool mirror = false; };      // how a wheel's model sits on a bone: axis and angle, then mirrored across
struct Light { uint32_t name = 0, bone = 0, variant = 0; uint64_t kind = 0; float turn[4] = {0, 0, 0, 1}, at[3] = {}; };      // a lamp: of a kind (an archetype of am_lights_proxy) and one of its variants, on a bone
struct Stuck { uint32_t collection = 0, name = 0, art = 0; };                                    // a sticker: its place, its picture
struct Dirt { float dirt = 0, rain = 0, wet = 0, wetLine = 0, mud = 0; uint32_t colour = 0; bool coloured = false; };      // 0 to 1; wetLine: how low down it stays wet; colour: red in the lowest byte
struct DirtRules { std::map<std::string, float> n; float colour[3] = {0.2f, 0.16f, 0.13f}; float operator()(const char* name) const { auto i = n.find(name); return i == n.end() ? 0 : i->second; } };
struct Writing { uint32_t board = 0, font = 0, colour = 0; int digits = 0; std::string text, before, after; float size = 1, spacing = 0, x = 0, y = 0; bool left = false; };      // on a board of a sign mesh: a boat's name, a number (drawn by lot) between two strings; colour: red in the lowest byte
struct Effect { std::vector<uint64_t> adverts; float change[2] = {3, 5}; std::vector<Writing> writings; std::vector<std::pair<uint32_t, uint32_t>> inks; uint32_t plate = 0; std::array<uint64_t, 3> tyre{}; bool dirty = false; Dirt dirt;  std::string number; std::vector<Stuck> stickers, liveries; std::vector<std::pair<uint32_t, uint32_t>> tints; std::vector<uint32_t> lights; std::vector<Light> lamps; std::vector<Seat> seats; std::vector<uint32_t> brings, hides; std::vector<Wheels> wheels; std::vector<Region> regions; std::vector<Link> links; std::vector<Finish> finishes; std::vector<Choice> choices; };
struct Component { uint64_t model = 0; uint32_t bone = 0, kind = 0; std::vector<uint32_t> hides; };      // bone: what it hangs on; hides: bones of the body whose share it replaces
struct Part { uint32_t slot = 0, label = 0; std::vector<uint32_t> components, effects; };
struct Preset { uint32_t name = 0, vehicle = 0; uint8_t sample[3] = {}; std::vector<uint32_t> parts; };
struct Row { uint64_t colour = 0, coat = 0; }; struct Under { uint64_t surface = 0, shine = 0; };
struct Kit { std::vector<Row> rows; std::vector<Under> under; float tiles = 1; };      // tiles: how often pictures repeat on this vehicle (more on a big one)

struct Vehicle {
    std::string name, kind;                     // kind: the folder it is in
    uint32_t hash = 0; float rim[2] = {};       // radius of the front and the rear rims, metres
    std::vector<uint32_t> presets, mods;        // places in Library::presets; names of parts
};

struct Library {
    std::vector<Vehicle> vehicles;              // by kind, then by name
    std::vector<Preset> presets;
    std::unordered_map<uint32_t, Part> parts; std::unordered_map<uint32_t, Component> components; std::unordered_map<uint32_t, Effect> effects;
    std::unordered_map<uint64_t, Kit> kits; std::unordered_map<uint32_t, std::string> slots;      // what the game calls a slot
    std::unordered_map<uint64_t, std::string> models;      // path of a model by the hash of its name
    #pragma pack(push, 4)
    struct Ray { Lamp lamp; float cut[8][5]; uint64_t beam; };
#pragma pack(pop)
    struct Kind { std::string name; std::map<uint32_t, std::vector<Ray>> variants; }; std::unordered_map<uint64_t, Kind> lights;      // what a lamp gives, in the space of its bone
    std::unordered_map<uint32_t, uint32_t> tints;         // of glass: what it swallows (red in the lowest byte), then what it scatters; 0: its own
    Places places; std::unordered_map<uint32_t, Art> arts; std::unordered_map<uint32_t, Livery> liveries; std::unordered_map<uint32_t, PlateKind> plates; std::unordered_map<uint32_t, PlateStyle> plateStyles; std::unordered_map<uint32_t, PlatePattern> platePatterns;       // of stickers
    DirtRules dirtRules; special::Paints paints;
    std::vector<uint32_t> Whole(const std::vector<uint32_t>& parts) const;      // with the parts that these bring along, where their slot is free
    std::string Near(uint64_t model) const;     // the path of its finest version, "" if the game has none
    std::string Near(const std::string& name) const;
};
std::shared_ptr<Library> Load(rpf9::Archives& a, const world_index::Paths& p, std::atomic<int>* progress);      // progress: files read, files; throws

// What to draw: a model, where, and what of it
struct Item {
    std::string path; uint32_t part = 0, slot = 0; float m[12];
    std::vector<uint16_t> without;              // bones left out
    std::string sign; bool turning = false;     // what is written on its boards (JSON); rotors and propellers as they look while they turn
    bool rear = false; float radius = 0, rim = 0, across = 1, wider = 0;       // a wheel: outer radius, the rim's (0: none)
};
struct Shining { std::string kind; Lamp lamp; std::vector<float> cuts; uint64_t beam = 0; };      // a lamp in the vehicle's space, the planes that stop its light (5 numbers each), the picture it throws; kind: "headlight", "headlight high", "brakelight" ..
struct Built { std::vector<Shining> lamps; std::vector<Item> items; std::vector<raw::Bone> bones; std::vector<std::string> notes; };
Built Assemble(NativeMeshes& meshes, const Library& lib, const Vehicle& v, const std::vector<uint32_t>& parts);      // reads the body's skeleton; throws

// What its glass is tinted with, by area: 0 front windscreen, 1 front side windows, 2 rear windscreen, 3 rear side windows, 4 front lamps, 5 rear lamps, 6 and 7 indicators
std::array<uint32_t, 16> Tints(const Library& lib, const std::vector<uint32_t>& parts);

std::vector<Sticker> Stickers(const Library& lib, const std::vector<uint32_t>& parts);      // in the order they lie on each other
std::vector<float> DirtRows(const Library& lib, const Dirt& d, float tiles);      // 26 x 4 numbers, as src/shaders/world/dirt.hlsl wants them
bool DirtOf(const Library& lib, const std::vector<uint32_t>& parts, Dirt& out);      // false: the look does not say, the game draws lots
std::vector<uint64_t> Adverts(const Library& lib, const std::vector<uint32_t>& parts, float (&change)[2]);      // what a taxi's screen shows in turn; each for so many seconds, at least and at most
void TyrePictures(const Library& lib, const std::vector<uint32_t>& parts, std::array<uint64_t, 3> (&out)[2][2]);      // [rear][wall]: where on the colours, gloss, relief; 0: the tyre's own
Plate NumberPlate(const Library& lib, const std::vector<uint32_t>& parts);      // the number nobody chose: always the same one
bool Liveries(const Library& lib, const std::vector<uint32_t>& parts, Worn& out);      // false: none

// every vehicle with its first look, put together and read: what is missing, a line each, into a file
int Check(const world_index::Paths& paths, const std::wstring& out);

// The 256 materials, 40 numbers each, as cbuffer V of the shader takes them. own: a colour (sRGB) for the main paint instead of its own, or null
std::vector<float> Materials(const Library& lib, const Vehicle& v, const std::vector<uint32_t>& parts, const float* own, float* main = nullptr, const Worn* livery = nullptr, const Dirt* dirt = nullptr, int worn = -1);      // main: what the main paint is (sRGB)
}
