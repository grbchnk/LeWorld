#include "visibility.hpp"
#include "scene.hpp"
#include "forms.hpp"
#include <bit>

namespace lw {
namespace {
uint64_t rangeMask(int first,int end) {
    return (~uint64_t(0)<<first)&(~uint64_t(0)>>(64-end));
}
float dot(Vec a,Vec b){return a.x*b.x+a.y*b.y+a.z*b.z;}
float radius(Vec a,Vec b){return fabsf(a.x)*b.x+fabsf(a.y)*b.y+fabsf(a.z)*b.z;}
}
bool Visibility::refresh(const World& world,const Volume* v,int density) {
    if(!v) {id=0;return false;}
    int x=int(floorf(eye.x/16+.5f))*16-32,z=int(floorf(eye.z/16+.5f))*16-32;
    int y=int(floorf(eye.y/16+.5f))*40-80;
    // Include owners of cross-border parts. A loaded snapshot has a new id.
    std::array<uint64_t,25> current{};
    int tx=int(floorf(float(x+half)/tileSize)),tz=int(floorf(float(z+half)/tileSize));
    bool touched=false;
    for(int j=-1;j<4;++j) for(int i=-1;i<4;++i) {
        if(tx+i<0 || tx+i>=tiles || tz+j<0 || tz+j>=tiles) continue;
        int k=(tz+j)*tiles+tx+i;
        current[(j+1)*5+i+1]=v->pageVersion(k);
        touched|=v->tracked(k) || (world.construction.pages[k].special &&
            eye.y<world.construction.pages[k].extent.high+32 && eye.y>world.filledBelow[k]-32);
    }
    if(!touched) {id=0;return false;}
    if(id==v->identity() && stamps==current && trees==density && x==x0 && y==y0 && z==z0)
        return occupied;
    id=v->identity();stamps=current;trees=density;x0=x;y0=y;z0=z;
    rows.assign(N*Y,0);reached.clear();knownOpen=-1;
    v->opaqueRows({x,y,z,x+N,y+Y,z+N},rows);
    occupied=std::any_of(rows.begin(),rows.end(),[](auto m){return m!=0;});
    return occupied;
}
bool Visibility::closed() {
    // Flood horizontal runs inside the local exact volume. Reaching an edge
    // means "unknown", not "outside". Only cache a proven enclosed component.
    int x=int(floorf(eye.x))-x0,y=int(floorf(eye.y/plate))-y0,z=int(floorf(eye.z))-z0;
    if(x<=0 || x>=N-1 || y<=0 || y>=Y-1 || z<=0 || z>=N-1) return false;
    int start=y*N+z;
    int address=start*N+x;
    if(knownOpen==address) return false;
    uint64_t seed=1ull<<x;
    if(rows[start]&seed) return false;
    if(!reached.empty() && reached[start]&seed) return true;
    reached.assign(rows.size(),0);
    LW_SCRATCH std::vector<int> todo;todo.clear();
    auto visit=[&](int k,uint64_t m) {
        auto bits=m&~(rows[k]|reached[k]);
        if(!bits) return;
        for(;;) {
            uint64_t grow=((bits<<1)|(bits>>1))&~rows[k]&~bits;
            if(!grow) break;
            bits|=grow;
        }
        reached[k]|=bits;todo.push_back(k);
    };
    visit(start,seed);
    int l=x,r=x,b=y,t=y,back=z,f=z;
    for(size_t j=0;j<todo.size();++j) {
        int k=todo[j],iz=k%N,iy=k/N;
        uint64_t bits=reached[k];
        if(!iz || !iy || iz==N-1 || iy==Y-1 || (bits&0x8000000000000001ull) || j>10000) {
            reached.clear();knownOpen=address;return false;
        }
        l=std::min(l,std::countr_zero(bits));r=std::max(r,63-std::countl_zero(bits));
        b=std::min(b,iy);t=std::max(t,iy);back=std::min(back,iz);f=std::max(f,iz);
        for(int d:{-1,1,-N,N}) visit(k+d,bits);
    }
    room={{float(x0+l-1),(y0+b-1)*plate,float(z0+back-1)},
          {float(x0+r+2),(y0+t+2)*plate,float(z0+f+2)}};
    return true;
}
bool Visibility::blocked(int axis,int plane,const float* lo,const float* hi) const {
    // Every ray intersects one slice. Enclose its footprint with an outward
    // rounded rectangle. Even a single uncovered cell keeps the beam open.
    int x=axis==0?plane:int(floorf(lo[0]-.002f))-x0;
    int X=axis==0?plane+1:int(ceilf(hi[0]+.002f))-x0;
    int y=axis==1?plane:int(floorf((lo[1]-.002f)/plate))-y0;
    int top=axis==1?plane+1:int(ceilf((hi[1]+.002f)/plate))-y0;
    int z=axis==2?plane:int(floorf(lo[2]-.002f))-z0;
    int Z=axis==2?plane+1:int(ceilf(hi[2]+.002f))-z0;
    if(x<0 || X>N || z<0 || Z>N || y<0 || top>Y || x>=X || y>=top || z>=Z) return false;
    auto bits=rangeMask(x,X);
    for(int j=y;j<top;++j) for(int k=z;k<Z;++k)
        if((rows[j*N+k]&bits)!=bits) return false;
    return true;
}
void Visibility::prepare(const World& world,const Volume* v,const Camera& cam,float aspect,int density) {
    active=sealed=false;
    eye=cam.eye;front=cam.forward();
    auto region=v?v->chamber(eye):Chamber{};
    chamberId=region.id;
    if(chamberId>0) {
        auto r=region.limits;
        room={{float(r.x-1),(r.y-1)*plate,float(r.z-1)},{float(r.X+1),(r.Y+1)*plate,float(r.Z+1)}};
        sealed=active=true;return;
    }
    local=refresh(world,v,density);
    if(local) {
        // Fail open if the near clip plane could cross a wall, e.g. when
        // flying through solid geometry in the editor.
        for(int j=int(floorf((eye.y-.16f)/plate))-y0;j<=int(floorf((eye.y+.16f)/plate))-y0;++j)
            for(int k=int(floorf(eye.z-.16f))-z0;k<=int(floorf(eye.z+.16f))-z0;++k)
                if(rows[j*N+k]&rangeMask(int(floorf(eye.x-.16f))-x0,int(floorf(eye.x+.16f))-x0+1)) return;
        if(closed()) {sealed=active=true;return;}
    }
    // A high aerial view rarely benefits from a terrain depth mask. A tower
    // around the camera can still use the local path above the tallest hill.
    bool terrain=!world.filledBelow.empty() && eye.y>=-4 && eye.y<=world.terrainPeak+128;
    if(!terrain && !local) return;
    // A tile stores an upper bound on the depth at which its entire cone
    // has hit something. No reprojected depth, queries or GPU readback.
    constexpr float tangent=.57735026919f;
    float sx=tangent*aspect;
    Vec sideAxis{cosf(cam.yaw),0,-sinf(cam.yaw)};
    Vec vertical{-sinf(cam.pitch)*sinf(cam.yaw),cosf(cam.pitch),-sinf(cam.pitch)*cosf(cam.yaw)};
    right={sideAxis.x/sx,0,sideAxis.z/sx};
    up={vertical.x/tangent,vertical.y/tangent,vertical.z/tangent};
    float origin[]={eye.x,eye.y,eye.z};
    float u[]={sideAxis.x*sx,0,sideAxis.z*sx};
    float w[]={vertical.x*tangent,vertical.y*tangent,vertical.z*tangent};
    float forward[]={front.x,front.y,front.z};
    int base[]={x0,y0,z0};
    farthest=0;
    for(int j=0;j<H;++j) for(int i=0;i<W;++i) {
        float a=(2*i+1.f)/W-1,b=(2*j+1.f)/H-1;
        float dir[3],spread[3],lo[3],hi[3];
        int major=0;
        for(int k=0;k<3;++k) {
            dir[k]=forward[k]+a*u[k]+b*w[k];
            spread[k]=fabsf(u[k])/W+fabsf(w[k])/H+1.e-5f;
            if(fabsf(dir[k])>fabsf(dir[major])) major=k;
        }
        float& stop=depth[j*W+i];stop=1.e10f;
        float lowSlope[3],highSlope[3],farFactor=0;
        auto project=[&](int axis) {
            float nearFactor=1/(fabsf(dir[axis])+spread[axis]);
            farFactor=1/(fabsf(dir[axis])-spread[axis]);
            for(int k=0;k<3;++k) {
                float low=dir[k]-spread[k],high=dir[k]+spread[k];
                lowSlope[k]=low*(low<0?farFactor:nearFactor)-.000002f;
                highSlope[k]=high*(high<0?nearFactor:farFactor)+.000002f;
            }
        };
        auto at=[&](float d) {
            for(int k=0;k<3;++k) {
                lo[k]=origin[k]+lowSlope[k]*d;
                hi[k]=origin[k]+highSlope[k]*d;
            }
            return d*farFactor;
        };
        if(local && fabsf(dir[major])>spread[major]+.01f) {
            project(major);
            float pitch=major==1?plate:1.f;
            int sign=dir[major]>0?1:-1;
            int start=int(floorf(origin[major]/pitch))-base[major];
            for(int p=start+sign;p>=0 && p<(major==1?Y:N);p+=sign) {
                float d=fabsf((p+base[major]+.5f)*pitch-origin[major]);
                float t=at(d);
                if(blocked(major,p,lo,hi)) {stop=t+.01f;break;}
            }
        }
        // Distant terrain: test a vertical cross-section of a guaranteed solid
        // volume. This fast path is available only for certified filled beds.
        int axis=fabsf(dir[0])>fabsf(dir[2])?0:2,other=2-axis;
        if(stop>3500 && fabsf(dir[axis])>spread[axis]+.1f && terrain) {
            project(axis);
            int sign=dir[axis]>0?1:-1;
            int start=int(floorf((origin[axis]+half)/tileSize));
            for(int p=start+sign;p>=0 && p<tiles;p+=sign) {
                float t=at(fabsf((p+.5f)*tileSize-half-origin[axis]));
                if(t>3500 || (lo[1]>world.terrainPeak && dir[1]>0)) break;
                if(hi[1]>world.terrainPeak) continue;
                if(lo[1]<minLevel*plate+1) break;
                int left=int(floorf((lo[other]+half-.02f)/tileSize));
                int end=int(floorf((hi[other]+half+.02f)/tileSize));
                if(left<0 || end>=tiles) continue;
                bool full=true;
                for(int q=left;q<=end;++q) {
                    int k=axis==0?q*tiles+p:p*tiles+q;
                    float bound=v?v->solidBelow(k):world.filledBelow[k];
                    if(hi[1]+.05f>=bound) {full=false;break;}
                }
                if(full) {stop=t+.1f;break;}
            }
        }
        if(stop<3500) active=true;
        farthest=std::max(farthest,stop);
    }
}
bool Visibility::hidden(Area area) const {
    if(!active) return false;
    auto a=area.low,b=area.high;
    if(sealed) return b.x<room.low.x || a.x>room.high.x || b.y<room.low.y ||
                      a.y>room.high.y || b.z<room.low.z || a.z>room.high.z;
    Vec c{(a.x+b.x)*.5f-eye.x,(a.y+b.y)*.5f-eye.y,(a.z+b.z)*.5f-eye.z};
    Vec r{(b.x-a.x)*.5f,(b.y-a.y)*.5f,(b.z-a.z)*.5f};
    float d=dot(c,front),dr=radius(front,r);
    float nearD=d-dr-.1f;
    if(nearD<=.075f) return false;
    if(nearD>farthest) return true;
    auto project=[&](Vec axis,int n,int& low,int& high) {
        float center=dot(c,axis),size=radius(axis,r)+.01f;
        float x=center-size,y=center+size;
        low=std::clamp(int(floorf((x/(x<0?nearD:d+dr+.1f)+1)*.5f*n-.002f)),0,n-1);
        high=std::clamp(int(floorf((y/(y>0?nearD:d+dr+.1f)+1)*.5f*n+.002f)),0,n-1);
    };
    int x,X,y,T;project(right,W,x,X);project(up,H,y,T);
    for(int j=y;j<=T;++j) for(int i=x;i<=X;++i)
        if(depth[j*W+i]>=nearD) return false;
    return true;
}
}
