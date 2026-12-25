// LeonidaWalker - çekirdek: RDS5/ETPF ayrıştırma, zlib açma, BC çözücüler, swizzle.
// Format bilgisi tersine mühendislikle bulundu; tahmini alanlar yorumlarda belirtildi.
// Mip/kuyruk yerleşimi ve kodek kimlikleri bcpack-rs (MIT/Apache-2.0, Ahmet Dedeler) belgelerinden
// öğrenilip yeniden yazıldı; oradaki düzen paryzius'un ttpf-viewer'ından uyarlanmış.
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
    uint64_t offset = 0;      // dosyadaki konum (256 bayt hizalı)
    uint32_t flags = 0;       // kodek: 0x00 ham, 0x20 zlib, 0x04..0x1C BCPack (BC1..BC7)
    uint32_t vpage = 0;       // açılmış verinin sanal adresi (4 KB'lık sayfa)
    uint32_t unk = 0;         // üst 12 bit = sondaki sıfır dolgu (bayt)
    uint64_t csize = 0;       // bir sonraki parçaya kadar olan bayt (dolgu dahil)
    uint64_t vstart = 0, vlen = 0; // sanal adres aralığı (bayt)
    bool zlib = false;        // açabildiğimiz bir kodek mi (zlib ya da ham)
    int tex = -1;
    int64_t usize = -1;       // açılınca öğrenilir
};

struct Texture {
    int index = 0;
    uint32_t A = 0, B = 0, P = 0, Q = 0;
    uint8_t raw[16] = {};
    int width = 0, height = 0;
    int aTop = 0;             // A >> 28: kuyruktaki mip sayısı
    int fmt = 0;              // B & 0xFFF (format kodu)
    int bTop = 0;             // B >> 24: karo modu (0 = 64 KB, 1-3 = 4 KB)
    int dxgi = 0;             // (B & 0x3FF) >> 3: DXGI_FORMAT
    int nonTail = 0;          // B & 7: kuyruk dışı mip sayısı
    int mipCount = 1;         // aTop + nonTail
    int arraySize = 1;        // ((B >> 10) & 0x7FF) + 1
    uint64_t hash = 0;        // ETPF sonundaki 64 bitlik değer (tahminen ad hash'i)
    uint32_t vpage = 0;
    std::vector<int> chunks;  // sanal sayfa sırasıyla; en büyük mip en sonda
    Codec guess = Codec::BC1;
    bool supported = false;   // son parça zlib mi + çözücü var mı
};

struct Mip {
    int level = 0, w = 0, h = 0;
    size_t bytes = 0;         // ayrılan bayt (tam karolar)
    uint64_t off = 0;         // dokunun sanal başlangıcına göre konum
    int pw = 0, ph = 0;       // ayrılan bölge (piksel, tam karolar)
    int ox = 0, oy = 0;       // mip'in bölge içindeki konumu (piksel)
    int chunk = -1;           // bu mip'in başladığı parça
    bool packed = false;      // ortak kuyruk karosunda
    int tail = -1;
};

struct DecodeOptions {
    bool codecOverride = false;
    Codec codec = Codec::BC1;
    int swizzle = 0;          // 0 otomatik, 1 lineer, 2 özel
    std::string pattern;      // özel desen
    int slice = 0;            // texture arrays: which layer
    bool normalZ = true;      // BC5: Z kanalını hesapla
    bool blocksOnly = false;  // leave rgba empty, only Decoded::blocks
};

struct Decoded {
    std::vector<uint8_t> rgba;
    int width = 0, height = 0;
    Codec codec = Codec::BC1;
    int level = 0;
    std::vector<Mip> mips;
    std::string pattern;      // kullanılan swizzle deseni ("" = lineer)
    int bw = 0, bh = 0, bb = 0;
    int pw = 0, ph = 0;       // raw'ın kapsadığı bölge (piksel)
    std::vector<uint8_t> blocks;   // this level's own blocks (or texels) in rows, as Direct3D takes them
    std::vector<uint8_t> raw; // çözülen bölgenin swizzle'lı ham blokları (pw/4 x ph/4)
};

struct Header {
    uint32_t count = 0, unk08 = 0, unk0C = 0; // 08/0C: sanal boyut (alt 32 bit / üst 24 bit)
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
    Bytes ReadChunk(int chunkIndex);           // zlib açılmış veri (önbellekli)
    std::vector<uint8_t> ReadVirtual(uint64_t vaddr, size_t n);
    Codec ResolveCodec(const Texture& t);
    std::vector<Mip> MipLayout(const Texture& t, Codec c);
    Decoded DecodeMip(const Texture& t, int level, const DecodeOptions& o);
    Decoded Thumbnail(const Texture& t, int maxSide);
    std::string AutoPattern(const Texture& t, int bb, int bw, int bh);

private:
    void* file_ = nullptr;
    std::mutex ioMutex_, cacheMutex_;
    std::list<std::pair<int, Bytes>> lru_;
    std::vector<int> byV_;
    size_t cacheBytes_ = 0;
};

// ---- yardımcılar ----
std::vector<uint8_t> Inflate(const uint8_t* src, size_t n);
void DecodeBC(Codec c, const uint8_t* blocks, size_t nbytes, int w, int h, uint8_t* outRGBA, bool normalZ = true, bool bc6hSigned = false);
bool HaveBCPack();
std::string FullPattern(const std::string& base, int bw, int bh);
bool ValidPattern(const std::string& p, int bw, int bh);
std::vector<uint8_t> Unswizzle(const uint8_t* src, int bw, int bh, int bb, const std::string& bits);

struct FindResult { std::string pattern; double score = 0; };
FindResult FindPattern(const std::vector<uint8_t>& raw, Codec c, int w, int h, const std::vector<std::string>& extra,
                       const std::function<void(float, const std::string&)>& progress, const std::atomic<bool>& cancel);

// Kullanıcının bulduğu desenler (anahtar: karo türü | blok baytı | boyut)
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
