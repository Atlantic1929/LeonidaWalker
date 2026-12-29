#include "editor_project.h"
#include <iostream>
#include <filesystem>
#include <stdexcept>
static void check(bool ok,const char* message) { if(!ok) throw std::runtime_error(message); }
int main() {
    try {
        editor::Project p;
        editor::Item item; item.source=42; item.signature=1234567890u; item.model=3;
        item.path="models/\\\"test"; item.matrix={1,0,0,12,0,1,0,-4,0,0,1,7};
        p.Checkpoint(); p.items.push_back(item);
        p.Undo(); check(p.items.empty(),"undo");
        p.Redo(); check(p.items.size()==1,"redo");
        p.Checkpoint(); p.items[0].hidden=true; p.Undo();
        check(!p.items[0].hidden,"undo visibility");
        auto dir=std::filesystem::temp_directory_path() / ("lw-editor-test-"+std::to_string(GetCurrentProcessId()));
        check(std::filesystem::create_directory(dir),"create test directory");
        auto file=dir/L"test.lwproj"; std::string error;
        check(p.Save(file,error),"save");
        std::ifstream f(file,std::ios::binary); std::string data((std::istreambuf_iterator<char>(f)),{}); f.close();
        auto loaded=editor::Project::Parse(data);
        check(loaded.items.size()==1 && loaded.items[0].path==item.path &&
              loaded.items[0].matrix==item.matrix && loaded.items[0].signature==item.signature,"round trip");
        check(loaded.items[0].model==-1,"runtime model is rebound");
        bool rejected=false;
        try { editor::Project::Parse("{\"version\":1,\"entities\":[{\"source\":-1}]}"); } catch(...) { rejected=true; }
        check(rejected,"invalid input rejected");
        std::filesystem::remove(file); std::filesystem::remove(dir);
        std::cout << "Project tests passed\n"; return 0;
    } catch(const std::exception& e) { std::cerr << e.what() << "\n"; return 1; }
}
