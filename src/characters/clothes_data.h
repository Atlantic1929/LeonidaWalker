// What the people of the game wear: the "character kits" (every garment, hair, head ... with its model, textures and cloth), the outfits
// made of them, and the cloths' definitions. See docs/TECHNICAL.md, "Clothes".
#pragma once
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "pres.h"
#include "rpf9.h"
#include "world_index.h"

namespace clothes {

constexpr uint32_t BASE = 0x44E21C90;                    // the state "base"
constexpr uint32_t UNTINTED = 0xFCEF23E3;                // the palette of what already has its colours

struct Look { uint32_t state = 0, pad = 0; uint64_t model = 0, colour = 0, normal = 0; };
struct Kit { uint32_t name = 0, parent = 0, category = 0, preset = 0, gender = 0, palette = 0, first = 0, count = 0; uint8_t tint[4] = {255, 255, 255, 0}; uint32_t dyes = 0, dye = 0, gloss = 0, usual = 0, shave = 0, mix = 0, own = 0; };      // first, count: its looks; dyes: the category (hair, brows ...) it gives the colour dye; gloss: a material of strands; usual: the colour the game's shops show it in
struct Outfit { uint32_t name = 0; bool person = false; std::vector<std::pair<uint32_t, uint32_t>> parts; };        // parts: a kit's or another outfit's name, and its state; person: a whole character

struct Kits {
    std::vector<Kit> kits; std::vector<Look> looks; std::vector<Outfit> outfits;
    std::unordered_map<uint32_t, uint32_t> at, outfitAt;
    void Link();
    const Kit* Find(uint32_t name) const { auto i = at.find(name); return i == at.end() ? nullptr : &kits[i->second]; }
    void Read(const pres::File& f, bool withOutfits);        // adds what is not there yet
};

struct Model { uint64_t hash; std::string path; std::string name() const { return path.substr(path.rfind('/') + 1); } };

struct Library {
    Kits all;                                                // every kit of the game (no outfits)
    std::vector<Model> models; std::unordered_map<uint64_t, uint32_t> modelAt;
    std::vector<std::string> people;                         // the kit files' names
    const Model* Find(uint64_t hash) const { auto i = modelAt.find(hash); return i == modelAt.end() ? nullptr : &models[i->second]; }
};
std::shared_ptr<Library> Load(rpf9::Archives& a, const world_index::Paths& p, std::atomic<int>* progress);      // progress: two numbers, files read and files; kept beside the world's index; throws
std::shared_ptr<Kits> Person(rpf9::Archives& a, const std::string& name);                                 // one kit file with its outfits; throws

// The look of a kit in a state, with what it leaves to its parents; the base state or any other if it has none like that. No model: nothing to show
std::vector<uint32_t> StatesOf(const Kits& all, const Kit& k);        // the states that have a model of their own (hood up, tucked in, open ...), the base state first
Look LookOf(const Kits& own, const Kits& all, const Kit& k, uint32_t state);

// ------------------------------------------------------------ cloth, as the game's shader takes it
struct Tones { float low[4], mid[4], high[4]; };             // of one colour, linear: at the bottom, the middle and the top of the weave; mid's alpha: how strong
struct Pattern { float u[4], v[4]; Tones face, back; };      // u, v: rows of the matrix; u's w: flags; v's w: weight
struct ClothSlot { float weaveU[4], weaveV[4]; Tones face, back; Pattern pattern[4]; float shade[4]; };      // weaveU's w: 1 if there is a weave; shade: power, how much it darkens, how much it is worn, 0
struct Cloth {
    ClothSlot slot[8]; float all[4];                         // all: how much of the second face, 1: the first pattern is a print, middle of the shade, of the wear
    uint64_t weave[8] = {}, pattern[8][4] = {};              // textures
    float swatch[3] = {0.6f, 0.6f, 0.6f};                    // about the garment's colour (sRGB)
    bool found = false;
};
class Cloths {
public:
    void Read(rpf9::Archives& a);                            // throws
    std::map<uint32_t, std::vector<uint8_t>> tints;           // the game's tables of tints by name: 256 rows of 64 colours (sRGB, RGBA)
    Cloth Make(uint32_t preset) const;
private:
    std::vector<uint8_t> bytes_; std::unique_ptr<pres::File> f_; std::unordered_map<uint32_t, pres::Obj> garments_, fabrics_, weaves_;
};
}
