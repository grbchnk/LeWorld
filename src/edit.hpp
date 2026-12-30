#pragma once
#include "world.hpp"
#include <memory>
#include <functional>
#include <span>
#include <filesystem>
#include <unordered_map>

namespace lw {
constexpr int blockSide=8,blockCount=tiles/blockSide;
static_assert(tiles%blockSide==0);
inline int blockOf(int k){return k/tiles/blockSide*blockCount+(k%tiles)/blockSide;}
struct Camera;
struct Settings;

// All public part positions are global integer studs / plates. Half-open bounds.
struct BoxI { int x,y,z,X,Y,Z; };
inline BoxI box(const Brick& b) {return {b.x,b.bottom(),b.z,b.x+b.width(),b.top,b.z+b.length()};}
inline bool overlaps(BoxI a,BoxI b) {
    return a.x<b.X && a.X>b.x && a.y<b.Y && a.Y>b.y && a.z<b.Z && a.Z>b.z;
}
enum class Source : uint8_t { Shell, Core, Tree, Built };
struct Piece {
    Brick b{};
    Source source{};
    int owner=0; // page, or tree site
    uint32_t index=0;
};
// One overlap rectangle represents all stud joints between two live parts.
struct ContactPatch {
    Piece other;
    int x,z,level,width,length;
};
struct Hit {
    Piece piece{};
    Vec point{},normal{};
    float distance=0;
    bool found=false;
};
void intersectPiece(Hit&,const Piece&,Vec origin,Vec direction);
enum class Tool : uint8_t { Remove, Build, Layer };
struct Brush {
    uint8_t type=11;
    uint8_t turn=0;
    Tool tool=Tool::Remove;
    uint32_t color=0xff357ced;
    float radius=5;
    bool covered=false;
};
struct Preview {
    Hit hit{};
    Brick candidate{};
    bool allowed=false,sphere=false,reticle=false,building=false;
    Vec ray{};
    int loose=-1;
    float radius=0;
};
struct Chamber {
    int id=0; // 0 outdoors, positive sealed component, negative unknown
    BoxI limits{};
};
// The renderer uses eighth-stud centres and quarter-stud/quarter-plate
// extents. A signed 32-bit top also covers negative underground courses.
// Same 16-byte layout as the packet shader, independent of the save format.
struct PackedBox {
    int16_t x,z;
    int32_t top;
    uint32_t rgba,size;
    Instance unpack() const {
        return {{x*.125f,top*.1f,z*.125f},rgba,(size&255)*.25f,((size>>8)&255)*.25f,
            (size>>16)*.1f,1};
    }
};
static_assert(sizeof(PackedBox)==16 && half*8+256<32768);
struct EditGeometry {
    // Local cuboid indices grouped by outward normal.
    std::vector<uint32_t> faces;
    std::array<unsigned,7> ranges{};
    std::vector<PackedBox> boxes;
    Bounds extent{};
    float x0=0,z0=0,x1=0,z1=0;
    uint64_t revision=0;
    int64_t key=0;
};
struct EditMesh : EditGeometry {
    std::vector<int> voids;
    std::vector<Brick> shaped;
    std::vector<Stud> studs;
    bool core=false;
    // Keep only levels that actually reduce the geometry. A view change
    // never builds, evicts or invalidates CPU geometry.
    std::vector<EditGeometry> reduced;
    const EditGeometry* tier(int level) const {
        for(auto it=reduced.rbegin();it!=reduced.rend();++it)
            if(it->key<=key+level) return &*it;
        return this;
    }
};
struct EditStats {
    size_t pages=0, layers=0, built=0, bytes=0, cached=0, meshes=0;
    int rebuilt=0;
    double buildMs=0;
};
constexpr float actorHeight=12*plate,eyeHeight=10.4f*plate,actorRadius=.62f;
constexpr int minLevel=-30000,maxLevel=30000;

// Immutable World + per-session sparse overlay. Regenerable caches are not saved.
class Volume {
    struct Data;
    std::unique_ptr<Data> data;
public:
    explicit Volume(const World&,int density=65);
    ~Volume();
    Volume(const Volume&)=delete;
    void density(int value);
    void query(BoxI area,std::vector<Piece>& out) const;
    Hit cast(Vec origin,Vec direction,float range=72) const;
    std::vector<ContactPatch> contacts(const Piece&) const;
    bool free(const Brick& b) const;
    bool exposed(const Piece&) const;
    bool live(const Piece&) const;
    bool place(Brick b);
    size_t erase(std::span<const Piece>);
    size_t sphere(Vec center,float radius,size_t limit=SIZE_MAX,std::vector<Piece>* removed=nullptr);
    Preview preview(const Camera&,float nx,float ny,float aspect,const Brush&,bool walking,float feetY=NAN) const;
    // Spawn recovery for a camera embedded in terrain.
    bool stand(Vec& eye,bool spawn) const;
    void rebuild();
    void opaqueRows(BoxI,std::span<uint64_t>) const;
    Chamber chamber(Vec eye) const;
    bool reachable(const EditMesh&,int chamberId) const;
    float solidBelow(int key) const;
    uint64_t blockVersion(int key) const;
    uint64_t pageVersion(int key) const;
    uint64_t identity() const;
    uint64_t revision() const;
    bool exact(int key) const;
    bool tracked(int key) const;
    std::span<const EditMesh> meshes(int key) const;
    EditStats stats() const;
    uint64_t shadeVersion() const;
    std::unordered_map<int,float> shade() const;
    bool save(const std::filesystem::path&,const Camera* camera=nullptr) const;
    static bool location(const std::filesystem::path&,uint32_t& seed,Origin&,Camera&);
    bool load(const std::filesystem::path&);
    void dropCache();
    std::vector<uint8_t> snapshot(const Camera* camera=nullptr,bool includeDormant=true) const;
    std::function<void(Volume&)> transfer(Origin to) const;
    bool restore(std::vector<uint8_t> bytes);
};
struct Obstacle { Vec lo,hi; };
struct Walker {
    Vec velocity{};
    float feet=0,grace=0,buffer=0;
    bool grounded=false;
    std::vector<Piece> nearby;
    bool enter(const Volume&,Vec& eye);
    bool fits(Vec eye,float level) const;
    void advance(const Volume&,Vec& eye,float dt,float vx,float vz,bool jump,
                 std::span<const Obstacle> debris={});
};
void testVolume(const World&,std::ostream&);
}
