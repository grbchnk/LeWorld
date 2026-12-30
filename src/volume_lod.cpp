#include "volume_lod.hpp"
#include <bit>

namespace lw {
namespace {
// Keep tight bounds, not a fully occupied cell. A beam or thin deck remains
// thin. Use integer coordinates so that shared boundaries stay bit-identical.
struct Node {
    int x,y,z,X,Y,Z;
    unsigned color,weight;
    int kind;
    int u,v,w;
    int next;
};
int divDown(int a,int d) {return a/d-(a%d<0);}
int gap(int a,int A,int b,int B) {return std::max(a-B,b-A);}
bool join(Node& a,const Node& b,const World* terrain) {
    if(std::max(a.X,b.X)-std::min(a.x,b.x)>124 ||
       std::max(a.Z,b.Z)-std::min(a.z,b.z)>124) return false;
    // A lossless join uses two coincident extents and a touching third
    // interval. Hand-built parts and projecting caps only use this path.
    bool x=a.x==b.x && a.X==b.X, y=a.y==b.y && a.Y==b.Y, z=a.z==b.z && a.Z==b.Z;
    bool exact=(x && z && gap(a.y,a.Y,b.y,b.Y)<=0) ||
               (x && y && gap(a.z,a.Z,b.z,b.Z)<=0) ||
               (y && z && gap(a.x,a.X,b.x,b.X)<=0);
    if(!exact) {
        if(a.kind!=steppedStone || gap(a.x,a.X,b.x,b.X)>0 ||
           gap(a.z,a.Z,b.z,b.Z)>0 || gap(a.y,a.Y,b.y,b.Y)>0) return false;
        int height=std::max(a.Y,b.Y)-std::min(a.y,b.y);
        // Cap a non-rectangular union at two courses in total. Stacking
        // already tall walls sideways requires identical vertical extents.
        if(!y && height>24) return false;
        int w=std::max(a.X,b.X)-std::min(a.x,b.x);
        int d=std::max(a.Z,b.Z)-std::min(a.z,b.z);
        int area=(a.X-a.x)*(a.Z-a.z)+(b.X-b.x)*(b.Z-b.z);
        if(3*w*d>4*area) return false;
        // An approximate stone step must never reach into an actual
        // natural vault, including across a neighbouring page's edge.
        if(terrain) {
            int left=(std::min(a.x,b.x)+4*half)/8,right=(std::max(a.X,b.X)+4*half-1)/8;
            int back=(std::min(a.z,b.z)+4*half)/8,front=(std::max(a.Z,b.Z)+4*half-1)/8;
            int lo=std::min(a.y,b.y),hi=std::max(a.Y,b.Y);
            for(int j=back;j<=front;++j) for(int i=left;i<=right;++i) {
                auto gap=terrain->vault(i,j);
                if(gap.ceiling && lo<gap.ceiling*4 && hi>gap.floor*4) return false;
            }
        }
    }
    // Keep distinct pigments and sharply different baked light apart.
    for(int k=0;k<32;k+=8)
        if(std::abs(int(a.color>>k&255)-int(b.color>>k&255))>48) return false;
    unsigned sum=a.weight+b.weight,rgba=0;
    for(int k=0;k<32;k+=8) {
        uint64_t left=((a.color>>k)&255)*uint64_t(a.weight);
        uint64_t right=((b.color>>k)&255)*uint64_t(b.weight);
        rgba|=unsigned((left+right+sum/2)/sum)<<k;
    }
    a.weight=sum;a.color=rgba;
    a.x=std::min(a.x,b.x);a.y=std::min(a.y,b.y);a.z=std::min(a.z,b.z);
    a.X=std::max(a.X,b.X);a.Y=std::max(a.Y,b.Y);a.Z=std::max(a.Z,b.Z);
    return true;
}
}
void buildVolumeLods(std::span<const Instance> source,const EmitLod& emit,const World* terrain) {
    if(source.size()<2) return;
    LW_SCRATCH std::vector<Node> nodes;
    nodes.clear();nodes.reserve(source.size());
    LW_SCRATCH std::vector<Instance> reduced;
    for(const auto& b:source) {
        auto p=b.position;
        int w=int(lroundf(b.width*4)),d=int(lroundf(b.length*4)),h=int(lroundf(b.depth*10));
        int y=int(lroundf(p.y*10));
        int x=int(lroundf(p.x*4-w*.5f)),z=int(lroundf(p.z*4-d*.5f));
        unsigned weight=unsigned(w*d+(w+d)*h/3);
        nodes.push_back({x,y-h,z,x+w,y,z+d,b.rgba,weight,int(b.flags),0,0,0,-1});
    }
    // A sparse reduction over occupied 3D bins. No dense Y allocation, no
    // per-stud iteration and no splitting a part into several parent proxies.
    for(int l=1;l<volumeLevels && nodes.size()>1;++l) {
        // Carry the colour weights and integer bounds through all levels.
        LW_SCRATCH std::vector<int> heads;
        auto count=std::bit_ceil(unsigned(nodes.size())*2);
        heads.assign(count,-1);
        int used=0;
        for(auto n:nodes) {
            int pitch=1<<(l-(n.kind==3));
            n.u=divDown(n.x+n.X,pitch*8);
            n.v=divDown(n.y+n.Y,pitch*16);
            n.w=divDown(n.z+n.Z,pitch*8);
            unsigned hash=unsigned(n.u)*0x9e3779b1u ^ unsigned(n.v)*0x85ebca77u ^
                          unsigned(n.w)*0xc2b2ae3du ^ unsigned(n.kind)*0x27d4eb2du;
            auto& head=heads[(hash^(hash>>16))&(count-1)];
            bool merged=false;
            for(int j=head,trial=0;j>=0 && trial<16;j=nodes[j].next,++trial) {
                auto& prev=nodes[j];
                if(prev.kind==n.kind && prev.u==n.u && prev.v==n.v && prev.w==n.w &&
                   join(prev,n,terrain)) {merged=true;break;}
            }
            if(!merged) {n.next=head;head=used;nodes[used++]=n;}
        }
        if(size_t(used)==nodes.size()) continue;
        nodes.resize(used);
        reduced.clear();reduced.reserve(used);
        for(auto& n:nodes) {
            reduced.push_back({{(n.x+n.X)*.125f,n.Y*.1f,(n.z+n.Z)*.125f},
                n.color,(n.X-n.x)*.25f,(n.Z-n.z)*.25f,(n.Y-n.y)*.1f,float(n.kind)});
        }
        emit(l,reduced);
    }
}
VolumeChoice chooseVolumeLod(float distance,float focal,float quality,float protection) {
    // Limit the projected parent pitch (~13 px by default). A coarse mesh is
    // never selected within edit reach. Focal length includes screen height.
    float unit=focal*quality/12.8f;
    float end=protection;
    for(int l=0;l<4;++l) {
        float start=std::max(end,unit*(2<<l)*.85f);
        end=std::max(start+20.f,unit*(2<<l));
        if(distance<end) {
            float t=std::clamp((distance-start)/(end-start),0.f,1.f);
            return {l,t*t*(3-2*t)};
        }
    }
    return {4,0};
}
}
