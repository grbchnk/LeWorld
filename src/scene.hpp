#pragma once
#include "mesh.hpp"
#include "edit.hpp"
#include "visibility.hpp"
#include <unordered_map>
#include <bit>

namespace lw {
struct Pair { float x,y; bool operator==(const Pair&) const=default; };
struct Plane {float x,y,z,w;};
struct Matrix {float m[4][4];};
struct Camera {
    Vec eye;
    float yaw, pitch;
    Vec forward() const;
    Matrix matrix(float aspect) const;
};
Camera viewpoint(const World& world,int number,int density=65);
Camera route(const World& world,float t);

enum Mode { Hybrid, Shells, Terrain };
inline constexpr float lodScales[]={.67f,1.f,1.52f};
inline constexpr const char* modeName[]={"Hybrid","Shells","Terrain"};
enum StudMode { Auto, Analytic, Polygon, Filtered, Off, studModes };
inline constexpr const char* studName[]={"Auto","Cylinder","Mesh","Filtered","Off"};
constexpr int levels=5;
constexpr int localRange=960, maxView=3072, maxStud=352, maxBrick=384, maxTerrain=250;
struct Settings {
    Mode mode=Hybrid;
    int quality=1;
    bool tint=false, cull=true, hud=true, metrics=true, vsync=true;
    uint8_t inspect=0; // 1 full catalogue, 2 new profiles
    unsigned aa=4;
    StudMode studs=Auto;
    bool trees=true,farDetail=true;
    int density=65,treeRange=0;
    int farScale=100,viewDistance=832;
    bool compute=true;
    bool volumeLod=true,occlusion=true,freeze=false,showVisibility=false;
    bool screenLod=true;
    bool legacy=false; // reference path used by the three short comparisons
    int grid=3,faces=2,probe=0,raster=1;
    bool menu=false;
    int studRange=144,brickRange=160,terrainRange=100;
    int localDistance() const {return std::min(localRange,viewDistance);}
    float studRadiusLimit() const { return studRange*lodScales[quality]; }
    float brickRadiusLimit() const { return brickRange*lodScales[quality]; }
    int structureLimit() const {
        return treeRange?std::max(treeRange,int(ceilf(thresholds()[0]+20.f))):0;
    }
    bool operator==(const Settings&) const=default;
    bool adaptive() const {return screenLod && !legacy;}
    // Drawing constants and UI state do not change instance selection.
    Settings selection() const {
        auto s=*this;
        s.hud=s.menu=s.metrics=s.vsync=s.tint=s.showVisibility=s.farDetail=false;
        s.aa=0;
        return s;
    }
    bool volumes() const {return mode==Hybrid && studs<Filtered;}
    std::array<float,4> thresholds() const {
        float s=terrainRange*.01f*lodScales[quality];
        // Keep a 1:1 support surface while volumetric studs are visible.
        float first=std::max({174.f*s,studRadiusLimit()+60,brickRadiusLimit()+24,96.f});
        float second=std::max(302*s,first+72);
        float third=std::max(585*s,second+96);
        return {first,second,third,std::max(1120*s,third+160)};
    }
};
struct PageLOD {
    float coverage,morph;
    int level;
};
PageLOD pageLOD(const Settings&,float distance);
PageLOD projectedLOD(const Settings&,const TerrainError&,float distance,float focal);
// CullCS can write a texel to both mesh and ray streams during a fade.
// The two mesh streams are each confined to a square enclosing the
// projected cylinder radius. +2 covers half-stud centres and FP rounding.
inline unsigned studBufferLayout(unsigned pages,float focal,float quality) {
    auto side=unsigned(ceilf(2*std::max(.72f,.6f*focal*quality/16.f)))+2;
    return std::min(pages*tileSize*tileSize,side*side);
}
// Full pages and 8x8 / 4x4 subdivisions share the same index buffers. Group by
// logical distance first, so that a near roof always uses the same raster
// target and coverage as the floor. The two far subdivisions use L2 timing.
constexpr int regularBucket[]={0,3,6,10,11};
constexpr int gridBuckets=12;
constexpr int gridIndex[gridBuckets]={0,2,3,1,3,4,2,3,4,5,3,4};
constexpr int logicalLevel[gridBuckets]={0,0,0,1,1,1,2,2,2,2,3,4};
struct Patch { float x,z,stride,coverage,morph; };
constexpr int quarterPatch=128,subPatch=64,roofPatch=32;
inline int patchLimit(uint16_t mask,int k,const TerrainError* plan) {
    if(!(mask&(1u<<k))) return plan && !(plan->sharp&(1u<<k))?3:2;
    return plan && (plan->coarseVault&(1u<<k))?2:1;
}
inline int shelfLimit(uint16_t mask,int x,int z,const TerrainError* plan=nullptr) {
    return mask?patchLimit(mask,4*(z/8)+x/8,plan):levels-1;
}
template<class F> void terrainPatches(float x,float z,PageLOD p,uint16_t mask,uint64_t quads,bool halo,F send,const TerrainError* plan=nullptr) {
    if(p.coverage>=1) return;
    if(!mask) {
        float stride=float(1<<p.level);
        send(regularBucket[p.level],Patch{x,z,halo?-stride:stride,p.coverage,p.morph});
        return;
    }
    // A vault is authored per 2x2 studs. A mixed parent can neither choose
    // a single representative roof nor average a solid cliff into the gap.
    // With no morph all 16 lower shelves use identical sampling. A
    // single grid has the same coverage and needs no internal skirts.
    bool whole=plan && p.level==1 && p.morph==0;
    if(!p.level || whole) send(regularBucket[p.level],Patch{x,z,whole?-2.f:-1.f,p.coverage,p.morph});
    for(int k=0;k<16;++k) {
        bool hollow=(mask>>k)&1;
        if((!p.level || whole) && !hollow) continue;
        int limit=patchLimit(mask,k,plan);
        int l=std::min(p.level,limit);
        float morph=l<limit?p.morph:0.f;
        int bucket=p.level>=2?regularBucket[2]+l:regularBucket[p.level]+1;
        float code=float(subPatch+(1<<l));
        float a=x+8*(k%4),b=z+8*(k/4);
        if(p.level && !whole) send(bucket,Patch{a,b,-code,p.coverage,morph});
        if(!hollow) continue;
        // Split only sparse upper patches. With three or four quadrants
        // present the extra instances would save at most four coarse cells.
        unsigned occupied=unsigned(quads>>(4*k))&15u;
        if(l==2 || std::popcount(occupied)>=3) {
            send(bucket,Patch{a,b,-code-roofPatch,p.coverage,morph});
        } else {
            for(;occupied;occupied&=occupied-1) {
                int q=std::countr_zero(occupied);
                send(bucket+1,Patch{a+4*(q&1),b+4*(q>>1),-code-roofPatch-quarterPatch,p.coverage,morph});
            }
        }
    }
}
enum Pass { CullStuds, PolygonStuds, Bodies, RayStuds, Terrain0, Composite=Terrain0+levels, Sky, Resolve, Other, passCount };
inline constexpr const char* passName[]={"cull","mesh","bodies","cylinders","grid1","grid2","grid4","grid8","grid16","upscale","sky","resolve","hud"};
struct Stats {
    int visited=0,prefetched=0,prepared=0,restored=0;
    int hidden=0,rejected=0,sourceBoxes=0,submittedBoxes=0,blocksSkipped=0;
    bool sealed=false;
    std::array<int,levels> bands{},bodies{};
    double visibilityMs=0;
    double studMs=0,buildMs=0,sceneMs=0,uploadMs=0;
    size_t bytes=0,editBytes=0;
    double editUploadMs=0;
    std::array<int,passCount> passTris{},passDraws{};
    int treeCounts[3]{};
    int tilesVisible=0, detailed=0, shells=0, built=0, cached=0, draws=0, triangles=0;
};
struct StudLOD { float mesh,relief; };
StudLOD studLOD(float distance,float vertical,float focal,float quality,float radius=144);
std::vector<uint8_t> exteriorFaces(const Chunk&,size_t terrainCount=0);
struct MovingInstance {
    Instance instance;
    float q[4];
};
static_assert(sizeof(MovingInstance)==48);
struct Scene {
    Scene();
    ~Scene();
    std::array<std::vector<MovingInstance>,batchCount> moving;
    uint64_t motionRevision=0;
    Matrix matrix;
    std::array<std::vector<Instance>,drawCount> objects;
    std::vector<Pair> studTiles;
    std::array<std::vector<Patch>,gridBuckets> grids;
    std::array<bool,gridBuckets> masked{};
    std::array<unsigned,gridBuckets> maskedCount{};
    Stats stats;
    Preview preview{};
    std::vector<const EditGeometry*> edited;
    std::vector<Pair> weights;
    std::array<uint8_t,tiles*tiles> pageMap{};
    Camera selected{},observer{};
    bool replay=false,reused=false;
    uint64_t submission=0; // unique across camera lists and scene objects
    const Volume* volume=nullptr; // read-only snapshot for the duration of a frame
    void update(const World&,const Camera&,const Settings&,float aspect,float viewportHeight=720);
private:
    Visibility visibility;
    struct Block {Area area{};uint64_t stamp=UINT64_MAX;int state=0;};
    std::array<Block,blockCount*blockCount> blocks{};
    uint64_t volumeId=0,frozenRevision=0;
    Stats snapshot{};
    Settings previousSettings{};
    float previousAspect=0,previousHeight=0;
    bool ready=false;
    struct Surface {
        float x,y,z,X,Y,Z;
        unsigned index,mask;
    };
    struct Entry {
        Region region;
        int density=-1;
        std::vector<Stud> under;
        std::vector<Surface> surfaces;
        uint64_t frame=0;
        bool outside=false;
        size_t bytes() const {
            auto& c=region.chunk;
            return c.bricks.capacity()*sizeof(Brick)+(c.studs.capacity()+under.capacity())*sizeof(Stud)
                +surfaces.capacity()*sizeof(Surface);
        }
    };
    struct Loader;
    std::unique_ptr<Loader> loader;
    bool loaderDisabled=false;
    void receive(const World&);
    void predict(const World&,const Camera&,const Camera&,const Settings&,float aspect,float focal);
    std::unordered_map<int,Entry> cache;
    std::vector<std::pair<uint64_t,int>> cold;
    uint64_t frame=0;
    uint32_t cachedSeed=0;
    Origin cachedOrigin{};
};
}
