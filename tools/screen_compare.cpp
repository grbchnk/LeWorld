// Compare identical cameras without a graphics driver. No simulated FPS.
// Build with -DLW_BASELINE against e01e85a for the unmodified reference.
#include "quick.hpp"
#include <iostream>
#include <iomanip>
#include <numeric>
#include <fstream>
using namespace lw;
using Timer=std::chrono::steady_clock;
namespace {
double percentile(std::vector<double> v,float q) {
    std::sort(v.begin(),v.end());
    return v[size_t(std::ceil(v.size()*q))-1];
}
struct Counts {
    double cells=0,patches=0,instances=0,bytes=0,pages=0,hidden=0,rejected=0,visited=0;
    size_t buffer=0;
    void add(const Scene& scene,int height) {
        auto n=unsigned(scene.studTiles.size());
#ifdef LW_BASELINE
        size_t required=((n+31)/32)*32768*3;
        visited+=-1;
#else
        unsigned mesh=studBufferLayout(n,height*.8660254f,1);
        size_t required=(n*1024+2*mesh+8191)/8192*8192;
        visited+=scene.stats.visited;
#endif
        buffer=std::max(buffer,required*sizeof(Instance));
        for(int i=0;i<gridBuckets;++i) {
            auto k=scene.grids[i].size();
            cells+=k*(1024>>(2*gridIndex[i]));
            patches+=k;bytes+=k*sizeof(Patch);
        }
        for(const auto& batch:scene.objects) {
            instances+=batch.size();bytes+=batch.size()*sizeof(Instance);
        }
        bytes+=n*sizeof(Pair);
        auto& s=scene.stats;
        pages+=s.tilesVisible;hidden+=s.hidden;rejected+=s.rejected;
        if(s.tilesVisible+s.hidden+s.rejected!=tiles*tiles) throw std::runtime_error("Page accounting");
    }
};
// Isolate terrain approximation. Project identical 1x1 column centres from
// the actual submitted grids, including morph and shelf limits. Compare
// with mip zero. This is not a colour image or a GPU visibility result.
struct Quality {
    double error=0,ridge=0,worst=0,subpixel=0;
    int count=0,columns=0;
    Quality(const World& world,const Scene& s,int height,std::ostream* curve=nullptr,int mode=0) {
        int width=height*16/9;
        std::vector<float> top(width,float(height)),reference=top;
        auto& m=s.matrix.m;
        auto sample=[&](int x,int z,int l){
            if(!l)return float(world.surfacePlates(z*span+x));
            return std::nearbyint(world.construction.surfaceMips[l-1][(z>>l)*(span>>l)+(x>>l)]/64.f);
        };
        for(int i=0;i<gridBuckets;++i) for(auto p:s.grids[i]) {
            int code=int(std::abs(p.stride));
            if(code&roofPatch)continue;
            int d=code&31,level=std::countr_zero(unsigned(d));
            int w=(32>>gridIndex[i])*d;
            for(int j=0;j<w;++j) for(int k=0;k<w;++k) {
                float x=p.x+k+.5f,z=p.z+j+.5f;
                int a=int(x+half),b=int(z+half);
                float y=sample(a,b,0)*plate,h=sample(a,b,level);
                if(p.morph>0) h=std::lerp(h,sample(a,b,level+1),p.morph);
                h*=plate;
                auto clip=[&](float v,int l){return m[0][l]*x+m[1][l]*v+m[2][l]*z+m[3][l];};
                float depth=clip(y,3),approx=clip(h,3);
                if(depth<200 || approx<=0)continue;
                int col=int((clip(y,0)/depth+1)*.5f*width);
                float r=(1-clip(y,1)/depth)*.5f*height;
                if(col<0 || col>=width || r<0 || r>=height)continue;
                float proj=(1-clip(h,1)/approx)*.5f*height;
                // Same horizontal sample for both, measure vertical displacement.
                reference[col]=std::min(reference[col],r);
                top[col]=std::min(top[col],proj);
                float diff=std::abs(proj-r);
                ++count;error+=diff;subpixel+=diff<1;
            }
        }
        for(int x=0;x<width;++x) if(reference[x]<height) {
            if(curve)*curve<<mode<<','<<x<<','<<reference[x]<<','<<top[x]<<'\n';
            double delta=std::abs(reference[x]-top[x]);
            ridge+=delta;worst=std::max(worst,delta);++columns;
        }
    }
};
void bench(const World& w,int view,int height,bool occlusion,std::ostream* trace=nullptr) {
    Volume v(w);
    Camera c=view<0?quickView(w,v,2):viewpoint(w,view?view:1);
    std::vector<Camera> path;
    int frames=view?96:240;
    for(int i=0;i<frames;++i) {
        if(!view) path.push_back(route(w,float(i)/(frames-1)));
        else {
            auto shot=c;
            shot.yaw+=.15f*sinf(i*(6.2831853f/frames));
            path.push_back(shot);
        }
    }
    int modes=2;
#ifdef LW_BASELINE
    modes=1;
#endif
    std::vector<double> time[2];
    Counts counts[2];
    // Warm up both routes, then alternate AB / BA. Exclude fixture
    // generation, instrumentation, raster and the exact still-camera fast path.
    for(int run=0;run<4;++run) for(int side=0;side<modes;++side) {
        int m=(side+run)%modes;
        Scene s;s.volume=&v;
        Settings settings;settings.occlusion=occlusion;settings.hud=false;
#ifndef LW_BASELINE
        settings.screenLod=m;
#endif
        for(int warm=1;warm>=0;--warm) for(auto cam:path) {
            auto start=Timer::now();
            s.update(w,cam,settings,16.f/9,float(height));
            auto end=Timer::now();
            if(warm)continue;
            time[m].push_back(std::chrono::duration<double,std::micro>(end-start).count());
            if(trace) *trace<<height<<','<<run<<','<<m<<','<<(time[m].size()-1)%frames<<','
                            <<time[m].back()<<','<<s.stats.built<<','<<s.stats.buildMs*1000<<'\n';
            if(!run)counts[m].add(s,height);
        }
        if(!run) {
            s.update(w,c,settings,16.f/9,float(height));
            if(view<0 && occlusion && !s.stats.sealed)throw std::runtime_error("Open chamber");
            if(view>0 && occlusion) {
                Quality q(w,s,height);
                std::cerr<<w.seedValue()<<','<<height<<','<<view<<','<<m<<','<<q.count<<','
                    <<q.error/std::max(q.count,1)<<','<<q.subpixel*100/std::max(q.count,1)<<','
                    <<q.ridge/std::max(q.columns,1)<<','<<q.worst<<'\n';
            }
        }
    }
    for(int m=0;m<modes;++m) {
        auto& t=time[m];auto& r=counts[m];
        std::cout<<w.seedValue()<<','<<height<<','<<view<<','<<occlusion<<','<<m<<','<<t.size()<<','
            <<std::accumulate(t.begin(),t.end(),0.)/t.size()<<','<<percentile(t,.5f)<<','
            <<percentile(t,.95f)<<','<<percentile(t,.99f)<<','<<r.cells/frames<<','<<r.patches/frames<<','
            <<r.instances/frames<<','<<r.bytes/frames<<','<<r.buffer<<','<<r.pages/frames<<','
            <<r.hidden/frames<<','<<r.rejected/frames<<','<<r.visited/frames<<std::endl;
    }
}
}
int main(int argc,char** argv) {
    std::cout<<std::fixed<<std::setprecision(3);
    std::cout<<"seed,height,view,occlusion,screen,n,avg_us,p50_us,p95_us,p99_us,cells,patches,instances,list_bytes,stud_buffer_bytes,pages,hidden,rejected,visited\n";
    std::cerr<<"seed,height,view,screen,samples,mean_px,lt1_pct,skyline_mean_px,skyline_max_px\n";
    World w(argc>1?uint32_t(std::stoul(argv[1])):742u);
    if(argc>2) {
        // Optional diagnostics in a separate run to keep file IO out of
        // the paired timings. Use a new directory or prefix for each seed.
        std::ofstream curve(std::string(argv[2])+"-profile.csv"),trace(std::string(argv[2])+"-flight.csv");
        curve<<"screen,x,ref_y,lod_y\n";
        trace<<"height,run,screen,frame,scene_us,new_pages,build_us\n";
        Volume v(w);
        for(int m=0;m<2;++m) {
            Scene s;s.volume=&v;
            Settings settings;settings.hud=false;
#ifndef LW_BASELINE
            settings.screenLod=m;
#else
            if(m) break;
#endif
            s.update(w,viewpoint(w,17),settings,16.f/9,720);
            Quality q(w,s,720,&curve,m);
        }
        for(int h:{720,1080})bench(w,0,h,true,&trace);
        curve.close();trace.close();
        return curve && trace?0:1;
    }
    for(int h:{720,1080}) {
        for(int i:{1,3,4,10,11,12,13,14,15,16,17,0,-1}) bench(w,i,h,true);
        if(h==720)for(int i:{1,10,-1})bench(w,i,h,false);
    }
}
