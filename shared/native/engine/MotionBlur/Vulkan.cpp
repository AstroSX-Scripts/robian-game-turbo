#include "MotionBlur.h"
#include "shaders.h"
#include "upscale_spirv.h"
#include "color_spirv.h"
#include "fxaa_spirv.h"
#include "smaa_spirv.h"
#include "frame_blend_spirv.h"
#include "SmaaTextures.h"
#include "../Hook.h"
#include "../VirtualScreen.h"
#include "../VirtualTexture.h"
#include "../VirtualMsaa.h"
#include "../SceneTap/SceneTapVulkan.h"
#include <android/log.h>
#include <dlfcn.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <vector>
#include <time.h>

// Vulkan motion blur and upscaler. Frame generation is not implemented here:
// FrameGenV2 receives Vulkan frames through its own redirected window (see
// FrameGenV2/).
namespace virtual_blur {
namespace {
#define DEVICE_API(X) X(GetSwapchainImagesKHR) X(DeviceWaitIdle) X(QueueSubmit) \
 X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindImageMemory) \
 X(CreateImageView) X(DestroyImageView) X(CreateSampler) X(DestroySampler) X(CreateShaderModule) X(DestroyShaderModule) \
 X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreatePipelineLayout) X(DestroyPipelineLayout) \
 X(CreateComputePipelines) X(DestroyPipeline) X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
 X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) X(ResetCommandBuffer) X(BeginCommandBuffer) X(EndCommandBuffer) \
 X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) X(CreateSemaphore) X(DestroySemaphore) \
 X(CmdPipelineBarrier) X(CmdBlitImage) X(CmdCopyImage) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdDispatch) \
 X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) X(MapMemory) X(UnmapMemory) X(CmdCopyBufferToImage)
struct Api {
#define DECLARE(name) PFN_vk##name name=nullptr;
    DEVICE_API(DECLARE)
#undef DECLARE
};
PFN_vkCreateDevice originalCreateDevice=nullptr;
PFN_vkDestroyDevice originalDestroyDevice=nullptr;
PFN_vkGetDeviceQueue originalGetQueue=nullptr;
PFN_vkGetDeviceQueue2 originalGetQueue2=nullptr;
PFN_vkDestroySwapchainKHR originalDestroySwapchain=nullptr;
PFN_vkGetDeviceProcAddr deviceProc=nullptr;
PFN_vkGetPhysicalDeviceMemoryProperties memoryProperties=nullptr;
PFN_vkGetPhysicalDeviceQueueFamilyProperties familyProperties=nullptr;
PFN_vkGetPhysicalDeviceFormatProperties formatProperties=nullptr;
PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR surfaceCaps=nullptr;
std::once_flag installOnce;
std::atomic_bool installed{false};
uint64_t nowNs(){timespec t{};clock_gettime(CLOCK_MONOTONIC,&t);return uint64_t(t.tv_sec)*1000000000+t.tv_nsec;}
struct Device {
    VkDevice handle;VkPhysicalDevice physical;Api api;
    VkPhysicalDeviceMemoryProperties memory{};
    std::vector<VkQueueFamilyProperties> families;
    unsigned createdFamilies=0;bool protectedQueues=false,ready=false;
    // The queue family of a device created with exactly one, else UINT32_MAX.
    uint32_t onlyFamily=UINT32_MAX;
};
struct Image {VkImage handle=VK_NULL_HANDLE;VkDeviceMemory memory=VK_NULL_HANDLE;VkImageView view=VK_NULL_HANDLE;};
struct Slot {
    VkCommandBuffer command=VK_NULL_HANDLE;
    VkFence fence=VK_NULL_HANDLE;
    VkSemaphore ready=VK_NULL_HANDLE;
};
struct Chain {
    std::shared_ptr<Device> device;
    VkSwapchainKHR handle;VkExtent2D extent,historyExtent;VkFormat format;
    Settings options;
    std::vector<uint32_t> sharing;
    std::vector<VkImage> images;std::vector<Slot> slots;
    Image frames[2],raw,flow,output,guide;
    VkSampler sampler=VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptors=VK_NULL_HANDLE;
    VkPipelineLayout layout=VK_NULL_HANDLE;
    VkPipeline pipelines[4]{};VkDescriptorPool descriptorsPool=VK_NULL_HANDLE;
    VkDescriptorSet sets[4]{};VkCommandPool commands=VK_NULL_HANDLE;
    uint32_t family=UINT32_MAX,write=0,generation=0;uint64_t last=0,memoryBytes=0;
    bool prepared=false,initialized=false,history=false,failed=false,announced=false,colorAnnounced=false;
    VkQueue queue = VK_NULL_HANDLE;
    std::mutex mutex;
    Chain(std::shared_ptr<Device> d,VkSwapchainKHR chain,const VkSwapchainCreateInfoKHR& info):
        device(d),handle(chain),extent(info.imageExtent),format(info.imageFormat){
        options=settings();historyExtent={(extent.width+options.scale-1)/options.scale,(extent.height+options.scale-1)/options.scale};
        if(info.imageSharingMode==VK_SHARING_MODE_CONCURRENT&&info.pQueueFamilyIndices)
            sharing.assign(info.pQueueFamilyIndices,info.pQueueFamilyIndices+info.queueFamilyIndexCount);
    }
    ~Chain(){release();}
    void release(){
        auto& a=device->api;auto d=device->handle;
        // Retirement is outside the per-frame path. Drain both submissions and present waits.
        if(prepared||commands)a.DeviceWaitIdle(d);
        for(auto& s:slots){
            if(s.fence)a.DestroyFence(d,s.fence,nullptr);
            if(s.ready)a.DestroySemaphore(d,s.ready,nullptr);
        }
        if(commands)a.DestroyCommandPool(d,commands,nullptr);
        for(auto p:pipelines)if(p)a.DestroyPipeline(d,p,nullptr);
        if(descriptorsPool)a.DestroyDescriptorPool(d,descriptorsPool,nullptr);
        if(layout)a.DestroyPipelineLayout(d,layout,nullptr);
        if(descriptors)a.DestroyDescriptorSetLayout(d,descriptors,nullptr);
        if(sampler)a.DestroySampler(d,sampler,nullptr);
        for(auto i:{frames[0],frames[1],raw,flow,output,guide}){
            if(i.view)a.DestroyImageView(d,i.view,nullptr);
            if(i.handle)a.DestroyImage(d,i.handle,nullptr);
            if(i.memory)a.FreeMemory(d,i.memory,nullptr);
        }
    }
};
struct Queue {std::shared_ptr<Device> device;uint32_t family;};
std::mutex registry;
std::map<VkDevice,std::shared_ptr<Device>> devices;
std::map<VkQueue,Queue> queues;
std::map<VkSwapchainKHR,std::shared_ptr<Chain>> chains;
struct UpscaleChain;
std::map<VkSwapchainKHR,std::shared_ptr<UpscaleChain>> upscaleChains;
struct AntiAliasChain;
std::map<VkSwapchainKHR,std::shared_ptr<AntiAliasChain>> antiAliasChains;
VkDevice antiAliasDevice(const AntiAliasChain& chain);
struct BlendChain;
std::map<VkSwapchainKHR,std::shared_ptr<BlendChain>> blendChains;
VkDevice blendDevice(const BlendChain& chain);
VkDevice upscaleDevice(const UpscaleChain& chain);
std::shared_ptr<Device> findDevice(VkDevice device){std::lock_guard<std::mutex> lock(registry);auto i=devices.find(device);return i==devices.end()?nullptr:i->second;}
std::shared_ptr<Chain> findChain(VkSwapchainKHR chain) {
    std::lock_guard<std::mutex> lock(registry);
    auto found = chains.find(chain);
    return found == chains.end() ? nullptr : found->second;
}
VkResult createdDevice(VkPhysicalDevice physical,const VkDeviceCreateInfo* info,const VkAllocationCallbacks* allocator,VkDevice* out){
    VkResult result=rgt::scene_tap::createDevice(&virtual_texture::createDevice,originalCreateDevice,physical,info,allocator,out);
    if(result!=VK_SUCCESS||!out)return result;
    virtual_msaa::deviceCreated(physical,*out);
    auto d=std::make_shared<Device>();d->handle=*out;d->physical=physical;
    bool okay=true;
#define LOAD(name) d->api.name=reinterpret_cast<PFN_vk##name>(deviceProc(*out,"vk" #name));okay=okay&&d->api.name;
    DEVICE_API(LOAD)
#undef LOAD
    if(info&&info->queueCreateInfoCount==1&&info->pQueueCreateInfos)d->onlyFamily=info->pQueueCreateInfos[0].queueFamilyIndex;
    if(info){d->createdFamilies=info->queueCreateInfoCount;for(uint32_t i=0;i<info->queueCreateInfoCount;++i)
        d->protectedQueues=d->protectedQueues||bool(info->pQueueCreateInfos[i].flags&VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT);}
    if(memoryProperties)memoryProperties(physical,&d->memory);else okay=false;
    uint32_t count=0;if(familyProperties){familyProperties(physical,&count,nullptr);d->families.resize(count);familyProperties(physical,&count,d->families.data());}else okay=false;
    d->ready=okay;
    std::lock_guard<std::mutex> lock(registry);devices[*out]=d;
    return result;
}
void gotQueue(VkDevice device,uint32_t family,uint32_t index,VkQueue* queue){
    originalGetQueue(device,family,index,queue);auto d=findDevice(device);if(!d||!queue||!*queue)return;
    std::lock_guard<std::mutex> lock(registry);queues[*queue]={d,family};
}
void gotQueue2(VkDevice device,const VkDeviceQueueInfo2* info,VkQueue* queue){
    originalGetQueue2(device,info,queue);auto d=findDevice(device);if(!d||!queue||!*queue||!info||info->flags)return;
    std::lock_guard<std::mutex> lock(registry);queues[*queue]={d,info->queueFamilyIndex};
}
void destroyedChain(VkDevice device,VkSwapchainKHR handle,const VkAllocationCallbacks* allocator){
    std::shared_ptr<Chain> retired;std::shared_ptr<UpscaleChain> retiredUpscale;std::shared_ptr<AntiAliasChain> retiredAntiAlias;
    std::shared_ptr<BlendChain> retiredBlend;
    {std::lock_guard<std::mutex> lock(registry);auto i=chains.find(handle);if(i!=chains.end()){retired=std::move(i->second);chains.erase(i);}
        auto b=blendChains.find(handle);if(b!=blendChains.end()){retiredBlend=std::move(b->second);blendChains.erase(b);}
        auto u=upscaleChains.find(handle);if(u!=upscaleChains.end()){retiredUpscale=std::move(u->second);upscaleChains.erase(u);}
        auto f=antiAliasChains.find(handle);if(f!=antiAliasChains.end()){retiredAntiAlias=std::move(f->second);antiAliasChains.erase(f);}}
    rgt::scene_tap::destroySwapchain(handle);
    retired.reset();retiredUpscale.reset();retiredAntiAlias.reset();retiredBlend.reset();originalDestroySwapchain(device,handle,allocator);
}
void destroyedDevice(VkDevice device,const VkAllocationCallbacks* allocator){
    std::vector<std::shared_ptr<Chain>> retired;std::vector<std::shared_ptr<UpscaleChain>> retiredUpscale;
    std::vector<std::shared_ptr<AntiAliasChain>> retiredAntiAlias;std::vector<std::shared_ptr<BlendChain>> retiredBlend;
    {std::lock_guard<std::mutex> lock(registry);
        for(auto i=blendChains.begin();i!=blendChains.end();)if(blendDevice(*i->second)==device){retiredBlend.push_back(std::move(i->second));i=blendChains.erase(i);}else ++i;
        for(auto i=antiAliasChains.begin();i!=antiAliasChains.end();)if(antiAliasDevice(*i->second)==device){retiredAntiAlias.push_back(std::move(i->second));i=antiAliasChains.erase(i);}else ++i;
        for(auto i=chains.begin();i!=chains.end();)if(i->second->device->handle==device){retired.push_back(std::move(i->second));i=chains.erase(i);}else ++i;
        for(auto i=upscaleChains.begin();i!=upscaleChains.end();)if(upscaleDevice(*i->second)==device){retiredUpscale.push_back(std::move(i->second));i=upscaleChains.erase(i);}else ++i;
        for(auto i=queues.begin();i!=queues.end();)if(i->second.device->handle==device)i=queues.erase(i);else ++i;
        devices.erase(device);}
    retired.clear();retiredUpscale.clear();retiredAntiAlias.clear();retiredBlend.clear();rgt::scene_tap::destroyDevice(device);virtual_texture::deviceDestroyed(device);virtual_msaa::deviceDestroyed(device);originalDestroyDevice(device,allocator);
}
bool allocate(Chain& s,Image& image,uint32_t width,uint32_t height,VkImageUsageFlags usage,
              VkFormat format=VK_FORMAT_R8G8B8A8_UNORM){
    auto& a=s.device->api;auto d=s.device->handle;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};info.imageType=VK_IMAGE_TYPE_2D;info.format=format;
    info.extent={width,height,1};info.mipLevels=info.arrayLayers=1;info.samples=VK_SAMPLE_COUNT_1_BIT;
    info.tiling=VK_IMAGE_TILING_OPTIMAL;info.usage=usage;info.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
    if(a.CreateImage(d,&info,nullptr,&image.handle)!=VK_SUCCESS)return false;
    VkMemoryRequirements req{};a.GetImageMemoryRequirements(d,image.handle,&req);
    uint64_t budget=uint64_t(s.options.memoryMb)*1024*1024;
    if(req.size>budget||s.memoryBytes+req.size>budget)return false;
    uint32_t memory=UINT32_MAX;
    for(uint32_t i=0;i<s.device->memory.memoryTypeCount;++i)if((req.memoryTypeBits&(1u<<i))&&
        (s.device->memory.memoryTypes[i].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)){memory=i;break;}
    if(memory==UINT32_MAX)return false;
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};allocation.allocationSize=req.size;allocation.memoryTypeIndex=memory;
    if(a.AllocateMemory(d,&allocation,nullptr,&image.memory)!=VK_SUCCESS||a.BindImageMemory(d,image.handle,image.memory,0)!=VK_SUCCESS)return false;
    s.memoryBytes+=req.size;
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};view.image=image.handle;view.viewType=VK_IMAGE_VIEW_TYPE_2D;view.format=info.format;
    view.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    return a.CreateImageView(d,&view,nullptr,&image.view)==VK_SUCCESS;
}
bool pipeline(Chain& s,const uint32_t* code,size_t bytes,VkPipeline& out,const char* name){
    auto& a=s.device->api;auto d=s.device->handle;VkShaderModule module=VK_NULL_HANDLE;
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};info.codeSize=bytes;info.pCode=code;
    VkResult moduleResult=a.CreateShaderModule(d,&info,nullptr,&module);
    if(moduleResult!=VK_SUCCESS){__android_log_print(ANDROID_LOG_WARN,"VirtualMotionBlur","Shader module %s failed VkResult=%d",name,int(moduleResult));return false;}
    VkComputePipelineCreateInfo p{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};p.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    p.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;p.stage.module=module;p.stage.pName="main";p.layout=s.layout;
    VkResult result=a.CreateComputePipelines(d,VK_NULL_HANDLE,1,&p,nullptr,&out);a.DestroyShaderModule(d,module,nullptr);
    if(result!=VK_SUCCESS){
        __android_log_print(ANDROID_LOG_WARN,"VirtualMotionBlur","Compute pipeline %s failed VkResult=%d",name,int(result));
        if(out)a.DestroyPipeline(d,out,nullptr);
        out=VK_NULL_HANDLE;return false;
    }
    return true;
}
bool initialize(Chain& s,uint32_t family){
    auto& a=s.device->api;auto d=s.device->handle;
    if(s.device->protectedQueues||family>=s.device->families.size())return false;
    auto required=VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT;
    if((s.device->families[family].queueFlags&required)!=required)return false;
    if(s.sharing.empty()&&s.device->createdFamilies!=1)return false;
    if(!s.sharing.empty()&&std::find(s.sharing.begin(),s.sharing.end(),family)==s.sharing.end())return false;
    uint32_t count=0;
    if(a.GetSwapchainImagesKHR(d,s.handle,&count,nullptr)!=VK_SUCCESS||!count)return false;
    s.images.resize(count);if(a.GetSwapchainImagesKHR(d,s.handle,&count,s.images.data())!=VK_SUCCESS)return false;
    for(auto& image:s.frames)if(!allocate(s,image,s.historyExtent.width,s.historyExtent.height,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT))return false;
    if(s.options.scale>1&&!allocate(s,s.raw,s.extent.width,s.extent.height,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT))return false;
    if(!allocate(s,s.flow,(s.historyExtent.width+15)/16,(s.historyExtent.height+15)/16,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_STORAGE_BIT)||
       !allocate(s,s.guide,1,1,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_STORAGE_BIT)||
       !allocate(s,s.output,s.extent.width,s.extent.height,VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_STORAGE_BIT))return false;
    VkSamplerCreateInfo sample{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};sample.minFilter=sample.magFilter=VK_FILTER_LINEAR;
    sample.addressModeU=sample.addressModeV=sample.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if(a.CreateSampler(d,&sample,nullptr,&s.sampler)!=VK_SUCCESS)return false;
    VkDescriptorSetLayoutBinding bindings[8]{};
    for(unsigned i=0;i<8;++i){bindings[i].binding=i;bindings[i].descriptorCount=1;bindings[i].stageFlags=VK_SHADER_STAGE_COMPUTE_BIT;
        bindings[i].descriptorType=i==2||i==4||i==6?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;}
    VkDescriptorSetLayoutCreateInfo setLayout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};setLayout.bindingCount=8;setLayout.pBindings=bindings;
    if(a.CreateDescriptorSetLayout(d,&setLayout,nullptr,&s.descriptors)!=VK_SUCCESS)return false;
    VkPushConstantRange constants{VK_SHADER_STAGE_COMPUTE_BIT,0,32};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};layout.setLayoutCount=1;layout.pSetLayouts=&s.descriptors;
    layout.pushConstantRangeCount=1;layout.pPushConstantRanges=&constants;
    if(a.CreatePipelineLayout(d,&layout,nullptr,&s.layout)!=VK_SUCCESS||!pipeline(s,guideShader,sizeof(guideShader),s.pipelines[0],"guide")||
       !pipeline(s,motionShader,sizeof(motionShader),s.pipelines[1],"motion")||!pipeline(s,resolveShader,sizeof(resolveShader),s.pipelines[2],"resolve")||
       !pipeline(s,colorShader,sizeof(colorShader),s.pipelines[3],"color"))return false;
    VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,20},{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,12}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pool.maxSets=4;pool.poolSizeCount=2;pool.pPoolSizes=sizes;
    if(a.CreateDescriptorPool(d,&pool,nullptr,&s.descriptorsPool)!=VK_SUCCESS)return false;
    VkDescriptorSetLayout layouts[]={s.descriptors,s.descriptors,s.descriptors,s.descriptors};VkDescriptorSetAllocateInfo sets{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    sets.descriptorPool=s.descriptorsPool;sets.descriptorSetCount=4;sets.pSetLayouts=layouts;
    if(a.AllocateDescriptorSets(d,&sets,s.sets)!=VK_SUCCESS)return false;
    for(unsigned n=0;n<4;++n){
        unsigned current=n%2;
        Image images[]={s.frames[1-current],n>=2&&s.raw.handle?s.raw:s.frames[current],s.flow,s.flow,s.output,s.guide,s.guide,s.frames[current]};
        VkDescriptorImageInfo imageInfo[8]{};VkWriteDescriptorSet writes[8]{};
        for(unsigned i=0;i<8;++i){imageInfo[i]={bindings[i].descriptorType==VK_DESCRIPTOR_TYPE_STORAGE_IMAGE?VK_NULL_HANDLE:s.sampler,images[i].view,VK_IMAGE_LAYOUT_GENERAL};
            writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[i].dstSet=s.sets[n];writes[i].dstBinding=i;writes[i].descriptorCount=1;
            writes[i].descriptorType=bindings[i].descriptorType;writes[i].pImageInfo=&imageInfo[i];}
        // Resolve uses full-detail raw input; estimation uses the smaller history.
        a.UpdateDescriptorSets(d,8,writes,0,nullptr);
    }
    VkCommandPoolCreateInfo commandPool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};commandPool.queueFamilyIndex=family;commandPool.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    if(a.CreateCommandPool(d,&commandPool,nullptr,&s.commands)!=VK_SUCCESS)return false;
    s.family=family;s.slots.resize(count);
    for(auto& slot:s.slots){
        VkCommandBufferAllocateInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};command.commandPool=s.commands;command.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;command.commandBufferCount=1;
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};fence.flags=VK_FENCE_CREATE_SIGNALED_BIT;VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if(a.AllocateCommandBuffers(d,&command,&slot.command)!=VK_SUCCESS||a.CreateFence(d,&fence,nullptr,&slot.fence)!=VK_SUCCESS||a.CreateSemaphore(d,&semaphore,nullptr,&slot.ready)!=VK_SUCCESS)return false;
    }
    return true;
}
void barrier(const Api& api,VkCommandBuffer cmd,VkImage image,VkImageLayout from,VkImageLayout to,VkAccessFlags destination){
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};b.oldLayout=from;b.newLayout=to;
    b.srcAccessMask=from==VK_IMAGE_LAYOUT_UNDEFINED?0:VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;b.dstAccessMask=destination;
    b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.image=image;b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    api.CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,1,&b);
}
void barrier(Chain& s,VkCommandBuffer cmd,VkImage image,VkImageLayout from,VkImageLayout to,VkAccessFlags destination){
    barrier(s.device->api,cmd,image,from,to,destination);
}
bool record(Chain& s,Slot& slot,uint32_t index,bool blurFrame,float strength,const Settings& color,bool correct){
    auto& a=s.device->api;auto cmd=slot.command;
    if(a.ResetCommandBuffer(cmd,0)!=VK_SUCCESS)return false;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if(a.BeginCommandBuffer(cmd,&begin)!=VK_SUCCESS)return false;
    if(!s.initialized)for(auto i:{s.frames[0],s.frames[1],s.raw,s.flow,s.output,s.guide})
        if(i.handle)barrier(s,cmd,i.handle,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT);
    auto image=s.images[index];auto current=s.frames[s.write].handle;
    barrier(s,cmd,image,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_ACCESS_TRANSFER_READ_BIT);
    barrier(s,cmd,current,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageBlit blit{};blit.srcSubresource=blit.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    blit.srcOffsets[1]=blit.dstOffsets[1]={int32_t(s.extent.width),int32_t(s.extent.height),1};
    if(s.raw.handle){
        barrier(s,cmd,s.raw.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT);
        a.CmdBlitImage(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,s.raw.handle,VK_IMAGE_LAYOUT_GENERAL,1,&blit,VK_FILTER_NEAREST);
        barrier(s,cmd,s.raw.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT);
    }
    blit.dstOffsets[1]={int32_t(s.historyExtent.width),int32_t(s.historyExtent.height),1};
    a.CmdBlitImage(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,current,VK_IMAGE_LAYOUT_GENERAL,1,&blit,s.options.scale>1?VK_FILTER_LINEAR:VK_FILTER_NEAREST);
    barrier(s,cmd,current,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT);
    if(blurFrame){
        for(unsigned stage=0;stage<3u;++stage){
            float constants[]={float(stage==2?s.extent.width:s.historyExtent.width),float(stage==2?s.extent.height:s.historyExtent.height),
                strength,s.options.debug?1.f:0.f,float(s.extent.width)/s.historyExtent.width,float(s.extent.height)/s.historyExtent.height};
            a.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.layout,0,1,&s.sets[s.write+(stage==2?2:0)],0,nullptr);
            a.CmdPushConstants(cmd,s.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(constants),constants);
            Image out=stage==0?s.guide:stage==1?s.flow:s.output;
            barrier(s,cmd,out.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_WRITE_BIT);
            a.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.pipelines[stage]);
            uint32_t w=stage==0?1:stage==1?(s.historyExtent.width+15)/16:s.extent.width;
            uint32_t h=stage==0?1:stage==1?(s.historyExtent.height+15)/16:s.extent.height;
            a.CmdDispatch(cmd,(w+7)/8,(h+7)/8,1);
            barrier(s,cmd,out.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,stage==2?VK_ACCESS_TRANSFER_READ_BIT:VK_ACCESS_SHADER_READ_BIT);
        }
    }else if(correct){
        // No blur this frame: the color pass works on a full-size copy.
        barrier(s,cmd,s.output.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT);
        blit.dstOffsets[1]=blit.srcOffsets[1];
        a.CmdBlitImage(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,s.output.handle,VK_IMAGE_LAYOUT_GENERAL,1,&blit,VK_FILTER_NEAREST);
    }
    if(correct){
        barrier(s,cmd,s.output.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        float constants[]={float(s.extent.width),float(s.extent.height),0.f,0.f,color.colorRed,color.colorGreen,color.colorBlue,color.colorSaturation};
        a.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.layout,0,1,&s.sets[s.write+2],0,nullptr);
        a.CmdPushConstants(cmd,s.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(constants),constants);
        a.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.pipelines[3]);
        a.CmdDispatch(cmd,(s.extent.width+7)/8,(s.extent.height+7)/8,1);
        barrier(s,cmd,s.output.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_READ_BIT);
    }
    const bool written=blurFrame||correct;
    if(written){
        barrier(s,cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT);
        blit.dstOffsets[1]=blit.srcOffsets[1];
        a.CmdBlitImage(cmd,s.output.handle,VK_IMAGE_LAYOUT_GENERAL,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,VK_FILTER_NEAREST);
    }
    barrier(s,cmd,image,written?VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,0);
    return a.EndCommandBuffer(cmd)==VK_SUCCESS;
}
// Upscaler. The game renders its own extent into the top-left corner of
// full-size swapchain images (a framebuffer may be smaller than its
// attachments). At present the corner is copied out bit for bit and scaled
// back over the whole image, so the game's channel order and sRGB encoding
// pass through unchanged and SGSR sees the gamma-encoded values it expects.
// FXAA and SMAA over one image: input (an RGBA8 view, sampled) -> output
// (RGBA8, storage), both |extent|. Each mode is made the first time it is used.
struct AntiAliasUnit {
    VkExtent2D extent{};
    VkImageView input=VK_NULL_HANDLE;
    Image output;
    VkSampler linear=VK_NULL_HANDLE,point=VK_NULL_HANDLE;
    bool outputInitialized=false;
    VkDescriptorSetLayout fxaaDescriptors=VK_NULL_HANDLE;VkPipelineLayout fxaaLayout=VK_NULL_HANDLE;
    VkPipeline fxaaPipeline=VK_NULL_HANDLE;VkDescriptorPool fxaaPool=VK_NULL_HANDLE;VkDescriptorSet fxaaSet=VK_NULL_HANDLE;
    bool fxaaReady=false,fxaaFailed=false;
    // SMAA: edges, then blending weights, then the blend into output. The
    // lookup textures are uploaded from staging by the first pass recorded.
    Image edges,blend,area,search;
    VkBuffer staging=VK_NULL_HANDLE;VkDeviceMemory stagingMemory=VK_NULL_HANDLE;
    VkDescriptorSetLayout smaaDescriptors=VK_NULL_HANDLE;VkPipelineLayout smaaLayout=VK_NULL_HANDLE;
    VkPipeline smaaPipelines[3]{};VkDescriptorPool smaaPool=VK_NULL_HANDLE;VkDescriptorSet smaaSets[3]{};
    bool smaaReady=false,smaaFailed=false,smaaInitialized=false;
    // The mode last logged as active.
    int announced=AntiAliasOff;
    void release(const Device& device){
        auto& a=device.api;auto d=device.handle;
        for(VkPipeline* p:{&fxaaPipeline,&smaaPipelines[0],&smaaPipelines[1],&smaaPipelines[2]})
            if(*p){a.DestroyPipeline(d,*p,nullptr);*p=VK_NULL_HANDLE;}
        for(VkDescriptorPool* p:{&fxaaPool,&smaaPool})if(*p){a.DestroyDescriptorPool(d,*p,nullptr);*p=VK_NULL_HANDLE;}
        for(VkPipelineLayout* l:{&fxaaLayout,&smaaLayout})if(*l){a.DestroyPipelineLayout(d,*l,nullptr);*l=VK_NULL_HANDLE;}
        for(VkDescriptorSetLayout* l:{&fxaaDescriptors,&smaaDescriptors})if(*l){a.DestroyDescriptorSetLayout(d,*l,nullptr);*l=VK_NULL_HANDLE;}
        for(VkSampler* sampler:{&linear,&point})if(*sampler){a.DestroySampler(d,*sampler,nullptr);*sampler=VK_NULL_HANDLE;}
        if(staging){a.DestroyBuffer(d,staging,nullptr);staging=VK_NULL_HANDLE;}
        if(stagingMemory){a.FreeMemory(d,stagingMemory,nullptr);stagingMemory=VK_NULL_HANDLE;}
        for(Image* i:{&output,&edges,&blend,&area,&search}){
            if(i->view)a.DestroyImageView(d,i->view,nullptr);
            if(i->handle)a.DestroyImage(d,i->handle,nullptr);
            if(i->memory)a.FreeMemory(d,i->memory,nullptr);
            *i=Image{};
        }
        fxaaSet=VK_NULL_HANDLE;for(auto& set:smaaSets)set=VK_NULL_HANDLE;
        fxaaReady=smaaReady=outputInitialized=smaaInitialized=false;
    }
};
struct UpscaleChain {
    std::shared_ptr<Device> device;
    VkSwapchainKHR handle=VK_NULL_HANDLE;
    VkExtent2D input{},output{};VkFormat format=VK_FORMAT_UNDEFINED;
    uint32_t family=UINT32_MAX;
    std::vector<VkImage> images;std::vector<Slot> slots;
    // source: the corner, in the swapchain format (blits) viewed as RGBA8 (shader).
    // result: the SGSR output, copied bit for bit into the swapchain image.
    Image source,result;
    // Anti-aliasing of the corner before it is upscaled: source -> its
    // output, copied back into source.
    AntiAliasUnit antiAlias;
    VkSampler sampler=VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptors=VK_NULL_HANDLE;
    VkPipelineLayout layout=VK_NULL_HANDLE;
    VkPipeline pipelines[2]{};
    VkDescriptorPool pool=VK_NULL_HANDLE;VkDescriptorSet set=VK_NULL_HANDLE;
    VkCommandPool commands=VK_NULL_HANDLE;
    bool initialized=false,failed=false;int announced=-1;
    std::mutex mutex;
    ~UpscaleChain(){release();}
    void release(){
        if(!device)return;
        auto& a=device->api;auto d=device->handle;
        if(commands||!slots.empty())a.DeviceWaitIdle(d);
        for(auto& s:slots){
            if(s.fence)a.DestroyFence(d,s.fence,nullptr);
            if(s.ready)a.DestroySemaphore(d,s.ready,nullptr);
        }
        slots.clear();
        if(commands)a.DestroyCommandPool(d,commands,nullptr);
        for(auto& p:pipelines)if(p){a.DestroyPipeline(d,p,nullptr);p=VK_NULL_HANDLE;}
        antiAlias.release(*device);
        if(pool)a.DestroyDescriptorPool(d,pool,nullptr);
        if(layout)a.DestroyPipelineLayout(d,layout,nullptr);
        if(descriptors)a.DestroyDescriptorSetLayout(d,descriptors,nullptr);
        if(sampler)a.DestroySampler(d,sampler,nullptr);
        for(auto* i:{&source,&result}){
            if(i->view)a.DestroyImageView(d,i->view,nullptr);
            if(i->handle)a.DestroyImage(d,i->handle,nullptr);
            if(i->memory)a.FreeMemory(d,i->memory,nullptr);
            *i=Image{};
        }
        commands=VK_NULL_HANDLE;pool=VK_NULL_HANDLE;layout=VK_NULL_HANDLE;descriptors=VK_NULL_HANDLE;sampler=VK_NULL_HANDLE;
    }
};
VkDevice upscaleDevice(const UpscaleChain& chain){return chain.device?chain.device->handle:VK_NULL_HANDLE;}
std::shared_ptr<UpscaleChain> findUpscale(VkSwapchainKHR chain){
    std::lock_guard<std::mutex> lock(registry);
    auto found=upscaleChains.find(chain);
    return found==upscaleChains.end()?nullptr:found->second;
}
bool upscaleFormat(VkFormat format){
    return format==VK_FORMAT_R8G8B8A8_UNORM||format==VK_FORMAT_R8G8B8A8_SRGB||
           format==VK_FORMAT_B8G8R8A8_UNORM||format==VK_FORMAT_B8G8R8A8_SRGB;
}
bool allocateDeviceImage(const Device& device,Image& image,VkExtent2D extent,VkFormat format,VkImageUsageFlags usage,
                         VkImageCreateFlags flags,VkFormat viewFormat){
    auto& a=device.api;auto d=device.handle;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};info.flags=flags;info.imageType=VK_IMAGE_TYPE_2D;info.format=format;
    info.extent={extent.width,extent.height,1};info.mipLevels=info.arrayLayers=1;info.samples=VK_SAMPLE_COUNT_1_BIT;
    info.tiling=VK_IMAGE_TILING_OPTIMAL;info.usage=usage;info.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
    if(a.CreateImage(d,&info,nullptr,&image.handle)!=VK_SUCCESS){image.handle=VK_NULL_HANDLE;return false;}
    VkMemoryRequirements req{};a.GetImageMemoryRequirements(d,image.handle,&req);
    uint32_t memory=UINT32_MAX;
    for(uint32_t i=0;i<device.memory.memoryTypeCount;++i)if((req.memoryTypeBits&(1u<<i))&&
        (device.memory.memoryTypes[i].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)){memory=i;break;}
    if(memory==UINT32_MAX)return false;
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};allocation.allocationSize=req.size;allocation.memoryTypeIndex=memory;
    if(a.AllocateMemory(d,&allocation,nullptr,&image.memory)!=VK_SUCCESS){image.memory=VK_NULL_HANDLE;return false;}
    if(a.BindImageMemory(d,image.handle,image.memory,0)!=VK_SUCCESS)return false;
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};view.image=image.handle;view.viewType=VK_IMAGE_VIEW_TYPE_2D;view.format=viewFormat;
    view.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    if(a.CreateImageView(d,&view,nullptr,&image.view)!=VK_SUCCESS){image.view=VK_NULL_HANDLE;return false;}
    return true;
}
bool allocateUpscaleImage(UpscaleChain& u,Image& image,VkExtent2D extent,VkFormat format,VkImageUsageFlags usage,
                          VkImageCreateFlags flags,VkFormat viewFormat){
    return allocateDeviceImage(*u.device,image,extent,format,usage,flags,viewFormat);
}
bool computePipeline(const Device& device,VkPipelineLayout layout,const uint32_t* code,size_t bytes,VkPipeline& out){
    auto& a=device.api;auto d=device.handle;VkShaderModule module=VK_NULL_HANDLE;
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};info.codeSize=bytes;info.pCode=code;
    if(a.CreateShaderModule(d,&info,nullptr,&module)!=VK_SUCCESS)return false;
    VkComputePipelineCreateInfo p{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};p.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    p.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;p.stage.module=module;p.stage.pName="main";p.layout=layout;
    VkResult result=a.CreateComputePipelines(d,VK_NULL_HANDLE,1,&p,nullptr,&out);a.DestroyShaderModule(d,module,nullptr);
    if(result!=VK_SUCCESS){out=VK_NULL_HANDLE;return false;}
    return true;
}
bool upscalePipeline(UpscaleChain& u,const uint32_t* code,size_t bytes,VkPipeline& out){
    return computePipeline(*u.device,u.layout,code,bytes,out);
}
// The FXAA dispatch over a width x height image whose descriptor set is bound:
// binding 0 samples the input, binding 1 is the output.
void dispatchFxaa(const Api& a,VkCommandBuffer cmd,VkPipelineLayout layout,uint32_t width,uint32_t height){
    float constants[6];
    fxaaParameters(settings(),constants);
    constants[4]=float(width);constants[5]=float(height);
    a.CmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(constants),constants);
    a.CmdDispatch(cmd,(width+7)/8,(height+7)/8,1);
}
// Whether a swapchain like |info| can be enlarged and upscaled on |d|.
bool upscaleSupported(const std::shared_ptr<Device>& d,const VkSwapchainCreateInfoKHR& info,VkExtent2D to){
    if(!d||!d->ready||d->protectedQueues||d->createdFamilies!=1||d->onlyFamily>=d->families.size())return false;
    if(!(d->families[d->onlyFamily].queueFlags&VK_QUEUE_COMPUTE_BIT))return false;
    // Shared presentable images are not in the present layout the pass expects.
    if(info.presentMode==VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR||info.presentMode==VK_PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR)return false;
    if(!surfaceCaps||!formatProperties||info.imageArrayLayers!=1||(info.flags&VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR)||!upscaleFormat(info.imageFormat))return false;
    const VkExtent2D from=info.imageExtent;
    if(!from.width||!from.height||to.width<from.width||to.height<from.height||(to.width==from.width&&to.height==from.height)||
       uint64_t(to.width)*to.height>16777216)return false;
    VkSurfaceCapabilitiesKHR caps{};
    const auto transfers=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if(surfaceCaps(d->physical,info.surface,&caps)!=VK_SUCCESS||(caps.supportedUsageFlags&transfers)!=transfers||
       caps.maxImageExtent.width<to.width||caps.maxImageExtent.height<to.height)return false;
    VkFormatProperties swapchain{},work{};
    formatProperties(d->physical,info.imageFormat,&swapchain);formatProperties(d->physical,VK_FORMAT_R8G8B8A8_UNORM,&work);
    const auto blits=VK_FORMAT_FEATURE_BLIT_SRC_BIT|VK_FORMAT_FEATURE_BLIT_DST_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    const auto shader=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT|VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    return (swapchain.optimalTilingFeatures&blits)==blits&&(work.optimalTilingFeatures&shader)==shader;
}
// Everything that does not need the swapchain: done before it is created, so
// a failure leaves the game's own swapchain untouched.
bool prepareUpscale(UpscaleChain& u){
    auto& a=u.device->api;auto d=u.device->handle;
    if(!allocateUpscaleImage(u,u.source,u.input,u.format,
           VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,
           VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT,VK_FORMAT_R8G8B8A8_UNORM)||
       !allocateUpscaleImage(u,u.result,u.output,VK_FORMAT_R8G8B8A8_UNORM,
           VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,0,VK_FORMAT_R8G8B8A8_UNORM))return false;
    VkSamplerCreateInfo sample{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};sample.minFilter=sample.magFilter=VK_FILTER_LINEAR;
    sample.addressModeU=sample.addressModeV=sample.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if(a.CreateSampler(d,&sample,nullptr,&u.sampler)!=VK_SUCCESS)return false;
    VkDescriptorSetLayoutBinding bindings[2]{};
    for(unsigned i=0;i<2;++i){bindings[i].binding=i;bindings[i].descriptorCount=1;bindings[i].stageFlags=VK_SHADER_STAGE_COMPUTE_BIT;}
    bindings[0].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;bindings[1].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    VkDescriptorSetLayoutCreateInfo setLayout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};setLayout.bindingCount=2;setLayout.pBindings=bindings;
    if(a.CreateDescriptorSetLayout(d,&setLayout,nullptr,&u.descriptors)!=VK_SUCCESS)return false;
    VkPushConstantRange constants{VK_SHADER_STAGE_COMPUTE_BIT,0,24};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};layout.setLayoutCount=1;layout.pSetLayouts=&u.descriptors;
    layout.pushConstantRangeCount=1;layout.pPushConstantRanges=&constants;
    if(a.CreatePipelineLayout(d,&layout,nullptr,&u.layout)!=VK_SUCCESS||
       !upscalePipeline(u,sgsrUpscaleShader,sizeof(sgsrUpscaleShader),u.pipelines[0])||
       !upscalePipeline(u,sgsrQualityUpscaleShader,sizeof(sgsrQualityUpscaleShader),u.pipelines[1]))return false;
    VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1},{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pool.maxSets=1;pool.poolSizeCount=2;pool.pPoolSizes=sizes;
    if(a.CreateDescriptorPool(d,&pool,nullptr,&u.pool)!=VK_SUCCESS)return false;
    VkDescriptorSetAllocateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};set.descriptorPool=u.pool;set.descriptorSetCount=1;set.pSetLayouts=&u.descriptors;
    if(a.AllocateDescriptorSets(d,&set,&u.set)!=VK_SUCCESS)return false;
    VkDescriptorImageInfo images[]={{u.sampler,u.source.view,VK_IMAGE_LAYOUT_GENERAL},{VK_NULL_HANDLE,u.result.view,VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet writes[2]{};
    for(unsigned i=0;i<2;++i){writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[i].dstSet=u.set;writes[i].dstBinding=i;
        writes[i].descriptorCount=1;writes[i].descriptorType=bindings[i].descriptorType;writes[i].pImageInfo=&images[i];}
    a.UpdateDescriptorSets(d,2,writes,0,nullptr);
    VkCommandPoolCreateInfo commandPool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};commandPool.queueFamilyIndex=u.family;
    commandPool.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    return a.CreateCommandPool(d,&commandPool,nullptr,&u.commands)==VK_SUCCESS;
}
// Per-image command buffers, once the swapchain exists.
bool attachUpscale(UpscaleChain& u){
    auto& a=u.device->api;auto d=u.device->handle;
    uint32_t count=0;
    if(a.GetSwapchainImagesKHR(d,u.handle,&count,nullptr)!=VK_SUCCESS||!count)return false;
    u.images.resize(count);if(a.GetSwapchainImagesKHR(d,u.handle,&count,u.images.data())!=VK_SUCCESS)return false;
    u.slots.resize(count);
    for(auto& slot:u.slots){
        VkCommandBufferAllocateInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};command.commandPool=u.commands;
        command.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;command.commandBufferCount=1;
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};fence.flags=VK_FENCE_CREATE_SIGNALED_BIT;
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if(a.AllocateCommandBuffers(d,&command,&slot.command)!=VK_SUCCESS||a.CreateFence(d,&fence,nullptr,&slot.fence)!=VK_SUCCESS||
           a.CreateSemaphore(d,&semaphore,nullptr,&slot.ready)!=VK_SUCCESS)return false;
    }
    return true;
}
const char* antiAliasName(int mode){return mode==AntiAliasSmaa?"SMAA":"FXAA";}
// A descriptor set layout of |count| compute bindings: combined image
// samplers, but for storage images from |storage| on; its pipeline layout with
// |constants| bytes of push constants; and a pool for |sets| sets.
bool descriptorLayout(const Device& device,unsigned count,unsigned storage,uint32_t constants,uint32_t sets,
                      VkDescriptorSetLayout& descriptors,VkPipelineLayout& layout,VkDescriptorPool& pool){
    auto& a=device.api;auto d=device.handle;
    VkDescriptorSetLayoutBinding bindings[6]{};
    for(unsigned i=0;i<count;++i){bindings[i].binding=i;bindings[i].descriptorCount=1;bindings[i].stageFlags=VK_SHADER_STAGE_COMPUTE_BIT;
        bindings[i].descriptorType=i>=storage?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;}
    VkDescriptorSetLayoutCreateInfo setLayout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};setLayout.bindingCount=count;setLayout.pBindings=bindings;
    if(a.CreateDescriptorSetLayout(d,&setLayout,nullptr,&descriptors)!=VK_SUCCESS)return false;
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT,0,constants};
    VkPipelineLayoutCreateInfo pipelineLayout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};pipelineLayout.setLayoutCount=1;pipelineLayout.pSetLayouts=&descriptors;
    pipelineLayout.pushConstantRangeCount=1;pipelineLayout.pPushConstantRanges=&range;
    if(a.CreatePipelineLayout(d,&pipelineLayout,nullptr,&layout)!=VK_SUCCESS)return false;
    VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,storage*sets},{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,(count-storage)*sets}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};poolInfo.maxSets=sets;poolInfo.poolSizeCount=2;poolInfo.pPoolSizes=sizes;
    return a.CreateDescriptorPool(d,&poolInfo,nullptr,&pool)==VK_SUCCESS;
}
// Writes |count| bindings of |set|: |images[i]| with |samplers[i]|, or as
// storage images from |storage| on.
void writeSet(const Device& device,VkDescriptorSet set,unsigned count,unsigned storage,const VkImageView* images,const VkSampler* samplers){
    VkDescriptorImageInfo infos[6]{};VkWriteDescriptorSet writes[6]{};
    for(unsigned i=0;i<count;++i){
        infos[i]={i>=storage?VK_NULL_HANDLE:samplers[i],images[i],VK_IMAGE_LAYOUT_GENERAL};
        writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[i].dstSet=set;writes[i].dstBinding=i;writes[i].descriptorCount=1;
        writes[i].descriptorType=i>=storage?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;writes[i].pImageInfo=&infos[i];
    }
    device.api.UpdateDescriptorSets(device.handle,count,writes,0,nullptr);
}
bool allocateSets(const Device& device,VkDescriptorPool pool,VkDescriptorSetLayout layout,uint32_t count,VkDescriptorSet* out){
    VkDescriptorSetLayout layouts[3]={layout,layout,layout};
    VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};info.descriptorPool=pool;info.descriptorSetCount=count;info.pSetLayouts=layouts;
    return device.api.AllocateDescriptorSets(device.handle,&info,out)==VK_SUCCESS;
}
bool prepareAntiAliasCommon(const Device& device,AntiAliasUnit& u){
    auto& a=device.api;auto d=device.handle;
    if(!u.output.handle&&!allocateDeviceImage(device,u.output,u.extent,VK_FORMAT_R8G8B8A8_UNORM,
           VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,0,VK_FORMAT_R8G8B8A8_UNORM))return false;
    for(VkSampler* sampler:{&u.linear,&u.point}){
        if(*sampler)continue;
        VkSamplerCreateInfo sample{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sample.minFilter=sample.magFilter=sampler==&u.linear?VK_FILTER_LINEAR:VK_FILTER_NEAREST;
        sample.addressModeU=sample.addressModeV=sample.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if(a.CreateSampler(d,&sample,nullptr,sampler)!=VK_SUCCESS){*sampler=VK_NULL_HANDLE;return false;}
    }
    return true;
}
bool prepareFxaaUnit(const Device& device,AntiAliasUnit& u){
    if(!prepareAntiAliasCommon(device,u)||
       !descriptorLayout(device,2,1,24,1,u.fxaaDescriptors,u.fxaaLayout,u.fxaaPool)||
       !computePipeline(device,u.fxaaLayout,fxaaShader,sizeof(fxaaShader),u.fxaaPipeline)||
       !allocateSets(device,u.fxaaPool,u.fxaaDescriptors,1,&u.fxaaSet))return false;
    const VkImageView images[]={u.input,u.output.view};const VkSampler samplers[]={u.linear,VK_NULL_HANDLE};
    writeSet(device,u.fxaaSet,2,1,images,samplers);
    return true;
}
bool prepareSmaaUnit(const Device& device,AntiAliasUnit& u){
    auto& a=device.api;auto d=device.handle;
    const auto sampledStorage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_STORAGE_BIT;
    const auto lookup=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if(!prepareAntiAliasCommon(device,u)||
       !allocateDeviceImage(device,u.edges,u.extent,VK_FORMAT_R8G8B8A8_UNORM,sampledStorage,0,VK_FORMAT_R8G8B8A8_UNORM)||
       !allocateDeviceImage(device,u.blend,u.extent,VK_FORMAT_R8G8B8A8_UNORM,sampledStorage,0,VK_FORMAT_R8G8B8A8_UNORM)||
       !allocateDeviceImage(device,u.area,{uint32_t(smaaAreaWidth),uint32_t(smaaAreaHeight)},VK_FORMAT_R8G8_UNORM,lookup,0,VK_FORMAT_R8G8_UNORM)||
       !allocateDeviceImage(device,u.search,{uint32_t(smaaSearchWidth),uint32_t(smaaSearchHeight)},VK_FORMAT_R8_UNORM,lookup,0,VK_FORMAT_R8_UNORM))return false;
    // Both lookup textures in one host-visible staging buffer.
    const VkDeviceSize areaBytes=VkDeviceSize(smaaAreaWidth)*smaaAreaHeight*2,searchBytes=VkDeviceSize(smaaSearchWidth)*smaaSearchHeight;
    VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};buffer.size=areaBytes+searchBytes;
    buffer.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT;buffer.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
    if(a.CreateBuffer(d,&buffer,nullptr,&u.staging)!=VK_SUCCESS){u.staging=VK_NULL_HANDLE;return false;}
    VkMemoryRequirements req{};a.GetBufferMemoryRequirements(d,u.staging,&req);
    const auto hostFlags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t memory=UINT32_MAX;
    for(uint32_t i=0;i<device.memory.memoryTypeCount;++i)if((req.memoryTypeBits&(1u<<i))&&
        (device.memory.memoryTypes[i].propertyFlags&hostFlags)==hostFlags){memory=i;break;}
    if(memory==UINT32_MAX)return false;
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};allocation.allocationSize=req.size;allocation.memoryTypeIndex=memory;
    if(a.AllocateMemory(d,&allocation,nullptr,&u.stagingMemory)!=VK_SUCCESS){u.stagingMemory=VK_NULL_HANDLE;return false;}
    void* mapped=nullptr;
    if(a.BindBufferMemory(d,u.staging,u.stagingMemory,0)!=VK_SUCCESS||a.MapMemory(d,u.stagingMemory,0,VK_WHOLE_SIZE,0,&mapped)!=VK_SUCCESS)return false;
    std::memcpy(mapped,smaaAreaTexture,size_t(areaBytes));
    std::memcpy(static_cast<unsigned char*>(mapped)+areaBytes,smaaSearchTexture,size_t(searchBytes));
    a.UnmapMemory(d,u.stagingMemory);
    if(!descriptorLayout(device,6,5,32,3,u.smaaDescriptors,u.smaaLayout,u.smaaPool)||
       !computePipeline(device,u.smaaLayout,smaaEdgesShader,sizeof(smaaEdgesShader),u.smaaPipelines[0])||
       !computePipeline(device,u.smaaLayout,smaaWeightsShader,sizeof(smaaWeightsShader),u.smaaPipelines[1])||
       !computePipeline(device,u.smaaLayout,smaaBlendShader,sizeof(smaaBlendShader),u.smaaPipelines[2])||
       !allocateSets(device,u.smaaPool,u.smaaDescriptors,3,u.smaaSets))return false;
    // Bindings: colorTex, edgesTex, blendTex, areaTex, searchTex (point), and
    // the pass's output: edges, weights, then the result.
    const VkImageView outputs[3]={u.edges.view,u.blend.view,u.output.view};
    const VkSampler samplers[6]={u.linear,u.linear,u.linear,u.linear,u.point,VK_NULL_HANDLE};
    for(int i=0;i<3;++i){
        const VkImageView images[6]={u.input,u.edges.view,u.blend.view,u.area.view,u.search.view,outputs[i]};
        writeSet(device,u.smaaSets[i],6,5,images,samplers);
    }
    return true;
}
// Makes |mode|'s resources on first use; false when it cannot run.
bool prepareAntiAlias(const Device& device,AntiAliasUnit& u,int mode){
    bool& ready=mode==AntiAliasSmaa?u.smaaReady:u.fxaaReady;
    bool& failed=mode==AntiAliasSmaa?u.smaaFailed:u.fxaaFailed;
    if(ready)return true;
    if(failed)return false;
    ready=mode==AntiAliasSmaa?prepareSmaaUnit(device,u):prepareFxaaUnit(device,u);
    if(!ready){
        failed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualAntiAlias","Vulkan %s setup failed %ux%u",antiAliasName(mode),u.extent.width,u.extent.height);
    }
    return ready;
}
// Records |mode| from u.input, which shaders must be able to read, into
// u.output, left readable by transfers.
void recordAntiAlias(const Api& a,VkCommandBuffer cmd,AntiAliasUnit& u,int mode){
    const auto readWrite=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    const uint32_t width=u.extent.width,height=u.extent.height;
    if(!u.outputInitialized){barrier(a,cmd,u.output.handle,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,readWrite);u.outputInitialized=true;}
    barrier(a,cmd,u.output.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_WRITE_BIT);
    if(mode==AntiAliasSmaa){
        if(!u.smaaInitialized){
            for(VkImage i:{u.edges.handle,u.blend.handle})barrier(a,cmd,i,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,readWrite);
            VkBufferImageCopy copies[2]{};
            copies[0].imageSubresource=copies[1].imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
            copies[0].imageExtent={uint32_t(smaaAreaWidth),uint32_t(smaaAreaHeight),1};
            copies[1].bufferOffset=VkDeviceSize(smaaAreaWidth)*smaaAreaHeight*2;
            copies[1].imageExtent={uint32_t(smaaSearchWidth),uint32_t(smaaSearchHeight),1};
            const VkImage lookups[2]={u.area.handle,u.search.handle};
            for(int i=0;i<2;++i){
                barrier(a,cmd,lookups[i],VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT);
                a.CmdCopyBufferToImage(cmd,u.staging,lookups[i],VK_IMAGE_LAYOUT_GENERAL,1,&copies[i]);
                barrier(a,cmd,lookups[i],VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT);
            }
            u.smaaInitialized=true;
        }
        float constants[8]={1.f/float(width),1.f/float(height),float(width),float(height)};
        smaaParameters(settings(),constants+4);
        const VkImage written[3]={u.edges.handle,u.blend.handle,u.output.handle};
        for(int i=0;i<3;++i){
            if(i<2)barrier(a,cmd,written[i],VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_WRITE_BIT);
            a.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,u.smaaPipelines[i]);
            a.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,u.smaaLayout,0,1,&u.smaaSets[i],0,nullptr);
            a.CmdPushConstants(cmd,u.smaaLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(constants),constants);
            a.CmdDispatch(cmd,(width+7)/8,(height+7)/8,1);
            if(i<2)barrier(a,cmd,written[i],VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT);
        }
    }else{
        a.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,u.fxaaPipeline);
        a.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,u.fxaaLayout,0,1,&u.fxaaSet,0,nullptr);
        dispatchFxaa(a,cmd,u.fxaaLayout,width,height);
    }
    barrier(a,cmd,u.output.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_READ_BIT);
}
bool recordUpscale(UpscaleChain& u,Slot& slot,VkImage image,int mode,int antiAlias){
    auto& a=u.device->api;auto cmd=slot.command;
    if(a.ResetCommandBuffer(cmd,0)!=VK_SUCCESS)return false;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if(a.BeginCommandBuffer(cmd,&begin)!=VK_SUCCESS)return false;
    const auto readWrite=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    if(!u.initialized)for(auto i:{u.source.handle,u.result.handle})barrier(a,cmd,i,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,readWrite);
    barrier(a,cmd,image,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_ACCESS_TRANSFER_READ_BIT);
    barrier(a,cmd,u.source.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy corner{};corner.srcSubresource=corner.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    corner.extent={u.input.width,u.input.height,1};
    a.CmdCopyImage(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,u.source.handle,VK_IMAGE_LAYOUT_GENERAL,1,&corner);
    barrier(a,cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT);
    if(antiAlias!=AntiAliasOff){
        // Anti-aliasing of the small image, written back over it bit for bit
        // (the RGBA8 view keeps the swapchain's channel order and encoding).
        barrier(a,cmd,u.source.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT);
        recordAntiAlias(a,cmd,u.antiAlias,antiAlias);
        barrier(a,cmd,u.source.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT);
        a.CmdCopyImage(cmd,u.antiAlias.output.handle,VK_IMAGE_LAYOUT_GENERAL,u.source.handle,VK_IMAGE_LAYOUT_GENERAL,1,&corner);
    }
    if(mode==UpscaleSgsr||mode==UpscaleSgsrQuality){
        barrier(a,cmd,u.source.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT);
        barrier(a,cmd,u.result.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_WRITE_BIT);
        const float constants[]={1.f/u.input.width,1.f/u.input.height,float(u.input.width),float(u.input.height),
                                 float(u.output.width),float(u.output.height)};
        a.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,u.pipelines[mode==UpscaleSgsrQuality?1:0]);
        a.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,u.layout,0,1,&u.set,0,nullptr);
        a.CmdPushConstants(cmd,u.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(constants),constants);
        a.CmdDispatch(cmd,(u.output.width+7)/8,(u.output.height+7)/8,1);
        barrier(a,cmd,u.result.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_READ_BIT);
        VkImageCopy whole{};whole.srcSubresource=whole.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        whole.extent={u.output.width,u.output.height,1};
        a.CmdCopyImage(cmd,u.result.handle,VK_IMAGE_LAYOUT_GENERAL,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&whole);
    }else{
        // Same formats on both sides, so the blit filters in the game's encoding.
        barrier(a,cmd,u.source.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_READ_BIT);
        VkImageBlit blit{};blit.srcSubresource=blit.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        blit.srcOffsets[1]={int32_t(u.input.width),int32_t(u.input.height),1};
        blit.dstOffsets[1]={int32_t(u.output.width),int32_t(u.output.height),1};
        a.CmdBlitImage(cmd,u.source.handle,VK_IMAGE_LAYOUT_GENERAL,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,
                       mode==UpscaleNearest?VK_FILTER_NEAREST:VK_FILTER_LINEAR);
    }
    barrier(a,cmd,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,0);
    return a.EndCommandBuffer(cmd)==VK_SUCCESS;
}
// Submits the upscale of the presented image. |ready| is signaled when it is
// done; it stays null when the frame is presented as it is.
VkResult upscaleFrame(UpscaleChain& u,VkQueue queue,const VkPresentInfoKHR& info,int mode,VkSemaphore& ready){
    ready=VK_NULL_HANDLE;
    std::lock_guard<std::mutex> lock(u.mutex);
    const uint32_t index=info.pImageIndices[0];
    if(u.failed||index>=u.slots.size())return VK_SUCCESS;
    auto& a=u.device->api;const VkDevice device=u.device->handle;
    auto& slot=u.slots[index];
    // The image was presented before, so its last pass has long finished.
    const VkResult waited=a.WaitForFences(device,1,&slot.fence,VK_TRUE,1000000000ULL);
    if(waited==VK_ERROR_DEVICE_LOST)return waited;
    if(waited!=VK_SUCCESS)return VK_SUCCESS;
    int antiAlias=antiAliasing();
    if(antiAlias!=AntiAliasOff){
        u.antiAlias.extent=u.input;u.antiAlias.input=u.source.view;
        if(!prepareAntiAlias(*u.device,u.antiAlias,antiAlias))antiAlias=AntiAliasOff;
    }
    if(!recordUpscale(u,slot,u.images[index],mode,antiAlias)||a.ResetFences(device,1,&slot.fence)!=VK_SUCCESS){
        u.failed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualUpscale","Vulkan upscale pass could not be recorded");
        return VK_SUCCESS;
    }
    // The app's wait semaphores are consumed exactly once, by this submission.
    std::vector<VkPipelineStageFlags> stages(info.waitSemaphoreCount,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount=info.waitSemaphoreCount;submit.pWaitSemaphores=info.pWaitSemaphores;submit.pWaitDstStageMask=stages.data();
    submit.commandBufferCount=1;submit.pCommandBuffers=&slot.command;
    submit.signalSemaphoreCount=1;submit.pSignalSemaphores=&slot.ready;
    const VkResult status=a.QueueSubmit(queue,1,&submit,slot.fence);
    if(status!=VK_SUCCESS){u.failed=true;return status;}
    u.initialized=true;ready=slot.ready;
    if(antiAlias!=AntiAliasOff&&u.antiAlias.announced!=antiAlias){
        u.antiAlias.announced=antiAlias;
        __android_log_print(ANDROID_LOG_INFO,"VirtualAntiAlias","Vulkan %s active on the upscaler input %ux%u",
                            antiAliasName(antiAlias),u.input.width,u.input.height);
    }
    if(u.announced!=mode){
        u.announced=mode;
        __android_log_print(ANDROID_LOG_INFO,"VirtualUpscale","Vulkan upscaler mode=%d %ux%u -> %ux%u",mode,
                            u.input.width,u.input.height,u.output.width,u.output.height);
    }
    return VK_SUCCESS;
}
// Anti-aliasing of a swapchain that is not upscaled: the presented image is
// copied out, filtered and copied back over it. Made the first time it is on,
// for swapchains the blur pass could use (transfer usage, 8-bit RGBA/BGRA).
struct AntiAliasChain {
    std::shared_ptr<Device> device;
    VkSwapchainKHR handle=VK_NULL_HANDLE;
    VkExtent2D extent{};VkFormat format=VK_FORMAT_UNDEFINED;
    uint32_t family=UINT32_MAX;
    std::vector<VkImage> images;std::vector<Slot> slots;
    // The image, in the swapchain format viewed as RGBA8 (shaders); the unit's
    // output is copied bit for bit into the swapchain image.
    Image source;
    AntiAliasUnit unit;
    VkCommandPool commands=VK_NULL_HANDLE;
    bool prepared=false,initialized=false,failed=false;
    std::mutex mutex;
    ~AntiAliasChain(){release();}
    void release(){
        if(!device)return;
        auto& a=device->api;auto d=device->handle;
        if(commands||!slots.empty())a.DeviceWaitIdle(d);
        for(auto& s:slots){
            if(s.fence)a.DestroyFence(d,s.fence,nullptr);
            if(s.ready)a.DestroySemaphore(d,s.ready,nullptr);
        }
        slots.clear();
        if(commands)a.DestroyCommandPool(d,commands,nullptr);
        commands=VK_NULL_HANDLE;
        unit.release(*device);
        if(source.view)a.DestroyImageView(d,source.view,nullptr);
        if(source.handle)a.DestroyImage(d,source.handle,nullptr);
        if(source.memory)a.FreeMemory(d,source.memory,nullptr);
        source=Image{};
    }
};
VkDevice antiAliasDevice(const AntiAliasChain& chain){return chain.device?chain.device->handle:VK_NULL_HANDLE;}
// The images of swapchain |handle|, and for each a command buffer, a fence
// (signaled) and a semaphore, from a new pool on |family|.
bool prepareSlots(const Device& device,VkSwapchainKHR handle,uint32_t family,std::vector<VkImage>& images,
                  std::vector<Slot>& slots,VkCommandPool& commands){
    auto& a=device.api;auto d=device.handle;
    uint32_t count=0;
    if(a.GetSwapchainImagesKHR(d,handle,&count,nullptr)!=VK_SUCCESS||!count)return false;
    images.resize(count);if(a.GetSwapchainImagesKHR(d,handle,&count,images.data())!=VK_SUCCESS)return false;
    VkCommandPoolCreateInfo commandPool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};commandPool.queueFamilyIndex=family;
    commandPool.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    if(a.CreateCommandPool(d,&commandPool,nullptr,&commands)!=VK_SUCCESS)return false;
    slots.resize(count);
    for(auto& slot:slots){
        VkCommandBufferAllocateInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};command.commandPool=commands;
        command.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;command.commandBufferCount=1;
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};fence.flags=VK_FENCE_CREATE_SIGNALED_BIT;
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if(a.AllocateCommandBuffers(d,&command,&slot.command)!=VK_SUCCESS||a.CreateFence(d,&fence,nullptr,&slot.fence)!=VK_SUCCESS||
           a.CreateSemaphore(d,&semaphore,nullptr,&slot.ready)!=VK_SUCCESS)return false;
    }
    return true;
}
// Submits |slot|'s commands on |queue| in place of the present's own wait:
// the app's wait semaphores of |info| are consumed exactly once, here, and
// slot.ready is signaled when the pass is done.
VkResult submitSlot(const Device& device,VkQueue queue,const VkPresentInfoKHR& info,Slot& slot){
    std::vector<VkPipelineStageFlags> stages(info.waitSemaphoreCount,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount=info.waitSemaphoreCount;submit.pWaitSemaphores=info.pWaitSemaphores;submit.pWaitDstStageMask=stages.data();
    submit.commandBufferCount=1;submit.pCommandBuffers=&slot.command;
    submit.signalSemaphoreCount=1;submit.pSignalSemaphores=&slot.ready;
    return device.api.QueueSubmit(queue,1,&submit,slot.fence);
}
bool prepareAntiAliasChain(AntiAliasChain& f){
    if(f.device->protectedQueues||f.family>=f.device->families.size()||
       !(f.device->families[f.family].queueFlags&VK_QUEUE_COMPUTE_BIT))return false;
    if(!prepareSlots(*f.device,f.handle,f.family,f.images,f.slots,f.commands))return false;
    if(!allocateDeviceImage(*f.device,f.source,f.extent,f.format,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,
           VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT,VK_FORMAT_R8G8B8A8_UNORM))return false;
    f.unit.extent=f.extent;f.unit.input=f.source.view;
    return true;
}
bool recordAntiAliasChain(AntiAliasChain& f,Slot& slot,VkImage image,int mode){
    auto& a=f.device->api;auto cmd=slot.command;
    if(a.ResetCommandBuffer(cmd,0)!=VK_SUCCESS)return false;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if(a.BeginCommandBuffer(cmd,&begin)!=VK_SUCCESS)return false;
    const auto readWrite=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    if(!f.initialized){barrier(a,cmd,f.source.handle,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,readWrite);f.initialized=true;}
    barrier(a,cmd,image,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_ACCESS_TRANSFER_READ_BIT);
    barrier(a,cmd,f.source.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy whole{};whole.srcSubresource=whole.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    whole.extent={f.extent.width,f.extent.height,1};
    a.CmdCopyImage(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,f.source.handle,VK_IMAGE_LAYOUT_GENERAL,1,&whole);
    barrier(a,cmd,f.source.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT);
    recordAntiAlias(a,cmd,f.unit,mode);
    barrier(a,cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT);
    a.CmdCopyImage(cmd,f.unit.output.handle,VK_IMAGE_LAYOUT_GENERAL,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&whole);
    barrier(a,cmd,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,0);
    return a.EndCommandBuffer(cmd)==VK_SUCCESS;
}
// The anti-aliasing chain of |handle| presented on |queue|, made on first
// use; null when the swapchain cannot take the pass.
std::shared_ptr<AntiAliasChain> findAntiAlias(VkQueue queue,VkSwapchainKHR handle){
    std::lock_guard<std::mutex> lock(registry);
    auto found=antiAliasChains.find(handle);
    if(found!=antiAliasChains.end())return found->second;
    auto chain=chains.find(handle);
    auto presenting=queues.find(queue);
    if(chain==chains.end()||presenting==queues.end()||presenting->second.device!=chain->second->device)return nullptr;
    const Chain& c=*chain->second;
    auto f=std::make_shared<AntiAliasChain>();
    f->device=c.device;f->handle=handle;f->extent=c.extent;f->format=c.format;f->family=presenting->second.family;
    // An exclusive image used by more than one queue family would need
    // ownership transfers; a concurrent one must include this family.
    if((c.sharing.empty()&&c.device->createdFamilies!=1)||
       (!c.sharing.empty()&&std::find(c.sharing.begin(),c.sharing.end(),f->family)==c.sharing.end()))f->failed=true;
    antiAliasChains[handle]=f;
    return f;
}
// Submits |mode| over the presented image. |ready| is signaled when it is
// done; it stays null when the frame is presented as it is.
VkResult antiAliasFrame(VkQueue queue,const VkPresentInfoKHR& info,int mode,VkSemaphore& ready){
    ready=VK_NULL_HANDLE;
    auto f=findAntiAlias(queue,info.pSwapchains[0]);
    if(!f)return VK_SUCCESS;
    std::lock_guard<std::mutex> lock(f->mutex);
    if(f->failed)return VK_SUCCESS;
    {
        std::lock_guard<std::mutex> registryLock(registry);
        auto presenting=queues.find(queue);
        if(presenting==queues.end()||presenting->second.family!=f->family)return VK_SUCCESS;
    }
    if(!f->prepared){
        f->prepared=prepareAntiAliasChain(*f);
        if(!f->prepared){
            f->failed=true;
            f->release();
            __android_log_print(ANDROID_LOG_WARN,"VirtualAntiAlias","Vulkan anti-aliasing unavailable for swapchain %ux%u",f->extent.width,f->extent.height);
            return VK_SUCCESS;
        }
    }
    if(!prepareAntiAlias(*f->device,f->unit,mode))return VK_SUCCESS;
    const uint32_t index=info.pImageIndices[0];
    if(index>=f->slots.size())return VK_SUCCESS;
    auto& a=f->device->api;const VkDevice device=f->device->handle;
    auto& slot=f->slots[index];
    // The image was presented before, so its last pass has long finished.
    const VkResult waited=a.WaitForFences(device,1,&slot.fence,VK_TRUE,1000000000ULL);
    if(waited==VK_ERROR_DEVICE_LOST)return waited;
    if(waited!=VK_SUCCESS)return VK_SUCCESS;
    if(!recordAntiAliasChain(*f,slot,f->images[index],mode)||a.ResetFences(device,1,&slot.fence)!=VK_SUCCESS){
        f->failed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualAntiAlias","Vulkan anti-aliasing pass could not be recorded");
        return VK_SUCCESS;
    }
    const VkResult status=submitSlot(*f->device,queue,info,slot);
    if(status!=VK_SUCCESS){f->failed=true;return status;}
    ready=slot.ready;
    if(f->unit.announced!=mode){
        f->unit.announced=mode;
        __android_log_print(ANDROID_LOG_INFO,"VirtualAntiAlias","Vulkan %s active %ux%u",antiAliasName(mode),f->extent.width,f->extent.height);
    }
    return VK_SUCCESS;
}
// Frame blending of a swapchain: the presented image is copied out, blended
// into the history (half float) and, unless it starts the history over,
// copied back over the image. Made the first time it is on, for swapchains
// the blur pass could use (transfer usage, 8-bit RGBA/BGRA).
struct BlendChain {
    std::shared_ptr<Device> device;
    VkSwapchainKHR handle=VK_NULL_HANDLE;
    VkExtent2D extent{};VkFormat format=VK_FORMAT_UNDEFINED;
    uint32_t family=UINT32_MAX;
    std::vector<VkImage> images;std::vector<Slot> slots;
    // source: the image in the swapchain format viewed as RGBA8; output is
    // copied bit for bit into the swapchain image.
    Image source,history,output;
    VkSampler sampler=VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptors=VK_NULL_HANDLE;VkPipelineLayout layout=VK_NULL_HANDLE;
    VkDescriptorPool pool=VK_NULL_HANDLE;VkDescriptorSet set=VK_NULL_HANDLE;VkPipeline pipeline=VK_NULL_HANDLE;
    VkCommandPool commands=VK_NULL_HANDLE;
    uint64_t last=0;unsigned version=0;
    bool prepared=false,initialized=false,valid=false,failed=false,announced=false;
    std::mutex mutex;
    ~BlendChain(){release();}
    void release(){
        if(!device)return;
        auto& a=device->api;auto d=device->handle;
        if(commands||!slots.empty())a.DeviceWaitIdle(d);
        for(auto& s:slots){
            if(s.fence)a.DestroyFence(d,s.fence,nullptr);
            if(s.ready)a.DestroySemaphore(d,s.ready,nullptr);
        }
        slots.clear();
        if(commands)a.DestroyCommandPool(d,commands,nullptr);
        if(pipeline)a.DestroyPipeline(d,pipeline,nullptr);
        if(pool)a.DestroyDescriptorPool(d,pool,nullptr);
        if(layout)a.DestroyPipelineLayout(d,layout,nullptr);
        if(descriptors)a.DestroyDescriptorSetLayout(d,descriptors,nullptr);
        if(sampler)a.DestroySampler(d,sampler,nullptr);
        commands=VK_NULL_HANDLE;pipeline=VK_NULL_HANDLE;pool=VK_NULL_HANDLE;layout=VK_NULL_HANDLE;
        descriptors=VK_NULL_HANDLE;sampler=VK_NULL_HANDLE;set=VK_NULL_HANDLE;
        for(Image* i:{&source,&history,&output}){
            if(i->view)a.DestroyImageView(d,i->view,nullptr);
            if(i->handle)a.DestroyImage(d,i->handle,nullptr);
            if(i->memory)a.FreeMemory(d,i->memory,nullptr);
            *i=Image{};
        }
        initialized=valid=false;
    }
};
VkDevice blendDevice(const BlendChain& chain){return chain.device?chain.device->handle:VK_NULL_HANDLE;}
bool prepareBlendChain(BlendChain& b){
    auto& a=b.device->api;auto d=b.device->handle;
    if(b.device->protectedQueues||b.family>=b.device->families.size()||
       !(b.device->families[b.family].queueFlags&VK_QUEUE_COMPUTE_BIT))return false;
    if(!prepareSlots(*b.device,b.handle,b.family,b.images,b.slots,b.commands))return false;
    // Half-float storage images are required of every Vulkan device.
    if(!allocateDeviceImage(*b.device,b.source,b.extent,b.format,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,
           VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT,VK_FORMAT_R8G8B8A8_UNORM)||
       !allocateDeviceImage(*b.device,b.history,b.extent,VK_FORMAT_R16G16B16A16_SFLOAT,VK_IMAGE_USAGE_STORAGE_BIT,0,
           VK_FORMAT_R16G16B16A16_SFLOAT)||
       !allocateDeviceImage(*b.device,b.output,b.extent,VK_FORMAT_R8G8B8A8_UNORM,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,0,
           VK_FORMAT_R8G8B8A8_UNORM))return false;
    VkSamplerCreateInfo sample{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sample.minFilter=sample.magFilter=VK_FILTER_NEAREST;
    sample.addressModeU=sample.addressModeV=sample.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if(a.CreateSampler(d,&sample,nullptr,&b.sampler)!=VK_SUCCESS){b.sampler=VK_NULL_HANDLE;return false;}
    if(!descriptorLayout(*b.device,3,1,16,1,b.descriptors,b.layout,b.pool)||
       !allocateSets(*b.device,b.pool,b.descriptors,1,&b.set)||
       !computePipeline(*b.device,b.layout,frameBlendShader,sizeof(frameBlendShader),b.pipeline))return false;
    const VkImageView views[3]={b.source.view,b.history.view,b.output.view};
    const VkSampler samplers[3]={b.sampler,VK_NULL_HANDLE,VK_NULL_HANDLE};
    writeSet(*b.device,b.set,3,1,views,samplers);
    return true;
}
bool recordBlendChain(BlendChain& b,Slot& slot,VkImage image,float weight){
    auto& a=b.device->api;auto cmd=slot.command;
    if(a.ResetCommandBuffer(cmd,0)!=VK_SUCCESS)return false;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if(a.BeginCommandBuffer(cmd,&begin)!=VK_SUCCESS)return false;
    const auto readWrite=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    if(!b.initialized){
        for(VkImage i:{b.source.handle,b.history.handle,b.output.handle})
            barrier(a,cmd,i,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,readWrite);
        b.initialized=true;
    }
    barrier(a,cmd,image,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_ACCESS_TRANSFER_READ_BIT);
    barrier(a,cmd,b.source.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageCopy whole{};whole.srcSubresource=whole.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    whole.extent={b.extent.width,b.extent.height,1};
    a.CmdCopyImage(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,b.source.handle,VK_IMAGE_LAYOUT_GENERAL,1,&whole);
    barrier(a,cmd,b.source.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT);
    // The previous frame's blend is read here; its output copy must be done.
    barrier(a,cmd,b.history.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
    barrier(a,cmd,b.output.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_WRITE_BIT);
    const float constants[4]={weight,float(b.extent.width),float(b.extent.height),0.f};
    a.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,b.pipeline);
    a.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,b.layout,0,1,&b.set,0,nullptr);
    a.CmdPushConstants(cmd,b.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(constants),constants);
    a.CmdDispatch(cmd,(b.extent.width+7)/8,(b.extent.height+7)/8,1);
    if(weight<1.f){
        barrier(a,cmd,b.output.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_READ_BIT);
        barrier(a,cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT);
        a.CmdCopyImage(cmd,b.output.handle,VK_IMAGE_LAYOUT_GENERAL,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&whole);
        barrier(a,cmd,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,0);
    }else{
        // Starting over: the frame is shown as it is.
        barrier(a,cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,0);
    }
    return a.EndCommandBuffer(cmd)==VK_SUCCESS;
}
// The blend chain of |handle| presented on |queue|, made on first use; null
// when the swapchain cannot take the pass.
std::shared_ptr<BlendChain> findBlend(VkQueue queue,VkSwapchainKHR handle){
    std::lock_guard<std::mutex> lock(registry);
    auto found=blendChains.find(handle);
    if(found!=blendChains.end())return found->second;
    auto chain=chains.find(handle);
    auto presenting=queues.find(queue);
    if(chain==chains.end()||presenting==queues.end()||presenting->second.device!=chain->second->device)return nullptr;
    const Chain& c=*chain->second;
    auto b=std::make_shared<BlendChain>();
    b->device=c.device;b->handle=handle;b->extent=c.extent;b->format=c.format;b->family=presenting->second.family;
    // As for anti-aliasing: no ownership transfers between queue families.
    if((c.sharing.empty()&&c.device->createdFamilies!=1)||
       (!c.sharing.empty()&&std::find(c.sharing.begin(),c.sharing.end(),b->family)==c.sharing.end()))b->failed=true;
    blendChains[handle]=b;
    return b;
}
// Blends the presented image into the swapchain's history. |ready| is
// signaled when it is done; it stays null when the frame is presented as it is.
VkResult blendFrame(VkQueue queue,const VkPresentInfoKHR& info,VkSemaphore& ready){
    ready=VK_NULL_HANDLE;
    const Settings options=settings();
    if(options.frameBlend<=0.f||options.displayHz<=0.f)return VK_SUCCESS;
    auto b=findBlend(queue,info.pSwapchains[0]);
    if(!b)return VK_SUCCESS;
    std::lock_guard<std::mutex> lock(b->mutex);
    if(b->failed)return VK_SUCCESS;
    {
        std::lock_guard<std::mutex> registryLock(registry);
        auto presenting=queues.find(queue);
        if(presenting==queues.end()||presenting->second.family!=b->family)return VK_SUCCESS;
    }
    if(!b->prepared){
        b->prepared=prepareBlendChain(*b);
        if(!b->prepared){
            b->failed=true;
            b->release();
            __android_log_print(ANDROID_LOG_WARN,"VirtualFrameBlend","Vulkan frame blending unavailable for swapchain %ux%u",b->extent.width,b->extent.height);
            return VK_SUCCESS;
        }
    }
    const uint32_t index=info.pImageIndices[0];
    if(index>=b->slots.size())return VK_SUCCESS;
    auto& a=b->device->api;const VkDevice device=b->device->handle;
    auto& slot=b->slots[index];
    const VkResult waited=a.WaitForFences(device,1,&slot.fence,VK_TRUE,1000000000ULL);
    if(waited==VK_ERROR_DEVICE_LOST)return waited;
    if(waited!=VK_SUCCESS){b->valid=false;return VK_SUCCESS;}
    const uint64_t now=nowNs();
    float weight=frameBlendWeight(options,b->last?int64_t(now-b->last):0);
    // A settings change starts over.
    if(!b->valid||b->version!=configGeneration())weight=1.f;
    if(!recordBlendChain(*b,slot,b->images[index],weight)||a.ResetFences(device,1,&slot.fence)!=VK_SUCCESS){
        b->failed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualFrameBlend","Vulkan frame blending pass could not be recorded");
        return VK_SUCCESS;
    }
    const VkResult status=submitSlot(*b->device,queue,info,slot);
    if(status!=VK_SUCCESS){b->failed=true;return status;}
    ready=slot.ready;
    b->last=now;b->version=configGeneration();b->valid=true;
    if(!b->announced&&weight<1.f){
        b->announced=true;
        __android_log_print(ANDROID_LOG_INFO,"VirtualFrameBlend","Vulkan active %ux%u to %.0f Hz, shutter %.0f%%",
                            b->extent.width,b->extent.height,options.displayHz,options.frameBlend*100.f);
    }
    return VK_SUCCESS;
}
template<class Function>void hook(void* lib,const char* name,void* callback,Function& original){
    void* target=lib?dlsym(lib,name):nullptr;
    const int result=target?rgt::engine::hookFunction(target,callback,reinterpret_cast<void**>(&original)):-1;
    if(result)original=nullptr;
    __android_log_print(result?ANDROID_LOG_WARN:ANDROID_LOG_INFO,"VirtualMotionBlurHooks",
        "api=%s target=%p replacement=%p trampoline=%p result=%d",name,target,callback,
        reinterpret_cast<void*>(original),result);
}
}
void installVulkan(){
    initializeVirtualShortHooks();
    std::call_once(installOnce, [] {
        void* lib=dlopen("libvulkan.so",RTLD_NOW|RTLD_LOCAL);if(!lib)return;
        deviceProc=reinterpret_cast<PFN_vkGetDeviceProcAddr>(dlsym(lib,"vkGetDeviceProcAddr"));
        memoryProperties=reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(dlsym(lib,"vkGetPhysicalDeviceMemoryProperties"));
        familyProperties=reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(dlsym(lib,"vkGetPhysicalDeviceQueueFamilyProperties"));
        formatProperties=reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(dlsym(lib,"vkGetPhysicalDeviceFormatProperties"));
        surfaceCaps=reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(dlsym(lib,"vkGetPhysicalDeviceSurfaceCapabilitiesKHR"));
        if(!deviceProc)return;
        hook(lib,"vkCreateDevice",reinterpret_cast<void*>(createdDevice),originalCreateDevice);
        hook(lib,"vkDestroyDevice",reinterpret_cast<void*>(destroyedDevice),originalDestroyDevice);
        hook(lib,"vkGetDeviceQueue",reinterpret_cast<void*>(gotQueue),originalGetQueue);
        hook(lib,"vkGetDeviceQueue2",reinterpret_cast<void*>(gotQueue2),originalGetQueue2);
        hook(lib,"vkDestroySwapchainKHR",reinterpret_cast<void*>(destroyedChain),originalDestroySwapchain);
        installed = true;
    });
}
void* routeVulkan(const char* name,void* resolved){
    if(!installed||!name||!resolved)return resolved;
#define ROUTE(symbol,original,callback) if(!strcmp(name,symbol)){if(!original)original=reinterpret_cast<decltype(original)>(resolved);return reinterpret_cast<void*>(callback);}
    ROUTE("vkCreateDevice",originalCreateDevice,createdDevice);
    ROUTE("vkDestroyDevice",originalDestroyDevice,destroyedDevice);
    ROUTE("vkGetDeviceQueue",originalGetQueue,gotQueue);
    ROUTE("vkGetDeviceQueue2",originalGetQueue2,gotQueue2);
    ROUTE("vkDestroySwapchainKHR",originalDestroySwapchain,destroyedChain);
#undef ROUTE
    return resolved;
}
static VkResult createBlurSwapchain(VkDevice device,const VkSwapchainCreateInfoKHR* info,const VkAllocationCallbacks* allocator,VkSwapchainKHR* out,PFN_vkCreateSwapchainKHR original){
    auto d=findDevice(device);bool eligible=d&&d->ready&&info&&out&&surfaceCaps&&formatProperties&&
        info->imageArrayLayers==1&&info->imageColorSpace==VK_COLOR_SPACE_SRGB_NONLINEAR_KHR&&!(info->flags&VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR)&&
        info->imageExtent.width&&info->imageExtent.height&&uint64_t(info->imageExtent.width)*info->imageExtent.height<=8388608&&
        (info->imageFormat==VK_FORMAT_R8G8B8A8_UNORM||info->imageFormat==VK_FORMAT_R8G8B8A8_SRGB||info->imageFormat==VK_FORMAT_B8G8R8A8_UNORM||info->imageFormat==VK_FORMAT_B8G8R8A8_SRGB);
    VkSwapchainCreateInfoKHR copy{};if(info)copy=*info;
    if(eligible){
        VkSurfaceCapabilitiesKHR caps{};VkFormatProperties source{},work{};
        formatProperties(d->physical,info->imageFormat,&source);formatProperties(d->physical,VK_FORMAT_R8G8B8A8_UNORM,&work);
        auto transfers=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        auto blits=VK_FORMAT_FEATURE_BLIT_SRC_BIT|VK_FORMAT_FEATURE_BLIT_DST_BIT;
        auto features=blits|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        eligible=surfaceCaps(d->physical,info->surface,&caps)==VK_SUCCESS&&(caps.supportedUsageFlags&transfers)==transfers&&
            (source.optimalTilingFeatures&blits)==blits&&(work.optimalTilingFeatures&features)==features;
        // The blur switch is live, so transfer usage is fixed at creation.
        if(eligible)copy.imageUsage|=transfers;
    }
    VkResult result=original(device,eligible?&copy:info,allocator,out);
    if(eligible&&result!=VK_SUCCESS&&copy.imageUsage!=info->imageUsage)return original(device,info,allocator,out);
    if(result==VK_SUCCESS&&eligible){
        std::lock_guard<std::mutex> lock(registry);
        chains[*out]=std::make_shared<Chain>(d,*out,copy);
    }
    return result;
}

static VkResult presentBlur(VkQueue queue,const VkPresentInfoKHR* info,PFN_vkQueuePresentKHR original){
    // Motion blur and color correction (GTA's port and Starling render with
    // Vulkan; color correction was GLES only) share this pass.
    const bool blurOn=enabled(),correct=colorCorrectionEnabled();
    if(!info||info->swapchainCount!=1||!info->pSwapchains||!info->pImageIndices||(!blurOn&&!correct))
        return original(queue,info);
    auto s=findChain(info->pSwapchains[0]);
    if(!s)return original(queue,info);
    std::lock_guard<std::mutex> lock(s->mutex);
    if(s->failed){s->history=false;return original(queue,info);}
    for(auto node=static_cast<const VkBaseInStructure*>(info->pNext);node;node=node->pNext){
        // Incremental presents describe only damaged regions of the image.
        if(node->sType==VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR){s->history=false;return original(queue,info);}
    }
    uint32_t family=UINT32_MAX;
    {
        std::lock_guard<std::mutex> registryLock(registry);
        auto found=queues.find(queue);
        if(found!=queues.end()&&found->second.device==s->device)family=found->second.family;
    }
    if(family==UINT32_MAX||(s->queue&&s->queue!=queue)){s->history=false;return original(queue,info);}
    if(!s->prepared){
        s->prepared=initialize(*s,family);
        if(!s->prepared){
            s->failed=true;
            __android_log_print(ANDROID_LOG_WARN,"VirtualMotionBlur","Unsupported Vulkan queue or image resources: no motion blur or color correction");
            return original(queue,info);
        }
        s->queue=queue;
    }
    const uint32_t real=info->pImageIndices[0];
    if(real>=s->slots.size())return original(queue,info);
    auto& api=s->device->api;
    const VkDevice device=s->device->handle;
    auto& slot=s->slots[real];
    const VkResult fenceStatus=api.WaitForFences(device,1,&slot.fence,VK_TRUE,0);
    if(fenceStatus!=VK_SUCCESS){
        s->history=false;
        if(fenceStatus==VK_ERROR_DEVICE_LOST){
            if(info->pResults)info->pResults[0]=fenceStatus;
            return fenceStatus;
        }
        return original(queue,info);
    }
    const uint64_t now=nowNs();
    const uint64_t delta=now-s->last;
    const bool recent=s->history&&delta>0&&delta<=500000000ULL;
    const bool blurFrame=blurOn&&recent&&s->generation==configGeneration()&&delta<=uint64_t(s->options.timeoutMs)*1000000;
    const float strength=s->options.strength*
        std::clamp(s->options.exposureMs*1000000.f/float(delta?delta:16666667),0.1f,2.f);
    if(!record(*s,slot,real,blurFrame,strength,settings(),correct)||api.ResetFences(device,1,&slot.fence)!=VK_SUCCESS){
        s->failed=true;
        return original(queue,info);
    }
    // The app's wait semaphores are consumed exactly once by this submission.
    std::vector<VkPipelineStageFlags> stages(info->waitSemaphoreCount,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount=info->waitSemaphoreCount;
    submit.pWaitSemaphores=info->pWaitSemaphores;
    submit.pWaitDstStageMask=stages.data();
    submit.commandBufferCount=1;
    submit.pCommandBuffers=&slot.command;
    submit.signalSemaphoreCount=1;
    submit.pSignalSemaphores=&slot.ready;
    const VkResult status=api.QueueSubmit(queue,1,&submit,slot.fence);
    if(status!=VK_SUCCESS){
        s->failed=true;
        s->history=false;
        if(info->pResults)info->pResults[0]=status;
        return status;
    }
    s->initialized=true;
    s->history=true;
    s->last=now;
    s->generation=configGeneration();
    s->write=1-s->write;
    VkPresentInfoKHR native=*info;
    native.waitSemaphoreCount=1;
    native.pWaitSemaphores=&slot.ready;
    if(correct&&!s->colorAnnounced){
        s->colorAnnounced=true;
        __android_log_print(ANDROID_LOG_INFO,"VirtualRender","Vulkan color correction active %ux%u",s->extent.width,s->extent.height);
    }
    if(blurFrame&&!s->announced&&s->options.log){
        s->announced=true;
        __android_log_print(ANDROID_LOG_INFO,"VirtualMotionBlur","Vulkan active %ux%u",s->extent.width,s->extent.height);
    }
    return original(queue,&native);
}
VkResult createSwapchain(VkDevice device,const VkSwapchainCreateInfoKHR* info,const VkAllocationCallbacks* allocator,VkSwapchainKHR* out,
                         PFN_vkCreateSwapchainKHR original,VkExtent2D upscaleTo,bool* upscaled){
    if(upscaled)*upscaled=false;
    if(!upscaleTo.width||!upscaleTo.height||!info||!out)return createBlurSwapchain(device,info,allocator,out,original);
    auto d=findDevice(device);
    if(!upscaleSupported(d,*info,upscaleTo)){
        __android_log_print(ANDROID_LOG_INFO,"VirtualUpscale","Vulkan swapchain %ux%u format=%d cannot be upscaled; using system scaling",
                            info->imageExtent.width,info->imageExtent.height,int(info->imageFormat));
        return createBlurSwapchain(device,info,allocator,out,original);
    }
    auto u=std::make_shared<UpscaleChain>();
    u->device=d;u->input=info->imageExtent;u->output=upscaleTo;u->format=info->imageFormat;u->family=d->onlyFamily;
    if(!prepareUpscale(*u)){
        u->release();
        __android_log_print(ANDROID_LOG_WARN,"VirtualUpscale","Vulkan upscaler setup failed; using system scaling");
        return createBlurSwapchain(device,info,allocator,out,original);
    }
    VkSwapchainCreateInfoKHR enlarged=*info;
    enlarged.imageExtent=upscaleTo;
    enlarged.imageUsage|=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkResult result=createBlurSwapchain(device,&enlarged,allocator,out,original);
    if(result!=VK_SUCCESS){
        u->release();
        // oldSwapchain is retired even by a failed creation and cannot be
        // named again; the surface has no other swapchain to replace.
        VkSwapchainCreateInfoKHR retry=*info;
        retry.oldSwapchain=VK_NULL_HANDLE;
        return createBlurSwapchain(device,&retry,allocator,out,original);
    }
    u->handle=*out;
    // The images already have the full size: without the pass the game's
    // corner would be shown as it is, so a failure here is reported loudly.
    if(!attachUpscale(*u)){
        u->failed=true;
        __android_log_print(ANDROID_LOG_ERROR,"VirtualUpscale","Vulkan upscaler could not attach to swapchain %ux%u",upscaleTo.width,upscaleTo.height);
    }
    {std::lock_guard<std::mutex> lock(registry);upscaleChains[*out]=u;}
    if(upscaled)*upscaled=true;
    __android_log_print(ANDROID_LOG_INFO,"VirtualUpscale","Vulkan swapchain %ux%u rendered into %ux%u images",
                        info->imageExtent.width,info->imageExtent.height,upscaleTo.width,upscaleTo.height);
    return result;
}
VkResult present(VkQueue queue,const VkPresentInfoKHR* info,PFN_vkQueuePresentKHR original,int upscaleMode,bool outputEffects){
    VkPresentInfoKHR upscaledInfo{},blendedInfo{};
    if(info&&info->swapchainCount==1&&info->pSwapchains&&info->pImageIndices){
        if(auto u=findUpscale(info->pSwapchains[0])){
            VkSemaphore ready=VK_NULL_HANDLE;
            const VkResult status=upscaleFrame(*u,queue,*info,upscaleMode,ready);
            if(status!=VK_SUCCESS){
                if(info->pResults)info->pResults[0]=status;
                return status;
            }
            if(ready){
                upscaledInfo=*info;
                upscaledInfo.waitSemaphoreCount=1;
                upscaledInfo.pWaitSemaphores=&ready;
                // Damage regions are in the game's smaller extent, but the
                // whole image changed. Drop them when they lead the chain.
                auto head=static_cast<const VkBaseInStructure*>(upscaledInfo.pNext);
                if(head&&head->sType==VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR)upscaledInfo.pNext=head->pNext;
                info=&upscaledInfo;
            }
        }else if(const int mode=antiAliasing();mode!=AntiAliasOff){
            VkSemaphore ready=VK_NULL_HANDLE;
            const VkResult status=antiAliasFrame(queue,*info,mode,ready);
            if(status!=VK_SUCCESS){
                if(info->pResults)info->pResults[0]=status;
                return status;
            }
            if(ready){
                upscaledInfo=*info;
                upscaledInfo.waitSemaphoreCount=1;
                upscaledInfo.pWaitSemaphores=&ready;
                // Anti-aliasing reaches past the damaged regions: drop them when they lead the chain.
                auto head=static_cast<const VkBaseInStructure*>(upscaledInfo.pNext);
                if(head&&head->sType==VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR)upscaledInfo.pNext=head->pNext;
                info=&upscaledInfo;
            }
        }
    }
    if(!outputEffects)return original(queue,info);
    if(info&&info->swapchainCount==1&&info->pSwapchains&&info->pImageIndices){
        VkSemaphore ready=VK_NULL_HANDLE;
        const VkResult status=blendFrame(queue,*info,ready);
        if(status!=VK_SUCCESS){
            if(info->pResults)info->pResults[0]=status;
            return status;
        }
        if(ready){
            blendedInfo=*info;
            blendedInfo.waitSemaphoreCount=1;
            blendedInfo.pWaitSemaphores=&ready;
            // The blend replaces the whole image: drop leading damage regions.
            auto head=static_cast<const VkBaseInStructure*>(blendedInfo.pNext);
            if(head&&head->sType==VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR)blendedInfo.pNext=head->pNext;
            info=&blendedInfo;
        }
    }
    return presentBlur(queue,info,original);
}
}
