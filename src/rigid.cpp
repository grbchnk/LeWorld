#include "loads.hpp"
#include <stdexcept>
#include <string>

namespace lw::physical {
namespace {
entasis_vector3_t ev(Vec v){return {v.x,v.y,v.z};}
Vec vec(entasis_vector3_t v){return {v.x,v.y,v.z};}
void check(entasis_status_t code,const char* op){
    if(code!=ENTASIS_STATUS_OK)
        throw std::runtime_error(std::string("Entasis ")+op+" status "+std::to_string(int(code)));
}
#define LW_EP(op,...) check(entasis_##op(__VA_ARGS__,nullptr),#op)
constexpr Q identity{0,0,0,1};
// A wedge is a flat landing plus three strips. Child masses follow volume.
template<class Emit> void solids(const Brick& b,Emit emit){
    auto kind=parts[b.type].profile;
    Vec c=centre(b),s=halfSize(b)*2;
    if(!incline(kind)){emit(c,s,1.f);return;}
    bool z=b.rotated&1;
    float w=z?s.z:s.x,land=kind==Wedge || kind==Ridge?0.f:.9875f,ramp=w-land,sign=b.rotated<2?1.f:-1.f;
    float fall=dropFor(kind),area=land*s.y+ramp*(s.y-.5f*fall);
    auto strip=[&](float start,float width,float height){
        Vec p=c,d=s;
        (z?p.z:p.x)+=sign*(start+.5f*(width-w));
        (z?d.z:d.x)=width;
        p.y+=(kind==Inverted?1:-1)*.5f*(s.y-height);
        d.y=height;
        emit(p,d,width*height/area);
    };
    if(land>0) strip(0,land,s.y);
    int count=kind==Ridge?6:3;
    for(int i=0;i<count;++i) {
        float t=(i+.5f)/count;
        if(kind==Ridge) t=fabsf(2*t-1);
        strip(land+ramp*i/count,ramp/count,s.y-fall*t);
    }
}
}
Dynamics::Dynamics():constraints(16) {
    if(entasis_abi_version()!=ENTASIS_ABI_VERSION)throw std::runtime_error("Entasis ABI mismatch");
    auto d=entasis_world_description_default();
    d.gravity={0,-gravity/metre,0};
    d.damping={0,.18f};
    d.solve.velocity_iterations=8;
    d.solve.substeps=1;
    d.threading.worker_count=1;
    d.use_narrow_policy=1;
    d.narrow_policy=entasis_narrow_policy_default(entasis_contact_material(.56f,16.f,entasis_spring_settings(65,1)));
    LW_EP(world_init,&world,&d);
}
Dynamics::~Dynamics(){
    entasis_world_destroy(&world,nullptr);
}
entasis_shape_handle_t Dynamics::shape(Vec size,bool round){
    auto k=key(int(roundf(size.x*2000)),int(roundf(size.y*2000)),int(roundf(size.z*2000)));
    if(round) k|=1ull<<63;
    auto [it,inserted]=boxes.try_emplace(k);
    if(inserted && round) {
        auto s=entasis_cylinder(size.x*.5f,size.y);
        LW_EP(shape_add,&world,ENTASIS_SHAPE_TYPE_CYLINDER,&s,&it->second);
    } else if(inserted){
        auto s=entasis_box(size.x,size.y,size.z);
        LW_EP(shape_add,&world,ENTASIS_SHAPE_TYPE_BOX,&s,&it->second);
    }
    return it->second;
}
int Dynamics::add(std::span<const Piece> pieces,const Pose* parent,Vec parentRest){
    if(pieces.empty())throw std::logic_error("empty fragment");
    Rigid r;
    entasis_body_inertia_t inertia{};
    std::vector<entasis_compound_child_t> children;
    std::vector<float> masses;
    Vec base=centre(pieces.front().b);
    for(auto& p:pieces){
        float m=grams(p.b.type);r.mass+=m;
        solids(p.b,[&](Vec c,Vec s,float weight){
            children.push_back(entasis_compound_child(shape(s,lw::cylinder(parts[p.b.type].profile)),entasis_pose(ev(c-base),identity)));
            masses.push_back(m*weight);
        });
    }
    if(children.size()==1){
        Vec size=halfSize(pieces.front().b)*2;
        r.shape=children.front().shape;r.rest=base;
        if(lw::cylinder(parts[pieces.front().b.type].profile)) {
            auto s=entasis_cylinder(size.x*.5f,size.y);
            check(entasis_shape_inertia(ENTASIS_SHAPE_TYPE_CYLINDER,&s,r.mass,&inertia),"cylinder inertia");
        } else {
            auto s=entasis_box(size.x,size.y,size.z);
            check(entasis_shape_inertia(ENTASIS_SHAPE_TYPE_BOX,&s,r.mass,&inertia),"inertia");
        }
    }else{
        auto builder=entasis_compound_builder(children.data(),masses.data(),children.size());
        entasis_compound_build_result_t out{};
        if(children.size()>16){LW_EP(big_compound_build_dynamic,&world,builder,1,&out);}
        else {LW_EP(compound_build_dynamic,&world,builder,1,&out);}
        r.shape=out.shape;r.unique=true;
        r.rest=base+vec(out.center);inertia=out.inertia;
    }
    for(auto& p:pieces){
        Vec e=absolute(centre(p.b)-r.rest)+halfSize(p.b);
        r.extent={std::max(e.x,r.extent.x),std::max(e.y,r.extent.y),std::max(e.z,r.extent.z)};
    }
    // A rotating crown may project a very large empty box below ground.
    // Keep an envelope for each occupied local bin of the rigid body.
#if !defined(LW_WIDE_SWEEP)
    if(pieces.size()>1){
        std::unordered_map<uint64_t,BoxI> bins;
        for(auto& child:pieces){
            auto a=box(child.b);
            auto [it,newBin]=bins.emplace(key(a.x>>2,a.y>>3,a.z>>2),a);
            if(!newBin){
                auto& b=it->second;
                b={std::min(b.x,a.x),std::min(b.y,a.y),std::min(b.z,a.z),
                   std::max(b.X,a.X),std::max(b.Y,a.Y),std::max(b.Z,a.Z)};
            }
        }
        for(auto& [id,b]:bins){
            Vec lo{float(b.x),b.y*plate,float(b.z)},hi{float(b.X),b.Y*plate,float(b.Z)};
            r.envelopes.push_back({(lo+hi)*.5f-r.rest,(hi-lo)*.5f});
        }
    }else
#endif
        r.envelopes.push_back({{},r.extent});
    r.inverseTensor=inertia.inverse_inertia_tensor;
    r.pose.position=r.rest;
    if(parent){
        r.pose=*parent;
        auto delta=rotate(r.pose.q,r.rest-parentRest);
        r.pose.position=r.pose.position+delta;
        r.pose.linear=r.pose.linear+cross(r.pose.angular,delta);
    }
    auto& p=r.pose;
    auto d=entasis_body_dynamic(r.shape,inertia,entasis_pose(ev(p.position),p.q),
        entasis_velocity(ev(p.linear),ev(p.angular)),entasis_body_activity(1.6f,30));
    d.collidable=entasis_collidable(r.shape,entasis_ccd_continuous(.00001f,.00001f),.006f,.13f);
    entasis_body_handle_t h{};
    LW_EP(body_add,&world,&d,&h);
    r.assembly=pieces.size()>1;
    assemblies+=r.assembly;
    bodies.emplace(h.value,std::move(r));
    awake.push_back(h.value);
    return h.value;
}
void Dynamics::drive(int id,Vec linear,Vec angular){
    entasis_body_handle_t h{id};
    if(std::find(awake.begin(),awake.end(),id)==awake.end()){
        LW_EP(body_awaken,&world,h);
        active(false);
    }
    auto v=entasis_velocity(ev(linear),ev(angular));
    LW_EP(body_set_velocity,&world,h,&v);
    auto& p=bodies.at(id).pose;
    p.linear=linear;p.angular=angular;
}
void Dynamics::motor(Vec center,Vec velocity){
    if(!hasCylinder){
        auto s=entasis_cylinder(actorRadius-.015f,actorHeight);
        LW_EP(shape_add,&world,ENTASIS_SHAPE_TYPE_CYLINDER,&s,&cylinder);
        hasCylinder=true;
    }
    auto pose=entasis_pose(ev(center),identity);
    if(player<0){
        entasis_body_inertia_t inertia{};
        inertia.inverse_mass=1/playerGrams;
        auto d=entasis_body_dynamic(cylinder,inertia,pose,{},entasis_body_activity(-1,32));
        d.collidable=entasis_collidable(cylinder,entasis_ccd_continuous(.0001f,.0001f),.006f,.13f);
        entasis_body_handle_t h{};
        LW_EP(body_add,&world,&d,&h);
        player=h.value;
        Rigid r;r.mass=playerGrams;r.shape=cylinder;
        r.extent={actorRadius,actorHeight*.5f,actorRadius};
        r.envelopes.push_back({{},r.extent});
        bodies.emplace(player,std::move(r));
        awake.push_back(player);
    }else if(norm(center-bodies.at(player).pose.position)>.0001f){
        LW_EP(body_set_pose,&world,entasis_body_handle_t{player},&pose);
    }
    bodies.at(player).pose.position=center;
    drive(player,velocity,{});
}
void Dynamics::leave(){
    if(player>=0){remove(player);player=-1;}
}
void Dynamics::nudge(int id,Vec direction) {
    // Wake a loose part and move it aside without deleting or reattaching it.
    float scale=38.f/std::max(.01f,std::hypot(direction.x,direction.z));
    Vec speed{direction.x*scale,42,direction.z*scale};
    drive(id,speed,{1.2f,2.f,-1.f});
}
void Dynamics::remove(int id){
    auto& r=bodies.at(id);
    LW_EP(body_remove,&world,entasis_body_handle_t{id});
    if(r.unique){LW_EP(shape_remove,&world,r.shape);}
    assemblies-=r.assembly;
    bodies.erase(id);std::erase(awake,id);
}
void Dynamics::addFixed(const Piece& p){
    if(fixedIDs.contains(key(p.b)))return;
    int first=-1;
    solids(p.b,[&](Vec c,Vec s,float){
        auto d=entasis_static_body(shape(s,lw::cylinder(parts[p.b.type].profile)),entasis_pose(ev(c),identity),entasis_ccd_discrete());
        entasis_static_handle_t h{};
        LW_EP(static_add,&world,&d,ENTASIS_AWAKENING_OVERLAPS,&h);
        fixed.emplace(h.value,p);
        structures+=structure(p);
        if(first<0)first=h.value;
    });
    fixedIDs[key(p.b)]=first;
}
void Dynamics::active(bool refresh){
    entasis_active_body_view_t view{};
    LW_EP(active_body_view,&world,&view);
    awake.clear();
    for(uint64_t i=0;i<view.count;i++){
        int id=view.handles[i].value;
        awake.push_back(id);
        if(refresh){
            auto& m=view.dynamics[i].motion;
            bodies.at(id).pose={vec(m.pose.position),vec(m.velocity.linear),vec(m.velocity.angular),m.pose.orientation};
        }
    }
}
void Dynamics::clearFixed(){
    for(auto& [id,p]:fixed){
        LW_EP(static_remove,&world,entasis_static_handle_t{id},ENTASIS_AWAKENING_OVERLAPS);
    }
    structures=0;
    fixed.clear();fixedIDs.clear();loaded[0].clear();loaded[1].clear();active(false);
}
void Dynamics::changed(const Brick& b){
    auto k=key(b);
    if(auto it=fixedIDs.find(k);it!=fixedIDs.end()){
        auto erase=[&](int id){
            LW_EP(static_remove,&world,entasis_static_handle_t{id},ENTASIS_AWAKENING_OVERLAPS);
            structures-=structure(fixed.at(id));
            fixed.erase(id);
        };
        erase(it->second);
        if(incline(parts[b.type].profile)){
            for(auto i=fixed.begin();i!=fixed.end();){
                auto cur=i++;
                if(key(cur->second.b)==k)erase(cur->first);
            }
        }
        fixedIDs.erase(it);
        active(false);
    }
    auto a=box(b);
    bool dirty=false;
    // Sparse and bulk coverage may coexist. Invalidate both on edits.
    for(int cellShift:{2,3})
    for(int x=a.x>>cellShift;x<=((a.X-1)>>cellShift);++x)
    for(int z=a.z>>cellShift;z<=((a.Z-1)>>cellShift);++z)
    for(int y=a.y>>(cellShift+1);y<=((a.Y-1)>>(cellShift+1));++y)
        dirty|=loaded[cellShift-2].erase(key(x,y,z))!=0;
    if(dirty && volume){
        volume->query(a,nearby);
        for(auto& p:nearby)addFixed(p);
        active(false);
    }
}
template<int cellShift> void Dynamics::cover(const Rigid& r){
    constexpr int cellWidth=1<<cellShift,cellLevels=2*cellWidth;
    auto& cellsSeen=loaded[cellShift-2];
    if(!volume)return;
    auto& p=r.pose;
    Vec xAxis=absolute(rotate(p.q,{1,0,0}));
    Vec yAxis=absolute(rotate(p.q,{0,1,0}));
    Vec zAxis=absolute(rotate(p.q,{0,0,1}));
    float rotational=norm(p.angular)*tick;
    Vec delta=p.linear*(.5f*tick);
    for(auto& bin:r.envelopes){
        Vec e=bin.half;
        float pad=.18f+rotational*(norm(e)+norm(bin.offset));
        Vec radii=xAxis*e.x+yAxis*e.y+zAxis*e.z+Vec{pad,pad,pad}+absolute(delta);
        Vec mid=p.position+rotate(p.q,bin.offset)+delta;
        Vec l=mid-radii,h=mid+radii;
        for(int x=int(floorf(l.x/cellWidth));x<=int(floorf(h.x/cellWidth));x++)
        for(int z=int(floorf(l.z/cellWidth));z<=int(floorf(h.z/cellWidth));z++)
        for(int y=int(floorf(l.y/(cellLevels*plate)));y<=int(floorf(h.y/(cellLevels*plate)));y++){
            auto k=key(x,y,z);
            if(!cellsSeen.insert(k).second)continue;
            BoxI a{x*cellWidth,y*cellLevels,z*cellWidth,
                   (x+1)*cellWidth,(y+1)*cellLevels,(z+1)*cellWidth};
            volume->query(a,nearby);++queries;
            for(auto& b:nearby)addFixed(b);
        }
    }
}
void Dynamics::contacts(){
    hits.clear();
    // The world contains only unilateral contact constraints. Read them
    // from active bodies; a sleeping pair must not replay old impulses.
    entasis_active_body_view_t view{};
    LW_EP(active_body_view,&world,&view);
    for(uint64_t row=0;row<view.count;row++){
        auto handle=view.handles[row];
        uint64_t n=0,required=0;
        for(;;){
            auto code=entasis_body_constraints(&world,handle,constraints.data(),constraints.size(),&n,&required,nullptr);
            if(code!=ENTASIS_STATUS_CAPACITY_MISSING){check(code,"body constraints");break;}
            constraints.resize(std::max<uint64_t>(required,2*constraints.size()));
        }
        for(size_t i=0;i<n;++i){
            entasis_solver_contact_data_t data{};
            LW_EP(solver_contact_data,&world,constraints[i],&data);
            if(data.body_handles[0].value!=handle.value)continue; // visit pair once
            Strike hit;
            hit.a=data.body_handles[0].value;
            if(data.body_count==2)hit.b=data.body_handles[1].value;
            else{
                entasis_static_handle_t h{};
                check(entasis_collidable_static_handle(data.pair_b,&h,nullptr),"static handle");
                hit.target=fixed.at(h.value);
            }
            if(hit.a==player || (player>=0 && hit.b==player))continue;
            auto& a=bodies.at(hit.a).pose;
            for(int j=0;j<data.contact_count;j++){
                auto& c=data.contacts[j];if(c.normal_impulse<=0)continue;
                Vec d=vec(c.offset_a),u=vec(c.normal);
                hit.point=a.position+d;
                Vec v=a.linear+cross(a.angular,d);
                if(hit.b>=0){
                    auto& b=bodies.at(hit.b).pose;
                    v=v-(b.linear+cross(b.angular,hit.point-b.position));
                }
                hit.speed=std::max(0.f,-dot(u,v)*metre);
                hit.impulse=u*(c.normal_impulse*impulseSI);
                hits.push_back(hit);
            }
        }
    }
}
bool Dynamics::step(){
    if(awake.empty()){hits.clear();return false;}
    hardLanding=false;
    for(int id:awake){
        auto& r=bodies.at(id);
        // Keep the singles fast path for settling piles. Include translational
        // and angular speed at the furthest possible point of a heavy brick.
        if(id!=player && r.mass>=1.2f && !hardLanding && !assemblies && !structures){
            float speed=(norm(r.pose.linear)+norm(r.pose.angular)*norm(r.extent))*metre;
            hardLanding=speed>=.65f && r.mass*speed*speed>=2.4f;
        }
#if defined(LW_WIDE_SWEEP)
        cover<3>(r);
#elif defined(LW_FINE_SWEEP)
        cover<2>(r);
#else
        if(r.bulk)cover<3>(r);
        else cover<2>(r);
#endif
    }
    LW_EP(world_step,&world,tick);
    ++steps;
    // Entasis still resolves every pair, including CCD. Only copy impulses
    // back for breakable targets or potentially damaging landings.
    if(needsImpulses())contacts();
    else hits.clear();
    active(true);
    return true;
}
}

