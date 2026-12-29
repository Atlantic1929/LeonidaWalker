#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include <stdexcept>
namespace editor {
inline bool ImageDataUri(const std::string& s) {return s.rfind("data:image/",0)==0;}
inline std::string ImageUri(const uint8_t* p,size_t n,const std::string& mime) {
    if(!p || !n || n>16ull*1024*1024 || (mime!="image/png" && mime!="image/jpeg"))
        throw std::runtime_error("Unsupported embedded image");
    const char* chars="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string s="data:"+mime+";base64,";
    for(size_t i=0;i<n;i+=3) {
        uint32_t v=(uint32_t)p[i]<<16;
        if(i+1<n) v|=(uint32_t)p[i+1]<<8;
        if(i+2<n) v|=p[i+2];
        s+=chars[(v>>18)&63]; s+=chars[(v>>12)&63];
        s+=i+1<n?chars[(v>>6)&63]:'='; s+=i+2<n?chars[v&63]:'=';
    }
    return s;
}
inline std::vector<uint8_t> DecodeImageUri(const std::string& s) {
    if(!ImageDataUri(s) || s.size()>24ull*1024*1024) return {};
    auto at=s.find(";base64,"); if(at==std::string::npos) return {};
    if(s.substr(0,at)!="data:image/png" && s.substr(0,at)!="data:image/jpeg") return {};
    at+=8; if((s.size()-at)%4) return {};
    std::vector<uint8_t> out; out.reserve((s.size()-at)/4*3);
    auto val=[](char c)->int {
        if(c>='A' && c<='Z') return c-'A';
        if(c>='a' && c<='z') return c-'a'+26;
        if(c>='0' && c<='9') return c-'0'+52;
        if(c=='+') return 62; if(c=='/') return 63; return -1;
    };
    for(size_t i=at;i<s.size();i+=4) {
        int a=val(s[i]),b=val(s[i+1]),c=val(s[i+2]),d=val(s[i+3]);
        bool pc=s[i+2]=='=',pd=s[i+3]=='=';
        if(a<0 || b<0 || (!pc && c<0) || (!pd && d<0) || (pc && !pd) || ((pc || pd) && i+4!=s.size())) return {};
        uint32_t v=(a<<18)|(b<<12)|((pc?0:c)<<6)|(pd?0:d);
        out.push_back((uint8_t)(v>>16)); if(!pc) out.push_back((uint8_t)(v>>8)); if(!pd) out.push_back((uint8_t)v);
    }
    return out;
}
}
