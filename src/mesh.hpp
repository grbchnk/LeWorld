#pragma once
#include "world.hpp"

namespace lw {
struct Vertex { float x,y,z,nx,ny,nz,kind; };
struct DrawRange { unsigned first,count; };
enum Batch { Box, Peg, Cylinder, Barrel, batchCount, FadeBox=batchCount, FadePeg, FadeBarrel, Faces, FadeFaces=Faces+3, nativeCount=FadeFaces+3, drawCount=nativeCount*2 };
struct MeshLibrary {
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    std::array<DrawRange,batchCount> ranges;
};
constexpr int segments=24;
constexpr float studRadius=.3f,studHeight=.2f,studBevel=.021f;
MeshLibrary makeParts();
}
