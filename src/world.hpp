#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <climits>
#include <cstdint>
#include <vector>
#include <span>
#include <memory>

// MinGW POSIX emulated TLS may expire before its vector destructors.
#if defined(__MINGW32__)
#define LW_SCRATCH
#else
#define LW_SCRATCH thread_local
#endif

namespace lw {
constexpr int span = 2560, half = span/2, step = 2, side = span/step;
constexpr int tileSize = 32, tiles = span/tileSize, cells = tileSize/step;
constexpr float plate = 0.4f;
// Dimensions are integer stud pitches and plate heights. For slopes w runs down the fall line, d across the contour.
// Render proxies in quarter-stud X/Z, quarter-plate Y, relative to the
// unrotated lower corner. Occluders must be a subset of the opaque interior.
struct FormSpan { int x,y,z,X,Y,Z; };
struct Form {
    std::span<const FormSpan> visual,opaque;
    bool porous=false;
};
enum Profile : uint8_t { Classic, Tile, Slope, Inverted, Ridge, Wedge, Round, Disc };
struct Part { int w,d,levels; bool solidBox=false; const Form* form=nullptr; Profile profile=Classic; float height() const {return levels*plate;} };
constexpr bool cylinder(Profile p) {return p==Round || p==Disc;}
constexpr bool incline(Profile p) {return p==Slope || p==Inverted || p==Wedge || p==Ridge;}
constexpr bool studless(Profile p) {return p==Tile || p==Disc || p==Ridge || p==Wedge;}
constexpr float dropFor(Profile p) {return p==Wedge?.6f:p==Ridge?.5f:.9f;}
constexpr Part parts[]={
    {1,1,3,true},{2,1,3,true},{3,1,3,true},{4,1,3,true},{6,1,3,true},{8,1,3,true},{10,1,3,true},{12,1,3,true},{16,1,3,true},
    {2,2,3,true},{3,2,3,true},{4,2,3,true},{6,2,3,true},{8,2,3,true},{10,2,3,true},
    {6,4,3,true},{10,4,3,true},{12,4,3,true},{8,8,3,true},{16,8,3,true},{10,10,3,true},{24,12,3,true},
    {1,1,1,true},{2,1,1,true},{3,1,1,true},{4,1,1,true},{5,1,1,true},{6,1,1,true},{8,1,1,true},{10,1,1,true},{12,1,1,true},
    {2,2,1,true},{3,2,1,true},{4,2,1,true},{6,2,1,true},{8,2,1,true},{10,2,1,true},{12,2,1,true},{14,2,1,true},{16,2,1,true},
    {3,3,1,true},{4,4,1,true},{6,4,1,true},{8,4,1,true},{10,4,1,true},{12,4,1,true},
    {6,6,1,true},{8,6,1,true},{10,6,1,true},{12,6,1,true},{14,6,1,true},{16,6,1,true},{24,6,1,true},
    {8,8,1,true},{11,8,1,true},{16,8,1,true},
    {1,1,1,true,nullptr,Tile},{2,1,1,true,nullptr,Tile},{2,2,1,true,nullptr,Tile},
    {4,1,1,true,nullptr,Tile},{4,2,1,true,nullptr,Tile},
    {2,1,3,false,nullptr,Slope},{2,2,3,false,nullptr,Slope},{3,2,3,false,nullptr,Slope},
    {2,1,3,false,nullptr,Inverted},{2,2,3,false,nullptr,Inverted},{3,2,3,false,nullptr,Inverted},
    {8,1,1,true,nullptr,Tile},{3,1,1,true,nullptr,Tile},
    {1,1,2,false,nullptr,Ridge},{1,1,2,false,nullptr,Wedge},
    {2,3,3,false,nullptr,Slope},{3,1,3,false,nullptr,Slope},
    {1,1,1,false,nullptr,Round},{1,1,3,false,nullptr,Round},{1,1,1,false,nullptr,Disc},
    {2,4,3,false,nullptr,Slope},{3,3,3,false,nullptr,Slope},{4,2,3,false,nullptr,Slope}

};
constexpr int firstTile=56,firstSlope=61,firstInverse=64;
constexpr int ridgeCap=69,cheese=70,steepWide=71,longNarrow=72,roundPlate=73,roundBrick=74,
              roundTile=75,steepBroad=76,longWide=77,shallow=78;
constexpr int partCount=int(std::size(parts));
const wchar_t* designNumber(int type);
constexpr int firstPlate=[] {int n=0;while(parts[n].levels==3) ++n;return n;}();
struct Vec { float x, y, z; };
struct Bounds { float low, high; };
enum Biome : uint8_t { Sea,Lagoon,Sand,Field,Grass,Woodland,Alpine,Rock,Snow,Mesa,Heath,Taiga,Plain,Meadow,Glade,Dune,biomeCount };
struct Origin { int64_t x=0,z=0; bool operator==(const Origin&) const=default; };
constexpr int shiftSize=320;
static_assert(shiftSize%tileSize==0 && shiftSize%20==0 && span%shiftSize==0);
constexpr int seaLevel=105;
struct Vault {
    int16_t floor=0,ceiling=0;
    bool contains(int top) const {return top>floor && top<=ceiling;}
    bool operator==(const Vault&) const=default;
};
struct VaultTint {
    uint32_t floor=0,soffit=0;
    bool operator==(const VaultTint&) const=default;
};
struct Cell {
    int16_t levels;
    uint8_t biome, light;
    uint32_t color;
    float height() const { return levels * plate; }
};
struct Instance {
    Vec position;
    uint32_t rgba;
    float width, length, depth, flags; // mesh-specific dimensions and transition weight
};
static_assert(sizeof(Instance) == 32);

// Logical masonry uses local integer addresses. Floating-point geometry is derived at submission.
struct Brick {
    int16_t x,z;
    uint8_t type;
    uint8_t rotated; // quarter turns
    int16_t top; // in plate heights
    bool cap,visible;
    uint32_t rgba;
    int width() const {return (rotated&1)?parts[type].d:parts[type].w;}
    int length() const {return (rotated&1)?parts[type].w:parts[type].d;}
    int bottom() const {return top-parts[type].levels;}
};
inline int along(const Brick& b,int x,int z) {
    int t=(b.rotated&1)?z-b.z:x-b.x;
    return b.rotated<2?t:parts[b.type].w-1-t;
}
inline bool studAt(const Brick& b,int x,int z) {
    auto kind=parts[b.type].profile;
    return !studless(kind) && (kind!=Slope || along(b,x,z)==0);
}
inline bool baseAt(const Brick& b,int x,int z) {
    return parts[b.type].profile!=Inverted || along(b,x,z)==0;
}
struct Stud { int16_t x,z; int16_t top; uint32_t rgba; };
struct Chunk {
    std::vector<Brick> bricks;
    std::vector<Stud> studs;
};

// Shared, immutable assemblies. Integer offsets preserve the part grid when
// a placement is materialized into an independently editable chunk.
constexpr int treeCell=20, treeCells=span/treeCell;
struct Assembly {
    Chunk parts;
    std::array<std::vector<Instance>,5> proxy;
    int x0=32,z0=32,x1=0,z1=0,height=0,wood=0;
    std::array<int16_t,tileSize*tileSize> bottom;
};
struct Placement {
    int x=0,z=0,base=0,model=0;
    int threshold=101;
    std::array<int,5> anchor{}; // actual terrace elevations, in plates
};
// Peak deviation of the rounded height mips, in plates. Each of the
// 16 bits also certifies a whole 8x8 patch for a 4-stud dual layer.
struct TerrainError {
    std::array<uint16_t,4> peak{};
    uint16_t coarseVault=0,sharp=0;
    bool operator==(const TerrainError&) const=default;
};
struct PageIndex {
    std::vector<int> owned, touching;
    Bounds extent{};
    int margin=0;
    bool special=false;
};
struct Construction {
    std::vector<Assembly> models;
    std::vector<Placement> sites;
    std::vector<PageIndex> pages;
    std::array<std::vector<uint16_t>,4> surfaceMips;
    std::vector<uint8_t> covered; // terrain connection threshold by stud
};
// IDs are stable across changes of display density for the same seed.
// Negative sources address a ground page, nonnegative ones a placement.
struct PartId { int source,index; bool operator==(const PartId&) const=default; };
struct Connection { PartId lower,upper; int x,z,level; };
struct Region {
    Chunk chunk;
    size_t groundParts=0,groundStuds=0;
    std::vector<PartId> ids;
    std::vector<Connection> boundary;
    std::vector<Connection> connections(int tx,int tz) const;
};
class World {
    std::vector<Cell> field;
    uint32_t seed;
    static constexpr int halo=22,pitch=side+halo*2;
    // Only the fringe is extra storage. Its raw samples have no baked lighting.
    std::vector<Vault> fringe;
    static constexpr int rimIndex(int i,int j) {
        if(j<0) return (j+halo)*pitch+i+halo;
        if(j>=side) return (j-side+halo)*pitch+i+halo;
        return 2*halo*pitch+j*2*halo+(i<0?i+halo:i-side+halo);
    }
    Vault expandedVault(int i,int j) const {
        return unsigned(i)<side && unsigned(j)<side?vaults[j*side+i]:fringe[rimIndex(i,j)];
    }
    template<bool preview> void pack(int tx,int tz,Chunk&,World* output) const;
    void generate(int dx,int dz,const World* previous);


public:
    // The static preview stores only the visible page at one texel per stud.
    // L0 R16 = 10-bit height in plates, 4-bit bed dye, dark and cap bits.
    // Higher levels remain pure fixed point heights (1 plate = 64).
    Origin origin;
    std::vector<Vault> vaults;
    std::vector<uint8_t> caves;
    // Each page has 16x16 possible cavities, 32 per occupancy word.
    // Immutable pages survive a window shift without copying their dyes.
    struct TintPage {
        std::array<uint32_t,8> mask{};
        std::array<uint16_t,8> start{};
        std::vector<VaultTint> colors;
    };
    static constexpr uint32_t atlasWidth=1024;
    std::vector<std::shared_ptr<const TintPage>> tintPages;
    VaultTint tintAt(int i,int j) const;
    std::vector<VaultTint> tintAtlas() const;
    std::vector<TerrainError> terrainError;
    std::vector<uint64_t> roofQuads; // four 4x4 quadrants per 8x8 patch
    std::vector<uint16_t> roofMask; // one bit per 8x8 footprint
    Construction construction;
    void indexConstruction();
    void buildRegion(int tx,int tz,int density,Region&,bool contacts=true) const;
    // A snapshot owns only the samples needed to pack one pristine page.
    // It can outlive a window refill, a load, or the whole world.
    struct GroundPage {
        static constexpr int width=cells+2;
        uint32_t seed;
        Origin corner;
        Cell field[width][width];
        Vault gaps[width][width];
        Chunk build() const;
    };
    GroundPage groundPage(int tx,int tz) const;
    // Attach current vegetation to already packed ground on the scene thread.
    void finishRegion(int tx,int tz,int density,Region&,bool contacts) const;

    std::vector<uint32_t> colors;
    std::vector<uint16_t> heights;
    int surfacePlates(int i) const {return heights[i]>>6;}
    void bakePage(int tx,int tz,Chunk& scratch);
    float terrainPeak=0;
    // A lower bound certified by this generator. New generators with voids
    // must leave it empty or provide a bound below every cavity in each page.
    std::vector<float> filledBelow;
    std::vector<Bounds> bounds;
    explicit World(uint32_t seed);
    World(uint32_t seed,Origin origin,const World* previous=nullptr);
    // Only for a detached, retired window with the same seed.
    void refill(Origin offset,const World& previous);
    uint32_t seedValue() const {return seed;}
    const Cell& at(int x, int z) const {
        return field[std::clamp(z+halo,0,pitch-1)*pitch+std::clamp(x+halo,0,pitch-1)];
    }
    Vault vault(int x,int z) const {
        return vaults[std::clamp(z,0,side-1)*side+std::clamp(x,0,side-1)];
    }
    float ground(float x, float z) const {
        return at(int((x+half)/step),int((z+half)/step)).height();
    }
    void build(int tx, int tz, Chunk& chunk) const;
    void generateForest(const World* previous=nullptr);
};
}
