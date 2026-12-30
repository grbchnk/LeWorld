// Run against f755356 with -DLW_PRIOR and its original headers/library.
// Use "geometry" for a separate, byte-for-byte draw list comparison.
#include "scene.hpp"
#include <chrono>
#include <ctime>
#include <iostream>
#include <stdexcept>
using namespace lw;

template<class T> void dump(const T& items) {
    auto n=items.size();
    std::cout.write(reinterpret_cast<const char*>(&n),sizeof(n));
    if(n) std::cout.write(reinterpret_cast<const char*>(items.data()),n*sizeof(items[0]));
}
void geometry(const Scene& scene) {
    for(auto& batch:scene.objects) dump(batch);
    for(auto& batch:scene.grids) dump(batch);
    dump(scene.studTiles);dump(scene.pageMap);dump(scene.weights);dump(scene.maskedCount);
    for(auto mesh:scene.edited) {dump(mesh->boxes);dump(mesh->faces);dump(mesh->ranges);}
}
int main(int argc,char** argv) {
    std::ios::sync_with_stdio(false);
    World w(742);
    Volume v(w);
    Settings s;s.hud=false;
    std::array<Camera,240> path;
    for(int i=0;i<240;++i)path[i]=route(w,i/239.f);
    auto draw=[&](Scene& scene,Camera cam){scene.update(w,cam,s,16.f/9,720);};
    if(argc>1 && std::string(argv[1])=="geometry") {
        Scene scene;scene.volume=&v;
        for(auto cam:path) {draw(scene,cam);geometry(scene);}
        for(int i=0;i<48;++i) {
            auto cam=path[(37*i)%240];
            if(i%3==0)cam.yaw+=2.9f;
            if(i==6 || i==22) {s.density=i==6?0:80;v.density(s.density);v.rebuild();}
            if(i==10 || i==30) {
                auto p=cam.eye;
                if(!v.sphere({p.x,w.ground(p.x,p.z),p.z},8))throw std::runtime_error("Missed edit");
                v.rebuild();
            }
            if(i==20)s.screenLod=false;
            if(i==35)s.screenLod=true;
            draw(scene,cam);geometry(scene);
        }
        return !std::cout;
    }
    using Clock=std::chrono::steady_clock;
    auto threadUs=[] {
        timespec t{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);
        return t.tv_sec*1e6+t.tv_nsec*.001;
    };
    bool paired=argc>1 && std::string(argv[1])=="paired";
    if(paired)std::cout<<"ready\n"<<std::flush;
    for(int pair=0;pair<(paired?4:1);++pair) {
        if(paired && std::cin.get()==EOF)return 2;
        struct Row {double us,blocking,thread;int built,pending,hits,returns;};
        std::vector<Row> rows;
        rows.reserve(480);
        Scene scene;scene.volume=&v;
        for(int run=0;run<2;++run) for(auto cam:path) {
            double cpu=threadUs();
            auto start=Clock::now();
            draw(scene,cam);
            auto elapsed=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
            auto& st=scene.stats;
            Row row{elapsed,st.buildMs*1000,threadUs()-cpu,st.built,0,0,0};
    #ifndef LW_PRIOR
            row.pending=st.prefetched;row.hits=st.prepared;row.returns=st.restored;
    #endif
            rows.push_back(row);
        }
        std::cout<<"lap,frame,scene_us,blocking_us,built,requested,prepared,restored,thread_us\n";
        int i=0;
        for(auto r:rows) {
            std::cout<<i/240<<','<<i%240<<','<<r.us<<','<<r.blocking<<','<<r.built<<','
                     <<r.pending<<','<<r.hits<<','<<r.returns<<','<<r.thread<<'\n';
            ++i;
        }
        std::cout.flush();
    }
}
