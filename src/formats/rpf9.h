// Reads members of the game's RPF9 archives: tables of contents (kept in the clear in ~/.cache/openvi/toc), zlib chunks, resources.
// Encrypted members, and tables that are not there yet, go through crypt.h; where that cannot, NotHere is thrown. Safe to use from several threads.
#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace rpf9 {

struct NotHere : std::runtime_error { using std::runtime_error::runtime_error; };     // encrypted and not to be opened, or a layout this reader does not know

struct Entry {
    uint64_t offset = 0;          // in the .rpf file
    uint64_t stored = 0, decoded = 0;
    int version = -1;             // resource type, -1: a plain file
    uint32_t system = 0;          // resources: bytes of the system part, the graphics part follows
    std::shared_ptr<std::vector<uint8_t>> crypt;      // an encrypted member's record (64 bytes), else null
};

uint64_t NameHash(std::string name);                       // as the tables hold it (little endian u64)
uint32_t Joaat(const std::string& text);
std::vector<uint8_t> Inflate(const uint8_t* zlib, size_t n, size_t most);      // a whole stream of at most `most` bytes; throws

// The known names of members: OpenVI's list, lines of "16 hex TAB name". Some 25 MB
class Names {
public:
    explicit Names(const std::wstring& file);
    const char* Find(uint64_t hash) const;                 // null: not known
    std::string Label(uint64_t hash, bool named, uint64_t offset) const;       // the name, "#<16 hex>" or "@<offset>"
private:
    std::string text_; std::vector<std::pair<uint64_t, uint32_t>> at_;
};

class Archives {
public:
    void Open(const std::wstring& game, const std::wstring& tocDir);
    ~Archives();
    Entry Resolve(const std::string& path);                // <archive>/<entry>/<entry>..., "#<16 hex>" for a hash; throws
    std::vector<uint8_t> Read(const std::string& archive, const Entry& e);
    std::vector<uint8_t> Read(const std::string& path, Entry* e = nullptr);
    const std::wstring& game() const { return game_; }
    // Every member of every table there is with one of the resource types asked for, in the order archive, table, row. names: a file
    // of lines "16 hex TAB name"; a member without a name is "#<16 hex>"
    struct Row { std::string path; Entry e; std::string archive() const { return path.substr(0, path.find('/')); } };
    std::vector<Row> All(const std::vector<int>& versions, const std::wstring& names, const std::string& only = "");      // only: one archive
    // Browsing: a table of contents (an archive or one inside it), a folder in one (prefix) or, with member set, one of its rows
    struct Place { std::string archive; uint64_t base = 0; std::string prefix; bool member = false; Entry e; uint64_t hash = 0; bool named = false; };
    std::vector<std::string> List() const { std::vector<std::string> o; for (auto& a : archives_) o.push_back(a.first); return o; }
    std::vector<std::pair<std::string, Place>> Children(const Place& p, const Names& names);       // folders first, each by name
    Place Find(const std::string& path, const Names& names);
    bool IsArchive(const std::string& archive, const Entry& e);
    std::vector<uint8_t> Head(const std::string& archive, const Entry& e);                      // its first bytes (some 512), cheaply
    // Every member there is, small enough to be kept for searching
    struct Catalogue {
        struct Table { uint32_t archive; uint64_t base; std::string head; }; struct Item { uint64_t hash; uint64_t decoded; uint32_t table, row; int version; bool named, archive; };      // hash: the offset without a name
        std::vector<Table> tables; std::vector<Item> items; std::vector<std::string> archives;
    };
    Catalogue Everything(const Names& names);
    Place At(const Catalogue& c, const Catalogue::Item& i);
    void Refresh();                                        // makes the tables of archives that have none, or older ones than the archive
private:
    struct Table { std::vector<uint8_t> buf; std::unordered_map<uint64_t, uint32_t> rows; };
    struct Archive { std::wstring path; void* file = nullptr; std::map<uint64_t, std::shared_ptr<Table>> tables; };
    Archive& Get(const std::string& name);
    Entry Follow(const std::string& path, std::string& name, uint64_t& base, std::string& rest, uint64_t* hash);
    template <class F> void Walk(const std::string& only, const Names* names, bool crypts, F each);
    std::shared_ptr<Table> GetTable(const std::string& name, Archive& a, uint64_t base);
    std::wstring game_, toc_;
    std::mutex m_;
    std::map<std::string, Archive> archives_;
};

// A decoded resource, addressed by its own pointers (0x50000000: system part, 0x60000000: graphics part). Every read is checked.
class Resource {
public:
    static constexpr size_t None = ~(size_t)0;
    Resource(std::vector<uint8_t> d, uint32_t system) : data(std::move(d)), system_(system) {}
    template <class T> T get(size_t at) const { Need(at, sizeof(T)); T v; memcpy(&v, data.data() + at, sizeof v); return v; }
    uint8_t u8(size_t at) const { return get<uint8_t>(at); }
    uint16_t u16(size_t at) const { return get<uint16_t>(at); }
    uint32_t u32(size_t at) const { return get<uint32_t>(at); }
    uint64_t u64(size_t at) const { return get<uint64_t>(at); }
    float f32(size_t at) const { return get<float>(at); }
    size_t At(uint64_t address) const;
    size_t deref(size_t at) const { const uint64_t a = u64(at); return a ? At(a) : None; }      // None: a null pointer
    size_t must(size_t at) const { const size_t p = deref(at); if (p == None) throw std::runtime_error("null pointer"); return p; }
    std::vector<size_t> array(size_t at) const;                                                // {pointer, u16 count} of pointers
    void Need(size_t at, size_t n) const { if (at > data.size() || n > data.size() - at) throw std::runtime_error("read past the resource"); }
    std::vector<uint8_t> data;
private:
    uint32_t system_;
};

} // namespace rpf9
