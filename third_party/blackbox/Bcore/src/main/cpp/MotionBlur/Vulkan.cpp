#include "MotionBlur.h"
#include "FrameGenerationTiming.h"
#include "FrameRateLimits.h"
#include "FrameGenerationDiagnostics.h"
#include "shaders.h"
#include "../Dobby/dobby.h"
#include "../Utils/VirtualScreen.h"
#include <android/log.h>
#include <sys/system_properties.h>
#include <dlfcn.h>
#include <algorithm>
#include <iterator>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <vector>
#include <time.h>

namespace virtual_blur {
namespace {
constexpr uint32_t maxPhases = 16;
// Odd, so the last spatial propagation pass writes the published flow fields.
constexpr unsigned frameGenPropagationPasses = 3;
constexpr uint32_t frameGenShader[] =
#include <framegen.spv.inc>
;
constexpr uint32_t frameGenFlowShader[] =
#include <framegen_flow.spv.inc>
;
constexpr uint32_t frameGenGlobalShader[] =
#include <framegen_global.spv.inc>
;
constexpr uint32_t frameGenIsolatedShader[] =
#include <framegen_isolated.spv.inc>
;
const uint32_t frameGenRecoveryShader[]=
#include <framegen_recovery.spv.inc>
;
constexpr uint32_t frameGenCompatShader[] =
#include <framegen_compat.spv.inc>
;
#define DEVICE_API(X) X(GetSwapchainImagesKHR) X(GetDeviceQueue) X(DeviceWaitIdle) X(QueueSubmit) \
 X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindImageMemory) \
 X(CreateImageView) X(DestroyImageView) X(CreateSampler) X(DestroySampler) X(CreateShaderModule) X(DestroyShaderModule) \
 X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreatePipelineLayout) X(DestroyPipelineLayout) \
 X(CreateComputePipelines) X(DestroyPipeline) X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
 X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) X(ResetCommandBuffer) X(BeginCommandBuffer) X(EndCommandBuffer) \
 X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) X(CreateSemaphore) X(DestroySemaphore) \
 X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) X(MapMemory) X(UnmapMemory) X(CmdCopyImageToBuffer) X(CmdPipelineBarrier) X(CmdBlitImage) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdDispatch) \
 X(FreeCommandBuffers) X(CreateQueryPool) X(DestroyQueryPool) X(CmdResetQueryPool) X(CmdWriteTimestamp) X(GetQueryPoolResults)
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
PFN_vkAcquireNextImageKHR originalAcquire = nullptr;
PFN_vkAcquireNextImage2KHR originalAcquire2 = nullptr;
PFN_vkEnumerateDeviceExtensionProperties enumerateExtensions = nullptr;
PFN_vkGetDeviceProcAddr deviceProc=nullptr;
PFN_vkGetPhysicalDeviceMemoryProperties memoryProperties=nullptr;
PFN_vkGetPhysicalDeviceQueueFamilyProperties familyProperties=nullptr;
PFN_vkGetPhysicalDeviceFormatProperties formatProperties=nullptr;
PFN_vkGetPhysicalDeviceProperties physicalProperties=nullptr;
PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR surfaceCaps=nullptr;
std::once_flag installOnce;
std::atomic_bool installed{false};
uint64_t nowNs(){timespec t{};clock_gettime(CLOCK_MONOTONIC,&t);return uint64_t(t.tv_sec)*1000000000+t.tv_nsec;}
struct Device {
    VkDevice handle;VkPhysicalDevice physical;Api api;
    VkPhysicalDeviceMemoryProperties memory{};
    std::vector<VkQueueFamilyProperties> families;
    unsigned createdFamilies=0;bool protectedQueues=false,ready=false;
    bool ownDisplayTiming = false;
    PFN_vkGetRefreshCycleDurationGOOGLE refreshCycle = nullptr;
    PFN_vkGetPastPresentationTimingGOOGLE pastTiming = nullptr;
};
enum GpuStage {StageHistory, StageCoarse, StageFine, StagePropagate, StageGlobal, StageResolve, gpuStageCount};
constexpr const char* gpuStageNames[gpuStageCount]={"history","coarse","fine","propagate","global","resolve"};
bool gpuTimingRequested(){
    static std::atomic<int64_t> checked{-1};static std::atomic_bool enabled{false};
    const int64_t second=int64_t(time(nullptr));
    if(checked.exchange(second)!=second){char value[PROP_VALUE_MAX]{};__system_property_get("debug.rgt.fg.gpu_timing",value);enabled=value[0]=='1';}
    return enabled;
}
constexpr uint32_t frameGenBaselineFrames = 20, frameGenSlowFrames = 6;
constexpr uint64_t frameGenLitePeriod = 20000000;
bool frameGenGuardEnabled(){
    static std::atomic<int64_t> checked{-1};static std::atomic_bool enabled{true};
    const int64_t second=int64_t(time(nullptr));
    if(checked.exchange(second)!=second){char value[PROP_VALUE_MAX]{};__system_property_get("debug.rgt.fg.guard",value);enabled=strcmp(value,"off")!=0;}
    return enabled;
}
int frameGenSkipMask(){
    static std::atomic<int64_t> checked{-1};static std::atomic_int mask{0};
    const int64_t second=int64_t(time(nullptr));
    if(checked.exchange(second)!=second){char value[PROP_VALUE_MAX]{};__system_property_get("debug.rgt.fg.skip",value);mask=atoi(value);}
    return mask;
}
struct Image {VkImage handle=VK_NULL_HANDLE;VkDeviceMemory memory=VK_NULL_HANDLE;VkImageView view=VK_NULL_HANDLE;};
struct Slot {
    VkBuffer diagnosticBuffer=VK_NULL_HANDLE;
    VkDeviceMemory diagnosticMemory=VK_NULL_HANDLE;
    bool diagnosticPending=false;
    unsigned diagnosticSamples=0;
    VkCommandBuffer command=VK_NULL_HANDLE;
    VkCommandBuffer copyReal=VK_NULL_HANDLE;
    VkFence fence=VK_NULL_HANDLE;
    VkSemaphore ready=VK_NULL_HANDLE;
    std::vector<VkSemaphore> acquireSemaphores;
};
struct Chain {
    std::shared_ptr<Device> device;
    VkSwapchainKHR handle;VkExtent2D extent,historyExtent;VkFormat format;
    VkPresentModeKHR presentMode;
    VkSurfaceKHR surface;
    VkFence lastFence = VK_NULL_HANDLE;
    VkQueryPool timing = VK_NULL_HANDLE;
    float timestampPeriod = 0.f;
    bool timingPending = false;
    std::array<double, gpuStageCount> stageMs{};
    uint32_t stageSamples = 0;
    uint32_t gpuBusySkips = 0;
    uint32_t baselineFrames = 0, slowFrames = 0;
    bool generatedPending = false;
    uint64_t baselinePeriod = 0;
    bool overBudget = false;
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
    std::recursive_mutex acquireMutex;
    bool retired = false; // protected by acquireMutex
    bool frameGenPrepared = false, frameGenFailed = false;
    VkPipeline interpolate = VK_NULL_HANDLE, estimateFlow = VK_NULL_HANDLE, globalFlow = VK_NULL_HANDLE;
    VkPipeline isolatedFlow = VK_NULL_HANDLE, recoveryFlow = VK_NULL_HANDLE;
    Image fgForward, fgBackward, fgForwardRaw, fgBackwardRaw, fgCoarseForward, fgCoarseBackward, fgGlobalForward, fgGlobalBackward, fgGlobalScratch, fgFrames[2];
    VkExtent2D fgExtent{}, fgFrameExtent{};
    bool lite = false;
    VkDescriptorPool fgPool = VK_NULL_HANDLE;
    // 0-1 coarse, 2-3 fine, 4-5 resolve, 6-7 global, 8-9 propagate raw->final, 10-11 final->raw.
    VkDescriptorSet fgSets[12]{};
    bool fgFlowInitialized = false;
    VkCommandBuffer phases[2][frameGenPhaseCacheSize]{};
    uint32_t preparedCounts[2]{};
    bool temporalValid=false,compatibilityResolve=false;
    std::vector<VkCommandBuffer> copyToPresent;
    uint64_t refreshPeriod = 0, lastSource = 0, sourcePeriod = 0, lastReport = 0;
    uint64_t nextRefreshCheck = 0;
    int hintMultiplier = 0;
    uint32_t presentId = 0, nativeCount = 0, generatedCount = 0;
    uint32_t timedGeneratedCount = 0, timedNativeCount = 0, timingUnreported = 0;
    struct TimingEntry { bool synthetic; uint64_t desired; };
    std::map<uint32_t, TimingEntry> pendingTiming;
    uint64_t lastActualPresent = 0, maxActualGap = 0, maxPresentLate = 0;
    uint32_t timingSamples = 0;
    uint64_t acquireNs = 0, paceNs = 0, presentNs = 0, lastNativeDeadline = 0, lastCappedSubmit = 0;
    std::mutex mutex;
    Chain(std::shared_ptr<Device> d,VkSwapchainKHR chain,const VkSwapchainCreateInfoKHR& info):
        device(d),handle(chain),extent(info.imageExtent),format(info.imageFormat),presentMode(info.presentMode),surface(info.surface){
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
            if(s.diagnosticBuffer)a.DestroyBuffer(d,s.diagnosticBuffer,nullptr);
            if(s.diagnosticMemory)a.FreeMemory(d,s.diagnosticMemory,nullptr);
            if(s.fence)a.DestroyFence(d,s.fence,nullptr);
            if(s.ready)a.DestroySemaphore(d,s.ready,nullptr);
            for(auto semaphore:s.acquireSemaphores)if(semaphore)a.DestroySemaphore(d,semaphore,nullptr);
        }
        if(commands)a.DestroyCommandPool(d,commands,nullptr);
        if(timing)a.DestroyQueryPool(d,timing,nullptr);
        for(auto p:pipelines)if(p)a.DestroyPipeline(d,p,nullptr);
        if(interpolate)a.DestroyPipeline(d,interpolate,nullptr);
        if(estimateFlow)a.DestroyPipeline(d,estimateFlow,nullptr);
        if(globalFlow)a.DestroyPipeline(d,globalFlow,nullptr);
        if(recoveryFlow)a.DestroyPipeline(d,recoveryFlow,nullptr);
        if(isolatedFlow)a.DestroyPipeline(d,isolatedFlow,nullptr);
        if(fgPool)a.DestroyDescriptorPool(d,fgPool,nullptr);
        if(descriptorsPool)a.DestroyDescriptorPool(d,descriptorsPool,nullptr);
        if(layout)a.DestroyPipelineLayout(d,layout,nullptr);
        if(descriptors)a.DestroyDescriptorSetLayout(d,descriptors,nullptr);
        if(sampler)a.DestroySampler(d,sampler,nullptr);
        for(auto i:{frames[0],frames[1],raw,flow,output,guide,fgForward,fgBackward,fgForwardRaw,fgBackwardRaw,fgCoarseForward,fgCoarseBackward,fgGlobalForward,fgGlobalBackward,fgGlobalScratch,fgFrames[0],fgFrames[1]}){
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
bool canAddDisplayTiming(VkPhysicalDevice physical, const VkDeviceCreateInfo& info) {
    bool swapchain = false;
    for (uint32_t i = 0; i < info.enabledExtensionCount; ++i) {
        const char* name = info.ppEnabledExtensionNames[i];
        if (!std::strcmp(name, VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME)) return false;
        if (!std::strcmp(name, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) swapchain = true;
    }
    uint32_t count = 0;
    if (!swapchain || !enumerateExtensions ||
        enumerateExtensions(physical, nullptr, &count, nullptr) != VK_SUCCESS || !count) return false;
    std::vector<VkExtensionProperties> available(count);
    if (enumerateExtensions(physical, nullptr, &count, available.data()) != VK_SUCCESS) return false;
    return std::any_of(available.begin(), available.begin() + count, [](const auto& extension) {
        return !std::strcmp(extension.extensionName, VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);
    });
}
VkResult createdDevice(VkPhysicalDevice physical,const VkDeviceCreateInfo* info,const VkAllocationCallbacks* allocator,VkDevice* out){
    VkResult result = VK_ERROR_EXTENSION_NOT_PRESENT;
    bool ownTiming = false;
    if (info && canAddDisplayTiming(physical, *info)) {
        std::vector<const char*> names(info->ppEnabledExtensionNames,
                                       info->ppEnabledExtensionNames + info->enabledExtensionCount);
        names.push_back(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);
        VkDeviceCreateInfo extended = *info;
        extended.enabledExtensionCount = uint32_t(names.size());
        extended.ppEnabledExtensionNames = names.data();
        result = originalCreateDevice(physical, &extended, allocator, out);
        ownTiming = result == VK_SUCCESS;
    }
    if (!ownTiming) result = originalCreateDevice(physical, info, allocator, out);
    if(result!=VK_SUCCESS||!out)return result;
    auto d=std::make_shared<Device>();d->handle=*out;d->physical=physical;
    d->ownDisplayTiming = ownTiming;
    if (ownTiming) d->refreshCycle = reinterpret_cast<PFN_vkGetRefreshCycleDurationGOOGLE>(
        deviceProc(*out, "vkGetRefreshCycleDurationGOOGLE"));
    if (ownTiming) d->pastTiming = reinterpret_cast<PFN_vkGetPastPresentationTimingGOOGLE>(
        deviceProc(*out, "vkGetPastPresentationTimingGOOGLE"));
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
VkResult acquiredImage(VkDevice device, VkSwapchainKHR chain, uint64_t timeout, VkSemaphore semaphore,
                       VkFence fence, uint32_t* image) {
    auto state = findChain(chain);
    std::unique_lock<std::recursive_mutex> gate;
    if (state) gate = std::unique_lock<std::recursive_mutex>(state->acquireMutex);
    return originalAcquire(device, chain, timeout, semaphore, fence, image);
}
VkResult acquiredImage2(VkDevice device, const VkAcquireNextImageInfoKHR* info, uint32_t* image) {
    auto state = info ? findChain(info->swapchain) : nullptr;
    std::unique_lock<std::recursive_mutex> gate;
    if (state) gate = std::unique_lock<std::recursive_mutex>(state->acquireMutex);
    return originalAcquire2(device, info, image);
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
bool pipeline(Chain& s,const uint32_t* code,size_t bytes,VkPipeline& out,const char* name="motion-blur"){
    auto& a=s.device->api;auto d=s.device->handle;VkShaderModule module=VK_NULL_HANDLE;
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};info.codeSize=bytes;info.pCode=code;
    VkResult moduleResult=a.CreateShaderModule(d,&info,nullptr,&module);
    if(moduleResult!=VK_SUCCESS){__android_log_print(ANDROID_LOG_WARN,"VirtualFrameGen","Shader module %s failed VkResult=%d",name,int(moduleResult));return false;}
    VkComputePipelineCreateInfo p{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};p.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    p.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;p.stage.module=module;p.stage.pName="main";p.layout=s.layout;
    VkResult result=a.CreateComputePipelines(d,VK_NULL_HANDLE,1,&p,nullptr,&out);a.DestroyShaderModule(d,module,nullptr);
    if(result!=VK_SUCCESS){
        __android_log_print(ANDROID_LOG_WARN,"VirtualFrameGen","Compute pipeline %s failed VkResult=%d",name,int(result));
        if(out)a.DestroyPipeline(d,out,nullptr);
        out=VK_NULL_HANDLE;return false;
    }
    __android_log_print(ANDROID_LOG_INFO,"VirtualFrameGen","Compute pipeline %s ready",name);return true;
}
// Optional coherent host readback. A failed allocation never disables FG.
bool diagnosticBuffer(Chain& s,Slot& slot){
    if(slot.diagnosticBuffer)return true;
    auto& a=s.device->api;auto d=s.device->handle;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size=16+32*18*4;info.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if(a.CreateBuffer(d,&info,nullptr,&slot.diagnosticBuffer)!=VK_SUCCESS)return false;
    VkMemoryRequirements req{};a.GetBufferMemoryRequirements(d,slot.diagnosticBuffer,&req);
    uint32_t memory=UINT32_MAX;
    for(uint32_t i=0;i<s.device->memory.memoryTypeCount;++i)
        if((req.memoryTypeBits&(1u<<i))&&(s.device->memory.memoryTypes[i].propertyFlags&
           (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))==
           (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)){memory=i;break;}
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize=req.size;allocation.memoryTypeIndex=memory;
    if(memory!=UINT32_MAX&&a.AllocateMemory(d,&allocation,nullptr,&slot.diagnosticMemory)==VK_SUCCESS&&
       a.BindBufferMemory(d,slot.diagnosticBuffer,slot.diagnosticMemory,0)==VK_SUCCESS)return true;
    a.DestroyBuffer(d,slot.diagnosticBuffer,nullptr);slot.diagnosticBuffer=VK_NULL_HANDLE;
    if(slot.diagnosticMemory)a.FreeMemory(d,slot.diagnosticMemory,nullptr);
    slot.diagnosticMemory=VK_NULL_HANDLE;return false;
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
    if(a.CreatePipelineLayout(d,&layout,nullptr,&s.layout)!=VK_SUCCESS||!pipeline(s,guideShader,sizeof(guideShader),s.pipelines[0])||
       !pipeline(s,motionShader,sizeof(motionShader),s.pipelines[1])||!pipeline(s,resolveShader,sizeof(resolveShader),s.pipelines[2]))return false;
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
        // Resolve sets are immutable and distinct from estimation sets.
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
bool record(Chain& s,Slot& slot,uint32_t index,bool blurFrame,bool estimateMotion,float strength){
    auto& a=s.device->api;auto cmd=slot.command;
    if(a.ResetCommandBuffer(cmd,0)!=VK_SUCCESS)return false;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if(a.BeginCommandBuffer(cmd,&begin)!=VK_SUCCESS)return false;
    if(!s.initialized)for(auto i:{s.frames[0],s.frames[1],s.raw,s.flow,s.output,s.guide})
        if(i.handle)barrier(s,cmd,i.handle,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT);
    const bool timed=s.timing&&estimateMotion;
    auto mark=[&](uint32_t query){if(timed)a.CmdWriteTimestamp(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,s.timing,query);};
    if(s.timing){a.CmdResetQueryPool(cmd,s.timing,0,gpuStageCount+1);s.timingPending=timed;}
    mark(0);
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
    }
    // Even the explicit blend path binds the flow descriptors. Give their
    // images a valid layout before any resolve dispatch, whether or not the
    // shader reads the motion branch at runtime.
    if (s.frameGenPrepared) {
        if (!s.fgFlowInitialized) {
            for (auto image : {s.fgForward,s.fgBackward,s.fgForwardRaw,s.fgBackwardRaw,s.fgCoarseForward,s.fgCoarseBackward,s.fgGlobalForward,s.fgGlobalBackward,s.fgGlobalScratch,s.fgFrames[0],s.fgFrames[1]})
                barrier(s,cmd,image.handle,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,
                        VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT);
        }
        auto history=s.fgFrames[s.write].handle;
        barrier(s,cmd,history,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT);
        blit.dstOffsets[1]={int32_t(s.fgFrameExtent.width),int32_t(s.fgFrameExtent.height),1};
        a.CmdBlitImage(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,history,VK_IMAGE_LAYOUT_GENERAL,1,&blit,s.lite?VK_FILTER_LINEAR:VK_FILTER_NEAREST);
        barrier(s,cmd,history,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT);
    }
    mark(1+StageHistory);
    if (estimateMotion) {
        for (unsigned stage=0;stage<3u;++stage) {
            const bool fine=stage==1,global=stage==2;
            a.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,global?s.globalFlow:s.estimateFlow);
            const Image forward=global?(s.write?s.fgGlobalBackward:s.fgGlobalForward):(fine?s.fgForwardRaw:s.fgCoarseForward);
            const Image backward=global?s.fgGlobalScratch:(fine?s.fgBackwardRaw:s.fgCoarseBackward);
            for (auto field:{forward,backward})
                barrier(s,cmd,field.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_WRITE_BIT);
            const float params[]={float(s.fgExtent.width),float(s.fgExtent.height),float(stage),s.lite?1.f:0.f,s.temporalValid?1.f:0.f,1.f};
            a.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.layout,0,1,&s.fgSets[s.write+(global?6:2*stage)],0,nullptr);
            a.CmdPushConstants(cmd,s.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(params),params);
            const unsigned block=fine?4:32;
            const uint32_t w=(s.fgExtent.width+block-1)/block,h=(s.fgExtent.height+block-1)/block;
            const int skip=frameGenSkipMask();
            if(!(skip&(global?8:fine?2:1)))a.CmdDispatch(cmd,global?1:(w+7)/8,global?1:(h+7)/8,1);
            if(global && s.isolatedFlow && !s.lite && !(skip&8)){
                // The first dispatch clears isolated metadata; order the
                // second write and keep its failure isolated at pipeline creation.
                barrier(s,cmd,forward.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_WRITE_BIT);
                a.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.isolatedFlow);
                a.CmdDispatch(cmd,1,1,1);
                if(s.recoveryFlow){
                    barrier(s,cmd,forward.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
                    a.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.recoveryFlow);
                    a.CmdDispatch(cmd,1,1,1);
                }
            }
            for(auto field:{forward,backward})
                barrier(s,cmd,field.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT);
            mark(1+(stage==0?StageCoarse:fine?StageFine:StageGlobal));
            if(fine){
                // Spatial propagation (phase 3). Independent block matches
                // cannot resolve textureless or edge-aligned blocks, nor
                // represent rotation/scale. Odd pass count ends in fgForward.
                a.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.estimateFlow);
                for(unsigned pass=0;pass<(s.lite?0u:frameGenPropagationPasses);++pass){
                    const bool toFinal=pass%2==0;
                    for(auto field:{toFinal?s.fgForward:s.fgForwardRaw,toFinal?s.fgBackward:s.fgBackwardRaw})
                        barrier(s,cmd,field.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_WRITE_BIT);
                    const float propagate[]={float(s.fgExtent.width),float(s.fgExtent.height),3.f,0.f,0.f,1.f};
                    a.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.layout,0,1,&s.fgSets[s.write+(toFinal?8:10)],0,nullptr);
                    a.CmdPushConstants(cmd,s.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(propagate),propagate);
                    if(!(skip&4))a.CmdDispatch(cmd,(w+7)/8,(h+7)/8,1);
                    for(auto field:{toFinal?s.fgForward:s.fgForwardRaw,toFinal?s.fgBackward:s.fgBackwardRaw})
                        barrier(s,cmd,field.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT);
                }
                mark(1+StagePropagate);
            }
        }
    }
    if(estimateMotion && slot.diagnosticBuffer && detailedMotionDiagnostics()){
        auto global=s.write?s.fgGlobalBackward:s.fgGlobalForward;
        barrier(s,cmd,global.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferImageCopy copy{};copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent={4,1,1};
        a.CmdCopyImageToBuffer(cmd,global.handle,VK_IMAGE_LAYOUT_GENERAL,slot.diagnosticBuffer,1,&copy);
        barrier(s,cmd,global.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_READ_BIT);
        slot.diagnosticSamples=0;
        if(!s.compatibilityResolve && !blurFrame && s.extent.width>=32 && s.extent.height>=18){
            slot.diagnosticSamples=32*18;
            barrier(s,cmd,s.output.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_SHADER_WRITE_BIT);
            a.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.interpolate);
            a.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s.layout,0,1,&s.fgSets[s.write+4],0,nullptr);
            const float params[]={float(s.fgFrameExtent.width),float(s.fgFrameExtent.height),-0.5f,0.f,float(s.fgFrameExtent.width)/s.fgExtent.width,float(s.fgFrameExtent.height)/s.fgExtent.height};
            a.CmdPushConstants(cmd,s.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(params),params);
            a.CmdDispatch(cmd,4,3,1);
            barrier(s,cmd,s.output.handle,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_READ_BIT);
            copy.bufferOffset=16;copy.imageExtent={32,18,1};
            a.CmdCopyImageToBuffer(cmd,s.output.handle,VK_IMAGE_LAYOUT_GENERAL,slot.diagnosticBuffer,1,&copy);
        }
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        a.CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);
    }
    if (blurFrame) {
        barrier(s,cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT);
        blit.dstOffsets[1]=blit.srcOffsets[1];
        a.CmdBlitImage(cmd,s.output.handle,VK_IMAGE_LAYOUT_GENERAL,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,VK_FILTER_NEAREST);
    }
    barrier(s,cmd,image,blurFrame?VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,0);
    return a.EndCommandBuffer(cmd)==VK_SUCCESS;
}

// The driver reports completed presentation timestamps, not just queued images.
void collectPresentationTiming(Chain& s) {
    if (!s.device->pastTiming || s.pendingTiming.empty()) return;
    // The driver retains limited history, not an unlimited event stream.
    // Poll between presents as well as at the beginning of a source pair.
    // Keep all WSI calls on the existing present thread.
    std::array<VkPastPresentationTimingGOOGLE,64> timings{};
    for(unsigned pass=0;pass<4;++pass){
        uint32_t count=uint32_t(timings.size());
        const VkResult status=s.device->pastTiming(s.device->handle,s.handle,&count,timings.data());
        if(status!=VK_SUCCESS&&status!=VK_INCOMPLETE)break;
        count=std::min(count,uint32_t(timings.size()));
        std::sort(timings.begin(),timings.begin()+count,[](const auto& a,const auto& b){
            return a.actualPresentTime<b.actualPresentTime;
        });
        for(uint32_t i=0;i<count;++i){
            const auto& timing=timings[i];
            auto found=s.pendingTiming.find(timing.presentID);
            if(found==s.pendingTiming.end())continue;
            if(timing.actualPresentTime){
                if(found->second.synthetic)++s.timedGeneratedCount;
                else ++s.timedNativeCount;
                ++s.timingSamples;
                if(s.lastActualPresent&&timing.actualPresentTime>s.lastActualPresent)
                    s.maxActualGap=std::max(s.maxActualGap,timing.actualPresentTime-s.lastActualPresent);
                s.lastActualPresent=std::max(s.lastActualPresent,timing.actualPresentTime);
                if(timing.actualPresentTime>found->second.desired)
                    s.maxPresentLate=std::max(s.maxPresentLate,timing.actualPresentTime-found->second.desired);
            }else ++s.timingUnreported;
            s.pendingTiming.erase(found);
        }
        if(status==VK_SUCCESS||!count)break;
    }
    const uint64_t now=nowNs();
    for(auto it=s.pendingTiming.begin();it!=s.pendingTiming.end();){
        if(now>it->second.desired&&now-it->second.desired>2000000000ULL){
            ++s.timingUnreported;it=s.pendingTiming.erase(it);
        }else ++it;
    }
}

bool beginReusable(Chain& s, VkCommandBuffer& command) {
    auto& api = s.device->api;
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool = s.commands;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    if (api.AllocateCommandBuffers(s.device->handle, &allocate, &command) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
    return api.BeginCommandBuffer(command, &begin) == VK_SUCCESS;
}

bool prepareFrameGeneration(Chain& s) {
    auto& api = s.device->api;
    if (!originalAcquire || s.images.size() < 2) return false;
    char quality[PROP_VALUE_MAX]{};
    __system_property_get("debug.rgt.fg.quality", quality);
    if (!strcmp(quality, "lite")) s.lite = true;
    if (gpuTimingRequested() && physicalProperties && api.CreateQueryPool && api.CmdWriteTimestamp) {
        VkPhysicalDeviceProperties properties{};
        physicalProperties(s.device->physical, &properties);
        VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryType = VK_QUERY_TYPE_TIMESTAMP;
        info.queryCount = gpuStageCount + 1;
        if (properties.limits.timestampPeriod > 0.f &&
            api.CreateQueryPool(s.device->handle, &info, nullptr, &s.timing) == VK_SUCCESS)
            s.timestampPeriod = properties.limits.timestampPeriod;
        else s.timing = VK_NULL_HANDLE;
        __android_log_print(ANDROID_LOG_INFO, "VirtualFrameGenGpu", "api=Vulkan timing=%d periodNs=%.3f",
                            s.timing != VK_NULL_HANDLE, double(properties.limits.timestampPeriod));
    }
    if (!pipeline(s, frameGenFlowShader, sizeof(frameGenFlowShader), s.estimateFlow, "fg-flow")) return false;
    if (!pipeline(s, frameGenGlobalShader, sizeof(frameGenGlobalShader), s.globalFlow, "fg-global")) return false;
    const bool advancedResolve=!s.lite&&pipeline(s, frameGenShader, sizeof(frameGenShader), s.interpolate, "fg-resolve");
    if (!advancedResolve &&
        !pipeline(s, frameGenCompatShader, sizeof(frameGenCompatShader), s.interpolate, "fg-resolve-compat")) return false;
    if (advancedResolve &&
        !pipeline(s, frameGenIsolatedShader, sizeof(frameGenIsolatedShader), s.isolatedFlow, "fg-isolated-optional"))
        __android_log_print(ANDROID_LOG_WARN,"VirtualFrameGen","Isolated motion unavailable; continuing with local flow");
    if(advancedResolve&&s.isolatedFlow)pipeline(s,frameGenRecoveryShader,sizeof(frameGenRecoveryShader),s.recoveryFlow,"fg-recovery-optional");
    if (!advancedResolve){
        s.compatibilityResolve=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualFrameGen","Using compatibility interpolation resolve");
    }
    // Full-resolution FG endpoints preserve object edges independently of blur.
    // Motion vectors still use the half-resolution coordinate system.
    s.fgFrameExtent=s.lite?VkExtent2D{(s.extent.width+1)/2,(s.extent.height+1)/2}:s.extent;
    s.fgExtent={(s.fgFrameExtent.width+1)/2,(s.fgFrameExtent.height+1)/2};
    for(auto& frame:s.fgFrames)
        if(!allocate(s,frame,s.fgFrameExtent.width,s.fgFrameExtent.height,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return false;
    const auto usage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_STORAGE_BIT;
    const uint32_t w=(s.fgExtent.width+3)/4,h=(s.fgExtent.height+3)/4;
    const uint32_t cw=(s.fgExtent.width+31)/32,ch=(s.fgExtent.height+31)/32;
    if(!allocate(s,s.fgForward,w,h,usage,VK_FORMAT_R16G16B16A16_SFLOAT)||
       !allocate(s,s.fgBackward,w,h,usage,VK_FORMAT_R16G16B16A16_SFLOAT)||
       !allocate(s,s.fgForwardRaw,w,h,usage,VK_FORMAT_R16G16B16A16_SFLOAT)||
       !allocate(s,s.fgBackwardRaw,w,h,usage,VK_FORMAT_R16G16B16A16_SFLOAT)||
       !allocate(s,s.fgCoarseForward,cw,ch,usage,VK_FORMAT_R16G16B16A16_SFLOAT)||
       !allocate(s,s.fgCoarseBackward,cw,ch,usage,VK_FORMAT_R16G16B16A16_SFLOAT)||
       !allocate(s,s.fgGlobalForward,4,1,usage|VK_IMAGE_USAGE_TRANSFER_SRC_BIT)||!allocate(s,s.fgGlobalBackward,4,1,usage|VK_IMAGE_USAGE_TRANSFER_SRC_BIT)||!allocate(s,s.fgGlobalScratch,4,1,usage))return false;
    VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,60},{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,36}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets=12;pool.poolSizeCount=2;pool.pPoolSizes=sizes;
    if(api.CreateDescriptorPool(s.device->handle,&pool,nullptr,&s.fgPool)!=VK_SUCCESS)return false;
    VkDescriptorSetLayout layouts[12];
    std::fill(std::begin(layouts),std::end(layouts),s.descriptors);
    VkDescriptorSetAllocateInfo sets{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    sets.descriptorPool=s.fgPool;sets.descriptorSetCount=12;sets.pSetLayouts=layouts;
    if(api.AllocateDescriptorSets(s.device->handle,&sets,s.fgSets)!=VK_SUCCESS)return false;
    for(unsigned n=0;n<12;++n) {
        const unsigned current=n%2;
        const bool coarse=n<2,fine=n>=2&&n<4,resolve=n>=4&&n<6,global=n>=6&&n<8;
        const bool toFinal=n>=8&&n<10,toRaw=n>=10;
        const Image currentGlobal=current?s.fgGlobalBackward:s.fgGlobalForward;
        const Image previousGlobal=current?s.fgGlobalForward:s.fgGlobalBackward;
        // The fine search writes raw fields; propagation ping-pongs them
        // and its last pass publishes fgForward/fgBackward.
        const bool rawOutput=(fine&&!s.lite)||toRaw;
        const Image writeF=global?currentGlobal:coarse?s.fgCoarseForward:rawOutput?s.fgForwardRaw:s.fgForward;
        const Image writeB=global?s.fgGlobalScratch:coarse?s.fgCoarseBackward:rawOutput?s.fgBackwardRaw:s.fgBackward;
        const Image readF=(coarse||resolve||toRaw)?s.fgForward:toFinal?s.fgForwardRaw:s.fgCoarseForward;
        const Image readB=(coarse||resolve||toRaw)?s.fgBackward:toFinal?s.fgBackwardRaw:s.fgCoarseBackward;
        const Image currentImage=s.fgFrames[current];
        const Image previousImage=s.fgFrames[1-current];
        Image images[]={previousImage,currentImage,writeF,readF,s.output,readB,writeB,global?previousGlobal:currentGlobal};
        VkDescriptorImageInfo infos[8]{};VkWriteDescriptorSet writes[8]{};
        for(unsigned i=0;i<8;++i){
            const bool storage=i==2||i==4||i==6;
            infos[i]={storage?VK_NULL_HANDLE:s.sampler,images[i].view,VK_IMAGE_LAYOUT_GENERAL};
            writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[i].dstSet=s.fgSets[n];writes[i].dstBinding=i;writes[i].descriptorCount=1;
            writes[i].descriptorType=storage?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[i].pImageInfo=&infos[i];
        }
        api.UpdateDescriptorSets(s.device->handle,8,writes,0,nullptr);
    }
    const size_t spareLimit = std::min<size_t>(s.images.size() - 1, maxPhases - 1);
    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    s.copyToPresent.resize(s.images.size());
    for (size_t i = 0; i < s.images.size(); ++i) {
        auto& slot = s.slots[i];
        slot.acquireSemaphores.resize(spareLimit);
        for (auto& acquired : slot.acquireSemaphores) {
            if (api.CreateSemaphore(s.device->handle, &semaphore, nullptr, &acquired) != VK_SUCCESS) return false;
        }
        auto& cmd = s.copyToPresent[i];
        if (!beginReusable(s, cmd)) return false;
        barrier(s, cmd, s.images[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT);
        VkImageBlit blit{};
        blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        const VkFilter filter = s.lite ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        blit.srcOffsets[1] = {int32_t(s.fgFrameExtent.width), int32_t(s.fgFrameExtent.height), 1};
        blit.dstOffsets[1] = {int32_t(s.extent.width), int32_t(s.extent.height), 1};
        api.CmdBlitImage(cmd, s.output.handle, VK_IMAGE_LAYOUT_GENERAL, s.images[i],
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, filter);
        barrier(s, cmd, s.images[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, 0);
        if (api.EndCommandBuffer(cmd) != VK_SUCCESS) return false;
        // If the driver rejects the batch, return already acquired images to
        // WSI with a copy of the real frame instead of stranding the drawables.
        if (!beginReusable(s, slot.copyReal)) return false;
        auto copy = slot.copyReal;
        barrier(s, copy, s.images[i], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_TRANSFER_READ_BIT);
        barrier(s, copy, s.output.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_WRITE_BIT);
        std::swap(blit.srcOffsets[1], blit.dstOffsets[1]);
        api.CmdBlitImage(copy, s.images[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.output.handle,
                         VK_IMAGE_LAYOUT_GENERAL, 1, &blit, filter);
        barrier(s, copy, s.output.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_READ_BIT);
        barrier(s, copy, s.images[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, 0);
        if (api.EndCommandBuffer(copy) != VK_SUCCESS) return false;
    }
    return true;
}

void releaseFrameGeneration(Chain& s) {
    auto& api = s.device->api;
    const VkDevice d = s.device->handle;
    api.DeviceWaitIdle(d);
    auto freeCommand = [&](VkCommandBuffer& command) {
        if (command) api.FreeCommandBuffers(d, s.commands, 1, &command);
        command = VK_NULL_HANDLE;
    };
    for (auto& set : s.phases) for (auto& command : set) freeCommand(command);
    s.preparedCounts[0] = s.preparedCounts[1] = 0;
    for (auto& command : s.copyToPresent) freeCommand(command);
    s.copyToPresent.clear();
    for (auto& slot : s.slots) {
        freeCommand(slot.copyReal);
        for (auto semaphore : slot.acquireSemaphores) if (semaphore) api.DestroySemaphore(d, semaphore, nullptr);
        slot.acquireSemaphores.clear();
    }
    for (auto pipeline : {&s.interpolate, &s.estimateFlow, &s.globalFlow, &s.isolatedFlow, &s.recoveryFlow}) {
        if (*pipeline) api.DestroyPipeline(d, *pipeline, nullptr);
        *pipeline = VK_NULL_HANDLE;
    }
    if (s.fgPool) api.DestroyDescriptorPool(d, s.fgPool, nullptr);
    s.fgPool = VK_NULL_HANDLE;
    std::fill(std::begin(s.fgSets), std::end(s.fgSets), VK_NULL_HANDLE);
    for (auto image : {&s.fgForward, &s.fgBackward, &s.fgForwardRaw, &s.fgBackwardRaw, &s.fgCoarseForward, &s.fgCoarseBackward,
                       &s.fgGlobalForward, &s.fgGlobalBackward, &s.fgGlobalScratch, &s.fgFrames[0], &s.fgFrames[1]}) {
        if (image->view) api.DestroyImageView(d, image->view, nullptr);
        if (image->handle) api.DestroyImage(d, image->handle, nullptr);
        if (image->memory) api.FreeMemory(d, image->memory, nullptr);
        *image = Image{};
    }
    if (s.timing) api.DestroyQueryPool(d, s.timing, nullptr);
    s.timing = VK_NULL_HANDLE;
    s.timingPending = false;
    s.lastFence = VK_NULL_HANDLE;
    s.frameGenPrepared = s.fgFlowInitialized = s.temporalValid = s.compatibilityResolve = false;
}

// Build the commands for every possible acquisition count before acquiring any
// WSI image. A partial batch still interpolates evenly between the two endpoints.
bool preparePhases(Chain& s, uint32_t requested) {
    auto& api = s.device->api;
    auto& prepared = s.preparedCounts[s.write];
    for (uint32_t count = prepared + 1; count <= requested; ++count) {
        for (uint32_t index = 1; index <= count; ++index) {
            auto& cmd = s.phases[s.write][frameGenPhaseIndex(index, count)];
            if (cmd) continue;
            if (!beginReusable(s, cmd)) return false;
            barrier(s, cmd, s.output.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    VK_ACCESS_SHADER_WRITE_BIT);
            api.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.interpolate);
            api.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.layout, 0, 1,
                                      &s.fgSets[s.write + 4], 0, nullptr);
            const auto& out = s.fgFrameExtent;
            const float constants[] = {float(out.width), float(out.height), frameGenPhase(index, count),
                0.f, float(out.width) / s.fgExtent.width, float(out.height) / s.fgExtent.height};
            api.CmdPushConstants(cmd, s.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), constants);
            api.CmdDispatch(cmd, (out.width + 7) / 8, (out.height + 7) / 8, 1);
            barrier(s, cmd, s.output.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    VK_ACCESS_TRANSFER_READ_BIT);
            if (s.timing && index == 1) api.CmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, s.timing, 1 + StageResolve);
            if (api.EndCommandBuffer(cmd) != VK_SUCCESS) return false;
        }
        prepared = count;
    }
    return true;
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
        physicalProperties=reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(dlsym(lib,"vkGetPhysicalDeviceProperties"));
        surfaceCaps=reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(dlsym(lib,"vkGetPhysicalDeviceSurfaceCapabilitiesKHR"));
        enumerateExtensions = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
            dlsym(lib, "vkEnumerateDeviceExtensionProperties"));
        hook(lib,"vkCreateDevice",reinterpret_cast<void*>(createdDevice),originalCreateDevice);
        hook(lib,"vkDestroyDevice",reinterpret_cast<void*>(destroyedDevice),originalDestroyDevice);
        hook(lib,"vkGetDeviceQueue",reinterpret_cast<void*>(gotQueue),originalGetQueue);
        hook(lib,"vkGetDeviceQueue2",reinterpret_cast<void*>(gotQueue2),originalGetQueue2);
        hook(lib,"vkDestroySwapchainKHR",reinterpret_cast<void*>(destroyedChain),originalDestroySwapchain);
        hook(lib,"vkAcquireNextImageKHR",reinterpret_cast<void*>(acquiredImage),originalAcquire);
        hook(lib,"vkAcquireNextImage2KHR",reinterpret_cast<void*>(acquiredImage2),originalAcquire2);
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
    ROUTE("vkAcquireNextImageKHR",originalAcquire,acquiredImage);
    ROUTE("vkAcquireNextImage2KHR",originalAcquire2,acquiredImage2);
#undef ROUTE
    return resolved;
}
VkResult createSwapchain(VkDevice device,const VkSwapchainCreateInfoKHR* info,const VkAllocationCallbacks* allocator,VkSwapchainKHR* out,PFN_vkCreateSwapchainKHR original,unsigned spareImages){
    auto old = info && info->oldSwapchain ? findChain(info->oldSwapchain) : nullptr;
    if (old) {
        std::lock_guard<std::recursive_mutex> lock(old->acquireMutex);
        old->retired = true;
    }
    auto d=findDevice(device);bool eligible=d&&d->ready&&info&&out&&surfaceCaps&&formatProperties&&
        info->imageArrayLayers==1&&info->imageColorSpace==VK_COLOR_SPACE_SRGB_NONLINEAR_KHR&&!(info->flags&VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR)&&
        (info->presentMode==VK_PRESENT_MODE_FIFO_KHR||info->presentMode==VK_PRESENT_MODE_FIFO_RELAXED_KHR||
         info->presentMode==VK_PRESENT_MODE_MAILBOX_KHR||info->presentMode==VK_PRESENT_MODE_IMMEDIATE_KHR)&&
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
        if(eligible) {
            // The switch is live. Usage flags and the drawable pool are fixed
            // at creation, including when the first frame is drawn with FG off.
            copy.imageUsage |= transfers;
            const uint32_t base = std::max(info->minImageCount, caps.minImageCount);
            uint32_t wanted = base + std::min(spareImages, UINT32_MAX - base);
            if (caps.maxImageCount) wanted = std::min(wanted, caps.maxImageCount);
            copy.minImageCount = std::max(info->minImageCount, wanted);
        }
    }
    VkResult result=original(device,eligible?&copy:info,allocator,out);
    // A driver can advertise a larger pool than it can allocate right now.
    // Retain transfer usage on a smaller pool so partial generation still works.
    while (eligible && !info->oldSwapchain && copy.minImageCount > info->minImageCount &&
           (result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY ||
            result == VK_ERROR_INITIALIZATION_FAILED)) {
        // Keep the largest pool the driver can allocate. Halving can skip a
        // viable image count and leave x4 with only the same spare capacity as x2.
        --copy.minImageCount;
        result = original(device, &copy, allocator, out);
    }
    if (eligible && result != VK_SUCCESS && !info->oldSwapchain &&
        (copy.imageUsage != info->imageUsage || copy.minImageCount != info->minImageCount)) {
        return original(device, info, allocator, out);
    }
    if(result==VK_SUCCESS&&eligible){
        std::lock_guard<std::mutex> lock(registry);
        chains[*out]=std::make_shared<Chain>(d,*out,copy);
    }
    return result;
}

VkResult present(VkQueue queue, const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR original, float displayHz) {
    if (!info || info->swapchainCount != 1 || !info->pSwapchains || !info->pImageIndices)
        return original(queue, info);
    auto s = findChain(info->pSwapchains[0]);
    if (!s) return original(queue, info);
    std::lock_guard<std::mutex> lock(s->mutex);
    const bool blur = enabled();
    const int multiplier = frameGenMultiplier();
    const auto configuredPeriod = multiplier > 1 ? virtualFrameGenConfiguredDisplayPeriod() : 0;
    auto cappedPresent = [&](const VkPresentInfoKHR* presentInfo) {
        if (configuredPeriod) {
            const auto deadline = s->lastCappedSubmit + configuredPeriod;
            if (s->lastCappedSubmit && deadline > nowNs()) {
                const timespec at{time_t(deadline/1000000000ULL),long(deadline%1000000000ULL)};
                while (clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&at,nullptr)==EINTR) {}
            }
            s->lastCappedSubmit=nowNs();
        } else s->lastCappedSubmit=0;
        return original(queue,presentInfo);
    };
    if ((!blur && multiplier <= 1) || s->failed) {
        if (s->hintMultiplier > 1 && multiplier <= 1) {
            updateVirtualVulkanFrameRate(s->surface, 0.f);
            s->hintMultiplier = 0;
        }
        s->history = false;
        s->temporalValid=false;
        s->lastSource = 0;
        s->sourcePeriod = 0;
        s->lastNativeDeadline = 0;
        s->pendingTiming.clear();
        s->timedGeneratedCount=s->timedNativeCount=s->timingUnreported=s->timingSamples=0;
        s->lastActualPresent=s->maxActualGap=s->maxPresentLate=0;
        s->nativeCount = s->generatedCount = 0;
        s->lastReport = s->acquireNs = s->paceNs = s->presentNs = 0;
        return cappedPresent(info);
    }

    bool allowExtra = multiplier > 1 && !s->frameGenFailed;
    const VkPresentTimesInfoGOOGLE* appTimes = nullptr;
    for (auto node = static_cast<const VkBaseInStructure*>(info->pNext); node; node = node->pNext) {
        if (node->sType == VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR) {
            s->history = false;
            return cappedPresent(info);
        }
        // Preserve per-image IDs and fences on the app's real present. Unknown
        // extensions may describe a device mask, an image layout, or app pacing.
        if (node->sType == VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE)
            appTimes = reinterpret_cast<const VkPresentTimesInfoGOOGLE*>(node);
        else if (node->sType != VK_STRUCTURE_TYPE_PRESENT_ID_KHR &&
            node->sType != VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT) allowExtra = false;
    }
    uint32_t family = UINT32_MAX;
    {
        std::lock_guard<std::mutex> registryLock(registry);
        auto found = queues.find(queue);
        if (found != queues.end() && found->second.device == s->device) family = found->second.family;
    }
    if (family == UINT32_MAX || (s->queue && s->queue != queue) || (!allowExtra && !blur)) {
        s->history = false;
        return cappedPresent(info);
    }
    const uint64_t now = nowNs();
    collectPresentationTiming(*s);
    const uint64_t previousSource = s->lastSource;
    s->lastSource = now;
    const uint64_t spacing = previousSource ? now - previousSource : 0;
    if (!spacing || spacing > 500000000ULL) s->sourcePeriod = 0;
    else s->sourcePeriod = s->sourcePeriod ? (3 * s->sourcePeriod + spacing) / 4 : spacing;
    if (s->hintMultiplier != multiplier || now >= s->nextRefreshCheck) {
        updateVirtualVulkanFrameRate(s->surface, s->sourcePeriod ? float(1e9 / s->sourcePeriod) : 0.f);
        s->hintMultiplier = multiplier;
        s->nextRefreshCheck = now + 500000000ULL;
        if (s->device->refreshCycle) {
            VkRefreshCycleDurationGOOGLE cycle{};
            if (s->device->refreshCycle(s->device->handle, s->handle, &cycle) == VK_SUCCESS)
                s->refreshPeriod = cycle.refreshDuration;
        }
    }
    const uint64_t period = std::max(s->refreshPeriod, frameRatePeriod(displayHz));
    if (!blur && period && s->sourcePeriod && s->sourcePeriod < period * 5 / 4) {
        s->history = false;
        return cappedPresent(info);
    }
    if (!s->prepared) {
        s->prepared = initialize(*s, family);
        if (!s->prepared) {
            s->failed = true;
            __android_log_print(ANDROID_LOG_WARN, "VirtualFrameGen", "Unsupported Vulkan queue or image resources");
            return cappedPresent(info);
        }
        s->queue = queue;
    }
    if (allowExtra && !s->frameGenPrepared && s->sourcePeriod) {
        if (s->sourcePeriod < frameGenLitePeriod) s->lite = true;
        s->frameGenPrepared = prepareFrameGeneration(*s);
        if (!s->frameGenPrepared) {
            s->frameGenFailed = true;
            allowExtra = false;
            __android_log_print(ANDROID_LOG_WARN, "VirtualFrameGen", "Cannot initialize Vulkan interpolation resources; see shader or allocation diagnostics");
            if (!blur) return cappedPresent(info);
        }
    }

    const uint32_t real = info->pImageIndices[0];
    if (real >= s->slots.size()) return cappedPresent(info);
    auto& api = s->device->api;
    const VkDevice device = s->device->handle;
    auto& slot = s->slots[real];
    const VkResult fenceStatus = api.WaitForFences(device, 1, &slot.fence, VK_TRUE, 0);
    if (fenceStatus != VK_SUCCESS) {
        s->history = false;
        if (fenceStatus == VK_ERROR_DEVICE_LOST) {
            if (info->pResults) info->pResults[0] = fenceStatus;
            return fenceStatus;
        }
        return cappedPresent(info);
    }
    if(slot.diagnosticPending){
        void* data=nullptr;
        if(api.MapMemory(device,slot.diagnosticMemory,0,16+32*18*4,0,&data)==VK_SUCCESS){
            reportMotion("Vulkan",static_cast<uint8_t*>(data),static_cast<uint8_t*>(data)+16,slot.diagnosticSamples);
            api.UnmapMemory(device,slot.diagnosticMemory);
        }
        slot.diagnosticPending=false;
    }
    if(detailedMotionDiagnostics())diagnosticBuffer(*s,slot);
    if(s->timing&&s->timingPending){
        uint64_t stamps[gpuStageCount+1]{};
        if(api.GetQueryPoolResults(device,s->timing,0,gpuStageCount+1,sizeof(stamps),stamps,sizeof(uint64_t),VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WAIT_BIT)==VK_SUCCESS){
            for(int i=0;i<gpuStageCount;++i)
                s->stageMs[i]+=stamps[i+1]>stamps[i]?double(stamps[i+1]-stamps[i])*s->timestampPeriod/1e6:0.0;
            if(++s->stageSamples>=30){
                char line[256];int used=0;double total=0;
                for(int i=0;i<gpuStageCount;++i){
                    const double ms=s->stageMs[i]/s->stageSamples;total+=ms;
                    used+=snprintf(line+used,sizeof(line)-used,"%s=%.2f ",gpuStageNames[i],ms);
                }
                __android_log_print(ANDROID_LOG_INFO,"VirtualFrameGenGpu","api=Vulkan samples=%u %stotalMs=%.2f",s->stageSamples,line,total);
                s->stageMs.fill(0);s->stageSamples=0;
            }
        }
        s->timingPending=false;
    }
    const uint64_t delta = now - s->last;
    const bool recent = s->history && delta > 0 && delta <= 500000000ULL;
    const bool blurFrame = blur && recent && s->generation == configGeneration() &&
        delta <= uint64_t(s->options.timeoutMs) * 1000000;
    uint32_t requested = allowExtra && recent && s->fgFlowInitialized ? uint32_t(multiplier - 1) : 0;
    if (requested && period) {
        const auto displayFrames = frameGenLimitedCount(s->sourcePeriod, period, int(maxPhases));
        requested = std::min(requested, uint32_t(displayFrames - 1));
    }
    requested = std::min(requested, uint32_t(slot.acquireSemaphores.size()));
    if (allowExtra && s->sourcePeriod && !s->overBudget && frameGenGuardEnabled()) {
        if (s->baselineFrames < frameGenBaselineFrames) {
            ++s->baselineFrames;
            s->baselinePeriod = s->sourcePeriod;
            requested = 0;
        } else if (requested && s->generatedPending &&
                   (s->slowFrames = spacing > s->baselinePeriod * 13 / 10 ? s->slowFrames + 1 : 0) >= frameGenSlowFrames) {
            __android_log_print(ANDROID_LOG_WARN, "VirtualFrameGen",
                "api=Vulkan game frame time rose from %.2f ms to %.2f ms with %s generation; %s",
                s->baselinePeriod / 1e6, spacing / 1e6, s->lite ? "lite" : "full",
                s->lite ? "generation stopped" : "switching to lite generation");
            s->slowFrames = 0;
            requested = 0;
            if (s->lite) {
                s->overBudget = true;
            } else {
                releaseFrameGeneration(*s);
                s->lite = true;
                s->history = false;
                s->generatedPending = false;
                return cappedPresent(info);
            }
        }
    }
    s->generatedPending = requested != 0;
    if (s->overBudget) requested = 0;
    if (requested && s->lastFence && s->lastFence != slot.fence &&
        api.WaitForFences(device, 1, &s->lastFence, VK_TRUE, 0) != VK_SUCCESS) {
        requested = 0;
        ++s->gpuBusySkips;
    }
    if(!recent){
        __android_log_print(ANDROID_LOG_DEBUG,"VirtualFrameGenHistory","api=Vulkan invalidated=1 reason=stalePair deltaMs=%.3f",delta/1e6);
        s->temporalValid=false;
    }
    if (requested && !preparePhases(*s, requested)) {
        s->frameGenFailed = true;
        requested = 0;
    }
    const float strength = s->options.strength *
        std::clamp(s->options.exposureMs * 1000000.f / float(delta ? delta : 16666667), 0.1f, 2.f);
    if (!record(*s, slot, real, blurFrame, requested != 0, strength) ||
        api.ResetFences(device, 1, &slot.fence) != VK_SUCCESS) {
        s->failed = true;
        return cappedPresent(info);
    }

    // No allocation or command recording after acquiring a spare. The app's
    // wait semaphores are consumed exactly once by this queue submission.
    std::vector<VkSemaphore> waits;
    waits.reserve(size_t(info->waitSemaphoreCount) + requested);
    if (info->waitSemaphoreCount)
        waits.assign(info->pWaitSemaphores, info->pWaitSemaphores + info->waitSemaphoreCount);
    std::vector<VkPipelineStageFlags> stages(waits.size() + requested, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    std::array<uint32_t, maxPhases - 1> extras{};
    uint32_t count = 0;
    if (requested) {
        std::unique_lock<std::recursive_mutex> gate(s->acquireMutex, std::try_to_lock);
        if (gate && !s->retired) {
            // Spare images are opportunistic: never consume a source interval
            // waiting for WSI buffers before submitting the game's frame.
            // One small budget covers the entire batch, not each acquire.
            const uint64_t acquireStart = nowNs();
            const uint64_t acquisitionBudget = std::min<uint64_t>(
                s->sourcePeriod / uint64_t(requested + 1) / 8, 1000000ULL);
            const uint64_t acquisitionDeadline = acquireStart + acquisitionBudget;
            for (; count < requested; ++count) {
                const uint64_t acquireNow = nowNs();
                const uint64_t timeout = acquisitionDeadline > acquireNow ? acquisitionDeadline - acquireNow : 0;
                const VkResult acquired = originalAcquire(device, s->handle, timeout,
                                                          slot.acquireSemaphores[count], VK_NULL_HANDLE,
                                                          &extras[count]);
                if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR) break;
                waits.push_back(slot.acquireSemaphores[count]);
            }
            s->acquireNs += nowNs() - acquireStart;
        }
    }
    std::array<VkSemaphore, maxPhases> signals{slot.ready};
    std::array<VkCommandBuffer, 2 * maxPhases - 1> commands{slot.command};
    for (uint32_t i = 0; i < count; ++i) {
        commands[2 * i + 1] = (frameGenSkipMask() & 16) ? slot.copyReal : s->phases[s->write][frameGenPhaseIndex(i + 1, count)];
        commands[2 * i + 2] = s->copyToPresent[extras[i]];
        signals[i + 1] = s->slots[extras[i]].ready;
    }
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = uint32_t(waits.size());
    submit.pWaitSemaphores = waits.data();
    submit.pWaitDstStageMask = stages.data();
    submit.commandBufferCount = 1 + 2 * count;
    submit.pCommandBuffers = commands.data();
    submit.signalSemaphoreCount = 1 + count;
    submit.pSignalSemaphores = signals.data();
    VkResult status = api.QueueSubmit(queue, 1, &submit, slot.fence);
    const bool interpolated = status == VK_SUCCESS;
    if (!interpolated) {
        s->failed = true;
        s->history = false;
        if (status == VK_ERROR_OUT_OF_HOST_MEMORY || status == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
            if (!count) return cappedPresent(info);
            commands[0] = slot.copyReal;
            for (uint32_t i = 0; i < count; ++i) commands[i + 1] = s->copyToPresent[extras[i]];
            submit.commandBufferCount = 1 + count;
            status = api.QueueSubmit(queue, 1, &submit, slot.fence);
        }
        if (status != VK_SUCCESS) {
            if (info->pResults) info->pResults[0] = status;
            return status;
        }
    } else {
        slot.diagnosticPending=requested&&slot.diagnosticBuffer&&detailedMotionDiagnostics();
        s->initialized = true;
        s->temporalValid=requested!=0;
        if (s->frameGenPrepared) s->fgFlowInitialized = true;
        s->history = true;
        s->last = now;
        s->generation = configGeneration();
        s->write = 1 - s->write;
        s->lastFence = slot.fence;
    }

    // Separate the actual presents on drivers without presentation timestamps.
    // MAILBOX can replace an enqueued midpoint when the endpoint follows immediately.
    const bool driverTiming = s->device->ownDisplayTiming && !appTimes;
    const uint64_t step = frameGenOutputStep(s->sourcePeriod, count + 1, period);
    // FIFO presents one queued image per refresh. At full display cadence,
    // submitting a FIFO batch does not need an additional sleep on the game
    // thread. Lower output rates and mailbox/immediate retain CPU pacing
    // when the driver cannot reliably schedule them.
    const bool fifo = s->presentMode == VK_PRESENT_MODE_FIFO_KHR;
    const bool fullCadence = period && step >= period * 9 / 10 &&
                             step <= period * 11 / 10;
    const bool paceOnCpu = !fifo || (!driverTiming && !fullCadence);
    // Large timestamped FIFO batches otherwise enqueue far ahead of actual
    // display and overflow the small presentation-history window.
    const bool boundedPacing=fifo&&driverTiming&&period&&count>=7;
    const uint64_t scheduleNow = nowNs();
    uint64_t firstTime = scheduleNow + (driverTiming && count ? 2 * period : 0);
    // Keep consecutive timestamped FIFO batches on a continuous timeline,
    // but reset rather than submit a catch-up burst or build an unbounded queue.
    if (count && fifo && driverTiming && s->lastNativeDeadline) {
        const uint64_t next = s->lastNativeDeadline + step;
        if (next >= scheduleNow + period / 2 && next <= firstTime + step) firstTime = next;
    }
    s->lastNativeDeadline = count && fifo && driverTiming ? firstTime + step * count : 0;
    auto presentImage = [&](uint32_t ordinal, const VkPresentInfoKHR& source, bool synthetic) {
        VkPresentInfoKHR present = source;
        present.waitSemaphoreCount = 1;
        const uint64_t deadline = firstTime + step * ordinal;
        const uint64_t notBefore=paceOnCpu?deadline:
            (boundedPacing?frameGenBoundedPresentTime(deadline,period,scheduleNow,s->sourcePeriod):0);
        if(count&&ordinal&&notBefore>nowNs()){
            const uint64_t sleepStart=nowNs();
            // Drain timing records at display-rate intervals while waiting.
            // Never call WSI from a second thread on the game's swapchain.
            while(nowNs()<notBefore){
                const uint64_t wake=std::min(notBefore,nowNs()+std::max<uint64_t>(1000000,period/2));
                const timespec at{time_t(wake/1000000000),long(wake%1000000000)};
                int result;
                do{result=clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&at,nullptr);}while(result==EINTR);
                if(result)break;
                if(driverTiming)collectPresentationTiming(*s);
            }
            s->paceNs+=nowNs()-sleepStart;
        }
        VkPresentTimeGOOGLE time{++s->presentId, deadline};
        VkPresentTimesInfoGOOGLE times{VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE};
        if (count && driverTiming) {
            times.swapchainCount = 1;
            times.pTimes = &time;
            times.pNext = present.pNext;
            present.pNext = &times;
        }
        const uint64_t presentStart = nowNs();
        if(synthetic&&detailedMotionDiagnostics())__android_log_print(ANDROID_LOG_DEBUG,"VirtualFrameGenPhase","api=Vulkan pair=%llu ordinal=%u count=%u phase=%.6f deadline=%llu temporalValid=%d",(unsigned long long)now,ordinal,count,frameGenPhase(ordinal,count),(unsigned long long)deadline,s->temporalValid);
        const VkResult result = cappedPresent(&present);
        s->presentNs += nowNs() - presentStart;
        if(count&&driverTiming&&s->device->pastTiming&&
           (!synthetic||interpolated)&&(result==VK_SUCCESS||result==VK_SUBOPTIMAL_KHR)){
            s->pendingTiming.emplace(time.presentID,Chain::TimingEntry{synthetic,deadline});
            while(s->pendingTiming.size()>256){
                ++s->timingUnreported;s->pendingTiming.erase(s->pendingTiming.begin());
            }
            collectPresentationTiming(*s);
        }
        return result;
    };
    VkPresentInfoKHR native = *info;
    native.pWaitSemaphores = &slot.ready;
    uint32_t generated = 0;
    for (uint32_t i = 0; i < count; ++i) {
        VkPresentInfoKHR extra{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        extra.swapchainCount = 1;
        extra.pSwapchains = &s->handle;
        extra.pImageIndices = &extras[i];
        extra.pWaitSemaphores = &signals[i + 1];
        const VkResult result = presentImage(i+1, extra,true);
        if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) generated += interpolated;
        else s->failed = true;
    }
    status=presentImage(count,native,false);
    const bool nativeSubmitted = status == VK_SUCCESS || status == VK_SUBOPTIMAL_KHR;
    if (!nativeSubmitted) s->failed = true;
    if(driverTiming)collectPresentationTiming(*s);
    recordVirtualFrameGenMetrics(generated, 0);
    if (multiplier > 1) {
        if (!s->lastReport) s->lastReport = now;
        s->nativeCount += nativeSubmitted;
        s->generatedCount += generated;
        if (now - s->lastReport >= 1000000000ULL) {
            const double seconds = double(now - s->lastReport) / 1e9;
            __android_log_print(ANDROID_LOG_INFO, "VirtualFrameGen",
                "api=Vulkan x%d algorithm=Balanced sourceFPS=%.1f generatedSubmitFPS=%.1f timedGeneratedFPS=%.1f timingAvailable=%d refreshHz=%.1f panelMaxHz=%.1f requestedExtra=%u acquiredExtra=%u images=%zu acquireMs=%.2f cpuPaceMs=%.2f presentCallMs=%.2f mode=%d pacing=%s timedNativeFPS=%.1f timingSamples=%u timingPending=%zu timingUnreported=%u maxActualGapMs=%.2f maxPresentLateMs=%.2f gpuBusySkips=%u overBudget=%d baselineFPS=%.1f quality=%s",
                multiplier, s->nativeCount / seconds, s->generatedCount / seconds,
                driverTiming && s->device->pastTiming ? s->timedGeneratedCount / seconds : -1.0,
                driverTiming && s->device->pastTiming ? 1 : 0,
                s->refreshPeriod ? 1e9 / s->refreshPeriod : 0.0, double(displayHz), requested, count, s->images.size(),
                s->acquireNs / (1e6 * std::max(1u, s->nativeCount)),
                s->paceNs / (1e6 * std::max(1u, s->nativeCount)),
                s->presentNs / (1e6 * std::max(1u, s->nativeCount)), int(s->presentMode),
                boundedPacing?"bounded-fifo":(paceOnCpu?"cpu":"driver"),
                driverTiming&&s->device->pastTiming?s->timedNativeCount/seconds:-1.0,
                s->timingSamples,s->pendingTiming.size(),s->timingUnreported,
                s->maxActualGap/1e6,s->maxPresentLate/1e6,s->gpuBusySkips,s->overBudget?1:0,s->baselinePeriod?1e9/s->baselinePeriod:0.0,s->lite?"lite":"full");
            s->lastReport = now;
            s->nativeCount=s->generatedCount=s->timedGeneratedCount=s->timedNativeCount=0;
            s->timingSamples=s->timingUnreported=0;
            s->maxActualGap=s->maxPresentLate=0;
            s->gpuBusySkips=0;
            s->acquireNs = s->paceNs = s->presentNs = 0;
        }
    }
    if (blurFrame && !s->announced && s->options.log) {
        s->announced = true;
        __android_log_print(ANDROID_LOG_INFO, "VirtualMotionBlur", "Vulkan active %ux%u",
                            s->extent.width, s->extent.height);
    }
    return status;
}
}
