#pragma once
#include "edit.hpp"

namespace lw {
struct Area {Vec low,high;};
struct Visibility {
    // All bounds are one-sided: unknown coverage is transparent.
    int chamberId=0;
    bool sealed=false,active=false;
    void prepare(const World&,const Volume*,const Camera&,float aspect,int density);
    bool hidden(Area) const;
    Area enclosure() const {return room;}
private:
    static constexpr int W=24,H=14,N=64,Y=160;
    std::array<float,W*H> depth{};
    float farthest=0;
    Vec eye{},front{},right{},up{};
    Area room{};
    int x0=0,y0=0,z0=0;
    uint64_t id=0;
    std::array<uint64_t,25> stamps{};
    int trees=-1;
    std::vector<uint64_t> rows,reached;
    int knownOpen=-1;
    bool local=false,occupied=false;
    bool refresh(const World&,const Volume*,int);
    bool closed();
    bool blocked(int axis,int plane,const float* lo,const float* hi) const;
};
}
