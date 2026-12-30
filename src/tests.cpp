#include "scene.hpp"
#include "generator.hpp"
#include <ostream>
#include <stdexcept>
#include <limits>

namespace lw {
namespace {
void require(bool ok,const char* why) { if(!ok) throw std::runtime_error(why); }
}
void testLods(const World&,std::ostream&);
void tests(const World& world,std::ostream& log) {
    testLods(world,log);
    Chunk contact;
    contact.bricks={{0,0,0,false,3,false,true,0},{1,0,0,false,3,false,true,0},
                    {0,0,23,false,4,true,true,0},{31,31,0,false,3,false,true,0}};
    auto masks=exteriorFaces(contact);
    require(masks.size()==4 && masks[0]==(63^2^8) && masks[1]==(63^1^8) &&
        masks[2]==(63^4) && masks[3]==63,"Contact masks and outer edges");
    contact.bricks[1].visible=false;
    masks=exteriorFaces(contact);
    require(masks[0]==(63^8) && masks[1]==0 && masks[2]==63,"Exposed underside or partial cover");
    auto intact=exteriorFaces(contact,2);
    require(intact[0]==(63^2^8) && !intact[1],"Hidden foundation did not occlude");
    auto mesh=makeParts();
    require(mesh.ranges[Box].count==36 &&
        mesh.ranges[Peg].count==(5*segments-2)*3 && mesh.ranges[Cylinder].count==6,"Mesh topology");
    for(auto i:mesh.indices) require(i<mesh.vertices.size(),"Mesh index");
    for(auto v:mesh.vertices) if(v.kind==0)
        require(fabsf(v.x)==1 && fabsf(v.y)==1 && fabsf(v.z)==1,"Cut body edge");
    for(auto v:mesh.vertices) if(v.kind==1) {
        float radius=v.y==studHeight?studRadius-studBevel:studRadius;
        require(std::abs(std::hypot(v.x,v.z)-radius)<1.e-5f,"Stud radius");
        require(v.y==0 || v.y==studHeight || v.y==studHeight-studBevel,"Stud height");
    }
    for(float a:{0.f,.3f,.6f,.9f,1.f}) {
        auto prev=studLOD(1,a,624,1);
        for(int i=101;i<16000;++i) {
            auto next=studLOD(i*.01f,a,624,1);
            require(next.mesh<=prev.mesh+.00001f && next.relief<=prev.relief+.00001f,"Nonmonotonic LOD");
            require(prev.mesh-next.mesh<.006f && prev.relief-next.relief<.006f,"LOD jump");
            prev=next;
        }
    }
    require(studLOD(70,1,624,1).relief>.4f,"Missing overhead cap");
    require(studLOD(70,0,624,1).relief>studLOD(70,1,624,1).relief,"Grazing relief");
    require(studLOD(60,0,935,1).relief>=studLOD(60,0,624,1).relief,"Viewport scale");
    log<<"Geometry, stud dimensions and transition continuity OK\n";
    Chunk a,replay;
    uint64_t count=0,visible=0,spans=0,overhangs=0,caps=0,studs=0;
    uint64_t histogram[partCount][2]{};
    for(int tz=0;tz<tiles;++tz) for(int tx=0;tx<tiles;++tx) {
        world.build(tx,tz,a);
        if((tz*tiles+tx)%37==0) {
            world.build(tx,tz,replay);
            require(a.bricks.size()==replay.bricks.size(),"Nondeterministic piece count");
            for(size_t k=0;k<a.bricks.size();++k) {
                auto p=a.bricks[k],q=replay.bricks[k];
                require(p.type==q.type && p.top==q.top && p.x==q.x && p.z==q.z &&
                    p.rotated==q.rotated && p.rgba==q.rgba && p.visible==q.visible,"Inconsistent rebuild");
            }
        }
        struct Column {int owner=-1,cap=-1,bottom=100000;bool baseStud=false,capStud=false,lowerStud=false;};
        Column columns[tileSize][tileSize]{};
        auto bounds=world.bounds[tz*tiles+tx];
        int id=-1;
        for(auto& brick:a.bricks) {
            ++id;++count;
            ++histogram[brick.type][brick.rotated&1];
            visible+=brick.visible;
            int w=brick.width(),d=brick.length(),x=brick.x,z=brick.z;
            require(x+w<=tileSize && z+d<=tileSize,"Cross-tile part");
            require(brick.bottom()*plate>=bounds.low-.001f && brick.top*plate+studHeight<=bounds.high+.001f,"Bounds");
            int support=0,first=-1;
            bool multiple=false;
            for(int j=z;j<z+d;++j) for(int i=x;i<x+w;++i) {
                auto& s=columns[j][i];
                if(brick.cap) {
                    require(s.cap<0 && s.owner>=0,"Overlapping cap");
                    s.cap=id;
                    auto gap=brick.bottom()-a.bricks[s.owner].top;
                    require(gap>=0,"Cap intersects foundation");
                    if(gap==0) {
                        ++support;
                        if(first<0) first=s.owner;
                        multiple|=first!=s.owner;
                    } else {
                        bool close=false;
                        for(int k=1;k<=2;++k) {
                            auto supported=[&](int u,int v) {return a.bricks[columns[v][u].owner].top==brick.bottom();};
                            close|=(i-k>=x && supported(i-k,j)) || (i+k<x+w && supported(i+k,j)) ||
                                   (j-k>=z && supported(i,j-k)) || (j+k<z+d && supported(i,j+k));
                        }
                        require(close,"Excessive overhang");
                    }
                } else {
                    if(s.owner<0) s.owner=id;
                    else {
                        auto v=world.vault(tx*cells+i/step,tz*cells+j/step);
                        require(s.bottom==brick.top || (s.bottom==v.ceiling && brick.top==v.floor),
                                "Unplanned gap or intersection within foundation");
                    }
                    s.bottom=brick.bottom();
                }
            }
            if(brick.cap) {
                if(incline(parts[brick.type].profile)) {
                    int contacts=0;
                    for(int j=z;j<z+d;++j) for(int i=x;i<x+w;++i) {
                        auto& under=a.bricks.at(columns[j][i].owner);
                        contacts+=under.top==brick.bottom() && baseAt(brick,i,j) && studAt(under,i,j);
                    }
                    require(contacts>0,"Floating slope");
                }
                require(support*5>=3*w*d,"Not enough attachment points");
                ++caps;spans+=multiple;overhangs+=support<w*d;
            }
        }
        studs+=a.studs.size();
        for(auto p:a.studs) {
            auto& s=columns[p.z][p.x];
            auto v=world.vault(tx*cells+p.x/step,tz*cells+p.z/step);
            if(v.ceiling && p.top==v.floor) {require(!s.lowerStud,"Duplicate cave stud");s.lowerStud=true;}
            else if(p.top==a.bricks[s.owner].top) {require(!s.baseStud,"Duplicate stud");s.baseStud=true;}
            else {require(s.cap>=0 && a.bricks[s.cap].top==p.top && !s.capStud,"Detached stud");s.capStud=true;}
        }
        for(int z=0;z<tileSize;++z) for(int x=0;x<tileSize;++x) {
            auto& s=columns[z][x];
            int i=(tz*tileSize+z)*span+tx*tileSize+x;
            const auto& top=a.bricks.at(s.cap>=0?s.cap:s.owner);
            require(world.surfacePlates(i)==top.top && world.colors[i]==top.rgba,"Surface texel mismatch");
            require(bool(world.heights[i]&32)==(s.cap>=0),"Incorrect cap material");
            require((world.construction.covered[i]!=255)==studAt(top,x,z),"Stud mask mismatch");
            require(s.owner>=0,"Missing piece");
            const auto& base=a.bricks[s.owner];
            auto& cell=world.at(tx*cells+base.x/step,tz*cells+base.z/step);
            auto& anchor=a.bricks[columns[base.z][base.x].owner];
            require((world.heights[i]&15u)==terrain::wallDye(cell.biome,anchor.top-base.top),"Wall dye mismatch");
            if(!((x|z)&1)){
                int sum=world.surfacePlates(i)+world.surfacePlates(i+1)
                    +world.surfacePlates(i+span)+world.surfacePlates(i+span+1);
                require(world.construction.surfaceMips[0][(tz*cells+z/2)*side+tx*cells+x/2]==sum*16,
                        "Material leaked into height filter");
            }
            require(s.capStud==(s.cap>=0 && studAt(top,x,z)),"Incorrect profile stud");
            require(s.lowerStud==bool(world.vault(tx*cells+x/step,tz*cells+z/step).ceiling),"Cave floor");
            require(s.baseStud==(s.cap<0 || !baseAt(top,x,z) || a.bricks[s.cap].bottom()>a.bricks[s.owner].top),"Buried stud");
            require(a.bricks[s.owner].top-s.bottom>=6,"Missing lower course");
        }
    }
    log<<"Exact top height, RGBA, wall dye, first mip, cap and stud masks checked for "<<span*span<<" studs\n";
    log<<"Map OK: "<<tiles*tiles<<" chunks, "<<count<<" logical parts, "<<visible<<" exterior, "<<studs<<" exposed studs\n";
    log<<caps<<" caps, "<<spans<<" cross seams, "<<overhangs<<" overhangs\n";
    require(spans && overhangs,"No interlocking or overhangs");
    uint64_t plants[partCount]{};
    int terrainSites[biomeCount]{},cellsHere[biomeCount]{};
    double roughness[biomeCount]{};
    int zones=0;
    for(int z=0;z<side;++z) for(int x=0;x<side;++x) {
        auto& c=world.at(x,z);int b=c.biome;
        require(b<biomeCount,"Biome index");
        ++cellsHere[b];
        roughness[b]+=.5*(abs(c.levels-world.at(x+1,z).levels)+abs(c.levels-world.at(x,z+1).levels));
    }
    for(auto& site:world.construction.sites) if(site.threshold<=100) {
        auto& tree=world.construction.models.at(site.model);
        for(auto& b:tree.parts.bricks) ++plants[b.type];
        ++terrainSites[world.at((site.x+half+15)/step,(site.z+half+15)/step).biome];
    }
    for(int b=0;b<biomeCount;++b) if(cellsHere[b]) {
        ++zones;
        log<<"Zone "<<b<<" cells="<<cellsHere[b]<<" delta="<<roughness[b]/cellsHere[b]<<" plots="<<terrainSites[b]<<"\n";
    }
    if(world.seedValue()==742) require(zones==biomeCount,"Biome coverage");
    int types=0;
    for(int i=0;i<partCount;++i) {
        const auto& p=parts[i];
        log<<"Part "<<i<<" "<<p.w<<"x"<<p.d<<"x"<<p.levels<<" ground="<<histogram[i][0]+histogram[i][1]
           <<" rotated="<<histogram[i][1]<<" vegetation="<<plants[i]<<'\n';
        if(histogram[i][0] || histogram[i][1] || plants[i]) ++types;
    }
    log<<"Types used: "<<types<<" / "<<partCount<<'\n';
    require(types>=(world.seedValue()==742?partCount:partCount-2),"Catalogue coverage");
    size_t modelParts=0;
    for(const auto& model:world.construction.models) {
        require(model.wood>0 && model.parts.bricks.size()>size_t(model.wood) &&
                !model.proxy[0].empty() && !model.proxy[4].empty(),"Incomplete tree");
        std::vector<uint8_t> volume((model.height+1)*tileSize*tileSize);
        auto voxel=[&](int x,int y,int z)->uint8_t&{return volume.at((y*tileSize+z)*tileSize+x);};
        std::vector<uint8_t> nextStud(volume.size());
        std::array<int16_t,tileSize*tileSize> bottom;
        bottom.fill(INT16_MAX);
        int roots=0;
        for(auto& part:model.parts.bricks) {
            require(part.type<partCount && part.bottom()>=0 && part.x+part.width()<=tileSize &&
                    part.z+part.length()<=tileSize,"Tree grid or catalogue");
            ++modelParts;
            int supports=0;
            if(!part.bottom()) ++roots;
            for(int z=part.z;z<part.z+part.length();++z) for(int x=part.x;x<part.x+part.width();++x) {
                if(part.bottom() && baseAt(part,x,z) && nextStud[(part.bottom()*tileSize+z)*tileSize+x]) ++supports;
                if(studAt(part,x,z)) nextStud[(part.top*tileSize+z)*tileSize+x]=1;
                auto& low=bottom[z*tileSize+x];
                low=std::min(low,int16_t(part.bottom()));
                for(int y=part.bottom();y<part.top;++y)
                    require(!voxel(x,y,z)++,"Tree parts intersect");
            }
            require(!part.bottom() || 2*supports>=part.width()*part.length(),"Unsupported tree part");
        }
        require(roots==1 && bottom==model.bottom,"Tree footprint");
        for(auto stud:model.parts.studs) {
            require(stud.top>0 && voxel(stud.x,stud.top-1,stud.z)==1 &&
                    nextStud[(stud.top*tileSize+stud.z)*tileSize+stud.x] && !voxel(stud.x,stud.top,stud.z),"Buried or floating tree stud");
        }
    }
    int possible=0,active=0;
    for(int k=0;k<treeCells*treeCells;++k) {
        const auto& t=world.construction.sites.at(k);
        if(t.threshold>100) continue;
        ++possible;
        active+=t.threshold<=Settings{}.density;
        const auto& m=world.construction.models.at(t.model);
        for(int z=m.z0;z<m.z1;++z) for(int x=m.x0;x<m.x1;++x) {
            int low=m.bottom[z*tileSize+x];
            if(low==INT16_MAX) continue;
            int u=x+t.x+half,v=z+t.z+half;
            require(u>=0 && v>=0 && u/treeCell==k%treeCells && v/treeCell==k/treeCells,
                    "Tree outside disjoint plot");
            int top=world.surfacePlates(v*span+u);
            require(top<=t.base+low && (low || top==t.base),"Tree terrain contact");
        }
    }
    log<<"Trees OK, "<<world.construction.models.size()<<" assemblies with "<<modelParts
       <<" parts, "<<active<<" active / "<<possible<<" valid sites\n";
    // Resolve every landing, including roots straddling a page boundary.
    Region region;
    std::vector<int> supports(world.construction.sites.size());
    int joints=0,crossPage=0,testedGraph=0;
    for(int key=0;key<tiles*tiles;++key) {
        const auto& page=world.construction.pages[key];
        if(page.touching.empty()) continue;
        int tx=key%tiles,tz=key/tiles;
        world.buildRegion(tx,tz,100,region);
        require(region.ids.size()==region.chunk.bricks.size(),"Missing part IDs");
        for(auto& edge:region.boundary) {
            auto& site=world.construction.sites.at(edge.upper.source);
            auto& m=world.construction.models.at(site.model);
            auto& upper=m.parts.bricks.at(edge.upper.index);
            auto& lower=region.chunk.bricks.at(edge.lower.index);
            int i=edge.x+half-tx*tileSize,j=edge.z+half-tz*tileSize;
            require(edge.lower.source==-1-key && lower.top==edge.level &&
                    upper.bottom()+site.base==edge.level &&
                    i>=lower.x && i<lower.x+lower.width() && j>=lower.z && j<lower.z+lower.length() &&
                    edge.x>=site.x+upper.x && edge.x<site.x+upper.x+upper.width() &&
                    edge.z>=site.z+upper.z && edge.z<site.z+upper.z+upper.length(),"Misaligned connection");
            require(world.construction.covered[(edge.z+half)*span+edge.x+half]==site.threshold,"GPU coverage mask");
            for(size_t u=0;u<region.groundStuds;++u) {
                auto p=region.chunk.studs[u];
                require(p.x!=i || p.z!=j || p.top!=edge.level,"Joint has exposed stud");
            }
            if(edge.upper.index==0) ++supports[edge.upper.source];
            ++joints;
            if(std::find(page.owned.begin(),page.owned.end(),edge.upper.source)==page.owned.end()) ++crossPage;
        }
        if(!page.owned.empty() && testedGraph<12) {
            auto graph=region.connections(tx,tz);
            for(int id:page.owned) {
                const auto& m=world.construction.models[world.construction.sites[id].model];
                std::vector<bool> linked(m.parts.bricks.size());
                linked[0]=true;
                for(auto& edge:graph) if(edge.upper.source==id && edge.lower.source==id)
                    linked.at(edge.upper.index)=linked.at(edge.upper.index)||linked.at(edge.lower.index);
                require(std::find(linked.begin(),linked.end(),false)==linked.end(),"Disconnected part graph");
            }
            Region bare;
            world.buildRegion(tx,tz,0,bare);
            require(bare.boundary.empty() && bare.chunk.bricks.size()==region.groundParts &&
                    bare.groundStuds==region.groundStuds+region.boundary.size(),"Toggle contact restoration");
            ++testedGraph;
        }
    }
    for(size_t k=0;k<supports.size();++k) {
        auto& p=world.construction.sites[k];
        if(p.threshold>100) continue;
        auto& root=world.construction.models[p.model].parts.bricks.front();
        require(supports[k]==root.width()*root.length() && p.anchor[0]==p.base,"Root attachment");
    }
    log<<"Contact check: "<<joints<<" terrain joints, "<<crossPage<<" across pages, "
       <<testedGraph<<" local graph and restore checks\n";
    Scene scene;
    Settings s;
    if(active) {
        auto focus=viewpoint(world,9);
        scene.update(world,focus,s,16.f/9);
        require(scene.stats.treeCounts[0]>0,"Missing near tree");
        s.farScale=50;
        scene.update(world,focus,s,16.f/9);
        bool hasFar=false;
        for(int batch=nativeCount;batch<drawCount;++batch) hasFar|=!scene.objects[batch].empty();
        require(hasFar,"No structures in far target");
        s.farScale=100;
        s.trees=false;
        scene.update(world,focus,s,16.f/9);
        for(int n:scene.stats.treeCounts) require(!n,"Trees still visible");
        s.trees=true;
    }
    auto cam=viewpoint(world,1);
    auto vp=Camera{{0,0,0},0,0}.matrix(16.f/9);
    auto depth=[&](float z){return (vp.m[2][2]*z+vp.m[3][2])/(vp.m[2][3]*z+vp.m[3][3]);};
    require(fabsf(depth(.075f)-1)<1e-5f && fabsf(depth(3500))<1e-5f &&
            depth(1500)>depth(1500.4f),"Reversed Z");
    for(int q=0;q<3;++q) for(int r:{48,144,256,maxStud}) for(int t:{50,100,200,maxTerrain}) {
        Settings trial;
        trial.quality=q;trial.studRange=r;trial.terrainRange=t;
        auto stops=trial.thresholds();
        require(stops[0]>trial.studRadiusLimit()+46,"Unsupported relief");
        for(int k=0;k<levels-1;++k) {
            auto before=pageLOD(trial,stops[k]-.01f),after=pageLOD(trial,stops[k]);
            require(before.level==k && before.morph>.999f && !before.coverage &&
                    after.level==k+1 && !after.morph && !after.coverage,"Discontinuous page LOD");
        }
        for(size_t i=1;i<stops.size();++i) require(stops[i]>stops[i-1],"Unordered terraces");
    }
    scene.update(world,cam,s,16.f/9);
    require(scene.stats.detailed && scene.stats.shells && scene.stats.tilesVisible<tiles*tiles,"Invalid frustum");
    require(!scene.studTiles.empty(),"Missing compute tiles");
    auto submission=scene.submission;
    s.menu=s.tint=true;s.hud=s.vsync=s.farDetail=false;
    scene.update(world,cam,s,16.f/9);
    require(scene.reused && scene.submission==submission,"UI rebuilt geometry");
    s.screenLod=false;
    scene.update(world,cam,s,16.f/9);
    require(!scene.reused && scene.submission!=submission,"Stale LOD toggle");
    s=Settings{};
    for(int h:{240,720,1080,2160,4320})for(float q:lodScales) {
        float focal=h*.8660254f;
        unsigned written=0;
        for(int z=-230;z<=230;++z) for(int x=-230;x<=230;++x) {
            auto d=std::hypot(x-.3f,z+.4f);
            auto result=studLOD(d,0,focal,q,maxStud*q);
            if(result.mesh>0 || d<.72f)++written;
        }
        require(written<=studBufferLayout(tiles*tiles,focal,q),"Indirect stud buffer overrun");
    }
    s.compute=false;
    scene.update(world,cam,s,16.f/9);
    require(!scene.objects[Peg].empty() && !scene.objects[Cylinder].empty(),"No LOD overlap");
    scene.update(world,cam,s,16.f/9);
    require(!scene.stats.built,"Unexpected rebuild at rest");
    s.cull=false;
    for(int i=0;i<=12;++i) {
        s.quality=i%3;
        cam.eye={-600.f+99*i,64,600.f-91*i};
        scene.update(world,cam,s,16.f/9);
        require(scene.stats.tilesVisible>0 && scene.stats.tilesVisible<tiles*tiles && scene.stats.cached<=240,"Cache or culling error");
    }
    s.cull=true;s.quality=1;s.brickRange=64;s.studRange=176;
    cam=viewpoint(world,1);
    scene.update(world,cam,s,16.f/9);
    auto extended=scene.objects[Cylinder].size();
    s.studRange=64;
    scene.update(world,cam,s,16.f/9);
    require(extended>scene.objects[Cylinder].size(),"Independent stud range");
    s.studs=Filtered;
    scene.update(world,cam,s,16.f/9);
    require(scene.objects[Peg].empty() && scene.objects[Cylinder].empty(),"Filtered-only instances");
    s.mode=Terrain;
    scene.update(world,cam,s,16.f/9);
    require(!scene.stats.detailed && !scene.stats.shells,"Terrain allocated bricks");
    auto spawn=viewpoint(world,1);
    require(spawn.eye.y>seaLevel*plate,"Submerged spawn");
    log<<"Cache, visibility and modes OK\n";
}
}
