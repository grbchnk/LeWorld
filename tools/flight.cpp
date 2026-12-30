// 60 Hz paced integration. Real worker, scene, camera clamp, save transfer;
// no D3D calls. Run in isolation. See tools/run-cpu.sh.
#ifdef BASELINE
#include "baseline_stream.hpp"
#else
#include "stream.hpp"
#endif
#include <iostream>
#include <thread>
#include <stdexcept>
using namespace lw;
using Timer=std::chrono::steady_clock;
struct CPU {
    using Upload=std::vector<int>;
    template<class W> void stageWorld(const W& world,Origin,Upload&) {
        if constexpr(requires{world.tintAtlas();}) {
            if(world.tintAtlas().empty()) throw std::runtime_error("No tint atlas");
        }
    }
    void uploadWorld(const World&,Upload*) {}
};
int main(int argc,char** argv) {
    auto state=std::make_unique<WorldWindow<CPU>>(World(742));
    WorldStream<CPU> stream;
    CPU cpu;
    Scene scene;
    Camera cam{{0,183,0},1.57f,-.41f};
    Settings settings;
    settings.viewDistance=960;
    const auto base=state->world.origin;
    const float speed=argc>1?std::stof(argv[1]):1440;
    int stop=0,episodes=0,n=0,slow=0,shifts=0,late=0;
    bool stopped=false,edited=false;
    const int goal=3200;
    const float safe=half-settings.viewDistance-32.f;
    float distance=0;
    auto start=Timer::now();
    for(;distance<goal && n<3000;++n) {
        float dt=1.f/60;
        auto o=state->world.origin;
        stream.advance(state,cam,cpu,dt);
        if(o!=state->world.origin) ++shifts;
        if(fabsf(float(state->world.origin.x-base.x)+cam.eye.x-distance)>.02f)
            throw std::runtime_error("camera jump");
        if(stream.next.valid() && !edited) {
            if(!state->volume->place(Brick{0,0,firstSlope,3,800,false,true,0xff3299cc}))
                throw std::runtime_error("place");
            state->volume->rebuild();edited=true;
        }
        if(stream.next.valid()) dt*=std::clamp((safe-fabsf(cam.eye.x))/112.f,.06f,1.f);
        slow+=dt<1.f/60;
        float old=cam.eye.x;
        cam.eye.x=std::clamp(old+speed*dt,-safe,safe);
        if(cam.eye.x==old) {++stop;episodes+=!stopped;stopped=true;}
        else stopped=false;
        distance=float(state->world.origin.x-base.x)+cam.eye.x;
        scene.volume=state->volume.get();
        scene.update(state->world,cam,settings,16.f/9,1080);
        auto deadline=start+std::chrono::microseconds((n+1)*1000000LL/60);
        late+=Timer::now()>deadline;
        std::this_thread::sleep_until(deadline);
    }
    auto elapsed=std::chrono::duration<double>(Timer::now()-start).count();
    stream.finish();
    if(distance<goal || !edited || !shifts) throw std::runtime_error("flight");
    std::cout<<"speed "<<speed<<" seconds "<<elapsed<<" shifts "<<shifts<<" slowed_ticks "<<slow
             <<" stopped_ticks "<<stop<<" episodes "<<episodes<<" late_ticks "<<late<<std::endl;
}
