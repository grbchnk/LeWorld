#include "scene.hpp"
#include <iostream>
#include <bit>
#include <chrono>
#include <numeric>
using namespace lw;
int main(){
  for(unsigned seed:{742u,42u,4000000007u}) {
    World w(seed);
    int pages=0,groups=0,occupied=0,quad=0;
    for(int t=0;t<tiles*tiles;++t){
      if(!w.roofMask[t]) continue;
      ++pages;
      groups+=std::popcount(w.roofMask[t]);
      for(int z=0;z<16;z+=2) for(int x=0;x<16;x+=2){
        int count=0;
        for(int i=0;i<4;++i) count+=w.vault(t%tiles*16+x+i%2,t/tiles*16+z+i/2).ceiling!=0;
        occupied+=count;quad+=count!=0;
      }
    }
    std::cout<<"seed "<<seed<<" pages "<<pages<<" groups "<<groups<<" total upper cells "<<groups*16<<" occupied "<<occupied<<" quad cells "<<quad*4<<"\n";
    {
      auto measure=[]<class W>(const W& world) {
        if constexpr(requires{world.tintAtlas();}) {
          auto atlas=world.tintAtlas();
          std::cout<<"atlas bytes "<<atlas.size()*sizeof(VaultTint)<<"\n";
          auto t=std::chrono::steady_clock::now();
          size_t bytes=0;
          for(int i=0;i<50;++i) bytes+=world.tintAtlas().size()*sizeof(VaultTint);
          std::cout<<"50 atlas builds bytes "<<bytes<<" ms "<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count()<<"\n";
        }
      };
      measure(w);
    }
    if(seed!=742) continue;
    for(int view:{1,3,10,4}){
      Scene s;Volume v(w);s.volume=&v;
      s.update(w,viewpoint(w,view),Settings{},16.f/9,1080);
      int instances=0,total=0,roof=0,empty=0,dry=0,lp=0;
      std::cout<<"scene "<<view;
      for(int j=0;j<gridBuckets;++j){
        instances+=s.grids[j].size(); int n=32>>gridIndex[j]; total+=n*n*s.grids[j].size();
        std::cout<<" "<<n*n*s.grids[j].size();
        for(auto p:s.grids[j]){
          if(p.stride>=0)continue; int code=int(-p.stride);
          if(code&roofPatch){
            int d=code&31;roof+=n*n;
            for(int z=0;z<n;++z)for(int x=0;x<n;++x)empty+=!w.vault((int(p.x)+half+x*d)/2,(int(p.z)+half+z*d)/2).ceiling;
          } else if(code&subPatch) {if((code&31)==4)dry+=n*n;else lp+=n*n;}
        }
      }
      std::cout<<" instances "<<instances<<" total "<<total<<" roof "<<roof<<" empty "<<empty<<" dry "<<dry<<" lower2 "<<lp<<"\n";
    }
  }
}
