#include "MotionBlur.h"
#include "shaders.h"
#include "../Dobby/dobby.h"
#include "../Utils/VirtualScreen.h"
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

// Vulkan motion blur. Frame generation is not implemented here: FrameGenV2
// receives Vulkan frames through its own redirected window (see FrameGenV2/).
namespace virtual_blur {
namespace {
#define DEVICE_API(X) X(GetSwapchainImagesKHR) X(DeviceWaitIdle) X(QueueSubmit) \
 X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindImageMemory) \
 X(CreateImageView) X(DestroyImageView) X(CreateSampler) X(DestroySampler) X(CreateShaderModule) X(DestroyShaderModule) \
 X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreatePipelineLayout) X(DestroyPipelineLayout) \
 X(CreateComputePipelines) X(DestroyPipeline) X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
 X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) X(ResetCommandBuffer) X(BeginCommandBuffer) X(EndCommandBuffer) \
 X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) X(CreateSemaphore) X(DestroySemaphore) \
 X(CmdPipelineBarrier) X(CmdBlitImage) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdDispatch)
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
    VkPipeline pipelines[3]{};VkDescriptorPool descriptorsPool=VK_NULL_HANDLE;
    VkDescriptorSet sets[4]{};VkCommandPool commands=VK_NULL_HANDLE;
    uint32_t family=UINT32_MAX,write=0,generation=0;uint64_t last=0,memoryBytes=0;
    bool prepared=false,initialized=false,history=false,failed=false,announced=false;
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
std::shared_ptr<Device> findDevice(VkDevice device){std::lock_guard<std::mutex> lock(registry);auto i=devices.find(device);return i==devices.end()?nullptr:i->second;}
std::shared_ptr<Chain> findChain(VkSwapchainKHR chain) {
    std::lock_guard<std::mutex> lock(registry);
    auto found = chains.find(chain);
    return found == chains.end() ? nullptr : found->second;
}
VkResult createdDevice(VkPhysicalDevice physical,const VkDeviceCreateInfo* info,const VkAllocationCallbacks* allocator,VkDevice* out){
    VkResult result=originalCreateDevice(physical,info,allocator,out);
    if(result!=VK_SUCCESS||!out)return result;
    auto d=std::make_shared<Device>();d->handle=*out;d->physical=physical;
    bool okay=true;
#define LOAD(name) d->api.name=reinterpret_cast<PFN_vk##name>(deviceProc(*out,"vk" #name));okay=okay&&d->api.name;
    DEVICE_API(LOAD)
#undef LOAD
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
    std::shared_ptr<Chain> retired;
    {std::lock_guard<std::mutex> lock(registry);auto i=chains.find(handle);if(i!=chains.end()){retired=std::move(i->second);chains.erase(i);}}
    retired.reset();originalDestroySwapchain(device,handle,allocator);
}
void destroyedDevice(VkDevice device,const VkAllocationCallbacks* allocator){
    std::vector<std::shared_ptr<Chain>> retired;
    {std::lock_guard<std::mutex> lock(registry);
        for(auto i=chains.begin();i!=chains.end();)if(i->second->device->handle==device){retired.push_back(std::move(i->second));i=chains.erase(i);}else ++i;
        for(auto i=queues.begin();i!=queues.end();)if(i->second.device->handle==device)i=queues.erase(i);else ++i;
        devices.erase(device);}
    retired.clear();originalDestroyDevice(device,allocator);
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
    VkPushConstantRange constants{VK_SHADER_STAGE_COMPUTE_BIT,0,24};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};layout.setLayoutCount=1;layout.pSetLayouts=&s.descriptors;
    layout.pushConstantRangeCount=1;layout.pPushConstantRanges=&constants;
    if(a.CreatePipelineLayout(d,&layout,nullptr,&s.layout)!=VK_SUCCESS||!pipeline(s,guideShader,sizeof(guideShader),s.pipelines[0],"guide")||
       !pipeline(s,motionShader,sizeof(motionShader),s.pipelines[1],"motion")||!pipeline(s,resolveShader,sizeof(resolveShader),s.pipelines[2],"resolve"))return false;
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
void barrier(Chain& s,VkCommandBuffer cmd,VkImage image,VkImageLayout from,VkImageLayout to,VkAccessFlags destination){
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};b.oldLayout=from;b.newLayout=to;
    b.srcAccessMask=from==VK_IMAGE_LAYOUT_UNDEFINED?0:VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;b.dstAccessMask=destination;
    b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.image=image;b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    s.device->api.CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,1,&b);
}
bool record(Chain& s,Slot& slot,uint32_t index,bool blurFrame,float strength){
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
        barrier(s,cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT);
        blit.dstOffsets[1]=blit.srcOffsets[1];
        a.CmdBlitImage(cmd,s.output.handle,VK_IMAGE_LAYOUT_GENERAL,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,VK_FILTER_NEAREST);
    }
    barrier(s,cmd,image,blurFrame?VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,0);
    return a.EndCommandBuffer(cmd)==VK_SUCCESS;
}
template<class Function>void hook(void* lib,const char* name,void* callback,Function& original){
    void* target=lib?dlsym(lib,name):nullptr;
    const int result=target?DobbyHook(target,callback,reinterpret_cast<void**>(&original)):-1;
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
VkResult createSwapchain(VkDevice device,const VkSwapchainCreateInfoKHR* info,const VkAllocationCallbacks* allocator,VkSwapchainKHR* out,PFN_vkCreateSwapchainKHR original){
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

VkResult present(VkQueue queue,const VkPresentInfoKHR* info,PFN_vkQueuePresentKHR original){
    if(!info||info->swapchainCount!=1||!info->pSwapchains||!info->pImageIndices||!enabled())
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
            __android_log_print(ANDROID_LOG_WARN,"VirtualMotionBlur","Unsupported Vulkan queue or image resources");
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
    const bool blurFrame=recent&&s->generation==configGeneration()&&delta<=uint64_t(s->options.timeoutMs)*1000000;
    const float strength=s->options.strength*
        std::clamp(s->options.exposureMs*1000000.f/float(delta?delta:16666667),0.1f,2.f);
    if(!record(*s,slot,real,blurFrame,strength)||api.ResetFences(device,1,&slot.fence)!=VK_SUCCESS){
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
    if(blurFrame&&!s->announced&&s->options.log){
        s->announced=true;
        __android_log_print(ANDROID_LOG_INFO,"VirtualMotionBlur","Vulkan active %ux%u",s->extent.width,s->extent.height);
    }
    return original(queue,&native);
}
}
