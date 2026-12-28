#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "ttpf.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <set>
#include <fstream>
#include <chrono>

#ifdef TTPF_HAVE_BCPACK
extern "C" {
int bcpack_decode(uint8_t codec, const uint8_t* chunk, size_t chunkLen, size_t blocks, uint8_t* out, size_t outLen, char* err, size_t errLen);
int bcpack_bc6h_rgba(const uint8_t* blocks, size_t blocksLen, size_t bw, size_t bh, size_t w, size_t h, int isSigned, uint8_t* out, size_t outLen);
}
#endif

namespace ttpf {
#ifdef TTPF_HAVE_BCPACK
bool HaveBCPack() { return true; }
#else
bool HaveBCPack() { return false; }
#endif
static bool IsBCPack(uint32_t codec) { return codec >= 0x04 && codec <= 0x1C; }
static int BCPackBlockBytes(uint32_t codec) { return (codec == 0x04 || codec == 0x10) ? 8 : 16; }

// ============================================================ yardımcılar
static inline uint32_t U32(const uint8_t* b) { return b[0] | (b[1] << 8) | (b[2] << 16) | ((uint32_t)b[3] << 24); }
static inline uint16_t U16(const uint8_t* b) { return (uint16_t)(b[0] | (b[1] << 8)); }

std::string Hex(uint64_t v, int width) {
    char buf[32]; snprintf(buf, sizeof buf, "0x%0*llX", width, (unsigned long long)v); return buf;
}
std::string FmtBytes(uint64_t n) {
    char b[32];
    if (n >= (1ull << 30)) snprintf(b, sizeof b, "%.2f GB", n / 1073741824.0);
    else if (n >= (1ull << 20)) snprintf(b, sizeof b, "%.1f MB", n / 1048576.0);
    else if (n >= 1024) snprintf(b, sizeof b, "%.1f KB", n / 1024.0);
    else snprintf(b, sizeof b, "%llu B", (unsigned long long)n);
    return b;
}
std::string Utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0'); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr); return s;
}
std::wstring Wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0'); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n); return w;
}

const char* CodecName(Codec c) {
    switch (c) { case Codec::BC1: return "BC1"; case Codec::BC3: return "BC3"; case Codec::BC4: return "BC4";
    case Codec::BC5: return "BC5"; case Codec::BC7: return "BC7"; case Codec::BC6H: return "BC6H"; case Codec::Raw: return "Uncompressed"; case Codec::BC2: return "BC2"; }
    return "?";
}
int BlockBytes(Codec c) { return (c == Codec::BC1 || c == Codec::BC4) ? 8 : 16; }
bool CodecSupported(Codec c) { return c != Codec::BC6H || HaveBCPack(); }   // Raw: see RawBytes
// Bytes per texel of the uncompressed formats the decoder reads; 0 for the rest
int RawBytes(int dx) {
    switch (dx) { case 61: case 65: return 1; case 54: return 2; case 28: case 29: case 87: case 91: return 4; case 10: case 11: return 8; }
    return 0;
}

// DXGI_FORMAT -> çözücü. Format kodu = (dxgi << 3) | kuyruk dışı mip sayısı.
static Codec CodecFromDxgi(int dx) {
    if (dx >= 70 && dx <= 72) return Codec::BC1;
    if (dx >= 73 && dx <= 75) return Codec::BC2;
    if (dx >= 76 && dx <= 78) return Codec::BC3;
    if (dx >= 79 && dx <= 81) return Codec::BC4;
    if (dx >= 82 && dx <= 84) return Codec::BC5;
    if (dx >= 94 && dx <= 96) return Codec::BC6H;
    if (dx >= 97 && dx <= 99) return Codec::BC7;
    return Codec::Raw;
}
const char* DxgiName(int dx) {
    switch (dx) {
    case 28: return "R8G8B8A8_UNORM"; case 29: return "R8G8B8A8_UNORM_SRGB"; case 61: return "R8_UNORM"; case 65: return "A8_UNORM";
    case 70: return "BC1_TYPELESS"; case 71: return "BC1_UNORM"; case 72: return "BC1_UNORM_SRGB";
    case 73: return "BC2_TYPELESS"; case 74: return "BC2_UNORM"; case 75: return "BC2_UNORM_SRGB";
    case 76: return "BC3_TYPELESS"; case 77: return "BC3_UNORM"; case 78: return "BC3_UNORM_SRGB";
    case 79: return "BC4_TYPELESS"; case 80: return "BC4_UNORM"; case 81: return "BC4_SNORM";
    case 82: return "BC5_TYPELESS"; case 83: return "BC5_UNORM"; case 84: return "BC5_SNORM";
    case 87: return "B8G8R8A8_UNORM"; case 91: return "B8G8R8A8_UNORM_SRGB";
    case 94: return "BC6H_TYPELESS"; case 95: return "BC6H_UF16"; case 96: return "BC6H_SF16";
    case 97: return "BC7_TYPELESS"; case 98: return "BC7_UNORM"; case 99: return "BC7_UNORM_SRGB";
    }
    return "?";
}
const char* ChunkCodecName(uint32_t c) {
    switch (c) {
    case 0x00: return "raw"; case 0x20: return "zlib"; case 0x04: return "BCPack BC1"; case 0x08: return "BCPack BC2?";
    case 0x0C: return "BCPack BC3"; case 0x10: return "BCPack BC4"; case 0x14: return "BCPack BC5";
    case 0x18: return "BCPack BC6H"; case 0x1C: return "BCPack BC7";
    }
    return "unknown";
}

// ============================================================ inflate (RFC 1950/1951)
// Parçaların sonunda hizalama dolgusu var; kendi inflate'imiz akışın sonunda durur ve dolguyu yok sayar.
namespace {
const uint16_t LBASE[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
const uint8_t LEXT[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
const uint16_t DBASE[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
const uint8_t DEXT[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
const uint8_t CLORD[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
struct Huff { uint16_t counts[16]; uint16_t symbols[320]; };
void BuildHuff(Huff& h, const uint8_t* len, int n) {
    uint16_t offs[16] = {};
    memset(h.counts, 0, sizeof h.counts);
    for (int i = 0; i < n; i++) h.counts[len[i]]++;
    h.counts[0] = 0;
    for (int i = 1; i < 16; i++) offs[i] = offs[i - 1] + h.counts[i - 1];
    for (int i = 0; i < n; i++) if (len[i]) h.symbols[offs[len[i]]++] = (uint16_t)i;
}
struct BitIn {
    const uint8_t* s; size_t n, pos = 2; uint32_t buf = 0; int cnt = 0;
    uint32_t bits(int k) {
        while (cnt < k) { if (pos >= n) throw std::runtime_error("zlib: data ended early"); buf |= (uint32_t)s[pos++] << cnt; cnt += 8; }
        uint32_t v = buf & ((1u << k) - 1); buf >>= k; cnt -= k; return v;
    }
    int sym(const Huff& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; len++) {
            code |= (int)bits(1);
            int c = h.counts[len];
            if (code - c < first) return h.symbols[index + (code - first)];
            index += c; first += c; first <<= 1; code <<= 1;
        }
        throw std::runtime_error("zlib: invalid Huffman code");
    }
};
}

std::vector<uint8_t> Inflate(const uint8_t* src, size_t n) {
    if (n < 2 || (src[0] & 0x0F) != 8) throw std::runtime_error("not a zlib header");
    BitIn in{src, n};
    std::vector<uint8_t> out; out.reserve(n * 4);
    static Huff fixedL, fixedD; static bool fixedInit = false;
    if (!fixedInit) {
        uint8_t l[288]; for (int i = 0; i < 288; i++) l[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        BuildHuff(fixedL, l, 288);
        uint8_t d[30]; memset(d, 5, 30); BuildHuff(fixedD, d, 30);
        fixedInit = true;
    }
    Huff dl, dd;
    int last = 0;
    while (!last) {
        last = (int)in.bits(1);
        int type = (int)in.bits(2);
        if (type == 0) {
            in.buf = 0; in.cnt = 0;
            if (in.pos + 4 > n) throw std::runtime_error("zlib: data ended early");
            size_t len = src[in.pos] | (src[in.pos + 1] << 8); in.pos += 4;
            if (in.pos + len > n) throw std::runtime_error("zlib: data ended early");
            out.insert(out.end(), src + in.pos, src + in.pos + len); in.pos += len;
            continue;
        }
        const Huff* L; const Huff* D;
        if (type == 1) { L = &fixedL; D = &fixedD; }
        else if (type == 2) {
            int hlit = (int)in.bits(5) + 257, hdist = (int)in.bits(5) + 1, hclen = (int)in.bits(4) + 4;
            uint8_t cl[19] = {};
            for (int i = 0; i < hclen; i++) cl[CLORD[i]] = (uint8_t)in.bits(3);
            Huff ch; BuildHuff(ch, cl, 19);
            uint8_t lens[320] = {};
            for (int i = 0; i < hlit + hdist;) {
                int s = in.sym(ch);
                if (s < 16) lens[i++] = (uint8_t)s;
                else {
                    int rep; uint8_t v = 0;
                    if (s == 16) { if (!i) throw std::runtime_error("zlib: corrupt"); v = lens[i - 1]; rep = 3 + (int)in.bits(2); }
                    else if (s == 17) rep = 3 + (int)in.bits(3); else rep = 11 + (int)in.bits(7);
                    while (rep-- && i < hlit + hdist) lens[i++] = v;
                }
            }
            BuildHuff(dl, lens, hlit); BuildHuff(dd, lens + hlit, hdist);
            L = &dl; D = &dd;
        } else throw std::runtime_error("zlib: invalid block type");
        for (;;) {
            int s = in.sym(*L);
            if (s < 256) { out.push_back((uint8_t)s); continue; }
            if (s == 256) break;
            int li = s - 257; if (li >= 29) throw std::runtime_error("zlib: corrupt");
            size_t len = LBASE[li] + in.bits(LEXT[li]);
            int di = in.sym(*D); if (di >= 30) throw std::runtime_error("zlib: corrupt");
            size_t dist = DBASE[di] + in.bits(DEXT[di]);
            if (dist > out.size()) throw std::runtime_error("zlib: bad distance");
            size_t st = out.size() - dist;
            for (size_t k = 0; k < len; k++) out.push_back(out[st + k]);
        }
    }
    return out;
}

// ============================================================ BC çözücüler
static void BC1Block(const uint8_t* b, uint8_t* px, bool allowAlpha) {
    uint16_t c0 = U16(b), c1 = U16(b + 2);
    int p[16];
    auto exp = [](uint16_t c, int* o) { o[0] = ((c >> 11) & 31) * 255 / 31; o[1] = ((c >> 5) & 63) * 255 / 63; o[2] = (c & 31) * 255 / 31; o[3] = 255; };
    exp(c0, p); exp(c1, p + 4);
    if (c0 > c1 || !allowAlpha) {
        for (int k = 0; k < 3; k++) { p[8 + k] = (2 * p[k] + p[4 + k]) / 3; p[12 + k] = (p[k] + 2 * p[4 + k]) / 3; }
        p[11] = p[15] = 255;
    } else {
        for (int k = 0; k < 3; k++) { p[8 + k] = (p[k] + p[4 + k]) / 2; p[12 + k] = 0; }
        p[11] = 255; p[15] = 0;
    }
    uint32_t idx = U32(b + 4);
    for (int i = 0; i < 16; i++) { int s = ((idx >> (2 * i)) & 3) * 4; for (int c = 0; c < 4; c++) px[i * 4 + c] = (uint8_t)p[s + c]; }
}
// ch: hedef kanal; gray: true ise RGB'nin hepsine yaz
static void BC4Block(const uint8_t* b, uint8_t* px, int ch, bool gray) {
    int a0 = b[0], a1 = b[1], pal[8];
    pal[0] = a0; pal[1] = a1;
    if (a0 > a1) for (int i = 1; i <= 6; i++) pal[1 + i] = ((7 - i) * a0 + i * a1) / 7;
    else { for (int i = 1; i <= 4; i++) pal[1 + i] = ((5 - i) * a0 + i * a1) / 5; pal[6] = 0; pal[7] = 255; }
    uint64_t bits = 0; for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
    for (int i = 0; i < 16; i++) {
        uint8_t v = (uint8_t)pal[(bits >> (3 * i)) & 7];
        if (gray) { px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = v; px[i * 4 + 3] = 255; }
        else px[i * 4 + ch] = v;
    }
}
static void BC3Block(const uint8_t* b, uint8_t* px) { BC1Block(b + 8, px, false); BC4Block(b, px, 3, false); }
static void BC2Block(const uint8_t* b, uint8_t* px) {      // 4 bit alpha per texel, then a BC1 colour block
    BC1Block(b + 8, px, false);
    for (int i = 0; i < 16; i++) px[i * 4 + 3] = (uint8_t)(((b[i / 2] >> (i & 1 ? 4 : 0)) & 15) * 17);
}
static void BC5Block(const uint8_t* b, uint8_t* px, bool normalZ) {
    BC4Block(b, px, 0, false); BC4Block(b + 8, px, 1, false);
    for (int i = 0; i < 16; i++) {
        if (normalZ) {
            float x = px[i * 4] / 127.5f - 1, y = px[i * 4 + 1] / 127.5f - 1;
            float z = std::sqrt(std::max(0.0f, 1 - x * x - y * y));
            px[i * 4 + 2] = (uint8_t)std::lround((z * 0.5f + 0.5f) * 255);
        } else px[i * 4 + 2] = 0;
        px[i * 4 + 3] = 255;
    }
}

// ---- BC7 ----
static const uint16_t P2[64] = {0xCCCC,0x8888,0xEEEE,0xECC8,0xC880,0xFEEC,0xFEC8,0xEC80,0xC800,0xFFEC,0xFE80,0xE800,0xFFE8,0xFF00,0xFFF0,0xF000,
    0xF710,0x008E,0x7100,0x08CE,0x008C,0x7310,0x3100,0x8CCE,0x088C,0x3110,0x6666,0x366C,0x17E8,0x0FF0,0x718E,0x399C,
    0xAAAA,0xF0F0,0x5A5A,0x33CC,0x3C3C,0x55AA,0x9696,0xA55A,0x73CE,0x13C8,0x324C,0x3BDC,0x6996,0xC33C,0x9966,0x0660,
    0x0272,0x04E4,0x4E40,0x2720,0xC936,0x936C,0x39C6,0x639C,0x9336,0x9CC6,0x817E,0xE718,0xCCF0,0x0FCC,0x7744,0xEE22};
static const char* P3S[64] = {
    "0011001102212222","0001001122112221","0000200122112211","0222002200110111","0000000011221122","0011001100220022","0022002211111111","0011001122112211",
    "0000000011112222","0000111111112222","0000111122222222","0012001200120012","0112011201120112","0122012201220122","0011011211221222","0011200122002220",
    "0001001101121122","0111001120012200","0000112211221122","0022002200221111","0111011102220222","0001000122212221","0000001101220122","0000110022102210",
    "0122012200110000","0012001211222222","0110122112210110","0000011012211221","0022110211020022","0110011020022222","0011012201220011","0000200022112221",
    "0000000211221222","0222002200120011","0011001200220222","0120012001200120","0000111122220000","0120120120120120","0120201212010120","0011220011220011",
    "0011112222000011","0101010122222222","0000000021212121","0022112200221122","0022001100220011","0220122102201221","0101222222220101","0000212121212121",
    "0101010101012222","0222011102220111","0002111200021112","0000211221122112","0222011101110222","0002111211120002","0110011001102222","0000000021122112",
    "0110011022222222","0022001100110022","0022112211220022","0000000000002112","0002000100020001","0222122202221222","0101222222222222","0111201122012220"};
static const uint8_t A2[64] = {15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,2,8,2,2,8,8,15,2,8,2,2,8,8,2,2,
    15,15,6,8,2,8,15,15,2,8,2,2,2,15,15,6,6,2,6,8,15,15,2,2,15,15,15,15,15,2,2,15};
static const uint8_t A3a[64] = {3,3,15,15,8,3,15,15,8,8,6,6,6,5,3,3,3,3,8,15,3,3,6,10,5,8,8,6,8,5,15,15,
    8,15,3,5,6,10,8,15,15,3,15,5,15,15,15,15,3,15,5,5,5,8,5,10,5,10,8,13,15,12,3,3};
static const uint8_t A3b[64] = {15,8,8,3,15,15,3,8,15,15,15,15,15,15,15,8,15,8,15,3,15,8,15,8,3,15,6,10,15,15,10,8,
    15,3,15,10,10,8,9,10,6,15,8,15,3,6,6,8,15,3,15,15,15,15,15,15,15,15,15,15,3,15,15,8};
static const int W2[4] = {0,21,43,64}, W3[8] = {0,9,18,27,37,46,55,64}, W4[16] = {0,4,9,13,17,21,26,30,34,38,43,47,51,55,60,64};
static const int* Wt(int bits) { return bits == 2 ? W2 : bits == 3 ? W3 : W4; }
//                       NS PB RB ISB CB AB EPB SPB IB IB2
static const int M7[8][10] = {{3,4,0,0,4,0,1,0,3,0},{2,6,0,0,6,0,0,1,3,0},{3,6,0,0,5,0,0,0,2,0},{2,6,0,0,7,0,1,0,2,0},
    {1,0,2,1,5,6,0,0,2,3},{1,0,2,0,7,8,0,0,2,2},{1,0,0,0,7,7,1,0,4,0},{2,6,0,0,5,5,1,0,2,0}};

static void BC7Block(const uint8_t* b, uint8_t* px) {
    int pos = 0;
    auto bits = [&](int n) { int v = 0; for (int i = 0; i < n; i++, pos++) v |= ((b[pos >> 3] >> (pos & 7)) & 1) << i; return v; };
    int mode = 0;
    while (mode < 8 && !bits(1)) mode++;
    if (mode == 8) { memset(px, 0, 64); return; }
    const int* M = M7[mode];
    int NS = M[0], PB = M[1], RB = M[2], ISB = M[3], CB = M[4], AB = M[5], EPB = M[6], SPB = M[7], IB = M[8], IB2 = M[9];
    int part = bits(PB), rot = bits(RB), isb = bits(ISB);
    int ep[6][4];
    for (int i = 0; i < NS * 2; i++) { ep[i][0] = ep[i][1] = ep[i][2] = 0; ep[i][3] = 255; }
    for (int c = 0; c < 3; c++) for (int i = 0; i < NS * 2; i++) ep[i][c] = bits(CB);
    if (AB) for (int i = 0; i < NS * 2; i++) ep[i][3] = bits(AB);
    int cb = CB, ab = AB;
    if (EPB) {
        for (int i = 0; i < NS * 2; i++) { int p = bits(1); for (int c = 0; c < 3; c++) ep[i][c] = (ep[i][c] << 1) | p; if (AB) ep[i][3] = (ep[i][3] << 1) | p; }
        cb++; if (AB) ab++;
    } else if (SPB) {
        for (int s = 0; s < NS; s++) { int p = bits(1); for (int i = s * 2; i < s * 2 + 2; i++) for (int c = 0; c < 3; c++) ep[i][c] = (ep[i][c] << 1) | p; }
        cb++;
    }
    auto ex = [](int v, int n) { v <<= (8 - n); return v | (v >> n); };
    for (int i = 0; i < NS * 2; i++) { for (int c = 0; c < 3; c++) ep[i][c] = ex(ep[i][c], cb); ep[i][3] = AB ? ex(ep[i][3], ab) : 255; }
    auto subsetOf = [&](int i) { return NS == 1 ? 0 : NS == 2 ? (P2[part] >> i) & 1 : P3S[part][i] - '0'; };
    auto isAnchor = [&](int i) { if (i == 0) return true; if (NS == 2) return i == A2[part]; if (NS == 3) return i == A3a[part] || i == A3b[part]; return false; };
    int idx1[16], idx2[16] = {};
    for (int i = 0; i < 16; i++) idx1[i] = bits(isAnchor(i) ? IB - 1 : IB);
    if (IB2) for (int i = 0; i < 16; i++) idx2[i] = bits(i == 0 ? IB2 - 1 : IB2);
    for (int i = 0; i < 16; i++) {
        int s = subsetOf(i); const int* e0 = ep[s * 2]; const int* e1 = ep[s * 2 + 1];
        int ci, ai; const int *cw, *aw;
        if (!IB2) { ci = ai = idx1[i]; cw = aw = Wt(IB); }
        else if (isb) { ci = idx2[i]; cw = Wt(IB2); ai = idx1[i]; aw = Wt(IB); }
        else { ci = idx1[i]; cw = Wt(IB); ai = idx2[i]; aw = Wt(IB2); }
        uint8_t* d = px + i * 4;
        for (int c = 0; c < 3; c++) d[c] = (uint8_t)(((64 - cw[ci]) * e0[c] + cw[ci] * e1[c] + 32) >> 6);
        d[3] = (uint8_t)(((64 - aw[ai]) * e0[3] + aw[ai] * e1[3] + 32) >> 6);
        if (rot) std::swap(d[3], d[rot - 1]);
    }
}

void DecodeBC(Codec c, const uint8_t* blocks, size_t nbytes, int w, int h, uint8_t* out, bool normalZ, bool bc6hSigned) {
    int bw = (w + 3) / 4, bh = (h + 3) / 4, bb = BlockBytes(c);
#ifdef TTPF_HAVE_BCPACK
    if (c == Codec::BC6H) {   // bcpack-rs: ton eşlemeli HDR önizleme
        std::vector<uint8_t> tmp((size_t)bw * bh * 16, 0); memcpy(tmp.data(), blocks, std::min(nbytes, tmp.size()));
        if (bcpack_bc6h_rgba(tmp.data(), tmp.size(), bw, bh, w, h, bc6hSigned ? 1 : 0, out, (size_t)w * h * 4) != 0) memset(out, 0, (size_t)w * h * 4);
        return;
    }
#else
    (void)bc6hSigned;
#endif
    uint8_t px[64];
    for (int by = 0; by < bh; by++) for (int bx = 0; bx < bw; bx++) {
        size_t o = ((size_t)by * bw + bx) * bb;
        if (o + bb > nbytes) continue;
        const uint8_t* b = blocks + o;
        switch (c) {
        case Codec::BC1: BC1Block(b, px, true); break;
        case Codec::BC3: BC3Block(b, px); break;
        case Codec::BC2: BC2Block(b, px); break;
        case Codec::BC4: BC4Block(b, px, 0, true); break;
        case Codec::BC5: BC5Block(b, px, normalZ); break;
        case Codec::BC7: BC7Block(b, px); break;
        default: memset(px, 0, 64); break;
        }
        for (int py = 0; py < 4; py++) {
            int Y = by * 4 + py; if (Y >= h) break;
            for (int pxi = 0; pxi < 4; pxi++) {
                int X = bx * 4 + pxi; if (X >= w) break;
                memcpy(out + ((size_t)Y * w + X) * 4, px + (py * 4 + pxi) * 4, 4);
            }
        }
    }
}

// ============================================================ swizzle
// Desen: blok indeksinin bitleri (LSB'den) 'x' ya da 'y' koordinatına gider; karolar satır satır dizilir.
//  Karo modu 1-3 (4 KB):   8 bayt: x y y x x y x y x      16 bayt: y y x x y x y x
//  Karo modu 0 (64 KB):    8 bayt: x y x x y y x y x y x y x   16 bayt: x y x y y x y x y x y x
// İlk sürümde test ile bulduk; 4 KB desenlerinin son biti ve kuyruk düzeni bcpack-rs ile doğrulandı.
// Uncompressed formats tile the same way, one element per texel (bytes 1, 2, 4; 8 and 16 share the BC patterns).
// Found from the images (edge smoothness and continuity across tile borders), they are AMD's standard
// 4 KB patterns; the 64 KB ones were found the same way.
static const char* BASE_2K[5] = {"xxxxyyyyyxyx", "xxxyyyxyxyx", "xxyyyxyxyx", "xyyxxyxyx", "yyxxyxyx"};
static const char* BASE_64K[5] = {"xxxyyyxyyxyxyxyx", "xxxyyyxyxyxyxyx", "xxyyxyyxyxyxyx", "xyxxyyxyxyxyx", "xyxyyxyxyxyx"};
std::string TilePattern(int bb, int tileMode) {
    int i = bb <= 1 ? 0 : bb == 2 ? 1 : bb == 4 ? 2 : bb == 8 ? 3 : 4;
    return (tileMode == 0 ? BASE_64K : BASE_2K)[i];
}
static bool IsPow2(int n) { return n > 0 && (n & (n - 1)) == 0; }
static int Log2(int n) { int l = 0; while ((1 << l) < n) l++; return l; }

std::string FullPattern(const std::string& base, int bw, int bh) {
    if (!IsPow2(bw) || !IsPow2(bh)) return {};
    int LX = Log2(bw), LY = Log2(bh); std::string out;
    for (char c : base) { if (c == 'x' && LX > 0) { out += 'x'; LX--; } else if (c == 'y' && LY > 0) { out += 'y'; LY--; } }
    out.append(LX, 'x'); out.append(LY, 'y');
    return out;
}
bool ValidPattern(const std::string& p, int bw, int bh) {
    if (p.empty() || !IsPow2(bw) || !IsPow2(bh)) return false;
    int nx = 0; for (char c : p) { if (c == 'x') nx++; else if (c != 'y') return false; }
    return nx == Log2(bw) && (int)p.size() - nx == Log2(bh);
}
static std::vector<int> BlockMap(int bw, int bh, const std::string& bits) {
    size_t N = (size_t)bw * bh; std::vector<int> m(N);
    for (size_t i = 0; i < N; i++) {
        int x = 0, y = 0, cx = 0, cy = 0;
        for (size_t b = 0; b < bits.size(); b++) { int v = (int)((i >> b) & 1); if (bits[b] == 'x') x |= v << cx++; else y |= v << cy++; }
        m[i] = y * bw + x;
    }
    return m;
}
std::vector<uint8_t> Unswizzle(const uint8_t* src, int bw, int bh, int bb, const std::string& bits) {
    size_t N = (size_t)bw * bh; std::vector<uint8_t> out(N * bb);
    if (!ValidPattern(bits, bw, bh)) { memcpy(out.data(), src, out.size()); return out; }
    auto m = BlockMap(bw, bh, bits);
    for (size_t i = 0; i < N; i++) memcpy(out.data() + (size_t)m[i] * bb, src + i * bb, bb);
    return out;
}

// Karo deseni + satır satır karolar; bölge genişliği karo sayısının 2'nin kuvveti olmasını gerektirmez.
static std::vector<uint8_t> Untile(const uint8_t* src, int pwb, int phb, int bb, const std::string& tile) {
    int tx = 0, ty = 0; for (char c : tile) (c == 'x' ? tx : ty)++;
    int tw = 1 << tx, th = 1 << ty, tl = (int)tile.size();
    std::vector<int> lx(1 << tl), ly(1 << tl);
    for (int j = 0; j < (1 << tl); j++) {
        int x = 0, y = 0, xi = 0, yi = 0;
        for (int b = 0; b < tl; b++) { int v = (j >> b) & 1; if (tile[b] == 'x') x |= v << xi++; else y |= v << yi++; }
        lx[j] = x; ly[j] = y;
    }
    int tpr = std::max(1, (pwb + tw - 1) / tw);
    size_t N = (size_t)pwb * phb; std::vector<uint8_t> out(N * bb);
    for (size_t i = 0; i < N; i++) {
        size_t k = i >> tl; int x = (int)(k % tpr) * tw + lx[i & ((1 << tl) - 1)], y = (int)(k / tpr) * th + ly[i & ((1 << tl) - 1)];
        if (x < pwb && y < phb) memcpy(out.data() + ((size_t)y * pwb + x) * bb, src + i * bb, bb);
    }
    return out;
}

// Deseni görüntüden bulur: bloklar lineer çözülür, komşu blokların kenar pikselleri
// arasındaki farkı en aza indiren bit sırası yerel aramayla aranır.
FindResult FindPattern(const std::vector<uint8_t>& raw, Codec c, int w, int h, const std::vector<std::string>& extra,
                       const std::function<void(float, const std::string&)>& progress, const std::atomic<bool>& cancel) {
    int bw = w / 4, bh = h / 4; size_t N = (size_t)bw * bh;
    if (!IsPow2(bw) || !IsPow2(bh)) throw std::runtime_error("Size is not a power of two");
    std::vector<uint8_t> lin((size_t)w * h * 4);
    DecodeBC(c, raw.data(), raw.size(), w, h, lin.data(), false);
    std::vector<float> E(N * 48);
    for (size_t k = 0; k < N; k++) {
        int bx = (int)(k % bw), by = (int)(k / bw);
        auto P = [&](int x, int y, int ch) { return (float)lin[(((size_t)by * 4 + y) * w + bx * 4 + x) * 4 + ch]; };
        for (int j = 0; j < 4; j++) for (int ch = 0; ch < 3; ch++) {
            E[k * 48 + j * 3 + ch] = P(0, j, ch); E[k * 48 + 12 + j * 3 + ch] = P(3, j, ch);
            E[k * 48 + 24 + j * 3 + ch] = P(j, 0, ch); E[k * 48 + 36 + j * 3 + ch] = P(j, 3, ch);
        }
    }
    std::vector<int> at(N);
    auto score = [&](const std::string& bits) {
        auto m = BlockMap(bw, bh, bits);
        for (size_t i = 0; i < N; i++) at[m[i]] = (int)i;
        double s = 0;
        for (int y = 0; y < bh; y++) for (int x = 0; x < bw; x++) {
            const float* k = &E[(size_t)at[(size_t)y * bw + x] * 48];
            if (x + 1 < bw) { const float* r = &E[(size_t)at[(size_t)y * bw + x + 1] * 48]; for (int j = 0; j < 12; j++) s += std::fabs(k[12 + j] - r[j]); }
            if (y + 1 < bh) { const float* r = &E[(size_t)at[(size_t)(y + 1) * bw + x] * 48]; for (int j = 0; j < 12; j++) s += std::fabs(k[36 + j] - r[24 + j]); }
        }
        return s;
    };
    std::vector<std::string> starts;
    auto add = [&](const std::string& base) { auto p = FullPattern(base, bw, bh); if (!p.empty() && std::find(starts.begin(), starts.end(), p) == starts.end()) starts.push_back(p); };
    for (auto* b : BASE_2K) add(b);
    for (auto* b : BASE_64K) add(b);
    for (auto& b : extra) if (ValidPattern(b, bw, bh)) add(b);
    FindResult best; bool have = false;
    for (size_t si = 0; si < starts.size(); si++) {
        std::string pat = starts[si]; double cur = score(pat); bool imp = true;
        while (imp) {
            imp = false;
            for (size_t p = 0; p < pat.size(); p++) for (size_t q = p + 1; q < pat.size(); q++) {
                if (pat[p] == pat[q]) continue;
                if (cancel) throw std::runtime_error("Cancelled");
                std::string np = pat; std::swap(np[p], np[q]);
                double s = score(np);
                if (s < cur) { cur = s; pat = np; imp = true; }
            }
            if (progress) progress((si + 0.5f) / starts.size(), pat);
        }
        if (!have || cur < best.score) { best = {pat, cur}; have = true; }
        if (progress) progress((float)(si + 1) / starts.size(), best.pattern);
    }
    return best;
}

// ============================================================ öğrenilen desenler
static std::mutex g_learnMutex;
static std::map<std::string, std::string> g_learned;
std::string LearnKey(const Texture& t, int bb, int bw, int bh) {
    return std::string(t.bTop == 0 ? "z" : "s") + "|" + std::to_string(bb) + "|" + std::to_string(bw) + "x" + std::to_string(bh);
}
void LearnSet(const std::string& k, const std::string& p) { std::lock_guard<std::mutex> l(g_learnMutex); g_learned[k] = p; }
std::string LearnGet(const std::string& k) { std::lock_guard<std::mutex> l(g_learnMutex); auto it = g_learned.find(k); return it == g_learned.end() ? "" : it->second; }
void LearnLoad(const std::wstring& file) {
    std::ifstream f(file); std::string k, v;
    std::lock_guard<std::mutex> l(g_learnMutex);
    while (f >> k >> v) g_learned[k] = v;
}
void LearnSave(const std::wstring& file) {
    std::ofstream f(file); std::lock_guard<std::mutex> l(g_learnMutex);
    for (auto& [k, v] : g_learned) f << k << ' ' << v << '\n';
}

// ============================================================ arşiv
// The unpacked chunks last used, of every archive together: with a store for each, the map's ~100 atlases held 1.5 GB
namespace {
struct ChunkStore {
    struct Key { const Archive* a; int i; bool operator==(const Key& o) const { return a == o.a && i == o.i; } };
    struct Hash { size_t operator()(const Key& k) const { return ((size_t)k.a >> 4) * 0x9E3779B97F4A7C15ull ^ (size_t)k.i * 0xC2B2AE3D27D4EB4Full; } };
    struct Item { Key key; Bytes data; };
    static constexpr size_t kMost = 256u << 20;
    std::mutex mu; std::list<Item> items; std::unordered_map<Key, std::list<Item>::iterator, Hash> at; size_t bytes = 0;
    void Drop(std::list<Item>::iterator it) { bytes -= it->data->size(); at.erase(it->key); items.erase(it); }
    Bytes Get(Key k) { std::lock_guard<std::mutex> l(mu); auto q = at.find(k); if (q == at.end()) return nullptr; items.splice(items.begin(), items, q->second); return q->second->data; }
    void Put(Key k, const Bytes& d) {
        std::lock_guard<std::mutex> l(mu); if (at.count(k)) return;       // (another thread was faster)
        items.push_front({k, d}); at[k] = items.begin(); bytes += d->size();
        while (bytes > kMost && items.size() > 1) Drop(std::prev(items.end()));
    }
    void Forget(const Archive* a) { std::lock_guard<std::mutex> l(mu); for (auto it = items.begin(); it != items.end();) { auto q = it++; if (q->key.a == a) Drop(q); } }
};
ChunkStore& Store() { static ChunkStore* s = new ChunkStore; return *s; }      // (never destroyed: archives may outlive it)
}

Archive::~Archive() { Store().Forget(this); if (file_) CloseHandle((HANDLE)file_); }

std::vector<uint8_t> Archive::ReadRaw(uint64_t off, size_t n) {
    std::vector<uint8_t> buf(n);
    std::lock_guard<std::mutex> l(ioMutex_);
    LARGE_INTEGER li; li.QuadPart = (LONGLONG)off;
    if (!SetFilePointerEx((HANDLE)file_, li, nullptr, FILE_BEGIN)) throw std::runtime_error("Could not seek in file");
    size_t got = 0;
    while (got < n) {
        DWORD r = 0, want = (DWORD)std::min<size_t>(n - got, 1u << 30);
        if (!ReadFile((HANDLE)file_, buf.data() + got, want, &r, nullptr) || r == 0) break;
        got += r;
    }
    buf.resize(got);
    return buf;
}

std::unique_ptr<Archive> Archive::Open(const std::wstring& path) {
    std::unique_ptr<Archive> a(new Archive());
    a->path = path;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("Could not open file");
    a->file_ = h;
    LARGE_INTEGER sz; GetFileSizeEx(h, &sz); a->fileSize = (uint64_t)sz.QuadPart;

    auto head = a->ReadRaw(0, 32);
    if (head.size() < 24 || memcmp(head.data(), "RDS5", 4) != 0) throw std::runtime_error("No RDS5 signature - this is not a .ttpf file");
    a->header.count = U32(&head[4]);
    a->header.unk08 = U32(&head[8]);
    a->header.unk0C = U32(&head[12]);
    a->header.etpfOff = (uint64_t)U32(&head[16]) * 256;

    // Ana dizin: 64 bitlik kayıtlar. Her kayıt bir sonrakine kadar uzanır (dosyada ve sanal adreste);
    // son kayıt bitiş işaretidir, ondan sonra bir sıfır satır gelebilir.
    auto tbl = a->ReadRaw(0x18, (size_t)a->header.count * 8);
    if (tbl.size() < (size_t)a->header.count * 8) throw std::runtime_error("Could not read the directory");
    uint32_t n = a->header.count;
    if (n >= 3 && !U32(&tbl[(n - 1) * 8]) && !U32(&tbl[(n - 1) * 8 + 4])) n--;
    auto vat = [](uint32_t lo, uint32_t hi) { return ((uint64_t)(lo >> 30) | ((uint64_t)(hi & 0xFFFFF) << 2)) << 12; };
    for (uint32_t i = 0; i + 1 < n; i++) {
        uint32_t lo = U32(&tbl[i * 8]), hi = U32(&tbl[i * 8 + 4]);
        uint32_t lo2 = U32(&tbl[(i + 1) * 8]), hi2 = U32(&tbl[(i + 1) * 8 + 4]);
        Chunk c;
        c.id = (int)i; c.lo = lo; c.hi = hi;
        c.offset = (uint64_t)(lo & 0x3FFFFFF) << 8;
        c.flags = (lo >> 24) & 0x3C;
        c.vstart = vat(lo, hi); c.vlen = vat(lo2, hi2) - c.vstart;
        c.vpage = (uint32_t)(c.vstart >> 12);
        c.unk = hi >> 20;
        uint64_t end = (uint64_t)(lo2 & 0x3FFFFFF) << 8;
        c.csize = end > c.offset ? end - c.offset : 0;
        c.zlib = c.flags == 0x20 || c.flags == 0x00 || (IsBCPack(c.flags) && HaveBCPack());
        a->chunks.push_back(c);
    }
    // ETPF doku tablosu
    auto eh = a->ReadRaw(a->header.etpfOff, 16);
    if (eh.size() < 16 || memcmp(eh.data(), "ETPF", 4) != 0) throw std::runtime_error("ETPF block not found");
    a->etpf.offset = a->header.etpfOff;
    a->etpf.unk04 = U32(&eh[4]); a->etpf.count = U32(&eh[8]); a->etpf.size = U32(&eh[12]);
    auto et = a->ReadRaw(a->etpf.offset + 16, (size_t)a->etpf.count * 16);
    if (et.size() < (size_t)a->etpf.count * 16) throw std::runtime_error("Could not read the ETPF records");
    a->textures.resize(a->etpf.count);
    for (uint32_t i = 0; i < a->etpf.count; i++) {
        Texture& t = a->textures[i];
        const uint8_t* r = &et[i * 16];
        t.index = (int)i; memcpy(t.raw, r, 16);
        t.A = U32(r); t.B = U32(r + 4); t.P = U32(r + 8); t.Q = U32(r + 12);
        t.width = (int)(t.A & 0x3FFF) + 1;
        t.height = (int)((t.A >> 14) & 0x3FFF) + 1;
        t.aTop = (int)(t.A >> 28);
        t.fmt = (int)(t.B & 0xFFF);
        t.bTop = (int)(t.B >> 24) & ~0x10;    // 0x10: a flag, not a tile mode (0x12 is laid out like 0x02)
        t.vpage = t.P & 0x1FFFFF;
        t.dxgi = (int)((t.B & 0x3FF) >> 3);
        t.nonTail = (int)(t.B & 7);
        t.mipCount = std::max(1, t.aTop + t.nonTail);
        t.arraySize = (int)((t.B >> 10) & 0x7FF) + 1;
        t.guess = CodecFromDxgi(t.dxgi);
    }
    // The records are followed by one u64 hash per texture, in the same order (sorted ascending). The
    // ETPF size field is too small for some atlases (terrain, graphics), so it is not used to find them.
    int64_t hashBytes = (int64_t)a->etpf.size - 16 - (int64_t)a->etpf.count * 16;
    a->etpf.hashCount = hashBytes > 0 ? (uint32_t)(hashBytes / 8) : 0;
    {
        auto hs = a->ReadRaw(a->etpf.offset + 16 + (uint64_t)a->etpf.count * 16, (size_t)a->etpf.count * 8);
        uint32_t n = (uint32_t)std::min<size_t>(a->etpf.count, hs.size() / 8);
        bool sorted = n == a->etpf.count;
        for (uint32_t i = 0; i < n; i++) {
            a->textures[i].hash = U32(&hs[i * 8]) | ((uint64_t)U32(&hs[i * 8 + 4]) << 32);
            if (i && a->textures[i].hash <= a->textures[i - 1].hash) sorted = false;
        }
        if (!sorted) for (auto& t : a->textures) t.hash = 0;
        else a->etpf.hashCount = n;
    }

    // Doku -> parça eşleştirme (sanal sayfa aralığı)
    std::vector<int> byV(a->chunks.size()), texByV(a->textures.size());
    for (size_t i = 0; i < byV.size(); i++) byV[i] = (int)i;
    for (size_t i = 0; i < texByV.size(); i++) texByV[i] = (int)i;
    std::sort(byV.begin(), byV.end(), [&](int x, int y) { return a->chunks[x].vpage < a->chunks[y].vpage; });
    std::sort(texByV.begin(), texByV.end(), [&](int x, int y) { return a->textures[x].vpage < a->textures[y].vpage; });
    size_t ci = 0;
    for (size_t t = 0; t < texByV.size(); t++) {
        Texture& tx = a->textures[texByV[t]];
        uint64_t v0 = tx.vpage, v1 = t + 1 < texByV.size() ? a->textures[texByV[t + 1]].vpage : UINT64_MAX;
        while (ci < byV.size() && a->chunks[byV[ci]].vpage < v0) ci++;
        for (size_t k = ci; k < byV.size() && a->chunks[byV[k]].vpage < v1; k++) {
            tx.chunks.push_back(byV[k]); a->chunks[byV[k]].tex = tx.index;
        }
    }
    a->byV_ = byV;
    for (auto& t : a->textures) {
        t.supported = !t.chunks.empty() && CodecSupported(t.guess) && (t.guess != Codec::Raw || RawBytes(t.dxgi)) && (t.bTop <= 3 || (t.bTop > 8 && t.bTop < 16 && t.arraySize == 6));
        for (int ci : t.chunks) if (!a->chunks[ci].zlib) t.supported = false;
    }
    for (auto& c : a->chunks) { if (c.flags == 0x20 || c.flags == 0x00) a->stats.zlib++; else a->stats.other++; if (c.tex < 0) a->stats.orphan++; }
    return a;
}

Bytes Archive::ReadChunk(int idx) {
    Chunk& c = chunks[idx];
    if (Bytes kept = Store().Get({this, idx})) return kept;
    if (!c.zlib) throw std::runtime_error(std::string("This chunk is compressed with ") + ChunkCodecName(c.flags) + "; there is no decoder for this codec");
    std::shared_ptr<std::vector<uint8_t>> data;
    if (IsBCPack(c.flags)) {
#ifdef TTPF_HAVE_BCPACK
        // bcpack-rs dolgu dahil tüm parçayı ister; blok sayısı = sanal uzunluk / blok baytı
        auto comp = ReadRaw(c.offset, (size_t)c.csize);
        int bb = BCPackBlockBytes(c.flags);
        if (c.vlen == 0 || c.vlen % bb) throw std::runtime_error("BCPack chunk size is not a multiple of the block size");
        data = std::make_shared<std::vector<uint8_t>>((size_t)c.vlen);
        char err[256] = {};
        if (bcpack_decode((uint8_t)c.flags, comp.data(), comp.size(), (size_t)(c.vlen / bb), data->data(), data->size(), err, sizeof err) != 0)
            throw std::runtime_error(std::string("BCPack: ") + err);
#endif
    } else {
        auto comp = ReadRaw(c.offset, (size_t)(c.csize - std::min<uint64_t>(c.unk, c.csize)));
        data = std::make_shared<std::vector<uint8_t>>(c.flags == 0x20 ? Inflate(comp.data(), comp.size()) : comp);
    }
    c.usize = (int64_t)data->size();
    Store().Put({this, idx}, data);
    return data;
}

// Sanal adres aralığını, kapsayan parçaları açarak okur.
std::vector<uint8_t> Archive::ReadVirtual(uint64_t v, size_t n) {
    std::vector<uint8_t> out(n);
    size_t got = 0;
    while (got < n) {
        uint64_t pos = v + got;
        auto it = std::upper_bound(byV_.begin(), byV_.end(), pos, [&](uint64_t p, int ci) { return p < chunks[ci].vstart; });
        if (it == byV_.begin()) throw std::runtime_error("Virtual address is in no chunk");
        const Chunk& c = chunks[*(it - 1)];
        if (pos >= c.vstart + c.vlen) throw std::runtime_error("Virtual address is in no chunk");
        auto data = ReadChunk(c.id);
        size_t from = (size_t)(pos - c.vstart), take = (size_t)std::min<uint64_t>(n - got, c.vstart + c.vlen - pos);
        if (from < data->size()) memcpy(out.data() + got, data->data() + from, std::min(take, data->size() - from));
        got += take;
    }
    return out;
}

Codec Archive::ResolveCodec(const Texture& t) { return t.guess; }

// Gfx10 mip zinciri: sanal adreste en küçükten büyüğe. Küçük mip'ler tek bir ortak "kuyruk" karosunu
// paylaşır (en başta); her biri karonun içinde Morton sırasıyla belirlenen bir köşede durur.
// Sonra kuyruk dışındaki mip'ler gelir, her biri tam karolara yuvarlanır.
std::vector<Mip> Archive::MipLayout(const Texture& t, Codec c) {
    int bb = BlockBytes(c), blk = 4;                    // element bytes, texels per element side
    if (c == Codec::Raw) { bb = std::max(1, RawBytes(t.dxgi)); blk = 1; }
    std::string pat = TilePattern(bb, t.bTop);
    int tx = 0, ty = 0; for (char ch : pat) (ch == 'x' ? tx : ty)++;
    int bw = 1 << tx, bh = 1 << ty;                    // karo boyutu (blok)
    uint64_t tileBytes = (uint64_t)bw * bh * bb;
    int maxInTail = t.bTop == 0 ? 12 : 8;
    int n = t.mipCount;
    auto pxw = [&](int i) { return std::max(1, t.width >> i); };
    auto pxh = [&](int i) { return std::max(1, t.height >> i); };
    auto elw = [&](int i) { return (pxw(i) + blk - 1) / blk; };
    auto elh = [&](int i) { return (pxh(i) + blk - 1) / blk; };
    int tail = n;                                      // a single-level texture has no tail: it starts at offset 0
    for (int i = t.nonTail; i < n && n > 1; i++)
        if (elw(i) <= bw / 2 && elh(i) <= bh && n - i <= maxInTail) { tail = i; break; }
    std::vector<Mip> mips(n);
    uint64_t pos = 0;
    if (tail < n) {
        pos = tileBytes;
        int mw = 1, mh = 1;                              // 256 baytlık mikro blok: desenin ilk bitleri
        for (int b = 0, nb = Log2(256 / bb); b < nb && b < (int)pat.size(); b++) (pat[b] == 'x' ? mw : mh) *= 2;
        for (int i = tail; i < n; i++) {
            int slot = maxInTail - 1 - (i - tail);
            uint32_t at = slot > 6 ? (16u << slot) : ((uint32_t)slot << 8);
            uint32_t morton = at >> 8, mx = 0, my = 0;
            for (int b = 0; b < 8; b++) { my |= ((morton >> (2 * b)) & 1) << b; mx |= ((morton >> (2 * b + 1)) & 1) << b; }
            Mip& m = mips[i];
            m.level = i; m.w = pxw(i); m.h = pxh(i); m.off = 0; m.bytes = (size_t)tileBytes;
            m.pw = bw * blk; m.ph = bh * blk; m.ox = (int)(mx * mw) * blk; m.oy = (int)(my * mh) * blk; m.packed = true;
        }
    }
    for (int i = tail - 1; i >= 0; i--) {
        int nx = (elw(i) + bw - 1) / bw, ny = (elh(i) + bh - 1) / bh;
        Mip& m = mips[i];
        m.level = i; m.w = pxw(i); m.h = pxh(i); m.off = pos; m.bytes = (size_t)nx * ny * tileBytes;
        m.pw = nx * bw * blk; m.ph = ny * bh * blk;
        pos += m.bytes;
    }
    uint64_t base = (uint64_t)t.vpage << 12;
    for (auto& m : mips)
        for (int ci : t.chunks) if (chunks[ci].vstart <= base + m.off && base + m.off < chunks[ci].vstart + chunks[ci].vlen) { m.chunk = ci; break; }
    return mips;
}

std::string Archive::AutoPattern(const Texture& t, int bb, int bw, int bh) {
    std::string l = LearnGet(LearnKey(t, bb, bw, bh));
    if (!l.empty()) return l;
    return TilePattern(bb, t.bTop);
}

static uint8_t HalfTo8(uint16_t h) {
    int e = (h >> 10) & 31, m = h & 1023; if (h & 0x8000) return 0;
    float f = e == 0 ? m / 16777216.0f : e == 31 ? 1.0f : std::ldexp(1.0f + m / 1024.0f, e - 15);
    return (uint8_t)std::lround(std::min(1.0f, f) * 255.0f);
}
// Uncompressed texels -> RGBA8. Single-channel colour formats become grey; A8 becomes white with that alpha.
static void RawToRGBA(int dx, const uint8_t* s, size_t n, uint8_t* o) {
    for (size_t i = 0; i < n; i++, o += 4) {
        switch (dx) {
        case 61: o[0] = o[1] = o[2] = s[i]; o[3] = 255; break;
        case 65: o[0] = o[1] = o[2] = 255; o[3] = s[i]; break;
        case 54: o[0] = o[1] = o[2] = HalfTo8((uint16_t)(s[i * 2] | s[i * 2 + 1] << 8)); o[3] = 255; break;
        case 28: case 29: memcpy(o, s + i * 4, 4); break;
        case 87: case 91: o[0] = s[i * 4 + 2]; o[1] = s[i * 4 + 1]; o[2] = s[i * 4]; o[3] = s[i * 4 + 3]; break;
        case 10: for (int k = 0; k < 4; k++) o[k] = HalfTo8((uint16_t)(s[i * 8 + k * 2] | s[i * 8 + k * 2 + 1] << 8)); break;
        case 11: for (int k = 0; k < 4; k++) o[k] = s[i * 8 + k * 2 + 1]; break;
        default: memset(o, 0, 4);
        }
    }
}

Decoded Archive::DecodeMip(const Texture& t, int level, const DecodeOptions& o) {
    Codec c = o.codecOverride ? o.codec : ResolveCodec(t);
    if (c == Codec::Raw && !RawBytes(t.dxgi)) throw std::runtime_error(std::string("Uncompressed format (") + DxgiName(t.dxgi) + ") is not supported yet");
    if (!CodecSupported(c)) throw std::runtime_error(std::string(CodecName(c)) + ": no decoder for this format (see the raw data in the Hex tab)");
    // The six pictures of a cube: whole versions one after the other, from the smallest on, each with all its faces, a face with all its
    // levels (the smallest first). The mode says how many versions there are
    const bool cube = t.bTop > 8 && t.bTop < 16 && t.arraySize == 6;
    if (t.bTop > 3 && !cube) throw std::runtime_error("This tile mode is not supported yet");
    if (o.slice < 0 || o.slice >= t.arraySize) throw std::runtime_error("This array layer does not exist");
    Decoded d;
    d.mips = MipLayout(t, c);
    if (level < 0 || level >= (int)d.mips.size()) throw std::runtime_error("This mip level does not exist");
    const Mip& m = d.mips[level];
    int blk = c == Codec::Raw ? 1 : 4;                 // texels per element side
    d.codec = c; d.level = level; d.width = m.w; d.height = m.h; d.bb = c == Codec::Raw ? RawBytes(t.dxgi) : BlockBytes(c);
    d.pw = m.pw; d.ph = m.ph; d.bw = m.pw / blk; d.bh = m.ph / blk;
    size_t need = (size_t)d.bw * d.bh * d.bb;
    uint64_t at = ((uint64_t)t.vpage << 12) + m.off * t.arraySize + (uint64_t)m.bytes * o.slice;   // arrays: every layer of a level, then the next level
    if (cube) {
        const int k = std::max(0, t.nonTail - level); if (k >= (int)t.chunks.size()) throw std::runtime_error("This size of the cube is missing");
        const Mip& top = d.mips[t.nonTail - k]; at = chunks[t.chunks[k]].vstart + (top.off + top.bytes) * o.slice + m.off;
    }
    d.raw = ReadVirtual(at,
         std::min(need, m.bytes));
    d.raw.resize(need, 0);
    std::vector<uint8_t> region;
    if (o.swizzle == 1) region = d.raw;
    else if (o.swizzle == 2) {
        if (!ValidPattern(o.pattern, d.bw, d.bh))
            throw std::runtime_error("Invalid custom pattern: needs " + std::to_string(Log2(d.bw)) + " x and " + std::to_string(Log2(d.bh)) + " y");
        d.pattern = o.pattern; region = Unswizzle(d.raw.data(), d.bw, d.bh, d.bb, d.pattern);
    } else {
        std::string learned = LearnGet(LearnKey(t, d.bb, d.bw, d.bh));
        if (!learned.empty() && ValidPattern(learned, d.bw, d.bh)) { d.pattern = learned; region = Unswizzle(d.raw.data(), d.bw, d.bh, d.bb, learned); }
        else { d.pattern = TilePattern(d.bb, t.bTop); region = Untile(d.raw.data(), d.bw, d.bh, d.bb, d.pattern); }
    }
    // Bölgeden mip'in kendi bloklarını kes
    int mbw = (m.w + blk - 1) / blk, mbh = (m.h + blk - 1) / blk, ox = m.ox / blk, oy = m.oy / blk;
    std::vector<uint8_t> blocks((size_t)mbw * mbh * d.bb);
    for (int y = 0; y < mbh && oy + y < d.bh; y++)
        memcpy(blocks.data() + (size_t)y * mbw * d.bb, region.data() + ((size_t)(oy + y) * d.bw + ox) * d.bb, (size_t)std::min(mbw, d.bw - ox) * d.bb);
    if (o.blocksOnly) { d.blocks = std::move(blocks); return d; }
    d.rgba.resize((size_t)m.w * m.h * 4);
    if (c == Codec::Raw) RawToRGBA(t.dxgi, blocks.data(), (size_t)m.w * m.h, d.rgba.data());
    else DecodeBC(c, blocks.data(), blocks.size(), m.w, m.h, d.rgba.data(), o.normalZ, t.dxgi == 96);
    d.blocks = std::move(blocks);
    return d;
}

// Küçük önizleme: kenarı maxSide'a en yakın mip'i çözer; açılamayan parçadaysa başka mip dener.
Decoded Archive::Thumbnail(const Texture& t, int maxSide) {
    Codec c = ResolveCodec(t);
    if (!CodecSupported(c)) throw std::runtime_error(CodecName(c));
    auto mips = MipLayout(t, c);
    int target = std::min(maxSide, std::max(t.width, t.height)), pick = 0;
    for (int l = (int)mips.size() - 1; l >= 0; l--) if (std::max(mips[l].w, mips[l].h) >= target) { pick = l; break; }
    DecodeOptions o; o.codecOverride = true; o.codec = c;
    std::string err;
    for (int l : {pick, pick + 1, pick + 2, pick - 1})
        if (l >= 0 && l < (int)mips.size() && mips[l].chunk >= 0 && chunks[mips[l].chunk].zlib) {
            try { return DecodeMip(t, l, o); } catch (const std::exception& e) { err = e.what(); }
        }
    throw std::runtime_error(err.empty() ? "no decodable mip" : err);
}

} // namespace ttpf
