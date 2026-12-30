#pragma once
#include "edit.hpp"

#include <functional>
namespace lw {
constexpr int volumeLevels=5;
// Terrain may simplify a step; user parts, thin spans and profiles cannot.
constexpr int steppedStone=5;
// Emit only levels with a change. Input and intermediate spans have
// callback lifetime, so a dirty band never needs persistent build scratch.
using EmitLod=std::function<void(int,std::span<const Instance>)>;
void buildVolumeLods(std::span<const Instance> source,const EmitLod& emit,const World* terrain=nullptr);
struct VolumeChoice { int level; float fade; };
VolumeChoice chooseVolumeLod(float distance,float focal,float quality,float protection);
}
