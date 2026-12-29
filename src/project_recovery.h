#pragma once
#include <algorithm>

#include <future>
#include <chrono>

namespace recovery_ui {
// Recovery snapshots live outside the game directory and are never applied automatically.
class ProjectRecovery {
    using Clock=std::chrono::steady_clock;
    std::future<std::string> job;
    Clock::time_point next=Clock::now()+std::chrono::seconds(60);
public:
    std::string error;
    std::filesystem::path Directory() const {
        const wchar_t* base=_wgetenv(L"LOCALAPPDATA");
        return (base ? std::filesystem::path(base) : std::filesystem::temp_directory_path()) / L"LeonidaWalker" / L"recovery";
    }
    std::filesystem::path Current() const {
        return Directory() / (L"session-"+std::to_wstring(GetCurrentProcessId())+L".lwproj");
    }
    void Tick(const editor::Project& p) {
        if(job.valid() && job.wait_for(std::chrono::seconds(0))==std::future_status::ready) error=job.get();
        if(Clock::now()<next || job.valid()) return;
        next=Clock::now()+std::chrono::seconds(60);
        if(p.items.empty() && p.collisions.empty() && p.assets.empty() && p.interiors.empty() && p.archetypes.empty() && p.maps.empty()) return;
        editor::Project snapshot;
        snapshot.items=p.items; snapshot.collisions=p.collisions; snapshot.assets=p.assets;
        snapshot.archetypes=p.archetypes; snapshot.interiors=p.interiors;
        snapshot.maps=p.maps;
        auto path=Current();
        job=std::async(std::launch::async,[snapshot=std::move(snapshot),path]() {
            try {
                std::filesystem::create_directories(path.parent_path());
                std::string e; snapshot.Save(path,e); return e;
            } catch(const std::exception& e) { return std::string(e.what()); }
        });
    }
    std::vector<std::filesystem::path> Candidates() const {
        std::vector<std::filesystem::path> out;
        std::error_code ec;
        if(!std::filesystem::exists(Directory(),ec)) return out;
        for(auto& f:std::filesystem::directory_iterator(Directory(),ec))
            if(f.is_regular_file() && f.path().extension()==L".lwproj" && f.path()!=Current()) out.push_back(f.path());
        std::sort(out.begin(),out.end()); return out;
    }
    static bool Backup(const std::filesystem::path& path,std::string& error) {
        std::error_code ec;
        if(!std::filesystem::exists(path,ec)) return !ec;
        auto stamp=std::to_wstring(std::chrono::system_clock::now().time_since_epoch().count());
        auto backup=path.parent_path()/(path.stem().wstring()+L".backup-"+stamp+L".lwproj");
        if(std::filesystem::copy_file(path,backup,std::filesystem::copy_options::none,ec)) return true;
        error="Could not create project backup: "+ec.message(); return false;
    }
};
inline ProjectRecovery& Recovery() { static ProjectRecovery r; return r; }
}
