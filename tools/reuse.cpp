#include "stream.hpp"
#include <iostream>
#include <cstring>
#include <stdexcept>
using namespace lw;
static void equalWindow(const World& w,const World& ref) {
    auto same=[](const auto& a,const auto& b) {
        return a.size()==b.size() && std::memcmp(a.data(),b.data(),a.size()*sizeof(a[0]))==0;
    };
    auto& a=w.construction;auto& b=ref.construction;
    if(w.origin!=ref.origin || w.seedValue()!=ref.seedValue() || w.terrainPeak!=ref.terrainPeak ||
       w.colors!=ref.colors || w.heights!=ref.heights || w.vaults!=ref.vaults || w.caves!=ref.caves ||
       w.terrainError!=ref.terrainError || w.roofMask!=ref.roofMask || w.roofQuads!=ref.roofQuads || w.tintAtlas()!=ref.tintAtlas() ||
       w.filledBelow!=ref.filledBelow || !same(w.bounds,ref.bounds) || !same(a.sites,b.sites) ||
       a.covered!=b.covered || a.surfaceMips!=b.surfaceMips || a.pages.size()!=b.pages.size())
        throw std::runtime_error("Refill differs from cold build");
    for(int i=0;i<tiles*tiles;++i) {
        auto& p=a.pages[i];auto& q=b.pages[i];
        if(p.owned!=q.owned || p.touching!=q.touching || p.extent.low!=q.extent.low ||
           p.extent.high!=q.extent.high || p.margin!=q.margin || p.special!=q.special)
            throw std::runtime_error("Stale page index");
    }
    for(int z=0;z<side;++z) for(int x=0;x<side;++x) {
        auto p=w.at(x,z),q=ref.at(x,z);
        if(p.light!=q.light || p.biome!=q.biome || p.color!=q.color || p.levels!=q.levels)
            throw std::runtime_error("Stale terrain");
    }
}
struct Mock {
    using Upload=std::vector<int>;
    void stageWorld(const World&,Origin,Upload& v) {v.push_back(123);}
    void uploadWorld(const World&,Upload* v) {
        if(v->size()!=1 || v->front()!=123) throw std::runtime_error("Stale upload");
    }
};
int main(){
    // Alternate the two physical arrays through several turns and back.
    World a(742),b(742,{320,0},&a);
    auto current=&b,spare=&a;
    for(auto to:{Origin{640,0},Origin{320,-320},Origin{0,-320},Origin{-320,0},Origin{0,0}}) {
        auto ptr=spare->colors.data();
        spare->refill(to,*current);
        if(spare->colors.data()!=ptr) throw std::runtime_error("Lost storage");
        equalWindow(*spare,World(742,to));
        std::swap(current,spare);
    }
    std::cout<<"5 refills vs cold generation OK including cells, tints, trees, pages and mips\n";
    Mock mock;Camera cam{{0,183,0},0,0};
    auto win=std::make_unique<WorldWindow<Mock>>(std::move(*current));
    WorldStream<Mock> stream;
    auto at=[&](float x) {cam.eye.x=x;stream.advance(win,cam,mock,1.f/60);};
    auto data=win->world.colors.data();
    at(0);at(24);stream.next.wait();
    at(48);at(72);at(96);at(120);at(150);at(174);
    if(win->world.origin.x!=320 || cam.eye.x!=-146 || !stream.next.valid()) throw std::runtime_error("No chain");
    if(!win->volume->place(Brick{0,0,firstInverse,3,800,false,true,0xff55aa88})) throw std::runtime_error("Edit");
    win->volume->rebuild();
    stream.next.wait();at(181);stream.next.wait();at(181);
    if(win->world.colors.data()!=data || win->world.origin.x!=640 || cam.eye.x!=-139)
        throw std::runtime_error("Reuse publication");
    std::vector<Piece> found;
    win->volume->query({-320,797,0,-319,801,1},found);
    if(found.empty() || found.front().b.rgba!=0xff55aa88) throw std::runtime_error("Stale edit");
    equalWindow(win->world,World(742,{640,0}));
    std::cout<<"Chained background refill, edit during flight, camera, buffer and pigment OK\n";
}
