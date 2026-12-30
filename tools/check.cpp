// CPU-only counterpart of --quick. Build with the non-Win32 sources (see CMakeLists).
#include "quick.hpp"
#include <iostream>
using namespace lw;
int main() {
    World world(742);
    auto library=makeParts();
    auto count=[&](Scene& scene,const Camera&,const Settings& s) {
        int n=(s.legacy?12:6)*scene.stats.submittedBoxes;
        for(int i=0;i<gridBuckets;++i) n+=int(scene.grids[i].size())*6*((tileSize*tileSize)>>(2*gridIndex[i]));
        for(int j=0;j<drawCount;++j) {
            int b=j%nativeCount;
            int tris=b>=Faces?2*(1+(b-Faces)%3):
                int(library.ranges[b==FadeBox?Box:b==FadePeg?Peg:b].count/3);
            n+=int(scene.objects[j].size())*tris;
        }
        scene.stats.triangles=n;
    };
    quickCheck(world,1920,1080,false,std::cout,count,[](Scene&){return -1.;});
}
