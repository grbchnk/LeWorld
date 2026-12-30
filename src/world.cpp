#include "generator.hpp"
#include <thread>
#include <atomic>
#ifdef _WIN32
#include <windows.h>
#elif defined(__linux__)
#include <sched.h>
#endif
#include <bit>
#include <limits>
#include <stdexcept>

namespace lw {
namespace {
using namespace terrain;
template<class F> void parallelRows(int length,bool streaming,F fn) {
    int threads=int(std::thread::hardware_concurrency());
    int available=threads;
    // Respect a restricted process affinity. hardware_concurrency() can
    // report all host CPUs when a laptop or VM grants only a subset.
#ifdef _WIN32
    DWORD_PTR mask=0,system=0;
    if(GetProcessAffinityMask(GetCurrentProcess(),&mask,&system) && mask)
        available=std::popcount(mask);
#elif defined(__linux__)
    cpu_set_t mask;
    if(sched_getaffinity(0,sizeof(mask),&mask)==0) available=CPU_COUNT(&mask);
#endif
    int count=std::clamp(std::min(available,threads-(streaming?2:1)),1,6);
    // A one-worker shift already runs on the low-priority streaming thread.
    if(count==1) {fn(0,length);return;}
    std::atomic<int> next{0};
    // A north/south shift otherwise gives one worker the entire new strip.
    int grain=length==tiles?1:8;
    std::vector<std::jthread> pool;
    for(int i=0;i<count;++i) pool.emplace_back([&]{
#ifdef _WIN32
        if(streaming) SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
#endif
        for(;;) {
            int a=next.fetch_add(grain,std::memory_order_relaxed);
            if(a>=length) break;
            fn(a,std::min(length,a+grain));
        }
    });
}
} // namespace

namespace {
Origin findLand(uint32_t seed) {
    // Look for support on the unmodified terrain. The first candidate can
    // be on any continent and in any biome. Never flatten a spawn area.
    for(int r=0;r<=64;++r) for(int j=-r;j<=r;++j) for(int i=-r;i<=r;++i) {
        if(std::max(std::abs(i),std::abs(j))!=r) continue;
        int x=i*shiftSize,z=j*shiftSize;
        for(int v=-96;v<=96;v+=32) for(int u=-96;u<=96;u+=32) {
            if(sample(x+u+1,z+v+1,seed).cell.levels>seaLevel+8) return {x,z};
        }
    }
    return {};
}
}
World::World(uint32_t s):World(s,findLand(s)) {}
World::World(uint32_t s,Origin offset,const World* previous):
    field(pitch*pitch),seed(s),fringe(2*halo*(pitch+side)),
    origin(offset),vaults(side*side),caves(tiles*tiles),tintPages(tiles*tiles),terrainError(tiles*tiles),roofQuads(tiles*tiles),roofMask(tiles*tiles),
    colors(span*span),heights(span*span),
    filledBelow(tiles*tiles),bounds(tiles*tiles) {
    if(previous && ((offset.x-previous->origin.x)%shiftSize || (offset.z-previous->origin.z)%shiftSize || previous->seedValue()!=s || std::abs(offset.x-previous->origin.x)>=span ||
        std::abs(offset.z-previous->origin.z)>=span)) previous=nullptr;
    construction.covered.resize(span*span);
    generate(previous?int(offset.x-previous->origin.x):span,previous?int(offset.z-previous->origin.z):span,previous);
}

void World::refill(Origin offset,const World& previous) {
    auto dx=offset.x-previous.origin.x,dz=offset.z-previous.origin.z;
    if(this==&previous || previous.seed!=seed || std::abs(dx)>shiftSize || std::abs(dz)>shiftSize ||
       dx%shiftSize || dz%shiftSize) throw std::logic_error("Invalid streaming window");
    // generate overwrites every field, fringe, page, stud and mip, either
    // from previous or from the new border. The sparse scene indices are
    // append-only during generation and need a fresh set of defaults.
    origin=offset;
    terrainPeak=0;
    construction.sites.clear();
    construction.pages.clear();
    generate(int(dx),int(dz),&previous);
}

void World::generate(int dx,int dz,const World* previous) {
    // Shift only whole plots and pages. Reuse the overlap without mutating
    // anything the current frame may be reading.
    const int sx=dx/step,sz=dz/step;
    parallelRows(pitch,previous!=nullptr,[&](int a,int b){
        const int start=std::max(0,-sx),end=std::min(side,side-sx);
        for(int j=a-halo;j<b-halo;++j) for(int i=-halo;i<side+halo;++i) {
            // The common interior needs no per-sample clamping, branching
            // or fringe conversion. The halo still follows the scalar path.
            if(i==start && previous && unsigned(j)<side && unsigned(j+sz)<side) {
                int at=(j+halo)*pitch+i+halo;
                std::copy_n(previous->field.data()+at+sz*pitch+sx,end-start,field.data()+at);
                std::copy_n(previous->vaults.data()+(j+sz)*side+i+sx,end-start,vaults.data()+j*side+i);
                i=end-1;
                continue;
            }
            int k=(j+halo)*pitch+i+halo;
            bool reuse=previous && unsigned(i+sx+halo)<pitch && unsigned(j+sz+halo)<pitch;
            Vault gap;
            if(reuse) {
                field[k]=previous->at(i+sx,j+sz);gap=previous->expandedVault(i+sx,j+sz);
            } else {
                auto p=sample(origin.x+i*step+1-half,origin.z+j*step+1-half,seed);
                field[k]=p.cell;gap=p.vault;
            }
            if(unsigned(i)<side && unsigned(j)<side) {
                vaults[j*side+i]=gap;
            } else fringe[rimIndex(i,j)]=gap;
        }
    });
    parallelRows(side,previous!=nullptr,[&](int a,int b){
        for(int j=a;j<b;++j) for(int i=0;i<side;++i) {
            if(previous && i==std::max(0,-sx) && unsigned(j+sz)<side) {
                i=std::min(side,side-sx)-1;
                continue;
            }
            auto& current=field[(j+halo)*pitch+i+halo];
            float h=current.height(),ao=0,shadow=0;
            for(int k:{1,3,9}) {
                for(float y:{at(i-k,j).height(),at(i+k,j).height(),at(i,j-k).height(),at(i,j+k).height()})
                    ao+=std::clamp((y-h)/(step*k),0.f,1.f);
            }
            for(int k:{1,2,3,5,8,12,18})
                shadow=std::max(shadow,(at(i-k,j+k).height()-h-k*step*1.15f)/(1+k*.35f));
            current.light=uint8_t(255*std::max(.48f,1-ao*.038f-.29f*std::min(shadow,1.f)));
        }
    });
    if(previous) {
        int left=std::max(0,-dx),right=std::min(span,span-dx);
        for(int j=std::max(0,-dz);j<std::min(span,span-dz);++j) {
            int k=j*span+left,old=k+dz*span+dx;
            auto copy=[&](auto& dst,const auto& src){std::copy_n(src.data()+old,right-left,dst.data()+k);};
            copy(colors,previous->colors);copy(heights,previous->heights);copy(construction.covered,previous->construction.covered);
        }
    }
    parallelRows(tiles,previous!=nullptr,[&](int a,int b){
        // This batch owns its buffers. The MinGW POSIX runtime can free its
        // emulated TLS before running C++ destructors on worker exit.
        Chunk scratch;
        for(int j=a;j<b;++j) for(int i=0;i<tiles;++i) {
            int k=j*tiles+i,u=i+dx/tileSize,v=j+dz/tileSize;
            if(previous && u>=0 && u<tiles && v>=0 && v<tiles) {
                int old=v*tiles+u;
                bounds[k]=previous->bounds[old];filledBelow[k]=previous->filledBelow[old];
                roofMask[k]=previous->roofMask[old];
                terrainError[k]=previous->terrainError[old];
                roofQuads[k]=previous->roofQuads[old];
                tintPages[k]=previous->tintPages[old];
                caves[k]=previous->caves[old];
            } else bakePage(i,j,scratch);
        }
    });
    for(auto b:bounds) terrainPeak=std::max(terrainPeak,b.high);
    if(previous) construction.models=previous->construction.models;
    generateForest(previous);
    indexConstruction();
}

VaultTint World::tintAt(int i,int j) const {
    if(unsigned(i)>=side || unsigned(j)>=side) return {};
    const auto& page=tintPages[(j/cells)*tiles+i/cells];
    if(!page) return {};
    unsigned index=(j%cells)*cells+i%cells,word=index/32;
    uint32_t bit=1u<<(index%32);
    if(!(page->mask[word]&bit)) return {};
    return page->colors[page->start[word]+std::popcount(page->mask[word]&(bit-1))];
}

// The header is addressed in local window coordinates, unlike vaultMap.
// Each uint2 is {coverage of two rows, offset to the first pair of dyes}.
// Keep the layout identical to cavityDye in scene.hlsl.
std::vector<VaultTint> World::tintAtlas() const {
    static_assert(tiles==80 && cells==16 && sizeof(VaultTint)==8);
    const size_t header=tintPages.size()*8;
    size_t total=header;
    for(const auto& p:tintPages) if(p) total+=p->colors.size();
    std::vector<VaultTint> atlas((total+atlasWidth-1)/atlasWidth*atlasWidth);
    size_t pos=header;
    for(size_t i=0;i<tintPages.size();++i) if(const auto& p=tintPages[i]) {
        for(unsigned j=0;j<8;++j) atlas[i*8+j]={p->mask[j],uint32_t(pos+p->start[j])};
        std::copy(p->colors.begin(),p->colors.end(),atlas.begin()+pos);
        pos+=p->colors.size();
    }
    return atlas;
}

void World::bakePage(int tx,int tz,Chunk& scratch) {
    pack<true>(tx,tz,scratch,this);
    // Compute once per NEW page in the parallel bake, never on a camera
    // change. Mirror construction.cpp integer filtering and HLSL round-even.
    int key=tz*tiles+tx;
    auto& error=terrainError[key];
    error={};
    struct CellRange {int value,lo,hi;};
    CellRange ranges[tileSize*tileSize];
    for(int z=0;z<tileSize;++z) for(int x=0;x<tileSize;++x) {
        int h=surfacePlates((tz*tileSize+z)*span+tx*tileSize+x);
        ranges[z*tileSize+x]={h*64,h,h};
    }
    int n=tileSize;
    uint16_t uneven=0;
    for(auto& peak:error.peak) {
        for(int z=0;z<n;z+=2) for(int x=0;x<n;x+=2) {
            auto a=ranges[z*n+x],b=ranges[z*n+x+1],c=ranges[(z+1)*n+x],d=ranges[(z+1)*n+x+1];
            int value=(a.value+b.value+c.value+d.value+2)/4;
            int lo=std::min({a.lo,b.lo,c.lo,d.lo}),hi=std::max({a.hi,b.hi,c.hi,d.hi});
            int h=(value+31+((value>>6)&1))>>6;
            peak=uint16_t(std::max({int(peak),hi-h,h-lo}));
            if(n==16 || n==8) {
                // In mixed pages transitions can stop per shelf. Avoid
                // smoothing a tall cliff into a neighbouring 8x8 terrace.
                int shift=n==16?2:1;
                auto bit=uint16_t(1u<<(4*(z>>shift)+(x>>shift)));
                int delta=std::max({a.value,b.value,c.value,d.value})-
                          std::min({a.value,b.value,c.value,d.value});
                if(n==16 && delta>6*64) uneven|=bit;
                if(n==8 && delta>8*64) error.sharp|=bit;
            }
            ranges[(z/2)*(n/2)+x/2]={value,lo,hi};
        }
        n/=2;
    }
    // Never use a representative sample to decide whether a vault exists.
    // The four source intervals must agree on occupancy, overlap and differ
    // by at most one course. Keep mixed portals at their authored pitch.
    for(unsigned m=roofMask[key]&~uneven;m;m&=m-1) {
        int k=std::countr_zero(m);
        bool safe=true;
        for(int q=0;q<4 && safe;++q) {
            int x=tx*cells+4*(k%4)+2*(q%2),z=tz*cells+4*(k/4)+2*(q/2);
            auto v=vault(x+1,z+1);
            int floor=v.floor,ceiling=v.ceiling;
            for(int j=z;j<z+2;++j) for(int i=x;i<x+2;++i) {
                auto p=vault(i,j);
                if(bool(p.ceiling)!=bool(v.ceiling) || abs(p.floor-v.floor)>3 ||
                   abs(p.ceiling-v.ceiling)>3) safe=false;
                floor=std::max(floor,int(p.floor));
                ceiling=std::min(ceiling,int(p.ceiling));
            }
            if(v.ceiling && floor>=ceiling) safe=false;
        }
        if(safe) error.coarseVault|=uint16_t(1u<<k);
    }
}
void World::build(int tx,int tz,Chunk& chunk) const {
    pack<false>(tx,tz,chunk,nullptr);
}
template<bool preview>
static void packTerrain(int tx,int tz,Chunk& chunk,World* output,Origin origin,uint32_t seed,
                        auto at,auto expandedVault) {
    using TintPage=World::TintPage;
    // All tests below use integer elevations in plates. The coarse height map
    // guides the packer but does not impose a two-stud footprint on any course.
    constexpr int n=tileSize, stride=n+2;
    static_assert(n==32);
    const int ox=tx*n,oz=tz*n;
    const int64_t wx=origin.x+ox-half,wz=origin.z+oz-half;
    const uint32_t salt=hash(wx/n,wz/n,seed+775);
    chunk.bricks.clear(); chunk.studs.clear();
    chunk.bricks.reserve(640); if constexpr(!preview) chunk.studs.reserve(n*n);
    struct Slot { int bed=0, floor=0, target=0, grade=0, owner=-1, cover=-1, lower=-1;
        Vault gap{};
        bool empty(int y) const {return y>bed || gap.contains(y);}
        int base() const {return gap.ceiling?gap.floor:bed;} };
    std::array<Slot,stride*stride> slots{};
    auto slot=[&](int x,int z)->Slot& {return slots[(z+1)*stride+x+1];};
    int highest=-10000,lowest=10000;
    uint16_t mask8=0;
    uint64_t quads=0;
    std::array<uint32_t,8> presence{};
    std::array<VaultTint,cells*cells> localTint{};
    bool nearby=false;
    for(int z=-1;z<=n;++z) for(int x=-1;x<=n;++x) {
        const int gx=ox+x,gz=oz+z;
        const int i=(gx+step)/step-1,j=(gz+step)/step-1;
        int a=i+((gx&1)?1:-1),b=j+((gz&1)?1:-1);
        auto& s=slot(x,z);
        const auto& cell=at(i,j);
        // Bilinear reconstruction at stud centres, with sub-plate variation.
        int h=9*cell.levels+3*at(a,j).levels+3*at(i,b).levels+at(a,b).levels;
        int jitter=int(hash(wx+x,wz+z,seed+91)%9)-4;
        int level=(h+8+jitter)/16;
        // Never reconstruct a surface across an opening in a cliff.
        s.gap=expandedVault(i,j);
        if constexpr(preview) if(s.gap.ceiling) {
            nearby=true;
            if(unsigned(x)<n && unsigned(z)<n && !((x|z)&1)) {
                int k=(z/8)*4+x/8,sub=((z/4)&1)*2+((x/4)&1);
                mask8|=uint16_t(1u<<k);
                quads|=uint64_t(1)<<(4*k+sub);
                presence[z/4]|=1u<<(((z/2)&1)*cells+x/2);
            }
        }
        if(s.gap.ceiling || std::abs(level-cell.levels)>6) level=cell.levels;
        if(s.gap.ceiling) level=std::max(level,s.gap.ceiling+6);
        s.grade=level;
        s.bed=level/3*3;
        s.target=level%3==2 ? 3 : level%3;
        if(!s.target && hash(wx+x,wz+z,seed+445)%1000<habitat(cell.biome).rough/2) s.target=3;
        highest=std::max(highest,s.bed);
    }
    for(int z=0;z<n;++z) for(int x=0;x<n;++x) {
        auto& s=slot(x,z);
        // Two interlocking layers, plus enough masonry to close all cliff faces.
        s.floor=std::min({s.base()-6,slot(x-1,z).base(),slot(x+1,z).base(),
                          slot(x,z-1).base(),slot(x,z+1).base()});
        lowest=std::min(lowest,s.floor);
    }
    auto color=[&](int x,int z,int level,uint32_t rng,bool cap) {
        const Cell& c=at((ox+x)/2,(oz+z)/2);
        return pigment(c,slot(x,z).bed-level,rng,cap);
    };
    auto add=[&](int x,int z,int type,uint8_t turn,int top,bool cap,uint32_t rng) {
        int id=int(chunk.bricks.size());
        chunk.bricks.push_back({uint8_t(x),uint8_t(z),uint8_t(type),turn,int16_t(top),cap,cap,
                                color(x,z,top,rng,cap)});
        return id;
    };
    // A bit mask for each row makes a footprint test proportional to its short
    // dimension for horizontal parts. Alternate sweep direction on every course.
    // Each column toggles at most four times. Sweep only these events,
    // instead of evaluating 1024 height predicates on every cliff course.
    using RowSet=std::array<uint32_t,n>;
    std::vector<RowSet> events;
    events.assign((highest-lowest)/3+1,{});
    // Each course is packed independently. A preview needs the owners of the
    // exposed surfaces (including cave materials), never the buried courses.
    // A height-map texel holds 0..1023 plates in multiples of 1/64.
    std::array<uint32_t,1024/3+2> needed{};
    auto requireCourse=[&](int y,int z) {
        if constexpr(preview) needed[(highest-y)/3]|=1u<<z;
        else {(void)y;(void)z;}
    };
    for(int z=0;z<n;++z) for(int x=0;x<n;++x) {
        auto& t=slot(x,z);
        auto toggle=[&](int y){events[(highest-y)/3][z]^=1u<<x;};
        toggle(t.bed);toggle(t.floor);requireCourse(t.bed,z);
        if(t.gap.ceiling) {
            toggle(t.gap.floor);toggle(t.gap.ceiling);
            if(!((x|z)&1)) {requireCourse(t.gap.floor,z);requireCourse(t.gap.ceiling+3,z);}
        }
    }
    RowSet live{};
    for(int top=highest;top>lowest;top-=3) {
        auto& change=events[(highest-top)/3];
        for(int z=0;z<n;++z) live[z]^=change[z];
        if constexpr(preview) if(!needed[(highest-top)/3]) continue;
        auto row=live;
        const bool flip=((top/3)^salt)&1;
        // A later anchor can never reach back into a previous row.
        // Leave all rows available for footprint tests right up to that
        // final anchor, even if the trial extends into a buried row.
        int stop=n;
        if constexpr(preview) {
            auto need=needed[(highest-top)/3];
            stop-=flip?std::countr_zero(need):std::countl_zero(need);
        }
        for(int r=0;r<stop;++r) {
            int z=flip?n-1-r:r;
            while(row[z]) {
                int x=flip?31-std::countl_zero(row[z]):std::countr_zero(row[z]);
                uint32_t rng=hash(wx+x,wz+z,seed+uint32_t(top)*2951u);
                // Trials 1..3 and 7 all need a 2x2 square. Skip impossible
                // trials without consuming or changing the indexed RNG.
                uint32_t here=1u<<x, beside=flip?here>>1:here<<1;
                uint32_t below=(r==n-1)?0:row[z+(flip?-1:1)];
                bool square=beside && (row[z]&below&(here|beside))==(here|beside);
                bool isolated=!(row[z]&beside) && !(below&here);
                // A solitary stud admits only type zero. Rotation is
                // irrelevant for its preview; keep the exact build intact.
                if constexpr(preview) if(isolated) {
                    row[z]&=~here;
                    auto& t=slot(x,z);
                    if(t.bed==top) t.owner=add(x,z,0,0,top,false,rng);
                    else if(t.gap.ceiling && !((x|z)&1)) {
                        auto& tint=localTint[z/2*cells+x/2];
                        if(top==t.gap.floor) tint.floor=color(x,z,top,rng,false);
                        if(top==t.gap.ceiling+3) tint.soffit=color(x,z,top,rng,false);
                    }
                    continue;
                }
                bool placed=false;
                for(int trial=0;!placed;++trial) {
                    if(trial==1 && !square) trial=isolated?10:4;
                    if(trial==7 && !square) trial=8;
                    uint32_t roll=mix(rng+trial);
                    int type;
                    if(trial==0) type=int(roll%firstPlate);
                    else if(trial<4) type=9+int(roll%6);
                    else if(trial<7) type=1+int(roll%6);
                    else if(trial==7) type=9;
                    else if(trial<10) type=1;
                    else type=0;
                    bool turn=trial>=8?trial==9:((roll>>10)&1)!=0;
                    int w=turn?parts[type].d:parts[type].w,d=turn?parts[type].w:parts[type].d;
                    int u=flip?x-w+1:x,v=flip?z-d+1:z;
                    if(u<0 || v<0 || u+w>n || v+d>n) continue;
                    uint32_t mask=((1u<<w)-1)<<u;
                    bool fits=true;
                    for(int j=v;j<v+d;++j) if((row[j]&mask)!=mask) {fits=false;break;}
                    if(!fits) continue;
                    // A covered brick still affects later fit tests. Omit
                    // its record and pigment only if none of the rows it
                    // spans contributes an exposed sample on this course.
                    if constexpr(preview) if(!((needed[(highest-top)/3]>>v)&((1u<<d)-1))) {
                        for(int j=v;j<v+d;++j) row[j]&=~mask;
                        break;
                    }
                    int id=add(u,v,type,turn,top,false,rng);
                    for(int j=v;j<v+d;++j) {
                        row[j]&=~mask;
                        for(int i=u;i<u+w;++i) {
                            auto& t=slot(i,j);
                            if(t.bed==top) t.owner=id;
                            if constexpr(preview) {
                                if(t.gap.ceiling && !((i|j)&1)) {
                                    auto& tint=localTint[j/2*cells+i/2];
                                    if(top==t.gap.floor) tint.floor=chunk.bricks[id].rgba;
                                    if(top==t.gap.ceiling+3) tint.soffit=chunk.bricks[id].rgba;
                                }
                                continue;
                            }
                            if(t.gap.ceiling && t.gap.floor==top) t.lower=id;
                            if(t.gap.ceiling && t.gap.ceiling==top-3) chunk.bricks[id].visible=true;
                            if(i==0 || i==n-1 || j==0 || j==n-1 ||
                               (i==u && slot(i-1,j).empty(top)) || (i==u+w-1 && slot(i+1,j).empty(top)) ||
                               (j==v && slot(i,j-1).empty(top)) || (j==v+d-1 && slot(i,j+1).empty(top)))
                                chunk.bricks[id].visible=true;
                        }
                    }
                    placed=true;
                }
            }
        }
    }
    int peak=0;
    // Fit a ramp to the reconstructed field BEFORE regular caps consume
    // the ledges. Read the one-stud halo, never reserve another page's cells.
    // The full ramp rests on the same course; every lane must descend.
    constexpr int dx[]={1,0,-1,0},dz[]={0,1,0,-1};
    auto lay=[&](int x,int z,int type,int turn,int base) {
        int run=parts[type].w;
        int u=x+std::min(0,dx[turn])*(run-1),v=z+std::min(0,dz[turn])*(run-1);
        int id=add(u,v,type,uint8_t(turn),base+parts[type].levels,true,hash(wx+u,wz+v,seed+719));
        auto& b=chunk.bricks[id];
        for(int j=v;j<v+b.length();++j) for(int i=u;i<u+b.width();++i) slot(i,j).cover=id;
    };
    for(int z=0;z<n;++z) for(int x=0;x<n;++x) {
        const auto& a=slot(x,z);
        if(a.target!=3 || a.cover>=0 || a.grade<a.bed+2 || a.grade<=seaLevel) continue;
        int best=0,dir=-1,crest=-1;
        for(int t=0;t<4;++t) {
            int before=slot(x-dx[t],z-dz[t]).grade,after=slot(x+dx[t],z+dz[t]).grade;
            if(t<2 && std::max(before,after)<a.grade) crest=t;
            if(before>=a.grade && after<=a.grade && before-after>best) {
                best=before-after;dir=t;
            }
        }
        if(crest>=0 && best<2) {lay(x,z,ridgeCap,crest,a.bed);continue;}
        if(dir<0) {
            if(crest>=0) lay(x,z,ridgeCap,crest,a.bed);
            continue;
        }
        int ux=dx[dir],uz=dz[dir],vx=abs(uz),vz=abs(ux);
        auto lane=[&](int run,int l) {
            int i=x+vx*l,j=z+vz*l;
            if(i>=n || j>=n || unsigned(i+ux*(run-1))>=n || unsigned(j+uz*(run-1))>=n) return false;
            int prev=slot(i,j).grade;
            if(prev!=a.grade || slot(i,j).cover>=0 || slot(i-ux,j-uz).grade<prev) return false;
            for(int k=1;k<run;++k) {
                auto& s=slot(i+k*ux,j+k*uz);
                if(s.cover>=0 || s.bed!=a.bed || s.grade>prev) return false;
                // Fit at stud centres, with the flat landing at k = 0.
                float expected=3.f-2.25f*(k-.5f)/(run-1);
                if(fabsf(float(s.grade-a.bed)-expected)>1.08f) return false;
                prev=s.grade;
            }
            return prev<=a.bed+1 && slot(i+run*ux,j+run*uz).grade<=prev;
        };
        // Choose the length by grade and the width by contour coherence.
        int run=slot(x+ux,z+uz).grade==a.grade && lane(3,0)?3:2;
        if(!lane(run,0)) {
            if(slot(x+ux,z+uz).grade<=a.bed) lay(x,z,cheese,dir,a.bed);
            continue;
        }
        if(run==3 && lane(4,0) && lane(4,1)) {lay(x,z,shallow,dir,a.bed);continue;}
        int lanes=1;
        while(lanes<(run==3?3:4) && lane(run,lanes)) ++lanes;
        constexpr int two[]={firstSlope,firstSlope+1,steepWide,steepBroad};
        constexpr int three[]={longNarrow,firstSlope+2,longWide};
        lay(x,z,run==3?three[lanes-1]:two[lanes-1],dir,a.bed);
    }
    // Seed longer caps first. The odd stride permutes all 1024 addresses.
    // A cap may span a seam or project by up to two studs, never penetrate a neighbor.
    for(int pass=0;pass<2;++pass) for(int k=0;k<n*n;++k) {
        int index=pass?k:int((salt+uint32_t(k)*((salt>>11)|1u))&1023);
        int x=index%n,z=index/n;
        const auto& anchor=slot(x,z);
        if(!anchor.target || anchor.cover>=0) continue;
        uint32_t rng=hash(wx+x,wz+z,seed+719);
        bool thin=anchor.target==1;
        int first=thin?firstPlate:0;
        for(int trial=0;trial<(pass?7:2);++trial) {
            uint32_t roll=mix(rng+trial+10*pass);
            int type;
            if(!pass) type=first+int(roll%(thin?firstTile-firstPlate:firstPlate));
            else if(trial<2) type=first+int(roll%15);
            else if(trial<4) type=first+2+int(roll%3);
            else type=first+(trial==6?0:1);
            bool turn=trial>=4?trial==5:((roll>>12)&1)!=0;
            int w=turn?parts[type].d:parts[type].w,d=turn?parts[type].w:parts[type].d;
            int u=pass?x:x-int((roll>>16)%w),v=pass?z:z-int((roll>>23)%d);
            if(u<0 || v<0 || u+w>n || v+d>n) continue;
            bool fits=true,crosses=false;
            int support=0,match=0;
            for(int j=v;fits && j<v+d;++j) for(int i=u;i<u+w;++i) {
                auto& s=slot(i,j);
                if(s.cover>=0 || s.bed>anchor.bed || s.bed<anchor.bed-6) {fits=false;break;}
                if(s.bed==anchor.bed) {
                    ++support;
                    crosses|=s.owner!=anchor.owner;
                    match+=s.target==anchor.target;
                } else {
                    bool close=false;
                    for(int a=1;a<=2 && !close;++a)
                        close=(i-a>=u && slot(i-a,j).bed==anchor.bed) ||
                              (i+a<u+w && slot(i+a,j).bed==anchor.bed) ||
                              (j-a>=v && slot(i,j-a).bed==anchor.bed) ||
                              (j+a<v+d && slot(i,j+a).bed==anchor.bed);
                    if(!close) {fits=false;break;}
                }
            }
            if(!fits || support*5<3*w*d || match*5<2*w*d) continue;
            if(!pass && !crosses && support==w*d && trial==0 && (roll&3)) continue;
            auto& cell=at((ox+u)/step,(oz+v)/step);
            type=finish(cell,type,mix(rng+303));
            uint8_t direction=turn;
            // Inverted slopes finish an undercut lip. The supported end
            // must face inland, with a real drop beyond the entire front.
            if(!thin && (type==1 || type==9 || type==10)) {
                for(int t=0;t<4;++t) {
                    int run=(t&1)?d:w,lanes=(t&1)?w:d;
                    if(run<2 || run>3 || lanes>2 || (run==3 && lanes!=2)) continue;
                    bool lip=true;
                    for(int l=0;l<lanes && lip;++l) {
                        int i=u+(dx[t]<0?run-1:0)+abs(dz[t])*l;
                        int j=v+(dz[t]<0?run-1:0)+abs(dx[t])*l;
                        auto& heel=slot(i,j);
                        auto& front=slot(i+dx[t]*run,j+dz[t]*run);
                        lip=heel.bed==anchor.bed && heel.target==3 && front.grade<=anchor.bed-2 &&
                            slot(i-dx[t],j-dz[t]).grade>=anchor.bed+2;
                    }
                    if(lip) {direction=uint8_t(t);type=firstInverse+(run==3?2:lanes-1);break;}
                }
            }
            int id=add(u,v,type,direction,anchor.bed+anchor.target,true,rng);

            for(int j=v;j<v+d;++j) for(int i=u;i<u+w;++i) slot(i,j).cover=id;
            break;
        }
    }
    for(int z=0;z<n;++z) for(int x=0;x<n;++x) {
        const auto& s=slot(x,z);
        if constexpr(preview) {
            auto& top=chunk.bricks[s.cover<0?s.owner:s.cover];
            int i=(oz+z)*span+ox+x;
            peak=std::max(peak,int(top.top));
            // Pigment is chosen at the owner's anchor, even when a brick
            // bridges two differently coloured columns. Reuse its real tone.
            auto& base=chunk.bricks[s.owner];
            auto& cell=at((ox+base.x)/step,(oz+base.z)/step);
            unsigned dye=wallDye(cell.biome,slot(base.x,base.z).bed-base.top);
            auto intensity=[](unsigned c){return (c&255)+((c>>8)&255)+((c>>16)&255);};
            unsigned dark=intensity(base.rgba)<intensity(wallColor(dye))?16:0;
            output->heights[i]=uint16_t(top.top*64+dye+dark+(s.cover>=0?32:0));
            output->colors[i]=top.rgba;
            output->construction.covered[i]=studAt(top,x,z)?0:255;
            continue;
        }
        auto emit=[&](int id) {
            Brick& b=chunk.bricks[id];
            b.visible=true;
            if(studAt(b,x,z)) chunk.studs.push_back({uint8_t(x),uint8_t(z),b.top,b.rgba});
        };
        if(s.lower>=0) emit(s.lower);
        if(s.cover<0 || chunk.bricks[s.cover].bottom()>s.bed || !baseAt(chunk.bricks[s.cover],x,z)) emit(s.owner);
        if(s.cover>=0) emit(s.cover);
    }
    if constexpr(preview) {
        int k=tz*tiles+tx;
        output->roofMask[k]=mask8;
        output->roofQuads[k]=quads;
        if(mask8) {
            auto page=std::make_shared<TintPage>();
            page->mask=presence;
            int size=0;
            for(int w=0;w<8;++w) {
                page->start[w]=uint16_t(size);
                size+=std::popcount(presence[w]);
            }
            page->colors.reserve(size);
            for(int w=0;w<8;++w) for(auto bits=presence[w];bits;bits&=bits-1)
                page->colors.push_back(localTint[w*32+std::countr_zero(bits)]);
            output->tintPages[k]=std::move(page);
        } else output->tintPages[k].reset();
        output->caves[k]=nearby;
        output->bounds[k]={lowest*plate-.4f,peak*plate+.2f+.4f};
        output->filledBelow[k]=output->bounds[k].low;
    }
}

template<bool preview>
void World::pack(int tx,int tz,Chunk& chunk,World* output) const {
    packTerrain<preview>(tx,tz,chunk,output,origin,seed,
        [this](int x,int z)->const Cell& {return at(x,z);},
        [this](int x,int z){return expandedVault(x,z);});
}

World::GroundPage World::groundPage(int tx,int tz) const {
    GroundPage p;
    p.seed=seed;
    p.corner={origin.x+tx*tileSize,origin.z+tz*tileSize};
    // At -1 and 32 the bilinear neighbour points back inside the page.
    static_assert(step==2);
    for(int z=-1;z<=cells;++z) for(int x=-1;x<=cells;++x) {
        p.field[z+1][x+1]=at(tx*cells+x,tz*cells+z);
        p.gaps[z+1][x+1]=expandedVault(tx*cells+x,tz*cells+z);
    }
    return p;
}

Chunk World::GroundPage::build() const {
    Chunk chunk;
    packTerrain<false>(0,0,chunk,nullptr,corner,seed,
        [this](int x,int z)->const Cell& {return field[z+1][x+1];},
        [this](int x,int z){return gaps[z+1][x+1];});
    return chunk;
}
}
