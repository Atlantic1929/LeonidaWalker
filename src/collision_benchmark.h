#pragma once
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <algorithm>
#include <vector>
#include <string>
#include <fstream>
#include <filesystem>
#include <cstdio>
#include <numeric>
#include "collision_gpu.h"
namespace collision_bench {
struct Result {
    std::vector<double> ms,gpu;
    double cpu=0,vram=0,triangles=0,draws=0; unsigned count=0;
};
struct Run {
    int phase=-1,frame=0; float cam[3]{},yaw=0,pitch=0; int oldMode=0;
    Result results[2]; LARGE_INTEGER start{},freq{}; uint64_t cpuStart=0;
    PDH_HQUERY query=nullptr; PDH_HCOUNTER counter=nullptr; double lastGpu=0; bool gpuValid=false;
    std::wstring path;
    static uint64_t CpuTime() {
        FILETIME c,e,k,u; if(!GetProcessTimes(GetCurrentProcess(),&c,&e,&k,&u)) return 0;
        ULARGE_INTEGER a,b; a.LowPart=k.dwLowDateTime; a.HighPart=k.dwHighDateTime;
        b.LowPart=u.dwLowDateTime; b.HighPart=u.dwHighDateTime; return a.QuadPart+b.QuadPart;
    }
    void GpuSample() {
        if(!query || PdhCollectQueryData(query)!=ERROR_SUCCESS) return;
        DWORD bytes=0,n=0; auto status=PdhGetFormattedCounterArrayW(counter,PDH_FMT_DOUBLE,&bytes,&n,nullptr);
        if(status!=PDH_MORE_DATA || !bytes) return;
        std::vector<BYTE> buf(bytes); auto* items=(PDH_FMT_COUNTERVALUE_ITEM_W*)buf.data();
        if(PdhGetFormattedCounterArrayW(counter,PDH_FMT_DOUBLE,&bytes,&n,items)!=ERROR_SUCCESS) return;
        std::wstring pid=L"pid_"+std::to_wstring(GetCurrentProcessId())+L"_"; double peak=0; bool valid=false;
        for(DWORD i=0;i<n;i++) if(items[i].szName && wcsstr(items[i].szName,pid.c_str()) &&
            items[i].FmtValue.CStatus==ERROR_SUCCESS) { peak=std::max(peak,items[i].FmtValue.doubleValue); valid=true; }
        if(valid) { lastGpu=peak; gpuValid=true; }
    }
    void Start(const float* p,float y,float t,int mode) {
        Stop(); for(int a=0;a<3;a++) cam[a]=p[a]; yaw=y; pitch=t; oldMode=mode;
        results[0]=Result{}; results[1]=Result{}; phase=0; frame=0;
        QueryPerformanceFrequency(&freq);
        if(PdhOpenQueryW(nullptr,0,&query)==ERROR_SUCCESS) {
            if(PdhAddEnglishCounterW(query,L"\\GPU Engine(*)\\Utilization Percentage",0,&counter)!=ERROR_SUCCESS) { PdhCloseQuery(query); query=nullptr; }
            else PdhCollectQueryData(query);
        }
        SYSTEMTIME now; GetLocalTime(&now); wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr,exe,MAX_PATH);
        wchar_t file[100]; swprintf_s(file,L"collision-benchmark-%04d%02d%02d-%02d%02d%02d-%03d.csv",now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond,now.wMilliseconds);
        path=(std::filesystem::path(exe).parent_path()/file).wstring();
    }
    void Stop() { if(query) PdhCloseQuery(query); query=nullptr; counter=nullptr; phase=-1; gpuValid=false; }
    bool Active() const { return phase>=0; }
    void Tick(double ms,const collision_gpu::Stats& s,double vram) {
        if(!Active()) return;
        LARGE_INTEGER now; QueryPerformanceCounter(&now);
        if(frame==90) { start=now; cpuStart=CpuTime(); }
        if(frame>=90) {
            auto& r=results[phase]; r.ms.push_back(ms); r.triangles+=s.triangles; r.draws+=s.draws; r.vram+=vram; r.count++;
            if((frame-90)%60==0) { gpuValid=false; GpuSample(); if(gpuValid) r.gpu.push_back(lastGpu); }
        }
        if(++frame<330) return;
        auto& r=results[phase]; double seconds=(now.QuadPart-start.QuadPart)/(double)freq.QuadPart;
        r.cpu=seconds>0?(CpuTime()-cpuStart)*1e-7/seconds*100:0;
        if(phase==0) { phase=1; frame=0; return; }
        std::ofstream f{std::filesystem::path(path)};
        f<<"mode,frames,average_fps,mean_frame_ms,p95_frame_ms,process_cpu_percent_one_core,gpu_peak_engine_percent_mean,local_vram_MiB,collision_triangles,collision_draws,cam_x,cam_y,cam_z,yaw_rad,pitch_rad\n";
        for(int i=0;i<2;i++) {
            auto& a=results[i]; auto sorted=a.ms; std::sort(sorted.begin(),sorted.end());
            double mean=std::accumulate(a.ms.begin(),a.ms.end(),0.)/std::max(1u,a.count);
            f<<(i?"enabled":"disabled")<<","<<a.count<<","<<(mean>0?1000/mean:0)<<","<<mean<<","<<sorted[(sorted.size()-1)*95/100]<<","<<a.cpu<<",";
            if(!a.gpu.empty()) f<<std::accumulate(a.gpu.begin(),a.gpu.end(),0.)/a.gpu.size();
            f<<","<<a.vram/std::max(1u,a.count)<<","<<a.triangles/std::max(1u,a.count)<<","<<a.draws/std::max(1u,a.count);
            for(float x:cam) f<<","<<x; f<<","<<yaw<<","<<pitch<<"\n";
        }
        f.close(); Stop();
    }
};
inline Run& Current() { static Run r; return r; }
}
