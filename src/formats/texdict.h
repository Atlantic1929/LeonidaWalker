// Texture dictionaries (resource type 5): their list, the pixels put into rows (the console's SW_4KB_S tiling), and pictures to look at.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace texdict {
struct Texture { std::string name; uint32_t hash = 0; int width = 0, height = 0, depth = 0, levels = 1, dxgi = 0; std::string kind; size_t pixels = 0; };      // kind: 2d, array, cube, 3d
struct Picture { int width = 0, height = 0; std::vector<uint8_t> rgba; };
std::vector<Texture> List(const std::vector<uint8_t>& d, uint32_t system);
// one size of one slice (3d: all its slices one after the other), rows without gaps
std::vector<uint8_t> Read(const std::vector<uint8_t>& d, const Texture& t, int slice = 0, int level = 0);
// the same for pixels without a dictionary (one level): w x h x d values of so many bytes; thick: the tiling of 3d textures
std::vector<uint8_t> Rows(const uint8_t* p, size_t n, int w, int h, int d, int bytes, bool thick);
Picture Show(const std::vector<uint8_t>& d, const Texture& t);        // the largest size of the first slice
Picture ShowFile(const std::vector<uint8_t>& d);                      // a DDS or PNG file
}
