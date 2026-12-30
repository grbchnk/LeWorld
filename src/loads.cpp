#include "loads.hpp"
#include <numeric>
namespace lw::physical {
namespace {
float sq(float v){return v*v;}
int other(const Bond& e,int i){return e.a==i?e.b:e.a;}
Vec momentOfInertia(const Brick& b,Vec alpha){
    Vec s=halfSize(b)*2;
    return Vec{alpha.x*(s.y*s.y+s.z*s.z),alpha.y*(s.x*s.x+s.z*s.z),
               alpha.z*(s.x*s.x+s.y*s.y)}*(grams(b.type)/12);
}
}
float Bond::demand(Wrench w) const{
    // Brick Shift LegacySimplified, N and N*pitch. An exact rejection
    // test for insignificant wrenches avoids sqrt on most seams.
    float limit=n*strength;
    if(dot(w.f,w.f)/6.25f+dot(w.m,w.m)/sq(1.21f*depth)<=sq(limit))return 0;
    float bend=sqrtf(sq(w.m.x)+sq(w.m.z));
    float edge=bend>1e-8f?(ex*fabsf(w.m.z)+ez*fabsf(w.m.x))/bend:0;
    float opening=std::max(w.f.y,0.f);
    float effective=std::max(0.f,bend+(edge+.5f)*std::min(w.f.y,0.f))/depth;
    float peel=(effective+edge*opening)/(n*(1.21f+5.16f*edge*rows));
    float pull=opening/(2.5f*n);
    float shear2=(sq(w.f.x)+sq(w.f.z))/sq(5*n);
    float twist=w.m.y/(1.75f*n+5*radial);
    return (sq(std::max(pull,peel))+shear2+sq(twist))/sq(strength);
}
void Graph::join(int a,int b,const Brick& bottom,const Brick& top,float scale){
    if(bottom.top!=top.bottom() || studless(parts[bottom.type].profile))return;
    auto u=box(bottom),v=box(top);
    int x=std::max(u.x,v.x),X=std::min(u.X,v.X),z=std::max(u.z,v.z),Z=std::min(u.Z,v.Z);
    auto trim=[&](const Brick& p){
        int w=p.rotated&1?1:parts[p.type].w;
        int d=p.rotated&1?parts[p.type].w:1;
        if(p.rotated&1){
            int k=p.z+(p.rotated==3?d-1:0);
            z=std::max(z,k);Z=std::min(Z,k+1);
        }else{
            int k=p.x+(p.rotated==2?w-1:0);
            x=std::max(x,k);X=std::min(X,k+1);
        }
    };
    if(parts[bottom.type].profile==Slope)trim(bottom);
    if(parts[top.type].profile==Inverted)trim(top);
    if(x>=X || z>=Z)return;
    float n=float((X-x)*(Z-z)),ex=(X-x-1)*.5f,ez=(Z-z-1)*.5f;
    float radial=0;
    for(int i=0;i<X-x;i++)for(int j=0;j<Z-z;j++)radial+=sqrtf(sq(i-ex)+sq(j-ez));
    edges.push_back({a,b,{(x+X)*.5f,bottom.top*plate,(z+Z)*.5f},n,ex,ez,radial,
        parts[top.type].levels==3?.57735027f:1.f,
        n<=4?1.f:std::max(.6f,powf(4.f/n,.7f)),scale});
}
void Graph::index(){
    adj.clear();adj.resize(nodes.size());
    for(int i=0;i<int(edges.size());i++){
        auto& e=edges[i];
        if(e.a>=0)adj[e.a].push_back(i);
        if(e.b>=0)adj[e.b].push_back(i);
    }
}
std::vector<Wrench> Graph::weight() const{
    std::vector<Wrench> out(nodes.size());
    for(size_t i=0;i<nodes.size();i++)out[i].f.y=-grams(nodes[i].b.type)*.001f*gravity;
    return out;
}
void Graph::subtractMotion(const Rigid& r,std::vector<Wrench>& w) const{
    Wrench net;
    for(size_t i=0;i<w.size();i++)net.add(w[i].at(centre(nodes[i].b),r.rest));
    auto& t=r.inverseTensor;
    Vec a=net.f*(1/r.mass);
    Vec alpha{dot({t.xx,t.yx,t.zx},net.m),dot({t.yx,t.yy,t.zy},net.m),dot({t.zx,t.zy,t.zz},net.m)};
    for(size_t i=0;i<w.size();i++){
        auto& b=nodes[i].b;
        Vec d=centre(b)-r.rest;
        w[i].f=w[i].f-(a+cross(alpha,d))*grams(b.type);
        w[i].m=w[i].m-momentOfInertia(b,alpha);
    }
}
int Graph::nearest(Vec p) const{
    int best=-1;float value=INFINITY;
    for(int i=0;i<int(nodes.size());i++){
        auto& b=nodes[i].b;
        Vec d=absolute(p-centre(b))-halfSize(b);
        float score=std::max({d.x,d.y,d.z});
        if(score<value){value=score;best=i;}
    }
    return best;
}
Failure Graph::solve(std::vector<Wrench> w,int root,float joules){
    std::vector<int> depth(nodes.size(),-1),order;
    order.reserve(nodes.size());
    auto push=[&](int i,int d){
        if(i>=0 && depth[i]<0){depth[i]=d;order.push_back(i);}
    };
    if(root>=0)push(root,0);
    else {
        // Follow every downward route to terrain. Two columns can have
        // different numbers of courses but support the same beam.
        for(auto& e:edges)if(!e.broken && e.a<0)push(e.b,0);
        for(size_t k=0;k<order.size();k++){
            int i=order[k];
            depth[i]=int(nodes[i].b.top)-minLevel+1;
            for(int j:adj[i]){
                auto& e=edges[j];
                if(!e.broken && e.a==i)push(e.b,0);
            }
        }
        auto byHeight=[&](int a,int b){return depth[a]<depth[b];};
        if(!std::is_sorted(order.begin(),order.end(),byHeight))
            std::stable_sort(order.begin(),order.end(),byHeight);
        // Additional paths via hanging pieces start above all upright ranks.
        for(auto& e:edges)if(!e.broken && e.b<0)push(e.a,65536);
    }
    for(size_t k=0;k<order.size();k++){
        int i=order[k];
        int next=root>=0?depth[i]+1:std::max(65536,depth[i])+1;
        for(auto j:adj[i])if(!edges[j].broken)push(other(edges[j],i),next);
    }
    Failure worst;
    std::vector<int> parents;
    for(auto at=order.rbegin();at!=order.rend();++at){
        int i=*at;
        if(i==root)break;
        Vec c=centre(nodes[i].b);
        parents.clear();
        float stiffness=0;Vec mean{};
        for(int j:adj[i]){
            auto& e=edges[j];
            if(e.broken)continue;
            int k=other(e,i);
            if(k>=0 && depth[k]>=depth[i])continue;
            parents.push_back(j);stiffness+=e.n;mean=mean+(e.c-c)*e.n;
        }
        if(parents.empty())continue;
        mean=mean*(1/stiffness);
        // Share axial reactions across parallel supports. Project the moment
        // onto a lever arm, leaving only the residual as a free couple.
        auto load=w[i].at(c,c+mean);
        float xx=0,xz=0,zz=0;
        if(parents.size()>1)for(int j:parents){
            auto& e=edges[j];Vec d=(e.c-c)-mean;
            xx+=e.n*d.x*d.x;xz+=e.n*d.x*d.z;zz+=e.n*d.z*d.z;
        }
        float gx=0,gz=0;
        if(xx+zz>1e-6f){
            float reg=.0001f*(xx+zz);
            float det=(xx+reg)*(zz+reg)-xz*xz;
            gx=((zz+reg)*load.m.z+xz*load.m.x)/det;
            gz=(-(xx+reg)*load.m.x-xz*load.m.z)/det;
            load.m=load.m-Vec{-xz*gx-zz*gz,0,xx*gx+xz*gz};
        }
        for(int j:parents){
            auto& e=edges[j];int k=other(e,i);
            auto share=load.scale(e.n/stiffness);
            Vec d=(e.c-c)-mean;
            share.f.y+=e.n*(gx*d.x+gz*d.z);
            if(k>=0)w[k].add(share.at(e.c,centre(nodes[k].b)));
            auto oriented=share.scale(e.b==i?1.f:-1.f);
            if(.002f*e.n*e.strength>joules)continue;
            float demand=e.demand(oriented);
            if(demand>worst.demand)worst={j,demand,oriented};
        }
    }
    return worst;
}
// Extract only unanchored islands. Preserve member order and broken edges
// implicitly: an absent edge is never synthesized for a free body.
std::vector<Graph> Graph::loose(bool fixed) const{
    std::vector<int> tag(nodes.size(),-1),local(nodes.size()),queue;
    std::vector<Graph> groups;
    for(int start=0;start<int(nodes.size());++start)if(tag[start]<0){
        int group=int(groups.size());bool anchor=false;
        tag[start]=group;queue.clear();queue.push_back(start);
        for(size_t p=0;p<queue.size();p++){
            int i=queue[p];
            for(int j:adj[i]){
                auto& e=edges[j];if(e.broken)continue;
                int k=other(e,i);
                if(k<0){anchor=true;continue;}
                if(tag[k]<0){tag[k]=group;queue.push_back(k);}
            }
        }
        if(anchor && fixed){for(int i:queue)tag[i]=INT_MAX;continue;}
        auto& g=groups.emplace_back();g.nodes.reserve(queue.size());
        for(int i:queue){local[i]=int(g.nodes.size());g.nodes.push_back(nodes[i]);}
    }
    for(auto e:edges)if(!e.broken && e.a>=0 && e.b>=0 && tag[e.a]!=INT_MAX){
        auto& g=groups[tag[e.a]];
        e.a=local[e.a];e.b=local[e.b];g.edges.push_back(e);
    }
    for(auto& g:groups)g.index();
    return groups;
}
std::vector<Piece> Neighbours::around(const Brick& b){
    std::vector<Piece> out;
    auto a=box(b);
    for(int y:{a.y-1,a.Y}){
        int Y=y>>4;
        for(int z=a.z>>3;z<=((a.Z-1)>>3);z++)for(int x=a.x>>3;x<=((a.X-1)>>3);x++){
            auto [it,load]=cells.try_emplace(key(x,Y,z));
            if(load)volume.query({x*8,Y*16,z*8,x*8+8,Y*16+16,z*8+8},it->second);
            for(auto& p:it->second){
                auto t=box(p.b);
                if(y==a.Y?t.y!=a.Y:t.Y!=a.y)continue;
                int u=std::max(t.x,a.x),v=std::max(t.z,a.z);
                if((u>>3)!=x || (v>>3)!=z || u>=std::min(t.X,a.X) || v>=std::min(t.Z,a.Z))continue;
                const Brick& lower=y==a.Y?b:p.b;
                const Brick& upper=y==a.Y?p.b:b;
                bool connected=false;
                for(int l=v;l<std::min(t.Z,a.Z) && !connected;l++)
                    for(int j=u;j<std::min(t.X,a.X);j++)
                        if(studAt(lower,j,l) && baseAt(upper,j,l)){connected=true;break;}
                if(connected)out.push_back(p);
            }
        }
    }
    return out;
}
}

