// The core of the TTPF side: RDS5/ETPF parsing, zlib, BC decoders, swizzle.
// The format was found by reverse engineering; guessed fields are marked in the comments.
// Mip and tail layout and codec numbers were learned from the documentation of bcpack-rs (MIT/Apache-2.0, Ahmet Dedeler)
// and written anew; the layout there is adapted from paryzius' ttpf-viewer.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <memory>
#include <mutex>
#include <map>
#include <list>
#include <atomic>
#include <functional>

namespace ttpf {

enum class Codec { BC1, BC3, BC4, BC5, BC7, BC6H, Raw, BC2 };
const char* DxgiName(int dxgi);
const char* ChunkCodecName(uint32_t codec);
const char* CodecName(Codec c);
int BlockBytes(Codec c);
bool CodecSupported(Codec c);
int RawBytes(int dxgi);

struct Chunk {
    int id = 0;
    uint32_t lo = 0, hi = 0;
    uint64_t offset = 0;      // place in the file (aligned to 256 bytes)
    uint32_t flags = 0;       // kodek: 0x00 ham, 0x20 zlib, 0x04..0x1C BCPack (BC1..BC7)
    uint32_t vpage = 0;       // virtual address of the unpacked data (pages of 4 KB)
    uint32_t unk = 0;         // upper 12 bits = zero padding at the end (bytes)
    uint64_t csize = 0;       // bytes up to the next chunk (with padding)
    uint64_t vstart = 0, vlen = 0; // range of virtual addresses (bytes)
    bool zlib = false;        // is it a codec we can open (zlib or raw)
    int tex = -1;
    int64_t usize = -1;       // known once opened
};

struct Texture {
    int index = 0;
    uint32_t A = 0, B = 0, P = 0, Q = 0;
    uint8_t raw[16] = {};
    int width = 0, height = 0;
    int aTop = 0;             // A >> 28: number of mips in the tail
    int fmt = 0;              // B & 0xFFF (format kodu)
    int bTop = 0;             // B >> 24: karo modu (0 = 64 KB, 1-3 = 4 KB)
    int dxgi = 0;             // (B & 0x3FF) >> 3: DXGI_FORMAT
    int nonTail = 0;          // B & 7: number of mips outside the tail
    int mipCount = 1;         // aTop + nonTail
    int arraySize = 1;        // ((B >> 10) & 0x7FF) + 1
    uint64_t hash = 0;        // the 64 bit value at the end of ETPF (the hash of the name)
    uint32_t vpage = 0;
    std::vector<int> chunks;  // in the order of virtual pages; the largest mip last
    Codec guess = Codec::BC1;
    bool supported = false;   // is the last chunk zlib, and is there a decoder
};

struct Mip {
    int level = 0, w = 0, h = 0;
    size_t bytes = 0;         // bytes taken (whole tiles)
    uint64_t off = 0;         // place from the texture's virtual start
    int pw = 0, ph = 0;       // region taken (pixels, whole tiles)
    int ox = 0, oy = 0;       // the mip's place in the region (pixels)
    int chunk = -1;           // the chunk in which this mip begins
    bool packed = false;      // ortak kuyruk karosunda
    int tail = -1;
};

struct DecodeOptions {
    bool codecOverride = false;
    Codec codec = Codec::BC1;
    int swizzle = 0;          // 0 automatic, 1 linear, 2 custom
    std::string pattern;      // custom pattern
    int slice = 0;            // texture arrays: which layer
    bool normalZ = true;      // BC5: work out the Z channel
    bool blocksOnly = false;  // leave rgba empty, only Decoded::blocks
};

struct Decoded {
    std::vector<uint8_t> rgba;
    int width = 0, height = 0;
    Codec codec = Codec::BC1;
    int level = 0;
    std::vector<Mip> mips;
    std::string pattern;      // swizzle pattern used ("" = linear)
    int bw = 0, bh = 0, bb = 0;
    int pw = 0, ph = 0;       // region that raw covers (pixels)
    std::vector<uint8_t> blocks;   // this level's own blocks (or texels) in rows, as Direct3D takes them
    std::vector<uint8_t> raw; // raw blocks of the decoded region, still swizzled (pw/4 x ph/4)
};

struct Header {
    uint32_t count = 0, unk08 = 0, unk0C = 0; // 08/0C: virtual size (lower 32 bits / upper 24 bits)
    uint64_t etpfOff = 0;
};
struct Etpf {
    uint32_t unk04 = 0, count = 0, size = 0;
    uint64_t offset = 0;
    uint32_t hashCount = 0;
};
struct Stats { int zlib = 0, other = 0, orphan = 0; };
std::string TilePattern(int bb, int tileMode);

using Bytes = std::shared_ptr<const std::vector<uint8_t>>;

class Archive {
public:
    ~Archive();
    // Hata durumunda exception (std::runtime_error, UTF-8 mesaj) atar.
    static std::unique_ptr<Archive> Open(const std::wstring& path);

    std::wstring path;
    uint64_t fileSize = 0;
    Header header;
    Etpf etpf;
    Stats stats;
    std::vector<Chunk> chunks;
    std::vector<Texture> textures;

    std::vector<uint8_t> ReadRaw(uint64_t off, size_t n);
    Bytes ReadChunk(int chunkIndex);           // unpacked data (cached)
    std::vector<uint8_t> ReadVirtual(uint64_t vaddr, size_t n);
    Codec ResolveCodec(const Texture& t);
    std::vector<Mip> MipLayout(const Texture& t, Codec c);
    Decoded DecodeMip(const Texture& t, int level, const DecodeOptions& o);
    Decoded Thumbnail(const Texture& t, int maxSide);
    std::string AutoPattern(const Texture& t, int bb, int bw, int bh);

private:
    void* file_ = nullptr;
    std::mutex ioMutex_;
    std::vector<int> byV_;
};

// ---- helpers ----
std::vector<uint8_t> Inflate(const uint8_t* src, size_t n);
void DecodeBC(Codec c, const uint8_t* blocks, size_t nbytes, int w, int h, uint8_t* outRGBA, bool normalZ = true, bool bc6hSigned = false);
bool HaveBCPack();
std::string FullPattern(const std::string& base, int bw, int bh);
bool ValidPattern(const std::string& p, int bw, int bh);
std::vector<uint8_t> Unswizzle(const uint8_t* src, int bw, int bh, int bb, const std::string& bits);

struct FindResult { std::string pattern; double score = 0; };
FindResult FindPattern(const std::vector<uint8_t>& raw, Codec c, int w, int h, const std::vector<std::string>& extra,
                       const std::function<void(float, const std::string&)>& progress, const std::atomic<bool>& cancel);

// Patterns the user has found (key: kind of tile | bytes a block | size)
std::string LearnKey(const Texture& t, int bb, int bw, int bh);
void LearnSet(const std::string& key, const std::string& pattern);
std::string LearnGet(const std::string& key);
void LearnLoad(const std::wstring& file);
void LearnSave(const std::wstring& file);

std::string Hex(uint64_t v, int width = 0);
std::string FmtBytes(uint64_t n);
std::string Utf8(const std::wstring& w);
std::wstring Wide(const std::string& s);

} // namespace ttpf
