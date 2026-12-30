// Compare fixed input at 60 Hz until all five sites sleep. No GPU or rendering.
#include "physics.hpp"
#include <chrono>
#include <stdexcept>
#include <iomanip>
#include <iostream>
#include <string_view>
#include <ctime>
using namespace lw;
using namespace lw::physical;
using Clock=std::chrono::steady_clock;
static double cpuUs(){
    timespec t{};
    if(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t)!=0)throw std::runtime_error("thread clock");
    return t.tv_sec*1e6+t.tv_nsec*.001;
}
struct Sample {
    int site,index;
    uint64_t ticks,points,breaks;
    double wall,cpu,backlog;
};
int main(int argc,char** argv){
    bool paced=argc>1 && std::string_view(argv[1])=="paced";
    World world(742);
    Volume v(world,65);Simulation sim;sim.bind(v,world.origin,65);
    Camera camera=viewpoint(world,1);Scene scene;
    std::vector<Sample> rows;rows.reserve(1024);
    std::cout<<std::fixed<<std::setprecision(3);
    for(int site=0;site<5;++site){
        if(!findTree(world,v,camera,65))throw std::runtime_error("no tree");
        auto hit=v.cast(camera.eye,camera.forward(),18);
        if(!hit.found || hit.piece.source!=Source::Tree || !sim.detach(hit.piece,hit.normal))
            throw std::runtime_error("cut");
        v.rebuild();
        for(int i=0;!sim.dynamics.awake.empty();i++){
            if(i>2000)throw std::runtime_error("did not settle");
            auto old=sim.dynamics.steps,points=sim.stats.collisionPoints;
            auto count=[&]{return sim.stats.weightBreaks+sim.stats.impactBreaks+sim.stats.pressureBreaks+sim.stats.spinBreaks;};
            auto broken=count();
            auto cpu=cpuUs();
            auto t=Clock::now();
#ifndef LW_ORIGINAL
            if(paced) sim.advance(4.*tick,Simulation::frameBudgetMs);
            else
#endif
            for(int j=0;j<4 && !sim.dynamics.awake.empty();++j)sim.advance(tick);
            sim.draw(scene);
            double wall=std::chrono::duration<double,std::micro>(Clock::now()-t).count();
            double thread=cpuUs()-cpu,backlog=0;
#ifndef LW_ORIGINAL
            backlog=sim.pendingSeconds()/tick;
#endif
            rows.push_back({hit.piece.owner,i,sim.dynamics.steps-old,sim.stats.collisionPoints-points,count()-broken,wall,thread,backlog});
            v.rebuild();
        }
        if(sim.partTotal()!=sim.stats.emitted || scene.moving[0].size()<sim.partTotal())
            throw std::runtime_error("missing debris");
        std::cerr<<hit.piece.owner<<" steps="<<sim.dynamics.steps<<" parts="<<sim.partTotal()
                 <<" bodies="<<sim.fragments.size()<<" points="<<sim.stats.collisionPoints
                 <<" weight="<<sim.stats.weightBreaks<<" impact="<<sim.stats.impactBreaks
                 <<" pressure="<<sim.stats.pressureBreaks<<" checks="<<sim.stats.pressureChecks
                 <<" spin="<<sim.stats.spinBreaks<<" active="<<sim.dynamics.awake.size()<<"\n";
    }
    std::cout<<"site,frame,ticks,points,breaks,wall_us,thread_us,backlog_ticks\n";
    for(auto& r:rows)std::cout<<r.site<<','<<r.index<<','<<r.ticks<<','<<r.points<<','<<r.breaks
        <<','<<r.wall<<','<<r.cpu<<','<<r.backlog<<'\n';
}

