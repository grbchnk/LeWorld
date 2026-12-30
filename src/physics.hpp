#pragma once
#include "loads.hpp"
#include "scene.hpp"
#include <map>
#include <set>
namespace lw::physical {
struct Counters {
    uint64_t staticSolves=0,freeSolves=0,visited=0,edges=0,overLimit=0;
    uint64_t weightBreaks=0,impactBreaks=0,pressureChecks=0,pressureBreaks=0,impacts=0;
    uint64_t emitted=0,groups=0,collisionPoints=0,spinChecks=0,spinBreaks=0;
    uint64_t surfaceChecks=0,surfaceBreaks=0;
};
struct Motion {
    Walker* walker=nullptr;
    Vec* eye=nullptr;
    Vec wish{};
};
class Simulation {
    struct Force {
        Piece target{};
        Vec point{},impulse{},torque{};
        float energy=0;
        bool fast=false;
        float weight=0;
        void apply(Piece p,Vec where,Vec j,float speed);
    };
    struct Pressure {
        Force total;
        Vec prior{},point{};
        unsigned samples=0;
        uint64_t last=0;
    };
    using Seam=std::array<int64_t,6>;
    std::set<Seam> open;
    std::map<int,Pressure> freePressure;
    std::map<uint64_t,Pressure> supportPressure;
    std::map<int,Force> movingLoads;
    std::map<uint64_t,Force> fixedLoads;
    std::map<uint64_t,Force> surfaceLoads;
    int held=-1,highlight=-1;
    Vec grip{},goal{};
    float reach=0;
    bool onLoose=false;
    void pull();
    void chip();
    void movePlayer(Motion);
    void resolvePlayer(Motion);
    Origin origin{};
    int density=-1;
    double remainder=0;
    bool redraw=true,hadStuds=true;
    // Dense broad phase for player queries. No cached references to graphs
    // or SDK buffers, which can move during fractures and origin shifts.
    struct Bound {Vec center;float radius;int id;};
    mutable std::vector<Bound> bounds;
    const std::vector<Bound>& queryBounds() const;
    std::unordered_set<uint64_t> checked;
    struct Parked {Graph g;Pose pose;Vec rest;Origin origin;};
    std::vector<Parked> stored;
    Seam seam(const Brick& lower,const Brick& upper) const;
    void sever(const Brick&);
    void discardPressure();
    friend struct LoadTest;
    void release(std::span<const Piece>,Vec,bool eject=true);
    bool component(const Piece&,Neighbours&,Graph&,std::unordered_map<uint64_t,int>&,
                   std::vector<Seam>*);
    bool obstructed(const Brick&,float lift) const;
    void evaluate(const Piece&,Neighbours&,const Force* force=nullptr);
    void impact(int,const Force&);
    void spin(int);
    void split(int,int);
    void drain();
    void shift(Origin);
public:
    static constexpr int limit=2048,brushLimit=128;
    Dynamics dynamics;
    std::map<int,Graph> fragments;
    Counters stats;
    void bind(Volume& v,Origin pos={},int forest=65);
    void inspect(Preview&,Vec eye,bool covered=false) const;
    void nearby(Vec eye,float feet,std::vector<Obstacle>& out) const;
    bool detach(const Piece&,Vec normal={0,1,0},bool covered=false);
    bool place(Brick);
    size_t sphere(Vec point,float radius,bool covered=false);
    static constexpr double frameBudgetMs=4.0;
    void advance(double dt,double budgetMs=0,Motion motion={});
    bool pickUp(const Preview&);
    bool liftAssembly(const Preview&,bool covered);
    void aim(Vec eye,Vec ray,float wheel=0);
    void drop();
    int carrying() const {return held;}
    void focus(int id);
    double pendingSeconds() const {return remainder;}
    void draw(Scene& scene,bool studs=true);
    int spawn(Graph g,const Pose* prior=nullptr,Vec rest={});
    size_t partTotal() const;
};
bool demoTree(const World&,Volume&,Camera&,Piece&);
void pileCheck(const World&,std::ostream&);
void checks(const World&,std::ostream&);
bool findTree(const World&,Volume&,Camera&,int density);
}
