#include "atlas.h"
#include "app_common.h"
#include "rt_shadow.h"

#include <chrono>
#include <future>
#include <dxgi1_4.h>
#include <DirectXPackedVector.h>
#include <pdh.h>
#include <algorithm>
#include <cfloat>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include "ttpf.h"
#include "hashes.h"
#include "perf.h"

namespace fs = std::filesystem;

namespace atlas {
namespace {

const int kMaxSide = 1024;       // decoded size cap (the mip at or just above this is used)
const int kSmallSide = 128;      // the version that comes first
const float kSpare = 4;          // texels asked for per pixel (2 while the card is short of room, see Poll)

struct Entry { int file; int index; int w, h, dxgi; };
struct Slot {
    enum { Queued, Decoded, Uploaded, Bad } st = Queued;
    std::vector<uint8_t> rgba; int w = 0, h = 0;
    std::vector<std::vector<uint8_t>> mips;   // the file's own versions 1, 2 ... below it (KeepMips)
    int bc = 0;                               // not 0: rgba and mips hold the file's own compressed blocks, in this DXGI format
    ID3D11ShaderResourceView* srv = nullptr;
    ID3D11ShaderResourceView* fresh = nullptr; size_t held = 0;      // made by a worker already (the file's own blocks), and its bytes
    uint64_t lastUse = 0; size_t bytes = 0;
    bool two = false;        // a small copy of a material map: only red and green are kept
    int alpha = 0;           // 0 opaque, 1 cut-out, 2 soft, 3 black placeholder
    float prio = 0; uint64_t prioFrame = 0;   // nearest distance it was asked for at, and when
    float pixels = 0; bool whole = false;     // most pixels asked for in that frame
    int native = 0, side = 0, next = 0;       // longer sides: the largest there is (0: not known yet), on the GPU, being decoded
    bool busy = false;                        // a worker has it, or its pixels wait for the upload
    int tried = 0;                            // largest side asked of a worker
    double seen = 0;                          // when it was last asked for (seconds)
};
struct Job { uint64_t hash; int side; };
std::vector<Job> jobs;                        // rebuilt every frame by Poll: the next one last
size_t ahead = 0;                             // bytes on the card not counted in gpuBytes yet: made by the workers
size_t waiting = 0;                           // bytes decoded, not uploaded yet
const size_t kMaxWaiting = (size_t)256 << 20;
float curPixels = 1e9f;
double now = 0;                               // seconds, set by Poll
std::unordered_set<uint64_t> ownMips;
Traffic traffic; std::unordered_set<uint64_t> gone;        // gone: dropped once, so an upload again is wasted work
const size_t kFullBudget = (size_t)(getenv("TTPF_TEX_MB") ? atoi(getenv("TTPF_TEX_MB")) : 3712) << 20;    // GPU bytes kept before textures unused for 120 frames are evicted
const size_t kFullHard = (size_t)4480 << 20;      // above this, textures unused for 2 frames go too and uploads are halved
                                              // (with models + ray tracing structures, 2.25 GB, the viewer stays under ~7.5 GB)
uint64_t frame = 0;
size_t gpuBytes = 0, shortOf = 0;
// The drawing thread asks for the same thousands of textures every frame: where they are is remembered, so that needs no lock and no
// lookup. (Slots stay where they are until erased; srv and alpha are only written by the drawing thread, in Poll)
struct Memo { uint64_t hash = 0; Slot* s = nullptr; uint32_t era = 0; };
Memo memo[1 << 14]; uint32_t era = 1;             // era: changes when slots or ids go
Memo& MemoOf(uint64_t h) { return memo[(h ^ h >> 23 ^ h >> 41) & ((1 << 14) - 1)]; }
float curPrio = 0;               // SetPriority: the distance of what is asked for next

std::mutex mu;
std::condition_variable cv;
std::atomic<int> st{Off};
std::atomic<bool> quit{false};
std::wstring root;
std::string err;
std::vector<std::wstring> files;
std::unordered_map<uint64_t, Entry> index;
std::unordered_map<uint64_t, uint64_t> same;  // SetSame
std::unordered_map<uint64_t, Slot> slots;
std::unordered_map<uint64_t, uint64_t> metalKeys;      // slot key of a texture's small metal copy -> its hash
std::thread scanThread;
std::vector<std::thread> decodeThreads;
std::mutex openMu;
std::map<int, std::unique_ptr<ttpf::Archive>> open;
ttpf::Archive& Opened(int file) {
    std::lock_guard<std::mutex> l(openMu);
    auto& ar = open[file];
    if (!ar) ar = ttpf::Archive::Open(files[file]);
    return *ar;
}
struct MaskOf { bool done = false, plant = false; float wide = 1; std::vector<uint8_t> a; };
std::unordered_map<uint64_t, MaskOf> masks; std::vector<uint64_t> maskJobs; std::thread maskThread; std::condition_variable maskCv;
int pending = 0;
std::unordered_set<uint64_t> missingSet;      // asked for, but in no atlas

uint32_t U32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

void Scan(std::wstring dir) {
    std::vector<std::wstring> found;
    std::unordered_map<uint64_t, Entry> idx;
    try {
        fs::path base = fs::path(dir) / L"data" / L"ttdb";
        if (!fs::is_directory(base)) throw std::runtime_error("no data\\ttdb folder in the game folder");
        std::vector<fs::path> bases = {base};                 // plus the packs: pack/<name>/data/ttdb
        std::error_code ec;
        for (auto& p : fs::directory_iterator(fs::path(dir) / L"pack", ec))
            if (fs::is_directory(p.path() / L"data" / L"ttdb")) bases.push_back(p.path() / L"data" / L"ttdb");
        for (auto& b : bases)
        for (auto& e : fs::recursive_directory_iterator(b, fs::directory_options::skip_permission_denied)) {
            if (quit) return;
            if (!e.is_regular_file() || _wcsicmp(e.path().extension().c_str(), L".ttpf") != 0) continue;
            std::ifstream f(e.path(), std::ios::binary);
            uint8_t head[32] = {};
            if (!f.read((char*)head, 32) || memcmp(head, "RDS5", 4) != 0) continue;
            uint64_t etpf = (uint64_t)U32(head + 16) * 256;
            uint8_t eh[16] = {};
            f.seekg((std::streamoff)etpf);
            if (!f.read((char*)eh, 16) || memcmp(eh, "ETPF", 4) != 0) continue;
            uint32_t count = U32(eh + 8), size = U32(eh + 12);
            (void)size;            // too small in some atlases: the hash list (one u64 per texture) follows the records anyway
            std::vector<uint8_t> recs((size_t)count * 24);
            if (!f.read((char*)recs.data(), recs.size())) continue;
            int fi = (int)found.size();
            found.push_back(e.path().wstring());
            bool sorted = true;    // the hashes are sorted ascending: anything else is not a hash list
            for (uint32_t i = 1; i < count && sorted; i++)
                sorted = (U32(&recs[(size_t)count * 16 + i * 8]) | (uint64_t)U32(&recs[(size_t)count * 16 + i * 8 + 4]) << 32) >
                         (U32(&recs[(size_t)count * 16 + i * 8 - 8]) | (uint64_t)U32(&recs[(size_t)count * 16 + i * 8 - 4]) << 32);
            if (!sorted) { found.pop_back(); continue; }
            for (uint32_t i = 0; i < count; i++) {
                const uint8_t* r = &recs[i * 16];
                const uint8_t* h = &recs[(size_t)count * 16 + i * 8];
                uint64_t hash = U32(h) | (uint64_t)U32(h + 4) << 32;
                uint32_t A = U32(r), B = U32(r + 4);
                idx.emplace(hash, Entry{fi, (int)i, (int)(A & 0x3FFF) + 1, (int)((A >> 14) & 0x3FFF) + 1, (int)((B & 0x3FF) >> 3)});
            }
        }
        if (idx.empty()) throw std::runtime_error("no .ttpf atlases found in data\\ttdb");
    } catch (std::exception& e) {
        std::lock_guard<std::mutex> l(mu);
        err = e.what(); st = Failed; return;
    }
    std::lock_guard<std::mutex> l(mu);
    files = std::move(found); index = std::move(idx);
    st = Ready;
    cv.notify_all();
}

// first failures go to %TEMP%\\ttpf_atlas_failures.log (diagnostics)
void LogFail(uint64_t hash, const Entry& e, const char* why) {
    static int n = 0;
    if (n++ >= 40) return;
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    FILE* f = _wfopen((std::wstring(tmp) + L"ttpf_atlas_failures.log").c_str(), n == 1 ? L"w" : L"a");
    if (!f) return;
    fprintf(f, "%016llx file %d index %d %dx%d dxgi %d: %s\n", (unsigned long long)hash, e.file, e.index, e.w, e.h, e.dxgi, why);
    fclose(f);
}

// testing aid: a texture listed in %TEMP%\\ttpf_dump_hashes.txt has its raw (tiled) bytes written to
// %TEMP%\\raw_<hash>.bin and its record fields to raw_<hash>.txt, for working out its layout
void DumpRaw(uint64_t hash, const Entry& e) {
    static std::string dump = [] {
        wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
        std::ifstream f(std::wstring(tmp) + L"ttpf_dump_hashes.txt");
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }();
    char hx[20]; snprintf(hx, sizeof hx, "%016llx", (unsigned long long)hash);
    static const bool raws = getenv("TTPF_DUMP_RAW") != nullptr;   // large files: only when asked for
    if (!raws || dump.empty() || dump.find(hx) == std::string::npos) return;
    try {
        ttpf::Archive* ar = &Opened(e.file);
        const ttpf::Texture& t = ar->textures.at(e.index);
        size_t len = ((size_t)t.width * t.height * 16 / 3 + 0x20000) & ~(size_t)0xFFFF;
        std::vector<uint8_t> raw;
        for (; len >= 0x1000; len /= 2) { try { raw = ar->ReadVirtual((uint64_t)t.vpage << 12, len); break; } catch (...) {} }
        wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
        std::wstring base = std::wstring(tmp) + L"raw_" + std::wstring(hx, hx + 16);
        if (FILE* f = _wfopen((base + L".bin").c_str(), L"wb")) { fwrite(raw.data(), 1, raw.size(), f); fclose(f); }
        if (FILE* f = _wfopen((base + L".txt").c_str(), L"w")) {
            fprintf(f, "w %d h %d dxgi %d bTop %d aTop %d nonTail %d mips %d array %d A %08x B %08x P %08x Q %08x bytes %zu\n",
                    t.width, t.height, t.dxgi, t.bTop, t.aTop, t.nonTail, t.mipCount, t.arraySize, t.A, t.B, t.P, t.Q, raw.size());
            fclose(f);
        }
    } catch (...) {}
}

bool Packed(ttpf::Archive& ar, const ttpf::Texture& t, ttpf::Decoded& d, bool normal, Slot& out);
ID3D11ShaderResourceView* Upload(const Slot& s);
ID3D11ShaderResourceView* Upload2(Slot& s, int w, int h) { s.w = w; s.h = h; return Upload(s); }       // (blocks with their mips only: needs no context)
std::unordered_set<uint64_t> normals;             // AsNormal

// alphas for the shadow rays, one after the other: drawing needs the other threads more
void MaskLoop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    for (;;) {
        uint64_t hash; Entry e; bool plant = false; float wide = 1;
        {
            std::unique_lock<std::mutex> l(mu); maskCv.wait(l, [] { return quit || (st == Ready && !maskJobs.empty()); }); if (quit) return;
            hash = maskJobs.back(); maskJobs.pop_back(); auto it = index.find(hash); if (it == index.end()) { masks[hash].done = true; continue; } e = it->second; plant = masks[hash].plant;
        }
        std::vector<uint8_t> a;
        try {
            ttpf::Archive& ar = Opened(e.file); const ttpf::Texture& tx = ar.textures.at(e.index); const ttpf::Decoded d = ar.Thumbnail(tx, plant ? 512 : 256);
            if (plant && d.width > 0 && d.height > 0 && d.rgba.size() == (size_t)d.width * d.height * 4) {
                wide = (float)tx.width / tx.height; a.resize(512 * 512 * 2);
                for (int y = 0; y < 512; y++) for (int x = 0; x < 512; x++) { const uint8_t* p = &d.rgba[((size_t)(y * d.height / 512) * d.width + x * d.width / 512) * 4]; uint8_t* q = &a[(y * 512 + x) * 2]; q[0] = p[1]; q[1] = (uint8_t)((p[0] * p[1] + 127) / 255); }
            } else if (d.width > 0 && d.height > 0 && d.rgba.size() == (size_t)d.width * d.height * 4) {
                a.resize(256 * 256); for (int y = 0; y < 256; y++) for (int x = 0; x < 256; x++) a[y * 256 + x] = d.rgba[((size_t)(y * d.height / 256) * d.width + x * d.width / 256) * 4 + 3];
            }
        } catch (...) { a.clear(); }
        std::lock_guard<std::mutex> l(mu); auto& m = masks[hash]; m.a = std::move(a); m.wide = wide; m.done = true;
    }
}

void DecodeLoop() {
    // Loading keeps every core busy. At the drawing's own priority it took the turns of the drawing and of the graphics driver: the
    // card stood idle and frames took up to a second.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    for (;;) {
        uint64_t hash;
        Entry e;
        bool metal = false, own = false, normal = false;
        ttpf::Decoded d;
        int side = 0;
        {
            std::unique_lock<std::mutex> l(mu);
            cv.wait(l, [] { return quit || (st == Ready && !jobs.empty() && waiting < kMaxWaiting && ahead < (96u << 20)); });
            if (quit) return;
            hash = jobs.back().hash; side = jobs.back().side; jobs.pop_back();
            auto si = slots.find(hash);
            if (si == slots.end() || si->second.busy) continue;
            si->second.busy = true; si->second.tried = std::max(si->second.tried, side);
            auto mk = metalKeys.find(hash);
            metal = mk != metalKeys.end();
            auto it = index.find(metal ? mk->second : hash);
            if (it == index.end()) { si->second.st = Slot::Bad; si->second.busy = false; pending--; continue; }
            e = it->second; own = ownMips.count(hash) != 0; normal = normals.count(hash) != 0;
        }
        Slot result;
        try {
            ttpf::Archive& ar = Opened(e.file);
            d = ar.Thumbnail(ar.textures.at(e.index), metal ? 128 : side);
            if (side <= kSmallSide && !metal && std::max(d.width, d.height) < std::min(kMaxSide, std::max(e.w, e.h))) {
                // small mips blur an alpha channel into half transparency: such a texture comes at once at a size that tells
                // cut-out from soft
                bool clear = false;
                for (size_t i = 3; i < d.rgba.size() && !clear; i += 4) clear = d.rgba[i] < 200;
                if (clear) d = ar.Thumbnail(ar.textures.at(e.index), 512);
            }
            if (own) {
                const ttpf::Texture& tx = ar.textures.at(e.index);
                int l = 0; while (l < 14 && (tx.width >> l) > d.width) l++;
                ttpf::DecodeOptions o; o.normalZ = false;
                for (int k = 1; l + k < tx.mipCount && (d.width >> k) > 0 && (d.height >> k) > 0; k++) {
                    ttpf::Decoded m;
                    try { m = ar.DecodeMip(tx, l + k, o); } catch (...) { break; }
                    if (m.rgba.size() != (size_t)(d.width >> k) * (d.height >> k) * 4) break;
                    result.mips.push_back(std::move(m.rgba));
                }
            }
            result.rgba = std::move(d.rgba); result.w = d.width; result.h = d.height;
            result.st = result.rgba.size() == (size_t)result.w * result.h * 4 && result.w > 0 ? Slot::Decoded : Slot::Bad;
            if (result.st == Slot::Decoded && e.dxgi == 65)   // A8 masks carry no colour: a neutral metal grey
                for (size_t i = 0; i < result.rgba.size(); i += 4) result.rgba[i] = result.rgba[i + 1] = result.rgba[i + 2] = 150;
            if (result.st == Slot::Decoded) {
                size_t clear = 0, mid = 0, n = result.rgba.size() / 4;
                // soft = real partial transparency (alpha 9..199). Alpha that only dips a little (window glass and
                // reflection masks at ~235, anti-aliased cut-out edges) is not see-through: blending those parts
                // without depth writes showed the backs of whole facades
                for (size_t i = 0; i < n; i++) { uint8_t al = result.rgba[i * 4 + 3]; clear += al <= 8; mid += al > 8 && al < 200; }
                result.alpha = clear + mid == 0 ? 0 : (mid > n / 50 && mid * 4 > clear) ? 2 : 1;
                // tiny solid-black textures are placeholders (imposters, LOD signs keep their real image elsewhere)
                if (n <= 64) {
                    bool black = true;
                    for (size_t i = 0; i < n && black; i++) black = result.rgba[i * 4] < 8 && result.rgba[i * 4 + 1] < 8 && result.rgba[i * 4 + 2] < 8;
                    if (black) result.alpha = 3;
                }
            }
            if (metal && result.st == Slot::Decoded) {
                result.alpha = 0;
                for (size_t i = 0; i < result.rgba.size() / 4; i++) { result.rgba[i * 2] = result.rgba[i * 4]; result.rgba[i * 2 + 1] = result.rgba[i * 4 + 1]; }
                result.rgba.resize(result.rgba.size() / 2); result.rgba.shrink_to_fit(); result.two = true;
            }
            if (result.st == Slot::Bad) LogFail(hash, e, "empty decode");
        } catch (std::exception& ex) {
            result.st = Slot::Bad; LogFail(hash, e, ex.what());
            if (e.dxgi == 65) {
                // A8_UNORM alpha-only mask (fence screens, sign cut-outs) that could not be read: drawn without it the
                // part is a solid grey sheet, so it is left out (alpha 3).
                result.st = Slot::Decoded; result.w = result.h = 1; result.rgba.assign(4, 0); result.alpha = 3;
            }
        }
        catch (...) { result.st = Slot::Bad; LogFail(hash, e, "unknown error"); }
        Slot packed;
        if (!metal && result.st == Slot::Decoded && result.alpha < 3 && result.w == d.width)
            try { ttpf::Archive& ar = Opened(e.file); Packed(ar, ar.textures.at(e.index), d, normal, packed); } catch (...) { packed.bc = 0; }
        if (packed.bc && (packed.fresh = Upload2(packed, result.w, result.h))) { packed.held = packed.rgba.size(); std::vector<uint8_t>().swap(packed.rgba); packed.mips.clear(); }
        std::lock_guard<std::mutex> l(mu);
        auto& s = slots[hash];
        bool return_ = false;
        {   // testing aid: hashes listed in %TEMP%\\ttpf_dump_hashes.txt are written there as PNG
            static std::string dump = [] {
                wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
                std::ifstream f(std::wstring(tmp) + L"ttpf_dump_hashes.txt");
                return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            }();
            char hx[20]; snprintf(hx, sizeof hx, "%016llx", (unsigned long long)hash);
            if (!dump.empty() && dump.find(hx) != std::string::npos && result.st == Slot::Decoded) {
                static thread_local bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); (void)com;
                wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
                SavePNG(std::wstring(tmp) + L"atlas_" + std::wstring(hx, hx + 16) + L"_a" + std::to_wstring(result.alpha) + L".png", result.w, result.h, result.rgba.data());
            }
        }
        DumpRaw(hash, e);
        const int had = std::max(e.w, e.h);
        s.native = metal || result.st == Slot::Bad || result.alpha >= 3 ? std::max(result.w, result.h) : std::min(kMaxSide, had);
        if (result.st == Slot::Bad && s.srv) { s.native = s.side; s.busy = false; return_ = true; }      // the small version stays
        if (packed.bc) { result.rgba = std::move(packed.rgba); result.mips = std::move(packed.mips); }
        if (!return_) { s.bc = packed.bc; s.st = result.st; s.rgba = std::move(result.rgba); s.mips = std::move(result.mips); s.w = result.w; s.h = result.h; s.next = result.alpha; s.two = result.two; }
        s.fresh = packed.bc ? packed.fresh : nullptr; s.held = s.fresh ? packed.held : 0; ahead += s.held;
        if (result.st == Slot::Bad) s.busy = false; else waiting += s.rgba.size();
        if (!s.srv) pending--;
    }
}

// the global detail texture array (relief in rg, brightness in b) the materials pick a layer of by number
struct DetailArray { std::vector<uint8_t> px; int w = 0, h = 0, n = 0; };

struct GlobalArray { uint64_t hash; bool mips; uint64_t shade = 0; std::future<DetailArray> job; ID3D11ShaderResourceView* srv = nullptr; bool asked = false; };
GlobalArray detailArray{0x682239aa6044d0faull, true}, rampArray{0xfbc2b8d31c2f4684ull, false}, grainArray{0xce746971acfc8033ull, true, 0xee7b867d853bfca7ull};     // (rows of a ramp must not mix)

DetailArray DecodeDetail(std::wstring file, int idx) {
    DetailArray d;
    try {
        auto ar = ttpf::Archive::Open(file);
        const ttpf::Texture& t = ar->textures.at(idx);
        ttpf::DecodeOptions o; o.normalZ = false;
        for (int l = 0; l < t.arraySize; l++) {
            o.slice = l;
            ttpf::Decoded m = ar->DecodeMip(t, 0, o);
            d.px.insert(d.px.end(), m.rgba.begin(), m.rgba.end());
        }
        d.w = t.width; d.h = t.height; d.n = t.arraySize;
    } catch (...) { d = {}; }
    return d;
}

// The file's own blocks for the card: every version from this one down, a quarter of the memory or less, and nothing to work out on
// the card (averaging the versions there took 50 ms of a frame while flying). False: a format or layout that has to be unpacked.
bool Packed(ttpf::Archive& ar, const ttpf::Texture& t, ttpf::Decoded& d, bool normal, Slot& out) {
    static const bool off = getenv("TTPF_UNPACKED") != nullptr;      // testing aid
    int f = 0;
    switch (d.codec) {
    case ttpf::Codec::BC1: f = DXGI_FORMAT_BC1_UNORM; break;
    case ttpf::Codec::BC2: f = DXGI_FORMAT_BC2_UNORM; break;
    case ttpf::Codec::BC3: f = DXGI_FORMAT_BC3_UNORM; break;
    case ttpf::Codec::BC5: f = normal ? DXGI_FORMAT_BC5_UNORM : 0; break;      // (elsewhere its blue is wanted, which the card would leave 0)
    case ttpf::Codec::BC7: f = DXGI_FORMAT_BC7_UNORM; break;
    default: break;
    }
    if (off || !f || d.width % 4 || d.height % 4 || d.blocks.empty()) return false;
    std::vector<std::vector<uint8_t>> mips;
    ttpf::DecodeOptions o; o.blocksOnly = true; o.codecOverride = true; o.codec = d.codec;
    int w = d.width, h = d.height;
    for (int l = d.level + 1; std::max(w, h) > 1; l++) {
        w = std::max(1, w / 2); h = std::max(1, h / 2);
        if (l >= t.mipCount) { if (std::min(w, h) >= 4) return false; break; }       // (whole ones end where the short side has 4 texels)
        try {
            ttpf::Decoded m = ar.DecodeMip(t, l, o);
            if (m.width != w || m.height != h) return false;
            mips.push_back(std::move(m.blocks));
        } catch (...) { return false; }
    }
    out.bc = f; out.rgba = std::move(d.blocks); out.mips = std::move(mips);
    return true;
}

ID3D11ShaderResourceView* Upload(const Slot& s) {
    if (s.bc) {
        const UINT bb = s.bc == DXGI_FORMAT_BC1_UNORM ? 8 : 16;
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = s.w; d.Height = s.h; d.MipLevels = 1 + (UINT)s.mips.size(); d.ArraySize = 1; d.Format = (DXGI_FORMAT)s.bc;
        d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_IMMUTABLE; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA in[16] = {};
        if (d.MipLevels > 16) return nullptr;
        for (UINT k = 0; k < d.MipLevels; k++) in[k] = {k ? s.mips[k - 1].data() : s.rgba.data(), (UINT)(std::max(1, s.w >> k) + 3) / 4 * bb, 0};
        ID3D11Texture2D* t = nullptr; ID3D11ShaderResourceView* srv = nullptr;
        if (FAILED(g_dev->CreateTexture2D(&d, in, &t))) return nullptr;
        g_dev->CreateShaderResourceView(t, nullptr, &srv);
        t->Release();
        return srv;
    }
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = s.w; d.Height = s.h; d.MipLevels = 0; d.ArraySize = 1; d.Format = s.two ? DXGI_FORMAT_R8G8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    ID3D11Texture2D* t = nullptr;
    if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &t))) return nullptr;
    g_ctx->UpdateSubresource(t, 0, nullptr, s.rgba.data(), (UINT)s.w * (s.two ? 2 : 4), 0);
    ID3D11ShaderResourceView* srv = nullptr;
    g_dev->CreateShaderResourceView(t, nullptr, &srv);
    if (srv) g_ctx->GenerateMips(srv);
    if (srv) for (size_t k = 1; k <= s.mips.size(); k++) g_ctx->UpdateSubresource(t, (UINT)k, nullptr, s.mips[k - 1].data(), (UINT)(s.w >> k) * 4, 0);
    t->Release();
    return srv;
}

// What every program together has set aside on this card (bytes, 0: not known), read once a second on a thread of its own. Windows'
// own budget for us counts only what the others have on the card at the moment: Discord and the desktop had 2.9 GB set aside and
// 0.7 GB there. Past some 6.7 GB in all, the desktop had to bring its share back for every frame we showed: 5 frames a second.
struct Committed {
    std::atomic<long long> total{0};
    std::atomic<bool> stop{false};
    std::thread th;
    void Start(LUID id) {
        if (th.joinable()) return;
        th = std::thread([this, id] {
            wchar_t path[160]; swprintf_s(path, L"\\GPU Adapter Memory(luid_0x%08X_0x%08X_phys_0)\\Total Committed", (unsigned)id.HighPart, (unsigned)id.LowPart);
            PDH_HQUERY q = nullptr; PDH_HCOUNTER c = nullptr;
            if (PdhOpenQueryW(nullptr, 0, &q) != ERROR_SUCCESS) return;
            if (PdhAddEnglishCounterW(q, path, 0, &c) == ERROR_SUCCESS)
                for (int k = 0; !stop; k++) {
                    PDH_FMT_COUNTERVALUE v{};
                    if (k % 10 == 0 && PdhCollectQueryData(q) == ERROR_SUCCESS && PdhGetFormattedCounterValue(c, PDH_FMT_LARGE, nullptr, &v) == ERROR_SUCCESS) total = v.largeValue;
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            PdhCloseQuery(q);
        });
    }
    void Stop() { stop = true; if (th.joinable()) th.join(); stop = false; }
} committed;

// What textures may take on the card: the budgets above, or less when other programs or our own models need the room. The whole
// card stays under 7.4 GB: past what Windows grants, memory is paged and a frame takes half a second.
size_t cardOver = 0;         // by how much all together are past that though textures have come down to their least: models have to go
size_t Room() {
    static size_t room = kFullBudget; static double at = -1;
    if (now - at < 0.25 && at >= 0) return room;
    at = now;
    static IDXGIAdapter3* card = [] {
        IDXGIDevice* d = nullptr; IDXGIAdapter* a = nullptr; IDXGIAdapter3* a3 = nullptr;
        if (SUCCEEDED(g_dev->QueryInterface(&d)) && SUCCEEDED(d->GetAdapter(&a))) a->QueryInterface(&a3);
        if (a) a->Release();
        if (d) d->Release();
        return a3;
    }();
    DXGI_QUERY_VIDEO_MEMORY_INFO m{}; DXGI_ADAPTER_DESC desc{};
    if (!card || FAILED(card->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &m)) || !m.Budget || FAILED(card->GetDesc(&desc))) return room;
    const long long MB = 1 << 20, most = 7400 * MB, whole = (long long)desc.DedicatedVideoMemory;
    long long ours = (long long)m.Budget - std::max(200 * MB, whole - most);
    committed.Start(desc.AdapterLuid);
    DXGI_QUERY_VIDEO_MEMORY_INFO sys{}; card->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &sys);
    if (const long long all = committed.total) ours = std::min(ours, whole - 1800 * MB - std::max(0LL, all - (long long)m.CurrentUsage - (long long)sys.CurrentUsage));
    g_card.local = m.CurrentUsage; g_card.shared = sys.CurrentUsage; g_card.all = committed.total;
    const long long other = std::max(0LL, (long long)m.CurrentUsage - (long long)gpuBytes);
    cardOver = (size_t)std::max(0LL, 1024 * MB - (ours - other));
    return room = (size_t)std::clamp(ours - other, 1024 * MB, (long long)kFullBudget);
}

} // namespace

void Start(const std::wstring& gameDir) {
    if (gameDir.empty()) return;
    if (st != Off && root == gameDir) return;
    Shutdown();
    quit = false; root = gameDir; err.clear(); st = Scanning;
    scanThread = std::thread(Scan, gameDir); maskThread = std::thread(MaskLoop);
    for (int k = std::clamp((int)std::thread::hardware_concurrency() / 2, 2, 8); k > 0; k--) decodeThreads.emplace_back(DecodeLoop);
}

static void DropBeams();
void Shutdown() {
    quit = true; cv.notify_all(); maskCv.notify_all(); if (maskThread.joinable()) maskThread.join(); masks.clear(); maskJobs.clear();
    if (scanThread.joinable()) scanThread.join();
    committed.Stop();
    for (auto& d : decodeThreads) d.join();
    decodeThreads.clear();
    DropBeams();
    for (GlobalArray* g : {&detailArray, &rampArray, &grainArray}) {
        if (g->job.valid()) g->job.wait();
        g->job = {}; g->asked = false;
        if (g->srv) { g->srv->Release(); g->srv = nullptr; }
    }
    Clear();
    std::lock_guard<std::mutex> l(mu);
    if (!missingSet.empty()) {     // %TEMP%\ttpf_missing_textures.txt: hashes asked for but in no atlas (for tools)
        wchar_t tmp[MAX_PATH];
        if (GetTempPathW(MAX_PATH, tmp)) {
            std::ofstream f(std::wstring(tmp) + L"ttpf_missing_textures.txt");
            char h[24];
            for (uint64_t x : missingSet) { snprintf(h, sizeof h, "%016llx\n", (unsigned long long)x); f << h; }
        }
    }
    open.clear(); index.clear(); files.clear(); jobs.clear(); pending = 0; waiting = ahead = 0;
    st = Off;
}

State state() { return (State)st.load(); }
size_t textureCount() { std::lock_guard<std::mutex> l(mu); return index.size(); }
int fileCount() { std::lock_guard<std::mutex> l(mu); return (int)files.size(); }
std::string error() { std::lock_guard<std::mutex> l(mu); return err; }

// the id under which a texture is in the atlases (call with mu held)
static uint64_t Kept(uint64_t hash) {
    if (index.count(hash)) return hash;
    auto it = same.find(hash);
    return it == same.end() ? hash : it->second;
}

void SetSame(const uint64_t* pairs, size_t count) {
    std::lock_guard<std::mutex> l(mu);
    same.clear(); same.reserve(count); era++;
    for (size_t i = 0; i < count; i++) same.emplace(pairs[i * 2], pairs[i * 2 + 1]);
    missingSet.clear();
}

bool Has(uint64_t hash) { std::lock_guard<std::mutex> l(mu); return index.count(Kept(hash)) != 0; }

bool Srgb(uint64_t hash) {
    std::lock_guard<std::mutex> l(mu); auto it = index.find(Kept(hash)); if (it == index.end()) return false;
    switch (it->second.dxgi) { case 29: case 72: case 75: case 78: case 91: case 99: return true; default: return false; }
}

std::string Where(uint64_t hash) {
    std::lock_guard<std::mutex> l(mu);
    auto it = index.find(Kept(hash));
    if (it == index.end()) return "";
    const Entry& e = it->second;
    std::wstring rel = fs::path(files[e.file]).lexically_relative(fs::path(root) / L"data" / L"ttdb").wstring();
    char b[96]; snprintf(b, sizeof b, " #%d (%dx%d %s)", e.index, e.w, e.h, ttpf::DxgiName(e.dxgi));
    return ttpf::Utf8(rel) + b;
}

// (mu held)
static void Ask(Slot& s, bool whole) {
    s.lastUse = frame; s.seen = now;
    if (s.prioFrame != frame) { s.prio = curPrio; s.pixels = curPixels; s.prioFrame = frame; }
    else { s.prio = std::min(s.prio, curPrio); s.pixels = std::max(s.pixels, curPixels); }
    s.whole |= whole;
}

// What an empty slot of the game's materials shows: opaque white
static ID3D11ShaderResourceView* White() {
    static ID3D11ShaderResourceView* v = [] {
        const uint32_t px = 0xFFFFFFFF; D3D11_SUBRESOURCE_DATA in = {&px, 4}; D3D11_TEXTURE2D_DESC d = {}; d.Width = d.Height = d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_IMMUTABLE; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        ID3D11Texture2D* t = nullptr; ID3D11ShaderResourceView* s = nullptr; if (SUCCEEDED(g_dev->CreateTexture2D(&d, &in, &t))) { g_dev->CreateShaderResourceView(t, nullptr, &s); t->Release(); }
        return s;
    }();
    return v;
}
static ID3D11ShaderResourceView* Find(uint64_t hash, bool* failed, int* alpha, bool whole) {
    if (failed) *failed = false;
    if (alpha) *alpha = 0;
    if (!hash || st == Off || st == Failed) { if (failed) *failed = st == Failed; return nullptr; }
    if (hash == ::hash::NO_TEXTURE) return White();
    Memo& mm = MemoOf(hash); const uint64_t asked = hash;
    if (mm.hash == hash && mm.era == era && mm.s->srv) { Ask(*mm.s, whole); if (alpha) *alpha = mm.s->alpha; return mm.s->srv; }
    std::lock_guard<std::mutex> l(mu);
    if (st == Ready) hash = Kept(hash);
    if (st == Ready && !index.count(hash)) { missingSet.insert(hash); if (failed) *failed = true; return nullptr; }
    auto it = slots.find(hash);
    if (it != slots.end()) {
        Ask(it->second, whole);
    } else {
        Ask(slots[hash], whole); pending++;
        return nullptr;
    }
    if (it->second.st == Slot::Bad) { if (failed) *failed = true; return nullptr; }
    if (alpha) *alpha = it->second.alpha;
    if (it->second.srv) mm = {asked, &it->second, era};
    return it->second.srv;
}

ID3D11ShaderResourceView* Get(uint64_t hash, bool* failed, int* alpha) { return Find(hash, failed, alpha, false); }
ID3D11ShaderResourceView* GetFrom(uint64_t hash, int side, bool* failed) {
    ID3D11ShaderResourceView* v = Find(hash, failed, nullptr, false); if (!v) return nullptr;
    std::lock_guard<std::mutex> l(mu); auto it = slots.find(Kept(hash));
    return it != slots.end() && it->second.side < std::min(side, it->second.native) ? nullptr : v;
}
ID3D11ShaderResourceView* GetWhole(uint64_t hash, bool* failed) {
    ID3D11ShaderResourceView* v = Find(hash, failed, nullptr, true);
    if (!v) return nullptr;
    std::lock_guard<std::mutex> l(mu);
    auto it = slots.find(Kept(hash));
    return it != slots.end() && it->second.side < it->second.native ? nullptr : v;
}

bool Mask(uint64_t hash, std::vector<uint8_t>* out, bool* failed) {
    *failed = false; if (!hash || st != Ready) return false;
    std::lock_guard<std::mutex> l(mu); hash = Kept(hash); auto r = masks.try_emplace(hash);
    if (r.second) { maskJobs.push_back(hash); maskCv.notify_one(); return false; }
    const MaskOf& m = r.first->second; if (!m.done) return false;
    if (m.a.empty()) { *failed = true; return false; }
    if (out) *out = m.a; return true;
}
bool PlantMask(uint64_t hash, std::vector<uint8_t>* out, float* wide, bool* failed) {
    *failed = false; if (!hash || st != Ready) return false;
    std::lock_guard<std::mutex> l(mu); hash = Kept(hash); auto r = masks.try_emplace(hash);
    if (r.second) { r.first->second.plant = true; maskJobs.push_back(hash); maskCv.notify_one(); return false; }
    const MaskOf& m = r.first->second; if (!m.done) return false;
    if (m.a.empty() || !m.plant) { *failed = true; return false; }
    *wide = m.wide; if (out) *out = m.a; return true;
}
void DropMask(uint64_t hash) { std::lock_guard<std::mutex> l(mu); auto it = masks.find(Kept(hash)); if (it != masks.end() && it->second.done && !it->second.a.empty()) masks.erase(it); }

ID3D11ShaderResourceView* Metal(uint64_t hash, bool* failed, bool* none) {
    *failed = *none = false;
    if (!hash || st != Ready) return nullptr;
    const uint64_t asked = hash ^ 0x4D6574616C4D6170ull;
    Memo& mm = MemoOf(asked);
    if (mm.hash == asked && mm.era == era && mm.s->srv && mm.s->two) { Ask(*mm.s, false); return mm.s->srv; }
    uint64_t key;
    {
        std::lock_guard<std::mutex> l(mu);
        hash = Kept(hash);
        if (!index.count(hash)) { *failed = true; return nullptr; }
        key = hash ^ 0x4D6574616C4D6170ull;
        metalKeys[key] = hash;
        auto it = slots.find(key);
        if (it == slots.end()) {
            Ask(slots[key], false); pending++;
            return nullptr;
        }
        Slot& s = it->second;
        Ask(s, false);
        if (s.st == Slot::Bad) { *failed = true; return nullptr; }
        if (s.alpha == 4) { *none = true; return nullptr; }
        if (s.srv && s.two) mm = {asked, &s, era};
        return s.srv;
    }
}

void Poll() {
    // testing aid: decode every hash of %TEMP%\\ttpf_dump_hashes.txt once the index is ready (they get dumped)
    static bool preload = false;
    if (!preload && st == Ready) {
        preload = true;
        wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
        std::ifstream f(std::wstring(tmp) + L"ttpf_dump_hashes.txt");
        std::string all((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()), tok;
        for (size_t i = 0; i <= all.size(); i++) {
            if (i < all.size() && isxdigit((unsigned char)all[i])) { tok += all[i]; continue; }
            if (tok.size() == 16) Get(strtoull(tok.c_str(), nullptr, 16));
            tok.clear();
        }
    }
    std::lock_guard<std::mutex> l(mu);
    frame++;
    // ray tracing structures come out of the texture budget: the card holds both (7.5 GB in all)
    now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const size_t traced = std::min(rt::Bytes(), (size_t)1536 << 20);
    const size_t kBudget = std::min(Room(), kFullBudget - traced), kHard = kBudget + ((size_t)256 << 20);
    g_card.textures = gpuBytes; g_card.room = kBudget; g_card.traced = rt::Bytes();
    shortOf = gpuBytes > kBudget ? gpuBytes - kBudget : 0;
    // what is in view alone needs more than there is: half the spare texels, until there is plenty of room again (not back and forth)
    static float spare = kSpare; static double shortSince = 0;
    if (!shortOf) shortSince = now;
    if (now - shortSince > 1) spare = kSpare / 2;
    else if (gpuBytes < kBudget / 2) spare = kSpare;
    if (gpuBytes > kBudget) {
        // longest out of use first; what was in view a moment ago stays (looking around would load it again)
        std::vector<std::pair<double, uint64_t>> old;
        for (auto& [hash, s] : slots) if (s.st == Slot::Uploaded && !s.busy && s.lastUse + 2 < frame && s.seen + 1.0 < now) old.push_back({s.seen, hash});
        std::sort(old.begin(), old.end());
        for (auto& [seen, hash] : old) {
            if (gpuBytes <= kBudget - kBudget / 10) break;
            auto it = slots.find(hash);
            if (it->second.srv) it->second.srv->Release();
            gpuBytes -= it->second.bytes; era++;
            traffic.dropped++; g_made.freed++; if (gone.size() < 200000) gone.insert(hash);
            slots.erase(it);
        }
    }
    // decoded: uploaded nearest first, small ones before large ones; a few megabytes a frame so the picture stays smooth
    std::vector<std::pair<float, Slot*>> ready;
    std::vector<std::pair<float, Job>> todo;
    for (auto& [hash, s] : slots) {
        const float at = s.prio + (s.prioFrame + 30 < frame ? 1e7f : 0.0f) + (s.srv ? 1e6f : 0.0f);
        if (s.st == Slot::Decoded) { ready.push_back({at, &s}); traffic.again += !s.srv && s.lastUse == frame - 1 && gone.erase(hash); continue; }
        if (s.busy || s.st == Slot::Bad) continue;
        int side = kSmallSide;
        if (s.whole) side = kMaxSide;
        else if (s.srv) {
            if (s.prioFrame + 30 < frame) continue;
            const float want = s.pixels * spare;
            const int fits = want <= 128 ? 128 : want <= 256 ? 256 : want <= 512 ? 512 : kMaxSide;
            if (gpuBytes > kBudget && s.side >= fits * 2 && s.tried != fits) {      // farther away now: a smaller one will do (asked once: some stay larger)
                todo.push_back({at, {hash, fits}}); s.tried = fits;
                continue;
            }
            if (gpuBytes > kHard) continue;
            side = want <= 128 ? 128 : want <= 256 ? 256 : want <= 512 || gpuBytes > kBudget ? 512 : kMaxSide;        // (over the budget: a quarter of the memory)
        }
        if (s.srv && (s.side >= side || s.side >= s.native || s.tried >= side)) continue;
        todo.push_back({at, {hash, side}});
    }
    std::sort(todo.begin(), todo.end(), [](auto& a, auto& b) { return a.first > b.first; });
    jobs.clear();
    for (auto& [at, j] : todo) jobs.push_back(j);
    if (!jobs.empty()) cv.notify_all();
    std::sort(ready.begin(), ready.end(), [](auto& a, auto& b) { return a.first < b.first; });
    size_t sent = 0; int count = 0;
    for (auto& [pr, sp] : ready) {
        Slot& s = *sp;
        waiting -= s.rgba.size(); ahead -= s.held;
        const size_t bytes = s.fresh ? s.held : s.rgba.size();
        sent += s.fresh ? bytes / 4 : bytes; traffic.sent += bytes; traffic.uploads++;
        if (ID3D11ShaderResourceView* fresh = s.fresh ? s.fresh : Upload(s)) {
            s.fresh = nullptr; s.held = 0;
            if (s.srv) { s.srv->Release(); gpuBytes -= s.bytes; g_made.freed++; }
            g_made.textures++; g_made.texBytes += bytes;
            s.srv = fresh; s.side = std::max(s.w, s.h); s.alpha = s.next;
            s.bytes = s.bc ? bytes * 4 / 3 : (size_t)s.w * s.h * (s.two ? 2 : 4) * 4 / 3; gpuBytes += s.bytes;
        } else if (s.srv) s.native = s.side;
        s.st = s.srv ? Slot::Uploaded : Slot::Bad;
        s.busy = false; s.lastUse = frame;
        s.rgba.clear(); s.rgba.shrink_to_fit(); s.mips.clear(); s.mips.shrink_to_fit();
        count++;
        if (sent > (12u << 20) || std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() - now > 0.005) break;
    }
    if (count || sent) cv.notify_all();
}

void KeepMips(uint64_t hash) { static const bool off = getenv("TTPF_OWN_MIPS") && atoi(getenv("TTPF_OWN_MIPS")) == 0; if (off) return; std::lock_guard<std::mutex> l(mu); ownMips.insert(Kept(hash)); }
void AsNormal(uint64_t hash) { std::lock_guard<std::mutex> l(mu); normals.insert(Kept(hash)); }
Traffic TakeTraffic() { std::lock_guard<std::mutex> l(mu); Traffic t = traffic; traffic = {}; return t; }
void SetPriority(float distance, float pixels) { curPrio = distance; curPixels = pixels; }

static ID3D11ShaderResourceView* Array(GlobalArray& g) {
    if (g.srv || st != Ready) return g.srv;
    if (!g.asked) {
        std::lock_guard<std::mutex> l(mu);
        g.asked = true;
        auto it = index.find(g.hash);
        if (auto b = index.find(g.shade); g.shade && it != index.end() && b != index.end())          // relief and shade are two files there: one here, as in the other
            g.job = std::async(std::launch::async, [](std::wstring f, int i, std::wstring f2, int i2) { DetailArray d = DecodeDetail(f, i); const DetailArray c = DecodeDetail(f2, i2); if (c.px.size() != d.px.size()) return DetailArray(); for (size_t k = 2; k < d.px.size(); k += 4) d.px[k] = c.px[k]; return d; },
                files[it->second.file], it->second.index, files[b->second.file], b->second.index);
        else if (!g.shade && it != index.end()) g.job = std::async(std::launch::async, DecodeDetail, files[it->second.file], it->second.index);
    }
    if (!g.job.valid() || g.job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return nullptr;
    DetailArray d = g.job.get();
    if (!d.n || d.px.size() != (size_t)d.w * d.h * 4 * d.n) return nullptr;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = d.w; td.Height = d.h; td.MipLevels = g.mips ? 0 : 1; td.ArraySize = d.n; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; td.MiscFlags = g.mips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
    ID3D11Texture2D* t = nullptr;
    if (FAILED(g_dev->CreateTexture2D(&td, nullptr, &t))) return nullptr;
    t->GetDesc(&td);
    for (int l = 0; l < d.n; l++)
        g_ctx->UpdateSubresource(t, D3D11CalcSubresource(0, l, td.MipLevels), nullptr, d.px.data() + (size_t)d.w * d.h * 4 * l, d.w * 4, 0);
    g_dev->CreateShaderResourceView(t, nullptr, &g.srv);
    t->Release();
    if (g.srv && g.mips) g_ctx->GenerateMips(g.srv);
    return g.srv;
}

// The rooms behind windows are few and looked at from everywhere: kept, up to kCubeRoom, until unused for some seconds
struct CubeSlot { std::future<ID3D11ShaderResourceView*> job; ID3D11ShaderResourceView* srv = nullptr; uint64_t used = 0; size_t bytes = 0; bool done = false; };
static std::unordered_map<uint64_t, CubeSlot> cubes; static size_t cubeBytes = 0; const size_t kCubeRoom = (size_t)256 << 20;

static ID3D11ShaderResourceView* MakeCube(Entry e) {
    try {
        ttpf::Archive& ar = Opened(e.file); const ttpf::Texture& t = ar.textures.at(e.index);
        const int f = t.dxgi == 71 || t.dxgi == 72 ? DXGI_FORMAT_BC1_UNORM_SRGB : t.dxgi == 77 || t.dxgi == 78 ? DXGI_FORMAT_BC3_UNORM_SRGB : t.dxgi == 98 || t.dxgi == 99 ? DXGI_FORMAT_BC7_UNORM_SRGB : t.dxgi == 95 ? DXGI_FORMAT_BC6H_UF16 : 0;
        if (!f || t.arraySize != 6 || t.width != t.height) return nullptr;
        ttpf::DecodeOptions o; o.blocksOnly = true; std::vector<std::vector<uint8_t>> px; std::vector<D3D11_SUBRESOURCE_DATA> in; const UINT bb = f == DXGI_FORMAT_BC1_UNORM_SRGB ? 8 : 16;
        for (int s = 0; s < 6; s++) for (int l = 0; l < t.mipCount; l++) { o.slice = s; ttpf::Decoded m = ar.DecodeMip(t, l, o); px.push_back(std::move(m.blocks)); in.push_back({nullptr, (UINT)(std::max(1, t.width >> l) + 3) / 4 * bb, 0}); }
        for (size_t i = 0; i < px.size(); i++) in[i].pSysMem = px[i].data();
        D3D11_TEXTURE2D_DESC d = {}; d.Width = t.width; d.Height = t.height; d.MipLevels = t.mipCount; d.ArraySize = 6; d.Format = (DXGI_FORMAT)f; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_IMMUTABLE; d.BindFlags = D3D11_BIND_SHADER_RESOURCE; d.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
        ID3D11Texture2D* x = nullptr; ID3D11ShaderResourceView* srv = nullptr; if (FAILED(g_dev->CreateTexture2D(&d, in.data(), &x))) return nullptr;
        g_dev->CreateShaderResourceView(x, nullptr, &srv); x->Release(); return srv;
    } catch (std::exception& ex) { std::lock_guard<std::mutex> l(mu); LogFail(0, e, ex.what()); return nullptr; }
}

static void DropCubes(bool all) {
    for (auto it = cubes.begin(); it != cubes.end();) {
        CubeSlot& c = it->second; if (all && c.job.valid()) { c.srv = c.job.get(); c.done = true; }
        if (!all && (!c.done || c.used + 300 > frame)) { ++it; continue; }
        if (c.srv) c.srv->Release();
        cubeBytes -= c.bytes; { std::lock_guard<std::mutex> l(mu); gpuBytes -= c.bytes; } it = cubes.erase(it);
    }
}

ID3D11ShaderResourceView* Cube(uint64_t hash) {
    if (st != Ready || !hash) return nullptr;
    auto it = cubes.find(hash);
    if (it == cubes.end()) {
        Entry e; { std::lock_guard<std::mutex> l(mu); auto i = index.find(Kept(hash)); if (i == index.end()) return nullptr; e = i->second; }
        if (cubeBytes > kCubeRoom) DropCubes(false);
        it = cubes.emplace(hash, CubeSlot{}).first; it->second.bytes = (size_t)e.w * e.h * (e.dxgi == 71 || e.dxgi == 72 ? 4 : 8); it->second.job = std::async(std::launch::async, MakeCube, e);
        cubeBytes += it->second.bytes; std::lock_guard<std::mutex> l(mu); gpuBytes += it->second.bytes;
    }
    CubeSlot& c = it->second; c.used = frame;
    if (!c.done && c.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) { c.srv = c.job.get(); c.done = true; }
    return c.srv;
}

// --- pictures of lamps
static struct { std::vector<uint64_t> which; std::future<std::vector<uint16_t>> job; ID3D11ShaderResourceView* srv = nullptr; } beams;
static void DropBeams() { if (beams.job.valid()) beams.job.wait(); beams.job = {}; beams.which.clear(); if (beams.srv) { beams.srv->Release(); beams.srv = nullptr; } }
static std::vector<uint16_t> DecodeBeams(std::vector<Entry> list) {
    const int N = 256; std::vector<uint16_t> out(list.size() * N * N * 4, 0);
    for (size_t k = 0; k < list.size(); k++) if (list[k].file >= 0) try {
        ttpf::Archive& ar = Opened(list[k].file); const ttpf::Texture& t = ar.textures.at(list[k].index);
        int l = 0; while (l + 1 < t.mipCount && (t.width >> l) > N * 2) l++;
        ttpf::DecodeOptions o; o.normalZ = false; const ttpf::Decoded m = ar.DecodeMip(t, l, o); const bool high = m.codec == ttpf::Codec::BC6H;
        float lin[256]; for (int v = 0; v < 256; v++) { const float s = v / 255.0f; if (high) { const float y = powf(std::min(s, 254.5f / 255), 2.2f); lin[v] = y / (1 - y); } else lin[v] = s <= 0.04045f ? s / 12.92f : powf((s + 0.055f) / 1.055f, 2.4f); }   // (HDR: back from the tone curve of the decoder)
        for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
            const int x0 = x * m.width / N, x1 = std::max((x + 1) * m.width / N, x0 + 1), y0 = y * m.height / N, y1 = std::max((y + 1) * m.height / N, y0 + 1); float c[3] = {};
            for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++) for (int a = 0; a < 3; a++) c[a] += lin[m.rgba[((size_t)j * m.width + i) * 4 + a]];
            uint16_t* p = &out[((k * N + y) * N + x) * 4]; for (int a = 0; a < 3; a++) p[a] = DirectX::PackedVector::XMConvertFloatToHalf(c[a] / ((x1 - x0) * (y1 - y0)));
        }
    } catch (std::exception& ex) { std::lock_guard<std::mutex> g(mu); LogFail(0, list[k], ex.what()); }
    return out;
}
ID3D11ShaderResourceView* Beams(const std::vector<uint64_t>& which) {
    if (st != Ready || which.empty()) return nullptr;
    if (beams.which != which) {
        DropBeams(); beams.which = which; std::vector<Entry> list; std::lock_guard<std::mutex> l(mu);
        for (uint64_t h : which) { auto i = index.find(Kept(h)); list.push_back(i == index.end() ? Entry{-1} : i->second); }
        beams.job = std::async(std::launch::async, DecodeBeams, std::move(list));
    }
    if (beams.job.valid() && beams.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const std::vector<uint16_t> px = beams.job.get(); D3D11_TEXTURE2D_DESC d = {}; d.Width = d.Height = 256; d.MipLevels = 1; d.ArraySize = (UINT)which.size(); d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_IMMUTABLE; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        std::vector<D3D11_SUBRESOURCE_DATA> in; for (size_t k = 0; k < which.size(); k++) in.push_back({&px[k * 256 * 256 * 4], 256 * 8, 0});
        ID3D11Texture2D* t = nullptr; if (SUCCEEDED(g_dev->CreateTexture2D(&d, in.data(), &t))) {
            D3D11_SHADER_RESOURCE_VIEW_DESC v = {}; v.Format = d.Format; v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY; v.Texture2DArray.MipLevels = 1; v.Texture2DArray.ArraySize = d.ArraySize;
            g_dev->CreateShaderResourceView(t, &v, &beams.srv); t->Release(); }
    }
    return beams.srv;
}

ID3D11ShaderResourceView* Detail() { return Array(detailArray); }
ID3D11ShaderResourceView* Grain() { return Array(grainArray); }
ID3D11ShaderResourceView* Ramps() { return Array(rampArray); }

bool Busy() {
    std::lock_guard<std::mutex> l(mu);
    if (st == Scanning || grainArray.job.valid() || beams.job.valid()) return true;
    if (pending > 0 || !jobs.empty()) return true;
    for (auto& [hash, s] : slots) if (s.busy) return true;
    for (auto& [hash, c] : cubes) if (!c.done) return true;
    return false;
}

void Clear() {
    DropCubes(true);
    std::lock_guard<std::mutex> l(mu); era++;
    for (auto it = slots.begin(); it != slots.end();) {
        if (it->second.busy || it->second.st == Slot::Queued) { ++it; continue; }       // a worker may have it
        if (it->second.srv) it->second.srv->Release();
        gpuBytes -= it->second.bytes;
        it = slots.erase(it);
    }
}

std::string Kinds() {
    std::lock_guard<std::mutex> l(mu);
    std::map<std::string, std::pair<int, size_t>> k;
    for (auto& [hash, s] : slots) if (s.srv) {
        auto mk = metalKeys.find(hash); auto it = index.find(mk == metalKeys.end() ? hash : mk->second);
        auto& x = k[std::string(it == index.end() ? "?" : ttpf::DxgiName(it->second.dxgi)) + (s.two ? " small map" : s.bc ? " packed" : " unpacked") + " " + std::to_string(s.side)];
        x.first++; x.second += s.bytes;
    }
    std::string o;
    for (auto& [n, x] : k) { char b[160]; snprintf(b, sizeof b, "%-28s %6d %8.1f MB\n", n.c_str(), x.first, x.second / 1048576.0); o += b; }
    return o;
}

size_t Short() { return shortOf + cardOver; }
size_t GpuBytes() { std::lock_guard<std::mutex> l(mu); return gpuBytes; }

void Counts(int& ready, int& bad, int& missing) {
    std::lock_guard<std::mutex> l(mu);
    ready = bad = 0;
    for (auto& [hash, s] : slots) { ready += s.srv != nullptr; bad += s.st == Slot::Bad; }
    missing = (int)missingSet.size();
}

} // namespace atlas
