#include "generator.hpp"

namespace lw::terrain {
namespace {
float smooth(float t){return t*t*(3-2*t);}
float ramp(float a,float b,float t){return smooth(std::clamp((t-a)/(b-a),0.f,1.f));}
float lerp(float a,float b,float t){return a+(b-a)*t;}
float sq(float t){return t*t;}
float noise(double x,double z,uint32_t salt) {
    auto i=int64_t(std::floor(x)),j=int64_t(std::floor(z));
    float a=smooth(float(x-i)),b=smooth(float(z-j));
    // Scanlines repeatedly sample the same lattice. Keep one independent
    // entry per octave per worker. Only hash results are cached, never
    // interpolants, and every hit checks both signed coordinates and salt.
    struct Square { int64_t i=0,j=0;uint32_t salt=0;bool valid=false;float a,b,c,d; };
    thread_local Square table[256]{};
    auto& tile=table[salt&255];
    auto v=[&](int u,int w){return (hash(i+u,j+w,salt)>>8)*(2.f/16777216)-1;};
    if(!tile.valid || tile.i!=i || tile.j!=j || tile.salt!=salt)
        tile={i,j,salt,true,v(0,0),v(1,0),v(0,1),v(1,1)};
    return lerp(lerp(tile.a,tile.b,a),lerp(tile.c,tile.d,a),b);
}
}
// World-space samples, including the halo. No window-relative random state.
// A vault is an analytic vertical section of the union of winding tunnels,
// chambers and sea arches. Both endpoints snap to whole masonry courses.
Sample sample(int64_t gx,int64_t gz,uint32_t seed) {
    double x=double(gx),z=double(gz);
    auto n=[&](double s,int k){return noise(x/s,z/s,seed+k);};
    float stones=n(6,231),fine=n(16,54),mid=n(39,3),hills=n(106,45);
    double u=x+92*n(247,24)+28*mid+6*fine,v=z+110*n(292,32)+21*hills+5*fine;
    auto w=[&](double s,int k){return noise(u/s,v/s,seed+k);};
    float main=w(850,13),shelf=w(326,15),islands=w(109,52);
    float coast=main*.65f+shelf*.6f+islands*.29f+.12f*mid+.04f*fine;
    float land=ramp(-.20f,.22f,coast);
    float dry=w(380,14)+.23f*hills,heat=n(460,11);
    float seam=fabsf(w(212,16)),crest=1-ramp(.02f,.52f,seam);
    float range=ramp(-.19f,.44f,n(316,72));
    float mesa=ramp(.15f,.44f,-dry)*ramp(-.24f,.1f,heat);
    float cut=fabsf(w(164,55)+.13f*mid);
    float crag=ramp(.04f,.13f,cut+.009f*fine);
    float highlands=range*land;
    float massif=lerp(crest*crest*(102+19*hills)+18*(1-seam),34+55*ramp(.28f,.42f,crest),mesa);
    float h=lerp(-27+6*hills,15+12*hills+6*mid,land)+coast*19;
    h+=highlands*(massif*(.10f+.90f*crag)+6*mid+3*fine);
    h-=ramp(.2f,.55f,land)*(1-crag)*(10+8*range);
    float rubble=ramp(-.22f,.58f,n(56,70)+.34f*fine);
    h+=rubble*(2.5f*fine+1.1f*stones+.32f*n(3,202));

    // Distort the coast only with the original field. Cross-fade inland
    // relief continuously, before quantisation, in global coordinates.
    float inland=ramp(.43f,.98f,land);
    float prairie=inland*ramp(-.09f,.48f,n(435,118))*(1-.65f*range);
    float dunes=inland*ramp(.19f,.53f,-dry)*ramp(-.04f,.32f,heat)*(1-.66f*range);
    float winter=inland*ramp(.36f,.69f,-heat);
    float plain=13+6*main+4*shelf+2.2f*hills+.64f*mid+.21f*fine;
    h=lerp(h,plain,prairie);
    if(winter>0) {
        float drift=19+9*hills+4*islands+3*mid+1.1f*fine;
        h=lerp(h,drift,winter*(1-.86f*range));
    }
    if(dunes>0) {
        // Skewed, wind-aligned crests: a long windward face followed
        // by a steeper slip face. Cubic shoulders hide periodic seams.
        double phase=(x+.41*z+34*hills+54*n(181,67)+4*mid)/88;
        float t=float(phase-std::floor(phase));
        float wave=smooth(t<.69f?t/.69f:(1-t)/.31f);
        h=lerp(h,13+7*shelf+5*hills+wave*(13+5*islands)+.55f*fine,dunes);
    }
    float mantle=std::max({prairie,dunes,winter*(1-.75f*range)});
    h=std::clamp(h,-37.f,232.f);
    Vault vault{};
    if(h>1) {
        // Variable elliptical cross sections. Near intersections the shaft
        // joins the two levels. At the hillside the roof can break through.
        float line=fabsf(n(83,93)+.19f*mid+.06f*fine);
        float branch=fabsf(w(134,94));
        float widen=ramp(.1f,.68f,n(80,88));
        float shape=1-sq(std::min(line/(.107f+.16f*widen),branch/.097f));
        float axis=7+13*n(148,95)+5*mid+3*fine+range*15-36*mantle;
        float extent=std::sqrt(std::max(0.f,shape))*(7+11*widen+2*stones);
        // A broad fault can pierce a ridge, making a natural arch.
        float fault=fabsf(w(158,147)+.07f*mid);
        float arch=ramp(.04f,.54f,n(241,199));
        float spanY=arch*std::sqrt(std::max(0.f,1-sq(fault/.16f)))*(17+4*hills);
        if(spanY>extent) {axis=11+10*mid+highlands*24-36*mantle;extent=spanY;}
        if(extent>1.3f && h>axis-extent && axis+extent>-20.f) {
            float floor=std::max(-24.f,axis-extent);
            if(h<axis+extent+3.6f) h=std::min(h,floor);
            else {
                vault.floor=int16_t(3*int(std::floor((seaLevel+floor/plate)/3)));
                vault.ceiling=int16_t(3*int(std::ceil((seaLevel+(axis+extent)/plate)/3)));
            }
        }
    }
    float patch=.43f*fine+.67f*mid+.32f*hills;
    Biome b=biome({dry,heat,crest*range,prairie,dunes},h,patch);
    int level=seaLevel+int(roundf(h/plate));
    if(mantle<.32f && rubble>.52f && hash(gx,gz,seed+511)%13==0) level+=3;
    // Broken colour boundaries stay on the scale of whole bricks. Blend
    // the cold treeline and dry grass fringe over several courses.
    auto color=habitat(b).color;
    auto wash=[&](Biome other,float amount) {
        if(amount<=0) return;
        unsigned a=unsigned(256*std::clamp(amount,0.f,1.f));
        auto target=habitat(other).color;
        auto pair=[&](unsigned mask) {return ((((color&mask)*(256-a)+(target&mask)*a)>>8)&mask);};
        color=pair(0xff00ff)|pair(0xff00);
    };
    float cold=-heat+.0019f*h-patch*.094f;
    if(b==Snow) {
        float cover=std::max(ramp(.52f,.67f,cold),ramp(87,111,h+patch*7-36*heat));
        wash(cold>.49f?Taiga:Rock,.59f*(1-cover));
    } else if(b!=Sea && b!=Sand && b!=Lagoon) {
        wash(Snow,.68f*std::max(ramp(.38f,.62f,cold),ramp(83,109,h+patch*7-36*heat)));
    }
    if(b==Dune) wash(Sand,1-dunes);
    if(b==Mesa && dunes>0) wash(Dune,ramp(.06f,.55f,dunes)*.82f);
    if(b==Woodland || b==Grass) wash(Meadow,.48f*prairie);
    if(b==Plain || b==Meadow) wash(Field,.72f*ramp(.04f,.46f,dunes));
    return {{int16_t(level),uint8_t(b),255,tint(color,1+.044f*fine+.032f*mid)},vault};
}
}
