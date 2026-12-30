// data/places.bin: where in the game's archives each file lies (tools/make_places.py). With it nobody has to make the archives'
// tables of contents, which are encrypted; for other versions of the game than the one it was made from there are still those.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace places {
// Small tables of the program's own in place of the game's, read by rpf9.cpp: the archive's first 64 bytes, kMagic, u32 rows, then the rows
constexpr char kMagic[4] = {'L', 'W', 'T', '1'};
enum : uint8_t { Named = 1, Encrypted = 2, Nowhere = 4 };
#pragma pack(push, 1)
struct Row { uint64_t name, offset, decoded; uint32_t stored, system; uint8_t version, flags; };       // stored, system: in 16 bytes; version 255: a plain file
#pragma pack(pop)

class Pack {
public:
    explicit Pack(const std::wstring& file);                                    // none there: knows nothing
    bool Knows(const std::string& name, const std::wstring& archive) const;     // this archive, in this version
    void Unpack(const std::string& name, const std::wstring& archive, const std::wstring& folder) const;        // its tables; throws
private:
    struct At { uint64_t head; uint32_t tables, rows, size, packed; uint64_t from; };
    std::wstring file_; std::map<std::string, At> at_;
};
bool Current(const std::string& name, const std::wstring& archive, const std::wstring& folder);      // the tables in folder are this archive's
}
