// TTPF textures: files opened, textures decoded, thumbnails, the search for a pattern
#include "textures_state.h"

#include <algorithm>
#include <cmath>
#include <cstring>

ImFont* MonoFont() { return textures::A.mono; }

namespace textures {
App A;

Archive* CurArchive() { return (A.cur >= 0 && A.files[A.cur]->archive) ? A.files[A.cur]->archive.get() : nullptr; }
// ---- the thread that makes thumbnails ----
void WorkerLoop() {
    for (;;) {
        std::pair<int, int> job; Archive* ar;
        {
            std::unique_lock<std::mutex> l(A.qMutex);
            A.qCv.wait(l, [] { return A.quit || !A.queue.empty(); });
            if (A.quit) return;
            job = A.queue.back(); A.queue.pop_back(); // the last one asked for (the one in view) first
            ar = A.workerArchive;
        }
        ThumbResult r; r.gen = job.first; r.tex = job.second;
        try {
            if (!ar) throw std::runtime_error("no file");
            const Texture& t = ar->textures[job.second];
            if (!CodecSupported(t.guess)) throw std::runtime_error(CodecName(t.guess));
            Decoded d = ar->Thumbnail(t, 128);
            r.rgba = std::move(d.rgba); r.w = d.width; r.h = d.height;
        } catch (std::exception& e) { r.err = e.what(); }
        std::lock_guard<std::mutex> l(A.qMutex);
        A.results.push_back(std::move(r));
    }
}

static void ResetThumbs() {
    std::lock_guard<std::mutex> l(A.qMutex);
    A.gen++; A.queue.clear(); A.results.clear();
    for (auto& [k, t] : A.thumbs) t.tex.Release();
    A.thumbs.clear();
    A.workerArchive = CurArchive();
}

void PumpThumbResults() {
    std::vector<ThumbResult> res;
    { std::lock_guard<std::mutex> l(A.qMutex); res.swap(A.results); }
    for (auto& r : res) {
        if (r.gen != A.gen) continue;
        Thumb& t = A.thumbs[r.tex];
        if (r.err.empty()) { t.tex.Upload(r.rgba.data(), r.w, r.h); t.state = 1; } else { t.state = 2; t.err = r.err; }
    }
}

void RequestThumb(int tex) {
    if (A.thumbs.count(tex)) return;
    A.thumbs[tex].state = 0;
    std::lock_guard<std::mutex> l(A.qMutex);
    A.queue.emplace_back(A.gen, tex);
    A.qCv.notify_one();
}

// ---- opening files ----
void AddPaths(const std::vector<std::wstring>& paths) {
    std::vector<std::wstring> list;
    for (auto& p : paths) {
        std::error_code ec;
        if (fs::is_directory(p, ec)) {
            for (auto it = fs::recursive_directory_iterator(p, fs::directory_options::skip_permission_denied, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (ec) break;
                if (it->is_regular_file(ec) && _wcsicmp(it->path().extension().c_str(), L".ttpf") == 0) list.push_back(it->path().wstring());
            }
        } else list.push_back(p);
    }
    std::sort(list.begin(), list.end());
    int first = -1;
    for (auto& p : list) {
        bool dup = false;
        for (size_t i = 0; i < A.files.size(); i++) if (_wcsicmp(A.files[i]->path.c_str(), p.c_str()) == 0) { dup = true; if (first < 0) first = (int)i; }
        if (dup) continue;
        auto f = std::make_unique<FileEntry>();
        f->path = p; f->name = Utf8(fs::path(p).filename().wstring());
        try { f->archive = Archive::Open(p); f->size = f->archive->fileSize; } catch (std::exception& e) { f->error = e.what(); }
        A.files.push_back(std::move(f));
        if (first < 0) first = (int)A.files.size() - 1;
    }
    if (list.empty()) A.status = "No .ttpf files in the selection.";
    if (first >= 0) {
        A.cur = first; A.sel = -1; A.hasImg = false; A.err.clear(); A.tex.Release();
        A.rowsDirty = true; A.hexDirty = true; ResetThumbs();
    }
}

void SelectFile(int i) {
    if (i == A.cur) return;
    A.cur = i; A.sel = -1; A.hasImg = false; A.err.clear(); A.tex.Release(); A.rowsDirty = true; A.hexDirty = true;
    ResetThumbs();
}

// ---- filtre ----
static std::string Lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
void RebuildRows() {
    A.rows.clear();
    Archive* ar = CurArchive(); if (!ar) return;
    std::string q = Lower(A.search);
    std::vector<std::string> words; { size_t s = 0; while (s < q.size()) { size_t e = q.find(' ', s); if (e == std::string::npos) e = q.size(); if (e > s) words.push_back(q.substr(s, e - s)); s = e + 1; } }
    static const Codec codecs[] = {Codec::BC1, Codec::BC3, Codec::BC5, Codec::BC6H, Codec::BC7, Codec::BC4, Codec::Raw};
    for (auto& t : ar->textures) {
        if (A.fCodec && t.guess != codecs[A.fCodec - 1]) continue;
        if (A.fSupported && !t.supported) continue;
        int m = std::max(t.width, t.height);
        if (A.fSize == 1 && m < 2048) continue;
        if (A.fSize == 2 && m < 1024) continue;
        if (A.fSize == 3 && m < 512) continue;
        if (A.fSize == 4 && m >= 256) continue;
        if (!words.empty()) {
            std::string hay = Lower(std::to_string(t.index) + " " + std::to_string(t.width) + "x" + std::to_string(t.height) + " " + Hex(t.fmt, 3) + " " + CodecName(t.guess));
            bool ok = true; for (auto& w : words) if (hay.find(w) == std::string::npos) { ok = false; break; }
            if (!ok) continue;
        }
        A.rows.push_back(t.index);
    }
    auto key = [&](const Texture& t) -> int64_t {
        switch (A.sortCol) { case 1: return (int64_t)t.width * t.height; case 2: return t.fmt; case 3: return (int)t.guess; case 4: return (int64_t)t.chunks.size(); }
        return t.index;
    };
    std::stable_sort(A.rows.begin(), A.rows.end(), [&](int a, int b) {
        int64_t ka = key(ar->textures[a]), kb = key(ar->textures[b]);
        if (ka != kb) return A.sortAsc ? ka < kb : ka > kb;
        return a < b;
    });
    A.rowsDirty = false;
}

// ---- decoding ----
void UploadDisplay() {
    A.texDirty = false;
    if (!A.hasImg) { A.tex.Release(); return; }
    const auto& src = A.img.rgba; size_t n = (size_t)A.img.width * A.img.height;
    std::vector<uint8_t> out(n * 4);
    int on = A.chans[0] + A.chans[1] + A.chans[2] + A.chans[3];
    int only = -1; if (on == 1) for (int c = 0; c < 4; c++) if (A.chans[c]) only = c;
    for (size_t i = 0; i < n; i++) {
        const uint8_t* s = &src[i * 4]; uint8_t* d = &out[i * 4];
        if (only >= 0) { d[0] = d[1] = d[2] = s[only]; d[3] = 255; continue; }
        d[0] = A.chans[0] ? s[0] : 0; d[1] = A.chans[1] ? s[1] : 0; d[2] = A.chans[2] ? s[2] : 0; d[3] = A.chans[3] ? s[3] : 255;
    }
    A.tex.Upload(out.data(), A.img.width, A.img.height);
}

void DecodeCurrent(bool fit) {
    Archive* ar = CurArchive();
    if (!ar || A.sel < 0) return;
    const Texture& t = ar->textures[A.sel];
    DecodeOptions o;
    static const Codec codecs[] = {Codec::BC1, Codec::BC3, Codec::BC4, Codec::BC5, Codec::BC7};
    if (A.codecSel > 0) { o.codecOverride = true; o.codec = codecs[A.codecSel - 1]; }
    o.swizzle = A.swzSel; o.pattern = A.customPat;
    try {
        A.img = ar->DecodeMip(t, A.mipSel, o);
        A.hasImg = true; A.err.clear();
        if (A.swzSel != 2) strncpy_s(A.customPat, A.img.pattern.c_str(), _TRUNCATE);
    } catch (std::exception& e) {
        A.hasImg = false; A.err = e.what(); A.img.rgba.clear();
        try { if (A.img.mips.empty()) A.img.mips = ar->MipLayout(t, o.codecOverride ? o.codec : t.guess); } catch (...) {}
    }
    UploadDisplay();
    if (fit) A.fitNext = true;
}

void SelectTex(int idx) {
    A.sel = idx; A.mipSel = 0; A.codecSel = 0; A.hexSrc = -2; A.hexDirty = true; A.img = Decoded(); A.scrollToSel = true;
    DecodeCurrent(true);
}
// Makes the picture as seen on the screen (turned, mirrored, with the chosen channels)
static std::vector<uint8_t> DisplayedRGBA(int& W, int& H) {
    int w = A.img.width, h = A.img.height; bool r90 = A.rot % 2 == 1;
    W = r90 ? h : w; H = r90 ? w : h;
    std::vector<uint8_t> out((size_t)W * H * 4);
    int on = A.chans[0] + A.chans[1] + A.chans[2] + A.chans[3], only = -1;
    if (on == 1) for (int c = 0; c < 4; c++) if (A.chans[c]) only = c;
    for (int v = 0; v < H; v++) for (int u0 = 0; u0 < W; u0++) {
        int u = A.flip ? W - 1 - u0 : u0, x, y;
        switch (A.rot) { case 1: x = v; y = h - 1 - u; break; case 2: x = w - 1 - u; y = h - 1 - v; break; case 3: x = w - 1 - v; y = u; break; default: x = u; y = v; }
        const uint8_t* s = &A.img.rgba[((size_t)y * w + x) * 4]; uint8_t* d = &out[((size_t)v * W + u0) * 4];
        if (only >= 0) { d[0] = d[1] = d[2] = s[only]; d[3] = 255; }
        else { d[0] = A.chans[0] ? s[0] : 0; d[1] = A.chans[1] ? s[1] : 0; d[2] = A.chans[2] ? s[2] : 0; d[3] = A.chans[3] ? s[3] : 255; }
    }
    return out;
}

void ExportPNG() {
    Archive* ar = CurArchive(); if (!ar || !A.hasImg) return;
    int W, H; auto px = DisplayedRGBA(W, H);
    std::wstring stem = fs::path(A.files[A.cur]->path).stem().wstring();
    wchar_t def[260]; swprintf_s(def, L"%s_%d_%dx%d_%S.png", stem.c_str(), A.sel, W, H, CodecName(A.img.codec));
    std::wstring p = SavePngDialog(def);
    if (p.empty()) return;
    A.status = SavePNG(p, W, H, px.data()) ? "Saved: " + Utf8(p) : "Could not save PNG.";
}

// ---- search for a pattern ----
void StartFind() {
    if (A.finding || !A.hasImg) return;
    if (A.finder.joinable()) A.finder.join();
    Archive* ar = CurArchive();
    A.findKey = LearnKey(ar->textures[A.sel], A.img.bb, A.img.bw, A.img.bh);
    A.finding = true; A.findCancel = false; A.findDone = false; A.findProg = 0; A.findErr.clear();
    auto raw = A.img.raw; Codec c = A.img.codec; int w = A.img.pw, h = A.img.ph; std::string cur = A.img.pattern;
    A.finder = std::thread([raw, c, w, h, cur] {
        try {
            A.findRes = FindPattern(raw, c, w, h, {cur}, [](float p, const std::string& pat) {
                A.findProg = p; std::lock_guard<std::mutex> l(A.findMutex); A.findPat = pat; }, A.findCancel);
        } catch (std::exception& e) { std::lock_guard<std::mutex> l(A.findMutex); A.findErr = e.what(); }
        A.findDone = true;
    });
}

void PollFind() {
    if (!A.finding || !A.findDone) return;
    A.finder.join(); A.finding = false;
    if (A.findErr.empty()) {
        LearnSet(A.findKey, A.findRes.pattern); LearnSave(A.patternsFile);
        A.swzSel = 0; DecodeCurrent(false);
        A.status = "Found pattern: " + A.findRes.pattern + " (saved for textures of the same size and tile mode)";
    } else A.status = A.findErr;
}
} // namespace textures
