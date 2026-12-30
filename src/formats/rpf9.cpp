#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <fstream>

#include "crypt.h"
#include "places.h"
#include "rpf9.h"

#include <set>
#include "ttpf.h"

namespace fs = std::filesystem;
namespace rpf9 {

// ============================================================ names
static uint64_t Rotl(uint64_t x, int r) { return x << r | x >> (64 - r); }
static uint64_t Mix(uint64_t k) { k ^= k >> 33; k *= 0xFF51AFD7ED558CCDull; k ^= k >> 33; k *= 0xC4CEB9FE1A85EC53ull; return k ^ k >> 33; }

// MurmurHash3 x64_128, seed 0, first half, of the name in lower case with '/'
uint64_t NameHash(std::string s) {
    for (char& c : s) { if (c >= 'A' && c <= 'Z') c += 32; if (c == '\\') c = '/'; }
    const uint64_t c1 = 0x87C37B91114253D5ull, c2 = 0x4CF5AD432745937Full;
    uint64_t h1 = 0, h2 = 0; const size_t n = s.size(), blocks = n / 16;
    auto k1 = [&](uint64_t k) { return Rotl(k * c1, 31) * c2; };
    auto k2 = [&](uint64_t k) { return Rotl(k * c2, 33) * c1; };
    for (size_t i = 0; i < blocks; i++) {
        uint64_t k[2]; memcpy(k, s.data() + 16 * i, 16);
        h1 = (Rotl(h1 ^ k1(k[0]), 27) + h2) * 5 + 0x52DCE729;
        h2 = (Rotl(h2 ^ k2(k[1]), 31) + h1) * 5 + 0x38495AB5;
    }
    uint64_t t[2] = {}; memcpy(t, s.data() + 16 * blocks, n - 16 * blocks);
    h2 ^= k2(t[1]); h1 ^= k1(t[0]);
    h1 ^= n; h2 ^= n; h1 += h2; h2 += h1;
    return Mix(h1) + Mix(h2);
}

uint32_t Joaat(const std::string& text) {
    uint32_t h = 0;
    for (unsigned char c : text) { if (c >= 'A' && c <= 'Z') c += 32; h += c; h += h << 10; h ^= h >> 6; }
    h += h << 3; h ^= h >> 11; return h + (h << 15);
}

// what a table holds for a path piece: "#<16 hex>" is the 8 bytes of the hash in their order in the file
static uint64_t Key(const std::string& label) {
    if (label.size() == 17 && label[0] == '#') {
        char* end = nullptr; const uint64_t v = strtoull(label.c_str() + 1, &end, 16);
        if (*end == 0) return _byteswap_uint64(v);
    }
    return NameHash(label);
}

// ============================================================ inflate
// Table driven, into a buffer of known size. Returns false for data that is no complete stream (the caller then takes it as stored),
// throws when it would run over the buffer.
namespace {
struct Huff {
    static constexpr int Bits = 10;
    uint16_t fast[1 << Bits];            // symbol << 4 | length, 0: longer code or none
    uint16_t count[16], sorted[288]; uint32_t limit[17]; int offset[16];
    bool Build(const uint8_t* len, int n) {
        memset(count, 0, sizeof count); memset(fast, 0, sizeof fast);
        for (int i = 0; i < n; i++) count[len[i]]++;
        count[0] = 0;
        uint32_t code = 0; int at = 0, next[16]; left = 1;
        for (int l = 1; l < 16; l++) {
            left = left * 2 - count[l]; if (left < 0) return false;
            code <<= 1; offset[l] = at - (int)code; next[l] = at; at += count[l]; code += count[l];
            limit[l] = code << (16 - l);
        }
        limit[16] = 0x10000; symbols = at;
        for (int i = 0; i < n; i++) if (len[i]) {
            const int l = len[i], c = next[l] - offset[l];
            sorted[next[l]++] = (uint16_t)i;
            if (l > Bits) continue;
            uint32_t r = 0; for (int b = 0; b < l; b++) r |= (uint32_t)(c >> b & 1) << (l - 1 - b);
            for (; r < 1u << Bits; r += 1u << l) fast[r] = (uint16_t)(i << 4 | l);
        }
        return true;
    }
    int left = 0, symbols = 0;
};
struct Bits {
    const uint8_t* p; const uint8_t* end; uint64_t buf = 0; int n = 0; int past = 0;      // past: bytes read behind the end (as zero)
    void Fill() {
        if (end - p >= 8) { uint64_t v; memcpy(&v, p, 8); buf |= v << n; const int k = (63 - n) >> 3; p += k; n += k * 8; return; }
        while (n <= 56) { if (p < end) buf |= (uint64_t)*p++ << n; else past++; n += 8; }
    }
    uint32_t Take(int k) { const uint32_t v = (uint32_t)(buf & ((1ull << k) - 1)); buf >>= k; n -= k; return v; }
    int Sym(const Huff& h) {
        const uint16_t f = h.fast[buf & ((1 << Huff::Bits) - 1)];
        if (f) { buf >>= f & 15; n -= f & 15; return f >> 4; }
        uint32_t r = 0; for (int i = 0; i < 16; i++) r |= (uint32_t)(buf >> i & 1) << (15 - i);
        for (int l = 1; l < 16; l++) if (r < h.limit[l]) {
            const int i = (int)(r >> (16 - l)) + h.offset[l];
            buf >>= l; n -= l; return i >= 0 && i < h.symbols ? h.sorted[i] : -1;
        }
        return -1;
    }
    bool Bad() const { return past > n / 8; }
};
}
struct TooMuch : std::runtime_error { using std::runtime_error::runtime_error; };

static bool InflateTo(const uint8_t* src, size_t n, bool zlib, uint8_t* out, size_t cap, size_t& made, size_t& used) {
    static const uint16_t lenBase[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258}, lenBits[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const uint16_t dBase[] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    if (zlib && (n < 6 || (src[0] & 15) != 8 || (src[0] << 8 | src[1]) % 31 || src[1] & 32)) return false;
    Bits b{src + (zlib ? 2 : 0), src + n};
    Huff lit, dist; struct Kept { size_t& made; size_t at = 0; ~Kept() { made = at; } } kept{made}; size_t& at = kept.at;      // made: also what came before an error
    for (bool last = false; !last;) {
        b.Fill(); last = b.Take(1); const int type = (int)b.Take(2);
        if (type == 3) return false;
        if (type == 0) {
            b.Take(b.n & 7); b.Fill();
            const uint32_t len = b.Take(16), inv = b.Take(16);
            if (b.Bad() || (len ^ inv) != 0xFFFF) return false;
            b.p -= b.n / 8 - b.past; b.n = 0; b.buf = 0; b.past = 0;
            if ((size_t)(b.end - b.p) < len) return false;
            if (len > cap - at) throw TooMuch("more data than the member's size");
            memcpy(out + at, b.p, len); b.p += len; at += len;
            continue;
        }
        uint8_t len[320] = {};
        int nl = 288, nd = 30;
        if (type == 1) { for (int i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8; memset(len + 288, 5, 30); }
        else {
            static const uint8_t order[] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
            nl = (int)b.Take(5) + 257; nd = (int)b.Take(5) + 1; const int nc = (int)b.Take(4) + 4;
            if (nl > 286 || nd > 30) return false;
            uint8_t cl[19] = {}; for (int i = 0; i < nc; i++) { if (b.n < 8) b.Fill(); cl[order[i]] = (uint8_t)b.Take(3); }
            Huff code; if (!code.Build(cl, 19) || code.left) return false;
            uint8_t all[320] = {};
            for (int i = 0; i < nl + nd;) {
                b.Fill(); const int s = b.Sym(code);
                if (s < 0 || b.Bad()) return false;
                if (s < 16) { all[i++] = (uint8_t)s; continue; }
                if (s == 16 && !i) return false;
                const uint8_t v = s == 16 ? all[i - 1] : 0; int r = s == 16 ? 3 + b.Take(2) : s == 17 ? 3 + b.Take(3) : 11 + b.Take(7);
                if (i + r > nl + nd) return false;
                while (r--) all[i++] = v;
            }
            if (!all[256]) return false;
            memcpy(len, all, nl); memcpy(len + nl, all + nl, nd);
        }
        if (!lit.Build(len, nl) || !dist.Build(len + nl, nd)) return false;
        if (type == 2 && ((lit.left && lit.symbols != 1) || (dist.left && dist.symbols > 1))) return false;       // as zlib: incomplete codes
        for (;;) {
            b.Fill();
            int s = b.Sym(lit);
            if (s < 256) {
                if (s < 0 || b.Bad()) return false;
                if (at == cap) throw TooMuch("more data than the member's size");
                out[at++] = (uint8_t)s;
                if (b.n >= 48) { s = b.Sym(lit); if (s < 0) return false; if (s < 256) { if (at == cap) throw TooMuch("more data than the member's size"); out[at++] = (uint8_t)s; continue; } b.Fill(); }
                else continue;
            }
            if (s == 256) { if (b.Bad()) return false; break; }
            s -= 257; if (s >= 29) return false;
            size_t l = lenBase[s] + b.Take(lenBits[s]);
            const int d = b.Sym(dist); if (d < 0 || d >= 30) return false;
            const size_t back = dBase[d] + b.Take(d < 4 ? 0 : d / 2 - 1);
            if (b.Bad() || back > at) return false;
            if (l > cap - at) throw TooMuch("more data than the member's size");
            uint8_t* o = out + at; const uint8_t* f = o - back; at += l;
            if (back >= 8 && cap - at >= 8) { for (uint8_t* e = o + l; o < e; o += 8, f += 8) memcpy(o, f, 8); }
            else while (l--) *o++ = *f++;
        }
    }
    const uint8_t* p = b.p - (b.n / 8 - b.past);
    if (zlib) {
        if (b.end - p < 4) return false;
        uint32_t s1 = 1, s2 = 0;
        for (size_t i = 0; i < at;) { const size_t e = std::min(at, i + 5552); for (; i < e; i++) { s1 += out[i]; s2 += s1; } s1 %= 65521; s2 %= 65521; }
        if ((s2 << 16 | s1) != ((uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3])) return false;
        p += 4;
    }
    used = p - src;
    return true;
}

// ============================================================ members
static bool ZlibHead(const std::vector<uint8_t>& d, size_t at) { return at + 1 < d.size() && d[at] == 0x78 && (d[at + 1] == 1 || d[at + 1] == 0x5E || d[at + 1] == 0x9C || d[at + 1] == 0xDA); }
static size_t NextData(const std::vector<uint8_t>& d, size_t at) {         // behind blocks of 16 zero bytes
    while (at < d.size()) {
        const size_t e = std::min(at + 16, d.size());
        if (std::any_of(d.begin() + at, d.begin() + e, [](uint8_t x) { return x != 0; })) break;
        at += 16;
    }
    return at;
}

std::vector<uint8_t> Inflate(const uint8_t* p, size_t n, size_t most) {
    std::vector<uint8_t> o(most); size_t made = 0, used = 0; if (!InflateTo(p, n, true, o.data(), most, made, used)) throw std::runtime_error("bad compressed data"); o.resize(made); return o;
}

// a chain of chunks on 16-byte boundaries, each deflated or, when it did not get smaller, as it is: 64 KB or the rest of its part
static std::vector<uint8_t> Unpack(std::vector<uint8_t> d, const Entry& e) {
    const size_t want = e.decoded;
    size_t at = NextData(d, 0); const bool zlib = ZlibHead(d, at);
    if (!zlib && d.size() >= want) { d.resize(want); return d; }
    std::vector<uint8_t> out(want);
    const size_t part = e.version >= 0 ? e.system : want;
    for (size_t total = 0; total < want;) {
        if (at >= d.size()) throw std::runtime_error("stored data ends early");
        const size_t from = NextData(d, at); size_t made = 0, used = 0, end;
        if (from < d.size() && (!zlib || ZlibHead(d, from)) && InflateTo(d.data() + from, d.size() - from, zlib, out.data() + total, want - total, made, used)) end = from + used;
        else {
            made = std::min({(size_t)0x10000, (total < part ? part : want) - total, d.size() - at});
            memcpy(out.data() + total, d.data() + at, made); end = at + made;
        }
        total += made; at = (end + 15) & ~(size_t)15;
    }
    if (at < d.size() && NextData(d, at) < d.size()) throw std::runtime_error("stored bytes left over");
    return out;
}

static std::vector<uint8_t> ReadAt(void* file, uint64_t at, size_t n) {
    std::vector<uint8_t> d(n);
    for (size_t done = 0; done < n;) {
        OVERLAPPED o = {}; o.Offset = (DWORD)(at + done); o.OffsetHigh = (DWORD)((at + done) >> 32); DWORD got = 0;
        if (!ReadFile((HANDLE)file, d.data() + done, (DWORD)std::min<size_t>(n - done, 1 << 26), &got, &o) || !got) throw std::runtime_error("short read");
        done += got;
    }
    return d;
}

void Archives::Open(const std::wstring& game, const std::wstring& toc) {
    game_ = game; toc_ = toc;
    std::error_code ec;
    std::vector<fs::path> found;
    for (fs::recursive_directory_iterator it(game, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == L".rpf") found.push_back(it->path());
    std::stable_sort(found.begin(), found.end(), [](auto& a, auto& b) { return std::distance(a.begin(), a.end()) < std::distance(b.begin(), b.end()); });
    for (auto& p : found) { auto& a = archives_[ttpf::Utf8(p.stem().wstring())]; if (a.path.empty()) a.path = p.wstring(); }
}
Archives::~Archives() { for (auto& [n, a] : archives_) if (a.file) CloseHandle((HANDLE)a.file); }

Archives::Archive& Archives::Get(const std::string& name) {
    auto it = archives_.find(name);
    if (it == archives_.end()) throw std::runtime_error("no archive " + name);
    if (!it->second.file) {
        HANDLE h = CreateFileW(it->second.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr);
        if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open " + name + ".rpf");
        it->second.file = h;
    }
    return it->second;
}

static bool Suffix(const fs::path& p) { const std::wstring n = p.filename().wstring(); return n.size() == 20 && !n.compare(12, 8, L".toc.bin"); }

// ============================================================ tables
// A table: column descriptors (hash, values, place, size of one), then for each row and column the number of its value.
namespace {
constexpr uint64_t kName = 0x73BCB72DCE74F11Full, kEncryption = 0x286030A358A789FBull;
constexpr uint64_t kResource = 0xBA180AFB232D1B4Bull, kWide = 0x33F70DFAF2C50989ull, kCompact = 0x4EAA16DD829995BCull;
struct View {
    const places::Row* own = nullptr;               // a table of the program's own (places.h) in place of the game's
    const std::vector<uint8_t>& b; uint32_t rows = 0, columns = 0, trailing = 0, width = 0;
    size_t descriptors = 0, index = 0, values = 0, index2 = 0, values2 = 0;
    template <class T> T get(size_t at) const { if (at + sizeof(T) > b.size()) throw std::runtime_error("table ends early"); T v; memcpy(&v, b.data() + at, sizeof v); return v; }
    explicit View(const std::vector<uint8_t>& buf) : b(buf) {
        if (b.size() < 0x40 || memcmp(b.data(), "9FPR", 4)) throw std::runtime_error("not an RPF9 table");
        if (b.size() >= 0x48 && !memcmp(b.data() + 0x40, places::kMagic, 4)) {
            rows = get<uint32_t>(0x44); own = (const places::Row*)(b.data() + 0x48); if (b.size() < 0x48 + (size_t)rows * sizeof(places::Row)) throw std::runtime_error("table ends early"); return;
        }
        const uint32_t second = get<uint32_t>(8), n1 = get<uint16_t>(26), size2 = get<uint32_t>(28);
        columns = get<uint16_t>(32); trailing = get<uint16_t>(34); rows = get<uint32_t>(36); width = b[44];
        const size_t a = b[45] & 1, mask = a ? ~(size_t)15 : ~(size_t)7, w = width;
        if ((w != 1 && w != 2 && w != 4) || trailing > columns) throw std::runtime_error("bad RPF9 table");
        const size_t s2 = (64 + 8 * (size_t)n1 + 8 * a + 7) & mask;
        descriptors = (s2 + size2 + 8 * a + 7) & mask;
        index = (descriptors + 24 * (size_t)columns + w - 1) & ~(w - 1);
        values = (index + w * rows * (columns - trailing) + 7) & ~(size_t)7;
        index2 = (second + w - 1) & ~(w - 1); values2 = (index2 + w * rows * trailing + 7) & ~(size_t)7;
    }
    int Column(uint64_t hash) const { if (own) return hash == kName ? 0 : -1; for (uint32_t i = 0; i < columns; i++) if (get<uint64_t>(descriptors + 24 * i) == hash) return (int)i; return -1; }
    const uint8_t* Value(uint32_t row, int c, size_t need) const {           // null: the row has none
        if (c < 0) return nullptr;
        if (own) return row < rows && own[row].flags & places::Named ? (const uint8_t*)&own[row].name : nullptr;
        const uint32_t main = columns - trailing; const bool tail = (uint32_t)c >= main;
        const size_t at = (tail ? index2 : index) + width * ((size_t)row * (tail ? trailing : main) + (tail ? c - main : c));
        if (at + width > b.size()) return nullptr;
        uint32_t i = 0; memcpy(&i, b.data() + at, width);
        if ((width == 1 && i == 0xFF) || (width == 2 && i == 0xFFFF)) return nullptr;
        const size_t d = descriptors + 24 * c, size = get<uint16_t>(d + 16), v = (tail ? values2 : values) + get<uint32_t>(d + 12) + (size_t)i * size;
        return size < need || v + size > b.size() ? nullptr : b.data() + v;
    }
    bool Location(uint32_t row, Entry& e, bool crypts = true) const {
        if (own) {
            if (row >= rows || own[row].flags & places::Nowhere) return false; const places::Row& r = own[row];
            e.offset = r.offset; e.stored = 16ull * r.stored; e.decoded = r.decoded; e.system = r.system * 16; if (r.version != 255) e.version = r.version;
            if (crypts && r.flags & places::Encrypted) e.crypt = std::make_shared<std::vector<uint8_t>>(64);       // that it is, not how
            return true;
        }
        if (const uint8_t* p = Value(row, Column(kResource), 18)) {
            uint32_t q[4]; memcpy(q, p, 16);
            e.system = q[0] & 0x7FFFFFF0; e.decoded = (uint64_t)e.system + (q[1] & 0xFFFFFFF0); e.stored = 16ull * q[2]; e.offset = 16ull * q[3]; e.version = p[16];
        } else if (const uint8_t* p2 = Value(row, Column(kWide), 24)) {
            uint64_t q[3]; memcpy(q, p2, 24);
            e.offset = 16 * q[0] & 0xFFFFFFFFFF0ull; e.stored = 16 * q[1] & 0xFFFFFFFFFF0ull; e.decoded = q[2] & ((1ull << 44) - 1);
        } else if (const uint8_t* p3 = Value(row, Column(kCompact), 16)) {
            uint32_t q[2]; uint64_t r; memcpy(q, p3, 8); memcpy(&r, p3 + 8, 8);
            e.stored = 16ull * q[0]; e.offset = 16ull * q[1]; e.decoded = r & ((1ull << 48) - 1);
        } else return false;
        if (!crypts) return true;
        if (const uint8_t* c = Value(row, Column(kEncryption), 64)) e.crypt = std::make_shared<std::vector<uint8_t>>(c, c + 64);
        return true;
    }
};
}

std::shared_ptr<Archives::Table> Archives::GetTable(const std::string& name, Archive& a, uint64_t base) {      // (m_ is held)
    auto& t = a.tables[base];
    if (t) return t;
    wchar_t file[40]; swprintf_s(file, L"%012llx.toc.bin", (unsigned long long)base);
    HANDLE h = CreateFileW((fs::path(toc_) / fs::u8path(name) / file).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    auto made = std::make_shared<Table>();
    if (h == INVALID_HANDLE_VALUE) {
        a.tables.erase(base);
        try { made->buf = crypt::Table(a.path, base); } catch (std::exception& e) { throw NotHere(std::string("table not read yet: ") + e.what()); }
        std::error_code ec; const fs::path to = fs::path(toc_) / fs::u8path(name) / file, part = to.wstring() + L"." + std::to_wstring(GetCurrentProcessId()); fs::create_directories(to.parent_path(), ec);
        { std::ofstream o(part, std::ios::binary); o.write((const char*)made->buf.data(), (std::streamsize)made->buf.size()); o.close(); if (!o) ec = std::make_error_code(std::errc::io_error); }
        if (!ec) fs::rename(part, to, ec); if (ec) fs::remove(part, ec);
    } else {
        LARGE_INTEGER size = {}; GetFileSizeEx(h, &size);
        try { made->buf = ReadAt(h, 0, (size_t)size.QuadPart); } catch (...) { CloseHandle(h); a.tables.erase(base); throw; }
        CloseHandle(h);
    }
    try {
        View v(made->buf); const int c = v.Column(kName); made->rows.reserve(v.rows);
        for (uint32_t r = 0; r < v.rows; r++) if (const uint8_t* p = v.Value(r, c, 8)) { uint64_t k; memcpy(&k, p, 8); made->rows.emplace(k, r); }
    } catch (...) { a.tables.erase(base); throw; }
    return a.tables[base] = made;
}

// Goes down a path as far as it leads: rest is what is left of it in the table at base
Entry Archives::Follow(const std::string& path, std::string& name, uint64_t& base, std::string& rest, uint64_t* hash) {
    const size_t s = path.find('/'); name = path.substr(0, s); rest = s == std::string::npos ? "" : path.substr(s + 1); base = 0;
    std::lock_guard<std::mutex> l(m_);
    Archive& a = Get(name);
    while (!rest.empty()) {
        auto t = GetTable(name, a, base); View v(t->buf);
        bool stepped = false;
        for (size_t end = rest.size(); end != std::string::npos && end; end = rest.rfind('/', end - 1)) {      // the longest name first
            const uint64_t key = Key(rest.substr(0, end)); auto it = t->rows.find(key);
            Entry e;
            if (it != t->rows.end() && v.Location(it->second, e)) {
                e.offset += base;
                if (end == rest.size()) { rest.clear(); if (hash) *hash = key; return e; }
                if (e.offset && e.stored && (a.tables.count(e.offset) || !memcmp(ReadAt(a.file, e.offset, 4).data(), "9FPR", 4))) { base = e.offset; rest = rest.substr(end + 1); stepped = true; break; }
            }
        }
        if (!stepped) break;
    }
    return {};
}
Entry Archives::Resolve(const std::string& path) {
    if (path.find('/') == std::string::npos) throw std::runtime_error("no member in " + path);
    std::string name, rest; uint64_t base, hash = 0; bool found = false; Entry e = Follow(path, name, base, rest, &hash); found = rest.empty();
    if (!found) throw std::runtime_error("not found: " + path);
    return e;
}

std::vector<uint8_t> Archives::Read(const std::string& archive, const Entry& e) {
    void* file; { std::lock_guard<std::mutex> l(m_); file = Get(archive).file; }
    std::vector<uint8_t> d = ReadAt(file, e.offset, (size_t)e.stored);
    if (e.crypt) try { crypt::Decrypt(d, e.crypt->data()); } catch (std::exception& x) { throw NotHere(std::string("encrypted member: ") + x.what()); }
    return Unpack(std::move(d), e);
}
std::vector<uint8_t> Archives::Read(const std::string& path, Entry* out) {
    const Entry e = Resolve(path); if (out) *out = e;
    static const char* closed = getenv("TTPF_CLOSED");         // testing aid: the encrypted files that were asked for
    if (closed && e.crypt) { std::lock_guard<std::mutex> l(m_); std::ofstream(closed, std::ios::app) << path << "\n"; }
    return Read(path.substr(0, path.find('/')), e);
}

void Archives::Refresh() {
    if (!crypt::Ready()) return;
    static std::mutex one; std::lock_guard<std::mutex> alone(one);
    for (auto& [name, a] : archives_) {
        const fs::path dir = fs::path(toc_) / fs::u8path(name), top = dir / L"000000000000.toc.bin", part = dir.wstring() + L".new"; std::error_code ec;
        void* file; { std::lock_guard<std::mutex> l(m_); file = Get(name).file; }
        // a table starts with the archive's first 0x40 bytes, the last 16 of which are the cipher's random start
        char kept[0x40] = {}; { std::ifstream f(top, std::ios::binary); f.read(kept, sizeof kept); } const auto now = ReadAt(file, 0, sizeof kept);
        if (!memcmp(kept, now.data(), sizeof kept)) continue;
        fs::remove_all(part, ec); try { crypt::Tables(a.path, part.wstring()); } catch (std::exception&) { fs::remove_all(part, ec); continue; }
        { std::lock_guard<std::mutex> l(m_); a.tables.clear(); }
        fs::create_directories(dir, ec); std::vector<fs::path> old, made;
        for (auto& f : fs::directory_iterator(dir, ec)) if (Suffix(f.path())) old.push_back(f.path());
        for (auto& f : old) fs::remove(f, ec);
        for (auto& f : fs::directory_iterator(part, ec)) made.push_back(f.path());
        std::sort(made.begin(), made.end(), std::greater<>());       // the archive's own table last: without it all of this is done again
        for (auto& f : made) fs::rename(f, dir / f.filename(), ec);
        fs::remove_all(part, ec);
    }
}

Names::Names(const std::wstring& file) {
    std::ifstream f{fs::path(file), std::ios::binary | std::ios::ate}; if (!f) return; text_.resize((size_t)f.tellg()); f.seekg(0); f.read(text_.data(), (std::streamsize)text_.size());
    std::vector<std::pair<uint64_t, uint32_t>> rows;
    for (size_t p = 0; p < text_.size();) {
        size_t e = text_.find('\n', p); if (e == std::string::npos) { e = text_.size(); text_ += '\n'; }
        if (e > p + 17 && text_[p + 16] == '\t') { char* end; text_[p + 16] = 0; rows.push_back({_byteswap_uint64(strtoull(&text_[p], &end, 16)), (uint32_t)(p + 17)}); }
        text_[e] = 0; if (e > p && text_[e - 1] == '\r') text_[e - 1] = 0; p = e + 1;
    }
    std::stable_sort(rows.begin(), rows.end(), [](auto& a, auto& b) { return a.first < b.first; });
    for (auto& r : rows) if (!at_.empty() && at_.back().first == r.first) at_.back() = r; else at_.push_back(r);            // the last line counts
}
const char* Names::Find(uint64_t h) const { auto it = std::lower_bound(at_.begin(), at_.end(), h, [](auto& a, uint64_t v) { return a.first < v; }); return it != at_.end() && it->first == h ? &text_[it->second] : nullptr; }
std::string Names::Label(uint64_t h, bool named, uint64_t offset) const {
    if (named) if (const char* n = Find(h)) return n;
    char b[24]; if (named) snprintf(b, sizeof b, "#%016llx", (unsigned long long)_byteswap_uint64(h)); else snprintf(b, sizeof b, "@%llx", (unsigned long long)offset); return b;
}

// Every row of every table there is, in the order archive, table, row. each(archive, table's place, path in front of its names, row, entry, hash, has one, is an archive)
template <class F> void Archives::Walk(const std::string& only, const Names* names, bool crypts, F each) {
    for (auto& [name, a] : archives_) {
        if (!only.empty() && name != only) continue;
        std::error_code ec; std::vector<uint64_t> bases;
        for (auto& f : fs::directory_iterator(fs::path(toc_) / fs::u8path(name), ec)) { const std::wstring n = f.path().filename().wstring(); if (Suffix(f.path())) bases.push_back(wcstoull(n.c_str(), nullptr, 16)); }
        std::sort(bases.begin(), bases.end()); std::vector<std::vector<uint8_t>> tables;
        std::unordered_map<uint64_t, std::pair<uint64_t, std::string>> parent;        // a nested table's place -> table it is in, its name there
        auto inside = [&](uint64_t at) { return std::binary_search(bases.begin(), bases.end(), at); };
        for (uint64_t base : bases) {
            wchar_t file[40]; swprintf_s(file, L"%012llx.toc.bin", (unsigned long long)base);
            std::ifstream f(fs::path(toc_) / fs::u8path(name) / file, std::ios::binary | std::ios::ate); tables.emplace_back((size_t)f.tellg()); auto& buf = tables.back(); f.seekg(0); f.read((char*)buf.data(), (std::streamsize)buf.size());
            const View v(buf); const int c = v.Column(kName); Entry e;
            for (uint32_t r = 0; r < v.rows; r++) if (v.Location(r, e, false) && e.offset && inside(base + e.offset)) { uint64_t h = 0; const uint8_t* p = v.Value(r, c, 8); if (p) memcpy(&h, p, 8); parent[base + e.offset] = {base, names ? names->Label(h, p, base + e.offset) : ""}; }
        }
        for (size_t k = 0; k < bases.size(); k++) {
            std::string h; int depth = 0; uint64_t b = bases[k]; for (auto it = parent.find(b); b && it != parent.end() && depth++ <= 64; b = it->second.first, it = parent.find(b)) h = "/" + it->second.second + h;
            const std::string head = name + h + "/"; const View v(tables[k]); const int c = v.Column(kName);
            for (uint32_t r = 0; r < v.rows; r++) { Entry e; if (!v.Location(r, e, crypts)) continue; e.offset += bases[k]; uint64_t hash = 0; const uint8_t* p = v.Value(r, c, 8); if (p) memcpy(&hash, p, 8); each(name, bases[k], head, r, std::move(e), hash, p != nullptr); }
        }
    }
}

std::vector<Archives::Row> Archives::All(const std::vector<int>& versions, const std::wstring& namesFile, const std::string& only) {
    const Names names(namesFile); std::vector<Row> out;
    Walk(only, &names, true, [&](const std::string&, uint64_t, const std::string& head, uint32_t, Entry e, uint64_t hash, bool named) {
        if (std::find(versions.begin(), versions.end(), e.version) != versions.end()) { std::string path = head + names.Label(hash, named, e.offset); out.push_back({std::move(path), std::move(e)}); } });
    return out;
}

Archives::Catalogue Archives::Everything(const Names& names) {
    Catalogue c; std::unordered_map<uint64_t, uint32_t> places; std::vector<std::pair<uint32_t, uint64_t>> at;
    Walk("", &names, false, [&](const std::string& archive, uint64_t base, const std::string& head, uint32_t row, Entry e, uint64_t hash, bool named) {
        if (c.archives.empty() || c.archives.back() != archive) c.archives.push_back(archive);
        if (c.tables.empty() || c.tables.back().head != head || c.tables.back().base != base) c.tables.push_back({(uint32_t)c.archives.size() - 1, base, head});
        at.push_back({(uint32_t)c.archives.size() - 1, e.offset}); c.items.push_back({named ? hash : e.offset, e.decoded, (uint32_t)c.tables.size() - 1, row, e.version, named, false}); });
    std::vector<std::pair<uint32_t, uint64_t>> nested; for (auto& t : c.tables) if (t.base) nested.push_back({t.archive, t.base}); std::sort(nested.begin(), nested.end());
    for (size_t i = 0; i < at.size(); i++) c.items[i].archive = std::binary_search(nested.begin(), nested.end(), at[i]);
    c.items.shrink_to_fit(); return c;
}
Archives::Place Archives::At(const Catalogue& c, const Catalogue::Item& i) {
    Place p; const auto& t = c.tables[i.table]; p.archive = c.archives[t.archive]; p.base = t.base; p.member = true; std::lock_guard<std::mutex> l(m_);
    auto table = GetTable(p.archive, Get(p.archive), t.base); const View v(table->buf); if (!v.Location(i.row, p.e)) throw std::runtime_error("the archive has changed"); p.e.offset += t.base; p.named = i.named; if (i.named) p.hash = i.hash; return p;
}

bool Archives::IsArchive(const std::string& archive, const Entry& e) {
    if (!e.offset || !e.stored) return false; void* file; { std::lock_guard<std::mutex> l(m_); auto& a = Get(archive); if (a.tables.count(e.offset)) return true; file = a.file; }
    return !memcmp(ReadAt(file, e.offset, 4).data(), "9FPR", 4);
}
std::vector<std::pair<std::string, Archives::Place>> Archives::Children(const Place& p, const Names& names) {
    std::vector<std::pair<std::string, Place>> out; if (p.member && !IsArchive(p.archive, p.e)) return out;
    const uint64_t base = p.member ? p.e.offset : p.base; const std::string prefix = p.member ? "" : p.prefix; std::set<std::string> folders;
    std::shared_ptr<Table> t; { std::lock_guard<std::mutex> l(m_); t = GetTable(p.archive, Get(p.archive), base); } const View v(t->buf); const int c = v.Column(kName);
    for (uint32_t r = 0; r < v.rows; r++) {
        Place q{p.archive, base, "", true}; if (!v.Location(r, q.e)) continue; q.e.offset += base; if (const uint8_t* n = v.Value(r, c, 8)) { memcpy(&q.hash, n, 8); q.named = true; }
        std::string label = names.Label(q.hash, q.named, q.e.offset); if (label.compare(0, prefix.size(), prefix)) continue; label.erase(0, prefix.size());
        if (const size_t s = label.find('/'); s != std::string::npos) folders.insert(label.substr(0, s)); else out.push_back({std::move(label), std::move(q)});
    }
    std::stable_sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.first < b.first; }); std::vector<std::pair<std::string, Place>> all;
    for (auto& f : folders) all.push_back({f, {p.archive, base, prefix + f + "/"}}); all.insert(all.end(), std::make_move_iterator(out.begin()), std::make_move_iterator(out.end())); return all;
}
Archives::Place Archives::Find(const std::string& text, const Names& names) {
    std::string path = text; while (!path.empty() && path.back() == '/') path.pop_back(); while (!path.empty() && path[0] == '/') path.erase(0, 1);
    Place p; std::string rest; const bool top = path.find('/') == std::string::npos; p.e = Follow(path, p.archive, p.base, rest, &p.hash); if (rest.empty()) { p.member = p.named = !top; return p; }
    std::shared_ptr<Table> t; { std::lock_guard<std::mutex> l(m_); t = GetTable(p.archive, Get(p.archive), p.base); } const View v(t->buf); const int c = v.Column(kName); const std::string folder = rest + "/"; Entry e;
    for (uint32_t r = 0; r < v.rows; r++) {
        uint64_t h = 0; const uint8_t* n = v.Value(r, c, 8); if (n) memcpy(&h, n, 8); if (rest[0] == '@' && !n && v.Location(r, e) && names.Label(0, false, p.base + e.offset) == rest) { p.e = e; p.e.offset += p.base; p.member = true; return p; }
        if (const char* s = n ? names.Find(h) : nullptr; s && !strncmp(s, folder.c_str(), folder.size())) { p.prefix = folder; return p; }
    }
    throw std::runtime_error("'" + rest + "' not found in " + p.archive);
}
std::vector<uint8_t> Archives::Head(const std::string& archive, const Entry& e) {
    if (!e.stored) return {}; void* file; { std::lock_guard<std::mutex> l(m_); file = Get(archive).file; }
    auto d = ReadAt(file, e.offset, (size_t)std::min<uint64_t>(e.stored, 0x2000)); const size_t from = NextData(d, 0); if (d.size() > from + 0x200) d.resize(from + 0x200);
    if (e.crypt) crypt::Decrypt(d, e.crypt->data(), e.stored); const bool zlib = ZlibHead(d, from); if ((!zlib && e.stored >= e.decoded) || from >= d.size()) return d;
    std::vector<uint8_t> o(0x400); size_t made = 0, used = 0; bool whole = false; try { whole = InflateTo(d.data() + from, d.size() - from, zlib, o.data(), o.size(), made, used); } catch (TooMuch&) {}
    if (!whole && !made) return d; o.resize(std::min<size_t>(made, 0x200)); return o;
}

// ============================================================ resources
size_t Resource::At(uint64_t a) const {
    size_t at;
    if (a >= 0x50000000 && a < 0x60000000) at = (size_t)(a - 0x50000000);
    else if (a >= 0x60000000 && a < 0x60000000 + data.size()) at = (size_t)(system_ + a - 0x60000000);
    else throw std::runtime_error("address outside the resource");
    if (at >= data.size()) throw std::runtime_error("address past the end");
    return at;
}
std::vector<size_t> Resource::array(size_t at) const {
    const size_t base = deref(at), n = u16(at + 8); std::vector<size_t> out;
    if (base != None) for (size_t i = 0; i < n; i++) out.push_back(deref(base + 8 * i));
    return out;
}

} // namespace rpf9
