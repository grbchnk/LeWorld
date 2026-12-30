#include "physics.hpp"
#include <iostream>
int main(){
    try{
        lw::World world(742);
        lw::physical::checks(world,std::cout);
    }catch(const std::exception& e){
        std::cerr<<"FAIL "<<e.what()<<"\n";return 1;
    }
}
