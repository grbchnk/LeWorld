#include "scene.hpp"
#include "volume_lod.hpp"
#include <bit>
#include <ostream>
#include <stdexcept>

namespace lw {
namespace {
void require(bool v,const char* why) {if(!v) throw std::runtime_error(why);}
int height(const World& w,int x,int z,int l) {
    if(!l)return w.surfacePlates(z*span+x);
    auto& data=w.construction.surfaceMips[l-1];
    return int(std::nearbyint(data[(z>>l)*(span>>l)+(x>>l)]/64.f));
}
void bracket(std::ostream& log) {
    // Suspended lintel, two feet, a free tip and contrasting paint.
    std::vector<Instance> boxes;
    for(int x=0;x<8;++x) for(int y=1;y<=4;++y) if(!x || x==7 || y==4)
        boxes.push_back({{x+.5f,float(y),.5f},y==4?0xff2244ccu:0xffbb4422u,1,1,1,1});
    boxes.push_back({{6.5f,4,1.5f},0xff2244ccu,1,1,1,1});
    int passes=0;
    buildVolumeLods(boxes,[&](int,std::span<const Instance> lod){
        ++passes;
        for(int x=0;x<8;++x) for(int y=1;y<=4;++y) for(int z=0;z<2;++z) {
            auto dye=[&](auto& src) {
                for(auto& b:src)
                    if(fabsf(b.position.x-(x+.5f))<.5f*b.width && fabsf(b.position.z-(z+.5f))<.5f*b.length &&
                       y-.5f<b.position.y && y-.5f>b.position.y-b.depth) return b.rgba;
                return 0u;
            };
            require(dye(boxes)==dye(lod),"LOD filled empty space or mixed materials");
        }
    });
    require(passes>0,"No reduction for test arch");
    log<<"Exact synthetic arch and pigment boundaries OK, "<<passes<<" reductions\n";
}
}
static void testProjected(const World& w,std::ostream& log) {
    Settings s;
    constexpr float focal=720*.8660254f;
    std::array<int,biomeCount> checked{};
    int merged=0;
    for(int key=0;key<tiles*tiles;++key) {
        auto& e=w.terrainError[key];
        int x0=key%tiles*tileSize,z0=key/tiles*tileSize;
        auto far=projectedLOD(s,e,780.f,focal);
        require(!far.coverage && far.level>=2,"Distant terrain retained full resolution");
        merged+=std::popcount(e.coarseVault);
        std::array<int,4> peak{};
        for(int z=z0;z<z0+tileSize;++z) for(int x=x0;x<x0+tileSize;++x) {
            ++checked[w.at(x/2,z/2).biome];
            for(int i=1;i<levels;++i)peak[i-1]=std::max(peak[i-1],abs(height(w,x,z,0)-height(w,x,z,i)));
        }
        for(int i=0;i<4;++i)require(peak[i]==e.peak[i],"Wrong baked height residual");
        // Decode the actual vertex index ranges. Include the unsplit lower
        // grid, mid-morph and all major transitions, even at nondefault LOD.
        for(int l=0;l<levels;++l) for(float blend:{0.f,.5f,1.f}) {
            if(l==4 && blend>0) continue;
            uint8_t base[256]{},roof[256]{};
            terrainPatches(float(x0),float(z0),{0,blend,l},w.roofMask[key],w.roofQuads[key],w.caves[key],
                [&](int bucket,Patch p) {
                    int code=int(fabsf(p.stride)),d=code&31;
                    int width=(32>>gridIndex[bucket])*d;
                    require(width==((code&quarterPatch)?4:(code&subPatch)?8:32),"Screen patch width");
                    int level=std::countr_zero(unsigned(d));
                    require(!l || level>0,"Full mesh at distance");
                    for(int z=int(p.z);z<p.z+width;z+=2) for(int x=int(p.x);x<p.x+width;x+=2) {
                        int id=(z-z0)/2*16+(x-x0)/2;
                        require(id>=0 && id<256,"Screen patch bounds");
                        int limit=shelfLimit(w.roofMask[key],x-x0,z-z0,&e);
                        require(level==std::min(l,limit) && (level<limit || p.morph==0),"Anchor mismatch");
                        auto gap=w.vault(x/2,z/2);
                        auto v=w.vault(((x&-d)+d/2)/2,((z&-d)+d/2)/2);
                        require(bool(v.ceiling)==bool(gap.ceiling),"Lost or invented portal");
                        if(code&roofPatch) {if(v.ceiling) ++roof[id];continue;}
                        ++base[id];
                        if(!v.ceiling)continue;
                        require(d<=4 && abs(v.floor-gap.floor)<=3 && abs(v.ceiling-gap.ceiling)<=3,
                            "Unsafe vault reduction");
                        require(height(w,x,z,level)>v.ceiling && v.ceiling>v.floor,"Reversed vault");
                        if(level==1 && p.morph>0) {
                            auto parent=w.vault(x/4*2+1,z/4*2+1);
                            require(parent.ceiling && parent.ceiling<height(w,x,z,2) &&
                                std::max(parent.floor,v.floor)<std::min(parent.ceiling,v.ceiling),"Blocked portal morph");
                        }
                    }
                },&e);
            for(int i=0;i<256;++i) require(base[i]==1 && roof[i]==bool(w.vault(x0/2+i%16,z0/2+i/16).ceiling),
                                            "Layer coverage mismatch");
        }
    }
    auto detail=[&](const TerrainError& e,float f) {
        auto p=projectedLOD(s,e,320,f);
        return p.level+p.morph;
    };
    TerrainError ridge{{6,28,40,60}};
    require(detail(ridge,300)>detail(ridge,focal) && detail({},focal)>detail(ridge,focal),"Screen response");
    log<<"Screen LOD: "<<merged<<" certified 8x8 vault patches, distant studs by biome";
    for(auto count:checked)log<<" "<<count;
    log<<"\n";
}
void testLods(const World& w,std::ostream& log) {
    testProjected(w,log);
    bracket(log);
    int cavities=0,tints=0;
    const auto atlas=w.tintAtlas();
    for(int z=0;z<side;++z) for(int x=0;x<side;++x) {
        auto header=atlas.at((z/16*80+x/16)*8+(z%16)/2);
        uint32_t bit=1u<<((z&1)*16+(x&15));
        require(bool(header.floor&bit)==bool(w.vault(x,z).ceiling),"Atlas presence");
        if(header.floor&bit)
            require(atlas.at(header.soffit+std::popcount(header.floor&(bit-1)))==w.tintAt(x,z),"Atlas address");
    }
    log<<"Tint atlas bytes "<<atlas.size()*sizeof(VaultTint)<<"\n";
    int missing[5]{},invented[5]{},pillars[5]{},wrongFloor[5]{};
    int worst=0,wx=0,wz=0,wlevel=0;
    uint64_t comparisons=0;
    Chunk c;
    for(int key=0;key<tiles*tiles;++key) {
        int tx=key%tiles,tz=key/tiles,x0=tx*tileSize,z0=tz*tileSize;
        uint16_t mask=w.roofMask[key];
        uint16_t reference=0;
        for(int z=0;z<32;z+=2) for(int x=0;x<32;x+=2)
            if(w.vault((x+x0)/2,(z+z0)/2).ceiling) reference|=uint16_t(1u<<(z/8*4+x/8));
        require(reference==mask,"Bad roof mask");
        if(!mask) continue;
        w.build(tx,tz,c);
        for(auto& b:c.bricks) if(!b.cap) {
            for(int z=b.z+(b.z&1);z<b.z+b.length();z+=2)
                for(int x=b.x+(b.x&1);x<b.x+b.width();x+=2) {
                    int i=(z0+z)/2*side+(x0+x)/2;
                    auto gap=w.vaults[i];auto tint=w.tintAt(i%side,i/side);
                    if(!gap.ceiling) continue;
                    if(b.top==gap.floor) {require(tint.floor==b.rgba,"Floor dye");++tints;}
                    if(b.bottom()==gap.ceiling) {require(tint.soffit==b.rgba,"Ceiling dye");++tints;}
                }
        }
        // Recreate the original shader's representative-point rule on the
        // original height mips. One observation per 2x2 vault address.
        for(int z=z0;z<z0+32;z+=2) for(int x=x0;x<x0+32;x+=2) {
            auto v=w.vault(x/2,z/2);
            if(v.ceiling) {
                ++cavities;
                auto tint=w.tintAt(x/2,z/2);
                require(tint.floor && tint.soffit,"Empty tint");
                wrongFloor[0]+=w.colors[z*span+x]!=tint.floor;
            }
            for(int l=1;l<5;++l) {
                int mid=(1<<l)/2;
                auto g=w.vault((((x>>l)<<l)+mid)/2,(((z>>l)<<l)+mid)/2);
                int h=height(w,x,z,l);
                bool was=g.ceiling && h>=g.ceiling;
                missing[l]+=v.ceiling && !was;
                invented[l]+=!v.ceiling && was;
                if(v.ceiling && !was && h-v.floor>=30) {
                    ++pillars[l];
                    if(h-v.floor>worst) {worst=h-v.floor;wx=x-half;wz=z-half;wlevel=l;}
                }
            }
        }
        // Decode the actual draw buckets and strides. Check coverage, parent
        // continuity and cavity dimensions for all 1024 footprint samples.
        std::array<float,1024> endHeights{};
        for(int lod=0;lod<5;++lod) for(float morph:{0.f,.5f,1.f}) {
            if(lod==4 && morph>0) continue;
            uint8_t lower[1024]{},upper[1024]{};
            terrainPatches(float(x0),float(z0),{0,morph,lod},mask,w.roofQuads[key],true,[&](int bucket,Patch p){
                int code=int(-p.stride),stride=code&31;
                int level=std::countr_zero(unsigned(stride));
                int width=(32>>gridIndex[bucket])*stride;
                require(width==((code&quarterPatch)?4:(code&subPatch)?8:32),"Draw index range");
                for(int z=int(p.z);z<p.z+width;++z) for(int x=int(p.x);x<p.x+width;++x) {
                    int i=(z-z0)*32+x-x0;
                    require(i>=0 && i<1024,"Patch bounds");
                    auto v=w.vault(x/2,z/2);
                    if(v.ceiling) require(level<=1 && (level==0 || p.morph==0),"Mixed vault parent");
                    int sampleX=((x>>level)<<level)+stride/2;
                    int sampleZ=((z>>level)<<level)+stride/2;
                    auto sample=w.vault(sampleX/2,sampleZ/2);
                    require(v==sample,"False or lost roof");
                    if(code&roofPatch) {if(sample.ceiling) ++upper[i];continue;}
                    ++lower[i];
                    float h=std::lerp(float(height(w,x,z,level)),float(height(w,x,z,level+1)),p.morph);
                    if(v.ceiling) require(h>v.ceiling && v.ceiling>v.floor,"Reversed prism");
                    if(lod && morph==0) require(endHeights[i]==h,"Discontinuous morph");
                    if(morph==1) endHeights[i]=h;
                }
            });
            for(int i=0;i<1024;++i) {
                auto gap=w.vault((x0+i%32)/2,(z0+i/32)/2);
                require(lower[i]==1 && upper[i]==uint8_t(gap.ceiling!=0),"Overlapping or missing patches");
                ++comparisons;
            }
        }
    }
    require(tints==2*cavities,"Missing floor/ceiling tint");
    log<<"seed "<<w.seedValue()<<" origin "<<w.origin.x<<","<<w.origin.z<<" vaults "<<cavities
       <<" dye checks "<<tints<<" old floor vs top RGBA mismatch "<<wrongFloor[0]<<"\n";
    for(int l=1;l<=4;++l) log<<"old L"<<l<<" lost "<<missing[l]<<" false "<<invented[l]
        <<" filled >=30 plates "<<pillars[l]<<"\n";
    log<<"worst old gap fill "<<worst<<" plates at local x,z "<<wx<<","<<wz<<" L"<<wlevel<<"\n";
    log<<"new footprint checks "<<comparisons<<" lost 0 false 0 gaps filled 0 transition errors 0\n";
}
}
