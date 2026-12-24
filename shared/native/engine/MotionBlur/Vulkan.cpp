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
#include <utility>
#include <time.h>

// The Vulkan effects: upscaler, anti-aliasing, frame blending, motion blur and
// color correction. Frame generation is not implemented here:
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
constexpr uint64_t kMostPixels=16777216;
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
struct Image {
    VkImage handle=VK_NULL_HANDLE;VkDeviceMemory memory=VK_NULL_HANDLE;VkImageView view=VK_NULL_HANDLE;
    // For a copy of a BGRA image, whose red and blue are swapped in |view|: with them in order.
    VkImageView ordered=VK_NULL_HANDLE;
    void release(const Device& device){
        auto& a=device.api;auto d=device.handle;
        for(VkImageView v:{view,ordered})if(v)a.DestroyImageView(d,v,nullptr);
        if(handle)a.DestroyImage(d,handle,nullptr);
        if(memory)a.FreeMemory(d,memory,nullptr);
        *this={};
    }
};
struct Slot {
    VkCommandBuffer command=VK_NULL_HANDLE;
    VkFence fence=VK_NULL_HANDLE;
    VkSemaphore ready=VK_NULL_HANDLE;
};
// What the effects of a swapchain have in common: they run on the queue that
// presents it, between the app's present and the driver's.
struct Effect {
    std::shared_ptr<Device> device;
    VkSwapchainKHR handle=VK_NULL_HANDLE;
    VkExtent2D extent{};VkFormat format=VK_FORMAT_UNDEFINED;
    // The queue families of a concurrent swapchain; empty for an exclusive
    // one, which the presenting family owns when it is presented.
    std::vector<uint32_t> sharing;
    uint32_t family=UINT32_MAX;VkQueue queue=VK_NULL_HANDLE;
    // The swapchain's images, and per image what a pass over it takes.
    std::vector<VkImage> images;std::vector<Slot> slots;
    VkCommandPool commands=VK_NULL_HANDLE;
    // initialized: a pass was submitted since its images were made, so they have their layouts.
    bool prepared=false,initialized=false,submitted=false,failed=false;
    std::mutex mutex;
    bool attach();
    void detach();
    bool idle();
};
struct UpscaleChain;struct AntiAliasChain;struct BlendChain;struct BlurChain;struct ColorChain;
struct Swapchain {
    std::shared_ptr<Device> device;
    VkExtent2D extent{};VkFormat format=VK_FORMAT_UNDEFINED;
    std::vector<uint32_t> sharing;
    // Its images can be copied out and written back (effectsSupported).
    bool effects=false;
    // Each made the first time it is on.
    std::shared_ptr<UpscaleChain> upscale;std::shared_ptr<AntiAliasChain> antiAlias;
    std::shared_ptr<BlendChain> blend;std::shared_ptr<BlurChain> blur;std::shared_ptr<ColorChain> color;
};
struct Queue {
    std::shared_ptr<Device> device;uint32_t family;
    // VulkanMarks: fences taking turns, |marked| of them so far.
    VkFence marks[3]={};uint64_t marked=0;
};
std::mutex registry;
std::map<VkDevice,std::shared_ptr<Device>> devices;
std::map<VkQueue,Queue> queues;
std::map<VkSwapchainKHR,Swapchain> swapchains;
std::shared_ptr<Device> findDevice(VkDevice device){std::lock_guard<std::mutex> lock(registry);auto i=devices.find(device);return i==devices.end()?nullptr:i->second;}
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
    std::lock_guard<std::mutex> lock(registry);if(!queues.count(*queue))queues[*queue]={d,family};
}
void gotQueue2(VkDevice device,const VkDeviceQueueInfo2* info,VkQueue* queue){
    originalGetQueue2(device,info,queue);auto d=findDevice(device);if(!d||!queue||!*queue||!info||info->flags)return;
    std::lock_guard<std::mutex> lock(registry);if(!queues.count(*queue))queues[*queue]={d,info->queueFamilyIndex};
}
void destroyedChain(VkDevice device,VkSwapchainKHR handle,const VkAllocationCallbacks* allocator){
    Swapchain retired;
    {std::lock_guard<std::mutex> lock(registry);auto i=swapchains.find(handle);if(i!=swapchains.end()){retired=std::move(i->second);swapchains.erase(i);}}
    rgt::scene_tap::destroySwapchain(handle);
    retired={};originalDestroySwapchain(device,handle,allocator);
}
void destroyedDevice(VkDevice device,const VkAllocationCallbacks* allocator){
    std::vector<Swapchain> retired;
    {std::lock_guard<std::mutex> lock(registry);
        for(auto i=swapchains.begin();i!=swapchains.end();)if(i->second.device->handle==device){retired.push_back(std::move(i->second));i=swapchains.erase(i);}else ++i;
        for(auto i=queues.begin();i!=queues.end();)if(i->second.device->handle==device){
            for(VkFence mark:i->second.marks)if(mark)i->second.device->api.DestroyFence(device,mark,nullptr);
            i=queues.erase(i);}else ++i;
        devices.erase(device);}
    retired.clear();rgt::scene_tap::destroyDevice(device);virtual_texture::deviceDestroyed(device);virtual_msaa::deviceDestroyed(device);originalDestroyDevice(device,allocator);
}
// The swapchain's images, and for each a command buffer, a fence (signaled) and
// a semaphore. False when the presenting queue cannot run the passes.
bool Effect::attach(){
    auto& a=device->api;auto d=device->handle;
    const auto required=VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT;
    if(device->protectedQueues||family>=device->families.size()||(device->families[family].queueFlags&required)!=required||
       (!sharing.empty()&&std::find(sharing.begin(),sharing.end(),family)==sharing.end()))return false;
    uint32_t count=0;
    if(a.GetSwapchainImagesKHR(d,handle,&count,nullptr)!=VK_SUCCESS||!count)return false;
    images.resize(count);if(a.GetSwapchainImagesKHR(d,handle,&count,images.data())!=VK_SUCCESS)return false;
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};pool.queueFamilyIndex=family;
    pool.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    if(a.CreateCommandPool(d,&pool,nullptr,&commands)!=VK_SUCCESS)return false;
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
// Undoes attach(). An effect's images may be destroyed after it.
void Effect::detach(){
    if(!device)return;
    auto& a=device->api;auto d=device->handle;
    // Retirement is outside the per-frame path. Drain both submissions and present waits.
    if(submitted)a.DeviceWaitIdle(d);
    for(auto& s:slots){
        if(s.fence)a.DestroyFence(d,s.fence,nullptr);
        if(s.ready)a.DestroySemaphore(d,s.ready,nullptr);
    }
    slots.clear();
    if(commands)a.DestroyCommandPool(d,commands,nullptr);
    commands=VK_NULL_HANDLE;prepared=initialized=submitted=false;
}
// Waits for every pass submitted.
bool Effect::idle(){
    std::vector<VkFence> fences;
    for(auto& slot:slots)fences.push_back(slot.fence);
    return fences.empty()||device->api.WaitForFences(device->handle,uint32_t(fences.size()),fences.data(),VK_TRUE,1000000000ULL)==VK_SUCCESS;
}
void barrier(const Api& api,VkCommandBuffer cmd,VkImage image,VkImageLayout from,VkImageLayout to,VkAccessFlags destination){
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};b.oldLayout=from;b.newLayout=to;
    b.srcAccessMask=from==VK_IMAGE_LAYOUT_UNDEFINED?0:VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;b.dstAccessMask=destination;
    b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.image=image;b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    api.CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,1,&b);
}
// How a presented image gets into the effects' RGBA8 images and back. The
// 8-bit formats are copied bit for bit, so shaders see the values the display
// gets, those of an sRGB swapchain included, with red and blue swapped for BGRA.
// Others (RGB565, 10 bits, half float) are converted by blits, through 8 bits.
enum class Transfer {None,Copy,Blit};
Transfer transferOf(VkFormat format){
    switch(format){
        case VK_FORMAT_R8G8B8A8_UNORM:case VK_FORMAT_R8G8B8A8_SRGB:case VK_FORMAT_B8G8R8A8_UNORM:case VK_FORMAT_B8G8R8A8_SRGB:
            return Transfer::Copy;
        case VK_FORMAT_R5G6B5_UNORM_PACK16:case VK_FORMAT_B5G6R5_UNORM_PACK16:case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
        case VK_FORMAT_A2R10G10B10_UNORM_PACK32:case VK_FORMAT_R16G16B16A16_SFLOAT:
            return Transfer::Blit;
        default:return Transfer::None;
    }
}
bool swapsChannels(VkFormat format){return format==VK_FORMAT_B8G8R8A8_UNORM||format==VK_FORMAT_B8G8R8A8_SRGB;}
void transfer(const Effect& e,VkCommandBuffer cmd,VkImage from,VkImageLayout fromLayout,VkImage to,VkImageLayout toLayout){
    const VkImageSubresourceLayers layers{VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    if(transferOf(e.format)==Transfer::Copy){
        VkImageCopy whole{};whole.srcSubresource=whole.dstSubresource=layers;whole.extent={e.extent.width,e.extent.height,1};
        e.device->api.CmdCopyImage(cmd,from,fromLayout,to,toLayout,1,&whole);
    }else{
        VkImageBlit whole{};whole.srcSubresource=whole.dstSubresource=layers;
        whole.srcOffsets[1]=whole.dstOffsets[1]={int32_t(e.extent.width),int32_t(e.extent.height),1};
        e.device->api.CmdBlitImage(cmd,from,fromLayout,to,toLayout,1,&whole,VK_FILTER_NEAREST);
    }
}
// The presented |image| into |target| (general layout), left readable by
// shaders. |image| must go through copyIn or keepImage next.
void copyOut(const Effect& e,VkCommandBuffer cmd,VkImage image,VkImage target){
    auto& a=e.device->api;
    barrier(a,cmd,image,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_ACCESS_TRANSFER_READ_BIT);
    barrier(a,cmd,target,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT);
    transfer(e,cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,target,VK_IMAGE_LAYOUT_GENERAL);
    barrier(a,cmd,target,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT);
}
// |result|, readable by transfers, over the presented |image|.
void copyIn(const Effect& e,VkCommandBuffer cmd,VkImage result,VkImage image){
    auto& a=e.device->api;
    barrier(a,cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT);
    transfer(e,cmd,result,VK_IMAGE_LAYOUT_GENERAL,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    barrier(a,cmd,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,0);
}
// The frame is shown as it was copied out.
void keepImage(const Effect& e,VkCommandBuffer cmd,VkImage image){
    barrier(e.device->api,cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,0);
}
// Gives new images the general layout.
void initializeLayouts(const Api& a,VkCommandBuffer cmd,std::initializer_list<VkImage> images){
    for(VkImage image:images)if(image)barrier(a,cmd,image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT);
}
// FXAA and SMAA over one image: input (an RGBA8 view, sampled) -> output
// (RGBA8, storage), both |extent|. Each mode is made the first time it is used.
struct AntiAliasUnit {
    VkExtent2D extent{};
    // edgeInput: with red and blue in order, for SMAA's luma.
    VkImageView input=VK_NULL_HANDLE,edgeInput=VK_NULL_HANDLE;
    void setInput(const Image& image,VkExtent2D size){extent=size;input=image.view;edgeInput=image.ordered?image.ordered:image.view;}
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
        for(Image* i:{&output,&edges,&blend,&area,&search})i->release(device);
        fxaaSet=VK_NULL_HANDLE;for(auto& set:smaaSets)set=VK_NULL_HANDLE;
        fxaaReady=smaaReady=outputInitialized=smaaInitialized=false;
    }
};
// Upscaler. The game renders its own extent into the top-left corner of
// full-size swapchain images (a framebuffer may be smaller than its
// attachments). At present the corner is copied out bit for bit and scaled
// back over the whole image, so the game's channel order and sRGB encoding
// pass through unchanged and SGSR sees the gamma-encoded values it expects.
struct UpscaleChain : Effect {
    // The corner; |extent| is the size of the images.
    VkExtent2D input{};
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
    int announced=-1;
    ~UpscaleChain(){release();}
    void release(){
        if(!device)return;
        detach();
        auto& a=device->api;auto d=device->handle;
        for(auto& p:pipelines)if(p){a.DestroyPipeline(d,p,nullptr);p=VK_NULL_HANDLE;}
        antiAlias.release(*device);
        if(pool)a.DestroyDescriptorPool(d,pool,nullptr);
        if(layout)a.DestroyPipelineLayout(d,layout,nullptr);
        if(descriptors)a.DestroyDescriptorSetLayout(d,descriptors,nullptr);
        if(sampler)a.DestroySampler(d,sampler,nullptr);
        for(Image* i:{&source,&result})i->release(*device);
        pool=VK_NULL_HANDLE;layout=VK_NULL_HANDLE;descriptors=VK_NULL_HANDLE;sampler=VK_NULL_HANDLE;
    }
};
std::shared_ptr<UpscaleChain> findUpscale(VkSwapchainKHR chain){
    std::lock_guard<std::mutex> lock(registry);
    auto found=swapchains.find(chain);
    return found==swapchains.end()?nullptr:found->second.upscale;
}
// |orderedFormat|: also a view with that format (Image::ordered). |budget|:
// bytes left to use, none allocated past it.
bool allocateDeviceImage(const Device& device,Image& image,VkExtent2D extent,VkFormat format,VkImageUsageFlags usage,
                         VkFormat viewFormat,VkFormat orderedFormat=VK_FORMAT_UNDEFINED,uint64_t* budget=nullptr){
    auto& a=device.api;auto d=device.handle;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};info.imageType=VK_IMAGE_TYPE_2D;info.format=format;
    if(viewFormat!=format||(orderedFormat!=VK_FORMAT_UNDEFINED&&orderedFormat!=format))info.flags=VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    info.extent={extent.width,extent.height,1};info.mipLevels=info.arrayLayers=1;info.samples=VK_SAMPLE_COUNT_1_BIT;
    info.tiling=VK_IMAGE_TILING_OPTIMAL;info.usage=usage;info.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
    if(a.CreateImage(d,&info,nullptr,&image.handle)!=VK_SUCCESS){image.handle=VK_NULL_HANDLE;return false;}
    VkMemoryRequirements req{};a.GetImageMemoryRequirements(d,image.handle,&req);
    if(budget){if(req.size>*budget)return false;*budget-=req.size;}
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
    if(orderedFormat==VK_FORMAT_UNDEFINED)return true;
    view.format=orderedFormat;
    if(a.CreateImageView(d,&view,nullptr,&image.ordered)!=VK_SUCCESS){image.ordered=VK_NULL_HANDLE;return false;}
    return true;
}
// An RGBA8 image of |extent|, for the copy of a presented image or what comes of it.
bool allocateWorkImage(const Device& device,Image& image,VkExtent2D extent,VkImageUsageFlags usage,
                       VkFormat orderedFormat=VK_FORMAT_UNDEFINED,uint64_t* budget=nullptr){
    return allocateDeviceImage(device,image,extent,VK_FORMAT_R8G8B8A8_UNORM,usage,VK_FORMAT_R8G8B8A8_UNORM,orderedFormat,budget);
}
VkFormat orderedFormat(VkFormat swapchain){return swapsChannels(swapchain)?VK_FORMAT_B8G8R8A8_UNORM:VK_FORMAT_UNDEFINED;}
bool createSampler(const Device& device,VkFilter filter,VkSampler& out){
    VkSamplerCreateInfo sample{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};sample.minFilter=sample.magFilter=filter;
    sample.addressModeU=sample.addressModeV=sample.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if(device.api.CreateSampler(device.handle,&sample,nullptr,&out)==VK_SUCCESS)return true;
    out=VK_NULL_HANDLE;return false;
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
// The FXAA dispatch over a width x height image whose descriptor set is bound:
// binding 0 samples the input, binding 1 is the output.
void dispatchFxaa(const Api& a,VkCommandBuffer cmd,VkPipelineLayout layout,uint32_t width,uint32_t height){
    float constants[6];
    fxaaParameters(settings(),constants);
    constants[4]=float(width);constants[5]=float(height);
    a.CmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(constants),constants);
    a.CmdDispatch(cmd,(width+7)/8,(height+7)/8,1);
}
const char* antiAliasName(int mode){return mode==AntiAliasSmaa?"SMAA":"FXAA";}
constexpr unsigned kMostBindings=8;
VkDescriptorType bindingType(unsigned storage,unsigned i){return storage>>i&1?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;}
// A descriptor set layout of |count| compute bindings: storage images where
// the bits of |storage| are set, combined image samplers elsewhere; its
// pipeline layout with |constants| bytes of push constants; and a pool for
// |sets| sets.
bool descriptorLayout(const Device& device,unsigned count,unsigned storage,uint32_t constants,uint32_t sets,
                      VkDescriptorSetLayout& descriptors,VkPipelineLayout& layout,VkDescriptorPool& pool){
    auto& a=device.api;auto d=device.handle;
    VkDescriptorSetLayoutBinding bindings[kMostBindings]{};unsigned stored=0;
    for(unsigned i=0;i<count;++i){bindings[i].binding=i;bindings[i].descriptorCount=1;bindings[i].stageFlags=VK_SHADER_STAGE_COMPUTE_BIT;
        bindings[i].descriptorType=bindingType(storage,i);stored+=storage>>i&1;}
    VkDescriptorSetLayoutCreateInfo setLayout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};setLayout.bindingCount=count;setLayout.pBindings=bindings;
    if(a.CreateDescriptorSetLayout(d,&setLayout,nullptr,&descriptors)!=VK_SUCCESS)return false;
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT,0,constants};
    VkPipelineLayoutCreateInfo pipelineLayout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};pipelineLayout.setLayoutCount=1;pipelineLayout.pSetLayouts=&descriptors;
    pipelineLayout.pushConstantRangeCount=1;pipelineLayout.pPushConstantRanges=&range;
    if(a.CreatePipelineLayout(d,&pipelineLayout,nullptr,&layout)!=VK_SUCCESS)return false;
    const VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,stored*sets},{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,(count-stored)*sets}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};poolInfo.maxSets=sets;poolInfo.poolSizeCount=count>stored?2:1;poolInfo.pPoolSizes=sizes;
    return a.CreateDescriptorPool(d,&poolInfo,nullptr,&pool)==VK_SUCCESS;
}
// Writes |count| bindings of |set|: |images[i]| with |samplers[i]|, or as
// storage images where the bits of |storage| are set.
void writeSet(const Device& device,VkDescriptorSet set,unsigned count,unsigned storage,const VkImageView* images,const VkSampler* samplers){
    VkDescriptorImageInfo infos[kMostBindings]{};VkWriteDescriptorSet writes[kMostBindings]{};
    for(unsigned i=0;i<count;++i){
        infos[i]={storage>>i&1?VK_NULL_HANDLE:samplers[i],images[i],VK_IMAGE_LAYOUT_GENERAL};
        writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[i].dstSet=set;writes[i].dstBinding=i;writes[i].descriptorCount=1;
        writes[i].descriptorType=bindingType(storage,i);writes[i].pImageInfo=&infos[i];
    }
    device.api.UpdateDescriptorSets(device.handle,count,writes,0,nullptr);
}
bool allocateSets(const Device& device,VkDescriptorPool pool,VkDescriptorSetLayout layout,uint32_t count,VkDescriptorSet* out){
    const VkDescriptorSetLayout layouts[4]={layout,layout,layout,layout};
    VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};info.descriptorPool=pool;info.descriptorSetCount=count;info.pSetLayouts=layouts;
    return device.api.AllocateDescriptorSets(device.handle,&info,out)==VK_SUCCESS;
}
// Whether a swapchain like |info| can be enlarged and upscaled on |d|.
bool upscaleSupported(const std::shared_ptr<Device>& d,const VkSwapchainCreateInfoKHR& info,VkExtent2D to){
    if(!d||!d->ready||d->protectedQueues||d->createdFamilies!=1||d->onlyFamily>=d->families.size())return false;
    if(!(d->families[d->onlyFamily].queueFlags&VK_QUEUE_COMPUTE_BIT))return false;
    // Shared presentable images are not in the present layout the pass expects.
    if(info.presentMode==VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR||info.presentMode==VK_PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR)return false;
    if(!surfaceCaps||!formatProperties||info.imageArrayLayers!=1||(info.flags&VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR)||
       transferOf(info.imageFormat)!=Transfer::Copy)return false;
    const VkExtent2D from=info.imageExtent;
    if(!from.width||!from.height||to.width<from.width||to.height<from.height||(to.width==from.width&&to.height==from.height)||
       uint64_t(to.width)*to.height>kMostPixels)return false;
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
    const Device& device=*u.device;
    if(!allocateDeviceImage(device,u.source,u.input,u.format,
           VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,VK_FORMAT_R8G8B8A8_UNORM,orderedFormat(u.format))||
       !allocateWorkImage(device,u.result,u.extent,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT)||
       !createSampler(device,VK_FILTER_LINEAR,u.sampler)||
       !descriptorLayout(device,2,0b10,24,1,u.descriptors,u.layout,u.pool)||
       !computePipeline(device,u.layout,sgsrUpscaleShader,sizeof(sgsrUpscaleShader),u.pipelines[0])||
       !computePipeline(device,u.layout,sgsrQualityUpscaleShader,sizeof(sgsrQualityUpscaleShader),u.pipelines[1])||
       !allocateSets(device,u.pool,u.descriptors,1,&u.set))return false;
    const VkImageView images[]={u.source.view,u.result.view};const VkSampler samplers[]={u.sampler,VK_NULL_HANDLE};
    writeSet(device,u.set,2,0b10,images,samplers);
    return true;
}
bool prepareAntiAliasCommon(const Device& device,AntiAliasUnit& u){
    return (u.output.handle||allocateWorkImage(device,u.output,u.extent,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT))&&
           (u.linear||createSampler(device,VK_FILTER_LINEAR,u.linear))&&(u.point||createSampler(device,VK_FILTER_NEAREST,u.point));
}
bool prepareFxaaUnit(const Device& device,AntiAliasUnit& u){
    if(!prepareAntiAliasCommon(device,u)||
       !descriptorLayout(device,2,0b10,24,1,u.fxaaDescriptors,u.fxaaLayout,u.fxaaPool)||
       !computePipeline(device,u.fxaaLayout,fxaaShader,sizeof(fxaaShader),u.fxaaPipeline)||
       !allocateSets(device,u.fxaaPool,u.fxaaDescriptors,1,&u.fxaaSet))return false;
    const VkImageView images[]={u.input,u.output.view};const VkSampler samplers[]={u.linear,VK_NULL_HANDLE};
    writeSet(device,u.fxaaSet,2,0b10,images,samplers);
    return true;
}
bool prepareSmaaUnit(const Device& device,AntiAliasUnit& u){
    auto& a=device.api;auto d=device.handle;
    const auto sampledStorage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_STORAGE_BIT;
    const auto lookup=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if(!prepareAntiAliasCommon(device,u)||
       !allocateWorkImage(device,u.edges,u.extent,sampledStorage)||!allocateWorkImage(device,u.blend,u.extent,sampledStorage)||
       !allocateDeviceImage(device,u.area,{uint32_t(smaaAreaWidth),uint32_t(smaaAreaHeight)},VK_FORMAT_R8G8_UNORM,lookup,VK_FORMAT_R8G8_UNORM)||
       !allocateDeviceImage(device,u.search,{uint32_t(smaaSearchWidth),uint32_t(smaaSearchHeight)},VK_FORMAT_R8_UNORM,lookup,VK_FORMAT_R8_UNORM))return false;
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
    if(!descriptorLayout(device,6,0b100000,32,3,u.smaaDescriptors,u.smaaLayout,u.smaaPool)||
       !computePipeline(device,u.smaaLayout,smaaEdgesShader,sizeof(smaaEdgesShader),u.smaaPipelines[0])||
       !computePipeline(device,u.smaaLayout,smaaWeightsShader,sizeof(smaaWeightsShader),u.smaaPipelines[1])||
       !computePipeline(device,u.smaaLayout,smaaBlendShader,sizeof(smaaBlendShader),u.smaaPipelines[2])||
       !allocateSets(device,u.smaaPool,u.smaaDescriptors,3,u.smaaSets))return false;
    // Bindings: colorTex, edgesTex, blendTex, areaTex, searchTex (point), and
    // the pass's output: edges, weights, then the result.
    const VkImageView outputs[3]={u.edges.view,u.blend.view,u.output.view};
    const VkSampler samplers[6]={u.linear,u.linear,u.linear,u.linear,u.point,VK_NULL_HANDLE};
    for(int i=0;i<3;++i){
        const VkImageView images[6]={i?u.input:u.edgeInput,u.edges.view,u.blend.view,u.area.view,u.search.view,outputs[i]};
        writeSet(device,u.smaaSets[i],6,0b100000,images,samplers);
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
    const uint32_t width=u.extent.width,height=u.extent.height;
    if(!u.outputInitialized){initializeLayouts(a,cmd,{u.output.handle});u.outputInitialized=true;}
    barrier(a,cmd,u.output.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_WRITE_BIT);
    if(mode==AntiAliasSmaa){
        if(!u.smaaInitialized){
            initializeLayouts(a,cmd,{u.edges.handle,u.blend.handle});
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
void recordUpscale(UpscaleChain& u,VkCommandBuffer cmd,VkImage image,int mode,int antiAlias){
    auto& a=u.device->api;
    if(!u.initialized)initializeLayouts(a,cmd,{u.source.handle,u.result.handle});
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
                                 float(u.extent.width),float(u.extent.height)};
        a.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,u.pipelines[mode==UpscaleSgsrQuality?1:0]);
        a.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,u.layout,0,1,&u.set,0,nullptr);
        a.CmdPushConstants(cmd,u.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(constants),constants);
        a.CmdDispatch(cmd,(u.extent.width+7)/8,(u.extent.height+7)/8,1);
        barrier(a,cmd,u.result.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_READ_BIT);
        VkImageCopy whole{};whole.srcSubresource=whole.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        whole.extent={u.extent.width,u.extent.height,1};
        a.CmdCopyImage(cmd,u.result.handle,VK_IMAGE_LAYOUT_GENERAL,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&whole);
    }else{
        // Same formats on both sides, so the blit filters in the game's encoding.
        barrier(a,cmd,u.source.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_READ_BIT);
        VkImageBlit blit{};blit.srcSubresource=blit.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        blit.srcOffsets[1]={int32_t(u.input.width),int32_t(u.input.height),1};
        blit.dstOffsets[1]={int32_t(u.extent.width),int32_t(u.extent.height),1};
        a.CmdBlitImage(cmd,u.source.handle,VK_IMAGE_LAYOUT_GENERAL,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,
                       mode==UpscaleNearest?VK_FILTER_NEAREST:VK_FILTER_LINEAR);
    }
    barrier(a,cmd,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,0);
}
// The |member| effect of the swapchain |handle| presented on |queue|, made on
// first use (prepareEffect does the rest); null when the swapchain takes no
// effects or another queue family presents it now.
template<class T> std::shared_ptr<T> findEffect(VkQueue queue,VkSwapchainKHR handle,std::shared_ptr<T> Swapchain::*member){
    std::lock_guard<std::mutex> lock(registry);
    auto found=swapchains.find(handle);
    auto presenting=queues.find(queue);
    if(found==swapchains.end()||!found->second.effects||presenting==queues.end()||presenting->second.device!=found->second.device)return nullptr;
    const Swapchain& chain=found->second;
    auto& effect=found->second.*member;
    if(!effect){
        effect=std::make_shared<T>();
        effect->device=chain.device;effect->handle=handle;effect->extent=chain.extent;effect->format=chain.format;
        effect->sharing=chain.sharing;effect->family=presenting->second.family;
    }
    return effect->family==presenting->second.family?effect:nullptr;
}
// Makes |e|'s resources on first use; false when it cannot run.
template<class T> bool prepareEffect(T& e,const char* tag,const char* name){
    if(e.failed||e.prepared)return !e.failed;
    e.prepared=(!e.slots.empty()||e.attach())&&e.prepare();
    if(!e.prepared){
        e.failed=true;
        e.release();
        __android_log_print(ANDROID_LOG_WARN,tag,"Vulkan %s unavailable for swapchain %ux%u format=%d",name,e.extent.width,e.extent.height,int(e.format));
    }
    return e.prepared;
}
// Has |record|(command buffer, presented image) record a pass of |e| and
// submits it in place of the present's own wait: the wait semaphores of |info|
// are consumed exactly once, here, and |ready| is signaled when the pass is
// done. |ready| stays null when the frame is to be presented as it is.
template<class Record> VkResult submitEffect(Effect& e,VkQueue queue,const VkPresentInfoKHR& info,VkSemaphore& ready,const char* tag,Record record){
    const uint32_t index=info.pImageIndices[0];
    if(e.failed||index>=e.slots.size())return VK_SUCCESS;
    auto& a=e.device->api;const VkDevice device=e.device->handle;
    Slot& slot=e.slots[index];
    // The image was presented before, so its last pass has long finished.
    const VkResult waited=a.WaitForFences(device,1,&slot.fence,VK_TRUE,1000000000ULL);
    if(waited==VK_ERROR_DEVICE_LOST)return waited;
    if(waited!=VK_SUCCESS)return VK_SUCCESS;
    // Passes share images, and only one queue runs them in order.
    if(e.queue!=queue){if(e.queue&&!e.idle())return VK_SUCCESS;e.queue=queue;}
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    bool recorded=a.ResetCommandBuffer(slot.command,0)==VK_SUCCESS&&a.BeginCommandBuffer(slot.command,&begin)==VK_SUCCESS;
    if(recorded){record(slot.command,e.images[index]);recorded=a.EndCommandBuffer(slot.command)==VK_SUCCESS;}
    if(!recorded||a.ResetFences(device,1,&slot.fence)!=VK_SUCCESS){
        e.failed=true;
        __android_log_print(ANDROID_LOG_WARN,tag,"Vulkan pass could not be recorded");
        return VK_SUCCESS;
    }
    std::vector<VkPipelineStageFlags> stages(info.waitSemaphoreCount,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount=info.waitSemaphoreCount;submit.pWaitSemaphores=info.pWaitSemaphores;submit.pWaitDstStageMask=stages.data();
    submit.commandBufferCount=1;submit.pCommandBuffers=&slot.command;
    submit.signalSemaphoreCount=1;submit.pSignalSemaphores=&slot.ready;
    const VkResult status=a.QueueSubmit(queue,1,&submit,slot.fence);
    if(status!=VK_SUCCESS){
        e.failed=true;
        __android_log_print(ANDROID_LOG_WARN,tag,"Vulkan pass could not be submitted VkResult=%d",int(status));
        return status;
    }
    e.initialized=e.submitted=true;
    ready=slot.ready;
    return VK_SUCCESS;
}
VkResult upscaleFrame(UpscaleChain& u,VkQueue queue,const VkPresentInfoKHR& info,int mode,VkSemaphore& ready){
    std::lock_guard<std::mutex> lock(u.mutex);
    int antiAlias=antiAliasing();
    if(antiAlias!=AntiAliasOff){
        u.antiAlias.setInput(u.source,u.input);
        if(!prepareAntiAlias(*u.device,u.antiAlias,antiAlias))antiAlias=AntiAliasOff;
    }
    const VkResult status=submitEffect(u,queue,info,ready,"VirtualUpscale",
        [&](VkCommandBuffer cmd,VkImage image){recordUpscale(u,cmd,image,mode,antiAlias);});
    if(!ready)return status;
    if(antiAlias!=AntiAliasOff&&u.antiAlias.announced!=antiAlias){
        u.antiAlias.announced=antiAlias;
        __android_log_print(ANDROID_LOG_INFO,"VirtualAntiAlias","Vulkan %s active on the upscaler input %ux%u",
                            antiAliasName(antiAlias),u.input.width,u.input.height);
    }
    if(u.announced!=mode){
        u.announced=mode;
        __android_log_print(ANDROID_LOG_INFO,"VirtualUpscale","Vulkan upscaler mode=%d %ux%u -> %ux%u",mode,
                            u.input.width,u.input.height,u.extent.width,u.extent.height);
    }
    return status;
}
// Anti-aliasing of a swapchain that is not upscaled.
struct AntiAliasChain : Effect {
    // The presented image; the unit's output is copied back over it.
    Image source;
    AntiAliasUnit unit;
    ~AntiAliasChain(){release();}
    void release(){if(device){detach();unit.release(*device);source.release(*device);}}
    bool prepare(){
        if(!allocateWorkImage(*device,source,extent,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,orderedFormat(format)))return false;
        unit.setInput(source,extent);
        return true;
    }
};
VkResult antiAliasFrame(VkQueue queue,const VkPresentInfoKHR& info,int mode,VkSemaphore& ready){
    auto f=findEffect(queue,info.pSwapchains[0],&Swapchain::antiAlias);
    if(!f)return VK_SUCCESS;
    std::lock_guard<std::mutex> lock(f->mutex);
    if(!prepareEffect(*f,"VirtualAntiAlias","anti-aliasing")||!prepareAntiAlias(*f->device,f->unit,mode))return VK_SUCCESS;
    const VkResult status=submitEffect(*f,queue,info,ready,"VirtualAntiAlias",[&](VkCommandBuffer cmd,VkImage image){
        auto& a=f->device->api;
        if(!f->initialized)initializeLayouts(a,cmd,{f->source.handle});
        copyOut(*f,cmd,image,f->source.handle);
        recordAntiAlias(a,cmd,f->unit,mode);
        copyIn(*f,cmd,f->unit.output.handle,image);
    });
    if(ready&&f->unit.announced!=mode){
        f->unit.announced=mode;
        __android_log_print(ANDROID_LOG_INFO,"VirtualAntiAlias","Vulkan %s active %ux%u",antiAliasName(mode),f->extent.width,f->extent.height);
    }
    return status;
}
// Frame blending of a swapchain: the presented image is blended into the
// history (half float) and, unless it starts the history over, replaced by it.
struct BlendChain : Effect {
    Image source,history,output;
    VkSampler sampler=VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptors=VK_NULL_HANDLE;VkPipelineLayout layout=VK_NULL_HANDLE;
    VkDescriptorPool pool=VK_NULL_HANDLE;VkDescriptorSet set=VK_NULL_HANDLE;VkPipeline pipeline=VK_NULL_HANDLE;
    uint64_t last=0;unsigned version=0;
    bool valid=false,announced=false;
    ~BlendChain(){release();}
    void release(){
        if(!device)return;
        detach();
        auto& a=device->api;auto d=device->handle;
        if(pipeline)a.DestroyPipeline(d,pipeline,nullptr);
        if(pool)a.DestroyDescriptorPool(d,pool,nullptr);
        if(layout)a.DestroyPipelineLayout(d,layout,nullptr);
        if(descriptors)a.DestroyDescriptorSetLayout(d,descriptors,nullptr);
        if(sampler)a.DestroySampler(d,sampler,nullptr);
        pipeline=VK_NULL_HANDLE;pool=VK_NULL_HANDLE;layout=VK_NULL_HANDLE;
        descriptors=VK_NULL_HANDLE;sampler=VK_NULL_HANDLE;set=VK_NULL_HANDLE;
        for(Image* i:{&source,&history,&output})i->release(*device);
        valid=false;
    }
    bool prepare(){
        // Half-float storage images are required of every Vulkan device.
        if(!allocateWorkImage(*device,source,extent,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT)||
           !allocateDeviceImage(*device,history,extent,VK_FORMAT_R16G16B16A16_SFLOAT,VK_IMAGE_USAGE_STORAGE_BIT,VK_FORMAT_R16G16B16A16_SFLOAT)||
           !allocateWorkImage(*device,output,extent,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT)||
           !createSampler(*device,VK_FILTER_NEAREST,sampler)||
           !descriptorLayout(*device,3,0b110,16,1,descriptors,layout,pool)||!allocateSets(*device,pool,descriptors,1,&set)||
           !computePipeline(*device,layout,frameBlendShader,sizeof(frameBlendShader),pipeline))return false;
        const VkImageView views[3]={source.view,history.view,output.view};
        const VkSampler samplers[3]={sampler,VK_NULL_HANDLE,VK_NULL_HANDLE};
        writeSet(*device,set,3,0b110,views,samplers);
        return true;
    }
};
void recordBlend(BlendChain& b,VkCommandBuffer cmd,VkImage image,float weight){
    auto& a=b.device->api;
    if(!b.initialized)initializeLayouts(a,cmd,{b.source.handle,b.history.handle,b.output.handle});
    copyOut(b,cmd,image,b.source.handle);
    // The previous frame's blend is read here; its output copy must be done.
    barrier(a,cmd,b.history.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
    barrier(a,cmd,b.output.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_WRITE_BIT);
    const float constants[4]={weight,float(b.extent.width),float(b.extent.height),0.f};
    a.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,b.pipeline);
    a.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,b.layout,0,1,&b.set,0,nullptr);
    a.CmdPushConstants(cmd,b.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(constants),constants);
    a.CmdDispatch(cmd,(b.extent.width+7)/8,(b.extent.height+7)/8,1);
    // Starting over: the frame is shown as it is.
    if(weight>=1.f){keepImage(b,cmd,image);return;}
    barrier(a,cmd,b.output.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_READ_BIT);
    copyIn(b,cmd,b.output.handle,image);
}
VkResult blendFrame(VkQueue queue,const VkPresentInfoKHR& info,VkSemaphore& ready){
    const Settings options=settings();
    if(options.frameBlend<=0.f||options.displayHz<=0.f)return VK_SUCCESS;
    auto b=findEffect(queue,info.pSwapchains[0],&Swapchain::blend);
    if(!b)return VK_SUCCESS;
    std::lock_guard<std::mutex> lock(b->mutex);
    if(!prepareEffect(*b,"VirtualFrameBlend","frame blending"))return VK_SUCCESS;
    const uint64_t now=nowNs();
    float weight=frameBlendWeight(options,b->last?int64_t(now-b->last):0);
    // A settings change starts over.
    if(!b->valid||b->version!=configGeneration())weight=1.f;
    const VkResult status=submitEffect(*b,queue,info,ready,"VirtualFrameBlend",
        [&](VkCommandBuffer cmd,VkImage image){recordBlend(*b,cmd,image,weight);});
    b->valid=ready!=VK_NULL_HANDLE;
    if(!ready)return status;
    b->last=now;b->version=configGeneration();
    if(!b->announced&&weight<1.f){
        b->announced=true;
        __android_log_print(ANDROID_LOG_INFO,"VirtualFrameBlend","Vulkan active %ux%u to %.0f Hz, shutter %.0f%%",
                            b->extent.width,b->extent.height,options.displayHz,options.frameBlend*100.f);
    }
    return status;
}
// Color correction in place, of an RGBA8 storage image the size of the effect.
struct ColorUnit {
    VkDescriptorSetLayout descriptors=VK_NULL_HANDLE;VkPipelineLayout layout=VK_NULL_HANDLE;
    VkDescriptorPool pool=VK_NULL_HANDLE;VkDescriptorSet set=VK_NULL_HANDLE;VkPipeline pipeline=VK_NULL_HANDLE;
    bool announced=false;
    void release(const Device& device){
        auto& a=device.api;auto d=device.handle;
        if(pipeline)a.DestroyPipeline(d,pipeline,nullptr);
        if(pool)a.DestroyDescriptorPool(d,pool,nullptr);
        if(layout)a.DestroyPipelineLayout(d,layout,nullptr);
        if(descriptors)a.DestroyDescriptorSetLayout(d,descriptors,nullptr);
        *this={};
    }
    bool prepare(const Device& device,const Image& target){
        if(!descriptorLayout(device,1,0b1,28,1,descriptors,layout,pool)||!allocateSets(device,pool,descriptors,1,&set)||
           !computePipeline(device,layout,colorShader,sizeof(colorShader),pipeline))return false;
        writeSet(device,set,1,0b1,&target.view,nullptr);
        return true;
    }
    // Leaves |target| readable by transfers.
    void record(const Effect& e,VkCommandBuffer cmd,const Image& target,const Settings& options){
        auto& a=e.device->api;
        const float constants[7]={options.colorRed,options.colorGreen,options.colorBlue,options.colorSaturation,
                                  float(e.extent.width),float(e.extent.height),swapsChannels(e.format)?1.f:0.f};
        barrier(a,cmd,target.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        a.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
        a.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&set,0,nullptr);
        a.CmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(constants),constants);
        a.CmdDispatch(cmd,(e.extent.width+7)/8,(e.extent.height+7)/8,1);
        barrier(a,cmd,target.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_READ_BIT);
        if(!announced){
            announced=true;
            __android_log_print(ANDROID_LOG_INFO,"VirtualRender","Vulkan color correction active %ux%u",e.extent.width,e.extent.height);
        }
    }
};
// Color correction of a swapchain without motion blur, which else includes it.
struct ColorChain : Effect {
    Image frame;
    ColorUnit unit;
    ~ColorChain(){release();}
    void release(){if(device){detach();unit.release(*device);frame.release(*device);}}
    bool prepare(){
        return allocateWorkImage(*device,frame,extent,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT)&&
               unit.prepare(*device,frame);
    }
};
VkResult colorFrame(VkQueue queue,const VkPresentInfoKHR& info,VkSemaphore& ready){
    auto c=findEffect(queue,info.pSwapchains[0],&Swapchain::color);
    if(!c)return VK_SUCCESS;
    std::lock_guard<std::mutex> lock(c->mutex);
    if(!prepareEffect(*c,"VirtualRender","color correction"))return VK_SUCCESS;
    return submitEffect(*c,queue,info,ready,"VirtualRender",[&](VkCommandBuffer cmd,VkImage image){
        if(!c->initialized)initializeLayouts(c->device->api,cmd,{c->frame.handle});
        copyOut(*c,cmd,image,c->frame.handle);
        c->unit.record(*c,cmd,c->frame,settings());
        copyIn(*c,cmd,c->frame.handle,image);
    });
}
// Motion blur of a swapchain, and color correction of what it makes.
struct BlurChain : Effect {
    // Those its images were made for (scale and memory), else the current ones.
    Settings options;
    VkExtent2D historyExtent{};
    // The last two frames, at the history's scale; raw is the full-size frame when that is smaller.
    Image frames[2],raw,flow,guide,output;
    VkSampler sampler=VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptors=VK_NULL_HANDLE;VkPipelineLayout layout=VK_NULL_HANDLE;
    VkPipeline pipelines[3]{};VkDescriptorPool pool=VK_NULL_HANDLE;VkDescriptorSet sets[4]{};
    ColorUnit color;
    uint32_t write=0;unsigned generation=0;uint64_t last=0;
    bool history=false,announced=false;
    ~BlurChain(){release();}
    void release(){if(device){detach();releaseResources();}}
    void releaseResources(){
        auto& a=device->api;auto d=device->handle;
        color.release(*device);
        for(auto& p:pipelines)if(p){a.DestroyPipeline(d,p,nullptr);p=VK_NULL_HANDLE;}
        if(pool)a.DestroyDescriptorPool(d,pool,nullptr);
        if(layout)a.DestroyPipelineLayout(d,layout,nullptr);
        if(descriptors)a.DestroyDescriptorSetLayout(d,descriptors,nullptr);
        if(sampler)a.DestroySampler(d,sampler,nullptr);
        pool=VK_NULL_HANDLE;layout=VK_NULL_HANDLE;descriptors=VK_NULL_HANDLE;sampler=VK_NULL_HANDLE;
        for(Image* i:{&frames[0],&frames[1],&raw,&flow,&guide,&output})i->release(*device);
        prepared=initialized=history=false;
    }
    bool prepare(){
        const uint32_t scale=uint32_t(options.scale);
        uint64_t budget=uint64_t(options.memoryMb)*1024*1024;
        historyExtent={(extent.width+scale-1)/scale,(extent.height+scale-1)/scale};
        const auto copied=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        const auto computed=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_STORAGE_BIT;
        const auto make=[&](Image& image,VkExtent2D size,VkImageUsageFlags usage){return allocateWorkImage(*device,image,size,usage,VK_FORMAT_UNDEFINED,&budget);};
        if(!make(frames[0],historyExtent,copied)||!make(frames[1],historyExtent,copied)||(scale>1&&!make(raw,extent,copied))||
           !make(flow,{(historyExtent.width+15)/16,(historyExtent.height+15)/16},computed)||!make(guide,{1,1},computed)||
           !make(output,extent,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT)||
           !createSampler(*device,VK_FILTER_LINEAR,sampler)||
           !descriptorLayout(*device,8,0b1010100,24,4,descriptors,layout,pool)||!allocateSets(*device,pool,descriptors,4,sets)||
           !computePipeline(*device,layout,guideShader,sizeof(guideShader),pipelines[0])||
           !computePipeline(*device,layout,motionShader,sizeof(motionShader),pipelines[1])||
           !computePipeline(*device,layout,resolveShader,sizeof(resolveShader),pipelines[2])||!color.prepare(*device,output))return false;
        VkSampler samplers[8];std::fill(samplers,samplers+8,sampler);
        for(unsigned n=0;n<4;++n){
            // Resolve (n>=2) uses full-detail raw input; estimation uses the smaller history.
            const unsigned current=n%2;
            const VkImageView views[8]={frames[1-current].view,n>=2&&raw.handle?raw.view:frames[current].view,flow.view,flow.view,
                                        output.view,guide.view,guide.view,frames[current].view};
            writeSet(*device,sets[n],8,0b1010100,views,samplers);
        }
        return true;
    }
};
void recordBlur(BlurChain& s,VkCommandBuffer cmd,VkImage image,bool blurred,float strength,bool correct){
    auto& a=s.device->api;
    if(!s.initialized)initializeLayouts(a,cmd,{s.frames[0].handle,s.frames[1].handle,s.raw.handle,s.flow.handle,s.guide.handle,s.output.handle});
    const VkImage current=s.frames[s.write].handle,full=s.raw.handle?s.raw.handle:current;
    // Retain the raw image; a processed output never becomes the next history frame.
    copyOut(s,cmd,image,full);
    if(s.raw.handle){
        VkImageBlit smaller{};smaller.srcSubresource=smaller.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        smaller.srcOffsets[1]={int32_t(s.extent.width),int32_t(s.extent.height),1};
        smaller.dstOffsets[1]={int32_t(s.historyExtent.width),int32_t(s.historyExtent.height),1};
        barrier(a,cmd,current,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT);
        a.CmdBlitImage(cmd,s.raw.handle,VK_IMAGE_LAYOUT_GENERAL,current,VK_IMAGE_LAYOUT_GENERAL,1,&smaller,VK_FILTER_LINEAR);
        barrier(a,cmd,current,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT);
    }
    if(!blurred&&!correct){keepImage(s,cmd,image);return;}
    if(blurred)for(unsigned stage=0;stage<3u;++stage){
        const float constants[]={float(stage==2?s.extent.width:s.historyExtent.width),float(stage==2?s.extent.height:s.historyExtent.height),
            strength,s.options.debug?1.f:0.f,float(s.extent.width)/s.historyExtent.width,float(s.extent.height)/s.historyExtent.height};
        a.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.layout,0,1,&s.sets[s.write+(stage==2?2:0)],0,nullptr);
        a.CmdPushConstants(cmd,s.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(constants),constants);
        const VkImage out=stage==0?s.guide.handle:stage==1?s.flow.handle:s.output.handle;
        barrier(a,cmd,out,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_WRITE_BIT);
        a.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.pipelines[stage]);
        const uint32_t w=stage==0?1:stage==1?(s.historyExtent.width+15)/16:s.extent.width;
        const uint32_t h=stage==0?1:stage==1?(s.historyExtent.height+15)/16:s.extent.height;
        a.CmdDispatch(cmd,(w+7)/8,(h+7)/8,1);
        barrier(a,cmd,out,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,stage==2?VK_ACCESS_TRANSFER_READ_BIT:VK_ACCESS_SHADER_READ_BIT);
    }else{
        // No blur this frame: the color pass works on a full-size copy.
        VkImageCopy whole{};whole.srcSubresource=whole.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};whole.extent={s.extent.width,s.extent.height,1};
        barrier(a,cmd,s.output.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT);
        a.CmdCopyImage(cmd,full,VK_IMAGE_LAYOUT_GENERAL,s.output.handle,VK_IMAGE_LAYOUT_GENERAL,1,&whole);
    }
    if(correct)s.color.record(s,cmd,s.output,s.options);
    copyIn(s,cmd,s.output.handle,image);
}
// |correct|: the frame's colors are also corrected here, when |ready| is set.
VkResult blurFrame(VkQueue queue,const VkPresentInfoKHR& info,bool correct,VkSemaphore& ready){
    auto s=findEffect(queue,info.pSwapchains[0],&Swapchain::blur);
    if(!s)return VK_SUCCESS;
    std::lock_guard<std::mutex> lock(s->mutex);
    const Settings options=settings();
    if((s->prepared||s->failed)&&(s->options.scale!=options.scale||s->options.memoryMb!=options.memoryMb)){
        if(!s->idle())return VK_SUCCESS;
        s->releaseResources();s->failed=false;
    }
    s->options=options;
    if(!prepareEffect(*s,"VirtualMotionBlur","motion blur"))return VK_SUCCESS;
    const uint64_t now=nowNs(),delta=now-s->last;
    const bool blurred=s->history&&s->generation==configGeneration()&&delta>0&&delta<=uint64_t(options.timeoutMs)*1000000;
    const float strength=options.strength*std::clamp(options.exposureMs*1000000.f/float(delta?delta:16666667),0.1f,2.f);
    const VkResult status=submitEffect(*s,queue,info,ready,"VirtualMotionBlur",
        [&](VkCommandBuffer cmd,VkImage image){recordBlur(*s,cmd,image,blurred,strength,correct);});
    s->history=ready!=VK_NULL_HANDLE;
    if(!ready)return status;
    s->last=now;s->generation=configGeneration();s->write=1-s->write;
    if(blurred&&!s->announced&&options.log){
        s->announced=true;
        __android_log_print(ANDROID_LOG_INFO,"VirtualMotionBlur","Vulkan active %ux%u",s->extent.width,s->extent.height);
    }
    return status;
}
// Whether effects can run over the images of a swapchain like |info| on |d|.
bool effectsSupported(const Device& d,const VkSwapchainCreateInfoKHR& info){
    const Transfer kind=transferOf(info.imageFormat);
    // The effects work on gamma-encoded values: no linear or HDR color spaces.
    if(!d.ready||kind==Transfer::None||!surfaceCaps||!formatProperties||info.imageArrayLayers!=1||
       (info.imageColorSpace!=VK_COLOR_SPACE_SRGB_NONLINEAR_KHR&&info.imageColorSpace!=VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT)||
       (info.flags&VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR)||!info.imageExtent.width||!info.imageExtent.height||
       uint64_t(info.imageExtent.width)*info.imageExtent.height>kMostPixels)return false;
    // Shared presentable images are not in the present layout the passes expect.
    if(info.presentMode==VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR||info.presentMode==VK_PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR)return false;
    VkSurfaceCapabilitiesKHR caps{};VkFormatProperties source{},work{};
    formatProperties(d.physical,info.imageFormat,&source);formatProperties(d.physical,VK_FORMAT_R8G8B8A8_UNORM,&work);
    const auto transfers=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const auto blits=VK_FORMAT_FEATURE_BLIT_SRC_BIT|VK_FORMAT_FEATURE_BLIT_DST_BIT;
    const auto features=blits|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    return surfaceCaps(d.physical,info.surface,&caps)==VK_SUCCESS&&(caps.supportedUsageFlags&transfers)==transfers&&
        (kind==Transfer::Copy||(source.optimalTilingFeatures&blits)==blits)&&(work.optimalTilingFeatures&features)==features;
}
VkResult createEffectSwapchain(VkDevice device,const VkSwapchainCreateInfoKHR* info,const VkAllocationCallbacks* allocator,VkSwapchainKHR* out,PFN_vkCreateSwapchainKHR original){
    const auto d=findDevice(device);
    if(!d||!info||!out)return original(device,info,allocator,out);
    VkSwapchainCreateInfoKHR copy=*info;
    bool effects=effectsSupported(*d,*info);
    // The switches are live, so transfer usage is fixed at creation.
    if(effects)copy.imageUsage|=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkResult result=original(device,&copy,allocator,out);
    if(result!=VK_SUCCESS&&copy.imageUsage!=info->imageUsage){effects=false;result=original(device,info,allocator,out);}
    if(result!=VK_SUCCESS)return result;
    if(!effects)__android_log_print(ANDROID_LOG_WARN,"VirtualRender","Vulkan swapchain %ux%u format=%d color space=%d present mode=%d takes no effects",
                                    info->imageExtent.width,info->imageExtent.height,int(info->imageFormat),int(info->imageColorSpace),int(info->presentMode));
    Swapchain chain;chain.device=d;chain.extent=info->imageExtent;chain.format=info->imageFormat;chain.effects=effects;
    if(info->imageSharingMode==VK_SHARING_MODE_CONCURRENT&&info->pQueueFamilyIndices)
        chain.sharing.assign(info->pQueueFamilyIndices,info->pQueueFamilyIndices+info->queueFamilyIndexCount);
    Swapchain stale;
    {std::lock_guard<std::mutex> lock(registry);stale=std::exchange(swapchains[*out],std::move(chain));}
    return result;
}
// A present that passes run before: each takes over the wait of the one before.
struct PresentInfo {
    VkPresentInfoKHR info;
    VkSemaphore wait=VK_NULL_HANDLE;
    // The struct of the app's chain that damage regions were taken out behind.
    VkBaseOutStructure* before=nullptr;VkBaseOutStructure* regions=nullptr;
    explicit PresentInfo(const VkPresentInfoKHR& app):info(app){}
    PresentInfo(const PresentInfo&)=delete;
    ~PresentInfo(){if(before)before->pNext=regions;}
    void after(VkSemaphore ready){
        wait=ready;
        info.waitSemaphoreCount=1;info.pWaitSemaphores=&wait;
        // The whole image changed: the app's damage regions no longer hold it.
        auto node=static_cast<VkBaseOutStructure*>(const_cast<void*>(info.pNext));
        if(node&&node->sType==VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR)info.pNext=node->pNext;
        else for(;node&&node->pNext;node=node->pNext)if(node->pNext->sType==VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR){
            before=node;regions=node->pNext;node->pNext=regions->pNext;return;
        }
    }
};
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
VkResult createSwapchain(VkDevice device,const VkSwapchainCreateInfoKHR* info,const VkAllocationCallbacks* allocator,VkSwapchainKHR* out,
                         PFN_vkCreateSwapchainKHR original,VkExtent2D upscaleTo,bool* upscaled){
    if(upscaled)*upscaled=false;
    if(!upscaleTo.width||!upscaleTo.height||!info||!out)return createEffectSwapchain(device,info,allocator,out,original);
    auto d=findDevice(device);
    if(!upscaleSupported(d,*info,upscaleTo)){
        __android_log_print(ANDROID_LOG_INFO,"VirtualUpscale","Vulkan swapchain %ux%u format=%d cannot be upscaled; using system scaling",
                            info->imageExtent.width,info->imageExtent.height,int(info->imageFormat));
        return createEffectSwapchain(device,info,allocator,out,original);
    }
    auto u=std::make_shared<UpscaleChain>();
    u->device=d;u->input=info->imageExtent;u->extent=upscaleTo;u->format=info->imageFormat;u->family=d->onlyFamily;
    if(!prepareUpscale(*u)){
        u->release();
        __android_log_print(ANDROID_LOG_WARN,"VirtualUpscale","Vulkan upscaler setup failed; using system scaling");
        return createEffectSwapchain(device,info,allocator,out,original);
    }
    VkSwapchainCreateInfoKHR enlarged=*info;
    enlarged.imageExtent=upscaleTo;
    enlarged.imageUsage|=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkResult result=createEffectSwapchain(device,&enlarged,allocator,out,original);
    if(result!=VK_SUCCESS){
        u->release();
        // oldSwapchain is retired even by a failed creation and cannot be
        // named again; the surface has no other swapchain to replace.
        VkSwapchainCreateInfoKHR retry=*info;
        retry.oldSwapchain=VK_NULL_HANDLE;
        return createEffectSwapchain(device,&retry,allocator,out,original);
    }
    u->handle=*out;
    // The images already have the full size: without the pass the game's
    // corner would be shown as it is, so a failure here is reported loudly.
    if(!u->attach()){
        u->failed=true;
        __android_log_print(ANDROID_LOG_ERROR,"VirtualUpscale","Vulkan upscaler could not attach to swapchain %ux%u",upscaleTo.width,upscaleTo.height);
    }
    {std::lock_guard<std::mutex> lock(registry);swapchains[*out].upscale=u;}
    if(upscaled)*upscaled=true;
    __android_log_print(ANDROID_LOG_INFO,"VirtualUpscale","Vulkan swapchain %ux%u rendered into %ux%u images",
                        info->imageExtent.width,info->imageExtent.height,upscaleTo.width,upscaleTo.height);
    return result;
}
bool VulkanMarks::mark(){
    std::lock_guard<std::mutex> lock(registry);
    auto found=queues.find(queue_);
    if(found==queues.end()||!found->second.device->ready)return false;
    Queue& q=found->second;auto& a=q.device->api;auto d=q.device->handle;
    VkFence& fence=q.marks[q.marked%3];
    if(!fence){
        VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if(a.CreateFence(d,&info,nullptr,&fence)!=VK_SUCCESS){fence=VK_NULL_HANDLE;return false;}
    }else if(a.WaitForFences(d,1,&fence,VK_TRUE,0)!=VK_SUCCESS||a.ResetFences(d,1,&fence)!=VK_SUCCESS)return false;
    if(a.QueueSubmit(queue_,0,nullptr,fence)!=VK_SUCCESS){
        // Reset and never submitted: a wait for it would not end.
        a.DestroyFence(d,fence,nullptr);fence=VK_NULL_HANDLE;
        return false;
    }
    ++q.marked;
    return true;
}
int VulkanMarks::wait(int age,int64_t timeoutNs){
    std::shared_ptr<Device> device;VkFence fence=VK_NULL_HANDLE;
    {
        std::lock_guard<std::mutex> lock(registry);
        auto found=queues.find(queue_);
        if(found==queues.end()||found->second.marked<=uint64_t(age))return -1;
        device=found->second.device;fence=found->second.marks[(found->second.marked-1-uint64_t(age))%3];
    }
    if(!fence)return -1;
    const VkResult result=device->api.WaitForFences(device->handle,1,&fence,VK_TRUE,uint64_t(timeoutNs));
    return result==VK_SUCCESS?1:result==VK_TIMEOUT?0:-1;
}
VkResult present(VkQueue queue,const VkPresentInfoKHR* info,PFN_vkQueuePresentKHR original,int upscaleMode,bool outputEffects){
    if(!info||info->swapchainCount!=1||!info->pSwapchains||!info->pImageIndices)return original(queue,info);
    PresentInfo frame(*info);
    VkResult status=VK_SUCCESS;
    // Runs |pass|(present info, semaphore to set) unless one before it lost the
    // frame. True when it was submitted: the present then waits for it.
    const auto run=[&](auto pass){
        VkSemaphore ready=VK_NULL_HANDLE;
        if(status==VK_SUCCESS)status=pass(frame.info,ready);
        if(ready)frame.after(ready);
        return ready!=VK_NULL_HANDLE;
    };
    if(auto u=findUpscale(info->pSwapchains[0]))
        run([&](const VkPresentInfoKHR& present,VkSemaphore& ready){return upscaleFrame(*u,queue,present,upscaleMode,ready);});
    else if(const int mode=antiAliasing();mode!=AntiAliasOff)
        run([&](const VkPresentInfoKHR& present,VkSemaphore& ready){return antiAliasFrame(queue,present,mode,ready);});
    if(outputEffects){
        const bool correct=colorCorrectionEnabled();
        run([&](const VkPresentInfoKHR& present,VkSemaphore& ready){return blendFrame(queue,present,ready);});
        const bool blurred=enabled()&&run([&](const VkPresentInfoKHR& present,VkSemaphore& ready){return blurFrame(queue,present,correct,ready);});
        if(correct&&!blurred)run([&](const VkPresentInfoKHR& present,VkSemaphore& ready){return colorFrame(queue,present,ready);});
    }
    if(status!=VK_SUCCESS){
        if(info->pResults)info->pResults[0]=status;
        return status;
    }
    return original(queue,&frame.info);
}
}
