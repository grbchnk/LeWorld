#include "edit.hpp"
#include "generator.hpp"
#include "forms.hpp"
#include "scene.hpp"
#include "volume_lod.hpp"
#include <bit>
#include <map>
#include <set>
#include <fstream>
#include <chrono>
#include <atomic>
#include <thread>
#include <stdexcept>

namespace lw {
namespace {
constexpr int N=tileSize, bandHeight=48, shellBand=10000;
static_assert(N==32);
int divFloor(int i,int n) {return i/n-int(i%n<0);}
int band(int top) {return divFloor(top-1,bandHeight);}
int ox(int key){return key%tiles*N-half;}
int oz(int key){return key/tiles*N-half;}
int page(int x,int z){return (z+half)/N*tiles+(x+half)/N;}
bool inside(BoxI a) {
    return a.x>=-half && a.z>=-half && a.X<=half && a.Z<=half && a.y>=minLevel && a.Y<=maxLevel;
}
template<class F> void pages(BoxI a,F fn) {
    if(a.x>=half || a.z>=half || a.X<=-half || a.Z<=-half || a.X<=a.x || a.Z<=a.z) return;
    for(int z=std::max(0,a.z+half)/N;z<=std::min(span-1,a.Z-1+half)/N;++z)
        for(int x=std::max(0,a.x+half)/N;x<=std::min(span-1,a.X-1+half)/N;++x) fn(z*tiles+x);
}
using Rows=std::array<uint32_t,N>;
uint32_t bits(int x,int width){return uint32_t(((1ull<<width)-1)<<x);}
Brick translate(Brick b,int x,int z,int y=0) {
    b.x=int16_t(b.x+x);b.z=int16_t(b.z+z);b.top=int16_t(b.top+y);return b;
}
uint32_t mix(uint32_t v) {
    v^=v>>16;v*=0x7feb352d;v^=v>>15;v*=0x846ca68b;return v^(v>>16);
}
struct Mask {
    std::vector<uint64_t> words;
    bool has(unsigned i) const {return i/64<words.size() && (words[i/64]&(1ull<<(i%64)));}
    bool mark(unsigned i) {
        if(has(i)) return false;
        if(i/64>=words.size()) words.resize(i/64+1);
        words[i/64]|=1ull<<(i%64);return true;
    }
};
struct Base {
    Chunk chunk;
    int16_t floor[N*N],bed[N*N];
    int low=INT_MAX,high=INT_MIN;
    uint64_t stamp=0;
    void init(const World& world,int key) {
        world.build(key%tiles,key/tiles,chunk);
        std::fill_n(floor,N*N,int16_t(INT16_MAX));std::fill_n(bed,N*N,int16_t(INT16_MIN));
        for(auto& b:chunk.bricks) if(!b.cap) {
            for(int j=b.z;j<b.z+b.length();++j) for(int i=b.x;i<b.x+b.width();++i) {
                int k=j*N+i;
                floor[k]=std::min(floor[k],int16_t(b.bottom()));
                bed[k]=std::max(bed[k],b.top);
            }
        }
        low=*std::min_element(floor,floor+N*N);
        high=*std::max_element(floor,floor+N*N);
    }
};

// A policy selects the distribution, never the set of occupied cells.
// A partial course uses the same deterministic packer on the original mask.
struct Recipe {
    std::array<uint8_t,10> types;
    uint32_t rgb;
};
constexpr Recipe rock{{4,5,6,9,10,11,11,12,13,14},0x817976};
constexpr Recipe soil{{2,3,4,9,9,10,11,11,12,13},0x47638a};
const Recipe& recipe(const Cell& cell,int depth) {
    return depth<=21 && cell.biome<Rock?soil:rock;
}
using Pattern=std::vector<Brick>;
void pack(Pattern& out,Rows rows,uint32_t salt,const Recipe& policy) {
    out.clear();
    for(int z=0;z<N;++z) while(rows[z]) {
        int x=std::countr_zero(rows[z]);
        uint32_t r=mix(salt+uint32_t(z*N+x));
        for(int trial=0;;++trial) {
            uint32_t v=mix(r+trial);
            int type=trial<3?policy.types[v%policy.types.size()]:trial==3?9:trial<6?1:0;
            bool turn=trial<3?bool(v&128):trial==5;
            int w=turn?parts[type].d:parts[type].w,d=turn?parts[type].w:parts[type].d;
            if(x+w>N || z+d>N) continue;
            uint32_t mask=bits(x,w);
            int j=z;
            while(j<z+d && (rows[j]&mask)==mask) ++j;
            if(j<z+d) continue;
            for(j=z;j<z+d;++j) rows[j]&=~mask;
            uint32_t color=(policy.rgb+(r%18)*0x10101u)|0xda000000u;
            out.push_back({int16_t(x),int16_t(z),uint8_t(type),turn,0,false,true,color});
            break;
        }
    }
}
const Pattern& course(const World& world,int key,const Base& base,int top,Pattern& temp) {
    uint32_t s=mix(world.seedValue()^terrain::hash((world.origin.x+ox(key))/N,(world.origin.z+oz(key))/N,0)^mix(uint32_t(top)*2951u+137));
    const auto& policy=recipe(world.at((ox(key)+half+16)/step,(oz(key)+half+16)/step),base.high-top);
    if(top<=base.low) {
        // Reuse layouts only for completely solid 32x32 courses.
        static const auto bank=[]{
            std::array<Pattern,256> result;
            Rows full;full.fill(~0u);
            for(unsigned k=0;k<result.size();++k) pack(result[k],full,mix(k),k>=128?soil:rock);
            return result;
        }();
        return bank[(s&127)+(&policy==&soil?128:0)];
    }
    Rows rows{};
    for(int j=0;j<N;++j) for(int i=0;i<N;++i)
        if(base.floor[j*N+i]>=top) rows[j]|=1u<<i;
    pack(temp,rows,s,policy);
    return temp;
}
struct CourseAir:Rows {
    int node=0;
    CourseAir():Rows{} {}
};
struct Page {
    Mask caps;
    std::map<int,CourseAir> air; // top of regular course -> removed footprints, one bit/stud
    std::vector<uint32_t> touching;
    std::vector<EditMesh> mesh;
    std::set<int> dirty;
    bool active=false;
    const Rows* holes(int y) const {
        auto it=air.find(y);return it==air.end()?nullptr:&it->second;
    }
    bool removed(int x,int z,int y) const {
        auto rows=holes(y);return rows && ((*rows)[z]&(1u<<x));
    }
};
std::atomic<uint64_t> serial=1;
int treeOwner(const World& w,int site) {
    const auto& p=w.construction.sites[site];
    const auto& root=w.construction.models[p.model].parts.bricks.front();
    return page(p.x+root.x,p.z+root.z);
}
bool valid(const Brick& b) {return b.type<partCount && inside(box(b));}
}

struct Volume::Data {
    const World& w;
    int density;
    std::unordered_map<int,Base> base;
    const uint64_t identity=serial++;
    std::array<uint64_t,blockCount*blockCount> blocks{};
    std::vector<uint64_t> pageVersions=std::vector<uint64_t>(tiles*tiles);
    uint64_t clock=0,shadeVersion=0,revision=0;
    std::vector<std::unique_ptr<Page>> index;
    std::unordered_map<int,Mask> trees;
    std::unordered_map<uint32_t,Brick> builds;
    std::vector<int> changed;
    // Already compressed records for edits outside this window.
    // 320x320 region blobs are immutable while shared with a streaming
    // worker. A shift only decodes regions entering the new window.
    using Cold=std::map<std::pair<int64_t,int64_t>,std::shared_ptr<std::vector<uint8_t>>>;
    Cold dormant;
    void park(int64_t x,int64_t z,const uint8_t* first,const uint8_t* end) {
        auto region=[](int64_t a){return a/shiftSize-int(a%shiftSize<0);};
        auto& dst=dormant[{region(x),region(z)}];
        if(!dst) dst=std::make_shared<std::vector<uint8_t>>();
        dst->insert(dst->end(),first,end);
    }
    // Extraction only adds voids. Builds can block them but ignoring that
    // restriction only draws extra geometry. A fresh snapshot starts afresh.
    // One node per excavated course/page; disconnected islands in a single
    // row set are conservatively considered connected. Never split a tunnel.
    struct VoidNode {int parent,size;BoxI limits;bool outside;};
    std::vector<VoidNode> graph{{0,0,{},true}};
    int root(int i) const {
        while(graph[i].parent!=i) i=graph[i].parent;
        return i;
    }
    void link(int a,int b) {
        a=root(a);b=root(b);
        if(a==b) return;
        if(graph[a].size<graph[b].size) std::swap(a,b);
        auto& dst=graph[a];auto& src=graph[b];
        dst.size+=src.size;src.parent=a;dst.outside|=src.outside;
        auto& x=dst.limits;auto& y=src.limits;
        x={std::min(x.x,y.x),std::min(x.y,y.y),std::min(x.z,y.z),
           std::max(x.X,y.X),std::max(x.Y,y.Y),std::max(x.Z,y.Z)};
    }
    const CourseAir* courseAir(int k,int y) const {
        if(k<0 || k>=tiles*tiles || !index[k]) return nullptr;
        auto& air=index[k]->air;auto it=air.find(y);
        return it==air.end()?nullptr:&it->second;
    }
    void connectAir() {
        // Restrict work to dirty bands. Publish all nodes before joining
        // borders, independent of the order in which the pages were dug.
        auto each=[&](auto fn){
            for(int k:changed) {
                auto& p=*index[k];
                for(int g:p.dirty) if(g!=shellBand) {
                    auto it=p.air.upper_bound(g*bandHeight);
                    for(;it!=p.air.end() && it->first<=(g+1)*bandHeight;++it)
                        fn(k,it->first,it->second);
                }
            }
        };
        each([&](int k,int y,CourseAir& r) {
            if(r.node) return;
            int x=ox(k),z=oz(k);
            r.node=int(graph.size());
            graph.push_back({r.node,1,{x,y-3,z,x+N,y,z+N},false});
        });
        each([&](int k,int y,const CourseAir& r) {
            bool open=w.filledBelow.empty() || y*plate>=w.filledBelow[k] || y<=minLevel+3;
            for(int top:{y-3,y+3}) if(auto nextLayer=courseAir(k,top)) {
                if(!nextLayer->node) {open=true;continue;}
                for(int j=0;j<N;++j) if(r[j]&(*nextLayer)[j]) {link(r.node,nextLayer->node);break;}
            }
            auto across=[&](int n,uint32_t edge,int sideIndex) {
                if(!edge) return;
                if(n<0 || n>=tiles*tiles) {open=true;return;}
                if(!w.filledBelow.empty() && y*plate>=w.filledBelow[n]) open=true;
                auto other=courseAir(n,y);
                if(!other) return;
                if(!other->node) {open=true;return;}
                if(sideIndex>=2) {
                    if(edge&(*other)[sideIndex==2?N-1:0]) link(r.node,other->node);
                } else {
                    unsigned bit=sideIndex?1u:0x80000000u;
                    while(edge) {
                        if((*other)[std::countr_zero(edge)]&bit) {link(r.node,other->node);break;}
                        edge&=edge-1;
                    }
                }
            };
            uint32_t left=0,right=0;
            for(int j=0;j<N;++j) {left|=(r[j]&1u)<<j;right|=(r[j]>>31)<<j;}
            across(k%tiles?k-1:-1,left,0);across(k%tiles<tiles-1?k+1:-1,right,1);
            across(k-tiles,r.front(),2);across(k+tiles,r.back(),3);
            if(open) graph[root(r.node)].outside=true;
        });
    }
    uint32_t next=0;
    double buildMs=0;
    int rebuilt=0;
    explicit Data(const World& world,int d):w(world),density(d),index(tiles*tiles){}
    const Base& original(int key) {
        auto it=base.find(key);
        if(it==base.end()) {
            if(base.size()>=96) {
                auto old=std::min_element(base.begin(),base.end(),[](auto& a,auto& b){
                    return a.second.stamp<b.second.stamp;});
                base.erase(old);
            }
            it=base.try_emplace(key).first;
            it->second.init(w,key);
        }
        it->second.stamp=++clock;
        return it->second;
    }
    Page& activate(int k,int group=shellBand,bool replace=true) {
        auto& ptr=index[k];
        if(!ptr) ptr=std::make_unique<Page>();
        auto& p=*ptr;
        if(p.dirty.empty()) changed.push_back(k);
        if(replace && !p.active) {p.active=true;p.dirty.insert(shellBand);}
        p.dirty.insert(group);
        return p;
    }
    Page& ensure(int k) {
        auto& ptr=index[k];
        if(!ptr) ptr=std::make_unique<Page>();
        return *ptr;
    }
    void touch(BoxI a,int owner=-1) {
        // Horizontally crossing parts have a single owner. Invalidate the
        // source of any stud that becomes hidden or exposed across the join.
        pages(a,[&](int k){
            auto& p=ensure(k);
            if(a.y*plate<=w.construction.pages[k].extent.high+1) activate(k);
            for(int site:w.construction.pages[k].touching) {
                auto& s=w.construction.sites[site];
                auto& m=w.construction.models[s.model];
                if(a.y>=s.base && a.y<=s.base+m.height &&
                   overlaps({s.x+m.x0,a.y,s.z+m.z0,s.x+m.x1,a.y+1,s.z+m.z1},a))
                    activate(treeOwner(w,site));
            }
            for(auto id:p.touching) {
                auto& b=builds.at(id);
                if(b.top==a.y) activate(page(b.x,b.z),band(b.top),false);
            }
            if(a.y%3==0 && a.y<=original(k).high) activate(k,band(a.y));
        });
        if(owner>=0) activate(owner);
    }
    void dirtyCourse(int k,int top,bool shell) {
        int group=band(top);
        // Underground edits do not force a pristine roof into the volume
        // renderer. Only the first exposed shell course needs a new surface.
        bool surface=shell || top>=original(k).low;
        auto& p=activate(k,group,surface);
        if(band(top+3)!=group) p.dirty.insert(group+1);
        if(band(top-3)!=group) p.dirty.insert(group-1);
        if(surface) p.dirty.insert(shellBand);
    }
    bool remove(const Piece& part) {
        const auto& [b,source,k,id]=part;
        if(source==Source::Built) {
            auto it=builds.find(id);
            if(it==builds.end()) return false;
            auto area=box(it->second);
            activate(page(area.x,area.z),band(area.Y),false);
            pages(area,[&](int key){
                auto& p=*index[key];
                std::erase(p.touching,id);
                if(!p.active && p.touching.empty()) activate(key,band(area.Y),false);
            });
            builds.erase(it);touch(area);return true;
        }
        if(source==Source::Tree) {
            if(!trees[k].mark(id)) return false;
            shadeVersion=serial++;
            touch(box(b),treeOwner(w,k));return true;
        }
        if(b.cap) {
            if(!activate(k).caps.mark(id)) return false;
            touch(box(b));return true;
        }
        int x=b.x-ox(k),z=b.z-oz(k);
        auto& p=activate(k,band(b.top),false);
        auto& a=p.air[b.top];
        if(a[z]&(1u<<x)) return false;
        uint32_t mask=bits(x,b.width());
        for(int j=z;j<z+b.length();++j) a[j]|=mask;
        dirtyCourse(k,b.top,source==Source::Shell);
        if(!x && k%tiles) dirtyCourse(k-1,b.top,false);
        if(x+b.width()==N && k%tiles<tiles-1) dirtyCourse(k+1,b.top,false);
        if(!z && k>=tiles) dirtyCourse(k-tiles,b.top,false);
        if(z+b.length()==N && k<tiles*(tiles-1)) dirtyCourse(k+tiles,b.top,false);
        if(!p.touching.empty()) touch(box(b));
        return true;
    }
    void insert(Brick b) {
        b.visible=true;b.cap=false;
        uint32_t id=next++;
        builds.emplace(id,b);
        pages(box(b),[&](int k){ensure(k).touching.push_back(id);});
        activate(page(b.x,b.z),band(b.top),false);
        touch(box(b));
    }
    template<class F> void eachTree(int id,F fn) const {
        const auto& s=w.construction.sites[id];
        if(s.threshold>density) return;
        auto it=trees.find(id);
        const auto& model=w.construction.models[s.model].parts;
        for(unsigned j=0;j<model.bricks.size();++j) {
            if(it!=trees.end() && it->second.has(j)) continue;
            fn(translate(model.bricks[j],s.x,s.z,s.base),j);
        }
    }
    template<class F> void visit(BoxI a,F fn,const size_t* done=nullptr,size_t limit=SIZE_MAX,Vec center={},float radius=0) {
        Pattern temp;
        pages(a,[&](int k){
            if(done && *done>=limit) return;
            float ymin=0,ymax=0;
            if(done) {
                float dx=center.x-std::clamp(center.x,float(ox(k)),float(ox(k)+N));
                float dz=center.z-std::clamp(center.z,float(oz(k)),float(oz(k)+N));
                float dy2=radius*radius-dx*dx-dz*dz;
                if(dy2<=0 && w.construction.pages[k].touching.empty() &&
                   (!index[k] || index[k]->touching.empty())) return;
                float dy=sqrtf(std::max(dy2,0.f));
                ymin=(center.y-dy)/plate;ymax=(center.y+dy)/plate;
            }
            auto& baseHere=original(k);
            auto* p=index[k].get();
            int x=ox(k),z=oz(k);
            if(a.Y>baseHere.low) {
                unsigned i=0;
                for(auto& local:baseHere.chunk.bricks) {
                    unsigned id=i++;
                    if(local.top<=a.y || local.bottom()>=a.Y) continue;
                    auto b=translate(local,x,z);
                    if(!overlaps(a,box(b))) continue;
                    if(p && (local.cap?p->caps.has(id):p->removed(local.x,local.z,local.top))) continue;
                    fn(Piece{b,Source::Shell,k,id});
                }
            }
            const int last=std::min(baseHere.high,divFloor(a.Y+2,3)*3);
            for(int top=std::max(minLevel+3,divFloor(a.y,3)*3+3);top<=last;top+=3) {
                if(done && *done>=limit) return;
                if(done && (float(top)<ymin-.001f || float(top-3)>ymax+.001f)) continue;
                auto* air=p?p->holes(top):nullptr;
                if(air && std::all_of(air->begin(),air->end(),[](auto v){return v==~0u;})) continue;
                auto& bricks=course(w,k,baseHere,top,temp);
                for(unsigned i=0;i<bricks.size();++i) {
                    auto& local=bricks[i];
                    if(air && ((*air)[local.z]&(1u<<local.x))) continue;
                    Brick b=translate(local,x,z,top);
                    if(overlaps(a,box(b))) fn(Piece{b,Source::Core,k,i});
                }
            }
            // Deduplicate by the first stud of the actual intersection.
            auto accept=[&](const Brick& b) {
                return overlaps(a,box(b)) && page(std::max(a.x,int(b.x)),std::max(a.z,int(b.z)))==k;
            };
            for(int id:w.construction.pages[k].touching) eachTree(id,[&](Brick b,unsigned j) {
                if(accept(b)) fn(Piece{b,Source::Tree,id,j});
            });
            if(p) for(auto id:p->touching) {
                auto& b=builds.at(id);
                if(accept(b)) fn(Piece{b,Source::Built,page(b.x,b.z),id});
            }
        });
    }
    void geometry(int k,EditGeometry&,bool core,std::span<const Instance>) const;
    void meshPage(int k,Page& p,const Base& originalPage);
};
Volume::Volume(const World& w,int d):data(std::make_unique<Data>(w,d)){
    // Initialize the shared pattern table once, outside the input loop.
    Base empty;empty.low=empty.high=0;
    Pattern temp;
    (void)course(w,0,empty,0,temp);
}
Volume::~Volume()=default;
void Volume::dropCache(){data->base.clear();}
void Volume::density(int d) {
    if(d==data->density) return;
    data->density=d;
    for(int k=0;k<tiles*tiles;++k) if(data->index[k] && !data->w.construction.pages[k].touching.empty()) {
        auto& p=data->activate(k);
        for(auto id:p.touching) {
            auto& b=data->builds.at(id);data->activate(page(b.x,b.z),band(b.top));
        }
    }
}
void Volume::query(BoxI a,std::vector<Piece>& out) const {
    out.clear();data->visit(a,[&](Piece p){out.push_back(p);});
}
std::vector<ContactPatch> Volume::contacts(const Piece& part) const {
    // Query a live handle from the current revision. Never infer joints
    // from visible faces, proximity of side walls, or display LOD.
    std::vector<ContactPatch> out;
    auto a=box(part.b);
    for(int y:{a.y-1,a.Y}) {
        data->visit({a.x,y,a.z,a.X,y+1,a.Z},[&](Piece p) {
            auto b=box(p.b);
            int i=std::max(a.x,b.x),j=std::max(a.z,b.z);
            int top=y==a.Y?a.Y:a.y;
            if((y==a.Y?b.y:b.Y)!=top) return;
            auto& lower=y==a.Y?part.b:p.b;
            auto& upper=y==a.Y?p.b:part.b;
            int X=std::min(a.X,b.X),Z=std::min(a.Z,b.Z);
            if(parts[lower.type].profile==Classic && parts[upper.type].profile!=Inverted)
                out.push_back({p,i,j,top,X-i,Z-j});
            else for(int z=j;z<Z;++z) for(int x=i;x<X;++x)
                if(studAt(lower,x,z) && baseAt(upper,x,z)) out.push_back({p,x,z,top,1,1});
        });
    }
    return out;
}
bool Volume::free(const Brick& b) const {
    if(!valid(b)) return false;
    bool clear=true;
    data->visit(box(b),[&](Piece){clear=false;});
    return clear;
}
bool Volume::live(const Piece& p) const {
    if(!valid(p.b))return false;
    auto a=box(p.b);
    bool found=false;
    data->visit({a.x,a.y,a.z,a.x+1,a.y+1,a.z+1},[&](Piece q){
        found|=p.source==q.source && p.owner==q.owner && p.index==q.index &&
            p.b.x==q.b.x && p.b.z==q.b.z && p.b.top==q.b.top &&
            p.b.type==q.b.type && p.b.rotated==q.b.rotated && p.b.rgba==q.b.rgba;
    });
    return found;
}
bool Volume::exposed(const Piece& p) const {
    // All connectors in this catalogue disengage vertically. Check the
    // whole projected footprint, even across pages and over smooth tiles.
    if(!valid(p.b)) return false;
    auto a=box(p.b);
    bool live=false,covered=false;
    auto inspect=[&](Piece q){
        if(q.b.bottom()>=a.Y) covered=true;
        else if(p.source==q.source && p.owner==q.owner && p.index==q.index &&
                p.b.x==q.b.x && p.b.z==q.b.z && p.b.top==q.b.top &&
                p.b.type==q.b.type && p.b.rotated==q.b.rotated && p.b.rgba==q.b.rgba) live=true;
    };
    // Reject buried courses before querying the sky above a deep shaft.
    data->visit({a.x,a.Y-1,a.z,a.X,a.Y+1,a.Z},inspect);
    if(!live || covered) return false;
    data->visit({a.x,a.Y+1,a.z,a.X,maxLevel,a.Z},inspect);
    return !covered;
}
bool Volume::place(Brick b) {
    if(!free(b)) return false;
    // A user addition wins over dormant procedural placements. Suppress only
    // intersecting parts so changing the forest slider cannot introduce overlap.
    int d=data->density;
    if(d<100) {
        data->density=100;
        std::vector<Piece> dormant;
        query(box(b),dormant);
        data->density=d;
        erase(dormant);
    }
    data->insert(b);return true;
}
size_t Volume::erase(std::span<const Piece> partsToRemove) {
    size_t n=0;
    for(auto& p:partsToRemove) n+=data->remove(p);
    return n;
}
size_t Volume::sphere(Vec c,float r,size_t limit,std::vector<Piece>* removed) {
    if(!(r>0 && r<=256)) return 0;
    BoxI a{int(floorf(c.x-r)),int(floorf((c.y-r)/plate)),int(floorf(c.z-r)),
           int(ceilf(c.x+r)),int(ceilf((c.y+r)/plate)),int(ceilf(c.z+r))};
    size_t count=0;
    // Streaming: never collect a 100k-piece temporary list. Defer user parts
    // because erasing them would mutate the lists under iteration.
    std::vector<Piece> deferred;
    int owner=-1,top=0;
    Rows* holes=nullptr;
    uint32_t touched=0;
    bool north=false,south=false;
    // The generator streams core pieces in page/course order. Apply the
    // invalidation once per changed course, including only crossed borders.
    auto finish=[&] {
        if(!holes) return;
        data->dirtyCourse(owner,top,false);
        if(touched&1 && owner%tiles) data->dirtyCourse(owner-1,top,false);
        if(touched>>31 && owner%tiles<tiles-1) data->dirtyCourse(owner+1,top,false);
        if(north && owner>=tiles) data->dirtyCourse(owner-tiles,top,false);
        if(south && owner<tiles*(tiles-1)) data->dirtyCourse(owner+tiles,top,false);
    };
    data->visit(a,[&](Piece p){
        if(count>=limit) return;
        auto t=box(p.b);
        float x=c.x-std::clamp(c.x,float(t.x),float(t.X));
        float z=c.z-std::clamp(c.z,float(t.z),float(t.Z));
        float y=c.y-std::clamp(c.y,t.y*plate,t.Y*plate);
        if(x*x+y*y+z*z>=r*r) return;
        if(removed)removed->push_back(p);
        if(p.source==Source::Built) {deferred.push_back(p);++count;}
        else if(p.source==Source::Core) {
            if(owner!=p.owner || top!=t.Y) {
                finish();
                owner=p.owner;top=t.Y;touched=0;north=south=false;
                holes=&data->ensure(owner).air[top];
            }
            int u=t.x-ox(owner),v=t.z-oz(owner);
            auto mask=bits(u,t.X-t.x);
            for(int j=v;j<v+t.Z-t.z;++j) (*holes)[j]|=mask;
            touched|=mask;north|=v==0;south|=v+t.Z-t.z==N;++count;
        } else count+=data->remove(p);
    },&count,limit,c,r);
    finish();
    for(auto& p:deferred) data->remove(p);
    return count;
}

namespace {
// Return only solid studs with an air neighbour. No need to instantiate
// even the boundary pieces of a course completely surrounded by rock.
Rows exposedRows(const std::vector<std::unique_ptr<Page>>& index,int k,int top) {
    auto holes=[&](int owner,int y)->const Rows& {
        static constexpr Rows zero{};
        if(owner<0 || owner>=tiles*tiles || !index[owner]) return zero;
        auto* v=index[owner]->holes(y);return v?*v:zero;
    };
    auto& a=holes(k,top);
    auto& above=holes(k,top+3);auto& below=holes(k,top-3);
    auto& left=holes(k%tiles?k-1:-1,top);auto& right=holes(k%tiles<tiles-1?k+1:-1,top);
    Rows result{};
    for(int z=0;z<N;++z) {
        uint32_t north=z?a[z-1]:holes(k-tiles,top)[N-1];
        uint32_t south=z<N-1?a[z+1]:holes(k+tiles,top)[0];
        result[z]=~a[z]&(above[z]|below[z]|(a[z]<<1)|(a[z]>>1)|north|south|(left[z]>>31)|(right[z]<<31));
    }
    return result;
}
bool intersects(const Rows& mask,const Brick& b) {
    auto row=bits(b.x,b.width());
    for(int j=b.z;j<b.z+b.length();++j) if(mask[j]&row) return true;
    return false;
}

}
void Volume::Data::geometry(int k,EditGeometry& m,bool core,std::span<const Instance> source) const {
    // All full-size boxes in a layer fit a 64-bit row (including overhangs).
    // For irregular profiles be conservative: neither contribute to the
    // solid mask nor let this pass discard any of their own sides.
    struct Shape {int x,y,z,X,Y,Z;uint64_t row;};
    LW_SCRATCH std::vector<Shape> boxes;
    LW_SCRATCH std::vector<uint64_t> rows;
    LW_SCRATCH std::vector<uint8_t> sides;
    const int left=core?ox(k):int(m.x0);
    const int back=core?oz(k):int(m.z0);
    const int pitch=core?N+2:int(m.z1)-back+2;
    const float h=core?3*plate:plate;
    const int bottom=int(lroundf(m.extent.low/h))-1;
    const int height=int(lroundf((m.extent.high-.2f)/h))-bottom+1;
    rows.assign(size_t(pitch)*height,0);
    boxes.clear();boxes.reserve(source.size());
    sides.clear();sides.reserve(source.size());
    if(core && !w.filledBelow.empty()) {
        // Interior masonry is implicit. Mark guaranteed filled cells even
        // when they have no visual instance at all. Never extend this mask
        // through a removed cell, a cap or an unknown neighbouring page.
        for(int j=0;j<height;++j) {
            int top=(bottom+j+1)*3;
            if(top*plate>w.filledBelow[k] || top<=minLevel) continue;
            auto air=index[k]->holes(top);
            for(int z=0;z<N;++z) rows[j*pitch+z+1]=air?~(*air)[z]:~0u;
        }
    }
    m.boxes.clear();m.boxes.reserve(source.size());
    for(auto& b:source) {
        uint32_t size=uint32_t(b.width*4)|(uint32_t(b.length*4)<<8)|
                      (uint32_t(b.depth*10+.5f)<<16);
        m.boxes.push_back({int16_t(b.position.x*8),int16_t(b.position.z*8),
             int32_t(b.position.y*10+(b.position.y<0?-.5f:.5f)),b.rgba,size});
        int x=int(lroundf(b.position.x-b.width*.5f))-left;
        int z=int(lroundf(b.position.z-b.length*.5f))-back+1;
        int Y=int(lroundf(b.position.y/h))-bottom,y=Y-int(lroundf(b.depth/h));
        int X=x+int(b.width),Z=z+int(b.length);
        if((b.flags!=1 && b.flags!=steppedStone) || x<0 || X>64 || X<=x || z<1 || Z>=pitch || y<1 || Y>=height || y>=Y) {
            boxes.push_back({});continue;
        }
        uint64_t bits=(~0ull<<x)&(~0ull>>(64-X));
        boxes.push_back({x,y,z,X,Y,Z,bits});
        for(int j=y;j<Y;++j) for(int i=z;i<Z;++i) rows[j*pitch+i]|=bits;
    }
    m.ranges.fill(0);
    for(auto q:boxes) {
        unsigned mask=63;
        if(q.row) {
            auto a=q.x?1ull<<(q.x-1):0, b=q.X<64?1ull<<q.X:0;
            mask=unsigned(!a)|(unsigned(!b)<<1);
            for(int z=q.z;z<q.Z;++z) {
                if(~rows[(q.y-1)*pitch+z]&q.row) mask|=4;
                if(~rows[q.Y*pitch+z]&q.row) mask|=8;
                for(int y=q.y;y<q.Y && (mask&3)!=3;++y) {
                    auto empty=~rows[y*pitch+z];
                    if(empty&a) mask|=1;
                    if(empty&b) mask|=2;
                }
            }
            for(int y=q.y;y<q.Y;++y) {
                if(~rows[y*pitch+q.z-1]&q.row) mask|=16;
                if(~rows[y*pitch+q.Z]&q.row) mask|=32;
            }
        }
        sides.push_back(uint8_t(mask));
        while(mask) {++m.ranges[std::countr_zero(mask)+1];mask&=mask-1;}
    }
    for(int i=1;i<=6;++i) m.ranges[i]+=m.ranges[i-1];
    m.faces.resize(m.ranges[6]);
    auto nextFace=m.ranges;
    for(unsigned i=0;i<sides.size();++i) for(unsigned mask=sides[i];mask;mask&=mask-1) {
        unsigned axis=std::countr_zero(mask);
        m.faces[nextFace[axis]++]=i;
    }
}

void Volume::Data::meshPage(int k,Page& p,const Base& originalPage) {
    const int x=ox(k),z=oz(k);
    // Store contacts only where a cap, tree or build can cover a stud.
    // Regular masonry uses the much cheaper row masks below.
    using Footprint=std::array<Rows,9>;
    std::unordered_map<int,Footprint> contacts;
    auto cover=[&](Brick b) {
        if(parts[b.type].profile==Inverted) {
            if(b.rotated>=2) {
                b.x+=int16_t((b.rotated&1)?0:b.width()-1);
                b.z+=int16_t((b.rotated&1)?b.length()-1:0);
            }
            b.type=uint8_t(parts[b.type].d-1);b.rotated^=1;
        }
        // A part owned here fits the page and the eight neighbours.
        int u0=std::max(-N,b.x-x),u1=std::min(2*N,b.x-x+b.width());
        int v0=std::max(-N,b.z-z),v1=std::min(2*N,b.z-z+b.length());
        if(u0>=u1 || v0>=v1) return;
        auto& layer=contacts[b.bottom()];
        for(int u=u0;u<u1;) {
            int c=(u+N)/N;
            int end=std::min(u1,c*N);
            uint32_t mask=bits((u+N)%N,end-u);
            for(int v=v0;v<v1;++v) layer[c+3*((v+N)/N)][(v+N)%N]|=mask;
            u=end;
        }
    };
    auto& local=originalPage.chunk.bricks;
    Rows uncovered{};
    if(p.dirty.contains(shellBand) || !p.touching.empty()) {
        for(unsigned i=0;i<local.size();++i) if(local[i].cap) {
            auto& b=local[i];
            if(p.caps.has(i)) {
                for(int j=b.z;j<b.z+b.length();++j) uncovered[j]|=bits(b.x,b.width());
            } else cover(translate(b,x,z));
        }
    }
    // Include contacts on projecting parts in an adjacent page as well.
    auto& sites=w.construction.pages[k];
    std::vector<int> related{k};
    auto include=[&](BoxI a){pages(a,[&](int n){
        if(std::find(related.begin(),related.end(),n)==related.end()) related.push_back(n);
    });};
    for(int site:sites.owned) {
        auto& s=w.construction.sites[site];
        auto& m=w.construction.models[s.model];
        if(s.threshold<=density) include({s.x+m.x0,0,s.z+m.z0,s.x+m.x1,1,s.z+m.z1});
    }
    for(auto id:p.touching) include(box(builds.at(id)));
    for(int n:related) {
        for(int site:w.construction.pages[n].touching)
            eachTree(site,[&](Brick b,unsigned){cover(b);});
        if(index[n]) for(auto id:index[n]->touching) cover(builds.at(id));
    }
    Pattern scratch;
    for(int group:p.dirty) {
        int64_t key=(int64_t(group)*tiles*tiles+k)*8; // reserve three bits for render LOD
        auto it=std::find_if(p.mesh.begin(),p.mesh.end(),[&](auto& m){return m.key==key;});
        if(it==p.mesh.end()) {p.mesh.emplace_back();it=p.mesh.end()-1;}
        auto& mesh=*it;
        LW_SCRATCH std::vector<Instance> source;
        source.clear();
        mesh.voids.clear();mesh.studs.clear();mesh.shaped.clear();mesh.key=key;mesh.revision=serial++;
        mesh.extent={1e9f,-1e9f};
        mesh.x0=mesh.z0=1.e9f;mesh.x1=mesh.z1=-1.e9f;
        auto emit=[&](Brick b,bool regular,bool flushCap=false) {
            mesh.x0=std::min(mesh.x0,float(b.x));mesh.x1=std::max(mesh.x1,float(b.x+b.width()));
            mesh.z0=std::min(mesh.z0,float(b.z));mesh.z1=std::max(mesh.z1,float(b.z+b.length()));
            mesh.extent.low=std::min(mesh.extent.low,b.bottom()*plate);
            mesh.extent.high=std::max(mesh.extent.high,b.top*plate+.2f);
            // Preserve smooth tiles, landings, orientation and slopes at
            // every distance. The profile's negative depth is a shader code,
            // never a dimension for a cuboid or for the occupancy mask.
            if(parts[b.type].profile!=Classic) mesh.shaped.push_back(b);
            else drawForm(b,[&](Instance i){
                // Keep user builds and projecting caps out of the
                // approximate bins used by continuous masonry.
                if(regular || flushCap) i.flags=float(steppedStone);
                source.push_back(i);
            });
            auto above=regular?p.holes(b.top+3):nullptr;
            auto at=contacts.find(b.top);
            for(int j=b.z;j<b.z+b.length();++j) for(int i=b.x;i<b.x+b.width();++i) {
                if(!studAt(b,i,j)) continue;
                if(regular && originalPage.bed[(j-z)*N+i-x]>b.top &&
                    !w.vault((i+half)/step,(j+half)/step).contains(b.top+3) &&
                    (!above || !((*above)[j-z]&(1u<<(i-x))))) continue;
                if(at!=contacts.end()) {
                    int u=i-x+N,v=j-z+N;
                    if(at->second[u/N+3*(v/N)][v%N]&(1u<<(u%N))) continue;
                }
                mesh.studs.push_back({int16_t(i),int16_t(j),b.top,b.rgba});
            }
        };
        if(group==shellBand) {
            int y=INT_MIN;
            Rows edge{};
            for(unsigned id=0;id<local.size();++id) {
                auto& b=local[id];
                if(b.cap) {if(p.caps.has(id)) continue;}
                else {
                    if(p.removed(b.x,b.z,b.top)) continue;
                    if(!b.visible) {
                        if(b.top!=y) {y=b.top;edge=exposedRows(index,k,y);}
                        // The bed owner under a removed cap can be invisible.
                        if(!intersects(edge,b) && !intersects(uncovered,b)) continue;
                    }
                }
                bool flush=b.cap;
                if(flush) for(int j=b.z;j<b.z+b.length() && flush;++j)
                    for(int i=b.x;i<b.x+b.width();++i)
                        if(originalPage.bed[j*N+i]!=b.bottom() || p.removed(i,j,b.bottom())) {
                            flush=false;break;
                        }
                emit(translate(b,x,z),!b.cap,flush);
            }
            for(int site:sites.owned) eachTree(site,[&](Brick b,unsigned){emit(b,false);});
        } else {
            auto remember=[&](int n,int top) {
                if(auto hole=courseAir(n,top)) {
                    int component=root(hole->node);
                    if(std::find(mesh.voids.begin(),mesh.voids.end(),component)==mesh.voids.end())
                        mesh.voids.push_back(component);
                }
            };
            int last=std::min(originalPage.high,(group+1)*bandHeight);
            for(int y=std::max(minLevel+3,group*bandHeight+3);y<=last;y+=3) {
                auto edge=exposedRows(index,k,y);
                if(std::all_of(edge.begin(),edge.end(),[](auto r){return !r;})) continue;
                remember(k,y);remember(k,y-3);remember(k,y+3);
                if(k%tiles) remember(k-1,y);
                if(k%tiles<tiles-1) remember(k+1,y);
                remember(k-tiles,y);remember(k+tiles,y);
                for(auto& b:course(w,k,originalPage,y,scratch))
                    if(intersects(edge,b)) emit(translate(b,x,z,y),true);
            }
            for(auto id:p.touching) {
                auto& b=builds.at(id);
                if(page(b.x,b.z)==k && band(b.top)==group) {mesh.voids.clear();emit(b,false);}
            }
        }
        if(source.empty() && mesh.shaped.empty()) p.mesh.erase(it);
        else {
            mesh.core=!mesh.voids.empty();
            geometry(k,mesh,mesh.core,source);
            // Publish all levels with the same revision. The two workers
            // already own distinct dirty pages, so no frame-time LOD queue
            // or second traversal of the world is needed.
            size_t used=0;
            buildVolumeLods(source,[&](int level,std::span<const Instance> instances) {
                if(used==mesh.reduced.size()) mesh.reduced.emplace_back();
                auto& out=mesh.reduced[used++];
                out.key=key+level;out.revision=mesh.revision;
                out.extent=mesh.extent;
                out.x0=mesh.x0;out.x1=mesh.x1;out.z0=mesh.z0;out.z1=mesh.z1;
                geometry(k,out,mesh.core,instances);
            },w.caves[k]?&w:nullptr);
            mesh.reduced.resize(used);
        }
    }
    p.dirty.clear();
}
void Volume::rebuild() {
    auto start=std::chrono::steady_clock::now();
    data->rebuilt=0;
    auto& keys=data->changed;
    if(!keys.empty()) data->connectAir();
    // A worker reads only immutable base pages and committed deltas. Pin a
    // batch smaller than the LRU and never evict a page until workers join.
    for(size_t startIndex=0;startIndex<keys.size();startIndex+=64) {
        int count=int(std::min<size_t>(64,keys.size()-startIndex));
        std::array<const Base*,64> pinned{};
        for(int i=0;i<count;++i) {
            int k=keys[startIndex+i];
            auto& p=data->index[k];
            if(p->touching.empty() && p->air.empty() && p->caps.words.empty()) {
                // A boundary or modified tree can still expose this page.
                bool needed=false;
                for(int id:data->w.construction.pages[k].touching) {
                    if(data->trees.contains(id)) needed=true;
                    auto& s=data->w.construction.sites[id];
                    auto& m=data->w.construction.models[s.model];
                    pages({s.x+m.x0,0,s.z+m.z0,s.x+m.x1,1,s.z+m.z1},[&](int n){
                        if(data->index[n] && !data->index[n]->touching.empty()) needed=true;
                    });
                }
                for(int n:{k-1,k+1,k-tiles,k+tiles}) if(n>=0 && n<tiles*tiles && data->index[n] &&
                    !data->index[n]->air.empty()) needed=true;
                if(!needed) {p.reset();continue;}
            }
            data->rebuilt+=int(p->dirty.size());
            pinned[i]=&data->original(k);
        }
        auto task=[&](int i) {
            if(!pinned[i]) return;
            int k=keys[startIndex+i];
            data->meshPage(k,*data->index[k],*pinned[i]);
        };
        if(count<8) {
            for(int i=0;i<count;++i) task(i);
        } else {
            std::atomic<int> nextPage{};
            auto worker=[&]{for(;;) {int i=nextPage++;if(i>=count) break;task(i);}};
            std::jthread other(worker);
            worker();
        }
    }
    if(!keys.empty()) ++data->revision;
    for(int k:keys) data->blocks[blockOf(k)]=data->pageVersions[k]=serial++;
    data->changed.clear();
    data->buildMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
}
Chamber Volume::chamber(Vec eye) const {
    int x=int(floorf(eye.x)),z=int(floorf(eye.z));
    if(x<-half || x>=half || z<-half || z>=half) return {};
    int k=page(x,z),top=(int(floorf(eye.y/(plate*3)))+1)*3;
    auto r=data->courseAir(k,top);
    if(!r || !((*r)[z-oz(k)]&(1u<<(x-ox(k))))) {
        // A free-flying camera inside solid material has no reliable room.
        if(!data->w.filledBelow.empty() && eye.y<data->w.filledBelow[k]) return {-1,{}};
        return {};
    }
    int id=data->root(r->node);
    const auto& node=data->graph[id];
    return node.outside?Chamber{}:Chamber{id,node.limits};
}
bool Volume::reachable(const EditMesh& m,int chamberId) const {
    if(m.voids.empty() || chamberId<0) return true;
    for(int node:m.voids) {
        int id=data->root(node);
        if(chamberId==id || (!chamberId && data->graph[id].outside)) return true;
    }
    return false;
}
float Volume::solidBelow(int k) const {
    float base=data->w.filledBelow.empty()?minLevel*plate:data->w.filledBelow[k];
    auto& p=data->index[k];
    if(p && !p->air.empty()) base=std::min(base,(p->air.begin()->first-3)*plate);
    return base;
}
void Volume::opaqueRows(BoxI a,std::span<uint64_t> rows) const {
    if(a.X-a.x!=64 || rows.size()!=size_t(a.Y-a.y)*(a.Z-a.z)) return;
    auto fill=[&](BoxI b) {
        if(!overlaps(a,b)) return;
        auto mask=(~uint64_t(0)<<(std::max(b.x,a.x)-a.x))&(~uint64_t(0)>>(a.X-std::min(a.X,b.X)));
        for(int y=std::max(a.y,b.y);y<std::min(a.Y,b.Y);++y)
            for(int z=std::max(a.z,b.z);z<std::min(a.Z,b.Z);++z) rows[(y-a.y)*(a.Z-a.z)+z-a.z]|=mask;
    };
    // Fill the regular interior by row masks, without synthesizing core parts.
    pages(a,[&](int k){
        auto& base=data->original(k);
        auto p=data->index[k].get();
        int x=ox(k),z=oz(k);
        for(int top=std::max(minLevel+3,divFloor(a.y,3)*3+3);top<=std::min(base.high,a.Y+2);top+=3) {
            auto holes=p?p->holes(top):nullptr;
            for(int j=std::max(0,a.z-z);j<std::min(N,a.Z-z);++j) {
                uint32_t mask=~0u;
                if(top>base.low) {
                    mask=0;
                    for(int i=0;i<N;++i) if(base.floor[j*N+i]>=top) mask|=1u<<i;
                }
                if(holes) mask&=~(*holes)[j];
                int offset=x-a.x;
                uint64_t line=offset<0?uint64_t(mask)>>-offset:uint64_t(mask)<<offset;
                for(int y=std::max(top-3,a.y);y<std::min(top,a.Y);++y)
                    rows[(y-a.y)*(a.Z-a.z)+z+j-a.z]|=line;
            }
        }
        for(unsigned i=0;i<base.chunk.bricks.size();++i) {
            auto& b=base.chunk.bricks[i];
            if(p && (b.cap?p->caps.has(i):p->removed(b.x,b.z,b.top))) continue;
            occludingForm(translate(b,x,z),fill);
        }
        for(int site:data->w.construction.pages[k].touching)
            data->eachTree(site,[&](Brick b,unsigned){occludingForm(b,fill);});
        if(p) for(auto j:p->touching) occludingForm(data->builds.at(j),fill);
    });
}
uint64_t Volume::revision() const {return data->revision;}
uint64_t Volume::identity() const {return data->identity;}
uint64_t Volume::blockVersion(int k) const {return data->blocks[k];}
uint64_t Volume::pageVersion(int k) const {return data->pageVersions[k];}
bool Volume::exact(int k) const {return data->index[k] && data->index[k]->active;}
bool Volume::tracked(int k) const {return bool(data->index[k]);}
std::span<const EditMesh> Volume::meshes(int k) const {return data->index[k]->mesh;}
uint64_t Volume::shadeVersion() const {return data->shadeVersion;}
std::unordered_map<int,float> Volume::shade() const {
    std::unordered_map<int,float> result;
    for(auto& [id,mask]:data->trees) {
        auto& m=data->w.construction.models[data->w.construction.sites[id].model];
        int total=0,left=0;
        for(unsigned j=m.wood;j<m.parts.bricks.size();++j) {
            auto& b=m.parts.bricks[j];
            int area=b.width()*b.length();
            total+=area;
            if(!mask.has(j)) left+=area;
        }
        if(total && left<total) result.emplace(id,float(left)/total);
    }
    return result;
}
EditStats Volume::stats() const {
    EditStats s;
    s.cached=data->base.size();s.rebuilt=data->rebuilt;s.buildMs=data->buildMs;
    for(auto& p:data->index) if(p) {
        ++s.pages;s.layers+=p->air.size();s.meshes+=p->mesh.size();
        s.bytes+=p->air.size()*(sizeof(CourseAir)+sizeof(int))+p->caps.words.size()*8;
    }
    for(auto& pair:data->trees) s.bytes+=pair.second.words.size()*8;
    for(auto& [key,blob]:data->dormant) s.bytes+=blob->size();
    s.bytes+=data->graph.capacity()*sizeof(Data::VoidNode);
    s.built=data->builds.size();s.bytes+=s.built*sizeof(Brick);
    return s;
}

namespace {
Vec atRay(Vec o,Vec d,float t){return {o.x+t*d.x,o.y+t*d.y,o.z+t*d.z};}
}
void intersectPiece(Hit& hit,const Piece& part,Vec o,Vec d) {
    auto a=box(part.b);
    float nearT=0,farT=hit.distance;
    Vec n{};
    auto axis=[&](float v,float speed,float lo,float hi,Vec normal) {
        if(fabsf(speed)<1e-8f) return v>=lo && v<hi;
        float enter=(lo-v)/speed,leave=(hi-v)/speed;
        if(enter>leave) std::swap(enter,leave);
        if(enter>nearT) {nearT=enter;n=normal;}
        farT=std::min(farT,leave);return farT>=nearT;
    };
    if(!axis(o.x,d.x,float(a.x),float(a.X),{d.x>0?-1.f:1.f,0,0}) ||
       !axis(o.z,d.z,float(a.z),float(a.Z),{0,0,d.z>0?-1.f:1.f})) return;
    float entry=nearT,exit=farT;
    bool body=axis(o.y,d.y,a.y*plate,a.Y*plate,{0,d.y>0?-1.f:1.f,0});
    auto& bpart=part.b;
    auto& desc=parts[bpart.type];
    if(body && cylinder(desc.profile)) {
        float x=o.x-a.x-.5f,z=o.z-a.z-.5f;
        float A=d.x*d.x+d.z*d.z,B=x*d.x+z*d.z,C=x*x+z*z-.49f*.49f;
        if(A<1.e-10f) body=C<=0;
        else if(B*B<A*C) body=false;
        else {
            float root=sqrtf(B*B-A*C),enter=(-B-root)/A;
            if(enter>nearT) {
                nearT=enter;
                float px=x+d.x*enter,pz=z+d.z*enter;
                // The build cursor snaps a curved side to the nearest grid face.
                n=fabsf(px)>fabsf(pz)?Vec{copysignf(1,px),0,0}:Vec{0,0,copysignf(1,pz)};
            }
            body=nearT<=std::min(farT,(-B+root)/A);
        }
    }
    if(body && incline(desc.profile)) {
        float dir=bpart.rotated<2?1.f:-1.f;
        float u=(bpart.rotated&1)?o.z-a.z:o.x-a.x;
        if(dir<0) u=desc.w-u;
        float du=dir*((bpart.rotated&1)?d.z:d.x);
        float sign=desc.profile==Inverted?-1.f:1.f;
        float high=sign*(o.y-(sign>0?a.Y:a.y)*plate);
        auto clip=[&](float f,float df){
            if(fabsf(df)<1.e-7f) return f<=0;
            float t=-f/df;
            if(df>0) farT=std::min(farT,t);
            else if(t>nearT) {nearT=t;n={0,sign,0};}
            return nearT<=farT;
        };
        if(desc.profile==Ridge)
            body=clip(high+u-.5f,d.y+du) && clip(high-u+.5f,d.y-du);
        else {
            float heel=desc.profile==Wedge?0.f:1.f;
            float k=dropFor(desc.profile)/(desc.w-heel);
            body=clip(high+k*(u-heel),sign*d.y+k*du);
        }
    }
    if(body && nearT>.001f && nearT<hit.distance)
        hit={part,atRay(o,d,nearT),n,nearT,true};
    // Intersect real cylindrical studs, including grazing side hits. Studs
    // under another part are occluded by that part's nearer solid face.
    nearT=entry;farT=exit;
    if(!axis(o.y,d.y,a.Y*plate,a.Y*plate+studHeight,{}) || nearT>=hit.distance) return;
    auto p=atRay(o,d,nearT);
    float A=d.x*d.x+d.z*d.z;
    for(int j=a.z;j<a.Z;++j) for(int i=a.x;i<a.X;++i) {
        if(!studAt(part.b,i,j)) continue;
        float x=p.x-i-.5f,z=p.z-j-.5f;
        float B=x*d.x+z*d.z,C=x*x+z*z-studRadius*studRadius;
        float t=nearT;
        if(C>0) {
            if(A<1e-10f || B>=0 || B*B<A*C) continue;
            t+=(-B-sqrtf(B*B-A*C))/A;
        }
        if(t<=farT && t>.001f && t<hit.distance) hit={part,atRay(o,d,t),{0,1,0},t,true};
    }
}
Hit Volume::cast(Vec o,Vec d,float range) const {
    Hit best{};best.distance=range;
    // Short, front-to-back segments bound the work of a near pick even
    // when the camera is inside a tall excavated shaft.
    for(float t=0;t<best.distance;t+=6) {
        auto p=atRay(o,d,t),q=atRay(o,d,std::min(t+6,best.distance));
        BoxI a{int(floorf(std::min(p.x,q.x))),int(floorf((std::min(p.y,q.y)-studHeight)/plate)),
               int(floorf(std::min(p.z,q.z))),int(floorf(std::max(p.x,q.x)))+1,
               int(floorf(std::max(p.y,q.y)/plate))+1,int(floorf(std::max(p.z,q.z)))+1};
        data->visit(a,[&](Piece b){intersectPiece(best,b,o,d);});
    }
    return best;
}
Preview Volume::preview(const Camera& cam,float nx,float ny,float aspect,const Brush& brush,bool walking,float feetY) const {
    Vec f=cam.forward(),right{cosf(cam.yaw),0,-sinf(cam.yaw)};
    Vec up{-sinf(cam.yaw)*sinf(cam.pitch),cosf(cam.pitch),-cosf(cam.yaw)*sinf(cam.pitch)};
    Vec d=atRay(atRay(f,right,nx*aspect*.57735027f),up,ny*.57735027f);
    d=atRay({},d,1.f/sqrtf(d.x*d.x+d.y*d.y+d.z*d.z));
    Preview result{};
    result.ray=d;result.hit=cast(cam.eye,d);
    result.sphere=brush.tool==Tool::Layer;result.radius=brush.radius;
    result.building=brush.tool==Tool::Build;
    if(!result.hit.found) return result;
    auto& h=result.hit;
    if(!result.building) {
        result.allowed=brush.covered || exposed(h.piece);
        return result;
    }
    auto target=box(h.piece.b);
    Brick b{0,0,brush.type,brush.turn,0,false,true,brush.color};
    auto n=h.normal;
    int x=std::clamp(int(floorf(h.point.x)),target.x,target.X-1)-(b.width()-1)/2;
    int z=std::clamp(int(floorf(h.point.z)),target.z,target.Z-1)-(b.length()-1)/2;
    int y=std::clamp(int(floorf(h.point.y/plate)),target.y,target.Y-1);
    if(n.x) x=n.x>0?target.X:target.x-b.width();
    if(n.z) z=n.z>0?target.Z:target.z-b.length();
    int height=parts[b.type].levels;
    if(n.y) y=n.y>0?target.Y:target.y-height;
    else y=std::max(target.y,std::min(y,target.Y-height));
    b.x=int16_t(x);b.z=int16_t(z);b.top=int16_t(y+height);
    result.candidate=b;
    auto e=cam.eye;
    float feet=walking?(std::isfinite(feetY)?feetY:e.y-eyeHeight):e.y-.1f,r=walking?actorRadius:.1f;
    bool player=x<e.x+r && x+b.width()>e.x-r && z<e.z+r && z+b.length()>e.z-r &&
        y*plate<(walking?std::max(feet+actorHeight,e.y+.25f):e.y+.1f) && b.top*plate>feet+.001f;
    result.allowed=!player && free(b);
    return result;
}
bool Volume::stand(Vec& eye,bool spawn) const {
    float x=eye.x,z=eye.z,r=actorRadius;
    if(fabsf(x)+r>=half || fabsf(z)+r>=half) return false;
    int feet=int(roundf((eye.y-eyeHeight)/plate));
    int limit=spawn?int(floorf(eye.y/plate)):feet+3;
    int bottom=std::max(minLevel,feet-18);
    // Walk down to support, never through an intervening roof. When entering
    // from free flight, search down first and then above if embedded in rock.
    auto search=[&](int lo,int hi) {
        BoxI area{int(floorf(x-r)),lo-1,int(floorf(z-r)),int(ceilf(x+r)),hi+12,int(ceilf(z+r))};
        int top=INT_MIN,ceiling=INT_MAX;
        data->visit(area,[&](Piece p){
            if(p.b.top<=hi) top=std::max(top,int(p.b.top));
            else ceiling=std::min(ceiling,p.b.bottom());
        });
        if(top>=lo && top+12<=ceiling) {eye.y=top*plate+eyeHeight;return true;}
        return false;
    };
    if(search(bottom,limit)) return true;
    if(!spawn) return false;
    for(int high=bottom-1;high>=minLevel && high>=feet-900;high-=48)
        if(search(high-47,high)) return true;
    // Entering from inside a solid mountain: look up in bounded slabs.
    // Avoid visiting the entire vertical address space on an invalid spawn.
    int ceiling=std::max(900,feet+12);
    for(int lo=limit+1;lo<=ceiling;lo+=48)
        if(search(lo,lo+47)) return true;
    return false;
}
namespace {
constexpr float strideHeight=3*plate, contactEps=.0015f;
struct Gap {
    float floor=minLevel*plate,ceiling=INFINITY;
    float toeBase=INFINITY;
    bool fits(float feet) const {return ceiling+contactEps>=std::max(floor,feet)+actorHeight;}
};
// Cylinder/rectangle overlap. A ramp contributes the highest point within
// the circular footprint, including the flat one-stud landing at its heel.
Gap clearance(float x,float z,float maxFloor,std::span<const Piece> grid,
              std::span<const Obstacle> debris,bool stepping=false) {
    Gap g;
    auto sample=[&](Vec lo,Vec hi,const Brick* b) {
        float dx=x-std::clamp(x,lo.x,hi.x),dz=z-std::clamp(z,lo.z,hi.z);
        constexpr float rr=actorRadius*actorRadius;
        if(dx*dx+dz*dz>=rr) return;
        if(b && cylinder(parts[b->type].profile)) {
            float a=x-lo.x-.5f,c=z-lo.z-.5f,r=actorRadius+.49f;
            if(a*a+c*c>=r*r) return;
        }
        bool toe=false;
        if(b && incline(parts[b->type].profile)) {
            bool alongZ=b->rotated&1;
            float u=alongZ?z-lo.z:x-lo.x,sideDist=alongZ?dx:dz;
            float len=float(parts[b->type].w);
            if(b->rotated>=2)u=len-u;
            float radius=sqrtf(std::max(0.f,rr-sideDist*sideDist));
            auto kind=parts[b->type].profile;
            float heel=kind==Wedge?0.f:1.f;
            float drop=kind==Ridge?std::max(0.f,fabsf(u-.5f)-radius):
                       dropFor(kind)*std::clamp((u-radius-heel)/(len-heel),0.f,1.f);
            if(kind!=Inverted) hi.y-=drop;
            else lo.y+=drop;
            // A one-course riser may carry a ramp. Its nose is another
            // 0.2/0.3 studs above the base, plus the rise over this substep.
            // Admit only the first contact from the low end, never the high
            // side, an inverted lip, or a full-height rectangular wall.
            constexpr float travel=.16f;
            toe=(kind==Slope || kind==Wedge) ? u-radius>=len-travel :
                 kind==Ridge && fabsf(u-.5f)-radius>=.5f-travel;
        }
        if(hi.y<=maxFloor+contactEps || (toe && stepping && lo.y<=maxFloor+contactEps)) {
            if(hi.y>g.floor) {
                g.floor=hi.y;
                g.toeBase=toe?lo.y:INFINITY;
            }
        } else g.ceiling=std::min(g.ceiling,lo.y);
    };
    for(auto& p:grid) {
        auto a=box(p.b);
        sample({float(a.x),a.y*plate,float(a.z)},{float(a.X),a.Y*plate,float(a.Z)},&p.b);
    }
    for(auto& d:debris)sample(d.lo,d.hi,nullptr);
    return g;
}
}
bool Walker::fits(Vec eye,float level) const {
    return clearance(eye.x,eye.z,level,nearby,{}).fits(level);
}
bool Walker::enter(const Volume& v,Vec& eye) {
    velocity={};grace=buffer=0;grounded=false;
    feet=eye.y-eyeHeight;
    if(fabsf(eye.x)+actorRadius>=half || fabsf(eye.z)+actorRadius>=half) return false;
    // Switching out of flight in mid-air starts a fall at the current eye.
    for(int attempt=0;attempt<2;++attempt) {
        v.query({int(floorf(eye.x-1)),int(floorf(feet/plate))-2,int(floorf(eye.z-1)),
                 int(ceilf(eye.x+1)),int(ceilf((feet+actorHeight)/plate))+1,int(ceilf(eye.z+1))},nearby);
        auto g=clearance(eye.x,eye.z,feet,nearby,{});
        if(g.fits(feet)) {
            grounded=fabsf(feet-g.floor)<contactEps;
            return true;
        }
        if(attempt || !v.stand(eye,true))return false;
        feet=eye.y-eyeHeight;
    }
    return false;
}
void Walker::advance(const Volume& v,Vec& eye,float dt,float vx,float vz,bool jump,
                     std::span<const Obstacle> debris) {
    if(jump)buffer=.13f;
    if(dt<=0)return;
    dt=std::min(dt,.10f);
    // One broad-phase query per frame, even on a slow GPU. Independent
    // substeps bound horizontal travel to about 0.12 studs at sprint speed.
    float pad=actorRadius+14*dt+.1f;
    v.query({int(floorf(eye.x-pad)),int(floorf((feet-52*dt-strideHeight)/plate))-1,int(floorf(eye.z-pad)),
             int(ceilf(eye.x+pad)),int(ceilf((feet+actorHeight+18*dt+strideHeight)/plate))+1,int(ceilf(eye.z+pad))},nearby);
    int count=std::max(1,int(ceilf(dt*120.f)));
    float h=dt/count;
    for(int i=0;i<count;++i) {
        auto probe=[&](float x,float z,float lift){return clearance(x,z,feet+lift,nearby,debris,lift>0);};
        auto g=probe(eye.x,eye.z,0);
        float previousToe=g.toeBase;
        if(grounded && feet-g.floor>contactEps)grounded=false;
        if(grounded)grace=.095f;
        if(grace>0 && buffer>0) {
            velocity.y=15.8f;grounded=false;grace=buffer=0;
        }
        grace=std::max(0.f,grace-h);buffer=std::max(0.f,buffer-h);
        float ax=vx-velocity.x,az=vz-velocity.z;
        float accel=grounded?(vx==0 && vz==0?83.f:61.f):19.f;
        // The input is normalized before integration. A blocked axis must
        // not consume acceleration intended for sliding along the wall.
        velocity.x+=std::clamp(ax,-accel*h,accel*h);
        velocity.z+=std::clamp(az,-accel*h,accel*h);
        auto slide=[&](float& axis,float& speed) {
            if(fabsf(speed)<.0001f)return;
            float start=axis,delta=speed*h;
            auto attempt=[&](float fraction) {
                axis=start+delta*fraction;
                auto dest=probe(eye.x,eye.z,grounded?strideHeight:0);
                if(!dest.fits(feet) || !g.fits(dest.floor))return false;
                g=dest;return true;
            };
            if(!attempt(1)) {
                float lo=0,hi=1;
                for(int j=0;j<7;++j) {
                    float mid=(lo+hi)*.5f;
                    if(attempt(mid))lo=mid;else hi=mid;
                }
                axis=start+delta*lo;speed=0;
            }
            if(grounded)feet=std::max(feet,g.floor);
        };
        slide(eye.x,velocity.x);slide(eye.z,velocity.z);
        if(grounded && std::min(feet,previousToe)-g.floor<=strideHeight+contactEps)feet=g.floor;
        else grounded=false;
        // Only step and ramp displacement is filtered. Jump and fall advance
        // continuously with the body. The camera never crosses a low ceiling.
        float offset=eye.y-eyeHeight-feet;
        if(!grounded) {
            float vy=std::max(-52.f,velocity.y-43.f*h);
            feet+=(velocity.y+vy)*(.5f*h);velocity.y=vy;
            if(velocity.y>0 && feet+actorHeight>=g.ceiling) {
                feet=g.ceiling-actorHeight;velocity.y=0;
            }
            if(feet<=g.floor+contactEps && velocity.y<=0) {
                feet=g.floor;velocity.y=0;grounded=true;
            }
        }
        offset*=expf(-15.f*h);
        eye.y=std::min(g.ceiling-.25f,feet+eyeHeight+std::clamp(offset,-2.5f,2.5f));
    }
}

namespace {
// Little endian Windows file, explicit fields, no ABI-dependent structs.
// Version includes the generator revision. Repeated row masks are run encoded.
struct Snapshot {
    std::vector<uint8_t> bytes;
    size_t cursor=0;
    void put(uint32_t n) {
        for(int i=0;i<4;++i) bytes.push_back(uint8_t(n>>(8*i)));
    }
    uint32_t get() {
        if(cursor+4>bytes.size()) throw std::runtime_error("Truncated snapshot");
        uint32_t v=0;
        for(int i=0;i<4;++i) v|=uint32_t(bytes[cursor++])<<(8*i);
        return v;
    }
    void coord(int64_t v) {put(uint32_t(v));put(uint32_t(uint64_t(v)>>32));}
    int64_t coord() {uint64_t lo=get();return int64_t(lo|(uint64_t(get())<<32));}
    void mask(const Mask& m) {
        put(unsigned(m.words.size()));
        for(auto n:m.words){put(uint32_t(n));put(uint32_t(n>>32));}
    }
    void readMask(Mask& m) {
        unsigned size=get();
        if(size>4096) throw std::runtime_error("Invalid part mask");
        m.words.resize(size);
        for(auto& n:m.words){n=get();n|=uint64_t(get())<<32;}
    }
    uint32_t sum() const {uint32_t v=2166136261u;for(auto b:bytes) v=(v^b)*16777619;return v;}
};
constexpr unsigned format=0x0345574c;
enum Record : unsigned { End, Ground, Forest, Addition };
}
std::vector<uint8_t> Volume::snapshot(const Camera* camera,bool includeDormant) const {
    Snapshot s;
    s.put(format);s.put(data->w.seedValue());s.put(data->density);
    s.coord(data->w.origin.x);s.coord(data->w.origin.z);
    Camera c=camera?*camera:Camera{};
    for(float f:{c.eye.x,c.eye.y,c.eye.z,c.yaw,c.pitch}) s.put(std::bit_cast<uint32_t>(f));
    if(includeDormant) for(auto& [key,blob]:data->dormant)
        s.bytes.insert(s.bytes.end(),blob->begin(),blob->end());
    auto header=[&](Record kind,int x,int z) {
        s.put(kind);s.coord(data->w.origin.x+x);s.coord(data->w.origin.z+z);
    };
    for(int k=0;k<tiles*tiles;++k) if(data->index[k]) {
        auto& p=*data->index[k];
        if(p.air.empty() && p.caps.words.empty()) continue;
        header(Ground,ox(k),oz(k));s.mask(p.caps);s.put(unsigned(p.air.size()));
        for(auto& [y,a]:p.air) {
            s.put(y);
            for(int i=0;i<N;) {
                int j=i+1;while(j<N && a[j]==a[i]) ++j;
                s.put(j-i);s.put(a[i]);i=j;
            }
        }
    }
    for(auto& [id,m]:data->trees) {
        header(Forest,(id%treeCells)*treeCell-half,(id/treeCells)*treeCell-half);
        s.mask(m);
    }
    for(auto& [id,b]:data->builds) {
        header(Addition,b.x,b.z);
        s.put(uint16_t(b.top)|(b.type<<16)|(int(b.rotated)<<24));s.put(b.rgba);
    }
    s.put(End);s.put(s.sum());
    return std::move(s.bytes);
}
std::function<void(Volume&)> Volume::transfer(Origin to) const {
    // Capture only logical data. No asynchronous access to mutable pages,
    // tree masks or the renderer is allowed.
    return [to,records=snapshot(nullptr,false),cold=data->dormant](Volume& next) mutable {
        Snapshot s{std::move(records)};
        s.bytes.resize(s.bytes.size()-8);
        for(int64_t z=(to.z-half)/shiftSize;z<(to.z+half)/shiftSize;++z)
            for(int64_t x=(to.x-half)/shiftSize;x<(to.x+half)/shiftSize;++x) {
                auto it=cold.find({x,z});
                if(it==cold.end()) continue;
                auto& bytes=*it->second;
                s.bytes.insert(s.bytes.end(),bytes.begin(),bytes.end());cold.erase(it);
            }
        s.put(End);s.put(s.sum());
        if(next.data->w.origin!=to || !next.restore(std::move(s.bytes)))
            throw std::runtime_error("Edit transfer failed");
        for(auto& [key,blob]:cold) {
            auto& dst=next.data->dormant[key];
            if(!dst) dst=std::move(blob);
            else dst->insert(dst->end(),blob->begin(),blob->end());
        }
        next.rebuild();
    };
}
bool Volume::location(const std::filesystem::path& path,uint32_t& seed,Origin& o,Camera& cam) {
    std::ifstream in(path,std::ios::binary);
    Snapshot s;s.bytes.resize(48);
    if(!in.read(reinterpret_cast<char*>(s.bytes.data()),48) || s.get()!=format) return false;
    seed=s.get();s.get();o={s.coord(),s.coord()};
    if(o.x%shiftSize || o.z%shiftSize || o.x<-(1ll<<50) || o.z<-(1ll<<50) ||
       o.x>(1ll<<50) || o.z>(1ll<<50)) return false;
    for(float* v:{&cam.eye.x,&cam.eye.y,&cam.eye.z,&cam.yaw,&cam.pitch}) {
        *v=std::bit_cast<float>(s.get());if(!std::isfinite(*v)) return false;
    }
    return fabsf(cam.eye.x)<half && fabsf(cam.eye.z)<half && fabsf(cam.eye.y)<1.e6f;
}
bool Volume::save(const std::filesystem::path& path,const Camera* camera) const {
    auto bytes=snapshot(camera);
    if(bytes.size()>256*1024*1024) return false;
    auto temp=path;temp+=".tmp";
    std::ofstream out(temp,std::ios::binary);
    out.write(reinterpret_cast<char*>(bytes.data()),bytes.size());out.close();
    if(!out) return false;
    std::error_code ec;
    std::filesystem::rename(temp,path,ec);
    return !ec;
}
bool Volume::load(const std::filesystem::path& path) {
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    auto n=in.tellg();
    if(!in || n<20 || n>256*1024*1024) return false;
    std::vector<uint8_t> bytes(static_cast<size_t>(n));
    if(!in.seekg(0).read(reinterpret_cast<char*>(bytes.data()),n)) return false;
    return restore(std::move(bytes));
}
bool Volume::restore(std::vector<uint8_t> bytes) {
    if(bytes.size()<20) return false;
    Snapshot s{std::move(bytes)};
    try {
        s.cursor=s.bytes.size()-4;auto check=s.get();s.bytes.resize(s.bytes.size()-4);s.cursor=0;
        if(check!=s.sum() || s.get()!=format || s.get()!=data->w.seedValue()) return false;
        int d=int(s.get());if(d<0 || d>100) return false;
        s.cursor=48;
        Volume restored(data->w,d);
        auto& t=*restored.data;
        std::vector<Brick> additions;
        for(;;) {
            auto start=s.cursor;
            unsigned type=s.get();if(type==End) break;
            auto gx=s.coord(),gz=s.coord();
            if(gx<-(1ll<<55) || gz<-(1ll<<55) || gx>(1ll<<55) || gz>(1ll<<55)) return false;
            auto x=gx-t.w.origin.x,z=gz-t.w.origin.z;
            bool live=x>=-half && z>=-half && x<half && z<half;
            if(type==Ground) {
                if(x%N || z%N) return false;
                int k=live?page(int(x),int(z)):0;
                Page discard;
                auto& p=live?t.ensure(k):discard;
                s.readMask(p.caps);
                if(live && !p.caps.words.empty()) t.activate(k);
                for(unsigned l=s.get();l;--l) {
                    int y=int(s.get());
                    if(y<=minLevel || y>maxLevel || y%3) return false;
                    auto& a=p.air[y];
                    uint32_t horizontal=0;
                    for(int i=0;i<N;) {
                        int run=int(s.get());if(run<=0 || run>N-i) return false;
                        auto row=s.get();std::fill_n(a.data()+i,run,row);i+=run;horizontal|=row;
                    }
                    if(!live) continue;
                    t.dirtyCourse(k,y,false);
                    if((horizontal&1) && k%tiles) t.dirtyCourse(k-1,y,false);
                    if((horizontal>>31) && k%tiles<tiles-1) t.dirtyCourse(k+1,y,false);
                    if(a[0] && k>=tiles) t.dirtyCourse(k-tiles,y,false);
                    if(a[N-1] && k<tiles*(tiles-1)) t.dirtyCourse(k+tiles,y,false);
                }
            } else if(type==Forest) {
                if(x%treeCell || z%treeCell) return false;
                Mask m;s.readMask(m);
                if(live) {
                    int id=int((z+half)/treeCell*treeCells+(x+half)/treeCell);
                    auto& site=t.w.construction.sites[id];
                    if(site.threshold>100) return false;
                    auto& model=t.w.construction.models[site.model].parts;
                    for(unsigned i=0;i<model.bricks.size();++i) if(m.has(i))
                        t.touch(box(translate(model.bricks[i],site.x,site.z,site.base)),treeOwner(t.w,id));
                    t.trees[id]=std::move(m);t.shadeVersion=serial++;
                }
            } else if(type==Addition) {
                auto yt=s.get();
                Brick b{0,0,uint8_t(yt>>16),uint8_t(yt>>24),int16_t(yt),false,true,s.get()};
                if(b.type>=partCount || b.rotated>3 || b.top>maxLevel || b.bottom()<minLevel) return false;
                live=live && x+b.width()<=half && z+b.length()<=half;
                if(live) {b.x=int16_t(x);b.z=int16_t(z);additions.push_back(b);}
            } else return false;
            if(!live) t.park(gx,gz,s.bytes.data()+start,s.bytes.data()+s.cursor);
        }
        if(s.cursor!=s.bytes.size()) return false;
        // A dormant addition can precede its supporting excavation in the file.
        for(auto b:additions) {
            if(!restored.free(b)) return false;
            t.insert(b);
        }
        data.swap(restored.data);
        return true;
    } catch(const std::runtime_error&) {return false;}
}
}
