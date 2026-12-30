#pragma once
#include "world.hpp"

namespace lw {
namespace terrain {
inline uint32_t mix(uint32_t a) {
    a^=a>>16;a*=0x7feb352du;a^=a>>15;a*=0x846ca68bu;return a^(a>>16);
}
inline uint32_t hash(int64_t x,int64_t z,uint32_t seed) {
    uint32_t a=uint32_t(x)^mix(uint32_t(uint64_t(x)>>32));
    uint32_t b=uint32_t(z)^mix(uint32_t(uint64_t(z)>>32));
    return mix(a*0xd1b54a35u+b*0x94d049bbu+seed);
}
inline uint32_t tint(uint32_t c,float gain) {
    auto channel=[&](int k){return std::min(uint32_t(((c>>k)&255)*gain+.5f),255u);};
    return channel(0)|(channel(8)<<8)|(channel(16)<<16);
}
constexpr uint32_t rgb(unsigned hex) {
    return ((hex&255)<<16)|(hex&0xff00)|((hex>>16)&255);
}
struct Sample { Cell cell; Vault vault; };
struct Climate {float moisture,heat,ridge,prairie,dunes;};
Sample sample(int64_t x,int64_t z,uint32_t seed);
Biome biome(Climate c,float elevation,float patch);
struct Habitat {uint32_t color,scatter;float trees;int grove;unsigned rough;};
const Habitat& habitat(unsigned biome);
// IDs 0..11 are habitat colours. IDs 12..15 are buried courses.
inline constexpr uint32_t stone[]={rgb(0x827d7b),rgb(0x90663d),rgb(0x91452e),rgb(0xc67246)};
inline unsigned wallDye(unsigned b,int depth) {
    // Four surface variants share subsoil with existing biomes. Keep
    // the 16-bit terrain texture and its four-bit wall palette.
    if(depth<=4) return b==Dune?Sand:b==Plain?Field:b==Meadow || b==Glade?Grass:b;
    if(b==Mesa)return depth/9%3==0?14:15;
    return depth>13 || (b>=Alpine && b<=Taiga)?12:13;
}
inline uint32_t wallColor(unsigned dye) {
    return dye<12?habitat(dye).color:stone[dye-12];
}
uint32_t pigment(const Cell& c,int depth,uint32_t roll,bool cap);
uint8_t finish(const Cell& cell,int type,uint32_t roll);
}
}
