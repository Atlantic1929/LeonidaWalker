#include "places.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>

#include "rpf9.h"

namespace fs = std::filesystem;
namespace places {
static bool Head(const std::wstring& archive, char* b) { std::ifstream f(fs::path(archive), std::ios::binary); return (bool)f.read(b, 64); }
static uint64_t Sum(const char* b) { uint64_t h = 14695981039346656037ull; for (int i = 0; i < 64; i++) h = (h ^ (uint8_t)b[i]) * 1099511628211ull; return h; }
bool Current(const std::string& name, const std::wstring& archive, const std::wstring& folder) {
    char a[64], b[64]; std::ifstream f(fs::path(folder) / fs::u8path(name) / L"000000000000.toc.bin", std::ios::binary); return f.read(a, 64) && Head(archive, b) && !memcmp(a, b, 64);
}

Pack::Pack(const std::wstring& file) : file_(file) {
    std::ifstream f(fs::path(file), std::ios::binary); char magic[4]; uint32_t n = 0; if (!f.read(magic, 4) || memcmp(magic, "LWP1", 4) || !f.read((char*)&n, 4) || n > 10000) return;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t l = 0; f.read((char*)&l, 1); std::string name(l, 0); f.read(name.data(), l); At a = {}; f.read((char*)&a.head, 8); f.read((char*)&a.tables, 16); a.from = (uint64_t)f.tellg(); f.seekg(a.packed, std::ios::cur);
        if (!f) { at_.clear(); return; } at_[name] = a;
    }
}
bool Pack::Knows(const std::string& name, const std::wstring& archive) const { char b[64]; auto it = at_.find(name); return it != at_.end() && Head(archive, b) && Sum(b) == it->second.head; }
void Pack::Unpack(const std::string& name, const std::wstring& archive, const std::wstring& folder) const {
    char head[64]; const At a = at_.at(name); if (!Head(archive, head) || Sum(head) != a.head) throw std::runtime_error(name + " is of another version");
    std::vector<uint8_t> packed(a.packed); { std::ifstream f(fs::path(file_), std::ios::binary); f.seekg((std::streamoff)a.from); if (!f.read((char*)packed.data(), (std::streamsize)packed.size())) throw std::runtime_error("places.bin ends early"); }
    const auto d = rpf9::Inflate(packed.data(), packed.size(), a.size); const size_t n = a.rows, start = 12 * (size_t)a.tables; if (d.size() != a.size || a.size != start + n * 29) throw std::runtime_error("places.bin is damaged");
    const uint8_t* p = d.data() + start; std::vector<Row> rows(n);
    auto number = [&](int bytes, auto put) { for (size_t i = 0; i < n; i++) { uint64_t v = 0; for (int b = 0; b < bytes; b++) v |= (uint64_t)p[(size_t)b * n + i] << 8 * b; put(rows[i], v); } p += (size_t)bytes * n; };
    number(8, [](Row& r, uint64_t v) { r.name = v; }); number(5, [](Row& r, uint64_t v) { r.offset = v * 16; }); number(4, [](Row& r, uint64_t v) { r.stored = (uint32_t)v; });
    number(6, [](Row& r, uint64_t v) { r.decoded = v; }); number(4, [](Row& r, uint64_t v) { r.system = (uint32_t)v; }); number(1, [](Row& r, uint64_t v) { r.version = (uint8_t)v; }); number(1, [](Row& r, uint64_t v) { r.flags = (uint8_t)v; });
    const fs::path to = fs::path(folder) / fs::u8path(name); std::error_code ec; fs::create_directories(to, ec);
    { std::vector<fs::path> old; for (auto& f : fs::directory_iterator(to, ec)) old.push_back(f.path()); for (auto& f : old) if (f.extension() == L".bin") fs::remove(f, ec); }
    size_t end = n;
    for (size_t k = a.tables; k-- > 0;) {                 // the archive's own table last: without it all of this is done again
        uint64_t base; uint32_t count; memcpy(&base, d.data() + 12 * k, 8); memcpy(&count, d.data() + 12 * k + 8, 4); if (count > end) throw std::runtime_error("places.bin is damaged"); end -= count;
        wchar_t file[40]; swprintf_s(file, L"%012llx.toc.bin", (unsigned long long)base); const fs::path part = to / L"part";
        { std::ofstream o(part, std::ios::binary); o.write(head, 64); o.write(kMagic, 4); o.write((const char*)&count, 4); o.write((const char*)(rows.data() + end), (std::streamsize)(count * sizeof(Row))); o.close(); if (!o) throw std::runtime_error("cannot write " + part.u8string()); }
        fs::rename(part, to / file);
    }
}
}
