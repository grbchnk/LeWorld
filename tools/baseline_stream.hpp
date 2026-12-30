#pragma once
#include "scene.hpp"
#include <future>
#include <chrono>
#ifdef _WIN32
#include <windows.h>
#endif

namespace lw {
// Both the immutable terrain and its edit cache have stable addresses.
// Publish at a frame boundary. Only D3D submission runs on the render thread.
template<class Device> struct WorldWindow {
    World world;
    std::unique_ptr<Volume> volume;
    typename Device::Upload staged;
    explicit WorldWindow(World&& w):world(std::move(w)),volume(std::make_unique<Volume>(world)) {}
};
struct BackgroundPriority {
#ifdef _WIN32
    int saved=GetThreadPriority(GetCurrentThread());
    BackgroundPriority(){SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);}
    ~BackgroundPriority(){SetThreadPriority(GetCurrentThread(),saved);}
#endif
};
template<class Device> struct WorldStream {
    using Window=WorldWindow<Device>;
    std::future<std::unique_ptr<Window>> next;
    std::future<void> retired;
    uint64_t revision=0,id=0;
    void finish(){if(next.valid()) next.get();}
    void advance(std::unique_ptr<Window>& active,Camera& cam,Device& renderer,float =0) {
        if(next.valid() && next.wait_for(std::chrono::milliseconds(0))==std::future_status::ready) {
            auto ready=next.get();
            if(id==active->volume->identity()) {
                // Edits made while the worker was running always win.
                if(active->volume->revision()!=revision) {
                    revision=active->volume->revision();
                    auto apply=active->volume->transfer(ready->world.origin);
                    next=std::async(std::launch::async,[state=std::move(ready),apply=std::move(apply)]() mutable {
                        apply(*state->volume);
                        return std::move(state);
                    });
                    return;
                }
                auto a=active->world.origin,b=ready->world.origin;
                float x=cam.eye.x-float(b.x-a.x),z=cam.eye.z-float(b.z-a.z);
                if(std::max(fabsf(x),fabsf(z))<=std::max(fabsf(cam.eye.x),fabsf(cam.eye.z)) &&
                   x*x+z*z<cam.eye.x*cam.eye.x+cam.eye.z*cam.eye.z) {
                    renderer.uploadWorld(ready->world,&ready->staged);
                    cam.eye.x=x;cam.eye.z=z;active.swap(ready);
                }
            }
            // Decommit the old CPU arrays and release staging textures away
            // from the rendering thread, including after a cancelled turn.
            retired=std::async(std::launch::async,[old=std::move(ready),gpu=std::move(active->staged)]() mutable {
                BackgroundPriority priority;
                old.reset();gpu.clear();
            });
        }
        if(next.valid()) return;
        auto moveAxis=[](float v){return fabsf(v)>176?(v>0?shiftSize:-shiftSize):0;};
        int x=moveAxis(cam.eye.x),z=moveAxis(cam.eye.z);
        if(!x && !z) return;
        auto* current=&active->world;
        Origin to{current->origin.x+x,current->origin.z+z};
        revision=active->volume->revision();id=active->volume->identity();
        next=std::async(std::launch::async,[current,to,&renderer,apply=active->volume->transfer(to)]() mutable {
            BackgroundPriority priority;
            auto out=std::make_unique<Window>(World(current->seedValue(),to,current));
            apply(*out->volume);
            renderer.stageWorld(out->world,current->origin,out->staged);
            return out;
        });
    }
};
}
