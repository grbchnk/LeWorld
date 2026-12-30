#pragma once
#include "scene.hpp"
#include "forms.hpp"
#include "volume_lod.hpp"
#include <chrono>
#include <ostream>
#include <stdexcept>
namespace lw {
inline Camera quickView(const World& world,Volume& volume,int i) {
    if(i==0) return viewpoint(world,1);
    if(i==1) {
        for(int z:{-90,-30,30,90}) for(int x:{-90,-30,30,90}) {
            float h=world.ground(float(x),float(z));
            volume.sphere({x+.5f,h-9,z+.5f},27.f);
        }
        volume.rebuild();
        float d=630;
        return {{.32f*d,world.ground(0,0)+.77f*d,-.82f*d},-.372f,-.702f};
    }
    volume.sphere({.5f,-24,.5f},9);
    volume.rebuild();
    return {{.5f,-23,.5f},0,-.045f};
}
inline void checkForms() {
    // Synthetic profiles. The leaf has no certified opaque cells, the slope
    // has a solid base, and the overhanging bracket has two separate arms.
    const FormSpan leaf[]={{0,0,0,2,1,7},{5,0,0,8,1,8}};
    const FormSpan slope[]={{0,0,0,8,4,8},{4,4,0,8,8,8},{6,8,0,8,12,8}};
    const FormSpan bracket[]={{0,0,0,4,12,4},{4,8,0,8,12,4}};
    const Form profiles[]={{leaf,{},true},{slope,{slope,1},false},{bracket,bracket,false}};
    Brick b{-3,-2,9,true,3,false,true,0xff55ad81};
    int i=0;
    for(auto& f:profiles) {
        Part part{2,2,3,false,&f};
        int solids=0;
        occludingForm(b,[&](BoxI boxHere){solids+=(boxHere.X-boxHere.x)*(boxHere.Y-boxHere.y)*(boxHere.Z-boxHere.z);},part);
        if(solids!=std::array{0,4,4}[i++]) throw std::runtime_error("Unsafe shape occlusion");
        std::vector<Instance> boxes;
        drawForm(b,[&](Instance inst){boxes.push_back(inst);},part);
        if(boxes.empty()) throw std::runtime_error("Missing shape");
        size_t count=boxes.size();
        buildVolumeLods(boxes,[&](int,std::span<const Instance> data) {
            if(data.empty() || data.size()>=count) throw std::runtime_error("Shape lost");
            count=data.size();
        });
    }
}
template<class Submit,class Finish>
void quickCheck(const World& world,int width,int height,bool compute,std::ostream& log,
                Submit submit,Finish finish) {
    using Timer=std::chrono::steady_clock;
    constexpr int frames=6;
    checkForms();
    log<<"seed="<<world.seedValue()<<" "<<width<<"x"<<height<<" gpu_studs="<<compute
       <<" warm cache, "<<frames<<" frames each | reference and current paths in this executable\n";
    for(int i=0;i<3;++i) {
        Volume volume(world);
        Camera cam=quickView(world,volume,i);
        for(bool old:{true,false}) {
            Scene scene;scene.volume=&volume;
            Settings s;s.hud=s.vsync=false;s.compute=compute;s.legacy=old;
            auto draw=[&]{
                scene.update(world,cam,s,float(width)/height,float(height));
                submit(scene,cam,s);
            };
            for(int j=0;j<2;++j) {draw();finish(scene);}
            double cpu=0,gpu=0,vis=0;
            int samples=0;
            for(int j=0;j<frames;++j) {
                auto t=Timer::now();
                draw();
                cpu+=std::chrono::duration<double,std::milli>(Timer::now()-t).count();
                auto g=finish(scene);
                if(g>=0) {gpu+=g;++samples;}
                vis+=scene.stats.visibilityMs;
            }
            auto& st=scene.stats;
            log<<(i==0?"open":i==1?"excavated":"closed")<<(old?" reference":" current")
               <<" | pages "<<st.tilesVisible<<" | tris "<<st.triangles
               <<" | edited "<<st.submittedBoxes<<" / "<<st.sourceBoxes
               <<" | L0..4";
            for(auto n:st.bodies) log<<" "<<n;
            log<<" | occluded "<<st.hidden<<" | frustum "<<st.rejected
               <<" | closed "<<st.sealed
               <<" | CPU ms "<<cpu/frames<<" | visibility setup ms "<<vis/frames<<" | GPU ms ";
            if(samples) log<<gpu/samples;else log<<"n/a";
            log<<std::endl;
            if(!st.triangles || !st.tilesVisible || st.tilesVisible+st.hidden+st.rejected!=tiles*tiles)
                throw std::runtime_error("Incomplete scene");
            if(!old && i==1 && (!st.submittedBoxes || st.submittedBoxes>=st.sourceBoxes))
                throw std::runtime_error("Expected volumetric reduction");
            if(!old && i==2) {
                if(!st.sealed) throw std::runtime_error("Closed room not detected");
                if(st.visited>64 || !scene.studTiles.empty()) throw std::runtime_error("Exterior work in sealed room");
                for(int dir:{3,7}) {
                    s.grid=dir;
                    scene.update(world,cam,s,float(width)/height,float(height));
                    if(st.hidden+st.rejected+st.tilesVisible!=tiles*tiles || !st.sealed)
                        throw std::runtime_error("Incomplete enclosed scene");
                }
                s.freeze=true;
                auto pages=scene.pageMap;
                scene.update(world,viewpoint(world,4),s,float(width)/height,float(height));
                if(!scene.replay || pages!=scene.pageMap || scene.selected.eye.y!=cam.eye.y)
                    throw std::runtime_error("Selection not frozen");
                s.freeze=false;
                std::vector<Piece> column;
                volume.query({0,-58,0,1,1200,1},column);
                volume.erase(column);volume.rebuild();
                cam.pitch=1.55f;
                scene.update(world,cam,s,float(width)/height,float(height));
                if(scene.stats.sealed || scene.replay) throw std::runtime_error("Stale visibility after opening");
                log<<"Profiles, selection freeze and opening the ceiling OK\n";
            }
        }
    }
}
}
