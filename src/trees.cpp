#include "scene.hpp"
#include "generator.hpp"
#include "forms.hpp"
#include "volume_lod.hpp"
#include <stdexcept>
#include <limits>

namespace lw {
namespace {
constexpr int N=tileSize, center=15, maxY=84;
uint32_t mixBits(uint32_t x) {
    x^=x>>16; x*=0x7feb352du; x^=x>>15; x*=0x846ca68bu; return x^(x>>16);
}
uint32_t key(int x,int z,uint32_t s) {
    return mixBits(uint32_t(x)*0xba7c1ed3u ^ uint32_t(z)*0x891c431du ^ s);
}
struct Rand {
    uint32_t state;
    uint32_t next(){state+=0x9e3779b9;return mixBits(state);}
    int pick(int n){return int(next()%n);}
    float unit(){return (next()>>8)*(1.f/16777216);}
};
float grove(double x,double z,uint32_t seed) {
    auto a=int64_t(std::floor(x)),b=int64_t(std::floor(z));
    float u=float(x-a),v=float(z-b);
    u=u*u*(3-2*u);v=v*v*(3-2*v);
    auto h=[&](int i,int j){return float(terrain::hash(a+i,b+j,seed)>>8)*(1.f/16777216);};
    return std::lerp(std::lerp(h(0,0),h(1,0),u),std::lerp(h(0,1),h(1,1),u),v);
}
uint32_t pigment(unsigned rgb,float gain,int light) {
    auto c=[&](int k){return unsigned(std::clamp(((rgb>>k)&255)*gain,0.f,255.f));};
    return c(16)|(c(8)<<8)|(c(0)<<16)|(unsigned(light)<<24);
}
struct Bud {int x,z,y;float rx,rz;int layers;};

// Column occupancy is measured in plates. Each new part must touch a stud
// on a previously placed part. Only the bottom course is supplied by terrain.
struct Grower {
    Assembly& m;
    Rand r;
    std::vector<uint8_t> vox;
    std::vector<Bud> buds;
    unsigned bark,leaf;
    Grower(Assembly& model,uint32_t seed):m(model),r{seed},vox(N*N*maxY) {}
    uint8_t& at(int x,int z,int y){return vox[(y*N+z)*N+x];}
    bool put(int x,int z,int y,int w,int d,int thickness,bool green,float tone=1) {
        if(x<6 || z<6 || x+w>26 || z+d>26 || y+thickness>=maxY) return false;
        int type=thickness==1?firstPlate:0;
        while(type<partCount && (parts[type].w!=std::max(w,d) || parts[type].d!=std::min(w,d))) ++type;
        if(type>=partCount || parts[type].levels!=thickness) return false;
        int support=0;
        for(int j=z;j<z+d;++j) for(int i=x;i<x+w;++i) {
            for(int k=0;k<thickness;++k) if(at(i,j,y+k)) return false;
            if(y && at(i,j,y-1)) ++support;
        }
        if(y && support*2<w*d) return false;
        if(y && support<w*d) {
            for(int j=z;j<z+d;++j) for(int i=x;i<x+w;++i) {
                bool close=false;
                for(int s=std::max(z,j-2);s<std::min(z+d,j+3);++s)
                    for(int t=std::max(x,i-2);t<std::min(x+w,i+3);++t)
                        close|=abs(t-i)+abs(s-j)<=2 && at(t,s,y-1)!=0;
                if(!close) return false;
            }
        }
        for(int j=z;j<z+d;++j) for(int i=x;i<x+w;++i)
            for(int k=0;k<thickness;++k) at(i,j,y+k)=green?2:1;
        float gain=tone*(.86f+.28f*r.unit());
        uint32_t color=pigment(green?leaf:bark,gain,green?246:224);
        m.parts.bricks.push_back({uint8_t(x),uint8_t(z),uint8_t(type),d>w,int16_t(y+thickness),false,true,color});
        return true;
    }
    void undergrowth(int family) {
        constexpr unsigned petals[]={0xffbb1b,0xf5f2e7,0xf85265,0xbd82e3,0xff822b,0xe83243};
        int hue=r.pick(6);
        auto piece=[&](int i,int j,int y,int type,int turn,unsigned color) {
            Brick b{int16_t(i),int16_t(j),uint8_t(type),uint8_t(turn),
                    int16_t(y+parts[type].levels),false,true,pigment(color,.94f+.1f*r.unit(),249)};
            for(int z=j;z<j+b.length();++z) for(int x=i;x<i+b.width();++x)
                for(int l=y;l<b.top;++l) at(x,z,l)=1;
            m.parts.bricks.push_back(b);
        };
        if(family==3) {
            // Alternating cross-braced tiers. Only the central four studs
            // carry the next storey. The white shoulders always face out.
            constexpr unsigned snow=0xe6f4ff;
            unsigned pine=r.pick(2)?0x235f55:0x26725b;
            int y=3*(2+r.pick(3)),tiers=4+r.pick(3);
            for(int h=0;h<y;h+=3) piece(15,15,h,9,0,0x775034);
            m.wood=y/3;
            int axis=r.pick(2);
            for(int layer=0;layer<tiers;++layer,y+=6,axis^=1) {
                int radius=layer==tiers-1?2:layer<tiers/2?4:3;
                auto putLocal=[&](int i,int j,int h,int type,int turn,unsigned color) {
                    piece(axis?j:i,axis?i:j,h,type,turn^axis,color);
                };
                putLocal(14,15,y,33,0,pine);
                for(int q:{14,16}) putLocal(q,14,y+1,33,1,pine);
                for(int q:{14,16}) putLocal(16-radius,q,y+2,radius==4?35:radius==3?34:33,0,pine);
                piece(15,15,y+3,9,0,pine);
                for(int sign:{-1,1}) {
                    int turn=sign>0?0:2;
                    if(radius>=3) {
                        for(int q:{14,16})
                            putLocal(sign>0?14+radius:16-radius,q,y+3,firstSlope+1,turn,
                                     r.pick(4)?snow:pine);
                    } else {
                        putLocal(sign>0?17:14,15,y+3,cheese,turn,snow);
                        putLocal(sign>0?17:14,16,y+3,cheese,turn,snow);
                    }
                    putLocal(15,sign>0?17:14,y+3,57,0,r.pick(3)?snow:pine);
                }
            }
            piece(15,15,y,9,0,pine);
            for(int j:{15,16}) for(int i:{15,16}) piece(i,j,y+3,cheese,i==15?2:0,snow);
        } else if(family==4) {
            // A clump shares a single root. Offset leaves break up the rows.
            piece(15,15,0,31,0,0x528934);m.wood=1;
            int axis=r.pick(2);
            for(int j=0;j<2;++j) {
                int length=2+r.pick(3),start=length==4?14:length==3?14+r.pick(2):15;
                piece(axis?15+j:start,axis?start:15+j,1,firstPlate+length-1,axis,j?0x80b531:0x519b35);
                for(int i=0;i<length;++i) {
                    int x=axis?15+j:start+i,z=axis?start+i:15+j;
                    if(i!=j && !r.pick(3)) {
                        if(r.pick(2)) piece(x,z,2,cheese,(i<length/2?2:0)+axis,0x77ae34);
                        continue;
                    }
                    int y=2;
                    if(r.pick(3)) {piece(x,z,y,roundBrick,0,0x479339);y+=3;}
                    if(r.pick(2)) {piece(x,z,y,roundPlate,0,0x83b634);++y;}
                    unsigned col=petals[r.pick(4)?hue:r.pick(6)];
                    piece(x,z,y,roundPlate,0,col);
                    if(r.pick(3)) piece(x,z,y+1,roundTile,0,r.pick(2)?0xffd632:col);
                }
            }
        } else {
            // Columnar cactus with offset, upturned arms and a blossom.
            constexpr unsigned green=0x40895c;
            int turn=r.pick(2),u=1-turn,v=turn;
            for(int k=0;k<2;++k) piece(15,15,3*k,roundBrick,0,green);
            piece(15-u,15-v,6,23,turn,green);
            piece(15-u,15-v,7,roundBrick,0,green);
            piece(15,15,7,roundBrick,0,green);
            piece(15,15,10,23,turn,green);
            piece(15+u,15+v,11,roundBrick,0,green);
            m.wood=int(m.parts.bricks.size());
            int top=11+3*(2+r.pick(3));
            for(int h=11;h<top;h+=3) piece(15,15,h,roundBrick,0,green);
            piece(15,15,top,roundPlate,0,0xd94754);
            piece(15,15,top+1,roundTile,0,0xffbd36);
        }
    }
    void grow(int family) {
        if(family>=3) undergrowth(family);
        else canopy(family);
        finishModel();
    }
    void canopy(int family) {
        constexpr unsigned leaves[]={0x46953d,0x37804c,0x549d36,0x227952,0x78ae32,
                                     0x3b914c,0x629f31,0x428841,0x91b637,0x31884a};
        constexpr unsigned trunks[]={0x94502c,0x754028,0x8d5734,0x6e3d25,0x884527};
        leaf=leaves[r.pick(10)];bark=trunks[r.pick(5)];
        if(family==1) leaf=r.pick(2)?0x256156:0x327366;
        if(family==2) leaf=r.pick(2)?0xc55826:0xe6a43b;
        int width=1+(r.pick(5)!=0),depth=width==2?1+r.pick(2):1;
        int bare=4+r.pick(5),arms=3+r.pick(3),dir=r.pick(4);
        if(family==1) {bare=3;arms=8;}
        if(family==2) {bare=3;arms=3;}
        int height=bare+arms+1;
        int x=center,z=center;
        float vigor=.82f+r.unit()*.37f;
        auto bud=[&](int i,int j,int y) {
            if(family==1) {
                float spread=std::clamp(5.1f-y*.106f,1.35f,4.2f);
                buds.push_back({i,j,y,spread,spread,7});return;
            }
            buds.push_back({i,j,y,vigor*(2.9f+1.6f*r.unit()),vigor*(2.9f+1.6f*r.unit()),4+r.pick(4)});
        };
        // A branch starts with a beam crossing the trunk, then turns or
        // extends in overlapping steps. The next trunk course rests on it.
        for(int layer=0;layer<height;++layer) {
            int y=layer*3;
            if(layer==bare-1 && width==2 && depth==2 && r.pick(2)) {
                if(r.pick(2)) {x+=r.pick(2);width=1;}
                else {z+=r.pick(2);depth=1;}
            }
            if(layer<bare || layer==height-1) {
                if(!put(x,z,y,width,depth,3,false)) throw std::runtime_error("Tree trunk support");
                continue;
            }
            dir=(dir+1+r.pick(2))%4;
            int dx=(dir==0)-(dir==2),dz=(dir==1)-(dir==3);
            int reach=dx?width:depth;
            int bx=x+std::min(dx,0)*reach,bz=z+std::min(dz,0)*reach;
            if(!put(bx,bz,y,width+abs(dx)*reach,depth+abs(dz)*reach,3,false)) {
                if(!put(x,z,y,width,depth,3,false)) throw std::runtime_error("Tree fork support");
                continue;
            }
            int u=x+(dx>0?width-1+reach:dx<0?-reach:r.pick(width));
            int v=z+(dz>0?depth-1+reach:dz<0?-reach:r.pick(depth));
            int h=y+3;
            for(int i=0,steps=1+r.pick(3);i<steps;++i) {
                if(i==1 && r.pick(2)) {int sign=r.pick(2)?1:-1;std::swap(dx,dz);dx*=sign;dz*=sign;}
                if(!put(u+std::min(dx,0),v+std::min(dz,0),h,1+abs(dx),1+abs(dz),3,false)) break;
                u+=dx;v+=dz;h+=3;
            }
            bud(u,v,h);
        }
        bud(x,z,height*3);
        m.wood=int(m.parts.bricks.size());
        // Build a union of off-centre lobes. Grow from twig tips and from
        // previous leaf courses only. Isolated noise can never form a part.
        int last=0;
        for(auto b:buds) last=std::max(last,b.y+3*b.layers);
        for(int y=3*bare;y<last;y+=3) {
            bool wanted[N][N]{};
            for(auto b:buds) if(y>=b.y && y<b.y+3*b.layers) {
                float t=float(y-b.y)/(3*b.layers);
                float size=1.f-2.6f*(t-.40f)*(t-.40f);
                for(int j=6;j<26;++j) for(int i=6;i<26;++i) {
                    float a=(i-b.x)/b.rx,c=(j-b.z)/b.rz;
                    if(a*a+c*c<size+.24f*(r.unit()-.5f)) wanted[j][i]=true;
                }
            }
            int offset=r.pick(400);
            for(int k=0;k<400;++k) {
                int q=(offset+k*137)%400, i=6+q%20,j=6+q/20;
                if(!wanted[j][i] || !at(i,j,y-1) || at(i,j,y)) continue;
                if(at(i,j,y-1)==1) {
                    bool tip=false;
                    for(auto b:buds) tip|=b.y==y && b.x==i && b.z==j;
                    if(!tip) continue;
                }
                float tone=.73f+.44f*float(y-3*bare)/float(last-3*bare);
                for(int trial=0;trial<12;++trial) {
                    int w=trial<3?4:trial<6?3:trial<11?2:1;
                    int d=trial<6?2:trial<8?2:1;
                    if(r.pick(2)) std::swap(w,d);
                    int a=i-r.pick(w),b=j-r.pick(d);
                    if(a<6 || b<6 || a+w>26 || b+d>26) continue;
                    int good=0;
                    for(int s=b;s<b+d;++s) for(int t=a;t<a+w;++t) good+=wanted[s][t];
                    if(good*3<w*d*2) continue;
                    bool plateCap=y+3==last || (trial>=8 && r.pick(4)==0);
                    if(put(a,b,y,w,d,plateCap?1:3,true,tone)) break;
                }
            }
        }
        // One-stud twigs and fruit retain their attachment positions.
        for(auto& b:m.parts.bricks) {
            bool open=true;
            for(int j=b.z;j<b.z+b.length();++j) for(int i=b.x;i<b.x+b.width();++i)
                open&=!at(i,j,b.top);
            if(b.width()==1 && b.length()==1) {
                if(b.type==0 && (b.bottom() || family!=0)) b.type=roundBrick;
                if(b.type==firstPlate) b.type=roundPlate;
            }
            if(open && b.type==roundPlate && family!=1 && !r.pick(6)) {
                b.rgba=pigment(r.pick(2)?0xffb523:0xdc3844,1,247);
            }
        }
    }
    void finishModel() {
        m.bottom.fill(INT16_MAX);
        for(auto& b:m.parts.bricks) {
            m.x0=std::min(m.x0,int(b.x));m.z0=std::min(m.z0,int(b.z));
            m.x1=std::max(m.x1,b.x+b.width());m.z1=std::max(m.z1,b.z+b.length());
            m.height=std::max(m.height,int(b.top));
            for(int j=b.z;j<b.z+b.length();++j) for(int i=b.x;i<b.x+b.width();++i) {
                auto& low=m.bottom[j*N+i];
                low=std::min(low,int16_t(b.bottom()));
                if(studAt(b,i,j) && !at(i,j,b.top)) m.parts.studs.push_back({uint8_t(i),uint8_t(j),b.top,b.rgba});
            }
        }

    }
};

// Simplify only the visible copy. Fit short horizontal strips to occupied
// leaf cells; preserve spaced branches, the crown outline and mean pigment.
void simplify(Assembly& m,int stepY,int stepZ,std::vector<Instance>& out) {
    const auto& root=m.parts.bricks.front();
    float trunk=0,straight=0;
    for(int k=0;k<m.wood;++k) {
        auto& b=m.parts.bricks[k];
        trunk=std::max(trunk,b.top*plate);
        if(b.width()==root.width() && b.length()==root.length() && b.x==root.x && b.z==root.z &&
           b.bottom()*plate==straight) straight=b.top*plate;
        else if(stepZ<=3)
            out.push_back({{b.x+.5f*b.width(),b.top*plate,b.z+.5f*b.length()},b.rgba,float(b.width()),float(b.length()),1.2f,1});
    }
    if(stepZ<=3) trunk=straight;
    out.push_back({{root.x+.5f*root.width(),trunk,root.z+.5f*root.length()},root.rgba,
                   float(root.width()),float(root.length()),trunk,1});
    for(int y=0;y<m.height;y+=stepY) for(int z=m.z0;z<m.z1;z+=stepZ) {
        int left=N,right=0,low=maxY,high=0,front=N,back=0;
        int red=0,green=0,blue=0,light=0,count=0;
        for(size_t k=m.wood;k<m.parts.bricks.size();++k) {
            auto& b=m.parts.bricks[k];
            int a=std::max(y,b.bottom()),c=std::min(y+stepY,int(b.top));
            int f=std::max(z,int(b.z)),g=std::min(z+stepZ,b.z+b.length());
            if(c<=a || g<=f) continue;
            left=std::min(left,int(b.x));right=std::max(right,b.x+b.width());
            low=std::min(low,a);high=std::max(high,c);
            front=std::min(front,f);back=std::max(back,g);
            int w=(c-a)*(g-f)*b.width();
            count+=w;light+=w*(b.rgba>>24);red+=w*(b.rgba&255);green+=w*((b.rgba>>8)&255);blue+=w*((b.rgba>>16)&255);
        }
        if(!count) continue;
        uint32_t col=uint32_t(red/count)|uint32_t(green/count)<<8|uint32_t(blue/count)<<16|uint32_t(light/count)<<24;
        out.push_back({{(left+right)*.5f,high*plate,(front+back)*.5f},col,
                       float(right-left),float(back-front),(high-low)*plate,1});
    }
}
}
void World::generateForest(const World* previous) {
    constexpr int variants=320;
    int built=int(construction.models.size());
    construction.models.resize(variants);
    for(int i=built;i<variants;++i) {
        auto& model=construction.models[i];
        Grower(model,key(i,73,seed)).grow(i<256?i/86:i<288?3:i<308?4:5);
        if(std::any_of(model.parts.bricks.begin(),model.parts.bricks.end(),
                [](const Brick& b){return parts[b.type].form!=nullptr;})) {
            // The same volumetric reducer also handles intact assemblies.
            // Build once per template, independently of placement count.
            static_assert(levels==volumeLevels);
            auto& input=model.proxy[0];
            for(auto& b:model.parts.bricks) drawForm(b,[&](Instance inst){input.push_back(inst);});
            buildVolumeLods(input,[&](int j,std::span<const Instance> data) {
                model.proxy[j].assign(data.begin(),data.end());
            });
            for(int j=1;j<levels;++j) if(model.proxy[j].empty()) model.proxy[j]=model.proxy[j-1];
            continue;
        }
        // The 1:1 shell preserves every exposed stud position. Merge only
        // flush vertical runs of like material, without filling any air.
        auto& shell=model.proxy[0];
        auto faces=exteriorFaces(model.parts);
        for(size_t k=0;k<model.parts.bricks.size();++k) {
            const auto& b=model.parts.bricks[k];
            if(!faces[k]) continue;
            float w=float(b.width()),d=float(b.length());
            float x=b.x+w*.5f,z=b.z+d*.5f;
            auto run=std::find_if(shell.rbegin(),shell.rend(),[&](const Instance& p) {
                return p.width==w && p.length==d && p.position.x==x && p.position.z==z &&
                    p.position.y==b.bottom()*plate && p.rgba==b.rgba;
            });
            if(run==shell.rend()) shell.push_back({{x,b.top*plate,z},b.rgba,w,d,parts[b.type].height(),1});
            else {run->position.y=b.top*plate;run->depth+=parts[b.type].height();run->rgba=b.rgba;}
        }
        simplify(model,6,3,model.proxy[1]);
        simplify(model,9,4,model.proxy[2]);
        simplify(model,14,7,model.proxy[3]);
        simplify(model,24,12,model.proxy[4]);
    }
    construction.sites.resize(treeCells*treeCells);
    const int dx=previous?int(origin.x-previous->origin.x):0;
    const int dz=previous?int(origin.z-previous->origin.z):0;
    for(int j=0;j<treeCells;++j) for(int i=0;i<treeCells;++i) {
        int u=i+dx/treeCell,v=j+dz/treeCell;
        if(previous && unsigned(u)<treeCells && unsigned(v)<treeCells) {
            // A validated plot never samples or contacts another plot.
            auto& dst=construction.sites[j*treeCells+i];
            dst=previous->construction.sites[v*treeCells+u];
            if(dst.threshold<=100) {dst.x-=dx;dst.z-=dz;}
            continue;
        }
        auto gi=(origin.x-half)/treeCell+i,gj=(origin.z-half)/treeCell+j;
        Rand r{terrain::hash(gi,gj,seed+12545)};
        int x0=i*treeCell,z0=j*treeCell;
        int biome=at((x0+10)/step,(z0+10)/step).biome;
        auto& h=terrain::habitat(biome);
        if(h.trees==0) continue;
        if(biome==Snow && at((x0+10)/step,(z0+10)/step).levels>seaLevel+166) continue;
        int id=h.grove==3?256+r.pick(32):h.grove==4?288+r.pick(20):h.grove==5?308+r.pick(12):
            h.grove*86+r.pick(h.grove==2?84:86);
        auto& m=construction.models[id];
        float n=.66f*grove(gi*.127,gj*.127,seed+822)+.34f*grove(gi*.35,gj*.35,seed+534);
        float rate=std::clamp((n-.305f)*3.25f,0.f,1.f);
        if(h.grove==4) rate=.28f+.72f*rate;
        if(rate<=0) continue;
        int threshold=1+int(100*r.unit()/std::max(rate*1.38f*h.trees,.001f));
        if(threshold>100) continue;
        // A site's entire footprint fits one disjoint plot. Changing density
        // only filters already validated placements; existing trees stay put.
        for(int k=0;k<18;++k) {
            int x=x0-m.x0+r.pick(treeCell-(m.x1-m.x0)+1);
            int z=z0-m.z0+r.pick(treeCell-(m.z1-m.z0)+1);
            auto& groundCell=at((x+center)/step,(z+center)/step);
            auto& g=terrain::habitat(groundCell.biome);
            if(!g.trees || (g.grove!=h.grove && (g.grove>=3 || h.grove>=3))) continue;
            int base=surfacePlates((z+center)*span+x+center);
            bool ok=true;
            for(int row=m.z0;row<m.z1 && ok;++row) for(int col=m.x0;col<m.x1;++col) {
                int bottom=m.bottom[row*N+col];
                if(bottom==INT16_MAX) continue;
                int top=surfacePlates((z+row)*span+x+col);
                if(top>base+bottom || (bottom==0 && (top!=base || construction.covered[(z+row)*span+x+col]==255))) {ok=false;break;}
            }
            if(!ok) continue;
            construction.sites[j*treeCells+i]={x-half,z-half,base,id,threshold};
            break;
        }
    }
}
}

