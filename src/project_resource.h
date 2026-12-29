#pragma once
#include "model_asset.h"
#include <cstring>
namespace editor {
// Editor-owned resource container. It has no game archive format compatibility.
inline uint32_t ResourceCrc(const std::string& data) {
    uint32_t c=~0u;
    for(unsigned char b:data) { c^=b; for(int j=0;j<8;++j) c=(c>>1)^(0xedb88320u & (0u-(c&1u))); }
    return ~c;
}
inline void WriteProjectResource(const ModelAsset& a,const std::filesystem::path& path) {
    ValidateAsset(a);
    if(path.extension()!=L".lwresource" || std::filesystem::exists(path)) throw std::runtime_error("Choose a new .lwresource file");
    std::ostringstream stream; stream<<std::setprecision(9); WriteAsset(stream,a); auto data=stream.str();
    if(data.size()>256ull*1024*1024) throw std::runtime_error("Resource too large");
    std::ofstream f(path,std::ios::binary); if(!f) throw std::runtime_error("Cannot create resource");
    auto put=[&](uint32_t n){for(int i=0;i<4;++i) f.put((char)(n>>(8*i)));};
    f.write("LWRS",4); put(1); put(1); put((uint32_t)data.size()); put(ResourceCrc(data)); f.write(data.data(),data.size());
    f.close(); if(!f) throw std::runtime_error("Cannot write resource");
}
inline ModelAsset ReadProjectResource(const std::filesystem::path& path,const std::string& id) {
    std::ifstream f(path,std::ios::binary); char magic[4]; if(!f.read(magic,4) || memcmp(magic,"LWRS",4)) throw std::runtime_error("Invalid resource magic");
    auto get=[&](){uint32_t n=0; for(int i=0;i<4;++i) {int b=f.get(); if(b<0) throw std::runtime_error("Truncated resource"); n|=(uint32_t)b<<(8*i);} return n;};
    if(get()!=1 || get()!=1) throw std::runtime_error("Unsupported resource version or type");
    auto length=get(),crc=get(); if(length>256u*1024*1024) throw std::runtime_error("Resource too large");
    std::string data(length,'\0'); if(!f.read(data.data(),length) || f.peek()!=EOF || ResourceCrc(data)!=crc) throw std::runtime_error("Invalid resource checksum or length");
    auto a=ReadAsset(json::Parse(data)); a.id=id; return a;
}
}
