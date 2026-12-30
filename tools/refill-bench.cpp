// Compare two allocation paths on identical inputs. Same packer, border and atlas.
#include "world.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>
using namespace lw;
int main(){
    using Clock=std::chrono::steady_clock;
    auto one=std::make_unique<World>(742);
    auto spare=std::make_unique<World>(742,Origin{-320,0},one.get());
    for(int j=0;j<8;++j) {
        Origin target{one->origin.x+320,one->origin.z};
        std::unique_ptr<World> fresh;
        double alloc=0,refill=0;
        auto measure=[&](bool reuse){
            auto start=Clock::now();
            if(reuse) spare->refill(target,*one);
            else fresh=std::make_unique<World>(742,target,one.get());
            auto atlas=(reuse?spare:fresh)->tintAtlas();
            if(atlas.empty()) throw std::runtime_error("Missing atlas");
            (reuse?refill:alloc)=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        };
        measure(j%2==0);measure(j%2!=0);
        if(fresh->colors!=spare->colors || fresh->heights!=spare->heights ||
           fresh->construction.covered!=spare->construction.covered ||
           fresh->tintAtlas()!=spare->tintAtlas()) throw std::runtime_error("Mismatched outputs");
        std::cout<<"x "<<target.x<<" fresh_ms "<<alloc<<" refill_ms "<<refill<<" atlas_bytes "
                 <<spare->tintAtlas().size()*sizeof(VaultTint)<<std::endl;
        one.swap(spare);
    }
}
