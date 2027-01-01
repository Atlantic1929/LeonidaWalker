// Stickers on vehicles: pictures laid on numbered panels of the model. Which picture goes where stands in the vehicle metadata, where that
// place is on the model's unfolded sheets in data/data/sticker_layout_presets. See docs/TECHNICAL.md, "Vehicles".
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

struct WorldPart;
namespace garage {
struct Place {                                          // the middle of a picture on a sheet is 0.5 - shift, its size 1 / scale
    int sheet = 0; float scale[2] = {1, 1}, shift[2] = {}, turn = 0; std::vector<uint8_t> panels;       // sheet: 1 to 4, a set of texture coordinates; turn: degrees
};
using Places = std::map<std::pair<uint32_t, uint32_t>, Place>;      // by collection and name
Places ReadPlaces(const std::vector<uint8_t>& file);               // throws

struct Art { uint64_t picture = 0, gloss = 0; uint32_t colours[3] = {}; bool tinted = false; };    // tinted: red, green and blue of the picture say how much of each colour there is; gloss: metalness, roughness (0: what it lies on)
struct Sticker { const Place* place; const Art* art; };

// A livery: new paint over the panels, by two masks that lie on each other. Red says how strongly, blue which of 16 paints (x 16), green where between that paint's three colours
struct Livery {
    struct Mask { uint64_t picture = 0; bool whole = false; uint32_t paint = 0, show = 0, blend = 0; float scale = 1; };      // no picture and whole: its first paint everywhere. A bit a paint: it is laid, the colour picture shows, its colours run into each other
    Mask under, over; uint32_t hidesPaint = 0, hidesPicture = 0, high = 0;                            // a bit a paint of the upper mask: it hides the lower one's paint, its picture; it is laid only where the mask is high
    uint64_t picture = 0; float scale = 1;
    struct Coat { uint64_t colour = 0, coat = 0, surface = 0; }; Coat paints[32][3];                  // 16 of the lower mask, 16 of the upper
};
struct Worn { const Livery* livery[2] = {}; const Place* at[2] = {}; };      // what a vehicle wears: its paint job, and a livery over it

// Puts a livery on a part: where it lies (uv1 and uv2, tint), its textures (livery[]) and numbers (terrain[])
void Wear(WorldPart& p, const Worn& w);

// A number plate: its picture, and letters out of a sheet of 16 x 4 (0 to 9, A to Z) whose red is how far inside a letter a place is
struct PlateStyle { float box[4] = {0, 0, 1, 1}, cells[2] = {8, 1}, edge[2] = {}; uint32_t ink = 0, rim = 0; bool rimmed = false; };      // edge: from where there is anything, and the letter itself after its rim
struct PlateKind { uint64_t picture = 0, relief = 0, letters = 0, lettersRelief = 0; uint32_t style = 0, pattern = 0; };
using PlatePattern = std::vector<std::pair<char, char>>;       // of a number nobody chose: from, to
struct Plate { const PlateKind* kind = nullptr; const PlateStyle* style = nullptr; std::string text; };
bool Lettered(const WorldPart& on, const Plate& plate, WorldPart& out);

// What of a part lies under a sticker, as a part of its own to be drawn over it; false: nothing
bool Stick(const WorldPart& on, const Sticker& s, WorldPart& out);
}
