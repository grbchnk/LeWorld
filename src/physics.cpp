#include "physics.hpp"
#include "forms.hpp"
#include <stdexcept>
#include <chrono>
namespace lw::physical {
namespace {
constexpr float strikeTime=.0035f;
constexpr int window=10;
constexpr float slowTime=window*tick;
constexpr float impactSpeed=.65f;
Vec com(const Graph& g){
    Vec c{},base=centre(g.nodes.front().b);float m=0;
    for(auto& p:g.nodes){float w=grams(p.b.type);c=c+(centre(p.b)-base)*w;m+=w;}
    return base+c*(1/m);
}
}
int Simulation::spawn(Graph g,const Pose* prior,Vec rest){
    int id=dynamics.add(g.nodes,prior,rest);
    fragments.emplace(id,std::move(g));
    bounds.clear();
    redraw=true;
    return id;
}
size_t Simulation::partTotal() const{
    size_t count=0;
    for(auto& [id,g]:fragments)count+=g.nodes.size();
    for(auto& p:stored)count+=p.g.nodes.size();
    return count;
}
void Simulation::discardPressure(){
    freePressure.clear();supportPressure.clear();
}
void Simulation::shift(Origin pos){
    dynamics.leave();onLoose=false;highlight=-1;
    // Handles are local to Entasis. Keep the grip attached to the same
    // fragment even when the SDK immediately recycles its integer handle.
    size_t carried=SIZE_MAX;
    goal=goal+Vec{float(origin.x-pos.x),0,float(origin.z-pos.z)};
    discardPressure();
    for(auto& [id,g]:fragments){
        if(id==held)carried=stored.size();
        auto& r=dynamics.bodies.at(id);
        stored.push_back({std::move(g),r.pose,r.rest,origin});
        dynamics.remove(id);
    }
    bounds.clear();fragments.clear();dynamics.clearFixed();held=-1;
    for(size_t i=0;i<stored.size();){
        auto& p=stored[i];
        auto copy=p.pose;
        copy.position=copy.position+Vec{float(p.origin.x-pos.x),0,float(p.origin.z-pos.z)};
        if(std::max(fabsf(copy.position.x),fabsf(copy.position.z))>half-32){++i;continue;}
        int next=spawn(std::move(p.g),&copy,p.rest);
        if(i==carried){held=next;carried=SIZE_MAX;}
        else if(carried==stored.size()-1)carried=i;
        if(i+1<stored.size())p=std::move(stored.back());
        stored.pop_back();
    }
    origin=pos;redraw=true;
}
void Simulation::bind(Volume& v,Origin pos,int forest){
    dynamics.volume=&v;
    if(pos!=origin)shift(pos);
    if(forest!=density){
        density=forest;dynamics.clearFixed();discardPressure();
    }
}
Simulation::Seam Simulation::seam(const Brick& a,const Brick& b) const{
    return {origin.x+a.x,a.bottom(),origin.z+a.z,origin.x+b.x,b.bottom(),origin.z+b.z};
}
void Simulation::sever(const Brick& b){
    dynamics.changed(b);
    if(!open.empty()){
        auto loc=seam(b,b);
        std::erase_if(open,[&](auto& k){
            return std::equal(loc.begin(),loc.begin()+3,k.begin()) ||
                   std::equal(loc.begin(),loc.begin()+3,k.begin()+3);
        });
    }
}
bool Simulation::component(const Piece& seed,Neighbours& cache,Graph& g,
                           std::unordered_map<uint64_t,int>& ids,std::vector<Seam>* seams){
    ids.emplace(key(seed.b),0);g.nodes.push_back(seed);
    for(int i=0;i<int(g.nodes.size());++i){
        auto current=g.nodes[i];
        checked.insert(key(current.b));
        for(auto p:cache.around(current.b)){
            int k=-1;
            bool below=p.b.top==current.b.bottom();
            auto& lower=below?p.b:current.b;
            auto& upper=below?current.b:p.b;
            auto s=seam(lower,upper);
            if(open.contains(s))continue;
            if(structure(p)){
                auto [it,newNode]=ids.try_emplace(key(p.b),int(g.nodes.size()));
                if(newNode){
                    if(g.nodes.size()==limit){++stats.overLimit;return false;}
                    g.nodes.push_back(p);
                }
                k=it->second;
                if(k<i)continue;
            }else if(!seams)continue; // a carried graph has no terrain anchors
            float strength=current.source==Source::Tree || p.source==Source::Tree?.55f:1.f;
            size_t n=g.edges.size();
            g.join(below?k:i,below?i:k,lower,upper,strength);
            if(seams && n!=g.edges.size())seams->push_back(s);
        }
    }
    g.index();
    stats.visited+=g.nodes.size();stats.edges+=g.edges.size();
    return true;
}
void Simulation::evaluate(const Piece& seed,Neighbours& cache,const Force* force){
    if(!structure(seed) || checked.contains(key(seed.b)))return;
    std::unordered_map<uint64_t,int> ids;
    Graph g;
    std::vector<Seam> seams;
    if(!component(seed,cache,g,ids,&seams))return;
    Vec pivot=centre(seed.b);
    bool failed=false;
    Force combined;
    if(force){
        for(auto& [id,f]:fixedLoads)if(ids.contains(id)){
            combined.energy+=f.energy;
            combined.fast|=f.fast;
        }
    }
    for(int round=0;round<12;round++){
        auto w=g.weight();
        bool hit=force && !round;
        if(hit){
            for(auto& [k,f]:fixedLoads)if(auto it=ids.find(k);it!=ids.end()){
                float duration=f.fast?strikeTime:slowTime;
                w[it->second].add(Wrench{f.impulse,f.torque}.scale(1/duration).at(f.point,centre(f.target.b)));
            }
        }
        ++stats.staticSolves;
        auto failure=g.solve(std::move(w),-1,hit && combined.fast?combined.energy:INFINITY);
        if(failure.index<0)break;
        auto& e=g.edges[failure.index];
        pivot=e.c;e.broken=true;failed=true;
        open.insert(seams[failure.index]);
        if(hit && combined.fast)++stats.impactBreaks;
        else if(hit)++stats.pressureBreaks;
        else ++stats.weightBreaks;
    }
    auto loose=g.loose(true);
    for(auto& part:loose){
        auto c=com(part);
        auto& v=*dynamics.volume;
        if(v.erase(part.nodes)!=part.nodes.size())throw std::runtime_error("Stale island in volume");
        for(auto& p:part.nodes)sever(p.b);
        Pose start;
        start.position=c;
        Vec lever=c-pivot;
        if(part.nodes.size()>1){
            auto axis=cross(lever,{0,-1,0});
            float n=norm(axis);
            // Short rotation during release around the last supporting edge.
            start.angular=axis*(std::min(failed?3.5f:1.6f,n*2)/std::max(n,.0001f));
            start.linear=cross(start.angular,lever);
        }
        if(combined.fast){
            float total=0,budget=0;
            Vec net{};
            for(auto& p:part.nodes){
                total+=grams(p.b.type);
                auto it=fixedLoads.find(key(p.b));
                if(it!=fixedLoads.end() && it->second.fast){
                    budget+=it->second.energy;
                    net=net+it->second.impulse;
                }
            }
            Vec dv=net*(1/(impulseSI*total));
            float cap=sqrtf(2000*budget/total)/metre;
            start.linear=start.linear+dv*std::min(1.f,cap/std::max(.01f,norm(dv)));
        }
        stats.emitted+=part.nodes.size();++stats.groups;
        spawn(std::move(part),&start,c);
    }
    // A previous query might still hold the removed pieces.
    if(!loose.empty())cache.cells.clear();
}
void Simulation::release(std::span<const Piece> pieces,Vec normal,bool eject){
    if(pieces.empty())return;
    checked.clear();discardPressure();
    auto& volume=*dynamics.volume;
    for(auto& p:pieces){
        sever(p.b);
        Graph g;g.nodes.push_back(p);g.index();
        Pose pose;
        pose.position=centre(p.b);
        // About 0.75 stud of lift under gravity. Keep lateral velocity and
        // angular tip speed small so a long brick clears its neighbours.
        pose.linear={normal.x*5+3,45,normal.z*5+2};
        float spin=2.f/std::max(p.b.width(),p.b.length());
        pose.angular={spin,.35f,-spin};
        if(!eject){pose.linear={normal.x*8,0,normal.z*8};pose.angular={};}
        if(auto it=surfaceLoads.find(key(p.b));it!=surfaceLoads.end() && it->second.target.source==p.source){
            // Redirect at most 18% of the incident work into the chip.
            // Give the brick time to clear its socket before landing.
            auto& f=it->second;
            Vec out=pose.position-f.point;
            out.y=0;
            if(norm(out)<.01f)out={1,0,-1};
            float speed=std::min(103.f,sqrtf(360*f.energy/grams(p.b.type))/metre);
            pose.linear=out*(.29f*speed/norm(out))+Vec{0,.95f*speed,0};
        }
        auto id=spawn(std::move(g),&pose,pose.position);
        dynamics.bodies.at(id).bulk=pieces.size()>=64;
        ++stats.emitted;
    }
    Neighbours cache(volume);
    for(auto& p:pieces){
        auto near=cache.around(p.b);
        for(auto& q:near)evaluate(q,cache);
    }
}
namespace {
Obstacle boundsOf(const Rigid& r,const Brick& b) {
    auto q=r.pose.q;
    Vec c=r.transform(centre(b)),s=halfSize(b);
    Vec halfBox=absolute(rotate(q,{s.x,0,0}))+absolute(rotate(q,{0,s.y,0}))+absolute(rotate(q,{0,0,s.z}));
    return {c-halfBox,c+halfBox};
}
}
const std::vector<Simulation::Bound>& Simulation::queryBounds() const {
    if(bounds.empty()){
        bounds.reserve(fragments.size());
        for(auto& [id,g]:fragments){
            auto& r=dynamics.bodies.at(id);
            bounds.push_back({r.pose.position,norm(r.extent),id});
        }
    }
    return bounds;
}
void Simulation::nearby(Vec eye,float feet,std::vector<Obstacle>& out) const {
    out.clear();
    for(auto [position,radius,id]:queryBounds()) {
        auto delta=position-eye;
        if(dot(delta,delta)>(radius+13)*(radius+13))continue;
        auto& r=dynamics.bodies.at(id);
        auto& g=fragments.at(id);
        // A fast fragment hitting the camera must not eject the player.
        if(norm(r.pose.linear)>1.f || norm(r.pose.angular)>.5f)continue;
        for(auto& p:g.nodes) {
            auto a=boundsOf(r,p.b);
            if(a.hi.x<eye.x-3 || a.lo.x>eye.x+3 || a.hi.z<eye.z-3 || a.lo.z>eye.z+3)continue;
            // The character does not take solver impulses. A piece can settle
            // inside it. Let the player walk out instead of snapping under it.
            float dx=eye.x-std::clamp(eye.x,a.lo.x,a.hi.x);
            float dz=eye.z-std::clamp(eye.z,a.lo.z,a.hi.z);
            if(a.hi.y>feet+.001f && a.lo.y<feet+actorHeight &&
               dx*dx+dz*dz<actorRadius*actorRadius)continue;
            out.push_back(a);
        }
    }
}
bool Simulation::obstructed(const Brick& b,float lift) const {
    auto a=box(b);
    auto c=centre(b);
    float limitRadius=norm(halfSize(b))+lift+.1f;
    for(auto [position,radius,id]:queryBounds()) {
        auto delta=position-c;
        if(dot(delta,delta)>(radius+limitRadius)*(radius+limitRadius))continue;
        auto& r=dynamics.bodies.at(id);
        auto& g=fragments.at(id);
        for(auto& p:g.nodes) {
            auto d=boundsOf(r,p.b);
            if(d.lo.y<a.Y*plate+lift-.01f && d.hi.y>a.y*plate+.01f &&
               d.lo.x<a.X-.01f && d.hi.x>a.x+.01f && d.lo.z<a.Z-.01f && d.hi.z>a.z+.01f)return true;
        }
    }
    return false;
}
void Simulation::inspect(Preview& preview,Vec eye,bool covered) const {
    // Reject spheres outside the visible segment, then test exact profiles.
    float invLength2=1/std::max(.000001f,dot(preview.ray,preview.ray));
    for(auto [position,radius,id]:queryBounds()) {
        auto offset=position-eye;
        float t=std::clamp(dot(offset,preview.ray)*invLength2,0.f,preview.hit.distance);
        auto delta=offset-preview.ray*t;
        if(dot(delta,delta)>(radius+.25f)*(radius+.25f))continue;
        auto& r=dynamics.bodies.at(id);
        auto& g=fragments.at(id);
        auto inv=inverse(r.pose.q);
        auto o=r.rest+rotate(inv,eye-r.pose.position),d=rotate(inv,preview.ray);
        Hit hit{};hit.distance=preview.hit.distance;
        for(auto& p:g.nodes)intersectPiece(hit,p,o,d);
        if(!hit.found)continue;
        hit.point=r.transform(hit.point);
        hit.normal=rotate(r.pose.q,hit.normal);
        preview.hit=hit;preview.loose=id;preview.allowed=false;
    }
    if(preview.allowed && preview.hit.found && (preview.building || !covered))
        preview.allowed=!obstructed(preview.building?preview.candidate:preview.hit.piece.b,preview.building?0.f:1.f);
}
bool Simulation::detach(const Piece& p,Vec normal,bool covered){
    bool clear=dynamics.volume->exposed(p) && !obstructed(p.b,1.f);
    if(!clear && (!covered || !dynamics.volume->live(p)))return false;
    std::span<const Piece> one{&p,1};
    if(!dynamics.volume->erase(one))return false;
    release(one,normal,clear);return true;
}
bool Simulation::place(Brick b){
    auto& v=*dynamics.volume;
    if(b.type>=partCount || obstructed(b,0) || !v.place(b))return false;
    discardPressure();sever(b);
    std::vector<Piece> found;v.query(box(b),found);
    checked.clear();Neighbours cache(v);
    for(auto& p:found)evaluate(p,cache);
    return true;
}
size_t Simulation::sphere(Vec point,float radius,bool covered){
    if(!(radius>0 && radius<=12))return 0;
    auto& v=*dynamics.volume;
    std::vector<Piece> candidates,removed;
    v.query({int(floorf(point.x-radius)),int(floorf((point.y-radius)/plate)),int(floorf(point.z-radius)),
             int(ceilf(point.x+radius)),int(ceilf((point.y+radius)/plate)),int(ceilf(point.z+radius))},candidates);
    // By default snapshot one visible layer. Excavation explicitly includes
    // buried bricks but keeps the same transaction and body count cap.
    for(auto& p:candidates) {
        auto a=box(p.b);
        Vec nearest{std::clamp(point.x,float(a.x),float(a.X)),std::clamp(point.y,a.y*plate,a.Y*plate),
                    std::clamp(point.z,float(a.z),float(a.Z))};
        if(norm(nearest-point)>=radius || (!covered && (!v.exposed(p) || obstructed(p.b,1.f))))continue;
        removed.push_back(p);
        if(removed.size()==brushLimit)break;
    }
    if(v.erase(removed)!=removed.size())throw std::runtime_error("Brush count mismatch");
    release(removed,{},!covered);return removed.size();
}
void Simulation::Force::apply(Piece p,Vec where,Vec j,float speed){
    float size=norm(j);
    if(size<1e-10f)return;
    target=p;
    // Shift both impulses to their common application point. A pair
    // of opposite impulses can have zero resultant but non-zero torque.
    Vec c=point+(where-point)*(size/(weight+size));
    torque=torque+cross(point-c,impulse)+cross(where-c,j);
    point=c;
    impulse=impulse+j;
    weight+=size;
    energy+=.5f*size*speed;
    fast|=speed>=impactSpeed;
}
void Simulation::impact(int id,const Force& force){
    auto& g=fragments.at(id);
    if(g.nodes.size()<2 || (force.fast && force.energy<.0011f))return;
    auto& r=dynamics.bodies.at(id);
    Q inv=inverse(r.pose.q);
    Vec local=r.rest+rotate(inv,force.point-r.pose.position);
    Vec f=rotate(inv,force.impulse)*(1/(force.fast?strikeTime:slowTime));
    int struck=g.nearest(local);
    std::vector<Wrench> loads(g.nodes.size());
    Vec torque=rotate(inv,force.torque)*(1/(force.fast?strikeTime:slowTime));
    loads[struck]=Wrench{f,torque}.at(local,centre(g.nodes[struck].b));
    g.subtractMotion(r,loads);
    ++stats.freeSolves;
    auto fail=g.solve(std::move(loads),struck,force.fast?force.energy:INFINITY);
    if(fail.index<0)return;
    if(force.fast)++stats.impactBreaks;else ++stats.pressureBreaks;
    split(id,fail.index);
}
void Simulation::spin(int id){
    auto& r=dynamics.bodies.at(id);
    auto& g=fragments.at(id);
    if(g.nodes.size()<2)return;
    Vec omega=rotate(inverse(r.pose.q),r.pose.angular);
    float speed2=dot(omega,omega);
    Vec change=omega-r.lastSpin;
    if(speed2<225 || dot(change,change)<.0225f*speed2)return;
    r.lastSpin=omega;
    ++stats.spinChecks;
    std::vector<Wrench> loads(g.nodes.size());
    float work=0;
    for(size_t i=0;i<loads.size();i++){
        auto& b=g.nodes[i].b;
        Vec d=centre(b)-r.rest;
        Vec velocity=cross(omega,d)*metre;
        float kg=grams(b.type)*.001f;
        loads[i].f=cross(velocity,omega)*kg;
        work+=.5f*kg*dot(velocity,velocity);
    }
    if(work<.0011f)return;
    g.subtractMotion(r,loads);
    ++stats.freeSolves;
    auto fail=g.solve(std::move(loads),g.nearest(r.rest),work);
    if(fail.index<0)return;
    ++stats.spinBreaks;
    split(id,fail.index);
}
void Simulation::split(int id,int edge){
    auto& g=fragments.at(id);
    auto& r=dynamics.bodies.at(id);
    g.edges[edge].broken=true;
    auto islands=g.loose(false);
    if(islands.size()<2)return;
    if(id==held)drop();
    if(id==highlight)focus(-1);
    auto pose=r.pose;auto rest=r.rest;
    dynamics.remove(id);fragments.erase(id);freePressure.erase(id);
    for(auto& island:islands)spawn(std::move(island),&pose,rest);
}
void Simulation::drain(){
    movingLoads.clear();fixedLoads.clear();surfaceLoads.clear();
    stats.collisionPoints+=dynamics.hits.size();
    for(auto& h:dynamics.hits){
        if(fragments.at(h.a).nodes.size()>1)movingLoads[h.a].apply({},h.point,h.impulse,h.speed);
        if(h.b>=0){
            if(fragments.at(h.b).nodes.size()>1)movingLoads[h.b].apply({},h.point,h.impulse*(-1),h.speed);
        }else if(structure(h.target)){
            fixedLoads[key(h.target.b)].apply(h.target,h.point,h.impulse*(-1),h.speed);
        }else if(h.target.source==Source::Shell && h.speed>=impactSpeed &&
                 h.impulse.y>0 && h.a!=held && dynamics.bodies.at(h.a).mass>=1.2f){
            surfaceLoads[key(h.target.b)].apply(h.target,h.point,h.impulse*(-1),h.speed);
        }
    }
    auto now=dynamics.steps;
    bool last=dynamics.awake.empty();
    // A hit bypasses averaging. Resting contact is integrated for 10 steps,
    // re-solved only on a significant change of force or application point.
    auto sample=[&](auto& map,auto k,Force& f){
        if(f.fast){
            map.erase(k);++stats.impacts;return true;
        }
        auto& p=map[k];
        if(p.last+1!=now)p=Pressure{};
        p.last=now;
        p.total.apply(f.target,f.point,f.impulse,0);
        p.total.torque=p.total.torque+f.torque;
        if(++p.samples<window && !last)return false;
        f=p.total;f.impulse=f.impulse*(float(window)/p.samples);
        f.torque=f.torque*(float(window)/p.samples);
        p.total=Force{};p.samples=0;
        if(norm(p.prior-f.impulse)<std::max(.00008f,.12f*norm(p.prior))
            && norm(p.point-f.point)<.35f)return false;
        if(norm(f.impulse)<.00008f)return false;
        ++stats.pressureChecks;
        p.prior=f.impulse;p.point=f.point;
        return true;
    };
    for(auto& [id,f]:movingLoads)if(sample(freePressure,id,f))impact(id,f);
    checked.clear();
    Neighbours cache(*dynamics.volume);
    for(auto it=fixedLoads.begin();it!=fixedLoads.end();){
        if(sample(supportPressure,it->first,it->second))++it;
        else it=fixedLoads.erase(it);
    }
    for(auto& [k,f]:fixedLoads)evaluate(f.target,cache,&f);
    if(!surfaceLoads.empty())chip();
    if((now%window)==0){
        // Snapshot because splitting mutates the active list.
        auto ids=dynamics.awake;
        for(int id:ids)if(id!=dynamics.player && !movingLoads.contains(id))spin(id);
    }
    if(last || (now%32)==0){
        auto stale=[&](auto& it){return last || it.second.last+1<now;};
        std::erase_if(freePressure,stale);std::erase_if(supportPressure,stale);
    }
}
void Simulation::chip(){
    // One hop into the local stud graph. Only the directly struck, exposed
    // surface can spall. A compressive landing is not a tensile bond load:
    // approximate the work of prying the cap off its lower contact patches.
    auto& volume=*dynamics.volume;
    std::vector<Piece> chips;
    // At most eight local adjacency queries, even if a large assembly
    // touches hundreds of separate ground plates in the same tick.
    std::array<const Force*,8> strongest{};
    size_t count=0;
    for(auto& [k,f]:surfaceLoads){
        if(f.energy<.0012f || (count==strongest.size() && strongest.back()->energy>=f.energy))continue;
        count=std::min(count+1,strongest.size());
        size_t i=count-1;
        while(i && strongest[i-1]->energy<f.energy){strongest[i]=strongest[i-1];--i;}
        strongest[i]=&f;
    }
    for(size_t i=0;i<count;++i){
        auto& f=*strongest[i];
        ++stats.surfaceChecks;
        auto& p=f.target;
        if(!volume.exposed(p))continue;
        float studs=0;
        for(auto& joint:volume.contacts(p))if(joint.level==p.b.bottom())
            studs+=joint.width*joint.length;
        auto d=absolute(f.point-centre(p.b));
        float leverage=std::min(1.f,2*std::max(d.x/p.b.width(),d.z/p.b.length()));
        // Distant studs see less opening in an eccentric hit. Require work
        // both to release the clutch and to lift the separated brick.
        float work=.0012f+.00018f*grams(p.b.type)+.00065f*studs*(1-.65f*leverage);
        if(f.energy<work)continue;
        chips.push_back(p);
        if(chips.size()==4)break;
    }
    if(!chips.empty()){
        if(volume.erase(chips)!=chips.size())throw std::runtime_error("Stale terrain contact");
        stats.surfaceBreaks+=chips.size();
        release(chips,{});
    }
    surfaceLoads.clear();
}
void Simulation::movePlayer(Motion m){
    auto& w=*m.walker;
    Vec c{m.eye->x,w.feet+actorHeight*.5f,m.eye->z};
    if(onLoose)w.grace=.095f;
    w.advance(*dynamics.volume,*m.eye,tick,m.wish.x,m.wish.z,false);
    // Steps and ramps come from the exact profile. On a loose support the
    // cylinder bears its full weight. In the air retain Walker jump gravity.
    if(w.grounded)c.y=w.feet+actorHeight*.5f;
    Vec v=w.velocity;
    if(!onLoose || w.grounded || v.y>0)v.y+=gravity/metre*tick;
    dynamics.motor(c,v);
}
void Simulation::resolvePlayer(Motion m){
    auto& w=*m.walker;
    auto& p=dynamics.bodies.at(dynamics.player).pose;
    Vec next{p.position.x,m.eye->y,p.position.z};
    float feet=p.position.y-actorHeight*.5f;
    onLoose=!w.grounded && w.velocity.y<=0 && p.linear.y>w.velocity.y+.04f;
    // Never let a recovery impulse from an overlapping fragment snap the
    // player through a static wall or ceiling.
    if(!w.fits(next,feet)){onLoose=false;return;}
    next.y+=feet-w.feet;
    *m.eye=next;w.feet=feet;
    w.velocity.x=std::clamp(p.linear.x,-18.f,18.f);
    w.velocity.z=std::clamp(p.linear.z,-18.f,18.f);
    if(onLoose){w.grounded=true;w.velocity.y=0;}
    else if(!w.grounded)w.velocity.y=std::clamp(p.linear.y,-52.f,16.f);
}
void Simulation::focus(int id){
    if(highlight!=id){highlight=id;redraw=true;}
}
bool Simulation::pickUp(const Preview& p){
    if(!p.hit.found || !fragments.contains(p.loose) || p.hit.distance>16)return false;
    held=p.loose;redraw=true;
    const auto& body=dynamics.bodies.at(held);
    grip=rotate(inverse(body.pose.q),p.hit.point-body.pose.position);
    reach=std::clamp(p.hit.distance,3.f,8.f);
    goal=p.hit.point;
    return true;
}
bool Simulation::liftAssembly(const Preview& p,bool covered){
    auto& v=*dynamics.volume;
    const auto& seed=p.hit.piece;
    if(held>=0 || p.loose>=0 || !p.hit.found || p.hit.distance>16 || !structure(seed) || !v.live(seed))return false;
    Neighbours cache(v);
    std::unordered_map<uint64_t,int> ids;
    Graph g;
    checked.clear();
    if(!component(seed,cache,g,ids,nullptr))return false;
    if(!covered){
        // Ignore the assembly's own members above a stud. Check the first
        // plate of lift against unrelated bricks, including smooth tiles.
        std::vector<Piece> overhead;
        for(auto& node:g.nodes){
            auto a=box(node.b);
            v.query({a.x,a.Y,a.z,a.X,a.Y+1,a.Z},overhead);
            for(auto& q:overhead)if(!ids.contains(key(q.b)))return false;
            if(obstructed(node.b,plate))return false;
        }
    }
    if(v.erase(g.nodes)!=g.nodes.size())throw std::runtime_error("Stale assembly");
    discardPressure();
    for(auto& q:g.nodes)sever(q.b);
    stats.emitted+=g.nodes.size();++stats.groups;
    Preview carried=p;
    carried.loose=spawn(std::move(g));
    return pickUp(carried);
}
void Simulation::drop(){
    if(held>=0){held=-1;redraw=true;}
}
void Simulation::aim(Vec eye,Vec ray,float wheel){
    if(held<0)return;
    reach=std::clamp(reach+wheel,2.4f,16.f);
    auto wall=dynamics.volume->cast(eye,ray,reach);
    goal=eye+ray*(wall.found?std::max(.1f,wall.distance-.08f):reach);
}
void Simulation::pull(){
    const auto& p=dynamics.bodies.at(held).pose;
    Vec error=goal-(p.position+rotate(p.q,grip));
    if(norm(error)>12){drop();return;}
    // Damped, speed-limited servo on the selected point. Never assign a
    // pose or turn off CCD. Cancel gravity for just this body for one tick.
    Vec target=error*std::min(19.f,52.f/std::max(.01f,norm(error)));
    Vec dv=(target-p.linear)*.31f;
    dynamics.drive(held,p.linear+dv*std::min(1.f,7.f/std::max(.01f,norm(dv)))+
                   Vec{0,gravity/metre*tick,0},p.angular*.93f);
}
void Simulation::advance(double dt,double budgetMs,Motion motion){
    // An isolated walker can take the regular terrain path, even if a large
    // pile is asleep on another page. The margin includes one sprint frame.
    bool close=false;
    if(motion.walker){
        for(auto [position,radius,id]:queryBounds()){
            Vec d=position-*motion.eye;
            if(dot(d,d)<(radius+9)*(radius+9)){close=true;break;}
        }
        auto& w=*motion.walker;
        if(close && !onLoose && held<0 && w.grounded && w.buffer<=0 && norm(w.velocity)<.001f &&
           norm(motion.wish)==0 && dynamics.awake.size()==size_t(dynamics.player>=0))close=false;
    }
    if(!close){
        dynamics.leave();onLoose=false;
        if(motion.walker)motion.walker->advance(*dynamics.volume,*motion.eye,float(dt),
            motion.wish.x,motion.wish.z,false);
    }
    if(!close && held<0 && dynamics.awake.empty()){remainder=0;return;}
    // Never discard pending simulation time. Cap work per call, not the accumulator.
    // As debt grows, allow up to 1.2 ms extra to recover in dense contacts.
    if(budgetMs>0)budgetMs+=std::min(1.2,.2*std::floor(remainder/tick));
    remainder+=dt;
    if(remainder<tick)return;
    using Clock=std::chrono::steady_clock;
    auto start=budgetMs>0?Clock::now():Clock::time_point{};
    auto last=start;
    for(int substep=0;substep<16 && remainder>=tick;++substep){
        if(close)movePlayer(motion);
        if(held>=0)pull();
        auto moving=[&](){return dynamics.awake.size()>size_t(dynamics.player>=0);};
        bool moved=moving();
        if(!dynamics.step())break;
        if(close)resolvePlayer(motion);
        remainder-=tick;
        if(moved || moving()){bounds.clear();redraw=true;}
        if(dynamics.needsImpulses() || !freePressure.empty() || !supportPressure.empty())drain();
        // Entasis step, contact impulses, load checks and fractures are indivisible.
        if(dynamics.awake.empty() && held<0 && !close){remainder=0;break;}
        if(budgetMs>0 && remainder>=tick){
            auto now=Clock::now();
            auto spent=std::chrono::duration<double,std::milli>(now-start).count();
            auto cost=std::chrono::duration<double,std::milli>(now-last).count();
            // Round the soft wall-time limit to the nearest whole tick.
            if(spent+.5*cost>=budgetMs)break;
            last=now;
        }
    }
}
void Simulation::draw(Scene& scene,bool studs){
    if(!redraw && hadStuds==studs)return;
    hadStuds=studs;
    ++scene.motionRevision;
    for(auto& bucket:scene.moving)bucket.clear();
    for(auto& [id,g]:fragments){
        auto& body=dynamics.bodies.at(id);
        Q q=body.pose.q;
        auto emit=[&](int batch,Instance i){
            i.flags=id==held?3.f:id==highlight?2.f:1.f;
            i.position=body.transform(i.position);
            scene.moving[batch].push_back({i,{q.x,q.y,q.z,q.w}});
        };
        for(auto& p:g.nodes){
            auto& b=p.b;
            profileInstances(b,1,[&](Instance i){
                if(parts[b.type].profile<=Tile){i.width-=.025f;i.length-=.025f;}
                emit(cylinder(parts[b.type].profile)?Barrel:Box,i);
            });
            if(studs)for(int z=b.z;z<b.z+b.length();z++)for(int x=b.x;x<b.x+b.width();x++)
                if(studAt(b,x,z))emit(Peg,{{x+.5f,b.top*plate,z+.5f},b.rgba,1,1,1,1});
        }
    }
    redraw=false;
}
bool demoTree(const World& world,Volume& v,Camera& cam,Piece& crown){
    // The test cuts one of the two independent supports under this tree.
    // Resolve the crown relative to its plot instead of a fixed height.
    constexpr int originalPlot=5322;
    auto col=originalPlot%treeCells-world.origin.x/treeCell;
    auto row=originalPlot/treeCells-world.origin.z/treeCell;
    if(col<0 || row<0 || col>=treeCells || row>=treeCells) return false;
    int plot=int(row*treeCells+col);
    const auto& site=world.construction.sites[plot];
    if(site.threshold>65) return false;
    const auto& m=world.construction.models[site.model];
    std::vector<Piece> tree;
    v.query({site.x+m.x0,site.base,site.z+m.z0,site.x+m.x1,site.base+m.height,site.z+m.z1},tree);
    std::erase_if(tree,[plot](const Piece& p){return p.source!=Source::Tree || p.owner!=plot;});
    std::sort(tree.begin(),tree.end(),[](auto& a,auto& b){
        if(a.b.top!=b.b.top)return a.b.top>b.b.top;
        return a.index<b.index;
    });
    for(auto& p:tree) {
        if(!v.exposed(p))continue;
        for(int k=0;k<12;++k) {
            Camera c{{},k*.52359878f,-.65f};
            c.eye=centre(p.b)-c.forward()*12;
            auto hit=v.cast(c.eye,c.forward(),14);
            if(!hit.found || hit.piece.source!=Source::Tree || hit.piece.owner!=p.owner ||
               hit.piece.index!=p.index)continue;
            cam=c;crown=p;return true;
        }
    }
    return false;
}
bool findTree(const World& world,Volume& v,Camera& cam,int density){
    // Aim at the actual trunk using a verified sightline, including user edits.
    float best=INFINITY;Camera next{};
    for(int id=0;id<int(world.construction.sites.size());id++){
        auto& s=world.construction.sites[id];
        if(s.threshold>density || world.construction.models[s.model].height<=24)continue;
        auto b=world.construction.models[s.model].parts.bricks.front();
        Vec target=centre(b)+Vec{float(s.x),s.base*plate,float(s.z)};
        auto d=norm(target-cam.eye);
        if(d>best || std::max(fabsf(target.x),fabsf(target.z))>220)continue;
        for(int k=0;k<8;k++){
            float yaw=k*.7853981634f;
            Camera c{{},yaw,-.25f};
            c.eye=target-c.forward()*17;
            auto hit=v.cast(c.eye,c.forward(),18);
            if(!hit.found || hit.piece.source!=Source::Tree || hit.piece.owner!=id || hit.piece.index)continue;
            best=d;next=c;break;
        }
    }
    if(!std::isfinite(best))return false;
    cam=next;return true;
}
}

