#include "mesh.hpp"
#include <numbers>

namespace lw {
MeshLibrary makeParts() {
    MeshLibrary out;
    auto& vertices=out.vertices;
    auto& idx=out.indices;
    auto add=[&](Vec p,Vec n,float kind) {
        vertices.push_back({p.x,p.y,p.z,n.x,n.y,n.z,kind});
        return uint16_t(vertices.size()-1);
    };
    auto finish=[&](Batch batch) {
        unsigned start=batch?out.ranges[batch-1].first+out.ranges[batch-1].count:0;
        out.ranges[batch]={start,unsigned(idx.size())-start};
    };
    // Identical nominal corner positions on all six faces. Edge rounding is
    // entirely in the material, including for the bottom of suspended pieces.
    for(int axis=0;axis<3;++axis) for(int positive:{0,1}) {
        int u=(axis+1)%3,v=(axis+2)%3;
        if(!positive) std::swap(u,v);
        auto first=uint16_t(vertices.size());
        for(int k:{0,1,3,2}) {
            float p[3]{},n[3]{};
            p[axis]=n[axis]=positive?1.f:-1.f;
            p[u]=k&1?1.f:-1.f;
            p[v]=k&2?1.f:-1.f;
            add({p[0],p[1],p[2]},{n[0],n[1],n[2]},0);
        }
        for(int i:{0,1,2,0,2,3}) idx.push_back(uint16_t(first+i));
    }
    finish(Box);
    int base=int(vertices.size());
    auto tri=[&](int a,int b,int c) {idx.insert(idx.end(),{uint16_t(a),uint16_t(b),uint16_t(c)});};
    for(int k=0;k<segments;++k) {
        float angle=k*2*std::numbers::pi_v<float>/segments;
        Vec n{cosf(angle),0,sinf(angle)};
        Vec top{n.x*studRadius,studHeight,n.z*studRadius};
        add({top.x,0,top.z},n,1);
        // Reuse the two old rim rings. Smooth normals interpolate across
        // their connecting chamfer without adding any vertices.
        add({top.x,studHeight-studBevel,top.z},n,1);
        add({n.x*(studRadius-studBevel),studHeight,n.z*(studRadius-studBevel)},{0,1,0},1);
        int a=base+3*k,b=base+3*((k+1)%segments);
        tri(a,a+1,b+1);tri(a,b+1,b);
        tri(a+1,a+2,b+2);tri(a+1,b+2,b+1);
        if(k>0 && k<segments-1) tri(base+2,b+2,a+2);
    }
    finish(Peg);
    int q=int(vertices.size());
    for(int k:{0,2,3,1}) add({k&1?1.f:-1.f,k&2?1.f:-1.f,0},{0,0,-1},2);
    tri(q,q+1,q+2);tri(q,q+2,q+3);
    finish(Cylinder);
    // Shared round body with a recessed foot, lower lip and upper bevel.
    // The shader expands the side between rings relative to part height.
    constexpr int steps=16;
    base=int(vertices.size());
    for(int k=0;k<steps;++k) {
        float a=k*2*std::numbers::pi_v<float>/steps;
        float x=cosf(a),z=sinf(a);
        auto ring=[&](float radius,float y,float radial,float up) {
            add({radius*x,y,radius*z},{radial*x,up,radial*z},4);
        };
        ring(.392f,-1,0,-1);
        ring(.414f,-.98f,1,0);
        ring(.414f,-.88f,1,0);
        ring(.49f,-.85f,1,0);
        ring(.49f,-.025f,1,0);
        ring(.467f,0,0,1);
        int i=base+6*k,j=base+6*((k+1)%steps);
        for(int t=0;t<5;++t) {tri(i+t,i+t+1,j+t+1);tri(i+t,j+t+1,j+t);}
        if(k>0 && k<steps-1) {tri(base+5,j+5,i+5);tri(base,i,j);}
    }
    finish(Barrel);
    return out;
}
}
