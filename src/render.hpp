#pragma once
#include "scene.hpp"
#include "mesh.hpp"
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include "menu.hpp"
#include <wrl/client.h>
#include <string>
#include <filesystem>
#include <atomic>

namespace lw {
using Microsoft::WRL::ComPtr;
struct Readout {
    double fps=0, frame=0, p95=0, cpu=0, gpu=0;
    double physicsMs=0,debtMs=0;
    size_t bodies=0,active=0;
    uint64_t chips=0;
    std::array<float,80> history{};
    uint32_t seed=0;
    bool editing=false,walking=false,locked=false;
    Brush brush;
    std::wstring message;
    bool slow=false,carrying=false;
    int confirm=0;
    bool dirty=true,generating=false,menuDirty=true;
};
class Renderer {
    using Buffer=ComPtr<ID3D11Buffer>;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGISwapChain1> swap;
    ComPtr<IDXGIAdapter3> memoryAdapter;
    ComPtr<ID3D11Texture2D> target,overlay,multisampled,panel;
    ComPtr<ID3D11RenderTargetView> rtv,msView;
    ComPtr<ID3D11DepthStencilView> depth,msDepth;
    ComPtr<ID3D11DepthStencilView> waterDepth,msWaterDepth;
    unsigned samples=1,supported=1;
    Origin mapOrigin{};
    uint32_t mapSeed=0;
    std::atomic_bool wantHorizon=false;
    Buffer horizonVB,horizonIB;
    Buffer makeHorizon(uint32_t,Origin) const;
    ComPtr<ID3D11VertexShader> horizonVS;
    ComPtr<ID3D11PixelShader> horizonPS;
    ComPtr<ID3D11InputLayout> horizonLayout;
    uint64_t uploadedSubmission=0;
    ComPtr<ID3D11ShaderResourceView> vaultMap,vaultTint,wallLut;
    ComPtr<ID3D11PixelShader> oceanPS;
    unsigned chooseAA(unsigned request) const {
        return request>=4 && (supported&4)?4:request>=2 && (supported&2)?2:1;
    }
    void allocateMSAA();
    struct Completion {
        HANDLE done=nullptr;
        ~Completion(){if(done) CloseHandle(done);}
    } completion;
    ComPtr<ID3D11ShaderResourceView> depthRead,msDepthRead;
    ComPtr<ID3D11PixelShader> ghostPS,brushPS,tipsPS;
    ComPtr<ID3D11VertexShader> ghostVS;
    Buffer previewVB,volumeWeights;
    // Once there are many visible bands the input assembler receives one
    // packed address per visible face. Geometry stays resident across frames.
    using Packet=uint32_t;
    struct Allocation { UINT pool,first,count;uint64_t revision,last; };
    struct FaceRun {
        uint64_t revision;
        UINT tag,mask;
        bool operator==(const FaceRun&) const=default;
    };
    struct CommandBatch {
        Buffer buffer;
        std::vector<FaceRun> previous,runs;
        std::vector<UINT> sources;
        UINT count=0,capacity=0;
    };
    struct Pool {
        struct Range {UINT first,count;};
        Buffer buffer;
        ComPtr<ID3D11ShaderResourceView> view;
        std::vector<Range> free;
        std::array<CommandBatch,2> commands;
        UINT capacity=0,live=0;
        uint64_t last=0;
    };
    Buffer packetIB;
    ComPtr<ID3D11VertexShader> packetVS;
    ComPtr<ID3D11InputLayout> packetLayout;
    std::unordered_map<int64_t,Allocation> allocations;
    std::vector<Pool> pools;
    std::vector<Packet> packetList;
    std::vector<PackedBox> boxStaging;
    void preparePackets(const Scene&,Stats&,bool);
    ComPtr<ID3D11InputLayout> volumeLayout;
    ComPtr<ID3D11VertexShader> volumeVS;
    struct Resident {Buffer boxes;uint64_t revision=0,frame=0;UINT capacity=0,offset=0;};
    std::unordered_map<int64_t,Resident> resident;
    uint64_t frame=0,shadeVersion=0;
    std::unordered_map<int,float> shade;
    std::vector<std::array<float,4>> roots;
    ComPtr<ID3D11ShaderResourceView> heightMap,albedo,treeSites,occupied,osd,pattern,panelView;
    ComPtr<ID3D11SamplerState> sampler,repeat;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11DepthStencilState> skyDepth,opaqueDepth;
    ComPtr<ID3D11VertexShader> brickVS,faceVS,compactVS,gridVS,screenVS;
    ComPtr<ID3D11PixelShader> brickPS,pegPS,fadeBoxPS,fadePegPS,cylinderPS,gridPS,opaqueGridPS,plainGridPS,skyPS,hudPS,menuPS;
    ComPtr<ID3D11InputLayout> brickLayout,gridLayout;
    ComPtr<ID3D11PixelShader> upscale;
    ComPtr<ID3D11ShaderResourceView> farColor,farDepth;
    ComPtr<ID3D11RenderTargetView> farTarget;
    ComPtr<ID3D11DepthStencilView> farZ;
    int farWidth=0,farHeight=0;
    void sizeFarLayer(int w,int h);
    Buffer globals,vb,ib,instances,patches,movingVB;
    uint64_t motionRevision=0;
    ComPtr<ID3D11VertexShader> movingVS;
    ComPtr<ID3D11PixelShader> movingPS;
    ComPtr<ID3D11InputLayout> movingLayout;
    std::array<DrawRange,batchCount> procedural;
    std::array<Buffer,levels+1> gridIB,compactIB;
    std::array<UINT,levels+1> gridCount{};
    ComPtr<ID3D11ComputeShader> cullCS;
    Buffer tileBuffer,generated,args;
    ComPtr<ID3D11ShaderResourceView> tileView;
    ComPtr<ID3D11UnorderedAccessView> generatedUAV,argsUAV;
    unsigned capacity=0;
    int indirectMesh=0,indirectRay=0;
    void uploadStuds(const Scene&,const Settings&);
    struct Query {
        Buffer counts;
        bool indirect=false;
        ComPtr<ID3D11Query> disjoint,start,end;
        std::array<ComPtr<ID3D11Query>,passCount-1> marks;
    };
    std::array<Query,8> timers;
    std::array<ComPtr<ID3D11Query>,Sky+1> counters,passed;
    unsigned submitted=0,read=0;
    void readTimers(bool wait);
    void initializeShaders(int probe);
    void initializeMeshes(const World&);
    void updateMenu(const Settings&,float,const Readout&);
    void updateHud(const Scene&,const Settings&,const Stats&,const Readout&,float speed);
    Buffer buffer(UINT size,UINT flags,const void* bytes=nullptr);
    void viewport(int x,int y,int w,int h);
public:
    bool profile=false;
    float benchmarkSeconds=-1;
    std::array<UINT64,Sky+1> vs{},ps{},covered{};
    int width=0,height=0;
    std::string adapter;
    std::vector<double> gpuSamples;
    double latestGpu=0;
    std::array<double,passCount> passMs{};
    double localMiB() const;
    unsigned sampleCount() const { return samples; }
    Renderer(HWND hwnd,int width,int height,const World&,int gpu,int probe,unsigned aa);
    void resize(int w,int h);
    struct Strip {
        ComPtr<ID3D11Texture2D> texture;
        DXGI_FORMAT format;
        UINT mip,x,z;
    };
    struct Upload {
        std::vector<Strip> strips;
        ComPtr<ID3D11ShaderResourceView> tint;
        Buffer horizon;
        void clear() {strips.clear();tint.Reset();horizon.Reset();}
    };
    ComPtr<ID3D11ShaderResourceView> makeTint(const World&) const;
    void stageWorld(const World&,Origin previous,Upload&) const;
    void uploadWorld(const World& world,const Upload* prepared=nullptr);
    void draw(Scene&,const Camera&,const Settings&,Readout&,float speed);
    void addIndirectStats(Stats&) const;
    void present(bool vsync);
    void finish();
    void save(const std::filesystem::path&);
};
}
