// Model textures from the data/ttdb/*.ttpf atlases.
// Shaders in RPF9 drawables refer to their textures by a 64-bit hash; the same hash is in the ETPF hash
// list at the end of each .ttpf. The index (hash -> file, texture) is built once in the background, then
// textures are decoded on a worker thread and uploaded to the GPU (with mips) on the main thread.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct ID3D11ShaderResourceView;

namespace atlas {

enum State { Off, Scanning, Ready, Failed };

void Start(const std::wstring& gameDir);      // scans <game>/data/ttdb; does nothing if already scanned there
void Shutdown();
State state();
size_t textureCount();
int fileCount();
std::string error();

// textures the game keeps once although they have several names: pairs of (id asked for, id in an atlas)
void SetSame(const uint64_t* pairs, size_t count);

bool Has(uint64_t hash);                      // in the index (only meaningful when Ready)
bool Srgb(uint64_t hash);                     // stored as colours to be seen (sRGB), not as plain values
std::string Where(uint64_t hash);             // "vehicles\ttdb_vehicles.ttpf #402 (2048x2048 BC7)" or ""

// Asks for a texture; returns its view once decoded and uploaded, else nullptr.
// failed is set when it is not in the index or cannot be decoded.
// Call it every frame a texture is drawn: textures not asked for in the last ~2 seconds may be evicted
// when the cache is over its budget, so never keep the returned pointer across frames.
// alpha: 0 opaque, 1 cut-out (mostly 0 or 255: leaves, grilles), 2 soft (decals, stains, puddles),
// 3 placeholder (tiny solid black: the part's real image is not in its diffuse slot)
ID3D11ShaderResourceView* Get(uint64_t hash, bool* failed = nullptr, int* alpha = nullptr);
// a material map (r metalness, g roughness) at 128 texels; none is returned, and nothing kept, where no texel is metal
// (none is set then, failed too when there is no such texture)
ID3D11ShaderResourceView* Metal(uint64_t hash, bool* failed, bool* none);
// the alpha of a texture, 256 x 256 whatever its shape, for the shadow rays. Asks for it; true once it is there (failed: there is none)
bool Mask(uint64_t hash, std::vector<uint8_t>* out, bool* failed);
// the 8 x 8 pictures of a plant far away for the shadow rays: coverage and coverage x depth, 512 x 512 x 2 bytes; wide: width by height. As Mask
bool PlantMask(uint64_t hash, std::vector<uint8_t>* out, float* wide, bool* failed);
void DropMask(uint64_t hash);        // taken: need not be kept
// What the next Get calls are for: its distance (m) and its size on the screen (pixels). As in the game, a texture comes small
// first (its last mips, stored together in front of it), all of those before any large one, nearest first; then again at the size
// the screen needs. A texture may cover a thing several times or in part, so kSpare times its pixels are asked for.
void SetPriority(float distance, float pixels = 1e9f);
void KeepMips(uint64_t hash);        // from now on this texture keeps the file's own small versions (else: averages of the large one)
void AsNormal(uint64_t hash);        // from now on only this texture's red and green are used (a normal map)
struct Traffic { size_t sent = 0; int uploads = 0, again = 0, dropped = 0; };     // since the last call (testing aid)
Traffic TakeTraffic();
ID3D11ShaderResourceView* GetFrom(uint64_t hash, int side, bool* failed = nullptr);     // Get, but nothing before it is this large (or as large as it gets)
ID3D11ShaderResourceView* GetWhole(uint64_t hash, bool* failed = nullptr);     // Get for lookup images: never the small version
void Poll();                                  // main thread: uploads decoded textures
bool Busy();                                  // still decoding requested textures
ID3D11ShaderResourceView* Ramps();            // the vehicles' colour ramps: 8 layers of 256 rows (sRGB), null until decoded
ID3D11ShaderResourceView* Cube(uint64_t hash);      // six pictures around a point (colours come linear), null until decoded or where there is none
// The pictures lamps throw, one layer each of 256 x 256 in this order, linear and brighter than 1 where the file is; null until decoded. One list at a time
ID3D11ShaderResourceView* Beams(const std::vector<uint64_t>& which);
ID3D11ShaderResourceView* Grain();            // the vehicles' own (64 layers): dust, mud, leather
ID3D11ShaderResourceView* Detail();           // the game's close-up detail array (32 layers), null until decoded
void Clear();                                 // drops every uploaded texture
size_t GpuBytes();
size_t Short();             // bytes the textures hold beyond the room the card has for them: others should let go of what they do not use
std::string Kinds();         // testing aid: count and MB on the card per format (as stored in the file > as sent) and size
// textures asked for so far: on the GPU, failed to decode, not in any atlas
void Counts(int& ready, int& bad, int& missing);

} // namespace atlas
