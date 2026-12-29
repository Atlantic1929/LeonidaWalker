#include "resource_graph.h"
#include "resource_validation.h"
#include "resource_description.h"
#include "image_uri.h"
#include "editor_project.h"
#include "project_inspection.h"
#include "project_resource.h"
#include "editor_transform.h"
#include "editor_collision_import.h"
#include "native_bounds_header.h"
#include <iostream>
#include <filesystem>
#include <stdexcept>
#include <chrono>
static void check(bool ok,const char* message) { if(!ok) throw std::runtime_error(message); }
int main() {
    try {
        {
            editor::Project fixture;
            editor::Item root; root.path="models/root"; root.model=0; root.matrix=editor::Identity();
            editor::Item child=root; child.path="models/child"; child.parent=0; child.interior="rooms/a"; child.collision="bounds/a";
            fixture.items={root,child};
            editor::Collision attached; attached.owner=1; attached.geometry=editor::CollisionBox(1,1,1);
            editor::Collision free; free.geometry=attached.geometry;
            fixture.collisions={attached,free};
            editor::ProjectTree tree(fixture);
            check(tree.roots.size()==1 && tree.children[0]==std::vector<int>{1},"project tree hierarchy");
            check(tree.ownedCollisions[1]==std::vector<int>{0} && tree.freeCollisions==std::vector<int>{1},"project tree collisions");
            check(tree.models.size()==2 && tree.interiorRefs.count("rooms/a") && tree.collisionRefs.count("bounds/a"),"project tree dependencies");
            check(editor::ValidateProject(fixture).empty(),"valid project inspection");
            fixture.items[0].parent=1; fixture.collisions[0].owner=99;
            check(editor::ValidateProject(fixture).size()==2,"cycle and invalid owner reported");
            fixture.items[0].matrix.fill(0);
            check(editor::ValidateProject(fixture).size()==3,"singular transform reported");
        }
        editor::Project p;
        {
            editor::Project history;
            auto revision=history.revision;
            history.Checkpoint();
            check(history.revision!=revision,"checkpoint invalidates explorer cache");
            history.items.emplace_back(); revision=history.revision;
            history.Undo(); check(history.revision!=revision && history.items.empty(),"undo invalidates explorer cache");
            revision=history.revision; history.Redo();
            check(history.revision!=revision && history.items.size()==1,"redo invalidates explorer cache");
            revision=history.revision; history.Touch();
            check(history.revision!=revision,"direct edits invalidate explorer cache");
        }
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
        auto assetObj=dir/L"asset.obj";
        { std::ofstream f(assetObj); f << "v 0 0 0\nv 1 0 0\nv 0 0 2\nvt 0 0\nvt 1 0\nvt 0 1\nusemtl brick\nf 1/1 2/2 3/3\n"; }
        auto asset=editor::ImportModel(assetObj,"fixture");
        check(asset.parts.size()==1 && asset.parts[0].material=="brick" && asset.parts[0].vertices[2].position[2]==2,"OBJ asset import");
        auto gltf=dir/L"external.gltf"; editor::ExportGltf(asset,gltf);
        auto external=editor::ImportModel(gltf,"external");
        check(external.parts[0].vertices[2].position==asset.parts[0].vertices[2].position,"glTF external round trip");
        auto outObj=dir/L"export.obj"; editor::ExportObj(asset,outObj);
        check(editor::ImportModel(outObj,"obj").parts[0].indices.size()==3,"OBJ export round trip");
        std::filesystem::remove(gltf); std::filesystem::remove(dir/L"external.bin");
        std::filesystem::remove(outObj); std::filesystem::remove(dir/L"export.mtl");
        auto glb=dir/L"asset.glb"; editor::ExportGlb(asset,glb);
        auto round=editor::ImportModel(glb,"round");
        check(round.parts.size()==1 && round.parts[0].material=="brick" && round.parts[0].vertices[2].position==asset.parts[0].vertices[2].position &&
              round.parts[0].vertices[2].uv==asset.parts[0].vertices[2].uv,"GLB coordinate and material round trip");
        p.Checkpoint(); p.assets.push_back(std::make_shared<editor::ModelAsset>(asset));
        check(p.Save(file,error),"asset save");
        std::ifstream af(file,std::ios::binary); std::string assetText((std::istreambuf_iterator<char>(af)),{}); af.close();
        auto ap=editor::Project::Parse(assetText);
        check(ap.assets.size()==1 && ap.assets[0]->parts[0].indices==asset.parts[0].indices,"asset project round trip");
        p.Undo(); check(p.assets.empty(),"asset undo"); p.Redo(); check(p.assets.size()==1,"asset redo");
        auto resource=dir/L"asset.lwresource"; editor::WriteProjectResource(asset,resource);
        auto restored=editor::ReadProjectResource(resource,"restored");
        check(restored.id=="restored" && restored.parts[0].vertices.size()==3,"resource round trip");
        check(editor::ResourceValidation::ValidateEditorResource(resource).find("PASS")!=std::string::npos,"resource layout validation");
        {std::ofstream corrupt(resource,std::ios::binary|std::ios::app); corrupt.put('x');}
        check(editor::ResourceValidation::ValidateEditorResource(resource).find("ERROR")!=std::string::npos,"resource trailing data rejected");
        std::filesystem::remove(resource);
        editor::Archetype archetype; archetype.id="arch"; archetype.name="House"; archetype.model="project://fixture";
        editor::Interior interior; interior.id="inside"; interior.name="Room set";
        editor::Room room; room.id="r1"; room.name="Room 1"; interior.rooms.push_back(room);
        interior.rooms[0].lightColor={.25f,.5f,1.f};
        interior.rooms[0].lightIntensity=2;
        interior.rooms[0].lightRadius=8;
        room.id="r2"; room.name="Room 2"; room.local[3]=4; interior.rooms.push_back(room);
        editor::Portal portal; portal.id="p1"; portal.front="r1"; portal.back="r2"; interior.portals.push_back(portal);
        interior.sets.push_back("lights");
        check(editor::ValidInterior(interior),"valid interior");
        auto bad=interior; bad.portals[0].back="missing"; check(!editor::ValidInterior(bad),"invalid portal");
        p.Checkpoint(); p.archetypes.push_back(archetype); p.interiors.push_back(interior);
        check(p.Save(file,error),"interior save");
        std::ifstream mf(file,std::ios::binary); std::string mtext((std::istreambuf_iterator<char>(mf)),{}); mf.close();
        auto mp=editor::Project::Parse(mtext);
        check(mp.archetypes.size()==1 && mp.interiors[0].portals[0].back=="r2" &&
              editor::RoomWorld(mp.interiors[0],mp.interiors[0].rooms[1])[3]==4,"interior round trip");
        check(mp.interiors[0].rooms[0].lightColor[0]==.25f &&
              mp.interiors[0].rooms[0].lightIntensity==2 &&
              mp.interiors[0].rooms[0].lightRadius==8,"room light round trip");
        {
            editor::Project validation;
            validation.interiors.push_back(interior);
            editor::Item q; q.path="external"; q.model=0; q.matrix=editor::Identity();
            q.interior=interior.id; q.room="r1"; q.matrix[3]=20;
            validation.items={q,q};
            editor::ResourceValidation report(validation);
            check(report.Report().find("duplicate-placement")!=std::string::npos &&
                  report.Report().find("entity-containment")!=std::string::npos,"resource validation findings");
        }
        {
            auto material=asset;
            auto& part=material.parts[0]; part.alphaMode="MASK"; part.alphaCutoff=.35f;
            part.normalTexture="normal.png"; part.textureReference="diffuse.png";
            std::ostringstream out; editor::WriteAsset(out,material);
            auto read=editor::ReadAsset(json::Parser(out.str()).Parse());
            check(read.parts[0].alphaMode=="MASK" && read.parts[0].normalTexture=="normal.png" &&
                  std::abs(read.parts[0].alphaCutoff-.35f)<1e-5f,"material project round trip");
            editor::ExportGlb(material,dir/L"material.glb");
            auto gl=editor::ImportModel(dir/L"material.glb","material");
            auto expected=std::filesystem::absolute(dir/L"normal.png").lexically_normal().u8string();
            check(gl.parts[0].alphaMode=="MASK" && gl.parts[0].normalTexture==expected &&
                  gl.parts[0].textureReference==std::filesystem::absolute(dir/L"diffuse.png").lexically_normal().u8string(),"glTF material round trip");
            const uint8_t sample[]={0,1,2,253,254,255};
            auto uri=editor::ImageUri(sample,sizeof sample,"image/png");
            auto decoded=editor::DecodeImageUri(uri);
            check(decoded==std::vector<uint8_t>(sample,sample+sizeof sample) &&
                  editor::DecodeImageUri("data:image/png;base64,!!!!").empty(),"image URI codec");
            material.parts[0].textureReference=uri;
            editor::ExportGlb(material,dir/L"embedded.glb");
            auto embedded=editor::ImportModel(dir/L"embedded.glb","embedded");
            check(embedded.parts[0].textureReference==uri,"embedded image round trip");
            std::filesystem::remove(dir/L"embedded.glb");
            // An original glTF fixture with image bytes inside a buffer view.
            std::vector<uint8_t> buffer(44,0);
            float xyz[]={0,0,0, 1,0,0, 0,1,0}; uint16_t ix[]={0,1,2};
            memcpy(buffer.data(),xyz,sizeof xyz); memcpy(buffer.data()+36,ix,sizeof ix);
            buffer.insert(buffer.end(),sample,sample+sizeof sample);
            auto encoded=editor::ImageUri(buffer.data(),buffer.size(),"image/png");
            encoded.replace(0,14,"data:application/octet-stream");
            std::ofstream fixture(dir/L"buffer-image.gltf",std::ios::binary);
            fixture << R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":50,"uri":")" << encoded
                << R"("}],"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6},{"buffer":0,"byteOffset":44,"byteLength":6}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},{"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}],"images":[{"bufferView":2,"mimeType":"image/png"}],"textures":[{"source":0}],"materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}],"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]}],"nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0})";
            fixture.close();
            auto fromView=editor::ImportModel(dir/L"buffer-image.gltf","view");
            check(fromView.parts[0].textureReference==uri,"buffer view image import");
            std::filesystem::remove(dir/L"buffer-image.gltf");

            std::filesystem::remove(dir/L"material.glb");
        }
        {
            auto start=std::chrono::steady_clock::now();
            editor::Project large;
            large.assets.push_back(std::make_shared<editor::ModelAsset>(asset));
            large.interiors.push_back(interior);
            for(int i=0;i<5000;++i) {
                editor::Item e; e.path="project://fixture"; e.model=0; e.matrix=editor::Identity();
                e.matrix[3]=float(i); e.interior="inside"; e.room=i%2?"r1":"r2"; e.entitySet="lights";
                large.items.push_back(e);
            }
            check(editor::ValidateProject(large).empty(),"large interior validation");
            editor::Collision missing; missing.geometry=box; missing.interior="inside"; missing.room="missing";
            large.collisions.push_back(missing);
            check(!editor::ValidateProject(large).empty(),"missing collision room rejected");
            large.collisions.clear();
            large.Checkpoint(); large.items[0].matrix[3]=42; large.Undo();
            check(large.items[0].matrix[3]==0,"large interior undo");
            large.Redo(); check(large.items[0].matrix[3]==42,"large interior redo");
            check(large.Save(file,error),"large interior save");
            std::ifstream input(file,std::ios::binary); std::string data((std::istreambuf_iterator<char>(input)),{}); input.close();
            check(editor::Project::Parse(data).items.size()==5000,"large interior reopen");
            std::cout<<"5000-entity project round trip: "<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<" ms\n";
        }
        {
            editor::Project p;
            p.assets.push_back(std::make_shared<editor::ModelAsset>(asset));
            editor::Item e; e.model=0; e.path="project://"+asset.id; e.matrix=editor::Identity();
            p.items.push_back(e);
            editor::MapCollection m; m.id="map1"; m.name="Test map"; m.entities={0}; m.streamingDistance=250;
            p.maps.push_back(m);
            editor::ResourceGraph g(p);
            auto hits=g.Search("TEST MAP",(int)editor::ResourceKind::Map);
            check(hits.size()==1 && g.nodes[hits[0]].dependencies.size()==1,"map resource graph");
            check(editor::ResourceNameHash("ADDER")==editor::ResourceNameHash("adder"),"case insensitive resource hash");
            auto desc=editor::DescribeResource(p,g,hits[0]);
            desc.insert(desc.size()-1,",\"futureField\":{\"value\":42}");
            auto parsed=editor::ReadResourceDescription(desc);
            std::ostringstream preserved; editor::WriteJsonValue(preserved,parsed);
            check(preserved.str().find("futureField")!=std::string::npos,"unknown description fields preserved");
            editor::ResourceValidation valid(p);
            check(valid.Report().find("No issues found")!=std::string::npos,"resource validation clean");
            p.Checkpoint(); p.maps[0].entities.push_back(0);
            editor::ResourceValidation invalid(p);
            check(invalid.Report().find("map-reference")!=std::string::npos,"duplicate map membership detected");
            p.Undo(); check(p.maps[0].entities.size()==1,"map undo");
            p.Redo(); check(p.maps[0].entities.size()==2,"map redo"); p.Undo();
            check(p.Save(file,error),"map save");
            std::ifstream input(file,std::ios::binary); std::string data((std::istreambuf_iterator<char>(input)),{}); input.close();
            auto reopened=editor::Project::Parse(data);
            check(reopened.maps.size()==1 && reopened.maps[0].streamingDistance==250 &&
                  reopened.maps[0].entities[0]==0,"map v3 round trip");
        }
        std::filesystem::remove(assetObj); std::filesystem::remove(glb);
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
