#define CGLTF_IMPLEMENTATION
#include "../third_party/cgltf/cgltf.h"
#include "model_asset.h"
#include "image_uri.h"
#include "project_resource.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <cctype>

namespace editor {
static void require(bool ok,const char* message) { if(!ok) throw std::runtime_error(message); }
static Vec cross3(Vec a,Vec b) { return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]}; }
static Vec norm(Vec a) {
    float l=std::sqrt(Dot(a,a)); if(l<1e-12f) return {0,0,1};
    for(float& x:a) x/=l; return a;
}
void ValidateAsset(const ModelAsset& a) {
    require(!a.id.empty() && !a.parts.empty(),"Empty model asset");
    size_t vertices=0,indices=0;
    for(const auto& p:a.parts) {
        vertices+=p.vertices.size(); indices+=p.indices.size();
        require(vertices<=2000000 && indices<=6000000 && !p.vertices.empty() && !p.indices.empty() && p.indices.size()%3==0,"Invalid model size");
        for(float n:p.baseColor) require(std::isfinite(n) && n>=0 && n<=1,"Invalid base color");
        require(std::isfinite(p.metallic) && p.metallic>=0 && p.metallic<=1 && std::isfinite(p.roughness) && p.roughness>=0 && p.roughness<=1,"Invalid material");
        require((p.alphaMode=="OPAQUE" || p.alphaMode=="MASK" || p.alphaMode=="BLEND") &&
                std::isfinite(p.alphaCutoff) && p.alphaCutoff>=0 && p.alphaCutoff<=1,"Invalid alpha settings");
        for(auto& v:p.vertices) {
            for(float n:v.position) require(std::isfinite(n) && std::abs(n)<1e8f,"Invalid position");
            for(float n:v.normal) require(std::isfinite(n),"Invalid normal");
            for(float n:v.uv) require(std::isfinite(n),"Invalid UV");
        }
        for(auto i:p.indices) require(i<p.vertices.size(),"Invalid model index");
    }
}
static ModelAsset obj(const std::filesystem::path& path,const std::string& id) {
    std::ifstream f(path); require(!!f,"Cannot open OBJ");
    ModelAsset a{id,path.stem().u8string(),"OBJ Z-up",{}};
    std::vector<Vec> pos,nrm; std::vector<std::array<float,2>> uv;
    std::map<std::string,AssetPart> materialInfo;
    std::map<std::string,size_t> mats; std::string material="default",line;
    auto part=[&]() -> AssetPart& {
        auto it=mats.find(material); if(it!=mats.end()) return a.parts[it->second];
        size_t n=a.parts.size(); mats[material]=n; a.parts.emplace_back(); a.parts.back().material=material; return a.parts.back();
    };
    auto index=[](int n,size_t size)->size_t {
        long long i=n>0 ? (long long)n-1 : (long long)size+n;
        require(n!=0 && i>=0 && (size_t)i<size,"OBJ index out of range"); return (size_t)i;
    };
    while(std::getline(f,line)) {
        std::istringstream in(line); std::string tag; in>>tag;
        if(tag=="v" || tag=="vn") {
            Vec v; require(!!(in>>v[0]>>v[1]>>v[2]),"Invalid OBJ vector");
            (tag=="v"?pos:nrm).push_back(v);
        } else if(tag=="mtllib") {
            std::string name; std::getline(in,name); auto start=name.find_first_not_of(" \t");
            if(start!=std::string::npos) {
                auto rel=std::filesystem::u8path(name.substr(start));
                bool safe=!rel.is_absolute() && !rel.has_root_name();
                for(auto& c:rel) if(c==L"..") safe=false;
                if(safe) {
                    std::ifstream mf(path.parent_path()/rel); std::string row,key,current;
                    while(std::getline(mf,row)) {
                        std::istringstream ms(row); ms>>key;
                        if(key=="newmtl") {std::getline(ms,current); auto n=current.find_first_not_of(" \t"); current=n==std::string::npos?"":current.substr(n); materialInfo[current].material=current;}
                        else if(!current.empty() && key=="Kd") ms>>materialInfo[current].baseColor[0]>>materialInfo[current].baseColor[1]>>materialInfo[current].baseColor[2];
                        else if(!current.empty() && key=="d") ms>>materialInfo[current].baseColor[3];
                        else if(!current.empty() && key=="map_Kd") ms>>materialInfo[current].textureReference;
                        key.clear();
                    }
                }
            }
        } else if(tag=="vt") {
            std::array<float,2> v; require(!!(in>>v[0]>>v[1]),"Invalid OBJ UV"); uv.push_back(v);
        } else if(tag=="usemtl") { std::getline(in,material); auto start=material.find_first_not_of(" \t"); material=start==std::string::npos?"default":material.substr(start); }
        else if(tag=="f") {
            std::vector<AssetVertex> face; std::vector<bool> hasNormal; std::string token;
            while(in>>token) {
                if(token[0]=='#') break;
                int vi=0,ti=0,ni=0; size_t x=token.find('/'),y=x==std::string::npos?x:token.find('/',x+1);
                try {
                    vi=std::stoi(token.substr(0,x));
                    if(x!=std::string::npos && y!=x+1 && x+1<token.size()) ti=std::stoi(token.substr(x+1,y-x-1));
                    if(y!=std::string::npos && y+1<token.size()) ni=std::stoi(token.substr(y+1));
                } catch(...) { throw std::runtime_error("Invalid OBJ face"); }
                AssetVertex v; v.position=pos[index(vi,pos.size())];
                if(ti) { v.uv=uv[index(ti,uv.size())]; v.uv[1]=1-v.uv[1]; }
                if(ni) v.normal=nrm[index(ni,nrm.size())];
                face.push_back(v); hasNormal.push_back(ni!=0);
            }
            require(face.size()>=3 && face.size()<65536,"Invalid OBJ face");
            auto& p=part();
            for(size_t i=1;i+1<face.size();++i) {
                Vec b{},c{}; for(int j=0;j<3;++j) { b[j]=face[i].position[j]-face[0].position[j]; c[j]=face[i+1].position[j]-face[0].position[j]; }
                Vec n=norm(cross3(b,c));
                for(size_t k:{size_t(0),i,i+1}) {
                    auto v=face[k]; if(!hasNormal[k]) v.normal=n;
                    p.indices.push_back((uint32_t)p.vertices.size()); p.vertices.push_back(v);
                }
                require(p.vertices.size()<=2000000,"OBJ too large");
            }
        }
        require(pos.size()+nrm.size()+uv.size()<=6000000,"OBJ too large");
    }
    for(auto& p:a.parts) {
        auto it=materialInfo.find(p.material);
        if(it!=materialInfo.end()) {p.baseColor=it->second.baseColor; p.textureReference=it->second.textureReference;}
    }
    ValidateAsset(a); return a;
}
static Vec yup(Vec v) { return {v[0],-v[2],v[1]}; }
static ModelAsset gltf(const std::filesystem::path& path,const std::string& id) {
    cgltf_options options{}; cgltf_data* raw=nullptr;
    require(cgltf_parse_file(&options,path.u8string().c_str(),&raw)==cgltf_result_success,"Cannot parse glTF");
    std::unique_ptr<cgltf_data,decltype(&cgltf_free)> data(raw,cgltf_free);
    for(size_t i=0;i<raw->buffers_count;++i) {
        auto& b=raw->buffers[i]; require(b.size<=256ull*1024*1024,"glTF buffer too large");
        if(b.uri && strncmp(b.uri,"data:",5)!=0) {
            auto rel=std::filesystem::u8path(b.uri);
            require(!rel.is_absolute() && !rel.has_root_name(),"External buffer must be relative");
            for(auto& c:rel) require(c!=L"..","External buffer outside asset directory");
        }
    }
    auto filename=path.u8string();
    require(cgltf_load_buffers(&options,raw,filename.c_str())==cgltf_result_success && cgltf_validate(raw)==cgltf_result_success,"Invalid glTF buffers");
    ModelAsset a{id,path.stem().u8string(),"glTF Y-up",{}};
    auto imageUri=[&](const cgltf_texture_view& t)->std::string {
        if(!t.texture || !t.texture->image) return {};
        auto* image=t.texture->image;
        if(image->uri) return image->uri;
        if(image->buffer_view && image->mime_type) {
            auto* bytes=cgltf_buffer_view_data(image->buffer_view);
            return ImageUri(bytes,image->buffer_view->size,image->mime_type);
        }
        throw std::runtime_error("Unsupported glTF image");
    };
    for(size_t ni=0;ni<raw->nodes_count;++ni) {
        auto& node=raw->nodes[ni]; if(!node.mesh) continue;
        require(!node.skin && !node.weights_count,"Skinned or morphed assets are unsupported");
        float m[16]; cgltf_node_transform_world(&node,m);
        // Inverse transpose of the world 3x3 for normals.
        Vec x={m[0],m[1],m[2]},y={m[4],m[5],m[6]},z={m[8],m[9],m[10]};
        Vec nx=cross3(y,z),ny=cross3(z,x),nz=cross3(x,y);
        float det=Dot(x,nx); require(std::abs(det)>1e-12f,"Singular glTF transform");
        for(size_t pi=0;pi<node.mesh->primitives_count;++pi) {
            auto& prim=node.mesh->primitives[pi];
            require(prim.type==cgltf_primitive_type_triangles && !prim.targets_count && !prim.has_draco_mesh_compression,"Only uncompressed triangle primitives are supported");
            const cgltf_accessor *pos=nullptr,*normal=nullptr,*uv=nullptr;
            for(size_t j=0;j<prim.attributes_count;++j) {
                auto& attr=prim.attributes[j];
                if(attr.type==cgltf_attribute_type_position) pos=attr.data;
                if(attr.type==cgltf_attribute_type_normal) normal=attr.data;
                if(attr.type==cgltf_attribute_type_texcoord && attr.index==0) uv=attr.data;
            }
            require(pos && pos->count<=2000000,"Invalid glTF positions");
            AssetPart p; p.material=prim.material && prim.material->name?prim.material->name:"default";
            if(prim.material) {
                p.normalTexture=imageUri(prim.material->normal_texture);
                p.alphaMode=prim.material->alpha_mode==cgltf_alpha_mode_mask?"MASK":
                    prim.material->alpha_mode==cgltf_alpha_mode_blend?"BLEND":"OPAQUE";
                p.alphaCutoff=prim.material->alpha_cutoff;
            }
            if(prim.material && prim.material->has_pbr_metallic_roughness) {
                auto& mtl=prim.material->pbr_metallic_roughness;
                for(int k=0;k<4;++k) p.baseColor[k]=mtl.base_color_factor[k];
                p.metallic=mtl.metallic_factor; p.roughness=mtl.roughness_factor;
                p.textureReference=imageUri(mtl.base_color_texture);
                p.roughnessTexture=imageUri(mtl.metallic_roughness_texture);
                p.metallicTexture=p.roughnessTexture;
            }
            for(size_t j=0;j<pos->count;++j) {
                float v[3]; require(cgltf_accessor_read_float(pos,j,v,3),"Invalid glTF position");
                AssetVertex out; out.position=yup({m[0]*v[0]+m[4]*v[1]+m[8]*v[2]+m[12],m[1]*v[0]+m[5]*v[1]+m[9]*v[2]+m[13],m[2]*v[0]+m[6]*v[1]+m[10]*v[2]+m[14]});
                if(normal) {
                    require(cgltf_accessor_read_float(normal,j,v,3),"Invalid glTF normal");
                    Vec n{}; for(int k=0;k<3;++k) n[k]=(nx[k]*v[0]+ny[k]*v[1]+nz[k]*v[2])/det;
                    out.normal=norm(yup(n));
                }
                if(uv) require(cgltf_accessor_read_float(uv,j,out.uv.data(),2),"Invalid glTF UV");
                p.vertices.push_back(out);
            }
            size_t count=prim.indices?prim.indices->count:pos->count;
            require(count<=6000000 && count%3==0,"Invalid glTF indices");
            for(size_t j=0;j<count;++j) { auto n=prim.indices?cgltf_accessor_read_index(prim.indices,j):j; require(n<pos->count,"Invalid glTF index"); p.indices.push_back((uint32_t)n); }
            if(det<0) for(size_t j=0;j<count;j+=3) std::swap(p.indices[j+1],p.indices[j+2]);
            if(!normal) {
                for(size_t j=0;j<count;j+=3) {
                    auto& a0=p.vertices[p.indices[j]]; auto& b=p.vertices[p.indices[j+1]]; auto& c=p.vertices[p.indices[j+2]];
                    Vec u{},v{}; for(int k=0;k<3;++k) {u[k]=b.position[k]-a0.position[k]; v[k]=c.position[k]-a0.position[k];}
                    Vec n=cross3(u,v); for(auto idx:{p.indices[j],p.indices[j+1],p.indices[j+2]}) for(int k=0;k<3;++k) p.vertices[idx].normal[k]+=n[k];
                }
                for(auto& v:p.vertices) v.normal=norm(v.normal);
            }
            a.parts.push_back(std::move(p));
        }
    }

    ValidateAsset(a); return a;
}
ModelAsset ImportModel(const std::filesystem::path& path,const std::string& id) {
    require(std::filesystem::file_size(path)<=256ull*1024*1024,"Model file too large");
    auto ext=path.extension().string(); for(auto& c:ext) c=(char)std::tolower((unsigned char)c);
    if(ext==".lwresource") return ReadProjectResource(path,id);
    ModelAsset a;
    if(ext==".obj") a=obj(path,id);
    else if(ext==".gltf" || ext==".glb") a=gltf(path,id);
    else throw std::runtime_error("Unsupported model format");
    auto base=std::filesystem::absolute(path).parent_path();
    for(auto& p:a.parts) for(auto* ref:{&p.textureReference,&p.normalTexture,&p.roughnessTexture,&p.metallicTexture}) {
        if(ref->empty() || ImageDataUri(*ref)) continue;
        require(ref->find("://")==std::string::npos,"Remote textures are unsupported");
        auto rel=std::filesystem::u8path(*ref);
        require(!rel.is_absolute() && !rel.has_root_name(),"Texture must be relative to the model");
        for(auto& c:rel) require(c!=L"..","Texture outside model directory");
        *ref=(base/rel).lexically_normal().u8string();
    }
    return a;
}

static void ExportModelGltf(const ModelAsset& a,const std::filesystem::path& path,bool binary) {
    ValidateAsset(a);
    std::vector<unsigned char> bin;
    std::ostringstream views,access,meshes,materials,nodes,images,textures;
    std::map<std::string,size_t> textureIds;
    auto textureId=[&](const std::string& uri) {
        auto it=textureIds.find(uri); if(it!=textureIds.end()) return it->second;
        size_t id=textureIds.size(); textureIds.emplace(uri,id);
        if(id) { images<<','; textures<<','; }
        std::string exported=uri;
        if(!ImageDataUri(uri)) {
            auto file=std::filesystem::u8path(uri);
            if(file.is_absolute()) {
                auto ext=file.extension().string(); for(auto& c:ext) c=(char)std::tolower((unsigned char)c);
                const char* mime=ext==".png"?"image/png":(ext==".jpg" || ext==".jpeg")?"image/jpeg":nullptr;
                require(mime!=nullptr,"Only PNG and JPEG textures can be embedded");
                std::ifstream input(file,std::ios::binary); require(!!input,"Cannot read texture for glTF export");
                auto size=std::filesystem::file_size(file); require(size && size<=16ull*1024*1024,"Texture too large");
                std::vector<uint8_t> bytes((size_t)size);
                require(!!input.read((char*)bytes.data(),bytes.size()),"Cannot read texture");
                exported=ImageUri(bytes.data(),bytes.size(),mime);
            }
        }
        images<<"{\"uri\":"<<json::Quote(exported)<<"}";
        textures<<"{\"source\":"<<id<<"}"; return id;
    };
    views<<"["; access<<"["; meshes<<"[{\"primitives\":["; materials<<"["; nodes<<"[{\"mesh\":0}]";
    auto align=[&](){while(bin.size()%4) bin.push_back(0);};
    auto append=[&](const void* data,size_t size){auto p=(const unsigned char*)data; bin.insert(bin.end(),p,p+size);};
    size_t vi=0,ai=0;
    auto view=[&](size_t start,size_t size) {
        if(vi) views<<',';
        views<<"{\"buffer\":0,\"byteOffset\":"<<start<<",\"byteLength\":"<<size<<"}";
        return vi++;
    };
    auto accessor=[&](size_t v,size_t count,int component,const char* type,const std::string& extra) {
        if(ai) access<<',';
        access<<"{\"bufferView\":"<<v<<",\"componentType\":"<<component<<",\"count\":"<<count<<",\"type\":\""<<type<<"\""<<extra<<"}";
        return ai++;
    };
    for(size_t i=0;i<a.parts.size();++i) {
        const auto& p=a.parts[i]; if(i) {meshes<<','; materials<<',';}
        align(); size_t start=bin.size();
        Vec lo={1e30f,1e30f,1e30f},hi={-1e30f,-1e30f,-1e30f};
        for(float n:p.baseColor) require(std::isfinite(n) && n>=0 && n<=1,"Invalid base color");
        require(std::isfinite(p.metallic) && p.metallic>=0 && p.metallic<=1 && std::isfinite(p.roughness) && p.roughness>=0 && p.roughness<=1,"Invalid material");
        for(auto& v:p.vertices) {
            Vec q={v.position[0],v.position[2],-v.position[1]};
            append(q.data(),12);
            for(int k=0;k<3;++k) {lo[k]=std::min(lo[k],q[k]); hi[k]=std::max(hi[k],q[k]);}
        }
        std::ostringstream bounds; bounds<<std::setprecision(9)<<",\"min\":["<<lo[0]<<','<<lo[1]<<','<<lo[2]<<"],\"max\":["<<hi[0]<<','<<hi[1]<<','<<hi[2]<<']';
        auto pos=accessor(view(start,bin.size()-start),p.vertices.size(),5126,"VEC3",bounds.str());
        align(); start=bin.size();
        for(float n:p.baseColor) require(std::isfinite(n) && n>=0 && n<=1,"Invalid base color");
        require(std::isfinite(p.metallic) && p.metallic>=0 && p.metallic<=1 && std::isfinite(p.roughness) && p.roughness>=0 && p.roughness<=1,"Invalid material");
        for(auto& v:p.vertices) {Vec q={v.normal[0],v.normal[2],-v.normal[1]}; append(q.data(),12);}
        auto normal=accessor(view(start,bin.size()-start),p.vertices.size(),5126,"VEC3","");
        align(); start=bin.size(); for(auto& v:p.vertices) append(v.uv.data(),8);
        auto uv=accessor(view(start,bin.size()-start),p.vertices.size(),5126,"VEC2","");
        align(); start=bin.size(); append(p.indices.data(),p.indices.size()*4);
        auto idx=accessor(view(start,bin.size()-start),p.indices.size(),5125,"SCALAR","");
        meshes<<"{\"attributes\":{\"POSITION\":"<<pos<<",\"NORMAL\":"<<normal<<",\"TEXCOORD_0\":"<<uv<<"},\"indices\":"<<idx<<",\"material\":"<<i<<"}";
        materials<<std::setprecision(9)<<"{\"name\":"<<json::Quote(p.material)<<",\"pbrMetallicRoughness\":{\"baseColorFactor\":["
                 <<p.baseColor[0]<<','<<p.baseColor[1]<<','<<p.baseColor[2]<<','<<p.baseColor[3]
                 <<"],\"metallicFactor\":"<<p.metallic<<",\"roughnessFactor\":"<<p.roughness;
        if(!p.textureReference.empty()) materials<<",\"baseColorTexture\":{\"index\":"<<textureId(p.textureReference)<<"}";
        if(!p.roughnessTexture.empty() && p.roughnessTexture==p.metallicTexture)
            materials<<",\"metallicRoughnessTexture\":{\"index\":"<<textureId(p.roughnessTexture)<<"}";
        materials<<"},\"alphaMode\":"<<json::Quote(p.alphaMode)<<",\"alphaCutoff\":"<<p.alphaCutoff;
        if(!p.normalTexture.empty()) materials<<",\"normalTexture\":{\"index\":"<<textureId(p.normalTexture)<<"}";
        materials<<",\"extras\":{\"lwRoughnessTexture\":"<<json::Quote(p.roughnessTexture)
                 <<",\"lwMetallicTexture\":"<<json::Quote(p.metallicTexture)<<"}}";
    }
    views<<']'; access<<']'; meshes<<"]}]"; materials<<']'; align();
    std::ostringstream js;
    js<<"{\"asset\":{\"version\":\"2.0\",\"generator\":\"LeonidaWalker suvyy\"},\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\"nodes\":"<<nodes.str()
      <<",\"meshes\":"<<meshes.str()<<",\"materials\":"<<materials.str()<<",\"bufferViews\":"<<views.str()<<",\"accessors\":"<<access.str();
    if(!textureIds.empty()) js<<",\"images\":["<<images.str()<<"],\"textures\":["<<textures.str()<<']';
    js<<",\"buffers\":[{\"byteLength\":"<<bin.size()<<"}]}";
    std::string json=js.str(); while(json.size()%4) json+=' ';
    require(json.size()+bin.size()+28<UINT32_MAX,"GLB too large");
    if(!binary) {
        auto buffer=path; buffer.replace_extension(L".bin");
        require(path.extension()==L".gltf" && !std::filesystem::exists(path) && !std::filesystem::exists(buffer),"Choose new glTF and buffer files");
        auto close=json.rfind("}]}"); require(close!=std::string::npos,"Invalid glTF output");
        json.insert(close,",\"uri\":"+json::Quote(buffer.filename().u8string()));
        std::ofstream b(buffer,std::ios::binary); b.write((const char*)bin.data(),bin.size()); b.close(); require(!!b,"Cannot write glTF buffer");
        std::ofstream j(path,std::ios::binary); j.write(json.data(),json.size()); j.close(); require(!!j,"Cannot write glTF");
        return;
    }
    require(path.extension()==L".glb" && !std::filesystem::exists(path),"Choose a new GLB file");
    std::ofstream f(path,std::ios::binary|std::ios::trunc); require(!!f,"Cannot create GLB");
    auto u32=[&](uint32_t n){f.write((const char*)&n,4);};
    u32(0x46546c67); u32(2); u32((uint32_t)(28+json.size()+bin.size()));
    u32((uint32_t)json.size()); u32(0x4e4f534a); f.write(json.data(),json.size());
    u32((uint32_t)bin.size()); u32(0x004e4942); f.write((const char*)bin.data(),bin.size());
    f.close(); require(!!f,"Cannot write GLB");
}

void ExportGlb(const ModelAsset& a,const std::filesystem::path& p) { ExportModelGltf(a,p,true); }
void ExportGltf(const ModelAsset& a,const std::filesystem::path& p) { ExportModelGltf(a,p,false); }
void ExportObj(const ModelAsset& a,const std::filesystem::path& path) {
    ValidateAsset(a);
    auto mtl=path; mtl.replace_extension(L".mtl");
    require(path.extension()==L".obj" && !std::filesystem::exists(path) && !std::filesystem::exists(mtl),"Choose new OBJ and MTL files");
    std::ofstream f(path),m(mtl); require(!!f && !!m,"Cannot create OBJ or MTL");
    f<<std::setprecision(9)<<"mtllib "<<mtl.filename().u8string()<<'\n'; m<<std::setprecision(9);
    size_t offset=1;
    for(size_t n=0;n<a.parts.size();++n) {
        auto& p=a.parts[n]; std::string material="material_"+std::to_string(n);
        m<<"newmtl "<<material<<"\nKd "<<p.baseColor[0]<<' '<<p.baseColor[1]<<' '<<p.baseColor[2]<<"\nd "<<p.baseColor[3]<<"\n\n";
        f<<"usemtl "<<material<<'\n';
        for(auto& v:p.vertices) f<<"v "<<v.position[0]<<' '<<v.position[1]<<' '<<v.position[2]<<'\n';
        for(auto& v:p.vertices) f<<"vt "<<v.uv[0]<<' '<<1-v.uv[1]<<'\n';
        for(auto& v:p.vertices) f<<"vn "<<v.normal[0]<<' '<<v.normal[1]<<' '<<v.normal[2]<<'\n';
        for(size_t j=0;j<p.indices.size();j+=3) {
            f<<"f"; for(int k=0;k<3;++k) {size_t i=offset+p.indices[j+k]; f<<' '<<i<<'/'<<i<<'/'<<i;} f<<'\n';
        }
        offset+=p.vertices.size();
    }
    f.close(); m.close(); require(!!f && !!m,"Cannot write OBJ or MTL");
}}
