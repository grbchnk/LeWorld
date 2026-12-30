// Optional off-screen compute test. Input is a toroidal window shifted by
// (-320,+320). Invoke both vertex layouts from above/below in each quadrant.
#include "scene.hpp"
#include <vulkan/vulkan.h>
#include <bit>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace lw;
#define VK(x) do { VkResult r=(x);if(r!=VK_SUCCESS) throw std::runtime_error(#x); }while(0)
constexpr unsigned input=13644800,capacity=524288;
struct Compute {
    VkInstance instance{};
    VkDevice dev{};
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    VkDescriptorSetLayout desc{};
    VkDescriptorPool pool{};
    VkPipelineLayout layout{};
    VkPipeline pipe{};
    VkShaderModule shader{};
    VkCommandPool commands{};
    VkCommandBuffer cmd{};
    VkDescriptorSet set{};
    VkQueue q{};
    uint32_t* data{};
    Compute(const char* file) {
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        VK(vkCreateInstance(&ci,nullptr,&instance));
        uint32_t n=1;
        VkPhysicalDevice gpu;
        VK(vkEnumeratePhysicalDevices(instance,&n,&gpu));
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu,&props);
        std::cout<<props.deviceName<<"\n";
        float priority=1;
        VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qi.queueCount=1;qi.pQueuePriorities=&priority;
        VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        di.queueCreateInfoCount=1;di.pQueueCreateInfos=&qi;
        VK(vkCreateDevice(gpu,&di,nullptr,&dev));
        vkGetDeviceQueue(dev,0,0,&q);
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size=(input+16*capacity)*4;bi.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        VK(vkCreateBuffer(dev,&bi,nullptr,&buffer));
        VkMemoryRequirements need;
        vkGetBufferMemoryRequirements(dev,buffer,&need);
        VkPhysicalDeviceMemoryProperties mem;
        vkGetPhysicalDeviceMemoryProperties(gpu,&mem);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize=need.size;
        for(uint32_t i=0;i<mem.memoryTypeCount;++i) {
            unsigned mask=VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
            if(((need.memoryTypeBits>>i)&1) && (mem.memoryTypes[i].propertyFlags&mask)==mask) {ai.memoryTypeIndex=i;break;}
        }
        VK(vkAllocateMemory(dev,&ai,nullptr,&memory));
        VK(vkBindBufferMemory(dev,buffer,memory,0));
        void* mapped;
        VK(vkMapMemory(dev,memory,0,VK_WHOLE_SIZE,0,&mapped));
        data=static_cast<uint32_t*>(mapped);
        VkDescriptorSetLayoutBinding binding{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
        VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        li.bindingCount=1;li.pBindings=&binding;
        VK(vkCreateDescriptorSetLayout(dev,&li,nullptr,&desc));
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pi.maxSets=pi.poolSizeCount=1;pi.pPoolSizes=&ps;
        VK(vkCreateDescriptorPool(dev,&pi,nullptr,&pool));
        VkDescriptorSetAllocateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        si.descriptorPool=pool;si.descriptorSetCount=1;si.pSetLayouts=&desc;
        VK(vkAllocateDescriptorSets(dev,&si,&set));
        VkDescriptorBufferInfo info{buffer,0,bi.size};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet=set;write.descriptorCount=1;write.descriptorType=ps.type;write.pBufferInfo=&info;
        vkUpdateDescriptorSets(dev,1,&write,0,nullptr);
        VkPipelineLayoutCreateInfo lc{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        lc.setLayoutCount=1;lc.pSetLayouts=&desc;
        VK(vkCreatePipelineLayout(dev,&lc,nullptr,&layout));
        std::ifstream in(file,std::ios::binary|std::ios::ate);
        if(!in) throw std::runtime_error("SPIR-V");
        std::vector<uint32_t> code(size_t(in.tellg())/4);
        in.seekg(0);in.read(reinterpret_cast<char*>(code.data()),code.size()*4);
        VkShaderModuleCreateInfo sh{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        sh.codeSize=code.size()*4;sh.pCode=code.data();
        VK(vkCreateShaderModule(dev,&sh,nullptr,&shader));
        VkComputePipelineCreateInfo pc{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pc.layout=layout;pc.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pc.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;pc.stage.module=shader;pc.stage.pName="ProbeCS";
        VK(vkCreateComputePipelines(dev,VK_NULL_HANDLE,1,&pc,nullptr,&pipe));
        VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        VK(vkCreateCommandPool(dev,&cp,nullptr,&commands));
        VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ca.commandPool=commands;ca.commandBufferCount=1;
        VK(vkAllocateCommandBuffers(dev,&ca,&cmd));
    }
    void run(unsigned count) {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        VK(vkBeginCommandBuffer(cmd,&begin));
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&set,0,nullptr);
        vkCmdDispatch(cmd,count/64,1,1);
        VkMemoryBarrier bar{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        bar.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;bar.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&bar,0,nullptr,0,nullptr);
        VK(vkEndCommandBuffer(cmd));
        VkSubmitInfo go{VK_STRUCTURE_TYPE_SUBMIT_INFO};go.commandBufferCount=1;go.pCommandBuffers=&cmd;
        VK(vkQueueSubmit(q,1,&go,{}));VK(vkQueueWaitIdle(q));
    }
    ~Compute() {
        vkDestroyCommandPool(dev,commands,nullptr);vkDestroyPipeline(dev,pipe,nullptr);
        vkDestroyShaderModule(dev,shader,nullptr);vkDestroyPipelineLayout(dev,layout,nullptr);
        vkDestroyDescriptorPool(dev,pool,nullptr);vkDestroyDescriptorSetLayout(dev,desc,nullptr);
        vkUnmapMemory(dev,memory);vkDestroyBuffer(dev,buffer,nullptr);vkFreeMemory(dev,memory,nullptr);
        vkDestroyDevice(dev,nullptr);vkDestroyInstance(instance,nullptr);
    }
};
static uint32_t bits(float v) {return std::bit_cast<uint32_t>(v);}
int main(int argc,char** argv) {
    if(argc!=2) return 1;
    World w(742,{-320,320});
    Compute gpu(argv[1]);
    auto at=[](int x,int z,int l){
        return (((z+320)%span)>>l)*(span>>l)+(((x+2240)%span)>>l);
    };
    int addr=0;
    for(int l=0;l<=4;++l) {
        auto& src=l?w.construction.surfaceMips[l-1]:w.heights;
        for(int z=0;z<span;z+=1<<l) for(int x=0;x<span;x+=1<<l)
            gpu.data[addr+at(x,z,l)]=src[(z>>l)*(span>>l)+(x>>l)];
        addr+=int(src.size());
    }
    for(int z=0;z<span;z+=2) for(int x=0;x<span;x+=2) {
        auto i=z/2*side+x/2,j=at(x,z,1);
        gpu.data[addr+j]=std::bit_cast<uint32_t>(w.vaults[i]);
    }
    auto atlas=w.tintAtlas();
    if(10368000+2*atlas.size()>input) throw std::runtime_error("Atlas capacity");
    for(size_t j=0;j<atlas.size();++j) {
        gpu.data[10368000+2*j]=atlas[j].floor;
        gpu.data[10368001+2*j]=atlas[j].soffit;
    }
    struct Expect {float y,ny;unsigned dye,material;int x,z,d;};
    std::vector<Expect> refs;
    for(int l=0;l<5;++l) for(int key=0;key<tiles*tiles;key+=43) if(w.roofMask[key]) {
        terrainPatches(float(key%tiles*32-half),float(key/tiles*32-half),{0,.5f,l},w.roofMask[key],w.roofQuads[key],true,
            [&](int bucket,Patch p) {
            int code=int(-p.stride),d=code&31,n=32>>gridIndex[bucket];
            bool upper=code&roofPatch;
            for(int j=0;j<n*n;++j) {
                int x=int(p.x)+j%n*d,z=int(p.z)+j/n*d;
                int index=(z+half)/2*side+(x+half)/2;
                int sample=((z+half+d/2)/2)*side+(x+half+d/2)/2;
                auto gap=w.vaults[sample];auto tint=w.tintAt(sample%side,sample/side);
                if(!gap.ceiling || (index*19u+unsigned(l))%11) continue;
                for(int dir=0;dir<8;++dir) for(int compact=0;compact<2;++compact) {
                    bool below=upper && (dir&4);
                    float h=std::nearbyint(w.construction.surfaceMips[0][index]/64.f);
                    float floor=gap.floor,ceiling=gap.ceiling;
                    if(d==1) h=std::lerp(float(w.heights[(z+half)*span+x+half]/64),h,p.morph);
                    else {
                        float parent=std::nearbyint(w.construction.surfaceMips[1][(z+half)/4*(span/4)+(x+half)/4]/64.f);
                        auto target=w.vault(((x+half)/4)*2+1,((z+half)/4)*2+1);
                        float weight=d==4?1.f:p.morph;
                        h=std::lerp(h,parent,weight);
                        floor=std::lerp(floor,float(target.floor),weight);
                        ceiling=std::lerp(ceiling,float(target.ceiling),weight);
                    }
                    for(int v=0;v<4;++v) {
                        if(refs.size()==capacity) throw std::runtime_error("capacity");
                        auto* dst=gpu.data+input+refs.size()*16;
                        dst[0]=bits(p.x);dst[1]=bits(p.z);dst[2]=bits(p.stride);dst[3]=bits(p.morph);
                        dst[4]=bits(dir&1?3000.f:-3000.f);dst[5]=bits(dir&4?0.f:1000.f);
                        dst[6]=bits(dir&2?3000.f:-3000.f);dst[7]=j*(compact?8:12)+v;dst[8]=compact;
                        refs.push_back({(!upper?floor:below?ceiling:h)*plate,below?-1.f:1.f,
                            !upper?tint.floor:below?tint.soffit:0u,!upper?1u:below?2u:0u,x,z,d});
                    }
                }
            }
        },&w.terrainError[key]);
    }
    gpu.run(unsigned(refs.size()));
    int bad=0,dyes=0,walls=0;
    for(unsigned i=0;i<refs.size();i+=4) {
        auto e=refs[i];
        unsigned corners=0;
        for(unsigned j=i;j<i+4;++j) {
            auto* values=gpu.data+input+j*16;
            auto f=[&](int k){return std::bit_cast<float>(values[k]);};
            int x=int(f(9))-e.x,z=int(f(11))-e.z;
            if((x==0 || x==e.d) && (z==0 || z==e.d)) corners|=1u<<((x!=0)+2*(z!=0));
            if(std::abs(f(10)-e.y)>.001f || f(12)!=e.ny || values[13]!=e.material) ++bad;
            if(values[15]&0x80000000u) ++bad;
            walls+=values[15]&0x7fffffffu;
            if(e.material) {++dyes;if(values[14]!=e.dye) ++bad;}
        }
        if(corners!=15) ++bad;
    }
    std::cout<<"Vertices "<<refs.size()<<" dye checks "<<dyes<<" wall vertex comparisons "<<walls<<" failures "<<bad<<"\n";
    return bad || !dyes || !walls;
}
