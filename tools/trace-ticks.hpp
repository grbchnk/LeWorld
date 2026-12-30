// Included only in a temporary build. No clock readings from this pass
// contribute to the timing results. Serialize fields, never structure padding.
#include "physics.hpp"
#include <cstdlib>
#include <fstream>
namespace lw::physical {
inline void recordTick(const Simulation& sim,const auto& open) {
    static std::ofstream out(std::getenv("LW_TRACE_PATH"),std::ios::binary);
    auto emit=[&](auto... v){(out.write(reinterpret_cast<const char*>(&v),sizeof v),...);};
    auto piece=[&](const Piece& p){
        auto b=p.b;emit(p.source,p.owner,p.index,b.x,b.z,b.top,b.type,b.rotated,b.rgba);
    };
    auto vec=[&](Vec v){emit(v.x,v.y,v.z);};
    auto& d=sim.dynamics;
    auto& s=sim.stats;
    emit(d.steps,s.collisionPoints,s.impacts,s.weightBreaks,s.impactBreaks,s.pressureBreaks,s.spinBreaks,
         s.staticSolves,s.freeSolves,s.pressureChecks,s.emitted,d.hits.size());
    for(auto& h:d.hits){
        emit(h.a,h.b,h.speed);piece(h.target);vec(h.point);vec(h.impulse);
    }
    emit(open.size());for(auto& seam:open)for(auto x:seam)emit(x);
    emit(sim.fragments.size());
    for(auto& [id,g]:sim.fragments){
        auto& p=d.bodies.at(id).pose;
        emit(id,p.q.x,p.q.y,p.q.z,p.q.w);vec(p.position);vec(p.linear);vec(p.angular);
        emit(g.nodes.size(),g.edges.size());
        for(auto& n:g.nodes)piece(n);
        for(auto& e:g.edges)emit(e.a,e.b,e.broken);
    }
    if(!out)throw std::runtime_error("trace write");
}
}

