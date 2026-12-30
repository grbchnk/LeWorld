#include "scene.hpp"
#include <iostream>
namespace lw { void testLods(const World&,std::ostream&); }
int main() {
    for(unsigned seed:{742u,42u,4000000007u}) {
        lw::World w(seed);
        lw::testLods(w,std::cout);
        if(seed==742) {
            lw::World shifted(seed,{w.origin.x-320,w.origin.z+320},&w);
            lw::testLods(shifted,std::cout);
            lw::World cold(seed,shifted.origin);
            if(cold.tintAtlas()!=shifted.tintAtlas() || cold.roofQuads!=shifted.roofQuads || cold.roofMask!=shifted.roofMask ||
               cold.colors!=shifted.colors || cold.heights!=shifted.heights ||
               cold.caves!=shifted.caves || cold.construction.covered!=shifted.construction.covered)
                throw std::runtime_error("Cold/shifted mismatch");
            std::cout<<"Cold/shifted comparison OK\n";
        }
    }
}
