// The layout rules are those of OpenVI's rpf9_texture.py, which ported them from AMD's addrlib (gfx10addrlib.cpp, MIT licence,
// Copyright Advanced Micro Devices).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

#include "texdict.h"
#include "ttpf.h"

namespace texdict {
struct Format { int bytes, block; };          // of one element: a texel or a block of 4 x 4
static Format Of(int dxgi) {
    switch (dxgi) {
    case 10: return {8, 1}; case 24: case 28: case 29: case 34: case 41: case 87: return {4, 1}; case 49: case 54: case 56: return {2, 1}; case 61: case 65: return {1, 1};
    case 71: case 72: case 80: return {8, 4}; case 74: case 77: case 78: case 83: case 95: case 98: case 99: return {16, 4};
    } return {0, 0};
}
struct Level { size_t offset; int w, h, d; bool tail = false; int tx = 0, ty = 0; };
struct Swizzle {
    int es, log2, bw = 1, bh = 1, bd = 1; bool thick; std::vector<uint8_t> x, y, z;
    Swizzle(int elementSize, bool t) : es(elementSize), thick(t) {
        static const char* const THIN[] = {"x0x1x2x3y0y1y2y3y4x4y5x5", "x0x1x2y0y1y2x3y3x4y4x5", "x0x1y0y1y2x2y3x3y4x4", "x0y0y1x1x2y2x3y3x4", "y0y1x0x1y2x2y3x3"};
        static const char* const THICK[] = {"x0x1z0y0z1y1x2z2y2x3z3y3", "x0z0y0z1y1x1z2y2x2z3y3", "x0y0z0y1x1z1y2x2z2y3", "x0z0y0x1z1y1x2z2y2", "z0y0x0z1y1x1z2y2"};
        int k = 0; while (1 << k < es) k++; const std::string bits = (thick ? THICK : THIN)[k]; const int n = (int)bits.size() / 2; log2 = k + n; x.assign(1 << n, 0); y = z = x;
        for (int b = 0; b < n; b++) { auto& c = bits[2 * b] == 'x' ? x : bits[2 * b] == 'y' ? y : z; (bits[2 * b] == 'x' ? bw : bits[2 * b] == 'y' ? bh : bd) *= 2; for (int i = 0; i < 1 << n; i++) c[i] |= (i >> b & 1) << (bits[2 * b + 1] - '0'); }
    }
    std::vector<Level> Layout(int w, int h, int d, int levels, size_t& slab) const {
        auto up = [](int v, int s) { return (v + (1 << s) - 1) >> s; }; std::vector<Level> o(levels); for (int i = 0; i < levels; i++) o[i] = {0, up(w, i), up(h, i), thick ? up(d, i) : 1};
        const int tw = !thick || log2 % 3 == 1 ? bw / 2 : bw, th = !thick || log2 % 3 != 0 ? bh : bh / 2, eff = log2 - (thick ? (log2 - 8) / 3 : 0), most = eff <= 11 ? 1 + (1 << (eff - 9)) : eff - 4;
        int first = levels; for (int i = 0; i < levels && levels > 1; i++) if (o[i].w <= tw && o[i].h <= th && levels - i <= most) { first = i; break; }
        slab = first < levels ? (size_t)1 << log2 : 0;
        for (int i = first; i-- > 0;) { o[i].offset = slab; slab += (size_t)((o[i].w + bw - 1) / bw * bw) * ((o[i].h + bh - 1) / bh * bh) * es * bd; }
        static const int MX[] = {16, 16, 8, 8, 4}, MY[] = {16, 8, 8, 4, 4}, MX3[] = {8, 4, 4, 4, 2}, MY3[] = {4, 4, 4, 2, 2}; int k = 0; while (1 << k < es) k++;
        for (int i = first; i < levels; i++) {
            const int m = most - 1 - (i - first), at = m > 6 ? 16 << m : m << 8; int a = 0, b = 0; for (int q = 0; q < 6; q++) { a |= (at >> (9 + 2 * q) & 1) << q; b |= (at >> (8 + 2 * q) & 1) << q; }
            if (log2 & 1) { std::swap(a, b); if (k & 1) { const int nb = b << 1 | (a & 1); a >>= 1; b = nb; } }
            o[i].tail = true; o[i].tx = a * (thick ? MX3 : MX)[k]; o[i].ty = b * (thick ? MY3 : MY)[k];
        }
        return o;
    }
    // one slab (bd slices) of a level: out[slice] gets h rows of w elements
    void Get(const uint8_t* p, size_t left, const Level& l, uint8_t* out, int slices) const {
        const int nx = l.tail ? 1 : (l.w + bw - 1) / bw, ny = l.tail ? 1 : (l.h + bh - 1) / bh, n = bw * bh * bd; if (left < (size_t)nx * ny * n * es) throw std::runtime_error("the texture's data ends early");
        for (int by = 0; by < ny; by++) for (int bx = 0; bx < nx; bx++) { const uint8_t* b = p + ((size_t)by * nx + bx) * n * es; for (int i = 0; i < n; i++) { const int ex = bx * bw + x[i] - l.tx, ey = by * bh + y[i] - l.ty; if (ex >= 0 && ey >= 0 && ex < l.w && ey < l.h && z[i] < slices) memcpy(out + ((size_t)(z[i] * l.h + ey) * l.w + ex) * es, b + (size_t)i * es, es); } }
    }
};

std::vector<Texture> List(const std::vector<uint8_t>& d, uint32_t system) {
    auto need = [&](size_t at, size_t n) { if (at > d.size() || n > d.size() - at) throw std::runtime_error("texture dictionary runs past the file"); }; auto get = [&](size_t at, auto v) { need(at, sizeof v); memcpy(&v, &d[at], sizeof v); return v; };
    auto place = [&](uint64_t a) { return (size_t)(a < 0x60000000 ? a - 0x50000000 : system + a - 0x60000000); };
    const uint64_t hashes = get(0x20, uint64_t{}), list = get(0x30, uint64_t{}); const int nh = get(0x28, uint16_t{}), n = get(0x38, uint16_t{}); std::vector<Texture> o;
    for (int i = 0; i < n; i++) {
        const size_t t = place(get(place(list) + 8 * i, uint64_t{})); Texture x; x.width = get(t + 0x38, uint16_t{}); x.height = get(t + 0x3A, uint16_t{}); x.depth = get(t + 0x3C, uint16_t{}); x.dxgi = get(t + 0x3F, uint8_t{}); x.levels = std::max<int>(1, get(t + 0x42, uint8_t{}));
        if (const uint64_t name = get(t + 0x30, uint64_t{})) for (size_t p = place(name), e = p + 256; p < e && p < d.size() && d[p]; p++) { const uint8_t c = d[p]; if (c < 0x80) x.name += (char)c; else { x.name += (char)(0xC0 | c >> 6); x.name += (char)(0x80 | (c & 63)); } }
        if (i < nh) x.hash = get(place(hashes) + 4 * i, uint32_t{}); const uint8_t k = get(t + 0x60, uint8_t{}); char b[24]; snprintf(b, sizeof b, "unknown 0x%x", k); x.kind = k == 0x41 ? "2d" : k == 0x61 ? "array" : k == 0x92 ? "cube" : k == 0xA3 ? "3d" : b;
        x.pixels = place(get(t + 0x18, uint64_t{})); o.push_back(std::move(x));
    }
    return o;
}

std::vector<uint8_t> Read(const std::vector<uint8_t>& d, const Texture& t, int slice, int level) {
    const Format f = Of(t.dxgi); if (!f.bytes) throw std::runtime_error("unsupported DXGI format " + std::to_string(t.dxgi)); if (t.kind[0] == 'u') throw std::runtime_error("texture kind " + t.kind);
    if (!t.width || !t.height || !t.depth) throw std::runtime_error("empty texture " + std::to_string(t.width) + "x" + std::to_string(t.height) + "x" + std::to_string(t.depth));
    const bool thick = t.kind == "3d"; const Swizzle s(f.bytes, thick); size_t slab; const auto levels = s.Layout((t.width + f.block - 1) / f.block, (t.height + f.block - 1) / f.block, thick ? t.depth : 1, t.levels, slab); const Level& l = levels.at(level);
    const size_t one = (size_t)l.w * l.h * f.bytes; std::vector<uint8_t> o(one * l.d);
    auto get = [&](size_t index, uint8_t* out, int slices) { const size_t at = t.pixels + index * slab + l.offset; if (at > d.size()) throw std::runtime_error("the texture's data ends early"); s.Get(&d[0] + at, d.size() - at, l, out, slices); };
    if (!thick) { get(slice, o.data(), 1); return o; }
    for (int k = 0; k < l.d; k += s.bd) get(k / s.bd, &o[one * k], std::min(s.bd, l.d - k)); return o;
}

std::vector<uint8_t> Rows(const uint8_t* p, size_t n, int w, int h, int d, int bytes, bool thick) {
    const Swizzle s(bytes, thick); size_t slab; const Level l = s.Layout(w, h, thick ? d : 1, 1, slab).at(0); const size_t one = (size_t)w * h * bytes; std::vector<uint8_t> o(one * d);
    for (int k = 0; k < d; k += s.bd) { const size_t at = k / s.bd * slab + l.offset; if (at > n) throw std::runtime_error("the texture's data ends early"); s.Get(p + at, n - at, l, &o[one * k], std::min(s.bd, d - k)); } return o;
}

static float Half(uint16_t h) { const int e = h >> 10 & 31, m = h & 1023; const float v = e == 31 ? (m ? NAN : INFINITY) : e ? ldexpf(1024.f + m, e - 25) : ldexpf((float)m, -24); return h >> 15 ? -v : v; }
static Picture Pixels(const std::vector<uint8_t>& raw, int w, int h, int dxgi) {
    Picture p{w, h, std::vector<uint8_t>((size_t)w * h * 4, 255)}; const size_t n = (size_t)w * h; auto& o = p.rgba; const Format f = Of(dxgi); if (!f.bytes || raw.size() < (size_t)((w + f.block - 1) / f.block) * ((h + f.block - 1) / f.block) * f.bytes) throw std::runtime_error("the texture's data ends early");
    auto grey = [&](size_t i, uint8_t v) { o[i * 4] = o[i * 4 + 1] = o[i * 4 + 2] = v; }; auto u16 = [&](size_t i) { uint16_t v; memcpy(&v, &raw[i * 2], 2); return v; };
    if (dxgi == 10 || dxgi == 41 || dxgi == 54) {                       // numbers: scaled to the largest one, only to look at
        const int c = dxgi == 10 ? 4 : 1; std::vector<float> v(n * c); float top = 0; for (size_t i = 0; i < v.size(); i++) { float x; if (dxgi == 41) memcpy(&x, &raw[i * 4], 4); else x = Half(u16(i)); v[i] = std::isfinite(x) ? x : 0; top = i ? std::max(top, v[i]) : v[i]; }
        for (size_t i = 0; i < v.size(); i++) { const uint8_t b = (uint8_t)std::min(std::max(top > 0 ? v[i] / top * 255 : v[i], 0.0f), 255.0f); if (c == 4) o[i] = b; else grey(i, b); } return p;
    }
    switch (dxgi) {
    case 28: case 29: memcpy(o.data(), raw.data(), n * 4); return p; case 87: for (size_t i = 0; i < n; i++) { o[i * 4] = raw[i * 4 + 2]; o[i * 4 + 1] = raw[i * 4 + 1]; o[i * 4 + 2] = raw[i * 4]; o[i * 4 + 3] = raw[i * 4 + 3]; } return p;
    case 34: for (size_t i = 0; i < n; i++) { o[i * 4] = raw[i * 4 + 1]; o[i * 4 + 1] = raw[i * 4 + 3]; o[i * 4 + 2] = 0; } return p; case 49: for (size_t i = 0; i < n; i++) { o[i * 4] = raw[i * 2]; o[i * 4 + 1] = raw[i * 2 + 1]; o[i * 4 + 2] = 0; } return p;
    case 56: for (size_t i = 0; i < n; i++) grey(i, raw[i * 2 + 1]); return p; case 61: case 65: for (size_t i = 0; i < n; i++) grey(i, raw[i]); return p;
    case 24: for (size_t i = 0; i < n; i++) { uint32_t v; memcpy(&v, &raw[i * 4], 4); for (int c = 0; c < 3; c++) o[i * 4 + c] = (uint8_t)((v >> 10 * c & 0x3FF) >> 2); o[i * 4 + 3] = (uint8_t)((v >> 30) * 85); } return p;
    }
    using ttpf::Codec; const Codec c = dxgi <= 72 ? Codec::BC1 : dxgi <= 75 ? Codec::BC2 : dxgi <= 78 ? Codec::BC3 : dxgi <= 81 ? Codec::BC4 : dxgi <= 84 ? Codec::BC5 : dxgi <= 96 ? Codec::BC6H : Codec::BC7;
    if (!ttpf::CodecSupported(c)) throw std::runtime_error("this build has no decoder for the format");
    ttpf::DecodeBC(c, raw.data(), raw.size(), w, h, o.data(), false, dxgi == 96); if (c == Codec::BC5) for (size_t i = 0; i < n; i++) o[i * 4 + 2] = 0; return p;
}
Picture Show(const std::vector<uint8_t>& d, const Texture& t) { return Pixels(Read(d, t), t.width, t.height, t.dxgi); }

static Picture Wic(const std::vector<uint8_t>& d) {
    struct Com { bool on = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); ~Com() { if (on) CoUninitialize(); } } com; IWICImagingFactory* f = nullptr; IWICStream* s = nullptr; IWICBitmapDecoder* dec = nullptr; IWICBitmapFrameDecode* fr = nullptr; IWICFormatConverter* c = nullptr; UINT w = 0, h = 0; Picture p;
    const bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) && SUCCEEDED(f->CreateStream(&s)) && SUCCEEDED(s->InitializeFromMemory((BYTE*)d.data(), (DWORD)d.size())) && SUCCEEDED(f->CreateDecoderFromStream(s, nullptr, WICDecodeMetadataCacheOnDemand, &dec)) && SUCCEEDED(dec->GetFrame(0, &fr)) &&
        SUCCEEDED(f->CreateFormatConverter(&c)) && SUCCEEDED(c->Initialize(fr, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) && SUCCEEDED(c->GetSize(&w, &h)) && (p.rgba.resize((size_t)w * h * 4), SUCCEEDED(c->CopyPixels(nullptr, w * 4, (UINT)p.rgba.size(), p.rgba.data())));
    for (IUnknown* u : {(IUnknown*)c, (IUnknown*)fr, (IUnknown*)dec, (IUnknown*)s, (IUnknown*)f}) if (u) u->Release();
    if (!ok) throw std::runtime_error("could not read the picture"); p.width = (int)w; p.height = (int)h; return p;
}
Picture ShowFile(const std::vector<uint8_t>& d) {
    if (d.size() < 128 || memcmp(d.data(), "DDS ", 4)) return Wic(d);
    auto u = [&](size_t at) { uint32_t v; memcpy(&v, &d[at], 4); return v; }; const uint32_t h = u(12), w = u(16), flags = u(80), four = u(84), bits = u(88); size_t at = 128; int dxgi = 0;
    if (!w || !h || w > 32768 || h > 32768) throw std::runtime_error("size of the DDS file");
    if (flags & 4) { if (four == 0x30315844 && d.size() >= 148) { dxgi = (int)u(128); at = 148; } else dxgi = four == 0x31545844 ? 71 : four == 0x33545844 ? 74 : four == 0x35545844 ? 77 : four == 0x31495441 || four == 0x55344342 ? 80 : four == 0x32495441 || four == 0x55354342 ? 83 : 0; } else if (bits == 32) dxgi = u(92) == 0xFF ? 28 : 87; else if (bits == 8) dxgi = 61;
    if (dxgi == 88) dxgi = 87; if (!dxgi || !Of(dxgi).bytes) throw std::runtime_error("format of the DDS file"); return Pixels(std::vector<uint8_t>(d.begin() + at, d.end()), (int)w, (int)h, dxgi);
}
}
