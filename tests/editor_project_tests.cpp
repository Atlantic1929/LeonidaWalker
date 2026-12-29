#include "editor_project.h"
#include "editor_transform.h"
#include "editor_collision_import.h"
#include "native_bounds_header.h"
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
        editor::Matrix identity=editor::Identity(), inv;
        check(editor::Inverse(identity,inv) && inv==identity,"identity inverse");
        auto move=editor::Delta({0,0,0},{1,0,0},3,0);
        auto rotate=editor::Delta({3,0,0},{0,0,1},1.5707963268f,1);
        auto point=identity; point[3]=4;
        auto result=editor::Multiply(rotate,point);
        check(std::abs(result[3]-3)<1e-4f && std::abs(result[7]-1)<1e-4f,"rotation around pivot");
        auto scaled=editor::Multiply(editor::Delta({3,0,0},{1,0,0},2,2),point);
        check(std::abs(scaled[3]-5)<1e-4f,"scale around pivot");
        auto combined=editor::Multiply(move,rotate);
        check(editor::Inverse(combined,inv),"affine inverse");
        auto product=editor::Multiply(combined,inv);
        for(int i=0;i<12;i++) check(std::abs(product[i]-identity[i])<1e-4f,"inverse product");
        check(editor::Snap(2.7f,1)==3,"grid snap");
        editor::Item child=item; child.source=-1; child.parent=0; child.lodChild=true;
        child.interior="room"; child.collision="collision-reference"; p.items.push_back(child);
        check(p.Save(file,error),"hierarchy save");
        std::ifstream hf(file,std::ios::binary); std::string hierarchy((std::istreambuf_iterator<char>(hf)),{}); hf.close();
        auto hp=editor::Project::Parse(hierarchy);
        check(hp.items.size()==2 && hp.items[1].parent==0 && hp.items[1].lodChild &&
              hp.items[1].interior=="room" && hp.items[1].collision=="collision-reference","hierarchy round trip");
        hp.items[0].parent=1; check(hp.Save(file,error),"cycle fixture");
        std::ifstream cf(file,std::ios::binary); std::string cycle((std::istreambuf_iterator<char>(cf)),{}); cf.close();
        bool cycleRejected=false; try { editor::Project::Parse(cycle); } catch(...) { cycleRejected=true; }
        check(cycleRejected,"cycle rejected");
        p.items[0].model=3; p.items[0].source=42;
        check(p.FindSource(42)==0,"source lookup");
        std::vector<uint8_t> header(64); header[0x10]=6;
        editor::Vec low={-2,-3,-4}, high={5,6,7}, gotLow{},gotHigh{};
        memcpy(header.data()+0x20,high.data(),12); memcpy(header.data()+0x30,low.data(),12);
        check(native_collision::Bounds(header,gotLow,gotHigh) && gotLow==low && gotHigh==high,"native bounds header");
        header[0x10]=4; check(native_collision::Bounds(header,gotLow,gotHigh),"plain geometry bounds");
        header[0x10]=2; check(!native_collision::Bounds(header,gotLow,gotHigh),"invalid bounds type");
        auto box=editor::CollisionBox(2,4,6);
        check(box->vertices.size()==8 && box->indices.size()==36,"box geometry");
        check(box->lo[0]==-1 && box->hi[2]==3,"cached bounds");
        check(editor::CollisionRayBox({0,0,10},{0,0,-1},box->lo,box->hi),"ray box hit");
        check(!editor::CollisionRayBox({5,0,10},{0,0,-1},box->lo,box->hi),"ray box miss");
        float t=0; check(editor::CollisionRay({0,0,2},{0,0,-1},{-1,-1,0},{1,-1,0},{0,1,0},t) && std::abs(t-2)<1e-5f,"triangle picking");
        editor::Collision c; c.name="box"; c.geometry=box; c.material=17;
        auto owner=editor::Identity(); owner[3]=10;
        auto world=editor::Identity(); world[3]=12;
        check(editor::CollisionAttach(c,0,owner,world) && c.transform[3]==2,"attach preserves world");
        p.items[0].matrix=owner; p.collisions.push_back(c);
        p.Checkpoint(); p.items[0].matrix[3]=20;
        std::vector<editor::Matrix> owners={p.items[0].matrix};
        check(editor::CollisionWorld(p.collisions[0],owners)[3]==22,"collision follows owner");
        p.Undo(); check(p.items[0].matrix[3]==10 && p.collisions.size()==1,"collision undo");
        p.Redo(); check(p.items[0].matrix[3]==20,"collision redo");
        check(p.Save(file,error),"collision save");
        std::ifstream cf2(file,std::ios::binary); std::string saved((std::istreambuf_iterator<char>(cf2)),{}); cf2.close();
        auto cp=editor::Project::Parse(saved);
        check(cp.collisions.size()==1 && cp.collisions[0].owner==0 && cp.collisions[0].material==17 &&
              cp.collisions[0].geometry->indices==box->indices,"collision round trip");
        auto obj=dir/L"mesh.obj";
        { std::ofstream f(obj); f << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"; }
        check(editor::ReadCollisionObj(obj)->indices.size()==3,"OBJ import");
        { std::ofstream f(obj); f << "v 0 0 0\nf 1 2 3\n"; }
        bool badObj=false; try { editor::ReadCollisionObj(obj); } catch(...) { badObj=true; }
        check(badObj,"invalid OBJ rejected");
        std::filesystem::remove(obj);
        std::filesystem::remove(file); std::filesystem::remove(dir);
        std::cout << "Project tests passed\n"; return 0;
    } catch(const std::exception& e) { std::cerr << e.what() << "\n"; return 1; }
}
