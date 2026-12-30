#include "quick.hpp"
#include <iostream>
namespace lw { void tests(const World&,std::ostream&); void testVolume(const World&,std::ostream&); }
int main() {
    lw::World w(742);
    lw::tests(w,std::cout);
    lw::testVolume(w,std::cout);
}
