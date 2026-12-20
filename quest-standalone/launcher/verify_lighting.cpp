#include "fast/extension/pica_aot_shader_pack.h"
#include "fast/extension/pica_nri_shader_contract.h"
#include <fstream>
#include <iostream>
#include <cassert>
#include "capture.h"
using namespace Fast::Extension;
std::string read(const std::string& path) {
 std::ifstream f(path,std::ios::binary); assert(f);
 return {std::istreambuf_iterator<char>(f),{}};
}
int main(){
 std::ifstream rows("rows.txt");
 std::map<std::pair<int,uint64_t>,PicaAotShaderBinary> distinct;
 std::vector<std::pair<int,PicaAotShaderSourceIdentity>> probes;
 int kind; uint64_t id,second,length;
 std::string path;
 PicaAotShaderSourceIdentity expected{};
 while(rows>>kind>>id>>second>>length>>path){
  auto source=PicaAotShaderSourceIdentity{id,second,length};
  auto bytes=read(path);
  if(kind==2){
   auto code=read(path.substr(0,path.size()-4));
   assert(IdentifyPicaAotShaderSource(code)==source);
   auto split=BuildPicaNriFragmentShaderVariant(code);
   assert(split.Applied);
   expected=IdentifyPicaAotShaderSource(split.Source);
  }
  if(kind==3)assert(expected==source);
  assert(bytes.size()%4==0);
  auto& record=distinct[{kind,id}];
  record.Stage=(PicaAotShaderStage)kind;
  record.Source=source;
  record.Spirv.resize(bytes.size()/4);
  std::copy(bytes.begin(),bytes.end(),reinterpret_cast<char*>(record.Spirv.data()));
  probes.emplace_back(kind,source);
 }
 assert(probes.size()==87*3 && distinct.size()==83);
 // Exercise the same atomic writer on an available pair, outside the app.
 auto dir=std::filesystem::temp_directory_path()/("oq-capture-"+std::to_string(getpid()));
 auto name=dir/"a03b981ac11f14b7.pair";
 auto eye=read(FormatPicaAotShaderId(probes[1].second.Id).substr(2)+".frag");
 auto game=BuildPicaNriFragmentShaderVariant(eye).Source;
 namespace C=StandaloneCapture;
 auto a=C::IdentifyPicaShaderSource(eye), b=C::IdentifyPicaShaderSource(game);
 C::scene(107,2);
 assert(!C::save(dir,eye,C::Eye,C::Game));
 assert(!C::save(dir,eye,a,C::Game));
 assert(!std::filesystem::exists(name));
 assert(C::save(dir,eye,a,b));
 auto data=read(name.string());
 assert(data.starts_with("OQPAIR1 107 2 ") && data.ends_with(eye+game));
 C::scene(8,0);
 assert(C::save(dir,eye,a,b) && read(name.string())==data);
 std::filesystem::remove(name);
 std::filesystem::remove(dir);
 std::vector<PicaAotShaderBinary> binaries;
 for(auto& [k,r]:distinct)binaries.push_back(r);
 std::string error;
 if(!WritePicaAotShaderPack("proof.o3ps",3,binaries,&error)){std::cerr<<error;return 2;}
 PicaAotShaderPack proof;
 if(!proof.Load("proof.o3ps",&error)||!proof.Verify(&error)){std::cerr<<error;return 3;}
 for(auto& [k,id]:probes)assert(!proof.Find((PicaAotShaderStage)k,id).empty());
 std::cout<<proof.EntryCount()<<" verified modules, "<<probes.size()<<" shader lookups, all pairs round-tripped\n";
}
