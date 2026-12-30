# Execute the actual vaultVertex and cavityDye bodies in a compute harness.
# Replace only the resources, camera setup and output signature.
from pathlib import Path
src=Path('src/scene.hlsl').read_text()
a=src[src.index('int2 address'):src.index('Texture2D<float> heights')]
b=src[src.index('struct GridOut'):src.index('// The four corners of each terrace')]
b=b.replace('heights.Load','readHeight').replace('vaultMap.Load','readVault').replace('vaultTint.Load','readTint')
print('''
RWStructuredBuffer<uint> data:register(u0);
static float4 options=float4(0,2560,1920,1080);
static float4 atlas=float4(2240,320,0,0);
static float4 selectedEye;
static float4x4 vp;
uint offset(int level){return level==0?0:level==1?6553600:level==2?8192000:level==3?8601600:8704000;}
float readHeight(int3 p){return data[offset(p.z)+p.x+p.y*(2560>>p.z)]/65535.;}
int2 readVault(int3 p){uint x=data[8729600+p.y*1280+p.x];return int2(x&65535,x>>16);}
uint2 readTint(int3 p){uint k=10368000+2*(p.y*1024+p.x);return uint2(data[k],data[k+1]);}
''')
print(a+b)
print('''
[numthreads(64,1,1)]
void ProbeCS(uint id:SV_DispatchThreadID) {
    uint i=13644800+id*16;
    float4 patch=asfloat(uint4(data[i],data[i+1],data[i+2],0));
    selectedEye=asfloat(uint4(data[i+4],data[i+5],data[i+6],0));
    GridOut r=vaultVertex(data[i+7],patch,asfloat(data[i+3]),data[i+8]!=0);
    data[i+9]=asuint(r.world.x);
    data[i+10]=asuint(r.world.y);
    data[i+11]=asuint(r.world.z);
    data[i+12]=asuint(r.normal.y);
    data[i+13]=r.material;
    data[i+14]=cavityDye(r.material,r.liningCell);
    // Verify the new 4x4 layout against the unsplit 8x8 reference,
    // including its original external skirt and internal wall decisions.
    uint code=uint(-patch.z),checks=0;
    if(code&128u) {
        uint stride=code&31u,n=4u/stride;
        bool compact=data[i+8]!=0;
        uint width=compact?8u:12u;
        uint local=data[i+7]/width;
        uint2 offset=uint2(patch.xy+1280.)&7u;
        uint2 xy=offset/stride+uint2(local%n,local/n);
        float4 parent=float4(patch.xy-offset,patch.z+128.,0.);
        uint base=(xy.y*2u*n+xy.x)*width;
        for(uint k=4u+data[i+7]%width;k<width;k+=4u) {
            GridOut child=vaultVertex(local*width+k,patch,asfloat(data[i+3]),compact);
            GridOut full=vaultVertex(base+k,parent,asfloat(data[i+3]),compact);
            if(any(child.world!=full.world) || any(child.normal!=full.normal) ||
               any(child.level!=full.level) || any(child.liningCell!=full.liningCell) ||
               child.material!=3u || child.material!=full.material ||
               cavityDye(child.material,child.liningCell)!=cavityDye(full.material,full.liningCell))
                checks|=0x80000000u;
            ++checks;
        }
    }
    data[i+15]=checks;
}
''')
