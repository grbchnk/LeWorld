#include "forms.hpp"
#include "generator.hpp"
#include "render.hpp"
#include <bit>
#include <dxgi1_3.h>
#include <d3dcompiler.h>
#include <d3d11_3.h>
#include <wincodec.h>
#include <format>
#include <chrono>
#include <cfloat>
#include <cstring>
#include <stdexcept>

namespace lw {
namespace {
using menu::hudW;
using menu::hudH;
constexpr unsigned patternSize=64;
auto makePattern() {
    // RG = rim slopes, B = occlusion under a solid stud, A = occlusion
    // including the cap when the whole stud is represented by the material.
    // Rebuild this 16 KiB tile when the sun direction changes.
    std::array<uint32_t,patternSize*patternSize> pixels{};
    auto byte=[](float v){return unsigned(std::clamp(v,0.f,1.f)*255+.5f);};
    for(unsigned z=0;z<patternSize;++z) for(unsigned x=0;x<patternSize;++x) {
        float a=(x+.5f)/patternSize-.5f,b=(z+.5f)/patternSize-.5f;
        float r=std::hypot(a,b);
        float ring=std::max(0.f,1.f-std::abs(r-.288f)/.065f);
        float cap=std::clamp((.309f-r)*40.f,0.f,1.f);
        float contact=std::clamp((.408f-r)*7.5f,0.f,1.f);
        float cast=std::clamp((.345f-std::hypot(a-.10435f,b+.10435f))*12.f,0.f,1.f);
        float shadow=1-.14f*contact-.225f*cast;
        pixels[z*patternSize+x]=byte(.5f+a*ring*1.25f) | (byte(.5f+b*ring*1.25f)<<8) |
                                (byte(shadow)<<16) | (byte(shadow+(1-shadow)*cap)<<24);
    }
    return pixels;
}
void check(HRESULT hr,const char* operation) {
    if(FAILED(hr)) throw std::runtime_error(std::format("{} failed (0x{:08X})",operation,unsigned(hr)));
}
#define DX(call) check((call),#call)
ComPtr<ID3DBlob> compile(const char* name,const char* target,int probe=0) {
    auto handle=FindResourceW(nullptr,MAKEINTRESOURCEW(101),RT_RCDATA);
    auto src=LockResource(LoadResource(nullptr,handle));
    ComPtr<ID3DBlob> binary,error;
    auto flag=std::to_string(probe);
    D3D_SHADER_MACRO defs[]={{"PROBE",flag.c_str()},{nullptr,nullptr}};
    HRESULT result=D3DCompile(src,SizeofResource(nullptr,handle),"scene.hlsl",defs,nullptr,name,target,
        D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&binary,&error);
    if(FAILED(result) && error) throw std::runtime_error(static_cast<const char*>(error->GetBufferPointer()));
    check(result,name);
    return binary;
}
} // namespace

Renderer::Renderer(HWND window,int w,int h,const World& world,int gpu,int probe,unsigned aa) {
    ComPtr<IDXGIFactory2> factory;
    DX(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    ComPtr<IDXGIAdapter1> selected;
    DXGI_ADAPTER_DESC1 best{};
    for(UINT index=0;;++index) {
        ComPtr<IDXGIAdapter1> a;
        auto hr=factory->EnumAdapters1(index,&a);
        if(hr==DXGI_ERROR_NOT_FOUND) break;
        DX(hr);
        DXGI_ADAPTER_DESC1 desc{};
        DX(a->GetDesc1(&desc));
        if(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        if(gpu>=0 && index!=UINT(gpu)) continue;
        if(!selected || desc.DedicatedVideoMemory>best.DedicatedVideoMemory) {
            best=desc;
            selected=a;
        }
    }
    if(!selected) throw std::runtime_error("No hardware DXGI adapter available. Check --gpu.");
    char name[256]{};
    WideCharToMultiByte(CP_UTF8,0,best.Description,-1,name,sizeof(name),nullptr,nullptr);
    adapter=name;
    selected.As(&memoryAdapter);
    D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
    DX(D3D11CreateDevice(selected.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,&level,1,D3D11_SDK_VERSION,
                         &device,nullptr,&ctx));
    for(unsigned n:{4u,2u}) {
        UINT color=0,z=0;
        DX(device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM,n,&color));
        DX(device->CheckMultisampleQualityLevels(DXGI_FORMAT_D32_FLOAT,n,&z));
        if(color && z) supported|=n;
    }
    samples=chooseAA(aa);
    if(window) {
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width=w;desc.Height=h;
        desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count=1;
        desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount=2;
        desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
        DX(factory->CreateSwapChainForHwnd(device.Get(),window,&desc,nullptr,nullptr,&swap));
        DX(factory->MakeWindowAssociation(window,DXGI_MWA_NO_ALT_ENTER));
        ComPtr<IDXGIDevice1> dxgi;
        DX(device.As(&dxgi));
        DX(dxgi->SetMaximumFrameLatency(2));
    }
    resize(w,h);
    initializeShaders(probe);
    initializeMeshes(world);
    for(auto& timer:timers) {
        D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
        DX(device->CreateQuery(&q,&timer.disjoint));
        q.Query=D3D11_QUERY_TIMESTAMP;
        DX(device->CreateQuery(&q,&timer.start));
        DX(device->CreateQuery(&q,&timer.end));
        if(!swap) for(auto& mark:timer.marks) DX(device->CreateQuery(&q,&mark));
    }
}

double Renderer::localMiB() const {
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if(!memoryAdapter || FAILED(memoryAdapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info)))
        return -1;
    return double(info.CurrentUsage)/1048576;
}

void Renderer::resize(int w,int h) {
    if(width==w && height==h) return;
    if(w<=0 || h<=0) return;
    ctx->OMSetRenderTargets(0,nullptr,nullptr);
    rtv.Reset();target.Reset();depth.Reset();depthRead.Reset();waterDepth.Reset();msWaterDepth.Reset();
    multisampled.Reset();msView.Reset();msDepth.Reset();msDepthRead.Reset();
    width=w;height=h;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=w; desc.Height=h;
    desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
    if(swap) {
        DX(swap->ResizeBuffers(0,w,h,DXGI_FORMAT_UNKNOWN,0));
        DX(swap->GetBuffer(0,IID_PPV_ARGS(&target)));
    } else {
        desc.BindFlags=D3D11_BIND_RENDER_TARGET;
        desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        DX(device->CreateTexture2D(&desc,nullptr,&target));
    }
    DX(device->CreateRenderTargetView(target.Get(),nullptr,&rtv));
    desc.Format=DXGI_FORMAT_R32_TYPELESS;
    desc.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
    auto createDepth=[&](auto& dsv) {
        ComPtr<ID3D11Texture2D> texture;
        DX(device->CreateTexture2D(&desc,nullptr,&texture));
        D3D11_DEPTH_STENCIL_VIEW_DESC ds{};
        ds.Format=DXGI_FORMAT_D32_FLOAT;ds.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        DX(device->CreateDepthStencilView(texture.Get(),&ds,&dsv));
        ds.Flags=D3D11_DSV_READ_ONLY_DEPTH;
        DX(device->CreateDepthStencilView(texture.Get(),&ds,&waterDepth));
        D3D11_SHADER_RESOURCE_VIEW_DESC sr{};
        sr.Format=DXGI_FORMAT_R32_FLOAT;sr.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;sr.Texture2D.MipLevels=1;
        DX(device->CreateShaderResourceView(texture.Get(),&sr,&depthRead));
    };
    createDepth(depth);
    allocateMSAA();
}

void Renderer::allocateMSAA() {
    ctx->OMSetRenderTargets(0,nullptr,nullptr);
    msWaterDepth.Reset();
    multisampled.Reset();msView.Reset();msDepth.Reset();msDepthRead.Reset();
    if(samples>1) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.MipLevels=desc.ArraySize=1;
        desc.Width=width;desc.Height=height;
        desc.SampleDesc.Count=samples;
        desc.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        desc.Format=DXGI_FORMAT_R32_TYPELESS;
        ComPtr<ID3D11Texture2D> texture;
        DX(device->CreateTexture2D(&desc,nullptr,&texture));
        D3D11_DEPTH_STENCIL_VIEW_DESC ds{};
        ds.Format=DXGI_FORMAT_D32_FLOAT;ds.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2DMS;
        DX(device->CreateDepthStencilView(texture.Get(),&ds,&msDepth));
        ds.Flags=D3D11_DSV_READ_ONLY_DEPTH;
        DX(device->CreateDepthStencilView(texture.Get(),&ds,&msWaterDepth));
        D3D11_SHADER_RESOURCE_VIEW_DESC sr{};
        sr.Format=DXGI_FORMAT_R32_FLOAT;sr.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2DMS;
        DX(device->CreateShaderResourceView(texture.Get(),&sr,&msDepthRead));
        desc.BindFlags=D3D11_BIND_RENDER_TARGET;
        desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        DX(device->CreateTexture2D(&desc,nullptr,&multisampled));
        DX(device->CreateRenderTargetView(multisampled.Get(),nullptr,&msView));
    }
}

void Renderer::sizeFarLayer(int fw,int fh) {
    if(fw==farWidth && fh==farHeight) return;
    farColor.Reset();farTarget.Reset();farDepth.Reset();farZ.Reset();
    farWidth=fw;farHeight=fh;
    if(!fw || !fh) return;
    D3D11_TEXTURE2D_DESC tex{};
    tex.Width=fw;tex.Height=fh;tex.ArraySize=tex.MipLevels=tex.SampleDesc.Count=1;
    tex.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    tex.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> t;
    DX(device->CreateTexture2D(&tex,nullptr,&t));
    DX(device->CreateRenderTargetView(t.Get(),nullptr,&farTarget));
    DX(device->CreateShaderResourceView(t.Get(),nullptr,&farColor));
    tex.Format=DXGI_FORMAT_R32_TYPELESS;
    tex.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
    t.Reset();
    DX(device->CreateTexture2D(&tex,nullptr,&t));
    D3D11_DEPTH_STENCIL_VIEW_DESC z{};
    z.Format=DXGI_FORMAT_D32_FLOAT;z.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    DX(device->CreateDepthStencilView(t.Get(),&z,&farZ));
    D3D11_SHADER_RESOURCE_VIEW_DESC r{};
    r.Format=DXGI_FORMAT_R32_FLOAT;r.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;r.Texture2D.MipLevels=1;
    DX(device->CreateShaderResourceView(t.Get(),&r,&farDepth));
}

void Renderer::initializeShaders(int probe) {
    auto vertex=[&](const char* entry,auto& shader) {
        auto b=compile(entry,"vs_5_0");
        DX(device->CreateVertexShader(b->GetBufferPointer(),b->GetBufferSize(),nullptr,&shader));
        return b;
    };
    auto pixel=[&](const char* entry,auto& shader) {
        auto b=compile(entry,"ps_5_0",probe);
        DX(device->CreatePixelShader(b->GetBufferPointer(),b->GetBufferSize(),nullptr,&shader));
    };
    auto cs=compile("CullCS","cs_5_0");
    DX(device->CreateComputeShader(cs->GetBufferPointer(),cs->GetBufferSize(),nullptr,&cullCS));
    auto v=vertex("BrickVS",brickVS);
    constexpr auto perV=D3D11_INPUT_PER_VERTEX_DATA,perI=D3D11_INPUT_PER_INSTANCE_DATA;
    auto horizon=vertex("HorizonVS",horizonVS);
    D3D11_INPUT_ELEMENT_DESC terrain[]={
        {"POSITION",0,DXGI_FORMAT_R32_FLOAT,0,0,perV,0},
        {"COLOR",0,DXGI_FORMAT_R8G8B8A8_UNORM,0,4,perV,0}};
    DX(device->CreateInputLayout(terrain,2,horizon->GetBufferPointer(),horizon->GetBufferSize(),&horizonLayout));
    pixel("HorizonPS",horizonPS);
    D3D11_INPUT_ELEMENT_DESC format[]={
        {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,perV,0},
        {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,perV,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32_FLOAT,0,24,perV,0},
        {"ORIGIN",0,DXGI_FORMAT_R32G32B32_FLOAT,1,0,perI,1},
        {"COLOR",0,DXGI_FORMAT_R8G8B8A8_UNORM,1,12,perI,1},
        {"SIZE",0,DXGI_FORMAT_R32G32B32A32_FLOAT,1,16,perI,1}
    };
    DX(device->CreateInputLayout(format,UINT(std::size(format)),v->GetBufferPointer(),v->GetBufferSize(),&brickLayout));
    auto motion=vertex("MovingVS",movingVS);
    D3D11_INPUT_ELEMENT_DESC mf[]={format[0],format[1],format[2],format[3],format[4],format[5],
        {"ROTATION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,1,32,perI,1}};
    DX(device->CreateInputLayout(mf,UINT(std::size(mf)),motion->GetBufferPointer(),motion->GetBufferSize(),&movingLayout));
    pixel("MovingPS",movingPS);
    pixel("TipsPS",tipsPS);
    vertex("GhostVS",ghostVS);pixel("GhostPS",ghostPS);pixel("BrushPS",brushPS);
    vertex("FaceVS",faceVS);
    auto vol=vertex("VolumeVS",volumeVS);
    D3D11_INPUT_ELEMENT_DESC vf[]={format[0],format[1],format[2],format[3],format[4],format[5],
        {"VOLUME",0,DXGI_FORMAT_R32G32_FLOAT,2,0,perI,1}};
    DX(device->CreateInputLayout(vf,UINT(std::size(vf)),vol->GetBufferPointer(),vol->GetBufferSize(),&volumeLayout));
    auto packed=vertex("PacketVS",packetVS);
    D3D11_INPUT_ELEMENT_DESC packetFormat={"BLOCKDATA",0,DXGI_FORMAT_R32G32B32A32_UINT,1,0,perI,1};
    DX(device->CreateInputLayout(&packetFormat,1,packed->GetBufferPointer(),packed->GetBufferSize(),&packetLayout));
    vertex("CompactVS",compactVS);
    auto g=vertex("GridVS",gridVS);
    D3D11_INPUT_ELEMENT_DESC patch[]={
        {"PATCHDATA",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,perI,1},
        {"MORPH",0,DXGI_FORMAT_R32_FLOAT,0,16,perI,1}
    };
    DX(device->CreateInputLayout(patch,2,g->GetBufferPointer(),g->GetBufferSize(),&gridLayout));
    vertex("ScreenVS",screenVS);
    pixel("BrickPS",brickPS);pixel("CylinderPS",cylinderPS);pixel("PegPS",pegPS);
    pixel("FadeBoxPS",fadeBoxPS);pixel("FadePegPS",fadePegPS); pixel("GridPS",gridPS); pixel("OpaqueGridPS",opaqueGridPS);
    pixel("PlainGridPS",plainGridPS);
    pixel("UpscalePS",upscale); pixel("SkyPS",skyPS); pixel("OceanPS",oceanPS); pixel("HudPS",hudPS); pixel("MenuPS",menuPS);
    D3D11_SAMPLER_DESC samp{};
    samp.AddressU=samp.AddressV=samp.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samp.MaxLOD=FLT_MAX;
    DX(device->CreateSamplerState(&samp,&sampler));
    samp.AddressU=samp.AddressV=samp.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
    samp.Filter=D3D11_FILTER_ANISOTROPIC;
    samp.MaxAnisotropy=4;
    DX(device->CreateSamplerState(&samp,&repeat));
    D3D11_DEPTH_STENCIL_DESC depthState{};
    depthState.DepthEnable=TRUE;
    // Reversed Z retains depth precision on the far terraces.
    depthState.DepthFunc=D3D11_COMPARISON_GREATER;
    depthState.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
    DX(device->CreateDepthStencilState(&depthState,&opaqueDepth));
    depthState.DepthFunc=D3D11_COMPARISON_GREATER_EQUAL;
    depthState.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
    DX(device->CreateDepthStencilState(&depthState,&skyDepth));
    D3D11_BLEND_DESC bs{};
    auto& rt=bs.RenderTarget[0];
    rt.BlendEnable=TRUE;
    rt.SrcBlend=D3D11_BLEND_SRC_ALPHA; rt.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOp=rt.BlendOpAlpha=D3D11_BLEND_OP_ADD;
    rt.SrcBlendAlpha=D3D11_BLEND_ONE;rt.DestBlendAlpha=D3D11_BLEND_ZERO;
    rt.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    DX(device->CreateBlendState(&bs,&blend));
}

Renderer::Buffer Renderer::buffer(UINT bytes,UINT bind,const void* data) {
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth=bytes; desc.BindFlags=bind;
    desc.Usage=data?D3D11_USAGE_IMMUTABLE:D3D11_USAGE_DYNAMIC;
    desc.CPUAccessFlags=data?0:D3D11_CPU_ACCESS_WRITE;
    Buffer b;
    D3D11_SUBRESOURCE_DATA init{data,0,0};
    DX(device->CreateBuffer(&desc,data?&init:nullptr,&b));
    return b;
}

void Renderer::initializeMeshes(const World& world) {
    constexpr auto vertex=D3D11_BIND_VERTEX_BUFFER,index=D3D11_BIND_INDEX_BUFFER;
    previewVB=buffer(300*sizeof(Instance),D3D11_BIND_VERTEX_BUFFER);
    volumeWeights=buffer(4096,vertex);
    uint16_t indices[24];
    int at=0;
    for(int q=0;q<4;++q) for(int j:{0,1,2,0,2,3}) indices[at++]=uint16_t(q*4+j);
    packetIB=buffer(sizeof(indices),index,indices);
    globals=buffer(192,D3D11_BIND_CONSTANT_BUFFER);
    auto mesh=makeParts();
    procedural=mesh.ranges;
    vb=buffer(UINT(mesh.vertices.size()*sizeof(Vertex)),vertex,mesh.vertices.data());
    ib=buffer(UINT(mesh.indices.size()*2),index,mesh.indices.data());
    movingVB=buffer(4096,vertex);
    instances=buffer(65536*sizeof(Instance),vertex);
    patches=buffer(tiles*tiles*sizeof(Patch),vertex);
    std::vector<uint16_t> idx;
    for(int lod=0;lod<=levels;++lod) {
        idx.clear();
        int n=tileSize>>lod;
        for(int face=0;face<n*n*3;++face)
            for(int i:{0,1,2,0,2,3}) idx.push_back(uint16_t(face*4+i));
        gridCount[lod]=UINT(idx.size());
        gridIB[lod]=buffer(gridCount[lod]*2,index,idx.data());
        idx.clear();
        // The leading vertex gives the flat normal. Wall tops reuse the
        // actual top corners; only the four lower endpoints are unique.
        for(int cell=0;cell<n*n;++cell)
            for(int i:{0,1,2,0,2,3, 4,3,2,4,2,5, 6,2,1,6,1,7})
                idx.push_back(uint16_t(cell*8+i));
        compactIB[lod]=buffer(gridCount[lod]*2,index,idx.data());
    }
    uploadWorld(world);
    D3D11_TEXTURE2D_DESC tex{};
    tex.ArraySize=tex.SampleDesc.Count=1;
    tex.Width=hudW;tex.Height=hudH;
    tex.MipLevels=1;tex.MiscFlags=0;
    tex.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    tex.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    DX(device->CreateTexture2D(&tex,nullptr,&overlay));
    DX(device->CreateShaderResourceView(overlay.Get(),nullptr,&osd));
    tex.Width=menu::width;tex.Height=menu::height;
    DX(device->CreateTexture2D(&tex,nullptr,&panel));
    DX(device->CreateShaderResourceView(panel.Get(),nullptr,&panelView));
}

// Resource creation is thread-safe on ID3D11Device. The immediate context
// is used only after publication. Stage only texels outside the old window.
template<class F> static void eachStrip(const World& world,Origin previous,F emit) {
    int dx=int(world.origin.x-previous.x),dz=int(world.origin.z-previous.z);
    auto stage=[&](DXGI_FORMAT format,int shift,int mips) {
        for(int level=0;level<mips;++level) {
            int scale=1<<(level+shift),size=span/scale;
            int x0=int((world.origin.x%span+span)%span)/scale;
            int z0=int((world.origin.z%span+span)%span)/scale;
            auto rect=[&](int a,int b,int A,int B) {
                for(int z=b;z<B;) {
                    int j=(z0+z)%size,h=std::min(B-z,size-j);
                    for(int x=a;x<A;) {
                        int i=(x0+x)%size,w=std::min(A-x,size-i);
                        auto create=[&](const auto& data){
                            D3D11_SUBRESOURCE_DATA src{data.data()+z*size+x,UINT(size*sizeof(data[0])),0};
                            emit(format,UINT(level),D3D11_BOX{UINT(i),UINT(j),0,UINT(i+w),UINT(j+h),1},src);
                        };
                        if(format==DXGI_FORMAT_R8_UINT) create(world.construction.covered);
                        else if(format==DXGI_FORMAT_R16_UNORM) create(level?world.construction.surfaceMips[level-1]:world.heights);
                        else if(format==DXGI_FORMAT_R16G16_SINT) create(world.vaults);
                        else create(world.colors);
                        x+=w;
                    }
                    z+=h;
                }
            };
            int left=std::max(0,-dx/scale),right=std::min(size,size-dx/scale);
            int back=std::max(0,-dz/scale),front=std::min(size,size-dz/scale);
            rect(0,0,left,size);rect(right,0,size,size);
            rect(left,0,right,back);rect(left,front,right,size);
        }
    };
    stage(DXGI_FORMAT_R8_UINT,0,1);
    stage(DXGI_FORMAT_R16_UNORM,0,levels);
    stage(DXGI_FORMAT_R16G16_SINT,1,1);
    stage(DXGI_FORMAT_R8G8B8A8_UNORM,0,1);
}
// Build a compact read-only atlas on the same worker as the border strips.
// The active renderer keeps the old view until the whole window is ready.
ComPtr<ID3D11ShaderResourceView> Renderer::makeTint(const World& world) const {
    const auto atlas=world.tintAtlas();
    D3D11_TEXTURE2D_DESC tex{};
    tex.Width=World::atlasWidth;tex.Height=UINT(atlas.size()/tex.Width);
    tex.MipLevels=tex.ArraySize=tex.SampleDesc.Count=1;
    tex.Format=DXGI_FORMAT_R32G32_UINT;tex.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    tex.Usage=D3D11_USAGE_IMMUTABLE;
    D3D11_SUBRESOURCE_DATA data{atlas.data(),UINT(tex.Width*sizeof(VaultTint)),0};
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    DX(device->CreateTexture2D(&tex,&data,&texture));
    DX(device->CreateShaderResourceView(texture.Get(),nullptr,&view));
    return view;
}
namespace {
// 32-stud world-aligned samples. Reserve the entire prefetch margin so the
// outermost visible vertex stays covered even immediately before a rebase.
constexpr int horizonPitch=32,horizonSide=213,horizonCells=horizonSide-1;
static_assert(horizonCells/2*horizonPitch>=maxView+half-localRange-32);
static_assert(horizonSide*horizonSide<65536 && shiftSize%horizonPitch==0);
struct HorizonVertex {float height;uint32_t color;};
}
Renderer::Buffer Renderer::makeHorizon(uint32_t seed,Origin origin) const {
    std::vector<HorizonVertex> data;
    data.reserve(horizonSide*horizonSide);
    for(int z=-horizonCells/2;z<=horizonCells/2;++z)
    for(int x=-horizonCells/2;x<=horizonCells/2;++x){
        auto c=terrain::sample(origin.x+x*horizonPitch+1,origin.z+z*horizonPitch+1,seed).cell;
        data.push_back({c.height(),c.color|0xff000000u});
    }
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth=UINT(data.size()*sizeof(HorizonVertex));
    desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;desc.Usage=D3D11_USAGE_IMMUTABLE;
    D3D11_SUBRESOURCE_DATA init{data.data(),0,0};
    Buffer output;
    DX(device->CreateBuffer(&desc,&init,&output));
    return output;
}
void Renderer::stageWorld(const World& world,Origin previous,Upload& output) const {
    if(wantHorizon.load())output.horizon=makeHorizon(world.seedValue(),world.origin);
    output.tint=makeTint(world);
    eachStrip(world,previous,[&](DXGI_FORMAT fmt,UINT level,D3D11_BOX area,D3D11_SUBRESOURCE_DATA src) {
        Strip strip{{},fmt,level,area.left,area.top};
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=area.right-area.left;desc.Height=area.bottom-area.top;desc.Format=fmt;
        desc.ArraySize=desc.SampleDesc.Count=desc.MipLevels=1;
        DX(device->CreateTexture2D(&desc,&src,&strip.texture));
        output.strips.push_back(std::move(strip));
    });
}
void Renderer::uploadWorld(const World& world,const Upload* prepared) {
    mapOrigin=world.origin;uploadedSubmission=0;
    mapSeed=world.seedValue();
    horizonVB=prepared?prepared->horizon:nullptr;
    // One texel per plot, queried only in the contact shading radius.
    static_assert(treeCell==20);
    roots.clear();shade.clear();shadeVersion=0;resident.clear();allocations.clear();pools.clear();
    roots.reserve(world.construction.sites.size());
    for(const auto& site:world.construction.sites) {
        const auto& root=world.construction.models[site.model].parts.bricks.front();
        roots.push_back({site.x+root.x+.5f*root.width(),site.z+root.z+.5f*root.length(),
                         site.base*plate,world.construction.models[site.model].height<=24?0.f:float(site.threshold)});
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=desc.Height=treeCells;
    desc.ArraySize=desc.SampleDesc.Count=desc.MipLevels=1;
    desc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    desc.Usage=D3D11_USAGE_DEFAULT;
    D3D11_SUBRESOURCE_DATA dataRoots{roots.data(),UINT(treeCells*sizeof(roots[0])),0};
    if(!treeSites) {
        ComPtr<ID3D11Texture2D> textureRoots;
        DX(device->CreateTexture2D(&desc,&dataRoots,&textureRoots));
        DX(device->CreateShaderResourceView(textureRoots.Get(),nullptr,&treeSites));
    } else {
        ComPtr<ID3D11Resource> targetRoots;
        treeSites->GetResource(&targetRoots);
        ctx->UpdateSubresource(targetRoots.Get(),0,nullptr,roots.data(),dataRoots.SysMemPitch,0);
    }
    // Toroidal texture storage. Split the new border at the wrap point,
    // leaving the (much larger) visible overlap resident on the GPU.
    auto upload=[&](auto& view,DXGI_FORMAT format,int shift,int mips,bool filtered=false) {
        int n=span>>shift;
        if(!view) {
            D3D11_TEXTURE2D_DESC tex{};
            tex.Width=tex.Height=n;
            tex.MipLevels=mips;tex.ArraySize=tex.SampleDesc.Count=1;
            tex.Format=format;tex.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            if(filtered) {tex.BindFlags|=D3D11_BIND_RENDER_TARGET;tex.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;}
            ComPtr<ID3D11Texture2D> texture;
            DX(device->CreateTexture2D(&tex,nullptr,&texture));
            DX(device->CreateShaderResourceView(texture.Get(),nullptr,&view));
        }
    };
    upload(occupied,DXGI_FORMAT_R8_UINT,0,1);
    upload(heightMap,DXGI_FORMAT_R16_UNORM,0,levels);
    upload(vaultMap,DXGI_FORMAT_R16G16_SINT,1,1);
    vaultTint=prepared?prepared->tint:makeTint(world);
    upload(albedo,DXGI_FORMAT_R8G8B8A8_UNORM,0,7,true);
    auto destination=[&](DXGI_FORMAT fmt) {
        auto& view=fmt==DXGI_FORMAT_R8_UINT?occupied:fmt==DXGI_FORMAT_R16_UNORM?heightMap:
            fmt==DXGI_FORMAT_R16G16_SINT?vaultMap:albedo;
        ComPtr<ID3D11Resource> targetMap;
        view->GetResource(&targetMap);
        return targetMap;
    };
    if(prepared) {
        for(auto& strip:prepared->strips)
            ctx->CopySubresourceRegion(destination(strip.format).Get(),strip.mip,strip.x,strip.z,0,strip.texture.Get(),0,nullptr);
    } else {
        // At launch or on seed replacement the CPU arrays already contain
        // every texel. Avoid holding a second entire map in video memory.
        eachStrip(world,{world.origin.x-span,world.origin.z-span},
            [&](DXGI_FORMAT fmt,UINT level,D3D11_BOX area,D3D11_SUBRESOURCE_DATA src) {
                ctx->UpdateSubresource(destination(fmt).Get(),level,&area,src.pSysMem,src.SysMemPitch,0);
            });
    }
    ctx->GenerateMips(albedo.Get());
    if(!wallLut) {
        // Material code along X, depth in plates along Y. The second half
        // represents thin caps. Alpha zero selects the exact surface paint.
        std::array<uint32_t,64*128> lut{};
        for(int row=0;row<128;row++)for(unsigned code=0;code<64;code++){
            int cover=(code&32)?(row>=64?1:3):0;
            int below=(row&63)-cover;
            if(below<0 || (!cover && below<3))continue;
            int courseDepth=below/3*3;
            unsigned dye=code&15u;
            // Already-buried owner colours can be shared across a ledge.
            unsigned biome=dye==13?Grass:dye>=14?Mesa:dye==12?Rock:dye;
            if(courseDepth>4)dye=terrain::wallDye(biome,courseDepth);
            auto rgb=terrain::tint(terrain::wallColor(dye),(code&16)?.945f:1.055f);
            lut[row*64+code]=rgb|(courseDepth>12?0xbf000000u:0xff000000u);
        }
        D3D11_TEXTURE2D_DESC tex{};
        tex.Width=64;tex.Height=128;tex.MipLevels=tex.ArraySize=tex.SampleDesc.Count=1;
        tex.BindFlags=D3D11_BIND_SHADER_RESOURCE;tex.Usage=D3D11_USAGE_IMMUTABLE;
        tex.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        D3D11_SUBRESOURCE_DATA src{lut.data(),64*4,0};
        ComPtr<ID3D11Texture2D> texture;
        DX(device->CreateTexture2D(&tex,&src,&texture));
        DX(device->CreateShaderResourceView(texture.Get(),nullptr,&wallLut));
    }
    if(!pattern) {
        D3D11_TEXTURE2D_DESC tex{};
        tex.ArraySize=tex.SampleDesc.Count=1;tex.Width=tex.Height=patternSize;
        tex.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        tex.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
        tex.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        ComPtr<ID3D11Texture2D> texture;
        DX(device->CreateTexture2D(&tex,nullptr,&texture));
        ctx->UpdateSubresource(texture.Get(),0,nullptr,makePattern().data(),patternSize*4,0);
        DX(device->CreateShaderResourceView(texture.Get(),nullptr,&pattern));
        ctx->GenerateMips(pattern.Get());
    }
}

void Renderer::viewport(int x,int y,int w,int h) {
    D3D11_VIEWPORT v{float(x),float(y),float(w),float(h),0,1};
    ctx->RSSetViewports(1,&v);
}

void Renderer::uploadStuds(const Scene& scene,const Settings& settings) {
    const UINT tilesCount=UINT(scene.studTiles.size());
    if(!tilesCount) return;
    if(!tileBuffer) {
        tileBuffer=buffer(tiles*tiles*8,D3D11_BIND_SHADER_RESOURCE);
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format=DXGI_FORMAT_R32G32_FLOAT;
        view.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
        view.Buffer.NumElements=tiles*tiles;
        DX(device->CreateShaderResourceView(tileBuffer.Get(),&view,&tileView));
    }
    auto output=[&](Buffer& b,auto& uav,UINT bytes,bool indirect){
        uav.Reset();b.Reset();
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=bytes;
        desc.BindFlags=D3D11_BIND_UNORDERED_ACCESS|(indirect?0:D3D11_BIND_VERTEX_BUFFER);
        if(indirect) desc.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
        DX(device->CreateBuffer(&desc,nullptr,&b));
        D3D11_UNORDERED_ACCESS_VIEW_DESC view{};
        view.Format=indirect?DXGI_FORMAT_R32_UINT:DXGI_FORMAT_R32G32B32A32_UINT;
        view.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
        view.Buffer.NumElements=bytes/(indirect?4:16);
        DX(device->CreateUnorderedAccessView(b.Get(),&view,&uav));
    };
    if(!args) output(args,argsUAV,60,true);
    const UINT mesh=studBufferLayout(tilesCount,height*.8660254f,lodScales[settings.quality]);
    const UINT required=2*mesh+tilesCount*tileSize*tileSize;
    if(required>capacity) {
        capacity=((required+8191)/8192)*8192;
        output(generated,generatedUAV,UINT(capacity*sizeof(Instance)),false);
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    DX(ctx->Map(tileBuffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped));
    memcpy(mapped.pData,scene.studTiles.data(),8*tilesCount);
    ctx->Unmap(tileBuffer.Get(),0);
    D3D11_DRAW_INDEXED_INSTANCED_INDIRECT_ARGS commands[3]{};
    for(UINT i=0;i<3;++i) {
        auto r=procedural[i==2?Cylinder:Peg];
        commands[i]={r.count,0,r.first,0,i*mesh};
    }
    ctx->UpdateSubresource(args.Get(),0,nullptr,commands,0,0);
}
void Renderer::addIndirectStats(Stats& st) const {
    st.passTris[PolygonStuds]+=indirectMesh;
    st.passTris[RayStuds]+=indirectRay;
    st.triangles+=indirectMesh+indirectRay;
}

void Renderer::readTimers(bool wait) {
    while(read<submitted) {
        Query& t=timers[read%timers.size()];
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT freq{};
        UINT64 a=0,b=0;
        auto get=[&](ID3D11Query* q,auto& out){
            for(;;) {
                HRESULT hr=ctx->GetData(q,&out,sizeof(out),D3D11_ASYNC_GETDATA_DONOTFLUSH);
                DX(hr);
                if(hr==S_OK) return true;
                if(!wait) return false;
                SwitchToThread();
            }
        };
        if(!get(t.disjoint.Get(),freq) || !get(t.start.Get(),a) || !get(t.end.Get(),b)) return;
        std::array<UINT64,passCount> stamp{};
        stamp.back()=b;
        if(!swap) for(int i=0;i<passCount-1;++i) if(!get(t.marks[i].Get(),stamp[i])) return;
        if(!swap) indirectMesh=indirectRay=0;
        if(t.indirect) {
            D3D11_MAPPED_SUBRESOURCE m{};
            // Copy precedes the end stamp. Statistics never feed the draw.
            auto ready=ctx->Map(t.counts.Get(),0,D3D11_MAP_READ,swap?D3D11_MAP_FLAG_DO_NOT_WAIT:0,&m);
            if(ready==DXGI_ERROR_WAS_STILL_DRAWING) return;
            DX(ready);
            auto counts=static_cast<const UINT*>(m.pData);
            indirectMesh=int((counts[1]+counts[6])*procedural[Peg].count/3);
            indirectRay=int(counts[11]*procedural[Cylinder].count/3);
            ctx->Unmap(t.counts.Get(),0);
        }
        ++read;
        if(!freq.Disjoint && freq.Frequency && b>=a) {
            latestGpu=double(b-a)*1000.0/freq.Frequency;
            if(!swap) {
                for(int i=0;i<passCount;++i) {
                    passMs[i]=double(stamp[i]-a)*1000.0/freq.Frequency;
                    a=stamp[i];
                }
                gpuSamples.push_back(latestGpu);
            }
        }
        if(wait) return;
    }
}

void Renderer::preparePackets(const Scene& scene,Stats& stats,bool enabled) {
    for(auto& pool:pools) for(auto& batch:pool.commands) {
        batch.runs.clear();
        batch.sources.clear();
    }
    auto release=[&](Allocation a) {
        auto& pool=pools[a.pool];
        auto& ranges=pool.free;
        pool.live-=a.count;
        auto it=std::lower_bound(ranges.begin(),ranges.end(),a.first,
            [](auto r,UINT start){return r.first<start;});
        if(it!=ranges.end() && it->first==a.first+a.count) {
            a.count+=it->count;it=ranges.erase(it);
        }
        if(it!=ranges.begin() && (it-1)->first+(it-1)->count==a.first) (it-1)->count+=a.count;
        else ranges.insert(it,{a.first,a.count});
    };
    // A turn should normally only change the packets. Allow a longer
    // grace period while the box atlas fits in 16 MiB. Under pressure
    // reclaim idle ranges sooner. Avoid walking distant entries every frame.
    if(!(frame%16)) {
        size_t capacityBytes=0;
        for(auto& pool:pools) capacityBytes+=pool.capacity*sizeof(PackedBox);
        const uint64_t grace=capacityBytes<=16*1024*1024 ? 480 : 60;
        for(auto it=allocations.begin();it!=allocations.end();) {
            if(frame-it->second.last>grace) {release(it->second);it=allocations.erase(it);}
            else ++it;
        }
        for(auto& pool:pools) if(pool.capacity && !pool.live && frame-pool.last>90) pool=Pool{};
    }
    if(!enabled) return;
    auto reserve=[&](UINT count) {
        UINT vacant=UINT(pools.size());
        for(UINT index=0;index<pools.size();++index) {
            auto& pool=pools[index];
            if(!pool.capacity) {vacant=index;continue;}
            if(pool.capacity-pool.live<count) continue;
            for(auto it=pool.free.begin();it!=pool.free.end();++it) if(it->count>=count) {
                UINT at=it->first;
                it->first+=count;it->count-=count;
                if(!it->count) pool.free.erase(it);
                pool.live+=count;
                return Allocation{index,at,count,0,0};
            }
        }
        if(vacant==pools.size()) pools.emplace_back();
        auto& pool=pools[vacant];
        pool.capacity=std::max(131072u,std::bit_ceil(count));
        pool.live=count;
        if(pool.capacity>count) pool.free.push_back({count,pool.capacity-count});
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=pool.capacity*UINT(sizeof(PackedBox));
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        desc.Usage=D3D11_USAGE_DEFAULT;
        desc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride=sizeof(PackedBox);
        DX(device->CreateBuffer(&desc,nullptr,&pool.buffer));
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
        view.Buffer.NumElements=pool.capacity;
        DX(device->CreateShaderResourceView(pool.buffer.Get(),&view,&pool.view));
        return Allocation{vacant,0,count,0,0};
    };
    boxStaging.reserve(32768);
    UINT group=0,base=0;
    auto flush=[&] {
        if(boxStaging.empty()) return;
        UINT first=base*UINT(sizeof(PackedBox)),bytes=UINT(boxStaging.size()*sizeof(PackedBox));
        D3D11_BOX region{first,0,0,first+bytes,1,1};
        ctx->UpdateSubresource(pools[group].buffer.Get(),0,&region,boxStaging.data(),0,0);
        boxStaging.clear();
        stats.editBytes+=bytes;
    };
    for(size_t j=0;j<scene.edited.size();++j) {
        auto& mesh=*scene.edited[j];
        auto& a=allocations[mesh.key];
        UINT n=UINT(mesh.boxes.size());
        if(a.revision!=mesh.revision) {
            if(a.count<n || a.count>2*n) {
                if(a.count) release(a);
                a=reserve(n);
            }
            if(group!=a.pool || base+boxStaging.size()!=a.first || boxStaging.size()>=32768) flush();
            if(boxStaging.empty()) {group=a.pool;base=a.first;}
            boxStaging.insert(boxStaging.end(),mesh.boxes.begin(),mesh.boxes.end());
            a.revision=mesh.revision;
        }
        auto& pool=pools[a.pool];
        a.last=pool.last=frame;
        auto weight=scene.weights[j];
        auto& batch=pool.commands[weight.x!=1];
        // A 17-bit cuboid address, 3-bit normal, 3-bit LOD, sign and
        // 8-bit coverage fit one uint. Consecutive faces share the tag.
        auto eye=scene.selected.eye;
        bool possible[]={eye.x<mesh.x1,eye.x>mesh.x0,eye.y<mesh.extent.high,
                         eye.y>mesh.extent.low,eye.z<mesh.z1,eye.z>mesh.z0};
        unsigned tag=a.first|((std::bit_width(unsigned(weight.y))-1u)<<20)|(unsigned(weight.x<0)<<23)|
            (std::clamp(unsigned(fabsf(weight.x)*255+.5f),1u,255u)<<24);
        UINT mask=0;
        for(unsigned f=0;f<6;++f) if(possible[f] && mesh.ranges[f]!=mesh.ranges[f+1]) mask|=1u<<f;
        if(!mask) continue;
        batch.runs.push_back({mesh.revision,tag,mask});
        batch.sources.push_back(UINT(j));
    }
    flush();
    // Frustum and LOD changes are local to a pool and a pass. Reuse the
    // resident command stream while all addresses, revision IDs, normals
    // and coverages match. Source indices only refer to the current frame.
    for(auto& pool:pools) for(auto& batch:pool.commands) {
        if(batch.previous==batch.runs) continue;
        batch.previous.swap(batch.runs);
        packetList.clear();
        for(size_t j=0;j<batch.previous.size();++j) {
            const auto& mesh=*scene.edited[batch.sources[j]];
            auto& run=batch.previous[j];
            for(UINT mask=run.mask;mask;mask&=mask-1) {
                unsigned face=std::countr_zero(mask);
                auto first=mesh.ranges[face],count=mesh.ranges[face+1]-first;
                size_t old=packetList.size();
                packetList.resize(old+count);
                auto* dst=packetList.data()+old;
                auto* src=mesh.faces.data()+first;
                unsigned prefix=run.tag|(face<<17);
                for(unsigned i=0;i<count;++i) dst[i]=prefix+src[i];
            }
        }
        while(packetList.size()%4) packetList.push_back(0);
        batch.count=UINT(packetList.size()/4);
        UINT bytes=UINT(packetList.size()*sizeof(Packet));
        if(!bytes) continue;
        if(bytes>batch.capacity) {
            batch.capacity=std::bit_ceil(std::max(bytes,4096u));
            batch.buffer=buffer(batch.capacity,D3D11_BIND_VERTEX_BUFFER);
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        DX(ctx->Map(batch.buffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped));
        memcpy(mapped.pData,packetList.data(),bytes);
        ctx->Unmap(batch.buffer.Get(),0);
        stats.bytes+=bytes;
    }
}

void Renderer::draw(Scene& scene,const Camera& cam,const Settings& settings,Readout& info,float speed) {
    auto& stats=scene.stats;
    if(chooseAA(settings.aa)!=samples) {
        samples=chooseAA(settings.aa);
        allocateMSAA();
        info.menuDirty=true;
    }
    readTimers(false);
    Query* timer=submitted-read<timers.size()?&timers[submitted%timers.size()]:nullptr;
    const auto& preview=scene.preview;
    bool distant=settings.viewDistance>localRange && !settings.inspect && !scene.stats.sealed;
    wantHorizon.store(settings.viewDistance>localRange);
    if(distant && !horizonVB)horizonVB=makeHorizon(mapSeed,mapOrigin);
    if(distant && !horizonIB){
        std::vector<uint16_t> idx;
        idx.reserve(6*horizonCells*horizonCells);
        for(int z=0;z<horizonCells;++z)for(int x=0;x<horizonCells;++x){
            int a=z*horizonSide+x,b=a+horizonSide;
            for(int i:{a,b,b+1,a,b+1,a+1})idx.push_back(uint16_t(i));
        }
        horizonIB=buffer(UINT(idx.size()*2),D3D11_BIND_INDEX_BUFFER,idx.data());
    }
    bool compactPanel=menu::compact(info.editing,settings);
    float radius=preview.hit.found && preview.loose<0 && preview.sphere?preview.radius:0;
    float marker=preview.reticle?std::max(.01f,radius):-radius;
    struct Constants {
        Matrix matrix;
        Vec eye;float inspect;Vec direction;float aspect;
        float tint,worldSpan,w,h,scale,hybrid,msSamples,material;
        Vec center;float radius;
        Vec selected;float hudFraction;
        float limit,pad[3];
        float offsetX,offsetZ,distance,time;
    } cb{scene.matrix,cam.eye,float(settings.inspect),cam.forward(),float(width)/height,
         float(settings.tint),float(span),float(width),float(height),lodScales[settings.quality],float(settings.volumes()),
         float(samples),float((settings.studs!=Off)+2*settings.farDetail),preview.hit.point,marker,scene.selected.eye,float(compactPanel?menu::statsH:menu::detailH)/hudH,settings.studRadiusLimit(),{float(settings.cull),settings.trees && !settings.inspect?float(settings.density):0.f,float(settings.menu)},
         float((mapOrigin.x%span+span)%span),float((mapOrigin.z%span+span)%span),
         float(settings.viewDistance),benchmarkSeconds>=0?benchmarkSeconds:float(GetTickCount64()%3600000)*.001f};
    static_assert(sizeof(Constants)==192);
    auto uploadStart=std::chrono::steady_clock::now();
    stats.bytes=sizeof(cb);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    DX(ctx->Map(globals.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped));
    memcpy(mapped.pData,&cb,sizeof(cb));
    ctx->Unmap(globals.Get(),0);
    auto upload=[&](Buffer& b,auto& buckets) {
        size_t bytes=0;
        for(auto& batch:buckets) bytes+=batch.size()*sizeof(batch[0]);
        if(!bytes) return;
        stats.bytes+=bytes;
        D3D11_BUFFER_DESC desc{};
        b->GetDesc(&desc);
        if(bytes>desc.ByteWidth) b=buffer(UINT(bytes+bytes/2),D3D11_BIND_VERTEX_BUFFER);
        DX(ctx->Map(b.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped));
        auto dst=static_cast<unsigned char*>(mapped.pData);
        for(auto& batch:buckets) if(!batch.empty()) {
            size_t n=batch.size()*sizeof(batch[0]);
            memcpy(dst,batch.data(),n);dst+=n;
        }
        ctx->Unmap(b.Get(),0);
    };
    // A stationary observer still needs time, HUD and brush constants. The
    // geometry, indirect arguments and stud list stay valid on this renderer.
    bool changed=uploadedSubmission!=scene.submission;
    if(changed) {
        upload(instances,scene.objects);upload(patches,scene.grids);
    }
    if(motionRevision!=scene.motionRevision){
        upload(movingVB,scene.moving);
        motionRevision=scene.motionRevision;
    }
    bool indirect=!scene.studTiles.empty();
    const bool packed=!settings.legacy && scene.edited.size()>=32 &&
        std::none_of(scene.edited.begin(),scene.edited.end(),[](auto* m){return m->boxes.size()>131072;});
    if(changed && !packed && !scene.weights.empty() && !settings.legacy) {
        std::span buckets(&scene.weights,1);
        upload(volumeWeights,buckets);
    }
    if(indirect && changed) {
        uploadStuds(scene,settings);
        stats.bytes+=scene.studTiles.size()*8+60;
    }
    ++frame;
    auto editStart=std::chrono::steady_clock::now();
    // Update only the plots whose canopy changed, including after a load.
    auto version=scene.volume?scene.volume->shadeVersion():0;
    if(version!=shadeVersion) {
        auto updated=scene.volume?scene.volume->shade():std::unordered_map<int,float>{};
        ComPtr<ID3D11Resource> texture;
        treeSites->GetResource(&texture);
        auto set=[&](int site,float opacity) {
            auto texel=roots[site];
            texel[3]=opacity>0 && texel[3]>0?texel[3]-.5f*(1-opacity):0;
            UINT x=site%treeCells,z=site/treeCells;
            D3D11_BOX rect{x,z,0,x+1,z+1,1};
            ctx->UpdateSubresource(texture.Get(),0,&rect,texel.data(),16,0);
            stats.editBytes+=16;
        };
        for(auto [site,value]:updated) if(!shade.contains(site) || shade[site]!=value) set(site,value);
        for(auto [site,value]:shade) if(!updated.contains(site)) set(site,1);
        shade.swap(updated);
        shadeVersion=version;
    }
    preparePackets(scene,stats,packed);
    std::vector<const EditGeometry*> pending;
    if(!packed) for(auto mesh:scene.edited) {
        auto& dst=resident[mesh->key];
        dst.frame=frame;
        if(dst.revision==mesh->revision) continue;
        pending.push_back(mesh);
    }
    // A burst shares small slabs. Individual edits get dedicated reusable
    // buffers. Never discard a slab still referenced by an unchanged neighbour.
    for(size_t begin=0;begin<pending.size();) {
        size_t end=begin;
        UINT total=0;
        do {
            total+=UINT(pending[end++]->boxes.size()*sizeof(Instance));
        } while(pending.size()>4 && end<pending.size() && total<128*1024);
        auto& first=resident.at(pending[begin]->key);
        bool single=end==begin+1;
        UINT slabSize=single?std::bit_ceil(total):0;
        Buffer slab;
        if(single && first.capacity>=total) {
            slab=first.boxes;
            slabSize=first.capacity;
        } else slab=buffer(single?slabSize:total,D3D11_BIND_VERTEX_BUFFER);
        DX(ctx->Map(slab.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped));
        UINT cursor=0;
        while(begin<end) {
            auto mesh=pending[begin++];
            auto& dst=resident.at(mesh->key);
            dst.boxes=slab;dst.revision=mesh->revision;dst.capacity=slabSize;dst.offset=cursor;
            UINT bytes=UINT(mesh->boxes.size()*sizeof(Instance));
            auto* dstBox=reinterpret_cast<Instance*>(static_cast<unsigned char*>(mapped.pData)+cursor);
            for(auto& b:mesh->boxes) *dstBox++=b.unpack();
            cursor+=bytes;
        }
        ctx->Unmap(slab.Get(),0);
        stats.editBytes+=total;
    }
    std::erase_if(resident,[&](auto& kv){return frame-kv.second.frame>60;});
    stats.bytes+=stats.editBytes;
    stats.editUploadMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-editStart).count();
    UINT ghostBodies=0,ghostStuds=0;
    Batch ghostMesh=Box;
    if(preview.hit.found && preview.loose<0 && !preview.sphere) {
        auto& b=preview.candidate;
        DX(ctx->Map(previewVB.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped));
        auto dst=static_cast<Instance*>(mapped.pData);
        auto boxInstance=[&](Brick part,float code) {
            if(cylinder(parts[part.type].profile)) ghostMesh=Barrel;
            profileInstances(part,code,[&](Instance i){dst[ghostBodies++]=i;});
        };
        if(!preview.building) {
            boxInstance(preview.hit.piece.b,preview.allowed?-1.f:-2.f);
        } else {
            float code=preview.allowed?1.f:0.f;
            boxInstance(b,code);
            if(preview.allowed)for(int z=0;z<b.length();++z) for(int x=0;x<b.width();++x)
                if(studAt(b,b.x+x,b.z+z)) dst[ghostBodies+ghostStuds++]={{b.x+x+.5f,b.top*plate,b.z+z+.5f},b.rgba,1,1,0,code};
        }
        ctx->Unmap(previewVB.Get(),0);
        stats.bytes+=(ghostBodies+ghostStuds)*sizeof(Instance);
    }
    stats.uploadMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-uploadStart).count();
    if(timer) {
        ctx->Begin(timer->disjoint.Get());
        ctx->End(timer->start.Get());
    }
    int prevTriangles=0,prevDraws=0;
    // Optional counters only in isolated, serialized profiling runs.
    auto openCounters=[&](int i) {
        if(!counters[i]) {
            D3D11_QUERY_DESC q{D3D11_QUERY_PIPELINE_STATISTICS,0};
            DX(device->CreateQuery(&q,&counters[i]));
            q.Query=D3D11_QUERY_OCCLUSION;
            DX(device->CreateQuery(&q,&passed[i]));
        }
        ctx->Begin(counters[i].Get());
        ctx->Begin(passed[i].Get());
    };
    if(profile) openCounters(0);
    auto mark=[&](int i) {
        if(profile && i<=Sky) {
            ctx->End(passed[i].Get());
            ctx->End(counters[i].Get());
            if(i<Sky) openCounters(i+1);
        }
        if(timer && !swap && i<passCount-1) ctx->End(timer->marks[i].Get());
        stats.passTris[i]=stats.triangles-prevTriangles;
        stats.passDraws[i]=stats.draws-prevDraws;
        prevDraws=stats.draws;
        prevTriangles=stats.triangles;
    };
    if(timer) timer->indirect=indirect && (!swap || (settings.hud && (!compactPanel || settings.metrics) && info.dirty));
    if(indirect && changed) {
        ctx->CSSetShader(cullCS.Get(),nullptr,0);
        ctx->CSSetConstantBuffers(0,1,globals.GetAddressOf());
        ID3D11ShaderResourceView* maps[]={heightMap.Get(),albedo.Get(),nullptr,nullptr,tileView.Get()};
        ID3D11UnorderedAccessView* outputs[]={generatedUAV.Get(),argsUAV.Get()};
        ctx->CSSetShaderResources(0,5,maps);
        ctx->CSSetShaderResources(8,1,occupied.GetAddressOf());
        ctx->CSSetUnorderedAccessViews(0,2,outputs,nullptr);
        ctx->Dispatch(4,4,UINT(scene.studTiles.size()));
        ID3D11UnorderedAccessView* empty[2]{};
        ctx->CSSetUnorderedAccessViews(0,2,empty,nullptr);
    }
    if(timer && timer->indirect) {
            if(!timer->counts) {
                D3D11_BUFFER_DESC d{};
                d.ByteWidth=60;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
                DX(device->CreateBuffer(&d,nullptr,&timer->counts));
            }
            ctx->CopyResource(timer->counts.Get(),args.Get());
    }
    uploadedSubmission=scene.submission;
    mark(CullStuds);
    viewport(0,0,width/settings.raster,height/settings.raster);
    bool msaa=samples>1;
    auto* depthTarget=msaa?msDepth.Get():depth.Get();
    ctx->OMSetRenderTargets(1,msaa?msView.GetAddressOf():rtv.GetAddressOf(),depthTarget);
    ctx->OMSetDepthStencilState(opaqueDepth.Get(),0);
    ctx->OMSetBlendState(nullptr,nullptr,~0u);
    ctx->ClearDepthStencilView(depthTarget,D3D11_CLEAR_DEPTH,0,0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetConstantBuffers(0,1,globals.GetAddressOf());
    ctx->PSSetConstantBuffers(0,1,globals.GetAddressOf());
    ctx->PSSetSamplers(0,1,sampler.GetAddressOf());
    ctx->PSSetSamplers(1,1,repeat.GetAddressOf());
    ctx->PSSetShaderResources(0,1,heightMap.GetAddressOf());
    ctx->PSSetShaderResources(1,1,albedo.GetAddressOf());
    ctx->PSSetShaderResources(8,1,occupied.GetAddressOf());
    ctx->VSSetShaderResources(12,1,vaultMap.GetAddressOf());
    ctx->PSSetShaderResources(13,1,vaultTint.GetAddressOf());
    ctx->PSSetShaderResources(14,1,wallLut.GetAddressOf());
    ctx->PSSetShaderResources(3,1,pattern.GetAddressOf());
    ctx->PSSetShaderResources(7,1,treeSites.GetAddressOf());
    ctx->IASetInputLayout(brickLayout.Get());
    ctx->VSSetShader(brickVS.Get(),nullptr,0);
    ctx->PSSetShader(brickPS.Get(),nullptr,0);
    UINT start=0;
    auto bind=[&](Buffer& v,Buffer& i) {
        ID3D11Buffer* buffers[]={v.Get(),instances.Get()};
        UINT strides[]={sizeof(Vertex),sizeof(Instance)},offsets[]={0,0};
        ctx->IASetVertexBuffers(0,2,buffers,strides,offsets);
        ctx->IASetIndexBuffer(i.Get(),DXGI_FORMAT_R16_UINT,0);
    };
    auto issue=[&](UINT indices,UINT count,UINT first,int base) {
        ctx->DrawIndexedInstanced(indices,count,first,base,start);
        start+=count;
        ++stats.draws;
        stats.triangles+=int(indices/3*count);
    };
    bind(vb,ib);
    // Separate opaque and transitioning instances. Unmasked shaders let the GPU
    // reject hidden pixels early, especially at grazing angles.
    UINT offsets[drawCount]{};
    for(int i=1;i<drawCount;++i) offsets[i]=offsets[i-1]+UINT(scene.objects[i-1].size());
    auto drawBatch=[&](Batch batch,Batch mesh,ID3D11PixelShader* ps) {
        if(scene.objects[batch].empty()) return;
        ctx->PSSetShader(ps,nullptr,0);
        start=offsets[batch];
        const auto& range=procedural[mesh];
        issue(range.count,UINT(scene.objects[batch].size()),range.first,0);
    };
    auto drawIndirect=[&](UINT stream,ID3D11PixelShader* ps) {
        UINT pitch=sizeof(Instance),base=0;
        ctx->IASetVertexBuffers(1,1,generated.GetAddressOf(),&pitch,&base);
        ctx->PSSetShader(ps,nullptr,0);
        ctx->DrawIndexedInstancedIndirect(args.Get(),stream*20);
        ctx->IASetVertexBuffers(1,1,instances.GetAddressOf(),&pitch,&base);
        ++stats.draws;
    };
    if(indirect) drawIndirect(0,pegPS.Get());
    drawBatch(Peg,Peg,pegPS.Get());
    if(indirect) drawIndirect(1,fadePegPS.Get());
    drawBatch(FadePeg,Peg,fadePegPS.Get());
    mark(PolygonStuds);
    auto drawSolids=[&](int first) {
        drawBatch(Batch(first+Barrel),Barrel,brickPS.Get());
        drawBatch(Batch(first+FadeBarrel),Barrel,fadeBoxPS.Get());
        drawBatch(Batch(first+Box),Box,brickPS.Get());
        drawBatch(Batch(first+FadeBox),Box,fadeBoxPS.Get());
        if(settings.faces && !settings.inspect) {
            ctx->VSSetShader(faceVS.Get(),nullptr,0);
            for(int j=Faces;j<nativeCount;++j) if(!scene.objects[first+j].empty()) {
                ctx->PSSetShader(j<FadeFaces?brickPS.Get():fadeBoxPS.Get(),nullptr,0);
                start=offsets[first+j];
                issue(6*(1+(j-Faces)%3),UINT(scene.objects[first+j].size()),0,0);
            }
            ctx->VSSetShader(brickVS.Get(),nullptr,0);
        }
    };
    if(packed) {
        ctx->IASetInputLayout(packetLayout.Get());
        ctx->IASetIndexBuffer(packetIB.Get(),DXGI_FORMAT_R16_UINT,0);
        ctx->VSSetShader(packetVS.Get(),nullptr,0);
        UINT stride=4*sizeof(Packet),offset=0;
        for(int mode=0;mode<2;++mode) {
            ctx->PSSetShader(mode?fadeBoxPS.Get():brickPS.Get(),nullptr,0);
            for(auto& pool:pools) {
                auto& batch=pool.commands[mode];
                auto count=batch.count;
                if(!count) continue;
                ctx->VSSetShaderResources(11,1,pool.view.GetAddressOf());
                ctx->IASetVertexBuffers(1,1,batch.buffer.GetAddressOf(),&stride,&offset);
                start=0;
                issue(24,count,0,0);
            }
        }
        ID3D11ShaderResourceView* none=nullptr;
        ctx->VSSetShaderResources(11,1,&none);
        ctx->IASetInputLayout(brickLayout.Get());
        ctx->VSSetShader(brickVS.Get(),nullptr,0);
        bind(vb,ib);
    } else if(!scene.edited.empty()) {
        UINT pitch=sizeof(Instance),zero=0;
        ctx->PSSetShader(brickPS.Get(),nullptr,0);
        if(!settings.legacy) {
            ctx->IASetInputLayout(volumeLayout.Get());
            ctx->VSSetShader(volumeVS.Get(),nullptr,0);
        }
        for(size_t j=0;j<scene.edited.size();) {
            auto weight=scene.weights[j];
            if(!settings.legacy) {
                UINT at=UINT(j*sizeof(Pair));
                ctx->IASetVertexBuffers(2,1,volumeWeights.GetAddressOf(),&zero,&at);
                ctx->PSSetShader(weight.x==1?brickPS.Get():fadeBoxPS.Get(),nullptr,0);
            }
            auto mesh=scene.edited[j++];
            auto& dst=resident.at(mesh->key);
            UINT count=UINT(mesh->boxes.size());
            while(j<scene.edited.size() && scene.weights[j]==weight) {
                auto& next=resident.at(scene.edited[j]->key);
                if(next.boxes.Get()!=dst.boxes.Get() || next.offset!=dst.offset+count*pitch) break;
                count+=UINT(scene.edited[j++]->boxes.size());
            }
            ctx->IASetVertexBuffers(1,1,dst.boxes.GetAddressOf(),&pitch,&dst.offset);
            start=0;
            issue(settings.legacy?procedural[Box].count:18u,count,procedural[Box].first,0);
        }
        ctx->IASetInputLayout(brickLayout.Get());
        ctx->VSSetShader(brickVS.Get(),nullptr,0);
        ctx->IASetVertexBuffers(1,1,instances.GetAddressOf(),&pitch,&zero);
    }
    drawSolids(0);
    if((!scene.moving[Box].empty() || !scene.moving[Barrel].empty()) && !settings.inspect){
        ctx->IASetInputLayout(movingLayout.Get());
        ctx->VSSetShader(movingVS.Get(),nullptr,0);
        ctx->PSSetShader(movingPS.Get(),nullptr,0);
        UINT pitch=sizeof(MovingInstance),zero=0;
        ctx->IASetVertexBuffers(1,1,movingVB.GetAddressOf(),&pitch,&zero);
        start=0;
        for(int i=0;i<batchCount;++i)if(!scene.moving[i].empty()){
            auto range=procedural[i];
            issue(range.count,UINT(scene.moving[i].size()),range.first,0);
        }
        ctx->IASetInputLayout(brickLayout.Get());
        ctx->VSSetShader(brickVS.Get(),nullptr,0);
        bind(vb,ib);
    }
    mark(Bodies);
    if(indirect) drawIndirect(2,cylinderPS.Get());
    drawBatch(Cylinder,Cylinder,cylinderPS.Get());
    mark(RayStuds);
    ctx->IASetInputLayout(gridLayout.Get());
    ctx->VSSetShader((settings.grid&1)?compactVS.Get():gridVS.Get(),nullptr,0);
    ctx->VSSetShaderResources(0,1,heightMap.GetAddressOf());
    UINT stride=sizeof(Patch),offset=0;
    ctx->IASetVertexBuffers(0,1,patches.GetAddressOf(),&stride,&offset);
    start=0;
    // Keep every masked transition at native resolution. Coverage masks
    // are defined in the same pixel coordinates as the near solid geometry.
    constexpr int firstFar=regularBucket[2];
    // Closed rooms, narrow vistas and the catalogue can have no far pass.
    // Avoid a full-screen clear, depth resolve and upscale in those frames.
    auto populated=[](const auto& batch){return !batch.empty();};
    bool multi=settings.farScale<100 &&
        (std::any_of(scene.grids.begin()+firstFar,scene.grids.end(),populated) ||
         std::any_of(scene.objects.begin()+nativeCount,scene.objects.end(),populated));
    if(settings.farScale==100) sizeFarLayer(0,0);
    for(int i=0;i<gridBuckets;++i) {
        if(i==firstFar && multi) {
            sizeFarLayer((width*settings.farScale+99)/100,(height*settings.farScale+99)/100);
            ctx->OMSetRenderTargets(1,farTarget.GetAddressOf(),farZ.Get());
            ctx->ClearDepthStencilView(farZ.Get(),D3D11_CLEAR_DEPTH,0,0);
            float zero[4]{};
            ctx->ClearRenderTargetView(farTarget.Get(),zero);
            viewport(0,0,farWidth,farHeight);
            UINT gridStart=start;
            bind(vb,ib);
            ctx->IASetInputLayout(brickLayout.Get());
            ctx->VSSetShader(brickVS.Get(),nullptr,0);
            drawSolids(nativeCount);
            start=gridStart;
            ctx->IASetInputLayout(gridLayout.Get());
            ctx->VSSetShader((settings.grid&1)?compactVS.Get():gridVS.Get(),nullptr,0);
            ctx->IASetVertexBuffers(0,1,patches.GetAddressOf(),&stride,&offset);
        }
        if(!scene.grids[i].empty()) {
            ctx->IASetIndexBuffer(((settings.grid&1)?compactIB:gridIB)[gridIndex[i]].Get(),DXGI_FORMAT_R16_UINT,0);
            auto count=UINT(scene.grids[i].size());
            auto masked=(settings.grid&2)?scene.maskedCount[i]:scene.masked[i]?count:0;
            if(masked) {
                ctx->PSSetShader(gridPS.Get(),nullptr,0);
                issue(gridCount[gridIndex[i]],masked,0,0);
            }
            if(count>masked) {
                bool plain=!settings.farDetail || (settings.adaptive() && logicalLevel[i]>=2);
                ctx->PSSetShader(plain?plainGridPS.Get():opaqueGridPS.Get(),nullptr,0);
                issue(gridCount[gridIndex[i]],count-masked,0,0);
            }
        }
        if(i+1==gridBuckets || logicalLevel[i]!=logicalLevel[i+1]) mark(Terrain0+logicalLevel[i]);
    }
    ctx->IASetInputLayout(nullptr);
    if(multi) {
        viewport(0,0,width,height);
        ctx->OMSetRenderTargets(1,msaa?msView.GetAddressOf():rtv.GetAddressOf(),depthTarget);
        ID3D11ShaderResourceView* data[]={farColor.Get(),farDepth.Get()};
        ctx->PSSetShaderResources(5,2,data);
        ctx->VSSetShader(screenVS.Get(),nullptr,0);
        ctx->PSSetShader(upscale.Get(),nullptr,0);
        ctx->Draw(3,0);
        ++stats.draws;
        ID3D11ShaderResourceView* none[2]{};
        ctx->PSSetShaderResources(5,2,none);
    }
    if(distant){
        UINT size=sizeof(HorizonVertex),zero=0;
        ctx->IASetInputLayout(horizonLayout.Get());
        ctx->IASetVertexBuffers(0,1,horizonVB.GetAddressOf(),&size,&zero);
        ctx->IASetIndexBuffer(horizonIB.Get(),DXGI_FORMAT_R16_UINT,0);
        ctx->VSSetShader(horizonVS.Get(),nullptr,0);
        ctx->PSSetShader(horizonPS.Get(),nullptr,0);
        start=0;issue(6*horizonCells*horizonCells,1,0,0);
        ctx->IASetInputLayout(nullptr);
    }
    mark(Composite);
    ctx->OMSetDepthStencilState(skyDepth.Get(),0);
    ctx->VSSetShader(screenVS.Get(),nullptr,0);
    ctx->PSSetShader(skyPS.Get(),nullptr,0);
    ctx->Draw(3,0);
    ++stats.draws;
    if(!settings.inspect && !scene.stats.sealed) {
        // Simultaneous depth test and SRV access. Reuse the opaque Z buffer
        // in place, including the multisample path. No copy or extra pass.
        ctx->OMSetRenderTargets(1,msaa?msView.GetAddressOf():rtv.GetAddressOf(),
            msaa?msWaterDepth.Get():waterDepth.Get());
        ID3D11ShaderResourceView* maps[]={msDepthRead.Get(),depthRead.Get()};
        ctx->PSSetShaderResources(9,2,maps);
        ctx->OMSetBlendState(blend.Get(),nullptr,~0u);
        ctx->PSSetShader(oceanPS.Get(),nullptr,0);
        ctx->Draw(3,0);++stats.draws;
        ID3D11ShaderResourceView* none[2]{};
        ctx->PSSetShaderResources(9,2,none);
        ctx->OMSetBlendState(nullptr,nullptr,~0u);
    }
    if(ghostBodies) {
        bind(vb,ib);
        UINT pitch=sizeof(Instance),zero=0;
        ctx->IASetVertexBuffers(1,1,previewVB.GetAddressOf(),&pitch,&zero);
        ctx->IASetInputLayout(brickLayout.Get());
        ctx->VSSetShader(ghostVS.Get(),nullptr,0);
        ctx->PSSetShader(ghostPS.Get(),nullptr,0);
        ctx->OMSetBlendState(blend.Get(),nullptr,~0u);
        start=0;
        issue(procedural[ghostMesh].count,ghostBodies,procedural[ghostMesh].first,0);
        issue(procedural[Peg].count,ghostStuds,procedural[Peg].first,0);
        ctx->IASetInputLayout(nullptr);
        ctx->VSSetShader(screenVS.Get(),nullptr,0);
    }
    mark(Sky);
    if(msaa) {
        ctx->OMSetRenderTargets(0,nullptr,nullptr);
        ctx->ResolveSubresource(target.Get(),0,multisampled.Get(),0,DXGI_FORMAT_R8G8B8A8_UNORM);
    }
    if(marker!=0) {
        ctx->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
        ctx->OMSetBlendState(blend.Get(),nullptr,~0u);
        ID3D11ShaderResourceView* maps[]={msDepthRead.Get(),depthRead.Get()};
        ctx->PSSetShaderResources(9,2,maps);
        if(radius==0) viewport(width/2-9,height/2-9,18,18);
        ctx->PSSetShader(brushPS.Get(),nullptr,0);
        ctx->Draw(3,0);
        if(radius==0) viewport(0,0,width,height);
        ID3D11ShaderResourceView* none[2]{};
        ctx->PSSetShaderResources(9,2,none);
        ++stats.draws;
    }
    mark(Resolve);
    if(settings.hud && !settings.menu) {
        bool showStats=!compactPanel || settings.metrics;
        stats.draws+=int(showStats)+int(info.editing);
        if(info.dirty) {
            auto shown=stats;
            if(indirect && showStats) addIndirectStats(shown);
            updateHud(scene,settings,shown,info,speed);info.dirty=false;
        }
        ctx->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
        ctx->OMSetBlendState(blend.Get(),nullptr,~0u);
        ctx->PSSetShaderResources(2,1,osd.GetAddressOf());
        auto overlayPass=[&](bool tips){
            ctx->PSSetShader(tips?tipsPS.Get():hudPS.Get(),nullptr,0);
            auto area=menu::hud(width,height,tips,compactPanel);
            viewport(area.x,area.y,area.w,area.h);
            ctx->Draw(3,0);
        };
        if(showStats)overlayPass(false);
        if(info.editing)overlayPass(true);
    }
    if((swap && settings.hud) || settings.menu) {
        if(info.menuDirty) {updateMenu(settings,speed,info);info.menuDirty=false;}
        auto rect=menu::place(width,height,settings.menu);
        ctx->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
        ctx->OMSetBlendState(blend.Get(),nullptr,~0u);
        ctx->PSSetShaderResources(2,1,panelView.GetAddressOf());
        ctx->PSSetShader(menuPS.Get(),nullptr,0);
        viewport(rect.x,rect.y,rect.w,rect.h);
        ctx->Draw(3,0);
        ++stats.draws;
    }
    mark(Other);
    if(timer) {
        ctx->End(timer->end.Get());
        ctx->End(timer->disjoint.Get());
        ++submitted;
    }
}

void Renderer::present(bool vsync) {
    if(swap) { DX(swap->Present(vsync?1:0,0)); }
    // Measure single-frame latency offscreen. Letting three frames queue up produces
    // misleading percentiles when the driver reports several completions at once.
    else finish();
}
void Renderer::finish() {
    if(read==submitted) return;
    // Let Windows wake the benchmark on completion instead of spinning for a
    // full frame. Interactive presentation only polls queries from earlier frames.
    ComPtr<ID3D11DeviceContext3> context3;
    if(SUCCEEDED(ctx.As(&context3))) {
        auto& done=completion.done;
        if(!done) done=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!done) throw std::runtime_error("Cannot create GPU completion event");
        context3->Flush1(D3D11_CONTEXT_TYPE_ALL,done);
        DWORD status=WaitForSingleObject(done,10000);
        if(status!=WAIT_OBJECT_0) throw std::runtime_error("GPU completion timeout");
    } else ctx->Flush();
    while(read<submitted) readTimers(true);
    if(profile) for(int i=0;i<=Sky;++i) {
        D3D11_QUERY_DATA_PIPELINE_STATISTICS p{};
        UINT64 samplesPassed=0;
        while(true) {
            auto hr=ctx->GetData(counters[i].Get(),&p,sizeof(p),0);
            DX(hr);
            if(hr==S_OK) break;
            SwitchToThread();
        }
        while(true) {
            auto hr=ctx->GetData(passed[i].Get(),&samplesPassed,sizeof(samplesPassed),0);
            DX(hr);
            if(hr==S_OK) break;
            SwitchToThread();
        }
        vs[i]+=p.VSInvocations;ps[i]+=p.PSInvocations;covered[i]+=samplesPassed;
    }
}

void Renderer::save(const std::filesystem::path& file) {
    D3D11_TEXTURE2D_DESC desc{};
    target->GetDesc(&desc);
    desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=desc.MiscFlags=0;
    desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    DX(device->CreateTexture2D(&desc,nullptr,&staging));
    ctx->CopyResource(staging.Get(),target.Get());
    ComPtr<IWICImagingFactory> factory;
    DX(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
    ComPtr<IWICStream> stream;
    DX(factory->CreateStream(&stream));
    DX(stream->InitializeFromFilename(file.c_str(),GENERIC_WRITE));
    ComPtr<IWICBitmapEncoder> encoder;
    DX(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder));
    DX(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> png;
    DX(encoder->CreateNewFrame(&png,nullptr));
    DX(png->Initialize(nullptr));
    DX(png->SetSize(width,height));
    auto format=GUID_WICPixelFormat24bppBGR;
    DX(png->SetPixelFormat(&format));
    if(format!=GUID_WICPixelFormat24bppBGR) throw std::runtime_error("Unexpected WIC format");
    D3D11_MAPPED_SUBRESOURCE map{};
    DX(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));
    std::vector<BYTE> pixels(size_t(width)*height*3);
    for(int y=0;y<height;++y) {
        auto* src=static_cast<const BYTE*>(map.pData)+y*map.RowPitch;
        auto* dst=pixels.data()+y*width*3;
        for(int x=0;x<width;++x) {
            dst[3*x]=src[4*x+2];
            dst[3*x+1]=src[4*x+1];
            dst[3*x+2]=src[4*x];
        }
    }
    ctx->Unmap(staging.Get(),0);
    DX(png->WritePixels(height,width*3,UINT(pixels.size()),pixels.data()));
    DX(png->Commit()); DX(encoder->Commit());
}

void Renderer::updateMenu(const Settings& s,float speed,const Readout& r) {
    BITMAPINFO bmp{};
    bmp.bmiHeader={sizeof(BITMAPINFOHEADER),menu::width,-menu::height,1,32,BI_RGB};
    HDC dc=CreateCompatibleDC(nullptr);
    void* bits=nullptr;
    auto dib=CreateDIBSection(dc,&bmp,DIB_RGB_COLORS,&bits,nullptr,0);
    auto old=SelectObject(dc,dib);
    SetBkMode(dc,TRANSPARENT);
    const auto bg=RGB(14,24,36),tile=RGB(36,52,69),mint=RGB(101,235,194),
        fg=RGB(237,245,252),dim=RGB(171,193,210),active=RGB(23,76,74);
    auto box=[&](int x,int y,int w,int h,COLORREF c){
        RECT rect{x,y,x+w,y+h};
        SetDCBrushColor(dc,c);FillRect(dc,&rect,HBRUSH(GetStockObject(DC_BRUSH)));
    };
    auto label=[&](int x,int y,int w,const std::wstring& str,COLORREF color,bool center=false,int size=16){
        auto font=CreateFontW(-size,0,0,0,size>=20?FW_BOLD:FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,
                              ANTIALIASED_QUALITY,0,L"Segoe UI");
        auto prev=SelectObject(dc,font);
        SetTextColor(dc,color);
        RECT rect{x,y-15,x+w,y+15};
        DrawTextW(dc,str.c_str(),-1,&rect,DT_VCENTER|DT_SINGLELINE|(center?DT_CENTER:DT_LEFT));
        SelectObject(dc,prev);DeleteObject(font);
    };
    box(0,0,menu::width,menu::height,bg);
    if(!s.menu) {
        box(0,0,menu::buttonW,menu::buttonH,active);
        label(0,20,menu::buttonW,L"Меню    ·    Esc",fg,true,16);
    } else {
        const COLORREF amber=RGB(255,195,112);
        box(0,0,menu::game,menu::height,RGB(19,33,47));
        box(menu::column,0,384,menu::height,RGB(19,33,47));
        box(20,25,9,23,mint);box(32,32,9,16,mint);box(44,20,9,28,mint);
        label(66,33,182,L"LeWorld",fg,false,26);
        label(250,35,100,L"ПАУЗА",mint,true,14);
        label(20,130,320,L"ИНСТРУМЕНТ",mint,false,13);
        label(20,220,322,L"УПРАВЛЕНИЕ",mint,false,13);
        const wchar_t* help[][2]={
            {L"WASD  /  Shift",L"Движение и бег"},
            {L"Пробел",L"Прыжок"},
            {L"F  /  Q E",L"Полёт  /  вниз и вверх"},
            {L"Tab",L"Обзор или курсор"},
            {L"ЛКМ",L"Применить инструмент"},
            {L"ПКМ   /   X",L"Смена режима"},
            {L"СКМ",L"Копировать деталь"},
            {L"Колесо   /   R",L"Выбор и поворот"},
            {L"B   /   Колесо",L"Слой и радиус кисти"},
            {L"C   /   Колесо",L"Перенос / расстояние"},
            {L"Shift + C",L"Взять конструкцию"},
            {L"P",L"Замедлить физику"},
            {L"Shift + 1–8",L"Биомы и новые детали"}
        };
        for(int i=0;i<int(std::size(help));++i) {
            label(20,242+i*21,135,help[i][0],fg,false,15);
            label(159,242+i*21,200,help[i][1],dim,false,15);
        }
        label(20,527,330,L"МИР      ·      Ctrl + S    /    Ctrl + L",mint,false,13);
        label(20,605,332,r.confirm?L"Нажмите ещё раз для подтверждения":L"Сохраняются постройки и камера.",r.confirm?amber:dim,false,15);
        label(20,625,332,r.confirm?L"Несохранённые изменения пропадут.":L"Снятые детали живут до загрузки.",r.confirm?amber:dim,false,15);
        for(auto& a:menu::play) {
            bool usingTool=a.key==menu::Remove+int(r.brush.tool);
            bool on=a.key==menu::Resume || usingTool;
            bool confirm=r.confirm==a.key;
            box(a.x,a.y,a.w,30,confirm?amber:on?active:tile);
            label(a.x,a.y+15,a.w,confirm?L"Подтвердить":a.name,confirm?bg:on?mint:fg,true,15);
        }
        SetViewportOrgEx(dc,menu::game,0,nullptr);
        label(16,23,200,L"Игра",fg,false,21);
        label(16,56,350,L"ДВИЖЕНИЕ И ФИЗИКА",mint,false,13);
        label(16,212,350,L"РАЗБОРКА",mint,false,13);
        label(16,315,352,r.brush.covered?L"Кисть снимает и внутренние детали.":L"Кисть снимает только открытый слой.",r.brush.covered?amber:dim,false,15);
        label(16,364,350,L"ИНТЕРФЕЙС",mint,false,13);
        label(16,476,350,std::format(L"МИР   {}",r.seed),mint,false,13);
        label(16,584,350,L"ОБЗОРНЫЕ КАМЕРЫ",mint,false,13);
        for(auto& a:menu::gameplay){
            bool on=a.key==menu::Walk?r.walking:a.key=='P'?r.slow:a.key==menu::Covered?r.brush.covered:
                    a.key==VK_F1?s.hud:a.key==menu::Metrics?s.metrics:s.trees;
            if(a.key=='R' || a.key=='9'){
                auto title=a.key!='R'?a.name:r.generating?L"Генерация…":r.confirm=='R'?L"Создать заново?":a.name;
                box(a.x,a.y,a.w,30,r.confirm==a.key?RGB(114,65,41):tile);
                label(a.x,a.y+15,a.w,title,fg,true,15);
                continue;
            }
            box(a.x,a.y,a.w,30,on?active:tile);
            label(a.x+12,a.y+15,a.w-46,a.name,fg,false,15);
            int x=a.x+a.w-28,y=a.y+7;
            box(x,y,16,16,on?mint:dim);
            box(x+2,y+2,12,12,on?active:tile);
            if(on)box(x+4,y+4,8,8,mint);
        }
        for(int i=0;i<8;++i) {
            box(16+i*45,604,37,30,tile);
            label(16+i*45,619,37,std::to_wstring(i+1),fg,true);
        }
        SetViewportOrgEx(dc,menu::column,0,nullptr);
        label(16,23,200,L"Графика",fg,false,21);
        label(256,23,112,L"Закрыть   ×",mint,true);
        label(16,56,352,L"ДАЛЬНОСТЬ И КАЧЕСТВО",mint,false,13);
        label(16,301,352,L"Дальше 960 шипов виден только рельеф.",dim,false,15);
        label(16,336,352,L"ОТРИСОВКА",mint,false,13);
        label(16,520,352,L"ВИДИМОСТЬ И ДИАГНОСТИКА",mint,false,13);
        for(auto& row:menu::sliders) {
            SetViewportOrgEx(dc,row.left,0,nullptr);
            int value=row.field?s.*row.field:row.high==12?int(r.brush.radius):int(speed+.5f);
            value=std::clamp(value,row.low,row.high);
            int k=menu::trackX+(menu::trackEnd-menu::trackX)*(value-row.low)/(row.high-row.low);
            label(16,row.y,152,row.name,fg);
            box(menu::trackX,row.y-2,menu::trackEnd-menu::trackX,4,tile);
            box(menu::trackX,row.y-2,k-menu::trackX,4,mint);
            box(k-5,row.y-7,10,14,mint);
            label(318,row.y,58,row.field==&Settings::treeRange?(value?std::to_wstring(s.structureLimit()):L"Авто"):std::to_wstring(value),dim,true,15);
        }
        SetViewportOrgEx(dc,menu::column,0,nullptr);
        const wchar_t* modes[]={L"Гибрид",L"Корпуса",L"Рельеф"};
        const wchar_t* studs[]={L"Авто",L"Цилиндры",L"Полигоны",L"Фактура",L"Выключены"};
        for(auto& a:menu::actions) {
            bool on=false;
            std::wstring title=a.name;
            switch(a.key) {
            case VK_F2:title=std::wstring(L"Мир · ")+modes[s.mode];break;
            case VK_F5:title=std::format(L"Качество · {} / 3",s.quality+1);break;
            case VK_F8:title=std::wstring(L"Шипы · ")+studs[s.studs]+L"   ›";break;
            case VK_F11:on=s.showVisibility;break;
            case VK_F3:on=s.tint;break;
            case VK_F4:on=s.cull;break;
            case VK_F6:on=samples>1;title=on?std::format(L"MSAA   {}×",samples):L"MSAA   выкл.";break;
            case VK_F7:on=s.studs==Polygon;break;
            case 'V':on=s.vsync;break;
            case 'O':on=s.occlusion;break;
            case 'L':on=s.adaptive();title=on?L"LOD · По экрану    L":L"LOD · По расстоянию    L";break;
            case 'G':on=s.farDetail;break;
            }
            box(a.x,a.y,a.w,30,r.confirm==a.key?RGB(114,65,41):on?active:tile);
            label(a.x,a.y+15,a.w,title,on?mint:fg,true,15);
        }
    }
    GdiFlush();
    ctx->UpdateSubresource(panel.Get(),0,nullptr,bits,menu::width*4,0);
    SelectObject(dc,old);DeleteObject(dib);DeleteDC(dc);
}

void Renderer::updateHud(const Scene& scene,const Settings& s,const Stats& stats,const Readout& r,float speed) {
    BITMAPINFO bmp{};
    bmp.bmiHeader={sizeof(BITMAPINFOHEADER),hudW,-hudH,1,32,BI_RGB};
    HDC dc=CreateCompatibleDC(nullptr);
    void* bits=nullptr;
    auto dib=CreateDIBSection(dc,&bmp,DIB_RGB_COLORS,&bits,nullptr,0);
    auto old=SelectObject(dc,dib);
    auto rect=[&](int x,int y,int w,int h,COLORREF color){
        RECT box{x,y,x+w,y+h};
        SetDCBrushColor(dc,color);
        FillRect(dc,&box,HBRUSH(GetStockObject(DC_BRUSH)));
    };
    auto label=[&](int x,int y,int size,COLORREF c,const std::string& str,int weight=FW_NORMAL){
        auto font=CreateFontA(-size,0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,0,"Consolas");
        auto prev=SelectObject(dc,font);
        SetTextColor(dc,c);SetBkMode(dc,TRANSPARENT);
        TextOutA(dc,x,y,str.c_str(),int(str.size()));
        SelectObject(dc,prev);DeleteObject(font);
    };
    auto white=RGB(240,249,255),mint=RGB(95,235,191),muted=RGB(163,187,209);
    rect(0,0,hudW,hudH,RGB(12,21,32));
    rect(0,0,4,hudH,mint);
    if(r.editing) {
        SetViewportOrgEx(dc,0,menu::detailH,nullptr);
        auto& b=r.brush;
        bool build=b.tool==Tool::Build,layer=b.tool==Tool::Layer;
        auto& v=scene.preview;
        bool blocked=v.hit.found && !v.allowed && !layer;
        auto amber=RGB(255,193,101),red=RGB(255,141,121);
        auto accent=r.carrying?mint:v.loose>=0?RGB(117,209,255):build?mint:amber;
        auto line=[&](int x,int y,int size,int limit,COLORREF color,const std::wstring& str,int weight=FW_NORMAL) {
            auto font=CreateFontW(-size,0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,0,L"Segoe UI");
            auto prev=SelectObject(dc,font);
            SetTextColor(dc,color);SetBkMode(dc,TRANSPARENT);
            RECT area{x,y,x+limit,y+24};
            DrawTextW(dc,str.c_str(),-1,&area,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
            SelectObject(dc,prev);DeleteObject(font);
        };
        rect(0,0,4,menu::compactH,accent);
        rect(4,0,hudW-4,38,RGB(24,39,54));
        line(16,7,18,168,accent,r.carrying?L"Перенос":build?std::format(L"Установка   {}",designNumber(b.type)):layer?(b.covered?L"Снять объём":L"Снять слой"):L"Разборка",FW_BOLD);
        std::wstring motion=r.walking?L"Пешком":L"Полёт";
        motion+=r.slow?L"   ·   ×0,2":r.locked?L"  ·  Обзор":L"  ·  Курсор";
        line(172,7,14,166,white,motion);
        auto& part=parts[b.type];
        if(r.carrying || v.loose>=0) {
            line(16,44,16,326,accent,r.carrying?L"C  или  ЛКМ    Отпустить":L"Свободная деталь    ·    C  Взять");
        }else if(build) {
            rect(17,48,16,16,b.color&0xffffff);
            auto type=part.profile==Round?(part.levels==3?L"Круглый кирпич":L"Круглая пластина"):
                      part.profile==Disc?L"Круглая плитка":part.profile==Ridge?L"Двойной скос":
                      part.profile==Wedge?L"Скос ⅔":part.profile==Slope?L"Скос":part.profile==Inverted?L"Обратный скос":
                      part.profile==Tile?L"Плитка":part.levels==3?L"Кирпич":L"Пластина";
            line(42,44,16,290,white,std::format(L"{}   {}×{}     ·     {}°",type,
                b.turn&1?part.d:part.w,b.turn&1?part.w:part.d,90*b.turn));
        } else {
            auto hint=layer?std::format(L"Радиус   {:.0f}     ·     Колесо   изменить",b.radius):
                blocked?L"Перекрыта  ·  Освободите верх":L"ЛКМ   Снять     ·     СКМ   Копировать";
            line(16,44,16,326,blocked && v.loose<0?red:white,hint);
        }
        line(16,71,15,327,muted,r.carrying?L"Колесо   Ближе или дальше":
             v.loose>=0 && !build?L"ЛКМ   Отодвинуть":build?L"ЛКМ   Поставить    ·    R   Повернуть":
             layer?(b.covered?L"ЛКМ  Снять объём   /   B  Назад":L"ЛКМ  Снять верхний слой   /   B  Назад"):
                   (b.covered?L"Можно снимать перекрытые детали":L"ПКМ   Установка    ·    B   Снять слой"));
        rect(16,100,320,1,RGB(51,72,86));
        auto status=r.walking?L"Пробел  Прыжок    /    F  Полёт    /    Tab  Мышь":
                              L"Q E  Высота    /    F  Пешком    /    Tab  Мышь";
        if(build && !r.carrying)status=blocked?L"Нет места   /   ПКМ  Разборка":L"Колесо  Деталь   /   ПКМ  Разборка";
        if(s.inspect)status=L"Осмотр модели   /   1  Вернуться в мир";
        line(16,106,14,324,r.generating?amber:!r.message.empty()?mint:build&&blocked?red:muted,
             r.generating?L"Создаём мир…":r.message.empty()?status:r.message);
        SetViewportOrgEx(dc,0,0,nullptr);
    }
    if(!menu::compact(r.editing,s) || s.metrics) {
    label(16,11,17,white,"LEWORLD",FW_BOLD);
    label(105,12,14,mint,s.inspect?"INSPECT":modeName[s.mode]);
    label(190,8,21,white,std::format("{:>4.0f} FPS",r.fps),FW_BOLD);
    for(int i=0;i<80;++i) {
        int h=std::clamp(int(r.history[i]*1.17f),1,30);
        rect(18+i*3,67-h,2,h,r.history[i]>16.8f?RGB(249,175,84):mint);
    }
    rect(16,47,253,1,RGB(80,107,117));
    label(16,74,14,white,std::format("Frame {:5.2f}   P95 {:5.2f} ms",r.frame,r.p95));
    label(16,92,14,white,std::format("CPU   {:5.2f}   GPU {:5.2f} ms",r.cpu,r.gpu));
    label(16,111,14,muted,std::format("Parts {}   Proxy {}",stats.detailed,stats.shells));
    label(16,129,14,muted,std::format("Tiles {}   Cache {}  +{}",stats.tilesVisible,stats.cached,stats.built));
    label(16,147,14,muted,std::format("Draws {}   Triangles {}",stats.draws,stats.triangles));
    label(16,174,13,mint,std::format("LOD {}  AA {}x  {:.0f} u/s  VSync {}",s.quality+1,samples,speed,s.vsync?"ON":"OFF"));
    if(s.showVisibility || s.freeze) {
        static_assert(tiles<=96);
        constexpr COLORREF mapColors[]={RGB(46,57,77),RGB(213,73,71),RGB(34,215,120),
            RGB(43,185,253),RGB(251,218,58),RGB(255,136,35),RGB(192,97,245)};
        // A cell shows the finest submitted band of that column. Red means
        // all candidates were occluded. Slate is outside the frustum.
        for(int j=0;j<tiles;++j) for(int i=0;i<tiles;) {
            auto k=scene.pageMap[j*tiles+i];
            int x=i++;
            while(i<tiles && scene.pageMap[j*tiles+i]==k) ++i;
            rect(16+x,200+tiles-1-j,i-x,1,mapColors[k]);
        }
        auto markEye=[&](Vec p,int n,COLORREF color){
            int x=std::clamp(int((p.x+half)/tileSize),0,tiles-1);
            int y=std::clamp(int((p.z+half)/tileSize),0,tiles-1);
            rect(16+x-n,200+tiles-1-y-n,n*2+1,n*2+1,color);
        };
        markEye(scene.selected.eye,2,RGB(0,0,0));markEye(scene.observer.eye,1,white);
        label(125,196,14,mint,s.freeze?"F10  FROZEN":"F10  LIVE",FW_BOLD);
        label(125,214,13,white,stats.sealed?"Enclosed room":s.cull && s.occlusion?"O  Occlusion on":"O  Occlusion off");
        label(125,231,13,RGB(251,117,108),std::format("Hidden {}",stats.hidden));
        label(125,248,13,muted,std::format("Frustum {}",stats.rejected));
        label(125,265,13,white,std::format("Bodies {}/{}",stats.submittedBoxes,stats.sourceBoxes));
        label(125,282,13,white,std::format("Mesh upload {} KiB",stats.editBytes/1024));
        for(int k=0;k<levels;++k) rect(16+k*20,300,16,5,mapColors[k+2]);
    } else if(s.tint) {
        label(16,193,14,white,"F3   pitch     bands     bodies");
        constexpr COLORREF colors[]={RGB(34,215,120),RGB(43,185,253),RGB(251,218,58),RGB(255,136,35),RGB(192,97,245)};
        for(int i=0;i<levels;++i) {
            rect(16,215+i*18,12,12,colors[i]);
            label(39,214+i*18,14,white,std::format("L{}    {:2}     {:5}    {:7}",i,1<<i,stats.bands[i],stats.bodies[i]));
        }
    } else if(r.editing) {
        label(16,194,14,white,std::format("Physics {:.2f} ms   Pending {:.1f} ms",r.physicsMs,r.debtMs));
        label(16,215,14,mint,std::format("Awake {}/{}   Ground breaks {}",r.active,r.bodies,r.chips));
    } else {
    label(16,194,13,r.generating?RGB(255,191,82):muted,
          r.generating?"Generating new landscape...":std::format("Seed {}   Ctrl+R  regenerate",r.seed));
    label(16,218,14,white,std::format("F8  Studs  {}   F7  Ref",studName[s.studs]));
    label(16,239,14,mint,std::format("J/K  Studs  {:3.0f}    N/M  Brick {:3.0f}",s.studRadiusLimit(),s.brickRadiusLimit()));
    label(16,260,14,mint,std::format("U/I  Terrain {}%   Home  Reset",s.terrainRange));
    auto stops=s.thresholds();
    if(s.adaptive()) label(16,282,13,muted,"L   Screen LOD   /   adaptive terrain");
    else label(16,282,13,muted,std::format("Steps  {:.0f} / {:.0f} / {:.0f} / {:.0f}",stops[0],stops[1],stops[2],stops[3]));
    }
    }
    GdiFlush();
    ctx->UpdateSubresource(overlay.Get(),0,nullptr,bits,hudW*4,0);
    SelectObject(dc,old);DeleteObject(dib);DeleteDC(dc);
}
}
