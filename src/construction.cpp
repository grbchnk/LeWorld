#include "world.hpp"
#include <unordered_map>
#include <stdexcept>

namespace lw {
namespace {
constexpr int N=tileSize;
int pageAt(int x,int z) { return ((z+half)/N)*tiles+(x+half)/N; }
}

// Keep a single owner even when an assembly spans several terrain pages.
// All overlapped pages participate in contact queries. No duplicated pieces.
void World::indexConstruction() {
    auto& c=construction;
    c.pages.resize(tiles*tiles);
    for(int k=0;k<tiles*tiles;++k) {
        c.pages[k].extent=bounds[k];c.pages[k].special=caves[k]!=0;
    }
    std::vector<bool> custom(c.models.size());
    for(size_t i=0;i<custom.size();++i) {
        auto& bs=c.models[i].parts.bricks;
        custom[i]=std::any_of(bs.begin(),bs.end(),[](auto& b){return !parts[b.type].solidBox;});
    }
    for(int id=0;id<int(c.sites.size());++id) {
        auto& p=c.sites[id];
        if(p.threshold>100) continue;
        auto& m=c.models[p.model];
        auto& root=m.parts.bricks.front();
        int key=pageAt(p.x+root.x,p.z+root.z);
        auto& owner=c.pages[key];
        owner.owned.push_back(id);
        if(custom[p.model]) owner.special=true;
        int x=p.x+half-(key%tiles)*N,z=p.z+half-(key/tiles)*N;
        owner.margin=std::max({owner.margin,-x-m.x0,-z-m.z0,x+m.x1-N,z+m.z1-N});
        if(owner.margin>16) throw std::runtime_error("Assembly exceeds page halo");
        for(int j=(p.z+half+m.z0)/N;j<=(p.z+half+m.z1-1)/N;++j)
            for(int i=(p.x+half+m.x0)/N;i<=(p.x+half+m.x1-1)/N;++i)
                c.pages[j*tiles+i].touching.push_back(id);
        for(int j=m.z0;j<m.z1;++j) for(int i=m.x0;i<m.x1;++i) {
            int k=(p.z+half+j)*span+p.x+half+i;
            // An overhanging branch can just touch a tile or a ramp.
            // A density threshold must never turn that surface into a stud.
            if(c.covered[k]!=255 && m.bottom[j*N+i]!=INT16_MAX && surfacePlates(k)==p.base+m.bottom[j*N+i])
                c.covered[k]=uint8_t(p.threshold);
        }
    }
    // Same 2x2 filter and rounding as surface() in the terrain vertex shader.
    // The logical placement and all joints keep their exact integer positions.
    for(int level=0;level<5;++level) {
        int n=span>>level;
        if(level) {
            const auto& prev=level==1?heights:c.surfaceMips[level-2];
            auto& next=c.surfaceMips[level-1];
            next.resize(n*n);
            for(int j=0;j<n;++j) for(int i=0;i<n;++i) {
                int k=4*j*n+2*i;
                // Never let material bits alter the first height mip.
                const int mask=level==1?0xffc0:0xffff;
                int sum=(prev[k]&mask)+(prev[k+1]&mask)+(prev[k+2*n]&mask)+(prev[k+2*n+1]&mask);
                next[j*n+i]=uint16_t((sum+2)/4);
            }
        }
        for(auto& p:c.sites) if(p.threshold<=100) {
            auto& m=c.models[p.model];
            auto& root=m.parts.bricks.front();
            int x=p.x+root.x,z=p.z+root.z;
            int k=((z+half)>>level)*n+((x+half)>>level);
            p.anchor[level]=level?int(std::nearbyint(c.surfaceMips[level-1][k]/64.f)):p.base;
            auto& extent=c.pages[pageAt(x,z)].extent;
            extent.low=std::min(extent.low,(p.anchor[level]-1)*plate);
            extent.high=std::max(extent.high,(p.anchor[level]+m.height+1)*plate);
        }
    }
}

void World::buildRegion(int tx,int tz,int density,Region& out,bool contacts) const {
    build(tx,tz,out.chunk);
    finishRegion(tx,tz,density,out,contacts);
}

void World::finishRegion(int tx,int tz,int density,Region& out,bool contacts) const {
    const int key=tz*tiles+tx,ox=tx*N-half,oz=tz*N-half;
    auto& page=construction.pages[key];
    auto& chunk=out.chunk;
    out.ids.clear();out.boundary.clear();
    out.groundParts=chunk.bricks.size();
    if(contacts) out.ids.reserve(out.groundParts);
    if(contacts) for(int k=0;k<int(out.groundParts);++k) out.ids.push_back({-1-key,k});
    if(density && !page.touching.empty()) {
        // A drawing cache never queries the connection graph.
        if(contacts) {
            // Resolve the actual supporting part. A footprint can straddle a
            // page edge or connect to a cap across a seam between two bricks.
            int support[N*N];
            std::fill_n(support,N*N,-1);
            for(int k=0;k<int(out.groundParts);++k) {
                auto& b=chunk.bricks[k];
                if(!b.visible) continue;
                for(int j=b.z;j<b.z+b.length();++j) for(int i=b.x;i<b.x+b.width();++i)
                    if(studAt(b,i,j) && surfacePlates((tz*N+j)*span+tx*N+i)==b.top) support[j*N+i]=k;
            }
            for(int id:page.touching) {
                auto& p=construction.sites[id];
                if(p.threshold>density) continue;
                auto& partsHere=construction.models[p.model].parts;
                for(int k=0;k<int(partsHere.bricks.size());++k) {
                    auto& b=partsHere.bricks[k];
                    int x=p.x-ox+b.x,z=p.z-oz+b.z,y=p.base+b.bottom();
                    for(int j=std::max(0,z);j<std::min(N,z+b.length());++j)
                        for(int i=std::max(0,x);i<std::min(N,x+b.width());++i) {
                            int lower=support[j*N+i];
                            if(lower>=0 && chunk.bricks[lower].top==y)
                                out.boundary.push_back({out.ids[lower],{id,k},ox+i,oz+j,y});
                        }
                }
            }
        }
        std::erase_if(chunk.studs,[&](Stud s){
            int k=(tz*N+s.z)*span+tx*N+s.x;
            int required=construction.covered[k];
            return required && required<=density && surfacePlates(k)==s.top;
        });
    }
    out.groundStuds=chunk.studs.size();
    for(int id:page.owned) {
        auto& p=construction.sites[id];
        if(p.threshold>density) continue;
        auto& model=construction.models[p.model];
        int k=0;
        for(auto b:model.parts.bricks) {
            b.x+=int16_t(p.x-ox);b.z+=int16_t(p.z-oz);b.top+=int16_t(p.base);
            if(contacts) out.ids.push_back({id,k++});
            chunk.bricks.push_back(b);
        }
        for(auto stud:model.parts.studs) {
            stud.x+=int16_t(p.x-ox);stud.z+=int16_t(p.z-oz);stud.top+=int16_t(p.base);
            chunk.studs.push_back(stud);
        }
    }
}

// Build the stud graph on demand, independently of visibility, LOD and
// draw order. Inter-page edges belong to the page of the supporting stud.
std::vector<Connection> Region::connections(int tx,int tz) const {
    auto result=boundary;
    auto key=[](int x,int y,int z){return (y*64+z+16)*64+x+16;};
    std::unordered_map<int,PartId> tops;
    for(size_t k=0;k<chunk.bricks.size();++k) {
        auto& b=chunk.bricks[k];
        for(int j=b.z;j<b.z+b.length();++j) for(int i=b.x;i<b.x+b.width();++i)
            if(studAt(b,i,j)) tops.emplace(key(i,b.top,j),ids[k]);
    }
    for(size_t k=0;k<chunk.bricks.size();++k) {
        auto& b=chunk.bricks[k];
        for(int j=b.z;j<b.z+b.length();++j) for(int i=b.x;i<b.x+b.width();++i) {
            if(!baseAt(b,i,j)) continue;
            auto it=tops.find(key(i,b.bottom(),j));
            if(it==tops.end()) continue;
            if(it->second.source<0 && ids[k].source>=0) continue; // already resolved in boundary
            result.push_back({it->second,ids[k],tx*N-half+i,tz*N-half+j,b.bottom()});
        }
    }
    return result;
}
}
