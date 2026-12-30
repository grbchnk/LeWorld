// Build this file against either tree. No graphics, no sleeps, no user files.
#include "quick.hpp"
#include <iostream>
#include <numeric>
#include <iomanip>
#include <memory>
#include <thread>
#include <future>
#include <string>
using namespace lw;
using Timer=std::chrono::steady_clock;
double ms(Timer::time_point t) {return std::chrono::duration<double,std::milli>(Timer::now()-t).count();}
uint64_t digest(const World& w) {
    uint64_t h=1;
    auto fold=[&](auto& data) {
        for(auto v:std::as_bytes(std::span(data))) h=(h^uint8_t(v))*1099511628211ull;
    };
    fold(w.heights);fold(w.colors);fold(w.vaults);fold(w.bounds);fold(w.construction.covered);fold(w.construction.sites);
    for(auto& mip:w.construction.surfaceMips) fold(mip);
    for(int z=0;z<side;++z) for(int x=0;x<side;++x) {
        auto& c=w.at(x,z);
        h=h*1099511628211ull+c.color+c.levels*65536u+c.biome*256+c.light;
    }
    return h;
}
void scenes(const World& w) {
    for(int view:{1,3,10,4,0}) {
        Volume vol(w);
        Scene s;s.volume=&vol;Settings opts;
        Camera c=viewpoint(w,view);
        if(!view) c=quickView(w,vol,1);
        auto update=[&]{s.update(w,c,opts,16.f/9,1080);};
        update();update();
        double vis=0,build=0;
        uint64_t cellsDrawn=0,instances=0,visible=0;
        int n=120;
        auto t=Timer::now();
        for(int i=0;i<n;++i) {
            if(view==3) {c.eye.z+=2;c.yaw+=.0125f;}
            update();
            auto& st=s.stats;
            vis+=st.visibilityMs;build+=st.buildMs;
            visible+=st.tilesVisible;
            for(int j=0;j<int(s.grids.size());++j) {
                constexpr int indices[]={0,2,1,3,2,3,4,3,4};
                constexpr int split[]={0,2,3,1,3,4,2,3,4,3,4};
                constexpr int adaptive[]={0,2,3,1,3,4,2,3,4,5,3,4};
                int level=s.grids.size()==5?j:s.grids.size()==9?indices[j]:
                          s.grids.size()==12?adaptive[j]:split[j];
                cellsDrawn+=(1024>>(2*level))*s.grids[j].size();
            }
            for(auto& a:s.objects) instances+=a.size();
            if(st.tilesVisible+st.hidden+st.rejected!=tiles*tiles) throw std::runtime_error("page count");
        }
        auto elapsed=ms(t);
        std::cout<<"view "<<view<<" ms "<<elapsed/n<<" vis "<<vis/n<<" build "<<build/n<<" gridCells "<<cellsDrawn/n<<" inst "<<instances/n<<" pages "<<visible/n<<std::endl;
    }
}
int main(int argc,char** argv){
    int seed=argc>1?std::stoi(argv[1]):742;
    std::cout<<std::fixed<<std::setprecision(4);
    auto t=Timer::now();
    auto w=std::make_unique<World>(seed);
    std::cout<<"seed "<<seed<<" init "<<ms(t)<<" digest "<<digest(*w)<<std::endl;
    scenes(*w);
    auto o=w->origin;
    for(Origin a: {Origin{320,0},Origin{320,-320},Origin{0,0},Origin{-320,0},Origin{-320,320},Origin{0,0}}) {
        t=Timer::now();
        auto r=std::make_unique<World>(seed,Origin{o.x+a.x,o.z+a.z},w.get());
        auto elapsed=ms(t);
        std::cout<<"shift "<<a.x<<","<<a.z<<" ms "<<elapsed<<" digest "<<digest(*r)<<std::endl;
        w.swap(r);
    }
}
