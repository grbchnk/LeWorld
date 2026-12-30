#include "quick.hpp"
#include <chrono>
#include <fstream>
#include <format>
#include <numeric>
#include <stdexcept>
#include <tuple>

namespace lw {
namespace {
void requireEdit(bool v,const char* why) {if(!v) throw std::runtime_error(why);}
using Clock=std::chrono::steady_clock;
double ms(Clock::time_point t) {
    return std::chrono::duration<double,std::milli>(Clock::now()-t).count();
}
auto signature(Volume& volume,BoxI area) {
    std::vector<Piece> found;
    volume.query(area,found);
    std::vector<std::tuple<int,int,int,int,int,unsigned>> keys;
    for(const auto& item:found) {
        auto& b=item.b;
        keys.emplace_back(b.x,b.z,b.top,b.type,b.rotated,b.rgba);
    }
    std::sort(keys.begin(),keys.end());
    return keys;
}
}
// A cap on a one-brick course reproduces the blocked low edge. Walk in
// local profile coordinates, including reversed and Z-oriented landings.
void testRamps(const World& world,std::ostream& log) {
    int runs=0;
    for(int type=firstSlope;type<partCount;++type) {
        auto p=parts[type];
        if(!incline(p.profile) || p.profile==Inverted) continue;
        for(int turn=0;turn<4;++turn) {
            Volume v(world,0);
            auto add=[&](Brick b){requireEdit(v.place(b),"Ramp fixture");};
            add({-5,-5,20,0,750,false,true,0xff556677});
            Brick ramp{0,0,uint8_t(type),uint8_t(turn),int16_t(753+p.levels),false,true,0xff445566};
            // Place an exact one-course foundation under every ramp.
            for(int j=0;j<ramp.length();++j) for(int i=0;i<ramp.width();++i)
                add({int16_t(i),int16_t(j),0,0,753,false,true,0xff112233});
            add(ramp);
            int dx=(turn==0)-(turn==2),dz=(turn==1)-(turn==3);
            float x=ramp.width()*.5f,z=ramp.length()*.5f;
            for(int hz:{30,144}) {
                Walker actor;
                Vec eye{x+dx*(p.w*.5f+.91f),300+eyeHeight,z+dz*(p.w*.5f+.91f)};
                requireEdit(actor.enter(v,eye) && actor.grounded,"Ramp approach");
                auto u=[&]{return p.w*.5f+(eye.x-x)*dx+(eye.z-z)*dz;};
                for(int sign:{-1,1}) {
                    actor.velocity={};
                    for(int i=0;i<hz;++i) {
                        actor.advance(v,eye,1.f/hz,dx*7.f*sign,dz*7.f*sign,false);
                        requireEdit(actor.grounded,"Lost ground on ramp");
                        if(u()<p.w+actorRadius-.001f && u()>.1f) {
                            float heel=p.profile==Slope?1.f:0.f;
                            float drop=p.profile==Ridge?std::max(0.f,fabsf(u()-.5f)-actorRadius):
                                dropFor(p.profile)*std::clamp((u()-actorRadius-heel)/(p.w-heel),0.f,1.f);
                            requireEdit(fabsf(actor.feet-(ramp.top*plate-drop))<.002f,"Wrong profile support");
                        }
                        if(sign<0?u()<=.6f:u()>p.w+.8f) break;
                    }
                    requireEdit(sign<0?u()<=.6f:u()>p.w+.8f,"Blocked at ramp nose");
                }
                requireEdit(fabsf(actor.feet-300)<.002f,"Ramp descent");
                ++runs;
            }
        }
    }
    log<<"Raised ramp ascent/descent, rotations and 30/144 Hz OK: "<<runs<<" runs\n";
}
void testVolume(const World& world,std::ostream& log) {
    testRamps(world,log);
    Volume a(world),b(world);
    std::vector<Piece> partsHere;
    // Include both legacy shell/core interfaces and negative depth courses.
    for(int u:{-640,-32,0,513}) {
        int base=int(world.ground(float(u),0)/plate);
        BoxI area{u-8,base-85,-8,u+8,base+20,8};
        a.query(area,partsHere);
        int nt=area.Y-area.y;
        std::vector<int> vox(nt*256);
        for(auto& hit:partsHere) {
            auto r=box(hit.b);
            for(int y=std::max(area.y,r.y);y<std::min(area.Y,r.Y);++y)
            for(int z=std::max(area.z,r.z);z<std::min(area.Z,r.Z);++z)
            for(int x=std::max(area.x,r.x);x<std::min(area.X,r.X);++x)
                requireEdit(++vox[(y-area.y)*256+(z-area.z)*16+x-area.x]==1,"Overlapping pieces");
        }
        for(int i=0;i<256;++i) {
            int top=-1;
            for(int y=0;y<nt;++y) if(vox[y*256+i]) top=y;
            auto gap=world.vault((u-8+i%16+half)/step,(-8+i/16+half)/step);
            for(int y=0;y<top-9;++y) {
                bool hole=y+area.y>=gap.floor && y+area.y<gap.ceiling;
                requireEdit(vox[y*256+i]==int(!hole),"Unexpected mountain occupancy");
            }
        }
    }
    log<<"Core and shell occupancy OK\n";
    // Reference the streaming brush against a full AABB enumeration. Compare
    // both topology and visible bodies at negative and positive seam levels.
    {
        Volume fast(world),reference(world);
        for(auto c:{Vec{0,6,0},Vec{-33,-12,32},Vec{33,-21,32},Vec{-1,-37,-1}}) {
            float r=10.4f;
            BoxI area{int(c.x)-13,int(c.y/plate)-33,int(c.z)-13,int(c.x)+13,int(c.y/plate)+33,int(c.z)+13};
            reference.query(area,partsHere);
            std::erase_if(partsHere,[&](auto& p) {
                auto t=box(p.b);
                float dx=c.x-std::clamp(c.x,float(t.x),float(t.X));
                float dz=c.z-std::clamp(c.z,float(t.z),float(t.Z));
                float dy=c.y-std::clamp(c.y,t.y*plate,t.Y*plate);
                return dx*dx+dy*dy+dz*dz>=r*r;
            });
            requireEdit(fast.sphere(c,r)==reference.erase(partsHere),"Sphere count differs");
            fast.rebuild();reference.rebuild();
            requireEdit(signature(fast,area)==signature(reference,area),"Sphere left inconsistent rock");
            requireEdit(fast.sphere(c,r)==0,"Non-idempotent brush");
        }
        auto rendered=[](Volume& volume) {
            std::vector<std::tuple<float,float,float,float,float,float,uint32_t>> boxes;
            for(int k=0;k<tiles*tiles;++k) if(volume.tracked(k))
                for(auto& m:volume.meshes(k)) for(auto& packed:m.boxes) {
                    auto b=packed.unpack();
                    boxes.emplace_back(b.position.x,b.position.y,b.position.z,b.width,b.length,b.depth,b.rgba);
                }
            std::sort(boxes.begin(),boxes.end());return boxes;
        };
        requireEdit(rendered(fast)==rendered(reference),"Bulk mesh differs from individual cuts");
        log<<"Sphere / single cuts: logical and rendered geometry match OK\n";
    }
    BoxI tunnel{-115,-106,-14,115,-56,14};
    for(int j=0;j<=32;++j) {
        a.sphere({float(-96+j*6),-32,0},6);
        b.sphere({float((j&1)?96-(j/2)*6:-96+(j/2)*6),-32,0},6);
        if(j%8==0) {b.rebuild();b.dropCache();}
    }
    a.rebuild();b.rebuild();
    requireEdit(signature(a,tunnel)==signature(b,tunnel),"Opposing tunnels disagree");
    a.query({-96,-83,-2,96,-77,2},partsHere);
    requireEdit(partsHere.empty(),"Tunnel obstructed");
    auto hit=a.cast({.5f,-32,.5f},{0,-1,0});
    requireEdit(hit.found && hit.piece.source==Source::Core,"Cannot target tunnel floor");
    auto brick=hit.piece.b;
    requireEdit(!a.free(brick),"Overlap accepted");
    requireEdit(a.erase({&hit.piece,1})==1 && a.free(brick),"Cannot remove interior brick");
    requireEdit(a.place(brick) && !a.place(brick),"Replacement / duplicate");
    a.rebuild();
    log<<"Opposite directions, reordering, eviction and replacement OK\n";
    {
        Volume controls(world);
        Brick pad{1,1,18,false,600,false,true,0xff8899aa};
        requireEdit(controls.place(pad),"Test pad");
        Camera view{{5.5f,246,5.5f},0,-1.57070f};
        Brush brush;brush.tool=Tool::Build;
        auto aim=controls.preview(view,0,0,1,brush,false);
        requireEdit(aim.hit.found && aim.hit.piece.source==Source::Built && aim.allowed &&
                    aim.candidate.bottom()==pad.top,"Stud pick and snap");
        brush.turn=true;
        auto rotated=controls.preview(view,0,0,1,brush,false);
        requireEdit(aim.candidate.width()==rotated.candidate.length() && controls.place(rotated.candidate),"Rotation");
        requireEdit(!controls.free(aim.candidate),"Overlap after rotation");
        auto joints=controls.contacts(aim.hit.piece);
        requireEdit(joints.size()==1 && joints.front().width*joints.front().length==8,"Live contact patch");
        Vec feet{2,240+eyeHeight,2};
        Walker walker;
        requireEdit(walker.enter(controls,feet),"Enter walking");
        for(int i=0;i<15;++i)walker.advance(controls,feet,1.f/60,7,0,false);
        requireEdit(feet.x>3,"Walk across pad");
        Brick wall{4,1,11,true,606,false,true,0xffaabbcc};
        requireEdit(controls.place(wall),"Test wall");
        for(int i=0;i<30;++i)walker.advance(controls,feet,1.f/60,14,0,false);
        requireEdit(feet.x<3.41f && feet.x>3.32f,"Walk through wall");
        brush.tool=Tool::Remove;
        auto clear=controls.preview(view,0,0,1,brush,false);
        requireEdit(!clear.building && clear.hit.found && !clear.candidate.top,"Ghost on removal");
        log<<"Picking, snap, rotation, walking and wall collision OK\n";
    }
    {
        Volume terrain(world,0);
        auto add=[&](int x,int y,int z,int type,int turn=0) {
            requireEdit(terrain.place({int16_t(x),int16_t(z),uint8_t(type),uint8_t(turn),
                        int16_t(y),false,true,0xff6699cc}),"Player fixture");
        };
        add(-8,750,-4,19);
        add(-4,753,-1,63,2); // low lip on the left
        add(-1,753,-1,11);
        add(3,756,-1,11);
        Walker player;
        Vec eye{-6,300+eyeHeight,0};
        requireEdit(player.enter(terrain,eye),"No ground");
        int rampSamples=0;
        for(int i=0;i<192;++i) {
            float prev=eye.y;
            player.advance(terrain,eye,1.f/120,7,0,false);
            if(player.feet>300.32f && player.feet<301.19f)++rampSamples;
            requireEdit(player.grounded && fabsf(eye.y-prev)<.17f,"Step camera spike");
        }
        requireEdit(eye.x>4 && rampSamples>21 && fabsf(player.feet-302.4f)<.01f,"Ramp and stair");
        for(int i=0;i<100;++i) {
            float prev=eye.y;
            player.advance(terrain,eye,1.f/60,-7,0,false);
            requireEdit(player.grounded && fabsf(eye.y-prev)<.32f,"Descent camera spike");
        }
        // Walk against a wall at an angle. A low roof above the old floor
        // must also forbid stepping onto a higher block under its edge.
        add(-6,753,1,1);
        add(-8,750+12+parts[1].levels,1,1); // exactly one actor high
        eye={-7,300+eyeHeight,1.5f};
        requireEdit(player.enter(terrain,eye) && fabsf(player.feet-300)<.001f,"Low passage");
        for(int i=0;i<20;++i)player.advance(terrain,eye,1.f/60,7,0,false);
        requireEdit(eye.x< -6.61f && fabsf(player.feet-300)<.001f,"Step through low ceiling");
        for(int i=0;i<7;++i)player.advance(terrain,eye,1.f/60,5,5,false);
        requireEdit(eye.z>1.8f && eye.x< -6.61f,"Wall sliding");
        float peaks[2]{};
        for(int pass=0;pass<2;++pass) {
            eye={0,300+eyeHeight,2.5f};
            requireEdit(player.enter(terrain,eye),"Jump start");
            int fps=pass?144:30;
            for(int i=0;i<fps;++i) {
                player.advance(terrain,eye,1.f/fps,0,0,i==0 || i==fps/4);
                peaks[pass]=std::max(peaks[pass],player.feet-300);
            }
            requireEdit(player.grounded && fabsf(player.feet-300)<.001f,"Jump landing");
        }
        requireEdit(peaks[0]>2.8f && peaks[0]<3 && fabsf(peaks[0]-peaks[1])<.03f,"Jump frame dependence");
        add(-1,767,2,11);
        for(int i=0;i<60;++i) {
            player.advance(terrain,eye,1.f/60,0,0,i==0);
            requireEdit(player.feet<=300.801f,"Ceiling penetration");
        }
        eye={5,318,2.5f};
        requireEdit(player.enter(terrain,eye) && eye.y==318,"Flight snapped");
        player.advance(terrain,eye,.05f,0,0,false);
        requireEdit(eye.y<318 && eye.y>317.9f,"Free fall");
        for(int i=0;i<30;++i)player.advance(terrain,eye,.05f,0,0,false);
        requireEdit(player.grounded && fabsf(player.feet-300)<.001f,"Fall landing");
        auto pad=terrain.cast(eye,{0,-1,0});
        requireEdit(terrain.erase({&pad.piece,1})==1,"Pad loss");
        player.advance(terrain,eye,.05f,0,0,false);
        requireEdit(!player.grounded && player.feet>299.9f && player.feet<300,"Fall after edit");
        log<<"Walker OK: ramps, steps, descent, jump 30/144 Hz, ceiling, flight, loss of ground\n";
    }
    Brick bridge{-2,-1,11,false,700,false,true,0xff55eeee};
    requireEdit(a.place(bridge),"Corner placement");
    for(int x:{-1,0}) for(int z:{-1,0}) {
        a.query({x,699,z,x+1,700,z+1},partsHere);
        requireEdit(partsHere.size()==1 && partsHere.front().source==Source::Built,"Corner ownership");
    }
    a.query(box(bridge),partsHere);
    requireEdit(partsHere.size()==1,"Duplicate build ID");
    auto under=a.cast({.5f,276,.5f},{0,1,0});
    requireEdit(under.found && under.normal.y==-1,"Cannot target underside");
    Vec player{0,285,0};
    requireEdit(a.stand(player,true) && fabsf(player.y-(280+eyeHeight))<.001f,"Wrong walk height");
    Brick roof=bridge;roof.top+=14;
    requireEdit(a.place(roof),"Ceiling");
    requireEdit(!a.stand(player,false),"Head clearance");
    auto tree=std::find_if(world.construction.sites.begin(),world.construction.sites.end(),
        [](auto& s){return s.threshold<=65;});
    if(tree!=world.construction.sites.end()) {
        auto root=world.construction.models[tree->model].parts.bricks.front();
        root.x+=int16_t(tree->x);root.z+=int16_t(tree->z);root.top+=int16_t(tree->base);
        a.query(box(root),partsHere);
        requireEdit(partsHere.size()==1 && partsHere[0].source==Source::Tree,"Tree query");
        a.erase(partsHere);a.density(0);a.density(65);
        requireEdit(a.free(root),"Tree regrew");
    }
    a.rebuild();
    auto file=std::filesystem::temp_directory_path()/std::format("lw-test-{}.lw2",Clock::now().time_since_epoch().count());
    requireEdit(a.save(file) && b.load(file),"Snapshot round trip");
    b.rebuild();
    requireEdit(signature(a,tunnel)==signature(b,tunnel) && signature(a,box(bridge))==signature(b,box(bridge)),"Snapshot differs");
    std::filesystem::remove(file);
    log<<"Corner, walk, tree, save/restore OK\n";
    for(float d:{15.f,140.f,280.f,450.f,740.f}) {
        Scene scene;scene.volume=&a;
        Camera c{{0,282,-d},0,0};
        scene.update(world,c,Settings{},16.f/9);
        bool seen=false;
        for(auto mesh:scene.edited) for(auto& i:mesh->boxes)
            seen|=i.unpack().position.y==280 && i.rgba==bridge.rgba;
        requireEdit(seen,"Edited overhang vanished at LOD");
        for(auto& level:scene.grids) for(auto& patch:level)
            requireEdit(!a.exact((int(patch.z)+half)/tileSize*tiles+(int(patch.x)+half)/tileSize),"Stale grid in edited page");
    }
    log<<"No stale LOD grids, floating bridge preserved OK\n";
    auto snapshot=a.snapshot();
    auto offset=world.origin;
    {
        auto begin=Clock::now();
        World shifted(world.seedValue(),{offset.x+shiftSize,offset.z-shiftSize},&world);
        log<<"Diagonal window shift ms "<<ms(begin)<<"\n";
        Volume local(shifted);
        a.transfer(shifted.origin)(local);
        auto area=box(bridge);
        area.x-=shiftSize;area.X-=shiftSize;area.z+=shiftSize;area.Z+=shiftSize;
        local.query(area,partsHere);
        requireEdit(partsHere.size()==1 && partsHere.front().source==Source::Built,"Lost seam build");
        auto p=local.cast({.5f-shiftSize,-32,.5f+shiftSize},{0,-1,0});
        requireEdit(p.found && p.piece.source==Source::Built,"Lost replacement");
        for(int i=1;i<tiles-1;i+=7) {
            Chunk left,right;
            int x=i%(tiles-shiftSize/tileSize),z=i%(tiles-shiftSize/tileSize);
            world.build(x+shiftSize/tileSize,z,left);shifted.build(x,z+shiftSize/tileSize,right);
            requireEdit(left.bricks.size()==right.bricks.size(),"Page seam count");
            for(size_t k=0;k<left.bricks.size();++k) {
                auto p1=left.bricks[k],p2=right.bricks[k];
                requireEdit(p1.x==p2.x && p1.z==p2.z && p1.type==p2.type && p1.top==p2.top &&
                    p1.rgba==p2.rgba && p1.rotated==p2.rotated,"Page seam changed");
            }
        }
        snapshot=local.snapshot();
    }
    {
        World remote(world.seedValue(),{offset.x-2560,offset.z+3200});
        Volume cold(remote);
        requireEdit(cold.restore(snapshot) && !cold.stats().built && !cold.stats().layers,"Cold storage");
        Volume returned(world);cold.transfer(world.origin)(returned);
        requireEdit(signature(returned,tunnel)==signature(a,tunnel),"Cold transfer mismatch");
        snapshot=cold.snapshot();
    }
    requireEdit(b.restore(snapshot),"Failed return from remote region");b.rebuild();
    requireEdit(signature(a,tunnel)==signature(b,tunnel) && signature(a,box(bridge))==signature(b,box(bridge)),
                "Lost changes outside active window");
    snapshot.back()^=1;
    requireEdit(!b.restore(snapshot) && signature(a,tunnel)==signature(b,tunnel),"Corrupt save accepted");
    log<<"Origin shifts, dormant deltas and corruption handling OK\n";
    auto cave=viewpoint(world,10);
    auto gap=world.vault(int(cave.eye.x+half)/step,int(cave.eye.z+half)/step);
    if(gap.ceiling) {
        Volume test(world,0);
        auto up=test.cast(cave.eye,{0,1,0}),down=test.cast(cave.eye,{0,-1,0});
        requireEdit(up.found && down.found && up.piece.b.bottom()==gap.ceiling &&
                    down.piece.b.top==gap.floor,"Cannot select natural ceiling or floor");
        requireEdit(test.erase({&up.piece,1})==1 && test.free(up.piece.b),"Natural roof edit");
        test.rebuild();
        log<<"Natural cave floor, ceiling, edit OK\n";
    }
    {
        Volume test(world,0);
        Brick tile{0,0,firstTile,0,900,false,true,0xff5566aa},platePart=tile;
        platePart.x=1;platePart.type=firstPlate;
        requireEdit(test.place(tile) && test.place(platePart),"Adjacent tile and plate");
        test.rebuild();
        auto verify=[&](bool hasPlate){
            int smooth=0,pegs=0;
            for(auto& m:test.meshes((tiles/2)*tiles+tiles/2)){
                for(auto& b:m.shaped)if(b.top==900 && b.type==firstTile)++smooth;
                for(auto& s:m.studs)if(s.top==900){
                    requireEdit(s.x==1 && s.z==0,"Ghost stud on smooth tile");++pegs;
                }
            }
            requireEdit(smooth==1 && pegs==int(hasPlate),"Edited stud material");
        };
        verify(true);
        std::vector<Piece> found;test.query(box(platePart),found);
        requireEdit(found.size()==1 && test.erase(found)==1,"Remove adjacent plate");
        test.rebuild();verify(false);
        log<<"Tile remains smooth before and after neighbour removal OK\n";
    }
    for(int dir=0;dir<4;++dir) {
        Volume test(world,0);
        Brick slope{0,0,firstSlope,uint8_t(dir),900,false,true,0xff5566aa};
        requireEdit(test.place(slope),"Slope placement");
        float u=dir<2?1.8f:.2f;
        auto hitProfile=test.cast({dir&1?.5f:u,362,dir&1?u:.5f},{0,-1,0});
        requireEdit(hitProfile.found && fabsf(hitProfile.point.y-359.28f)<.005f,"Slope ray test");
    }
    for(int type=firstSlope;type<partCount;++type) for(int turn=0;turn<4;++turn) {
        Volume test(world,0);
        Brick sample{0,0,uint8_t(type),uint8_t(turn),900,false,true,0xff5566aa};
        requireEdit(test.place(sample),"Profile placement");
        auto& p=parts[type];
        auto ray=[&](float t,bool below) {
            float u=(turn<2?t:1-t)*p.w;
            return test.cast({turn&1?.5f:u,below?357.f:362.f,turn&1?u:.5f},
                             {0,below?1.f:-1.f,0},6);
        };
        if(incline(p.profile)) {
            for(float t:{.125f,.48f,.875f}) {
                bool inverse=p.profile==Inverted;
                auto surface=ray(t,inverse);
                float drop=p.profile==Wedge?.6f*t:p.profile==Ridge?fabsf(t-.5f):
                        .9f*std::max(0.f,(t*p.w-1)/(p.w-1));
                float expected=inverse?sample.bottom()*plate+drop:sample.top*plate-drop;
                if(p.profile==Slope && fabsf(t*p.w-.5f)<.3f) expected+=studHeight;
                requireEdit(surface.found && fabsf(surface.point.y-expected)<.002f,"Profile plane mismatch");
            }
        }
        if(cylinder(p.profile)) {
            auto centreHit=ray(.5f,false);
            requireEdit(centreHit.found && fabsf(centreHit.point.y-(360+(type==roundTile?0:.2f)))<.002f,"Round top");
            requireEdit(!test.cast({.04f,362,.04f},{0,-1,0},6).found,"Phantom round corner");
        }
    }
    log<<"Inclined faces, ridges and round profiles in four orientations OK\n";
}

}
