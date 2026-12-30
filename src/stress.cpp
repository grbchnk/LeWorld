#include "render.hpp"
#include "quick.hpp"
#include <psapi.h>
#include <chrono>
#include <fstream>
#include <format>
#include <numeric>
#include <stdexcept>
#include <tuple>

namespace lw {
namespace {
void requireEdit(bool v,const char* why) {if(!v) throw std::runtime_error(why);}
using Clock=std::chrono::steady_clock;
double ms(Clock::time_point t) {
    return std::chrono::duration<double,std::milli>(Clock::now()-t).count();
}

}
Camera sampleEdit(const World& world,Volume& volume,Scene& scene,Readout& hud,int view,float aspect) {
    auto c=viewpoint(world,2);
    Brush brush;
    c.pitch=-.49f;
    if(view==7 || view==11) {
        c=quickView(world,volume,1);
        float d=view==7?495.f:1080.f;
        c.eye={.32f*d,world.ground(0,0)+.77f*d,-.82f*d};
    } else if(view>=8 && view<=10) {
        float h=world.ground(0,0);
        for(int t=-72;t<=72;t+=5) volume.sphere({.5f,h-13,t+.5f},9);
        float d=view==8?100.f:view==9?440.f:1040.f;
        c={{.15f*d,h+.25f*d,-d},-.149f,-.255f};
    } else if(view==1 || view==2) {
        volume.stand(c.eye,true);
        brush.tool=view==2?Tool::Layer:Tool::Build;
        brush.radius=4;
        scene.preview=volume.preview(c,0,0,aspect,brush,true);
        scene.preview.reticle=true;
    } else if(view==3) {
        for(int i=0;i<32;++i) volume.sphere({.5f,-24.f,i*4.f},6.f);
        c={{.5f,-23,0},0,-.045f};
    } else {
        const float h=world.ground(8,8);
        volume.sphere({8,h-4,8},15);
        for(int i=0;i<11;++i) {
            Brick block{int16_t(-14+i*4),8,11,false,int16_t(h/plate+10),false,true,0xff3953dc};
            volume.place(block);
        }
        float d=view==4?42.f:view==5?185.f:370.f;
        c={{8+d*.57f,h+d*.91f,8-d*.82f},-.608f,-.74f};
    }
    volume.rebuild();scene.volume=&volume;
    hud.editing=true;hud.brush=brush;hud.walking=hud.locked=view<3;
    return c;
}
void stress(const World& world,Renderer& renderer,Settings settings,int repeat,std::ostream& log,
            const std::filesystem::path& csv) {
    std::ofstream out;
    if(!csv.empty()) {
        out.open(csv);
        if(!out) throw std::runtime_error("Cannot write stress CSV");
        out<<"scenario,frame,parts,edit_ms,mesh_ms,scene_ms,buffer_ms,all_upload_ms,edit_bytes,gpu_ms,wall_ms,ws_mib,private_mib,local_mib,peak_ws_mib,pages,layers,delta_bytes,rebuilt,draws\n";
    }
    settings.vsync=false;
    const float aspect=float(renderer.width)/renderer.height;
    Readout hud;hud.seed=world.seedValue();hud.editing=true;
    Scene scene;
    log<<std::format("Seed {} | {}x{} | AA {} | Hybrid | synchronous D3D11 offscreen, CPU through GPU finish\n",world.seedValue(),renderer.width,renderer.height,renderer.sampleCount());
    auto camera=Camera{{0,29,-45},0,-.55f};
    struct Memory {double ws,priv,local,peak;};
    auto memory=[&] {
        PROCESS_MEMORY_COUNTERS_EX p{};
        if(!K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&p),sizeof(p)))
            throw std::runtime_error("Process memory query failed");
        return Memory{p.WorkingSetSize/1048576.,p.PrivateUsage/1048576.,renderer.localMiB(),p.PeakWorkingSetSize/1048576.};
    };
    auto draw=[&] {
        renderer.gpuSamples.clear();
        auto t=Clock::now();
        scene.update(world,camera,settings,aspect,float(renderer.height));
        scene.stats.sceneMs=ms(t);
        renderer.draw(scene,camera,settings,hud,24);
        renderer.finish();
    };
    auto bench=[&](std::string name,int count,auto operation) {
        Volume volume(world,settings.trees?settings.density:0);
        scene.volume=&volume;
        for(int i=0;i<10;++i) draw();
        auto start=memory(),last=start,maxMem=start;
        double edit=0,mesh=0,upload=0,all=0,gpu=0,wall=0,maxWall=0,maxEdit=0,maxMesh=0;
        size_t changed=0,bytes=0;
        std::vector<double> times;times.reserve(count);
        for(int i=0;i<count;++i) {
            auto t=Clock::now();
            size_t n=operation(volume,i);
            double change=ms(t);
            volume.rebuild();
            draw();
            double elapsed=ms(t);
            if(renderer.gpuSamples.empty()) throw std::runtime_error("Missing GPU sample");
            auto st=volume.stats();auto& s=scene.stats;
            last=memory();
            maxMem.ws=std::max(maxMem.ws,last.ws);maxMem.priv=std::max(maxMem.priv,last.priv);
            maxMem.local=std::max(maxMem.local,last.local);
            if(out.is_open()) out<<std::format("{},{},{},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},{},{:.6f},{:.6f},{:.3f},{:.3f},{:.3f},{:.3f},{},{},{},{},{}\n",
                 name,i,n,change,st.buildMs,s.sceneMs,s.editUploadMs,s.uploadMs,s.editBytes,renderer.latestGpu,elapsed,
                 last.ws,last.priv,last.local,last.peak,st.pages,st.layers,st.bytes,st.rebuilt,s.draws);
            changed+=n;bytes+=s.editBytes;
            times.push_back(elapsed);edit+=change;mesh+=st.buildMs;upload+=s.editUploadMs;
            gpu+=renderer.latestGpu;all+=s.uploadMs;wall+=elapsed;
            maxEdit=std::max(maxEdit,change);maxMesh=std::max(maxMesh,st.buildMs);maxWall=std::max(maxWall,elapsed);
        }
        auto st=volume.stats();
        log<<std::format("{} | {} frames {} parts | mean/max edit {:.4f}/{:.3f} mesh {:.4f}/{:.3f} | buffer {:.4f} ms total {} B, all upload {:.4f} | GPU {:.3f} | frame {:.3f} max {:.3f} | WS max {:.1f} process peak {:.1f}, private start/end {:.2f}/{:.2f} max {:.2f}, local max {:.1f} | {} pages {} layers {} B delta {} meshes\n",name,count,changed,edit/count,maxEdit,mesh/count,maxMesh,upload/count,bytes,all/count,gpu/count,wall/count,maxWall,maxMem.ws,last.peak,start.priv,last.priv,maxMem.priv,maxMem.local,st.pages,st.layers,st.bytes,st.meshes)<<std::flush;
        if(count>=200) {
            for(int j=0;j<4;++j) log<<std::format(" Q{} {:.4f}",j+1,std::accumulate(times.begin()+j*count/4,times.begin()+(j+1)*count/4,0.)/((j+1)*count/4-j*count/4));
            log<<" ms\n"<<std::flush;
        }
        if(name=="batch100000_1") {
            auto path=std::filesystem::temp_directory_path()/std::format("lw-batch-{}-{}.lwe",GetCurrentProcessId(),GetTickCount64());
            requireEdit(volume.save(path),"Mass edit save");
            log<<"100000 snapshot: "<<std::filesystem::file_size(path)<<" bytes\n";
            Volume restored(world);
            requireEdit(restored.load(path),"Mass edit load");
            restored.rebuild();
            std::filesystem::remove(path);
            auto copy=restored.stats();
            requireEdit(copy.bytes==st.bytes && copy.layers==st.layers && copy.meshes==st.meshes,"Mass edit load mismatch");
        }
        // A stationary frame must not upload unchanged edit buffers.
        draw();requireEdit(scene.stats.editBytes==0,"Clean frame reuploaded geometry");
        scene.volume=nullptr;
    };
    bench("control",60,[](Volume&,int){return 0;});
    for(int run=1;run<=5;++run) for(int n:{100,1000,10000,100000}) {
        // Limit the same sphere query to an exact number of unique pieces.
        float radius=n==100?10.f:n==1000?20.f:n==10000?39.f:85.f;
        camera={{0,radius*1.1f+12,-radius*1.4f},0,-.71f};
        bench(std::format("batch{}_{}",n,run),1,[&](Volume& v,int) {
            auto removed=v.sphere({.5f,-radius*.35f,.5f},radius,n);
            requireEdit(removed==size_t(n),"Wrong batch size");return removed;
        });
    }
    camera={{0,46,-82},0,-.53f};
    bench("sphere",1,[](Volume& v,int){return v.sphere({.5f,-12,.5f},48);});
    camera={{0,-30,-112},0,0};
    bench("tunnel",61,[](Volume& v,int i){return v.sphere({.5f,-30.f,-120+i*4.f},7);});
    camera={{0,24,-33},0,-.68f};
    bench("sequential",512,[](Volume& v,int i) {
        auto h=v.cast({(i%16)-7.5f,37,((i/16)%8)-3.5f},{0,-1,0},300);
        requireEdit(h.found,"Sequential pick missed");
        return v.erase({&h.piece,1});
    });
    camera={{0,53,-21},0,-.52f};
    auto cycle=[&](int x,int z) {
        return [=](Volume& v,int i)->size_t {
            Brick block{int16_t(x),int16_t(z),11,false,111,false,true,0xff5566ec};
            if(!(i&1)) {requireEdit(v.place(block),"Cycle placement");return 1;}
            auto h=v.cast({x+2.5f,51,z+1.5f},{0,-1,0});
            requireEdit(h.found && h.piece.source==Source::Built,"Cycle pick");
            return v.erase({&h.piece,1});
        };
    };
    bench("corner",256,cycle(-2,-1));
    bench("repeat",repeat,cycle(4,4));
    // Repeated excavation and backfill at the same actual terrain interface.
    camera={{0,18,-16},0,-.55f};
    Brick refill{};
    bench("backfill",std::max(200,repeat/2),[&](Volume& v,int i)->size_t {
        if(i&1) {requireEdit(v.place(refill),"Backfill");return 1;}
        auto h=v.cast({5.5f,43,5.5f},{0,-1,0});
        requireEdit(h.found,"Backfill pick");
        refill=h.piece.b;
        return v.erase({&h.piece,1});
    });
    if(out.is_open()) {out.flush();requireEdit(bool(out),"Stress CSV write failed");}
    log<<"All edit scenarios complete. Clean frames: 0 bytes of edited boxes.\n";
}
} // namespace lw

