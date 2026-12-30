#include "generator.hpp"

namespace lw::terrain {
// Surface, accents, canopy density and family, frequency of broken rock.
const Habitat& habitat(unsigned b) {
    static constexpr Habitat list[]={
        {rgb(0x456677),rgb(0x607583),0,0,9},
        {rgb(0xb9ac7e),rgb(0xf6d796),0,0,14},
        {rgb(0xf1c781),rgb(0xffe6aa),0,0,17},
        {rgb(0xacc84b),rgb(0xf6be32),.25f,0,6},
        {rgb(0x72b74b),rgb(0xa6ca39),.72f,0,9},
        {rgb(0x348752),rgb(0x96b93c),1.9f,0,16},
        {rgb(0x829e77),rgb(0x88908a),.32f,1,39},
        {rgb(0x8e8682),rgb(0x595b68),0,0,52},
        {rgb(0xe1effb),rgb(0xb2d5ee),.62f,3,11},
        {rgb(0xc86740),rgb(0xffb65d),0,0,43},
        {rgb(0xad8a4b),rgb(0xc26681),.42f,2,27},
        {rgb(0x477f67),rgb(0x95afb0),1.55f,1,20},
        {rgb(0xb4c653),rgb(0xdacb69),.08f,0,3},
        {rgb(0x8bc84c),rgb(0xb2d950),1.36f,4,6},
        {rgb(0x82bd45),rgb(0xbace49),1.12f,4,7},
        {rgb(0xf6d894),rgb(0xffe6ab),.21f,5,4}
    };
    static_assert(std::size(list)==biomeCount);
    return list[b];
}
Biome biome(Climate c,float h,float patch) {
    if(h<=0) return h<-6?Sea:Lagoon;
    if(h<2.1f+.65f*patch) return Sand;
    if(h+patch*7>102+36*c.heat || c.heat-.0019f*h+patch*.094f<-.58f) return Snow;
    if(c.dunes+.11f*patch>.42f) return Dune;
    if(c.prairie+.12f*patch>.52f && h<45) return c.moisture+.45f*patch>.15f?Meadow:Plain;
    if(c.moisture<-.22f && c.heat>-.12f) return Mesa;
    if(h+patch*6>69 || (c.ridge>.7f && h>38)) return Rock;
    if(h>48+patch*7) return Alpine;
    if(c.heat<-.28f) return Taiga;
    if(c.moisture<-.24f) return Heath;
    if(c.moisture>.29f && patch<-.18f) return Glade;
    if(c.moisture+patch*.47f>.34f) return Woodland;
    if(c.moisture>.035f && h<35 && patch>-.28f) return Meadow;
    return patch<-.27f?Field:Grass;
}
uint32_t pigment(const Cell& c,int depth,uint32_t roll,bool cap) {
    uint32_t col=c.color;
    if(depth>4) {
        col=wallColor(wallDye(c.biome,depth));
    } else if(cap && (roll>>25)<habitat(c.biome).rough/2) col=habitat(c.biome).scatter;

    float gain=1.f+(c.biome==Snow || c.biome==Dune?.086f:.166f)*(float((roll>>11)&255)/255-.5f);
    int light=depth>12?std::max(90,int(c.light)*3/4):c.light;
    return tint(col,gain)|(uint32_t(light)<<24);
}
uint8_t finish(const Cell& cell,int type,uint32_t r) {
    auto& p=parts[type];
    if(p.levels!=1) return uint8_t(type);
    unsigned rate=cell.biome==Snow?41:cell.biome==Glade?32:cell.biome==Meadow?19:
                  cell.biome==Dune?16:cell.biome==Sand?21:7;
    // Small contiguous patches of smooth plastic. Single studs for roots
    // remain available even in the middle of a drift.
    if(r%100<rate) {
        for(int i:{56,57,58,59,60,67,68})
            if(parts[i].w==p.w && parts[i].d==p.d) return uint8_t(i);
    }
    return uint8_t(type);
}
}
