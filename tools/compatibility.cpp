// Build twice and alternate --write/--read between the two executables.
#include "scene.hpp"
#include <iostream>
#include <stdexcept>
#include <tuple>
using namespace lw;
auto signature(const Volume& v){
    std::vector<Piece> found;
    v.query({-13,-58,-13,13,830,13},found);
    std::vector<std::tuple<int,int,int,int,int,unsigned>> out;
    for(auto& p:found) out.emplace_back(p.b.x,p.b.z,p.b.top,p.b.type,p.b.rotated,p.b.rgba);
    std::sort(out.begin(),out.end());
    return out;
}
int main(int argc,char** argv){
    if(argc!=3) return 2;
    World w(742);
    Volume v(w);
    Camera c=viewpoint(w,1);
    auto n=v.sphere({.5f,w.ground(0,0)-5,.5f},8.f);
    if(!n || !v.place({0,0,firstInverse,3,800,false,true,0xff336677})) throw std::runtime_error("edit setup");
    v.rebuild();
    if(std::string(argv[1])=="--write") return !v.save(argv[2],&c);
    uint32_t seed=0;Origin origin{};Camera saved{};
    if(!Volume::location(argv[2],seed,origin,saved) || seed!=742 || origin!=w.origin ||
       saved.eye.x!=c.eye.x || saved.eye.y!=c.eye.y || saved.eye.z!=c.eye.z ||
       saved.yaw!=c.yaw || saved.pitch!=c.pitch) throw std::runtime_error("header");
    Volume loaded(w);
    if(!loaded.load(argv[2])) throw std::runtime_error("read");
    loaded.rebuild();
    if(signature(v)!=signature(loaded)) throw std::runtime_error("parts mismatch");
    std::cout<<"Cross-version camera, edits and pigments OK; erased "<<n<<", compared "<<signature(v).size()<<" parts\n";
}
