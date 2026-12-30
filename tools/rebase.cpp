#include "stream.hpp"
#include <iostream>
#include <stdexcept>
using namespace lw;
struct CPU {
    using Upload=std::vector<int>;
    int published=0;
    void stageWorld(const World&,Origin,Upload& out) {out.push_back(1);}
    void uploadWorld(const World&,Upload* out) {
        if(out->size()!=1) throw std::runtime_error("unprepared shift");
        ++published;
    }
};
int main(){
    using Window=WorldWindow<CPU>;
    auto state=std::make_unique<Window>(World(742));
    CPU cpu;
    WorldStream<CPU> stream;
    Camera c{{0,183,0},0,0};
    auto initial=state->world.origin;
    auto step=[&](float x,float z) {
        c.eye.x=x;c.eye.z=z;stream.advance(state,c,cpu,1.f/60);
    };
    step(0,0);step(20,0);
    if(!stream.next.valid()) throw std::runtime_error("no advance prediction");
    stream.next.wait();
    step(40,0);
    if(!stream.next.valid() || initial!=state->world.origin) throw std::runtime_error("premature rebase");
    step(20,0);
    if(initial!=state->world.origin) throw std::runtime_error("wrong-way publish");
    stream.finish();
    step(0,0);step(-24,24);
    if(!stream.next.valid()) throw std::runtime_error("diagonal prediction");
    stream.next.wait();
    if(!state->volume->place(Brick{0,0,firstInverse,3,800,false,true,0xff3299cc})) throw std::runtime_error("edit setup");
    state->volume->rebuild();
    step(-184,184);
    if(!stream.next.valid()) throw std::runtime_error("stale edit revision");
    stream.next.wait();
    step(-184,184);
    if(c.eye.x!=136 || c.eye.z!=-136 || cpu.published!=1 || state->volume->stats().built!=1)
        throw std::runtime_error("shift/edit mismatch");
    std::vector<Piece> found;
    state->volume->query({320,797,-320,321,800,-319},found);
    if(found.empty() || found.front().b.rgba!=0xff3299cc) throw std::runtime_error("lost dye");
    Scene s;
    s.volume=state->volume.get();
    Settings opts;
    auto draw=[&] {s.update(state->world,c,opts,16.f/9,1080);};
    draw();auto serial=s.submission;draw();
    if(!s.reused || s.submission!=serial) throw std::runtime_error("repeat");
    opts.quality=2;draw();
    if(s.reused || s.submission==serial) throw std::runtime_error("stale setting");
    state->volume->erase(found);state->volume->rebuild();
    draw();
    if(s.reused) throw std::runtime_error("stale removal");
    c.yaw+=.01f;draw();
    if(s.reused) throw std::runtime_error("stale observer");
    std::cout<<"Prediction hold, cancelled reversal, diagonal, edit during prefetch, camera, pigment and scene invalidation OK\n";
}
