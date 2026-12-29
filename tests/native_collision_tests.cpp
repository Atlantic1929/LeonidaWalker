#include "native_collision_decode.h"
#include "native_collision_view.h"
#include "editor_collision_io.h"
#include <cstring>
#include <iostream>
#include <sstream>
#include <stdexcept>
struct Fixture {
    std::vector<uint8_t> b=std::vector<uint8_t>(4096);
    void Need(size_t p,size_t n) const { if(p>b.size() || n>b.size()-p) throw std::runtime_error("range"); }
    template<class T> T get(size_t p) const { Need(p,sizeof(T)); T x; memcpy(&x,b.data()+p,sizeof x); return x; }
    template<class T> void put(size_t p,T x) { Need(p,sizeof(T)); memcpy(b.data()+p,&x,sizeof x); }
    uint8_t u8(size_t p) const { return get<uint8_t>(p); }
    uint16_t u16(size_t p) const { return get<uint16_t>(p); }
    uint32_t u32(size_t p) const { return get<uint32_t>(p); }
    uint64_t u64(size_t p) const { return get<uint64_t>(p); }
    float f32(size_t p) const { return get<float>(p); }
    size_t deref(size_t p) const { auto a=u64(p); if(!a) return SIZE_MAX; if(a<0x50000000 || a>=0x50000000+b.size()) throw std::runtime_error("pointer"); return size_t(a-0x50000000); }
    void ptr(size_t p,size_t target) { put<uint64_t>(p,0x50000000ull+target); }
};
static void check(bool b,const char* s) { if(!b) throw std::runtime_error(s); }
int main() {
    try {
        const float cam[3]={0,0,0};
        check(native_collision::InView({10,0,0},1,cam,0,0,1),"front visible");
        check(!native_collision::InView({-10,0,0},1,cam,0,0,1),"behind culled");
        check(!native_collision::InView({10,100,0},1,cam,0,0,1),"side culled");
        check(native_collision::InView({-1,0,0},3,cam,0,0,1),"intersecting sphere retained");
        Fixture f;
        f.put<uint8_t>(0x110,6); f.ptr(0x170,0x200); f.ptr(0x178,0x220); f.put<uint16_t>(0x19a,1);
        f.ptr(0x200,0x300);
        for(int i=0;i<4;i++) f.put<float>(0x220+4*(i*4+i),1);
        f.put<float>(0x220+48,10); f.put<float>(0x220+52,20);
        f.put<uint8_t>(0x310,4); f.put<uint32_t>(0x3d0,3); f.put<uint32_t>(0x3d4,1);
        f.ptr(0x3b0,0x500); f.ptr(0x388,0x540); f.ptr(0x3f0,0x580); f.ptr(0x418,0x590);
        f.put<uint8_t>(0x420,1);
        for(int i=0;i<3;i++) f.put<float>(0x390+4*i,1);
        f.put<uint16_t>(0x506,1); f.put<uint16_t>(0x50e,1);
        f.put<uint16_t>(0x544,0); f.put<uint16_t>(0x546,1); f.put<uint16_t>(0x548,2);
        const uint64_t id=0x123456789abc001full; f.put<uint64_t>(0x580,id);
        auto g=native_collision::BoundDecoder<Fixture>(f).Decode(0x100);
        check(g->indices.size()==3 && g->triangleMaterials.at(0)==id,"material");
        check(g->parts.size()==1 && native_collision::PartAt(*g,0)==0,"native polygon part");
        auto extracted=native_collision::ExtractPart(*g,0);
        check(extracted && extracted->indices.size()==3 && extracted->triangleMaterials.at(0)==id,"independent polygon extraction");
        check(!native_collision::ExtractPart(*g,1),"invalid part rejected");
        check(g->vertices[0][0]==10 && g->vertices[0][1]==20,"child transform");
        check(native_collision::MaterialKey(id)==31,"material key");
        f.put<float>(0x220,0); f.put<float>(0x224,1); f.put<float>(0x230,-1); f.put<float>(0x234,0);
        auto rotated=native_collision::BoundDecoder<Fixture>(f).Decode(0x100);
        check(rotated->vertices[1][0]==10 && rotated->vertices[1][1]==21,"child rotation");
        Fixture sphere; sphere.put<uint8_t>(0x110,0); sphere.put<float>(0x114,2);
        sphere.put<float>(0x140,3); sphere.put<uint32_t>(0x14c,31);
        auto round=native_collision::BoundDecoder<Fixture>(sphere).Decode(0x100);
        check(!round->indices.empty() && round->triangleMaterials[0]==31,"primitive surface");
        check(round->parts.size()==1 && round->parts[0].count==round->indices.size(),"primitive remains one bound");
        editor::Collision c; c.name="native"; c.geometry=g;
        std::ostringstream out; editor::WriteCollisions(out,{c},[](const std::string& s){return "\""+s+"\"";});
        auto parsed=json::Parse(out.str()); auto cs=editor::ReadCollisions(parsed,0);
        check(cs.size()==1 && cs[0].geometry->triangleMaterials.at(0)==id,"surface round trip");
        f.put<uint8_t>(0x590,8);
        g=native_collision::BoundDecoder<Fixture>(f).Decode(0x100);
        check(g->triangleMaterials.at(0)==native_collision::UnknownMaterial,"missing material");
        f.put<uint16_t>(0x548,100);
        bool rejected=false; try { native_collision::BoundDecoder<Fixture>(f).Decode(0x100); } catch(...) { rejected=true; }
        check(rejected,"bad vertex rejected");
        f.put<uint16_t>(0x548,2); f.ptr(0x200,0x100);
        rejected=false; try { native_collision::BoundDecoder<Fixture>(f).Decode(0x100); } catch(...) { rejected=true; }
        check(rejected,"cycle rejected");
        std::cout<<"Native collision tests passed\n"; return 0;
    } catch(const std::exception& e) { std::cerr<<e.what()<<"\n"; return 1; }
}
