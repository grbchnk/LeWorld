#pragma once
#include "rigid.hpp"
#include <unordered_set>

namespace lw::physical {
struct Wrench {
    Vec f{},m{};
    void add(Wrench w){f=f+w.f;m=m+w.m;}
    Wrench at(Vec from,Vec to) const {return {f,m+cross(from-to,f)};}
    Wrench scale(float s) const {return {f*s,m*s};}
};
struct Bond {
    int a,b; // sorted lower to upper. -1 indicates fixed terrain
    Vec c;
    float n,ex,ez,radial,depth,rows,strength;
    bool broken=false;
    float demand(Wrench w) const;
};
struct Failure {
    int index=-1;
    float demand=1;
    Wrench load;
};
struct Graph {
    std::vector<Piece> nodes;
    std::vector<Bond> edges;
    std::vector<std::vector<int>> adj;
    void index();
    void join(int a,int b,const Brick& bottom,const Brick& top,float strength=1);
    // root >= 0 is an arbitrary reference for self-balanced free-body loads.
    Failure solve(std::vector<Wrench> loads,int root=-1,float joules=INFINITY);
    std::vector<Graph> loose(bool fixed) const;
    std::vector<Wrench> weight() const;
    void subtractMotion(const Rigid& r,std::vector<Wrench>& w) const;
    int nearest(Vec p) const;
};
inline bool structure(const Piece& p){return p.source==Source::Tree || p.source==Source::Built;}
// Cache lives for a single edit/pressure transaction, so contact IDs never
// survive a change of window or an edit. One query per occupied local tile.
struct Neighbours {
    Volume& volume;
    std::unordered_map<uint64_t,std::vector<Piece>> cells;
    explicit Neighbours(Volume& v):volume(v){}
    std::vector<Piece> around(const Brick& b);
};
}
