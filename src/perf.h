// Testing aid: TTPF_PERF=<file> writes where a frame's time goes, in ms, every 60 frames: per stage the CPU's and the GPU's.
#pragma once
#include <windows.h>
#include <d3d11.h>
#include <cstdio>
#include <cstdlib>
#include <vector>

// what this frame gave the card (TTPF_FRAMES)
struct Made { int textures = 0, models = 0, freed = 0; size_t texBytes = 0, modelBytes = 0; };
extern Made g_made;
struct Card { size_t textures = 0, room = 0, models = 0, traced = 0, tracedBlocks = 0; long long local = 0, shared = 0, all = 0; };      // bytes
inline Card g_card;

struct Perf {
    enum { kRing = 6, kMarks = 32 };
    FILE* file = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    struct Set { ID3D11Query* off = nullptr; ID3D11Query* q[kMarks] = {}; const char* name[kMarks] = {}; int n = 0; bool used = false; } ring[kRing];
    int at = -1, frames = 0, seen = 0;
    LARGE_INTEGER hz{}, last{};
    struct Sum { const char* name; double cpu, gpu; };
    std::vector<Sum> sums;
    std::vector<std::pair<const char*, float>> now;      // this frame's stages (CPU)
    static Perf& Get() { static Perf p; return p; }
    Sum& Of(const char* name) { for (auto& s : sums) if (s.name == name) return s; sums.push_back({name, 0, 0}); return sums.back(); }
    void Begin(ID3D11Device* dev, ID3D11DeviceContext* c) {
        static const char* path = getenv("TTPF_PERF");
        if (!path) return;
        if (!file) { file = fopen(path, "w"); QueryPerformanceFrequency(&hz); if (!file) { path = nullptr; return; } }
        ctx = c; at = (at + 1) % kRing; Set& s = ring[at];
        if (s.used) Read(s);
        if (!s.off) {
            D3D11_QUERY_DESC d = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0}; dev->CreateQuery(&d, &s.off);
            d.Query = D3D11_QUERY_TIMESTAMP; for (auto& q : s.q) dev->CreateQuery(&d, &q);
        }
        s.n = 0; s.used = true; ctx->Begin(s.off);
        ctx->End(s.q[s.n]); s.name[s.n++] = "";
        now.clear(); QueryPerformanceCounter(&last);
    }
    void Mark(const char* name, bool gpu = true) {       // the stage that ends here
        if (!ctx) return;
        LARGE_INTEGER t; QueryPerformanceCounter(&t);
        const double took = (t.QuadPart - last.QuadPart) * 1000.0 / hz.QuadPart;
        Of(name).cpu += took; now.push_back({name, (float)took}); last = t;
        Set& s = ring[at];
        if (gpu && s.used && s.n < kMarks) { ctx->End(s.q[s.n]); s.name[s.n++] = name; }
    }
    void EndGpu() { if (ctx) ctx->End(ring[at].off); }
    void Read(Set& s) {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj; UINT64 a = 0, b = 0;
        while (ctx->GetData(s.off, &dj, sizeof dj, 0) == S_FALSE) Sleep(0);
        if (!dj.Disjoint) {
            seen++;
            for (int i = 0; i < s.n; i++) { while (ctx->GetData(s.q[i], &b, 8, 0) == S_FALSE) Sleep(0); if (i) Of(s.name[i]).gpu += (b - a) * 1000.0 / dj.Frequency; a = b; }
        }
        if (++frames < 60) return;
        double c = 0, g = 0; for (auto& x : sums) { c += x.cpu; g += x.gpu; }
        fprintf(file, "frame %.1f ms  gpu %.1f |", c / frames, g / seen);
        for (auto& x : sums) fprintf(file, " %s %.2f/%.2f", x.name, x.cpu / frames, x.gpu / seen);
        fprintf(file, "\n"); fflush(file); frames = seen = 0; for (auto& x : sums) x.cpu = x.gpu = 0;
    }
};
#define PERF(name) Perf::Get().Mark(name)
