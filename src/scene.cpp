#include "scene.hpp"
#include "volume_lod.hpp"
#include "forms.hpp"
#include <chrono>
#include <bit>
#include <atomic>
#include <thread>
#include <semaphore>

namespace lw {

Vec Camera::forward() const {
    return {sinf(yaw)*cosf(pitch),sinf(pitch),cosf(yaw)*cosf(pitch)};
}
Matrix Camera::matrix(float aspect) const {
    // Left-handed, row vectors, reverse Z. Kept portable for CPU scene checks.
    auto f=forward();
    Vec r{cosf(yaw),0,-sinf(yaw)},u{-sinf(pitch)*sinf(yaw),cosf(pitch),-sinf(pitch)*cosf(yaw)};
    auto along=[&](Vec v){return -(v.x*eye.x+v.y*eye.y+v.z*eye.z);};
    constexpr float sy=1.73205080757f,z=.075f/(.075f-3500.f);
    float sx=sy/aspect;
    return {{{r.x*sx,u.x*sy,f.x*z,f.x},{r.y*sx,u.y*sy,f.y*z,f.y},
        {r.z*sx,u.z*sy,f.z*z,f.z},{along(r)*sx,along(u)*sy,(along(f)-3500)*z,along(f)}}};
}

// A diagnostic camera aimed below an exposed lip in the actual seed. Search
// only on request, and keep the sight line and camera inside a single tile.
static Camera ledgeView(const World& w) {
    Camera best=viewpoint(w,6);
    int bestScore=0;
    Chunk chunk;
    constexpr int n=tileSize;
    for(int tz=tiles/2-2;tz<=tiles/2+2;++tz) for(int tx=tiles/2-2;tx<=tiles/2+2;++tx) {
        w.build(tx,tz,chunk);
        int bed[n][n]{},surface[n][n]{};
        for(auto& b:chunk.bricks)
            for(int j=b.z;j<b.z+b.length();++j) for(int i=b.x;i<b.x+b.width();++i) {
                if(!b.cap) bed[j][i]=std::max(bed[j][i],int(b.top));
                surface[j][i]=std::max(surface[j][i],int(b.top));
            }
        for(auto& b:chunk.bricks) if(b.cap) {
            for(int sideIndex=0;sideIndex<4;++sideIndex) {
                int dx=(sideIndex==0)-(sideIndex==1), dz=(sideIndex==2)-(sideIndex==3);
                int count=dx?b.length():b.width(),run=0;
                for(int k=0;k<count;++k) {
                    int x=b.x+(dx>0?b.width()-1:dx?0:k);
                    int z=b.z+(dz>0?b.length()-1:dz?0:k);
                    bool open=bed[z][x]<b.bottom();
                    for(int t=1;t<=7 && open;++t) {
                        int u=x+dx*t,v=z+dz*t;
                        open=u>1 && u<n-2 && v>1 && v<n-2 && surface[v][u]<=b.bottom()-2;
                    }
                    run=open?run+1:0;
                    int score=run*8+std::min(12,b.width()*b.length())+b.top-b.bottom();
                    if(!open || score<=bestScore) continue;
                    bestScore=score;
                    float px=tx*n-half+x+.5f-(dx?0.f:.5f*(run-1))+.5f*dx;
                    float pz=tz*n-half+z+.5f-(dz?0.f:.5f*(run-1))+.5f*dz;
                    float ax=dx*5.8f+dz*.75f,az=dz*5.8f-dx*.75f;
                    best={{px+ax,b.bottom()*plate-.28f,pz+az},atan2f(-ax,-az),.086f};
                }
            }
        }
    }
    return best;
}

Camera viewpoint(const World& w,int number,int density) {
    switch(number) {
    case 18: {
        Camera shot{{},-.58f,-.64f};
        auto f=shot.forward();
        shot.eye={-f.x*13.8f,-f.y*13.8f,-f.z*13.8f};
        return shot;
    }
    case 11: case 12: case 13: case 14: case 15: case 16: case 17: {
        // Optional exploration cameras. Score only the requested view,
        // once, using the existing field and verified vegetation anchors.
        constexpr int goals[]={Plain,Meadow,Snow,Dune,Glade,Meadow,Rock};
        int wanted=goals[number-11];
        Camera shot=viewpoint(w,1,density);float best=-1e9f;
        if(number==16) {
            for(auto& site:w.construction.sites) {
                if(site.threshold>density || site.model<288 || site.model>=308) continue;
                float x=site.x+16.f,z=site.z+16.f;
                const auto& m=w.construction.models[site.model];
                float score=float(m.parts.bricks.size())-(x*x+z*z)*.000002f;
                if(score<best || w.ground(x-4,z-6)>site.base*plate+1) continue;
                best=score;shot={{x-3.8f,site.base*plate+4.4f,z-6.2f},.55f,-.37f};
            }
            return shot;
        }
        for(int z=-948;z<=948;z+=12) for(int x=-948;x<=948;x+=12) {
            auto& c=w.at((x+half)/step,(z+half)/step);
            if(c.biome!=wanted) continue;
            float y=c.height(),score=0,lo=y,hi=y;
            for(int j=-4;j<=4;++j) for(int i=-4;i<=4;++i) {
                auto& s=w.at((x+half)/step+i*10,(z+half)/step+j*10);
                score+=s.biome==wanted?1.f:0.f;
                if(number==15 && s.biome==Woodland) score+=.82f;
                lo=std::min(lo,s.height());hi=std::max(hi,s.height());
            }
            if(number==13 && y<seaLevel*plate+62) score+=15;
            if(number==14) score+=std::min(23.f,hi-lo);
            if(number==17) score+=.27f*(hi-lo);
            score-=.000003f*(x*x+z*z);
            if(score+(number==14 || number==13?18:0)<=best) continue;
            for(int k=0;k<8;++k) {
                float yaw=k*.78539816f+.28f;
                float dist=number==17?14.f:number==15?34.f:number==12?26.f:78.f;
                float u=x-dist*sinf(yaw),v=z-dist*cosf(yaw);
                float eye=std::max(y+.52f*dist,w.ground(u,v)+.27f*dist);
                if(eye>y+dist || w.ground((u+x)*.5f,(v+z)*.5f)>=(eye+y)*.5f-2) continue;
                float grade=score-.25f*(eye-y-.52f*dist);
                if(number==14 || number==13) {
                    for(int t=-3;t<=5;++t) {
                        int px=int(x+t*20*sinf(yaw)),pz=int(z+t*20*cosf(yaw));
                        grade+=w.at((px+half)/step,(pz+half)/step).biome==wanted?2.f:0.f;
                    }
                }
                if(grade<=best) continue;
                best=grade;shot={{u,eye,v},yaw,-atan2f(eye-y,dist)*.82f};
            }
        }
        return shot;
    }
    case 10: {
        // Find an actual tunnel with a clear line of sight to daylight.
        Camera shot=viewpoint(w,1,density);float best=-1.e9f;
        for(int z=-248;z<248;z+=2) for(int x=-248;x<248;x+=2) {
            auto g=w.vault((x+half)/step,(z+half)/step);
            if(g.ceiling-g.floor<19 || g.ceiling<seaLevel+13) continue;
            int y=std::max(seaLevel+8,(g.floor+g.ceiling)/2);
            for(int d=0;d<12;++d) {
                float yaw=d*.52359878f;
                int margin=60,len=0;
                for(int r=2;r<=50;r+=2) {
                    int i=int(x+half+1+r*sinf(yaw))/step,j=int(z+half+1+r*cosf(yaw))/step;
                    auto gap=w.vault(i,j);
                    if(w.at(i,j).levels<y-5) {
                        if(!len) len=r;
                        if(r>=len+12 && len>=8) {
                            float score=margin+.36f*(g.ceiling-g.floor)-std::abs(len-22)*.95f-.0002f*(x*x+z*z);
                            if(score>best) {shot={{x+1.f,y*plate,z+1.f},yaw,-.04f};best=score;}
                            break;
                        }
                    } else {
                        margin=std::min({margin,y-gap.floor,gap.ceiling-y});
                        if(margin<5) break;
                    }
                }
            }
        }
        return shot;
    }
    case 9: {
        // Find an actual tree in this seed, with a clear view of its trunk.
        float best=1.e9f;
        Camera shot=viewpoint(w,3);
        for(auto& site:w.construction.sites) {
            if(site.threshold>std::max(1,density)) continue;
            const auto& model=w.construction.models[site.model];
            float x=site.x+16.f,z=site.z+16.f,h=site.base*plate;
            float score=x*x+z*z;
            if(score>best || model.parts.bricks.size()<70) continue;
            float d=std::max(27.f,1.38f*model.height*plate);
            float a=x-.42f*d,b=z-.9075f*d;
            float y=h+model.height*.31f;
            if(w.ground(a,b)+2>y || w.ground((a+x)*.5f,(b+z)*.5f)>y) continue;
            bool blocked=false;
            for(auto& other:w.construction.sites) {
                if(other.threshold>density || &other==&site) continue;
                float dx=other.x+16.f-a,dz=other.z+16.f-b;
                float t=std::clamp(dx*.42f+dz*.9075f,0.f,d);
                if((dx-t*.42f)*(dx-t*.42f)+(dz-t*.9075f)*(dz-t*.9075f)<85) {blocked=true;break;}
            }
            if(!blocked) {best=score;shot={{a,y,b},.43345f,-.183f};}
        }
        return shot;
    }
    case 8: return {{-12,w.ground(-12,10)+96,10},0,-1.57070f};
    case 7: return ledgeView(w);
    case 5: return {{0,148,-51},0,-1.24f};
    case 6: case 2: {
        auto nearView=viewpoint(w,1,density);
        nearView.eye.y-=number==2?4.35f:5.52f;
        nearView.pitch=number==2?-.41f:-.062f;
        return nearView;
    }
    case 3: return {{-115,std::max(126.f,w.ground(-115,-76)+46),-76},.59f,-.21f};
    case 4: return {{-248,std::max(211.f,w.ground(-248,236)+87),236},1.98f,-.43f};
    default: {
        Camera chosen={{0,w.ground(0,0)+8,0},0,-.12f};
        float best=-1.e9f;
        for(int z=-112;z<=112;z+=4) for(int x=-112;x<=112;x+=4) {
            int k=(z+half)*span+x+half;
            float y=w.surfacePlates(k)*plate;
            if(y<(seaLevel+3)*plate) continue;
            float tilt=0;
            for(int offset:{-2,2,-2*span,2*span})
                tilt=std::max(tilt,fabsf(w.surfacePlates(k+offset)*plate-y));
            float score=-tilt*7-.001f*(x*x+z*z);
            if(score+16<=best) continue;
            auto& site=w.construction.sites[(z+half)/treeCell*treeCells+(x+half)/treeCell];
            if(site.threshold<=density && std::hypot(float(site.x+15-x),float(site.z+15-z))<8) continue;
            for(int dir=0;dir<12;++dir) {
                float yaw=dir*.52359878f;
                auto delta=[&](float d){return w.ground(x+d*sinf(yaw),z+d*cosf(yaw))-y;};
                if(delta(8)>2 || delta(20)>3) continue;
                float rank=score+std::clamp(-delta(44)*.45f,-8.f,9.f)+
                           std::clamp(fabsf(delta(135))*.1f,0.f,7.f);
                if(rank>best) {chosen={{x+.5f,y+6.6f,z+.5f},yaw,-.14f};best=rank;}
            }
        }
        return chosen;
    }
    }
}

Camera route(const World& w,float t) {
    // Parameterize by frame index, independent of how fast a given GPU renders.
    const auto start=viewpoint(w,1);
    float x=start.eye.x+86*t-34*sinf(6.283185f*t),z=start.eye.z+t*300;
    return {{x,std::max(start.eye.y+195*t*t,w.ground(x,z)+3.f),z},
            start.yaw+.84f*sinf(t*5.f),start.pitch-.27f*t};
}

namespace {
struct Frustum {
    Plane planes[6];
    explicit Frustum(const Matrix& matrix) {
        for(int i=0;i<6;++i) {
            auto coeff=[&](int row) {
                auto p=matrix.m[row];
                return i==4?p[2]:p[3]+(i%2?-1:1)*p[i/2];
            };
            planes[i]={coeff(0),coeff(1),coeff(2),coeff(3)};
        }
    }
    bool visible(Area a) const {
        for(auto p:planes)
            if(p.x*(p.x>0?a.high.x:a.low.x)+p.y*(p.y>0?a.high.y:a.low.y)
               +p.z*(p.z>0?a.high.z:a.low.z)+p.w<-.01f) return false;
        return true;
    }
    bool visible(float x,float z,const Bounds& b,float margin=0) const {
        for(auto p:planes) {
            float px=x+(p.x>0?tileSize+margin:-margin), py=p.y>0?b.high:b.low, pz=z+(p.z>0?tileSize+margin:-margin);
            if(p.x*px+p.y*py+p.z*pz+p.w<0) return false;
        }
        return true;
    }
};
}
namespace {
float smooth(float a,float b,float x) {
    float q=std::clamp((x-a)/(b-a),0.f,1.f);
    return q*q*(3-2*q);
}
}
StudLOD studLOD(float d,float vertical,float focal,float quality,float radius) {
    float pixels=focal/std::max(.01f,d);
    float sideView=sqrtf(std::max(0.f,1-vertical*vertical));
    // Match studRelief in scene.hlsl. Retain the cap from overhead
    // while its projected diameter is still several pixels across.
    float error=pixels*std::max(.125f,.065f+.135f*sideView)*quality;
    return {smooth(16,25,pixels*.6f*quality),
            smooth(.55f,1.72f,error)*(1-smooth(.70f*radius,radius,d))};
}
PageLOD pageLOD(const Settings& settings,float distance) {
    auto stops=settings.thresholds();
    float end=settings.brickRadiusLimit();
    float coverage=settings.mode==Terrain?0.f:1-smooth(.66f*end,end,distance);
    int level=0;
    while(level<levels-1 && distance>=stops[level]) ++level;
    float morph=0;
    if(level<levels-1) {
        float first=std::max(settings.studRadiusLimit()+46.f,end);
        float start=std::max(level?stops[level-1]:first,stops[level]*.69f);
        morph=smooth(start,stops[level],distance);
    }
    return {coverage,morph,level};
}
static float bodyRange(const Settings& s,float focal) {
    float cap=s.brickRadiusLimit();
    return std::min(cap,std::max({96.f,.8f*cap,.16f*focal*lodScales[s.quality]}));
}
PageLOD projectedLOD(const Settings& s,const TerrainError& error,float distance,float focal) {
    // Radial screen scale avoids changing LOD on a turn in place. The
    // maximum height residual protects ridges. A bounded pitch term stops
    // a single tall column from pinning its entire page at full resolution.
    // Once a 0.16-stud detail is subpixel the full body adds little beyond
    // its painted 1:1 terrace. Respect the user's cap, protect close
    // parts and retain the independent volumetric stud pass.
    float cap=s.brickRadiusLimit();
    float end=bodyRange(s,focal);
    float coverage=s.mode==Terrain?0.f:1-smooth(.80f*end,end,distance);
    // Bound the extra work of very high DPI displays. The user's range
    // remains a budget even at 4K. Close stylized detail has its own limits.
    float pixels=std::min(focal,650.f)*lodScales[s.quality]*(s.terrainRange*.01f);
    float last=std::max(cap,s.volumes()?s.studRadiusLimit()+32.f:0.f);
    for(int l=0;l<levels-1;++l) {
        float pitch=float(2<<l);
        constexpr float finest[]={6.4f,7.2f,6.2f,6.8f};
        float residual=error.peak[l]*plate;
        float unit=std::clamp(residual/5.f,pitch/12.f,pitch/finest[l]);
        float stop=std::max(last+18.f,pixels*unit);
        if(distance<stop) {
            float begin=std::max(last,stop*.83f);
            return {coverage,smooth(begin,stop,distance),l};
        }
        last=stop;
    }
    return {coverage,0,levels-1};
}
// A single occupancy pass for the entire region. The halo holds parts whose
// owning anchor lies inside this page but whose geometry crosses its border.
std::vector<uint8_t> exteriorFaces(const Chunk& chunk,size_t terrainCount) {
    int lo=INT_MAX,hi=INT_MIN;
    std::vector<uint8_t> masks(chunk.bricks.size());
    for(const auto& b:chunk.bricks) if(b.visible) {
        lo=std::min(lo,b.bottom());hi=std::max(hi,int(b.top));
    }
    if(lo>=hi) return masks;
    static_assert(tileSize==32);
    constexpr int stride=64+2;
    LW_SCRATCH std::vector<uint64_t> rows;
    rows.assign((hi-lo+2)*stride,0);
    auto row=[&](int z,int y)->uint64_t& {return rows[(y-lo+1)*stride+z+17];};
    auto bits=[](const Brick& b) {return ((1ull<<b.width())-1)<<(b.x+16);};
    // In a pristine page an unsubmitted foundation brick is still
    // solid. Count it as occupancy only for that known terrain prefix.
    // Generic/edited chunks may use visible=false for absent pieces.
    for(size_t i=0;i<chunk.bricks.size();++i) {
        const auto& b=chunk.bricks[i];
        if((!b.visible && i>=terrainCount) || !parts[b.type].solidBox) continue;
        uint64_t spanBits=bits(b);
        for(int y=std::max(lo-1,b.bottom());y<std::min(hi+1,int(b.top));++y)
            for(int z=b.z;z<b.z+b.length();++z) row(z,y)|=spanBits;
    }
    for(size_t i=0;i<chunk.bricks.size();++i) {
        const auto& b=chunk.bricks[i];
        if(!b.visible) continue;
        if(!parts[b.type].solidBox) {masks[i]=63;continue;}
        int end=b.z+b.length(),low=b.bottom();
        uint64_t spanBits=bits(b),left=(1ull<<(b.x+16))>>1,right=(1ull<<(b.x+b.width()+15))<<1;
        unsigned mask=(!left)|((!right)<<1);
        for(int z=b.z;z<end;++z) {
            if(~row(z,low-1)&spanBits) mask|=4;
            if(~row(z,b.top)&spanBits) mask|=8;
            for(int y=low;y<b.top;++y) {
                if(~row(z,y)&left) mask|=1;
                if(~row(z,y)&right) mask|=2;
            }
        }
        for(int y=low;y<b.top;++y) {
            if(~row(b.z-1,y)&spanBits) mask|=16;
            if(~row(end,y)&spanBits) mask|=32;
        }
        masks[i]=uint8_t(mask);
    }
    return masks;
}

namespace {
// Pack the original three-bit face indices into the unused upper integer
// bits of width. Three batches suffice for every silhouette of a box.
constexpr auto faceTable=[] {
    struct Code {int bucket,extra;};
    std::array<Code,64> out{};
    for(unsigned m=1;m<64;++m) {
        int count=0,packed=0;
        for(int k=0;k<6;++k) if(m&(1<<k)) packed|=k<<(3*count++);
        out[m]={count-1,packed*32};
    }
    return out;
}();
}
// One outstanding page per moving scene. Only the producer accesses the
// scene and the live world. The worker owns an 18x18-cell copy while packing.
// Wake has one extra slot so shutdown is safe even if a job is still pending.
struct Scene::Loader {
    World::GroundPage source;
    Chunk ground;
    int key=-1;
    Origin origin;
    std::counting_semaphore<2> wake{0};
    std::binary_semaphore done{0};
    std::jthread worker{[this](std::stop_token stop) {
        for(;;) {
            wake.acquire();
            if(stop.stop_requested()) return;
            try {ground=source.build();}
            catch(const std::bad_alloc&) {ground={};} // Retry on demand.
            done.release();
        }
    }};
    ~Loader() {worker.request_stop();wake.release();} // joins before members die
};
Scene::Scene()=default;
Scene::~Scene()=default;

void Scene::receive(const World& w) {
    if(loader && loader->key>=0) {
        // Never block a frame on speculation. A miss always builds normally.
        if(!loader->done.try_acquire()) return;
        int key=loader->key;
        loader->key=-1;
        if(!loader->ground.bricks.empty() && w.seedValue()==loader->source.seed &&
           w.origin==loader->origin && !(volume && volume->exact(key))) {
            auto [it,newPage]=cache.try_emplace(key);
            if(newPage) {
                it->second.region.chunk=std::move(loader->ground);
                it->second.frame=frame;
            }
        }
        loader->ground={};
    }
}
void Scene::predict(const World& w,const Camera& cam,const Camera& last,
                    const Settings& settings,float aspect,float focal) {
    // Start early enough to overlap visibility and draw-list construction.
    // Ignore pages that have already reached the current view.
    if(loaderDisabled || (loader && loader->key>=0) || stats.sealed ||
       settings.mode==Terrain || settings.legacy) return;
    Vec v{cam.eye.x-last.eye.x,cam.eye.y-last.eye.y,cam.eye.z-last.eye.z};
    float yaw=cam.yaw-last.yaw,pitch=cam.pitch-last.pitch;
    float speed2=v.x*v.x+v.y*v.y+v.z*v.z;
    if((speed2<.000001f && yaw==0 && pitch==0) || speed2>tileSize*tileSize ||
       fabsf(yaw)>.35f || fabsf(pitch)>.35f) return;
    // Look ahead at most ten updates or one page. Include camera rotation
    // because some arrivals enter via a side plane, not the distance ring.
    float ahead=std::min(10.f,tileSize/sqrtf(std::max(.0001f,speed2)));
    Camera next{{cam.eye.x+ahead*v.x,cam.eye.y+ahead*v.y,cam.eye.z+ahead*v.z},
        cam.yaw+std::clamp(ahead*yaw,-.2f,.2f),cam.pitch+std::clamp(ahead*pitch,-.2f,.2f)};
    Frustum view(next.matrix(aspect)),now(matrix);
    float reach=settings.adaptive()?bodyRange(settings,focal):settings.brickRadiusLimit();
    reach=std::min(reach,float(settings.localDistance()));
    auto index=[](float x){return std::clamp(int(floorf((x+half)/tileSize)),0,tiles-1);};
    int target=-1;
    float best=INFINITY;
    for(int j=index(next.eye.z-reach);j<=index(next.eye.z+reach);++j)
        for(int i=index(next.eye.x-reach);i<=index(next.eye.x+reach);++i) {
            int k=j*tiles+i;
            auto& p=w.construction.pages[k];
            float x=float(i*tileSize-half),z=float(j*tileSize-half);
            float dx=x+tileSize*.5f-next.eye.x,dz=z+tileSize*.5f-next.eye.z;
            float dy=next.eye.y-std::clamp(next.eye.y,p.extent.low,p.extent.high);
            float r=dx*dx+dy*dy+dz*dz;
            if(r>=reach*reach || r>=best || cache.contains(k) || (volume && volume->exact(k))) continue;
            if(settings.cull && !view.visible(x,z,p.extent,float(p.margin))) continue;
            dx+=ahead*v.x;dz+=ahead*v.z;
            dy=cam.eye.y-std::clamp(cam.eye.y,p.extent.low,p.extent.high);
            if(dx*dx+dy*dy+dz*dz<reach*reach &&
               (!settings.cull || now.visible(x,z,p.extent,float(p.margin)))) continue;
            best=r;target=k;
        }
    if(target<0) return;
    if(!loader) {
        try {loader=std::make_unique<Loader>();}
        catch(const std::system_error&) {loaderDisabled=true;return;}
        catch(const std::bad_alloc&) {loaderDisabled=true;return;}
    }
    loader->source=w.groundPage(target%tiles,target/tiles);
    loader->origin=w.origin;
    loader->key=target;
    loader->wake.release();
    ++stats.prefetched;
}

void Scene::update(const World& w,const Camera& cam,const Settings& settings,float aspect,float viewportHeight) {
    observer=cam;
    matrix=cam.matrix(aspect);
    uint64_t identity=volume?volume->identity():0;
    if(cachedSeed!=w.seedValue() || volumeId!=identity || cachedOrigin!=w.origin) {
        if(cachedSeed==w.seedValue() && cachedOrigin!=w.origin) {
            // Geometry is page-local. Keep warm entries across the origin shift.
            int dx=int((w.origin.x-cachedOrigin.x)/tileSize),dz=int((w.origin.z-cachedOrigin.z)/tileSize);
            decltype(cache) moved;
            for(auto& [key,entry]:cache) {
                int i=key%tiles-dx,j=key/tiles-dz;
                if(i>=0 && j>=0 && i<tiles && j<tiles) moved.emplace(j*tiles+i,std::move(entry));
            }
            cache.swap(moved);
        } else cache.clear();
        cachedOrigin=w.origin;cachedSeed=w.seedValue();volumeId=identity;ready=false;
        for(auto& block:blocks) block.stamp=UINT64_MAX;
    }
    uint64_t revision=volume?volume->revision():0;
    bool valid=ready && !settings.inspect && frozenRevision==revision;
    replay=settings.freeze && valid;
    reused=valid && settings.selection()==previousSettings && aspect==previousAspect && viewportHeight==previousHeight &&
           cam.yaw==selected.yaw && cam.pitch==selected.pitch &&
           cam.eye.x==selected.eye.x && cam.eye.y==selected.eye.y && cam.eye.z==selected.eye.z;
    if(replay || reused) {
        stats=snapshot;
        stats.built=stats.prefetched=stats.prepared=stats.restored=0;stats.visibilityMs=stats.studMs=stats.buildMs=0;
        return;
    }
    static std::atomic<uint64_t> serial=1;
    submission=serial.fetch_add(1,std::memory_order_relaxed);
    previousSettings=settings.selection();previousAspect=aspect;previousHeight=viewportHeight;
    frozenRevision=revision;
    Camera previous=ready?selected:cam;
    selected=cam;ready=false;
    weights.clear();pageMap.fill(0);
    ++frame;
    stats={};
    edited.clear();
    studTiles.clear();
    for(auto& v:objects) v.clear();
    for(auto& v:grids) v.clear();
    masked.fill(false);
    maskedCount.fill(0);
    if(settings.inspect) {
        constexpr uint32_t colors[]={0xff53b9ff,0xff5577eb,0xffe6a51d,0xff85c74b,
                                     0xffebebea,0xffd48d98,0xff3092ff,0xffb7bf16};
        constexpr int tray[]={steepBroad,steepWide,longWide,shallow,longNarrow,
                              cheese,ridgeCap,roundPlate,roundBrick,roundTile};
        const bool closer=settings.inspect==2;
        for(int index=0;index<(closer?int(std::size(tray)):partCount);++index) {
            int i=closer?tray[index]:index;
            const auto& p=parts[i];
            Vec pos{float(i%8-3.5f)*26,0,(4.5f-i/8)*14.f};
            if(closer) {
                float u=(index%5-2)*(index<5?4.65f:3.1f),v=index<5?3.5f:-3.5f;
                pos={u*cosf(cam.yaw)+v*sinf(cam.yaw),0,v*cosf(cam.yaw)-u*sinf(cam.yaw)};
            }
            auto col=colors[closer?(index*3+1)%8:i%8];
            Brick part{int16_t(pos.x-p.w/2),int16_t(pos.z-p.d/2),uint8_t(i),0,0,true,true,col};
            profileInstances(part,1,[&](Instance inst) {
                inst.position.x+=pos.x-part.x-p.w*.5f;inst.position.z+=pos.z-part.z-p.d*.5f;
                objects[cylinder(p.profile)?Barrel:Box].push_back(inst);
            });
            for(int u=0;u<p.w;++u) for(int v=0;v<p.d;++v)
                if(studAt(part,part.x+u,part.z+v)) objects[Peg].push_back({{pos.x+u-(p.w-1)*.5f,0,pos.z+v-(p.d-1)*.5f},col,1,1,0,1});
            ++stats.detailed;
        }
        return;
    }
    Frustum frustum(matrix);
    float scale=lodScales[settings.quality],focal=viewportHeight*.8660254f;
    const int density=settings.trees?settings.density:0;
    const float limit=settings.studRadiusLimit();
    const float cap=float(settings.structureLimit());
    // Haze has reached the exact sky colour by 0.97 R. Include half a
    // stud for rounding, use the full AABB including tall trees/edits.
    const float horizon2=std::pow(.97f*settings.localDistance()+.5f,2.f);
    auto beyond=[&](Area a) {
        float x=cam.eye.x-std::clamp(cam.eye.x,a.low.x,a.high.x);
        float y=cam.eye.y-std::clamp(cam.eye.y,a.low.y,a.high.y);
        float z=cam.eye.z-std::clamp(cam.eye.z,a.low.z,a.high.z);
        return x*x+y*y+z*z>horizon2;
    };
    using Clock=std::chrono::steady_clock;
    auto ms=[](Clock::time_point t){return std::chrono::duration<double,std::milli>(Clock::now()-t).count();};
        auto submitStud=[&](Vec p,uint32_t color,float weight,const Plane* cuts,int cutCount) {
            float ux=p.x-cam.eye.x,uy=p.y+.1f-cam.eye.y,uz=p.z-cam.eye.z;
            float d2=ux*ux+uy*uy+uz*uz;
            if(d2>=limit*limit) return;
            bool outside=false;
            for(int j=0;j<cutCount;++j) {
                auto& plane=cuts[j];
                if(plane.x*p.x+plane.y*(p.y+.1f)+plane.z*p.z+plane.w<0) {outside=true;break;}
            }
            if(outside) return;
            float d=sqrtf(d2);
            auto detail=studLOD(d,uy/std::max(d,.001f),focal,scale,limit);
            if(detail.relief<.008f) return;
            if(settings.studs==Polygon || d<.72f) detail.mesh=1;
            else if(settings.studs==Analytic) detail.mesh=0;
            Instance in{p,color,detail.mesh,detail.relief,0,weight};
            if(detail.mesh>0) objects[detail.mesh==1 && weight==1?Peg:FadePeg].push_back(in);
            if(detail.mesh<1) objects[Cylinder].push_back(in);
        };
    auto look=cam.forward();
    bool reverseX=(settings.grid&4) && look.x<0,reverseZ=(settings.grid&4) && look.z<0;
    bool hide=settings.cull && settings.occlusion && !settings.legacy;
    auto startVis=Clock::now();
    if(hide) visibility.prepare(w,volume,cam,aspect,density);
    stats.sealed=hide && visibility.sealed;
    receive(w);
    predict(w,cam,previous,settings,aspect,focal);
    // A proven enclosure bounds all possible rays (also behind the
    // observer). Include owners up to one page away for overhanging trees
    // and crossing user parts. Unknown/open chambers use the normal path.
    int firstX=0,lastX=tiles,firstZ=0,lastZ=tiles;
    if(stats.sealed) {
        auto box=visibility.enclosure();
        auto tile=[](float x){return int(floorf((x+half)/tileSize));};
        firstX=std::max(0,tile(box.low.x)-1);lastX=std::min(tiles,tile(box.high.x)+2);
        firstZ=std::max(0,tile(box.low.z)-1);lastZ=std::min(tiles,tile(box.high.z)+2);
        pageMap.fill(1);
        for(int z=firstZ;z<lastZ;++z)
            std::fill_n(pageMap.begin()+z*tiles+firstX,lastX-firstX,uint8_t(0));
        stats.hidden=tiles*tiles-(lastX-firstX)*(lastZ-firstZ);
    }
    // Index column groups once, including all deep edits and high builds.
    // Order remains front-to-back as in the original page traversal.
    for(int i=0;i<int(blocks.size()) && settings.cull && !settings.legacy;++i) {
        if(stats.sealed) {
            int x=i%blockCount*blockSide,z=i/blockCount*blockSide;
            if(x>=lastX || x+blockSide<=firstX || z>=lastZ || z+blockSide<=firstZ) {
                ++stats.blocksSkipped;
                continue;
            }
        }
        auto& block=blocks[i];
        auto stamp=volume?volume->blockVersion(i):0;
        if(block.stamp!=stamp) {
            block.stamp=stamp;
            int x=i%blockCount*blockSide,z=i/blockCount*blockSide;
            float left=float(x*tileSize-half),back=float(z*tileSize-half);
            Area bounds{{left-32,1.e9f,back-32},{left+blockSide*tileSize+32,-1.e9f,back+blockSide*tileSize+32}};
            auto include=[&](Bounds b) {
                bounds.low.y=std::min(bounds.low.y,b.low-.5f);
                bounds.high.y=std::max(bounds.high.y,b.high+.5f);
            };
            for(int j=z;j<z+blockSide;++j) for(int h=x;h<x+blockSide;++h) {
                int k=j*tiles+h;
                if(!volume || !volume->exact(k)) include(w.construction.pages[k].extent);
                if(volume && volume->tracked(k)) for(auto& m:volume->meshes(k)) include(m.extent);
            }
            block.area=bounds;
        }
        block.state=(block.area.high.y<block.area.low.y || !frustum.visible(block.area) ||
                     beyond(block.area))?0:
                     hide && visibility.hidden(block.area)?1:2;
        if(block.state<2) ++stats.blocksSkipped;
    }
    stats.visibilityMs=ms(startVis);
    static_assert(volumeLevels==levels);
    auto submitVolume=[&](int l,const EditGeometry* m,float weight) {
        edited.push_back(m);weights.push_back({weight,float(1<<l)});
        int count=int(m->boxes.size());
        stats.submittedBoxes+=count;stats.bodies[l]+=count;++stats.bands[l];
        if(l==0) stats.detailed+=count;else stats.shells+=count;
    };
    if(reverseX) {std::swap(firstX,lastX);firstX=tiles-firstX;lastX=tiles-lastX;}
    if(reverseZ) {std::swap(firstZ,lastZ);firstZ=tiles-firstZ;lastZ=tiles-lastZ;}
    for(int iz=firstZ;iz<lastZ;++iz) for(int ix=firstX;ix<lastX;++ix) {
        int tx=reverseX?tiles-1-ix:ix,tz=reverseZ?tiles-1-iz:iz;
        float x=float(tx*tileSize-half),z=float(tz*tileSize-half);
        int key=tz*tiles+tx;
        if(settings.cull && !settings.legacy) {
            int state=blocks[blockOf(key)].state;
            if(state<2) {
                int n=std::min(lastX-ix,blockSide-ix%blockSide);
                if(state==1) {
                    stats.hidden+=n;
                    std::fill_n(pageMap.begin()+key-(reverseX?n-1:0),n,uint8_t(1));
                } else stats.rejected+=n;
                ix+=n-1;continue;
            }
        }
        ++stats.visited;
        // The shader reaches the exact sky colour before this conservative
        // bound, even for crowns and player constructions crossing a page.
        float rx=std::max(0.f,fabsf(cam.eye.x-x-tileSize*.5f)-tileSize*.5f-24);
        float rz=std::max(0.f,fabsf(cam.eye.z-z-tileSize*.5f)-tileSize*.5f-24);
        if(rx*rx+rz*rz>settings.localDistance()*settings.localDistance()) {++stats.rejected;continue;}
        auto accept=[&](Area a) {
            if(!settings.cull) return true;
            if(!frustum.visible(a) || beyond(a)) return false;
            if(hide && visibility.hidden(a)) {
                if(!pageMap[key]) pageMap[key]=1;
                return false;
            }
            return true;
        };
        auto sent=[&](int l) {
            if(pageMap[key]<2) {++stats.tilesVisible;pageMap[key]=uint8_t(2+l);}
            else pageMap[key]=std::min(pageMap[key],uint8_t(2+l));
        };
        auto finishPage=[&] {
            stats.hidden+=pageMap[key]==1;
            stats.rejected+=pageMap[key]==0;
        };
        if(volume && volume->tracked(key)) {
            for(const auto& mesh:volume->meshes(key)) {
                Area a{{mesh.x0,mesh.extent.low,mesh.z0},{mesh.x1,mesh.extent.high,mesh.z1}};
                if(settings.legacy) {
                    if(settings.cull && !frustum.visible(x,z,mesh.extent,24)) continue;
                } else {
                    if(hide && !volume->reachable(mesh,visibility.chamberId)) {
                        if(!pageMap[key]) pageMap[key]=1;
                        continue;
                    }
                    if(!accept(a)) continue;
                }
                float dx=cam.eye.x-std::clamp(cam.eye.x,mesh.x0,mesh.x1);
                float dz=cam.eye.z-std::clamp(cam.eye.z,mesh.z0,mesh.z1);
                if(settings.legacy) {
                    dx=cam.eye.x-std::clamp(cam.eye.x,x-24,x+tileSize+24);
                    dz=cam.eye.z-std::clamp(cam.eye.z,z-24,z+tileSize+24);
                }
                float dy=cam.eye.y-std::clamp(cam.eye.y,mesh.extent.low,mesh.extent.high);
                float distance=sqrtf(dx*dx+dy*dy+dz*dz);
                stats.sourceBoxes+=int(mesh.boxes.size());
                auto choice=settings.volumeLod && !settings.legacy?
                    chooseVolumeLod(distance,focal,scale*settings.terrainRange*.01f,
                        std::max({76.f,limit,settings.brickRadiusLimit()*.8f})):VolumeChoice{0,0};
                auto low=mesh.tier(choice.level);
                auto high=choice.fade>0?mesh.tier(choice.level+1):low;
                auto send=[&](int level,const EditGeometry* geo,float weight) {
                    if(!geo->boxes.empty()) submitVolume(level,geo,weight);

                };
                for(auto& b:mesh.shaped) {
                    if(settings.cull && !settings.legacy) {
                        Area shape{{float(b.x),b.bottom()*plate,float(b.z)},
                                   {float(b.x+b.width()),b.top*plate,float(b.z+b.length())}};
                        if(!frustum.visible(shape) || beyond(shape) || (hide && visibility.hidden(shape))) continue;
                    }
                    profileInstances(b,1,[&](Instance i){objects[cylinder(parts[b.type].profile)?Barrel:Box].push_back(i);});
                }
                if(low==high) send(choice.level,low,1);
                else {send(choice.level,low,1-choice.fade);send(choice.level+1,high,choice.fade-1);}
                sent(choice.level);
                if(settings.volumes() && distance<limit) {
                    auto t=Clock::now();
                    for(auto& stud:mesh.studs) submitStud({stud.x+.5f,stud.top*plate,stud.z+.5f},
                        stud.rgba,1,frustum.planes,settings.cull?6:0);
                    stats.studMs+=ms(t);
                }
            }
            if(volume->exact(key)) {finishPage();continue;} // Never submit the old height field, canopy proxy or GPU stud map over a cut.
        }
        const auto& region=w.construction.pages[key];
        auto bounds=density?region.extent:w.bounds[key];
        float margin=density?float(region.margin):0;
        if(!accept({{x-margin,bounds.low,z-margin},{x+tileSize+margin,bounds.high,z+tileSize+margin}})) {
            finishPage();continue;
        }
        float dx=x+tileSize*.5f-cam.eye.x,dz=z+tileSize*.5f-cam.eye.z;
        float dy=cam.eye.y-std::clamp(cam.eye.y,region.extent.low,region.extent.high);
        float distance=sqrtf(dx*dx+dy*dy+dz*dz);
        auto plan=settings.adaptive()?&w.terrainError[key]:nullptr;
        const auto [coverage,morph,lod]=plan?projectedLOD(settings,*plan,distance,focal):pageLOD(settings,distance);
        sent(lod);
        bool edge=settings.cull && distance+32.f+margin*2>.97f*settings.localDistance();
        if(settings.cull && !edge && (w.roofMask[key] || !region.owned.empty())) {
            for(auto p:frustum.planes) {
                if(p.x*(x+(p.x<0?tileSize+margin:-margin))+p.y*(p.y<0?bounds.high:bounds.low)
                    +p.z*(z+(p.z<0?tileSize+margin:-margin))+p.w<0) {edge=true;break;}
            }
        }
        // The owner bounds also contain tall trees. Do not send terrain
        // or dispatch 1024 stud threads just because a crown is visible.
        auto ground=w.bounds[key];
        Area bed{{x,ground.low,z},{x+tileSize,ground.high,z+tileSize}};
        bool groundVisible=!settings.cull || !density || region.owned.empty() ||
            ((!edge || (frustum.visible(bed) && !beyond(bed))) && (!hide || !visibility.hidden(bed)));
        if(groundVisible) terrainPatches(x,z,{coverage,morph,lod},w.roofMask[key],w.roofQuads[key],w.caves[key]!=0,
            [&](int bucket,Patch patch) {
                if(edge && patch.stride<=-subPatch) {
                    float width=(int(-patch.stride)&quarterPatch)?4.f:8.f;
                    Area cell{{patch.x,bounds.low,patch.z},{patch.x+width,bounds.high,patch.z+width}};
                    if(!frustum.visible(cell) || beyond(cell)) return;
                }
                masked[bucket]|=coverage>0;
                grids[bucket].push_back(patch);
            },plan);
        // Every structure shares its owner's coverage, terrace level, morph
        // and raster target. A manual horizon affects only the distant copy.
        if(density && (!cap || distance<cap)) for(int id:region.owned) {
            const auto& site=w.construction.sites[id];
            if(site.threshold>density) continue;
            const auto& m=w.construction.models[site.model];
            ++stats.treeCounts[coverage>=.5f?0:lod<2?1:2];
            if(coverage==1) continue;
            const auto& root=m.parts.bricks.front();
            int groundLimit=shelfLimit(w.roofMask[key],site.x+root.x+half-tx*tileSize,
                                       site.z+root.z+half-tz*tileSize,plan);
            float y=std::lerp(float(site.anchor[std::min(lod,groundLimit)]),
                              float(site.anchor[std::min(lod+1,groundLimit)]),morph)*plate;
            if(edge || (hide && visibility.active)) {
                Area tree{{float(site.x+m.x0),y-plate,float(site.z+m.z0)},
                          {float(site.x+m.x1),y+m.height*plate+.2f,float(site.z+m.z1)}};
                if((edge && (!frustum.visible(tree) || beyond(tree))) || (hide && visibility.hidden(tree))) continue;
            }
            float horizon=cap?1-smooth(std::max(cap*.89f,cap-80.f),cap,distance):1;
            bool small=settings.farScale<100 && lod>=2;
            int strideCode=int((16<<lod)*(1+morph)+.5f);
            auto submit=[&](int level,float weight) {
                if(weight==0) return;
                for(auto inst:m.proxy[level]) {
                    auto& p=inst.position;
                    p.x+=site.x;p.z+=site.z;
                    if((lod || morph>0) && fabsf(p.y-inst.depth)<.01f) inst.depth+=plate;
                    p.y+=y;
                    float u=inst.width*.5f,v=inst.length*.5f;
                    unsigned mask=(cam.eye.x<p.x-u)|((cam.eye.x>p.x+u)<<1)|
                        ((cam.eye.y<p.y-inst.depth)<<2)|((cam.eye.y>p.y)<<3)|
                        ((cam.eye.z<p.z-v)<<4)|((cam.eye.z>p.z+v)<<5);
                    if(!mask) continue;
                    bool compact=inst.flags==1;
                    inst.flags=weight;
                    // Upper bits store terrace stride for F3 and the raster target.
                    inst.length+=float(32*(strideCode+(small?512:0)));
                    int batch=weight==1?Box:FadeBox;
                    if(settings.faces && compact) {
                        auto code=faceTable[mask];
                        inst.width+=code.extra;
                        batch=(weight==1?Faces:FadeFaces)+code.bucket;
                    }
                    objects[batch+(small?nativeCount:0)].push_back(inst);
                }
            };
            // Partition the same ordered MSAA samples as GridPS. Negative
            // coverage complements an interval, including during horizon fade.
            // The trunk must follow the actual support mip, but the
            // silhouette budget is independent of the terrain beneath it.
            int modelLevel=lod;
            float fade=morph;
            if(plan && coverage==0) {
                float extent=std::max(float(std::max(m.x1-m.x0,m.z1-m.z0)),m.height*plate);
                float size=extent*std::min(focal,650.f)*scale;
                float last=std::max(settings.brickRadiusLimit(),settings.volumes()?limit+32.f:0.f);
                modelLevel=0;fade=0;
                for(float target:{78.f,42.f,21.f,10.f}) {
                    float stop=std::max(last+18.f,size/target);
                    if(distance<stop) {
                        fade=smooth(std::max(last,stop*.88f),stop,distance);
                        break;
                    }
                    last=stop;++modelLevel;
                }
            }
            if(coverage>0) submit(0,-coverage);
            else if(fade>0 && fade<1 && horizon==1) {
                submit(modelLevel,1-fade);submit(modelLevel+1,fade-1);
            } else if(fade>0 && fade<1) {
                // Both copies fade by area; use the two ends of the mask.
                submit(modelLevel,(1-fade)*horizon);
                submit(modelLevel+1,-(1-fade*horizon));
            } else submit(modelLevel+(fade==1),horizon);
        }
        const bool needStuds=settings.volumes() && distance<limit+23.f+1.415f*margin;
        if(!needStuds && coverage<=0) continue;
        // Test only the planes intersecting this tile. Plane extents are fixed
        // for every stud, so precompute them once for the whole chunk.
        Plane cuts[6];
        int cutCount=0;
        if(settings.cull) for(auto p:frustum.planes) {
            if(p.x*(x+(p.x<0?tileSize+margin:-margin))+p.y*(p.y<0?bounds.high:bounds.low)
              +p.z*(z+(p.z<0?tileSize+margin:-margin))+p.w>=0) continue;
            p.w+=.34f*(fabsf(p.x)+fabsf(p.y)+fabsf(p.z));
            cuts[cutCount++]=p;
        }
        const int page=tz*tileSize*span+tx*tileSize;
        const bool compute=settings.compute && settings.studs==Auto;
        const Region* built=nullptr;
        const std::vector<Stud>* under=nullptr;
        if(coverage>0) {
            auto [it,inserted]=cache.try_emplace(key);
            auto& entry=it->second;
            bool prepared=!inserted && entry.density<0;
            bool changed=entry.density>=0 && entry.density!=density && std::any_of(region.touching.begin(),region.touching.end(),[&](int id){
                int required=w.construction.sites[id].threshold;
                return (required<=density)!=(required<=entry.density);
            });
            if(inserted || changed || prepared) {
                auto t=Clock::now();
                if(prepared) {
                    w.finishRegion(tx,tz,density,entry.region,false);
                    ++stats.prepared;
                } else w.buildRegion(tx,tz,density,entry.region,false);
                entry.under.clear();
                auto& local=entry.region.chunk;
                auto masks=exteriorFaces(local,entry.region.groundParts);
                auto& surfaces=entry.surfaces;
                surfaces.clear();
                surfaces.reserve(local.bricks.size());
                for(unsigned j=0;j<local.bricks.size();++j) {
                    const auto& b=local.bricks[j];
                    if(!b.visible) continue;
                    surfaces.push_back({float(b.x),b.bottom()*plate,float(b.z),
                        float(b.x+b.width()),b.top*plate,float(b.z+b.length()),j,masks[j]});
                }
                for(size_t j=0;j<entry.region.groundStuds;++j) {
                    auto& p=entry.region.chunk.studs[j];
                    if(w.surfacePlates(page+p.z*span+p.x)!=p.top) entry.under.push_back(p);
                }
                stats.buildMs+=ms(t);
                ++stats.built;
            } else if(entry.outside) ++stats.restored;
            entry.outside=false;
            entry.density=density;
            under=&entry.under;
            built=&entry.region;
            auto chunk=&built->chunk;
            entry.frame=frame;
            auto& bodies=objects[coverage<1?FadeBox:Box];
            // The six local bounds are immutable even across rebases.
            // Test facing before the more expensive per-piece frustum cuts.
            float ex=cam.eye.x-x,ey=cam.eye.y,ez=cam.eye.z-z;
            int faceBatch=coverage<1?FadeFaces:Faces;
            for(auto& q:entry.surfaces) {
                const auto& b=chunk->bricks[q.index];
                auto& part=parts[b.type];
                unsigned mask=0;
                if(settings.faces && part.solidBox) {
                    mask=(ex<q.x)|((ex>q.X)<<1)|((ey<q.y)<<2)|((ey>q.Y)<<3)|
                         ((ez<q.z)<<4)|((ez>q.Z)<<5);
                    if(settings.faces==2) mask&=q.mask;
                    if(!mask) continue;
                }
                bool visible=true;
                for(int j=0;j<cutCount;++j) {
                    auto p=cuts[j];
                    if(p.x*(x+(p.x>0?q.X:q.x))+p.y*(p.y>0?q.Y:q.y)+
                       p.z*(z+(p.z>0?q.Z:q.z))+p.w<0) {visible=false;break;}
                }
                if(!visible) continue;
                if(mask) {
                    auto code=faceTable[mask];
                    Vec pos{x+(q.x+q.X)*.5f,q.Y,z+(q.z+q.Z)*.5f};
                    // Preserve the stud-free top material also in FaceVS.
                    objects[faceBatch+code.bucket].push_back({pos,b.rgba,
                        q.X-q.x+code.extra,q.Z-q.z,part.profile==Tile?-9.f:part.height(),coverage});
                } else if(!part.solidBox && part.profile==Classic) {
                    drawForm(b,[&](Instance inst){
                        inst.position.x+=x;inst.position.z+=z;inst.flags=coverage;bodies.push_back(inst);
                    });
                } else {
                    profileInstances(b,coverage,[&](Instance inst){
                        inst.position.x+=x;inst.position.z+=z;
                        if(cylinder(part.profile)) objects[coverage<1?FadeBarrel:Barrel].push_back(inst);
                        else bodies.push_back(inst);
                    });
                }
                if(coverage==1) ++stats.detailed;
                else ++stats.shells;
            }
        }
        if(!needStuds) continue;
        auto t=Clock::now();
        auto emit=[&](const Stud& stud,float weight){
            submitStud({x+stud.x+.5f,stud.top*plate,z+stud.z+.5f},stud.rgba,weight,cuts,cutCount);
        };
        // Top studs persist through the body transition. Only studs below a
        // projecting lip need the same mask as the brick underneath it.
        if(compute) {
            if(groundVisible) studTiles.emplace_back(x,z);
            if(under) for(auto& p:*under) emit(p,coverage);
        } else if(built) {
            for(size_t j=0;j<built->groundStuds;++j) {
                auto& p=built->chunk.studs[j];
                emit(p,coverage==1 || w.surfacePlates(page+p.z*span+p.x)==p.top?1.f:coverage);
            }
        } else {
            for(int j=0;j<tileSize;++j) for(int i=0;i<tileSize;++i) {
                int k=page+j*span+i;
                int occupied=w.construction.covered[k];
                if(occupied==255 || (occupied && occupied<=density)) continue;
                emit({int16_t(i),int16_t(j),int16_t(w.surfacePlates(k)),w.colors[k]},1);
            }
        }
        // A height field stores only one surface. Additional exposed studs
        // use the same path as undercuts, even when only a 1:1 shell remains.
        if(built) {
            for(size_t j=built->groundStuds;j<built->chunk.studs.size();++j)
                emit(built->chunk.studs[j],1);
        } else if(density) for(int id:region.owned) {
            const auto& p=w.construction.sites[id];
            if(p.threshold>density) continue;
            for(auto stud:w.construction.models[p.model].parts.studs) {
                stud.x+=int16_t(p.x+half-tx*tileSize);stud.z+=int16_t(p.z+half-tz*tileSize);
                stud.top+=int16_t(p.base);
                emit(stud,1);
            }
        }
        stats.studMs+=ms(t);
    }
    if(settings.grid&2) for(int i=0;i<gridBuckets;++i) if(masked[i]) {
        auto& g=grids[i];
        auto mid=std::partition(g.begin(),g.end(),[](auto p){return p.coverage>0;});
        maskedCount[i]=unsigned(mid-g.begin());
    }
    // A turn in place must not invalidate nearby brick meshes. Retain
    // visited tiles in a disc, including a one-tile movement margin.
    const float keep=settings.brickRadiusLimit()+tileSize;
    // A cut or fast reversal can leave the entire previous view outside
    // the disc. Keep a small, byte-bounded LRU of completed pages there.
    // These are pristine only. Exact edits take precedence above.
    cold.clear();
    size_t bytes=0;
    for(auto it=cache.begin();it!=cache.end();) {
        auto& e=it->second;
        float dx=(it->first%tiles+.5f)*tileSize-half-cam.eye.x;
        float dz=(it->first/tiles+.5f)*tileSize-half-cam.eye.z;
        if(e.density<0) {
            if(frame-e.frame>16) {it=cache.erase(it);continue;}
        } else if(e.frame!=frame && dx*dx+dz*dz>keep*keep) {
            e.outside=true;
            bytes+=e.bytes();
            cold.emplace_back(e.frame,it->first);
        }
        ++it;
    }
    constexpr size_t budget=8u*1024*1024;
    if(bytes>budget || cold.size()>48 || cache.size()>240) {
        std::sort(cold.begin(),cold.end());
        size_t remaining=cold.size();
        for(auto [unused,k]:cold) {
            if(bytes<=budget && remaining<=48 && cache.size()<=240) break;
            auto it=cache.find(k);
            bytes-=it->second.bytes();
            cache.erase(it);
            --remaining;
        }
    }
    stats.cached=int(cache.size());
    ready=true;snapshot=stats;
}
}
