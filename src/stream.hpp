#pragma once
#include "scene.hpp"
#include <future>
#include <chrono>
#ifdef _WIN32
#include <windows.h>
#endif

namespace lw {
inline float safeRadius(int viewDistance) {return half-std::min(localRange,viewDistance)-32.f;}
inline float flightScale(const Vec& eye,int viewDistance) {
    float remaining=safeRadius(viewDistance)-std::max(fabsf(eye.x),fabsf(eye.z));
    return std::clamp(remaining/112.f,.06f,1.f);
}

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
    Vec last{};
    Origin target{};
    bool tracking=false;
    void finish(){if(next.valid()) next.get();tracking=false;}
    void advance(std::unique_ptr<Window>& active,Camera& cam,Device& renderer,float dt=0) {
        // Predict at most one neighbour. Ignore teleports, paused frames and
        // motion toward the centre at normal speeds. Keep a hysteresis band.
        auto axis=[&](float v,float old) {
            if(fabsf(v)>176) return v>0?shiftSize:-shiftSize;
            float delta=v-old;
            if(!tracking || dt<.001f || dt>.15f || fabsf(delta)>112) return 0;
            float lead=std::clamp(delta*(.40f/dt),-336.f,336.f);
            if(fabsf(v+lead)<=176) return 0;
            return lead>0?shiftSize:-shiftSize;
        };
        int sx=axis(cam.eye.x,last.x),sz=axis(cam.eye.z,last.z);
        // Chain a sustained fast pass at the publication boundary. Do not
        // extrapolate a reversal, a stopped camera or a teleport. At the
        // safety margin a real fast flight can already be throttled.
        auto continuing=[&](int shift,float v,float old) {
            float delta=shift>0?v-old:old-v;
            return shift && dt>=.001f && dt<=.15f && delta>0 && delta<=112 &&
                (delta>=dt*840.f || (fabsf(v)>=232 && delta>=dt*75.f));
        };
        std::unique_ptr<Window> spare;
        typename Device::Upload released;
        Vec before=last;
        bool wasTracking=tracking;
        last=cam.eye;tracking=true;
        // Don't wait for a speculative second axis when the first is urgent.
        if(fabsf(last.x)>176 && fabsf(last.z)<128) sz=0;
        if(fabsf(last.z)>176 && fabsf(last.x)<128) sx=0;
        if(next.valid() && next.wait_for(std::chrono::milliseconds(0))==std::future_status::ready) {
            auto from=active->world.origin;
            int dx=int(target.x-from.x),dz=int(target.z-from.z);
            // A fast worker may finish well before the halfway point. Leave
            // that result in the future until a rebase actually helps.
            auto reached=[](int d,float p){return !d || (d>0?p:-p)>=168;};
            bool useful=reached(dx,last.x) && reached(dz,last.z);
            if(!useful && sx==dx && sz==dz && id==active->volume->identity()) return;
            auto ready=next.get();
            if(useful && id==active->volume->identity()) {
                // Edits made while the worker was running always win.
                if(active->volume->revision()!=revision) {
                    revision=active->volume->revision();
                    auto apply=active->volume->transfer(ready->world.origin);
                    next=std::async(std::launch::async,[state=std::move(ready),apply=std::move(apply)]() mutable {
                        BackgroundPriority priority;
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
                    sx=wasTracking && continuing(dx,cam.eye.x,before.x)?dx:0;
                    sz=wasTracking && continuing(dz,cam.eye.z,before.z)?dz:0;
                    cam.eye.x=x;cam.eye.z=z;last=cam.eye;active.swap(ready);
                    if(sx || sz) {
                        spare=std::move(ready);
                        released=std::move(active->staged);
                    }
                }
            }
            // Decommit the old CPU arrays and release staging textures away
            // from the rendering thread, including after a cancelled turn.
            if(ready) retired=std::async(std::launch::async,[old=std::move(ready),gpu=std::move(active->staged)]() mutable {
                BackgroundPriority priority;
                old.reset();gpu.clear();
            });
        }
        if(next.valid()) return;
        if(!sx && !sz) return;
        auto* current=&active->world;
        Origin to{current->origin.x+sx,current->origin.z+sz};
        target=to;
        revision=active->volume->revision();id=active->volume->identity();
        next=std::async(std::launch::async,[current,to,&renderer,apply=active->volume->transfer(to),
                    out=std::move(spare),gpu=std::move(released)]() mutable {
            BackgroundPriority priority;
            if(out) {
                // Neither the active window nor its GPU views are touched.
                // Reuse only after dropping the old world's edit cache.
                gpu.clear();
                out->volume.reset();
                out->staged.clear();
                out->world.refill(to,*current);
                out->volume=std::make_unique<Volume>(out->world);
            } else out=std::make_unique<Window>(World(current->seedValue(),to,current));
            apply(*out->volume);
            renderer.stageWorld(out->world,current->origin,out->staged);
            return std::move(out);
        });
    }
};
}
