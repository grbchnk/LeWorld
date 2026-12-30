#pragma once
#include "edit.hpp"
#include <entasis.h>
#include <unordered_map>
#include <unordered_set>

namespace lw::physical {
constexpr float metre=.008f, gravity=9.80665f, tick=1.f/240;
constexpr float impulseSI=metre*.001f; // 1 g * pitch / s
float grams(int type);
inline Vec operator+(Vec a,Vec b){return {a.x+b.x,a.y+b.y,a.z+b.z};}
inline Vec operator-(Vec a,Vec b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
inline Vec operator*(Vec a,float s){return {a.x*s,a.y*s,a.z*s};}
inline float dot(Vec a,Vec b){return a.x*b.x+a.y*b.y+a.z*b.z;}
inline Vec cross(Vec a,Vec b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
inline float norm(Vec a){return sqrtf(dot(a,a));}
inline Vec absolute(Vec v){return {fabsf(v.x),fabsf(v.y),fabsf(v.z)};}
using Q=entasis_quaternion_t;
inline Vec rotate(Q q,Vec p){
    Vec u{q.x,q.y,q.z},t=cross(u,p)*2;
    return p+t*q.w+cross(u,t);
}
inline Q inverse(Q q){return {-q.x,-q.y,-q.z,q.w};}
inline Vec centre(const Brick& b){
    return {b.x+b.width()*.5f,(b.top+b.bottom())*.5f*plate,b.z+b.length()*.5f};
}
inline Vec halfSize(const Brick& b){
    return {(b.width()-.025f)*.5f,parts[b.type].height()*.5f,(b.length()-.025f)*.5f};
}
inline uint64_t key(int x,int y,int z){
    return (uint64_t(uint16_t(x))<<32)|(uint64_t(uint16_t(y))<<16)|uint16_t(z);
}
inline uint64_t key(const Brick& b){return key(b.x,b.bottom(),b.z);}
struct Pose {
    Vec position{},linear{},angular{};
    Q q{0,0,0,1};
};
struct Envelope {Vec offset,half;};
struct Rigid {
    Pose pose;
    Vec rest{},extent{},lastSpin{};
    std::vector<Envelope> envelopes;
    float mass=0;
    entasis_symmetric3x3_t inverseTensor{};
    entasis_shape_handle_t shape{};
    bool unique=false,bulk=false,assembly=false;
    Vec transform(Vec p) const{return pose.position+rotate(pose.q,p-rest);}
};
struct Strike {
    int a=-1,b=-1;
    Piece target{};  // b < 0: a static piece
    Vec point{},impulse{}; // applied to A, N s
    float speed=0; // closing speed, m/s
};
class Dynamics {
    friend struct LoadTest;
    entasis_world_t world{};
    std::vector<entasis_constraint_handle_t> constraints;
    std::unordered_map<uint64_t,entasis_shape_handle_t> boxes;
    std::unordered_map<int,Piece> fixed;
    std::unordered_map<uint64_t,int> fixedIDs;
    std::unordered_set<uint64_t> loaded[2];
    std::vector<Piece> nearby;
    entasis_shape_handle_t shape(Vec size,bool round=false);
    void addFixed(const Piece&);
    template<int cellShift> void cover(const Rigid&);
    void active(bool refresh);
    size_t assemblies=0,structures=0;
    bool hardLanding=false;
    entasis_shape_handle_t cylinder{};
    bool hasCylinder=false;
    void contacts();
public:
    bool recordContacts=false; // diagnostics only
    bool needsImpulses() const {return assemblies || structures || hardLanding || recordContacts;}
    // The motor body has no brick graph. Its inverse inertia is zero (upright).
    int player=-1;
    static constexpr float playerGrams=5.f;
    void motor(Vec center,Vec velocity);
    void leave();
    void drive(int id,Vec linear,Vec angular);
    // Benchmark instrumentation outside the timed step.
    void sampleContacts(){contacts();}
    uint64_t queries=0,steps=0;
    std::unordered_map<int,Rigid> bodies;
    std::vector<Strike> hits;
    std::vector<int> awake;
    Volume* volume=nullptr;
    Dynamics();
    ~Dynamics();
    Dynamics(const Dynamics&)=delete;
    int add(std::span<const Piece> pieces,const Pose* parent=nullptr,Vec parentRest={});
    void remove(int id);
    void nudge(int id,Vec direction);
    void clearFixed();
    void changed(const Brick&);
    bool step();
    size_t staticCount() const {return fixed.size();}
};
}

