#include "physics.hpp"
#include <iostream>
#include <chrono>
#include <stdexcept>
#include <iomanip>
#include <numeric>
namespace lw::physical {
// A laboratory failure of a buried support is useful for load/impact
// regressions. Only tests can inject this failure, never an input binding.
struct LoadTest {
    static void platform(Simulation& s,Brick b){s.dynamics.addFixed({b});}
    static bool fracture(Simulation& s,const Piece& p,Vec normal={0,1,0}) {
        std::span<const Piece> one{&p,1};
        if(!s.dynamics.volume->erase(one))return false;
        s.release(one,normal);return true;
    }
};
namespace {
using Clock=std::chrono::steady_clock;
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
double us(Clock::time_point t){return std::chrono::duration<double,std::micro>(Clock::now()-t).count();}
struct Timings {
    std::vector<double> samples;
    void print(std::ostream& out,const char* name){
        auto n=samples.size();
        require(n>0,"empty benchmark");
        std::sort(samples.begin(),samples.end());
        out<<name<<" n="<<n<<" us avg="<<std::accumulate(samples.begin(),samples.end(),0.)/n
            <<" p50="<<samples[n/2]<<" p95="<<samples[(n*95-1)/100]<<" max="<<samples.back()<<"\n";
    }
};
Brick make(int x,int y,int z,int type,int turn=0){
    return {int16_t(x),int16_t(z),uint8_t(type),uint8_t(turn),int16_t(y),false,true,0xffd07426};
}
Piece get(Volume& v,int x,int y,int z){
    std::vector<Piece> p;v.query({x,y,z,x+1,y+1,z+1},p);
    require(p.size()==1,"missing block");return p[0];
}
int surface(Volume& v,int x,int z){
    auto h=v.cast({x+.5f,350,z+.5f},{0,-1,0},500);
    require(h.found,"no terrain");return h.piece.b.top;
}
Graph chain(int n){
    Graph g;
    for(int i=0;i<n;++i){
        auto a=make(0,i,0,22),b=make(0,i+1,0,22);
        g.nodes.push_back({b});g.join(i-1,i,a,b);
    }
    g.index();return g;
}
void solveChecks(std::ostream& log){
    require(fabsf(grams(11)-2.32f)<1e-5f && grams(22)==.2f,"catalogue");
    for(int i=0;i<partCount;i++)require(grams(i)>0,"no mass");
    // Cross-check each load-bearing rectangle against individual clutch
    // positions, in both directions. Includes inverted slopes and tiles.
    for(int id=0;id<partCount;++id) for(int turn=0;turn<4;++turn) {
        auto body=make(-3,6,2,id,turn);
        for(int z=body.z;z<body.z+body.length();++z) for(int x=body.x;x<body.x+body.width();++x) {
            Graph above,below;
            above.join(-1,0,body,make(x,7,z,firstPlate));
            below.join(-1,0,make(x,body.bottom(),z,firstPlate),body);
            require(!above.edges.empty()==studAt(body,x,z) && !below.edges.empty()==baseAt(body,x,z),
                    "profile graph mismatch");
        }
    }
    auto g=chain(1);
    auto e=g.edges.front();
    require(e.demand({{0,2.50f,0},{}})<=1 && e.demand({{0,2.51f,0},{}})>1,"pull threshold");
    require(e.demand({{0,-100,0},{}})==0 && e.demand({{5.01f,0,0},{}})>1,"shear/compression");
    require(e.demand({{0,0,0},{0,1.76f,0}})>1 && e.demand({{},{1.22f,0,0}})>1,"twist/peel");
    require(g.solve({Wrench{{0,10,0},{}}},-1,.001f).index<0,"energy gate");
    auto d=make(0,1,0,56);g.join(-1,0,d,make(0,2,0,22));
    require(g.edges.size()==1,"smooth tile bonded");
    Graph beam;
    auto b=make(31,6,0,8);beam.nodes.push_back({b});
    beam.join(-1,0,make(31,3,0,0),b);
    beam.join(-1,0,make(46,3,0,0),b);
    beam.index();
    require(beam.solve({Wrench{{0,-1,0},{}}}).index<0,"parallel supports");
    beam.edges[0].broken=true;
    require(beam.solve({Wrench{{0,-1,0},{}}}).index==1,"eccentric cut");
    Graph loop;
    loop.nodes={{make(0,3,0,1)},{make(0,6,0,0)},{make(1,6,0,0)},{make(0,9,0,1)}};
    for(auto [i,k]:{std::pair{0,1},{0,2},{1,3},{2,3}})loop.join(i,k,loop.nodes[i].b,loop.nodes[k].b);
    loop.index();loop.edges[0].broken=true;
    require(loop.loose(false).size()==1,"alternate path");
    loop.edges[1].broken=true;
    require(loop.loose(false).size()==2,"cycle split");
    log<<"PASS masses="<<partCount<<" clutch=2.50N compression shear bend twist energy tile parallel_supports cycle\n";
    for(int n:{64,512,2048,8192,24576}){
        auto h=chain(n);
        auto w=h.weight();
        Timings t;
        for(int i=0;i<110;++i){
            auto begin=Clock::now();
            auto f=h.solve(w);
            if(i>=10)t.samples.push_back(us(begin));
            require(f.index==-1,"centred compression");
        }
        log<<"nodes="<<n<<" ";t.print(log,"cached_chain");
    }
}
void bridge(const World& world,std::ostream& log){
    Volume v(world,0);Simulation sim;sim.bind(v,world.origin,0);
    int x=25,z=10,height=0;
    auto hasStud=[&](int i){return studAt(get(v,i,surface(v,i,z)-1,z).b,i,z);};
    while(z<80 && (!hasStud(x) || !hasStud(x+15)))++z;
    for(int i=0;i<16;++i)height=std::max(height,surface(v,x+i,z));
    height+=6;
    for(int i:{x,x+15}){
        int bottom=surface(v,i,z);
        for(int h=bottom;h<height;){
            int type=h+3<=height?0:22;h+=parts[type].levels;
            require(sim.place(make(i,h,z,type)),"column build");
        }
    }
    require(sim.place(make(x,height+3,z,8)),"bridge");
    for(int i=0;i<6;++i)require(sim.place(make(x+12,height+6+3*i,z,11)),"counterweight");
    require(sim.fragments.empty(),"bridge must remain static");
    auto support=get(v,x+15,height-1,z);
    auto t=Clock::now();
    require(!sim.detach(support,{0,0,-1}) && !sim.partTotal(),"bridge support accessible");
    require(LoadTest::fracture(sim,support,{0,0,-1}),"cut");
    double cut=us(t);
    require(sim.stats.weightBreaks && sim.fragments.size()>1,"lost support must break");
    bool tilted=false;
    for(auto& [id,r]:sim.dynamics.bodies)tilted|=r.mass>5 && norm(r.pose.angular)>.01f;
    require(tilted,"no tipping");
    log<<"PASS cross_page_bridge cut_us="<<cut<<" failed="<<sim.stats.weightBreaks
       <<" emitted="<<sim.partTotal()<<" bodies="<<sim.fragments.size()<<"\n";
}
void tiny(const World& world,std::ostream& log){
    Volume v(world,0);Simulation sim;sim.bind(v,world.origin,0);
    sim.dynamics.recordContacts=true;
    int y=surface(v,2,2);
    require(sim.place(make(2,y+1,2,22)),"tiny place");
    auto p=get(v,2,y,2);
    require(sim.detach(p),"detach");
    require(sim.partTotal()==1 && v.free(p.b),"detached object lost or duplicated");
    auto id=sim.fragments.begin()->first;
    auto& r=sim.dynamics.bodies.at(id);float start=r.pose.position.y;
    require(r.mass==.2f,"tiny mass");
    sim.advance(tick);
    float accel=(45-r.pose.linear.y)*metre/tick;
    require(fabsf(accel-gravity)<.001f,"earth g");
    float peak=0;
    for(int i=0;i<720;++i){
        peak=std::max(peak,r.pose.position.y-start);
        sim.advance(tick);
    }
    require(peak>.6f && peak<.9f,"pop");
    require(sim.stats.collisionPoints>0 && sim.dynamics.awake.empty(),"sleep");
    Scene scene;
    sim.draw(scene);auto motion=scene.motionRevision;
    auto steps=sim.dynamics.steps,solves=sim.stats.staticSolves;
    auto t=Clock::now();
    for(int i=0;i<100000;++i){sim.advance(1./60);sim.draw(scene);}
    double idle=us(t);
    require(sim.dynamics.steps==steps && sim.stats.staticSolves==solves && scene.motionRevision==motion,"idle work");
    require(scene.moving[0].size()==1 && scene.moving[1].size()==1,"draw sleeping");
    log<<"PASS tiny mass_g="<<r.mass<<" g="<<accel<<" peak_mm="<<peak*8<<" slept_by_step="<<steps
       <<" idle_100000_us="<<idle<<" idle_solves=0 idle_steps=0\n";
    auto ground=v.cast(r.pose.position,{0,-1,0},2);
    require(ground.found,"support disappeared");
    require(!sim.detach(ground.piece),"cut through sleeping part");
    std::vector<Obstacle> nearby;
    sim.nearby(r.pose.position+Vec{0,eyeHeight+1.f,0},r.pose.position.y+1.f,nearby);
    require(!nearby.empty(),"resting part collision missing");
    Preview look{};look.ray={0,-1,0};look.hit.distance=8;
    sim.inspect(look,r.pose.position+Vec{0,3,0});
    require(look.loose==id,"loose part pick");
    look={};look.ray={0,-1,0};look.hit.distance=8;
    sim.inspect(look,r.pose.position+Vec{3,3,0});
    require(look.loose<0,"missed loose part picked");
    require(LoadTest::fracture(sim,ground.piece),"wake trigger");
    bool woke=std::find(sim.dynamics.awake.begin(),sim.dynamics.awake.end(),id)!=sim.dynamics.awake.end();
    require(woke,"sleeping body not woken on support removal");
    log<<"PASS wake_after_support_cut\n";
}
void playerAndGrip(const World& world,std::ostream& log){
    Volume v(world,0);Simulation sim;sim.bind(v,world.origin,0);
    auto floor=make(-12,700,-6,21);
    require(v.place(floor),"motor floor");
    LoadTest::platform(sim,floor);
    Graph g;g.nodes={{make(0,703,0,0)}};g.index();
    int id=sim.spawn(std::move(g));
    for(int i=0;i<120;i++)sim.advance(tick);
    Walker w;Vec eye{-2,280+eyeHeight,.5f};
    require(w.enter(v,eye),"enter motor");
    for(int i=0;i<105;i++)sim.advance(tick,0,{&w,&eye,{7,0,0}});
    auto p=sim.dynamics.bodies.at(id).pose.position;
    log<<"motor eye="<<eye.x<<" feet="<<w.feet<<" pushed_to="<<p.x<<"\n";
    require(sim.dynamics.player>=0 && p.x>.95f && eye.x<p.x-.9f && !sim.stats.surfaceChecks,"cylinder push");
    sim.advance(tick);
    require(sim.dynamics.player<0,"flight body leaked");
    Preview aim;aim.ray={0,-1,0};aim.hit.distance=8;
    sim.inspect(aim,p+Vec{0,6,0});
    require(sim.pickUp(aim) && sim.carrying()==id,"grab loose brick");
    sim.aim({-2,285,1},{1,0,0},1);
    for(int i=0;i<150;i++)sim.advance(tick);
    auto raised=sim.dynamics.bodies.at(id).pose.position;
    require(raised.y>284 && raised.x>3.5f,"lift and carry");
    sim.drop();
    for(int i=0;i<120;i++)sim.advance(tick);
    auto settled=sim.dynamics.bodies.at(id).pose.position;
    require(sim.carrying()<0 && settled.y<281 && sim.partTotal()==1,"drop");
    eye={settled.x,281.21f+eyeHeight,settled.z};
    require(w.enter(v,eye),"stand on debris");
    for(int i=0;i<55;i++)sim.advance(tick,0,{&w,&eye,{}});
    log<<"debris support feet="<<w.feet<<" grounded="<<w.grounded<<"\n";
    require(w.feet>281 && w.grounded,"debris must support weight");
    w.buffer=.13f;
    for(int i=0;i<30;i++)sim.advance(tick,0,{&w,&eye,{}});
    require(w.feet>282,"jump off loose support");
    log<<"PASS player_push carry release weight jump\n";
}
void extraction(const World& world,std::ostream& log){
    Volume v(world,0);Simulation sim;sim.bind(v,world.origin,0);
    auto a=make(31,703,0,1),b=make(32,706,0,0);
    require(v.place(a) && v.place(b),"assembly fixture");
    auto bottom=get(v,31,702,0);
    require(!sim.detach(bottom),"protected cover");
    Preview aim;
    aim.hit={bottom,centre(a),{},5,true};
    require(sim.liftAssembly(aim,false),"assembly lift");
    int id=sim.carrying();
    require(id>=0 && sim.fragments.at(id).edges.size()==1 && sim.partTotal()==2 &&
            sim.fragments.size()==1 && v.free(a) && v.free(b),"assembly did not stay connected");
    sim.aim({30,285,1},{1,0,0});
    for(int i=0;i<120;++i)sim.advance(tick);
    auto& r=sim.dynamics.bodies.at(id);
    require(norm(r.transform(centre(a))-Vec{35,285,1})<.1f &&
            norm(r.transform(centre(b))-Vec{35.5f,286.2f,1})<.1f,"carry connected pair");
    sim.drop();
    aim.loose=id;
    aim.hit.point=r.transform(centre(a));
    require(sim.pickUp(aim) && sim.carrying()==id,"grab loose group");
    sim.drop();
    require(v.place(a) && v.place(b),"rebuild");
    bottom=get(v,31,702,0);
    require(sim.detach(bottom,{1,0,0},true) && v.free(a) && v.free(b) &&
            sim.partTotal()==4 && !sim.detach(bottom,{},true),"covered removal or stale hit");
    require(v.place(make(-4,700,1,0)) && v.place(make(-4,703,1,0)),"brush cover");
    require(sim.sphere({-3.5f,280,1.5f},.6f,true)==2,"covered brush");
    log<<"PASS connected lift carry regrab covered support removal stale hit volume brush\n";
    // A held object must not retarget a recycled handle during a rebase.
    require(sim.pickUp(aim),"grab before rebase");
    auto to=world.origin;to.x+=shiftSize;
    World other(world.seedValue(),to,&world);Volume dest(other,0);
    v.transfer(to)(dest);sim.bind(dest,to,0);
    require(sim.carrying()>=0 && sim.fragments.at(sim.carrying()).nodes.size()==2,"rebase dropped group");
    auto pos=sim.dynamics.bodies.at(sim.carrying()).pose.position;
    require(fabsf(pos.x+shiftSize-35.17f)<.2f,"wrong body on rebase");
    sim.advance(tick);
    require(sim.carrying()>=0,"rebase lost grip goal");
    log<<"PASS carry across origin shift\n";
}
void partialTree(const World& world,std::ostream& log){
    if(world.seedValue()!=742)return;
    Volume v(world,65);Simulation s;s.bind(v,world.origin,65);
    Camera c{};Piece crown;
    require(demoTree(world,v,c,crown) && v.exposed(crown),"demo crown obstructed");
    {
        World shifted(world.seedValue(),{shiftSize,-shiftSize},&world);
        Volume other(shifted,65);Camera sight{};Piece target;
        Simulation rebased;rebased.bind(other,shifted.origin,65);
        require(demoTree(shifted,other,sight,target) && target.index==crown.index &&
                target.b.x+shiftSize==crown.b.x && target.b.z-shiftSize==crown.b.z &&
                rebased.detach(target),"demo after shift");
    }
    const auto& site=world.construction.sites.at(crown.owner);
    auto& partsHere=world.construction.models.at(site.model).parts.bricks;
    auto& root=partsHere.front();
    int x=site.x+root.x,z=site.z+root.z;
    auto support=get(v,x,site.base-1,z);
    auto second=get(v,x+root.width()-1,site.base-1,z+root.length()-1);
    require(key(support.b)!=key(second.b) && root.width()*root.length()==2,"independent supports");
    if(support.b.z>second.b.z)std::swap(support,second);
    require(support.b.type==1 && support.b.top==site.base,"demo support");
    auto start=Clock::now();
    require(!s.detach(support) && !s.partTotal(),"covered tree support");
    require(LoadTest::fracture(s,support),"demo cut");
    double cut=us(start);
    require(s.stats.weightBreaks && s.partTotal()==partsHere.size()+1 && s.fragments.size()==2,"partial tree detachment");
    log<<"partial_tree supports=2 cut=1 weight_failures="<<s.stats.weightBreaks<<" cut_us="<<cut
       <<" crown_camera="<<c.eye.x<<","<<c.eye.y<<","<<c.eye.z<<"\n";
    float peak=0;
    for(int i=1;i<=720 && !s.dynamics.awake.empty();i++){
        s.advance(tick);
        auto largest=std::max_element(s.fragments.begin(),s.fragments.end(),
            [](auto& a,auto& b){return a.second.nodes.size()<b.second.nodes.size();});
        auto& pose=s.dynamics.bodies.at(largest->first).pose;
        float tilt=acosf(std::clamp(rotate(pose.q,{0,1,0}).y,-1.f,1.f))*57.29578f;
        peak=std::max(peak,tilt);
        if(i%15==0)log<<"trace tick="<<i<<" largest="<<largest->second.nodes.size()
            <<" tilt_deg="<<tilt<<" y="<<pose.position.y<<" bodies="<<s.fragments.size()
            <<" impacts="<<s.stats.impactBreaks<<"\n";
    }
    require(peak>20 && s.partTotal()>=partsHere.size()+1 && s.stats.impactBreaks,"tree did not tip and fracture");
    log<<"surface checks="<<s.stats.surfaceChecks<<" chips="<<s.stats.surfaceBreaks<<"\n";
    require(s.stats.surfaceBreaks>0 && s.partTotal()==s.stats.emitted,"tree must chip terrain without losing bricks");
    log<<"PASS partial_tree peak_deg="<<peak<<" bodies="<<s.fragments.size()
       <<" parts="<<s.partTotal()<<" active="<<s.dynamics.awake.size()<<" steps="<<s.dynamics.steps<<"\n";
}
void trees(const World& world,std::ostream& log){
    Volume v(world,65);Simulation s;s.bind(v,world.origin,65);
    Camera camera=viewpoint(world,1); Scene scene;
    Timings cut,steps,frame,bake;
    for(int r=0;r<5;r++){
        require(findTree(world,v,camera,65),"no tree");
        auto hit=v.cast(camera.eye,camera.forward(),18);
        require(hit.found && hit.piece.source==Source::Tree,"tree view");
        auto t=Clock::now();LoadTest::fracture(s,hit.piece,hit.normal);cut.samples.push_back(us(t));
        size_t total=s.partTotal();
        auto count=s.fragments.size();
        t=Clock::now();v.rebuild();bake.samples.push_back(us(t));
        auto n=s.dynamics.steps;
        for(int i=0;i<360 && !s.dynamics.awake.empty();i++){
            auto start=Clock::now();
            for(int j=0;j<4 && !s.dynamics.awake.empty();j++){
                t=Clock::now();s.advance(tick);steps.samples.push_back(us(t));
            }
            s.draw(scene);frame.samples.push_back(us(start));
            v.rebuild();
        }
        require(s.partTotal()>=total,"lost fragments");
        require(scene.moving[Box].size()+scene.moving[Barrel].size()>=s.partTotal(),"missing draw");
        log<<"tree_site="<<hit.piece.owner<<" tick_count="<<s.dynamics.steps-n
           <<" cumulative_parts="<<s.partTotal()<<" before_bodies="<<count<<" after="<<s.fragments.size()
           <<" active="<<s.dynamics.awake.size()<<" statics="<<s.dynamics.staticCount()
           <<" hits="<<s.stats.impacts<<" breaks_weight="<<s.stats.weightBreaks
           <<" impact="<<s.stats.impactBreaks<<" pressure="<<s.stats.pressureBreaks
           <<" checks="<<s.stats.pressureChecks<<" spin="<<s.stats.spinBreaks<<"\n";
    }
    require(s.stats.impactBreaks && s.stats.pressureChecks,"contact paths not exercised");
    cut.print(log,"detach_tree");bake.print(log,"volume_rebuild");
    steps.print(log,"active_tick");frame.print(log,"four_ticks_and_draw_list");
    require(s.partTotal()==s.stats.emitted,"tree debris accounting");
    auto old=s.partTotal();auto pos=s.dynamics.bodies.begin()->second.pose.position;
    auto to=world.origin;to.x+=shiftSize;
    World other(world.seedValue(),to,&world);Volume dest(other);
    v.transfer(to)(dest);s.bind(dest,to,65);
    bool retained=false;
    for(auto& [id,r]:s.dynamics.bodies)retained|=norm(r.pose.position+Vec{shiftSize,0,0}-pos)<.01f;
    require(s.partTotal()==old && retained,"rebase");
    log<<"PASS rebase="<<shiftSize<<" retained="<<old<<"\n";
}
void burst(const World& world,std::ostream& log){
    Volume v(world,0);Simulation sim;sim.bind(v,world.origin,0);
    require(v.place(make(-4,700,-4,19)),"platform");
    for(int z=-4;z<4;z++)for(int x=-4;x<12;x++)
        require(v.place(make(x,722,z,22)),"burst");
    auto t=Clock::now();
    auto n=sim.sphere({4,288,0},10);
    require(n==128 && sim.partTotal()==n,"brush loses parts");
    log<<"brush=128 detach_us="<<us(t)<<"\n";
    Timings timings;Scene scene;
    for(int k=0;k<420 && !sim.dynamics.awake.empty();k++){
        t=Clock::now();sim.advance(tick*4);sim.draw(scene);timings.samples.push_back(us(t));
    }
    log<<"burst_parts="<<sim.partTotal()<<" impacts="<<sim.stats.collisionPoints<<" emitted="<<sim.stats.emitted<<"\n";
    // A hit can also free the one unanchored platform under the test array.
    size_t platform=v.free(make(-4,700,-4,19))?1:0;
    log<<"burst_ground="<<sim.stats.surfaceBreaks<<" platform="<<platform<<"\n";
    require(sim.partTotal()==n+platform+sim.stats.surfaceBreaks && sim.stats.emitted==sim.partTotal() &&
            sim.stats.collisionPoints>0,"brush motion");
    log<<"burst_active_end="<<sim.dynamics.awake.size()<<" contacts="<<sim.stats.collisionPoints<<"\n";
    timings.print(log,"burst_frames");
}
void removal(const World& world,std::ostream& log) {
    Volume v(world,0);Simulation sim;sim.bind(v,world.origin,0);
    int x=31,z=-6;
    auto y=surface(v,x,z);
    for(;z<60;++z) {
        y=surface(v,x,z);
        if(studAt(get(v,x,y-1,z).b,x,z) && surface(v,x+1,z)<=y)break;
    }
    require(z<60,"missing stud fixture");
    for(int i=1;i<=5;++i)require(sim.place(make(x,y+i*3,z,0)),"pillar");
    require(sim.place(make(x,y+18,z,1)),"beam");
    auto beam=get(v,x,y+17,z);
    require(v.place(make(x+1,y+19,z,56)),"partial cover");
    auto tile=get(v,x+1,y+18,z);
    auto before=v.snapshot();
    require(!v.exposed(beam) && !sim.detach(beam,{1,0,0}) && v.snapshot()==before &&
            sim.partTotal()==0,"partial cover crossed page");
    require(sim.sphere(centre(beam.b),2)==1 && sim.partTotal()==1 &&
            !v.free(beam.b) && v.free(tile.b),"layer brush drilled through beam");
    require(!sim.detach(tile) && !sim.detach(beam),"stale or obstructed target");
    Preview aim;aim.ray={0,-1,0};aim.hit.distance=8;
    sim.inspect(aim,centre(tile.b)+Vec{0,3,0});
    require(aim.loose>=0 && aim.hit.found && !aim.allowed,"loose pick");
    sim.dynamics.nudge(aim.loose,{1,0,0});
    for(int i=0;i<60;++i)sim.advance(tick);
    require(sim.detach(beam) && !sim.detach(beam) && sim.partTotal()==2,"successive lift");
    require(v.place(make(31,750,3,1)) && v.place(make(32,753,3,22)),"overhang setup");
    require(!sim.detach(get(v,31,749,3)),"blocked lift across air gap");
    log<<"PASS removal partial_cover cross_page air_gap single_layer loose_pick nudge successive_lift stale_id\n";
}
void pacing(const World& world,std::ostream& log){
    Volume v(world,0);Simulation s;s.bind(v,world.origin,0);
    Graph g;
    g.nodes={{make(1,1300,1,22)}};
    g.index();s.spawn(std::move(g));
    // Empty air. Force a per-call limit and drain a fractional carry without
    // feeding any additional frame time. No clock-speed assumption in this test.
    s.advance(37.5*tick);
    require(s.dynamics.steps==16 && s.pendingSeconds()==21.5*tick,"lost long-frame debt");
    s.advance(0);
    require(s.dynamics.steps==32 && s.pendingSeconds()==5.5*tick,"catch-up failed");
    s.advance(.5*tick,Simulation::frameBudgetMs);
    while(s.pendingSeconds()>=tick)s.advance(0,Simulation::frameBudgetMs);
    require(s.dynamics.steps==38 && s.pendingSeconds()==0,"fractional carry");
    log<<"PASS pacing ticks=38 debt=0\n";
}
void motion(const World& world,std::ostream& log){
    Volume v(world,0);Simulation sim;sim.bind(v,world.origin,0);
    Graph g;
    g.nodes={{make(-7,1000,0,5)},{make(0,1003,0,5)}};
    g.join(0,1,g.nodes[0].b,g.nodes[1].b);
    g.index();
    Pose pose;pose.position={.5f,400,.5f};pose.angular={0,300,0};
    sim.spawn(std::move(g),&pose,pose.position);
    for(int i=0;i<10;i++)sim.advance(tick);
    require(sim.stats.spinBreaks==1 && sim.fragments.size()==2,"centrifugal load");
    log<<"PASS moving_spin cut=1 parts=2\n";
}
void large(const World& world,std::ostream& log){
    Volume v(world,0);Simulation sim;sim.bind(v,world.origin,0);
    for(int y=700;y<700+Simulation::limit+40;y++)require(v.place(make(0,y,0,22)),"large tower");
    auto top=get(v,0,700+Simulation::limit+38,0);
    auto t=Clock::now();
    require(sim.detach(top),"tower top");
    require(sim.stats.overLimit && sim.partTotal()==1,"conservative limit");
    log<<"PASS overflow=1 detached=1 cut_us="<<us(t)<<"\n";
}
}
// Drop dense, independent columns on real terrain. Stagger the four layers
// in height only, so the first impact wave reaches the entire patch at once.
void pileCheck(const World& world,std::ostream& log){
    log<<std::fixed<<std::setprecision(3)<<std::unitbuf;
    log<<"Entasis 1.0 seed="<<world.seedValue()<<" dt=1/240 workers=1 layers=4 no_gpu\n";
    for(int count:{500,5000,10000}){
        Volume v(world,0);
        {
            Simulation sim;sim.bind(v,world.origin,0);
            std::vector<Brick> drops;
            int width=int(ceil(sqrt(count/4.0)));
            for(int z=-width/2;z<width && int(drops.size())<count;++z)
            for(int x=-width/2;x<-width/2+width && int(drops.size())<count;++x){
                int y=world.surfacePlates((z+half)*span+x+half);
                if(parts[get(v,x,y-1,z).b.type].profile>=Slope)continue;
                for(int i=0;i<4;i++)drops.push_back(make(x,y+5+4*i,z,0));
            }
            require(int(drops.size())==count,"insufficient flat sites");
            auto start=Clock::now();
            for(auto b:drops){
                Graph g;g.nodes.push_back({b});g.index();
                int id=sim.spawn(std::move(g));
                sim.dynamics.bodies.at(id).bulk=true;
            }
            log<<"bodies="<<count<<" spawn_ms="<<us(start)/1000<<" awake="<<sim.dynamics.awake.size()<<"\n";
            Timings frame,draw,ticks,full;
            size_t peak=0,peakMoving=0,peakTick=0;
            Scene scene;
            std::vector<int> touched(count),moving(count);
            for(int f=0;f<120 && !sim.dynamics.awake.empty();++f){
                bool all=sim.dynamics.awake.size()==size_t(count);
                double total=0;
                for(int j=0;j<4 && !sim.dynamics.awake.empty();++j){
                    auto t=Clock::now();sim.advance(tick);
                    double cost=us(t);ticks.samples.push_back(cost);total+=cost;
                    int mark=int(sim.dynamics.steps);
                    // Read positive impulses after the timer. Stop instrumenting
                    // as soon as every body has participated in one tick.
                    if(peakMoving==size_t(count))continue;
                    if(!sim.dynamics.needsImpulses())sim.dynamics.sampleContacts();
                    size_t num=0,pairs=0;
                    for(auto& h:sim.dynamics.hits){
                        auto add=[&](int id){
                            if(id>=int(touched.size())){touched.resize(id+1);moving.resize(id+1);}
                            if(touched[id]!=mark){touched[id]=mark;++num;}
                            if(h.b>=0 && moving[id]!=mark){moving[id]=mark;++pairs;}
                        };
                        add(h.a);if(h.b>=0)add(h.b);
                    }
                    if(num>peak){peak=num;peakTick=mark;}
                    peakMoving=std::max(peakMoving,pairs);
                }
                if(all && sim.dynamics.awake.size()==size_t(count))full.samples.push_back(total);
                frame.samples.push_back(total);
                auto t=Clock::now();sim.draw(scene);draw.samples.push_back(us(t));
            }
            log<<"peak_contact_bodies="<<peak<<" peak_dynamic_contact_bodies="<<peakMoving<<" peak_tick="<<peakTick
               <<" ticks="<<sim.dynamics.steps<<" remaining_awake="<<sim.dynamics.awake.size()
               <<" retained="<<sim.partTotal()<<"\n";
            require(sim.partTotal()==size_t(count) && peakMoving==size_t(count),"pile integrity or contacts");
            ticks.print(log,"tick");frame.print(log,"all_frames");full.print(log,"four_ticks_all_awake");draw.print(log,"cpu_draw_list");
        }
        // A separate single layer is allowed to settle naturally. No
        // artificial sleeping or disabling of bodies for the idle test.
        {
            Simulation resting;resting.bind(v,world.origin,0);
            Scene scene;
            int sideLength=int(ceil(sqrt(double(count))));
            auto t0=Clock::now();
            // Isolate sleep from the slopes and ledges in the previous test.
            // Fixed 24 x 12 plates. The boxes have the same extents, contact
            // model and sleeping policy as interactive loose pieces.
            for(int z=0;z<sideLength;z+=12)for(int x=0;x<sideLength;x+=24)
                LoadTest::platform(resting,make(x,700,z,21));
            // The collision boxes are 0.975 studs wide. Place them in
            // contact in a single dense layer (unconnected rigid bodies).
            for(int i=0;i<count;i++){
                int x=i%sideLength,z=i/sideLength;
                Brick b=make(x,703,z,0);
                Graph g;g.nodes.push_back({b});g.index();
                Pose pose;pose.position={.5f+.975f*x,centre(b).y,.5f+.975f*z};
                int id=resting.spawn(std::move(g),&pose,centre(b));
                resting.dynamics.bodies.at(id).bulk=true;
            }
            for(int i=0;i<240 && !resting.dynamics.awake.empty();i++){
                resting.advance(tick);
                if((i+1)%60==0)log<<"layer_ticks="<<i+1<<" awake="<<resting.dynamics.awake.size()<<"\n";
            }
            require(resting.partTotal()==size_t(count),"idle sites");
            log<<"idle_setup_ms="<<us(t0)/1000<<"\n";
            resting.draw(scene);
            log<<"idle_bodies="<<resting.partTotal()<<" awake="<<resting.dynamics.awake.size()<<"\n";
            require(resting.dynamics.awake.empty(),"flat layer did not sleep");
            auto steps=resting.dynamics.steps;
            auto t=Clock::now();
            for(int i=0;i<10000;i++){resting.advance(1./60,Simulation::frameBudgetMs);resting.draw(scene);}
            log<<"idle_advance_draw_us="<<us(t)/10000<<" extra_ticks="<<resting.dynamics.steps-steps<<"\n";
            require(resting.dynamics.steps==steps,"idle physics");
            std::vector<Obstacle> nearby;
            Vec eye{sideLength*.5f,285,sideLength*.5f};
            t=Clock::now();
            for(int i=0;i<100;i++){
                resting.nearby(eye,281.2f,nearby);
                Preview look{};look.ray={0,-1,0};look.hit.distance=72;
                resting.inspect(look,eye);
                require(look.loose>=0 && !nearby.empty(),"sleeping body broad phase");
            }
            log<<"idle_walk_pick_us="<<us(t)/100<<"\n";
        }
    }
    log<<"PILE_OK\n";
}
void checks(const World& world,std::ostream& log){
    log<<std::fixed<<std::setprecision(5)<<std::unitbuf;
    log<<"LeWorld Entasis 1.0.0 seed="<<world.seedValue()<<" dt=1/240 workers=1\n";
#ifdef LW_WIDE_SWEEP
    log<<"sweep=wide\n";
#elif defined(LW_FINE_SWEEP)
    log<<"sweep=fine\n";
#else
    log<<"sweep=local\n";
#endif
    solveChecks(log);removal(world,log);tiny(world,log);bridge(world,log);motion(world,log);partialTree(world,log);trees(world,log);burst(world,log);large(world,log);pacing(world,log);
    playerAndGrip(world,log);extraction(world,log);
    log<<"PHYSICS_OK\n";
}
}

