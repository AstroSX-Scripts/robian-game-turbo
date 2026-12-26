#pragma once
// Internal types, state and helpers of the Vulkan effects (effects/vulkan*.cpp). Not part of the effects API: effects.h
// is. The Vulkan effects: upscaler, anti-aliasing, frame blending, motion blur and color correction. Frame generation
// is not implemented here: FrameGen receives Vulkan frames through its own redirected window (see FrameGen/).
#include "effects.h"
#include "shaders.h"
#include "upscale_spirv.h"
#include "color_spirv.h"
#include "fxaa_spirv.h"
#include "smaa_spirv.h"
#include "frame_blend_spirv.h"
#include "smaa_textures.h"
#include "../hook.h"
#include "../screen.h"
#include "../texture.h"
#include "../msaa.h"
#include "../scenecapture/vulkan.h"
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

namespace virtual_blur {
namespace vulkan_effects {
#define DEVICE_API(X)                                                                                                  \
    X(GetSwapchainImagesKHR)                                                                                           \
    X(DeviceWaitIdle) X(QueueSubmit) X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(AllocateMemory)    \
        X(FreeMemory) X(BindImageMemory) X(CreateImageView) X(DestroyImageView) X(CreateSampler) X(DestroySampler)     \
            X(CreateShaderModule) X(DestroyShaderModule) X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout)    \
                X(CreatePipelineLayout) X(DestroyPipelineLayout) X(CreateComputePipelines) X(DestroyPipeline)          \
                    X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
                        X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) X(ResetCommandBuffer)     \
                            X(BeginCommandBuffer) X(EndCommandBuffer) X(CreateFence) X(DestroyFence) X(WaitForFences)  \
                                X(ResetFences) X(CreateSemaphore) X(DestroySemaphore) X(CmdPipelineBarrier)            \
                                    X(CmdBlitImage) X(CmdCopyImage) X(CmdBindPipeline) X(CmdBindDescriptorSets)        \
                                        X(CmdPushConstants) X(CmdDispatch) X(CreateBuffer) X(DestroyBuffer)            \
                                            X(GetBufferMemoryRequirements) X(BindBufferMemory) X(MapMemory)            \
                                                X(UnmapMemory) X(CmdCopyBufferToImage)
struct Api {
#define DECLARE(name) PFN_vk##name name = nullptr;
    DEVICE_API(DECLARE)
#undef DECLARE
};
extern PFN_vkGetPhysicalDeviceFormatProperties formatProperties;
extern PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR surfaceCaps;
constexpr uint64_t kMostPixels = 16777216;
uint64_t nowNs();
struct Device {
    VkDevice handle;
    VkPhysicalDevice physical;
    Api api;
    VkPhysicalDeviceMemoryProperties memory{};
    std::vector<VkQueueFamilyProperties> families;
    unsigned createdFamilies = 0;
    bool protectedQueues = false, ready = false;
    // The queue family of a device created with exactly one, else UINT32_MAX.
    uint32_t onlyFamily = UINT32_MAX;
};
struct Image {
    VkImage handle = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    // For a copy of a BGRA image, whose red and blue are swapped in |view|: with them in order.
    VkImageView ordered = VK_NULL_HANDLE;
    void release(const Device& device) {
        auto& a = device.api;
        auto d = device.handle;
        for (VkImageView v : {view, ordered})
            if (v) a.DestroyImageView(d, v, nullptr);
        if (handle) a.DestroyImage(d, handle, nullptr);
        if (memory) a.FreeMemory(d, memory, nullptr);
        *this = {};
    }
};
struct Slot {
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore ready = VK_NULL_HANDLE;
};
// What the effects of a swapchain have in common: they run on the queue that
// presents it, between the app's present and the driver's.
struct Effect {
    std::shared_ptr<Device> device;
    VkSwapchainKHR handle = VK_NULL_HANDLE;
    VkExtent2D extent{};
    VkFormat format = VK_FORMAT_UNDEFINED;
    // The queue families of a concurrent swapchain; empty for an exclusive
    // one, which the presenting family owns when it is presented.
    std::vector<uint32_t> sharing;
    uint32_t family = UINT32_MAX;
    VkQueue queue = VK_NULL_HANDLE;
    // The swapchain's images, and per image what a pass over it takes.
    std::vector<VkImage> images;
    std::vector<Slot> slots;
    VkCommandPool commands = VK_NULL_HANDLE;
    // initialized: a pass was submitted since its images were made, so they have their layouts.
    bool prepared = false, initialized = false, submitted = false, failed = false;
    std::mutex mutex;
    bool attach();
    void detach();
    bool idle();
};
struct UpscaleChain;
struct AntiAliasChain;
struct BlendChain;
struct BlurChain;
struct ColorChain;
struct Swapchain {
    std::shared_ptr<Device> device;
    VkExtent2D extent{};
    VkFormat format = VK_FORMAT_UNDEFINED;
    std::vector<uint32_t> sharing;
    // Its images can be copied out and written back (effectsSupported).
    bool effects = false;
    // Each made the first time it is on.
    std::shared_ptr<UpscaleChain> upscale;
    std::shared_ptr<AntiAliasChain> antiAlias;
    std::shared_ptr<BlendChain> blend;
    std::shared_ptr<BlurChain> blur;
    std::shared_ptr<ColorChain> color;
};
struct Queue {
    std::shared_ptr<Device> device;
    uint32_t family;
    // VulkanMarks: fences taking turns, |marked| of them so far.
    VkFence marks[3] = {};
    uint64_t marked = 0;
};
extern std::mutex registry;
extern std::map<VkQueue, Queue> queues;
extern std::map<VkSwapchainKHR, Swapchain> swapchains;
void barrier(const Api& api, VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
             VkAccessFlags destination);
// How a presented image gets into the effects' RGBA8 images and back. The
// 8-bit formats are copied bit for bit, so shaders see the values the display
// gets, those of an sRGB swapchain included, with red and blue swapped for BGRA.
// Others (RGB565, 10 bits, half float) are converted by blits, through 8 bits.
enum class Transfer { None, Copy, Blit };
Transfer transferOf(VkFormat format);
bool swapsChannels(VkFormat format);
void copyOut(const Effect& e, VkCommandBuffer cmd, VkImage image, VkImage target);
void copyIn(const Effect& e, VkCommandBuffer cmd, VkImage result, VkImage image);
void keepImage(const Effect& e, VkCommandBuffer cmd, VkImage image);
void initializeLayouts(const Api& a, VkCommandBuffer cmd, std::initializer_list<VkImage> images);
// FXAA and SMAA over one image: input (an RGBA8 view, sampled) -> output
// (RGBA8, storage), both |extent|. Each mode is made the first time it is used.
struct AntiAliasUnit {
    VkExtent2D extent{};
    // edgeInput: with red and blue in order, for SMAA's luma.
    VkImageView input = VK_NULL_HANDLE, edgeInput = VK_NULL_HANDLE;
    void setInput(const Image& image, VkExtent2D size) {
        extent = size;
        input = image.view;
        edgeInput = image.ordered ? image.ordered : image.view;
    }
    Image output;
    VkSampler linear = VK_NULL_HANDLE, point = VK_NULL_HANDLE;
    bool outputInitialized = false;
    VkDescriptorSetLayout fxaaDescriptors = VK_NULL_HANDLE;
    VkPipelineLayout fxaaLayout = VK_NULL_HANDLE;
    VkPipeline fxaaPipeline = VK_NULL_HANDLE;
    VkDescriptorPool fxaaPool = VK_NULL_HANDLE;
    VkDescriptorSet fxaaSet = VK_NULL_HANDLE;
    bool fxaaReady = false, fxaaFailed = false;
    // SMAA: edges, then blending weights, then the blend into output. The
    // lookup textures are uploaded from staging by the first pass recorded.
    Image edges, blend, area, search;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
    VkDescriptorSetLayout smaaDescriptors = VK_NULL_HANDLE;
    VkPipelineLayout smaaLayout = VK_NULL_HANDLE;
    VkPipeline smaaPipelines[3]{};
    VkDescriptorPool smaaPool = VK_NULL_HANDLE;
    VkDescriptorSet smaaSets[3]{};
    bool smaaReady = false, smaaFailed = false, smaaInitialized = false;
    // The mode last logged as active.
    int announced = AntiAliasOff;
    void release(const Device& device) {
        auto& a = device.api;
        auto d = device.handle;
        for (VkPipeline* p : {&fxaaPipeline, &smaaPipelines[0], &smaaPipelines[1], &smaaPipelines[2]})
            if (*p) {
                a.DestroyPipeline(d, *p, nullptr);
                *p = VK_NULL_HANDLE;
            }
        for (VkDescriptorPool* p : {&fxaaPool, &smaaPool})
            if (*p) {
                a.DestroyDescriptorPool(d, *p, nullptr);
                *p = VK_NULL_HANDLE;
            }
        for (VkPipelineLayout* l : {&fxaaLayout, &smaaLayout})
            if (*l) {
                a.DestroyPipelineLayout(d, *l, nullptr);
                *l = VK_NULL_HANDLE;
            }
        for (VkDescriptorSetLayout* l : {&fxaaDescriptors, &smaaDescriptors})
            if (*l) {
                a.DestroyDescriptorSetLayout(d, *l, nullptr);
                *l = VK_NULL_HANDLE;
            }
        for (VkSampler* sampler : {&linear, &point})
            if (*sampler) {
                a.DestroySampler(d, *sampler, nullptr);
                *sampler = VK_NULL_HANDLE;
            }
        if (staging) {
            a.DestroyBuffer(d, staging, nullptr);
            staging = VK_NULL_HANDLE;
        }
        if (stagingMemory) {
            a.FreeMemory(d, stagingMemory, nullptr);
            stagingMemory = VK_NULL_HANDLE;
        }
        for (Image* i : {&output, &edges, &blend, &area, &search}) i->release(device);
        fxaaSet = VK_NULL_HANDLE;
        for (auto& set : smaaSets) set = VK_NULL_HANDLE;
        fxaaReady = smaaReady = outputInitialized = smaaInitialized = false;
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
    Image source, result;
    // Anti-aliasing of the corner before it is upscaled: source -> its
    // output, copied back into source.
    AntiAliasUnit antiAlias;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptors = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipelines[2]{};
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    int announced = -1;
    ~UpscaleChain() { release(); }
    void release() {
        if (!device) return;
        detach();
        auto& a = device->api;
        auto d = device->handle;
        for (auto& p : pipelines)
            if (p) {
                a.DestroyPipeline(d, p, nullptr);
                p = VK_NULL_HANDLE;
            }
        antiAlias.release(*device);
        if (pool) a.DestroyDescriptorPool(d, pool, nullptr);
        if (layout) a.DestroyPipelineLayout(d, layout, nullptr);
        if (descriptors) a.DestroyDescriptorSetLayout(d, descriptors, nullptr);
        if (sampler) a.DestroySampler(d, sampler, nullptr);
        for (Image* i : {&source, &result}) i->release(*device);
        pool = VK_NULL_HANDLE;
        layout = VK_NULL_HANDLE;
        descriptors = VK_NULL_HANDLE;
        sampler = VK_NULL_HANDLE;
    }
};
std::shared_ptr<UpscaleChain> findUpscale(VkSwapchainKHR chain);
bool allocateDeviceImage(const Device& device, Image& image, VkExtent2D extent, VkFormat format,
                         VkImageUsageFlags usage, VkFormat viewFormat, VkFormat orderedFormat = VK_FORMAT_UNDEFINED,
                         uint64_t* budget = nullptr);
bool allocateWorkImage(const Device& device, Image& image, VkExtent2D extent, VkImageUsageFlags usage,
                       VkFormat orderedFormat = VK_FORMAT_UNDEFINED, uint64_t* budget = nullptr);
VkFormat orderedFormat(VkFormat swapchain);
bool createSampler(const Device& device, VkFilter filter, VkSampler& out);
bool computePipeline(const Device& device, VkPipelineLayout layout, const uint32_t* code, size_t bytes,
                     VkPipeline& out);
void dispatchFxaa(const Api& a, VkCommandBuffer cmd, VkPipelineLayout layout, uint32_t width, uint32_t height);
const char* antiAliasName(int mode);
bool descriptorLayout(const Device& device, unsigned count, unsigned storage, uint32_t constants, uint32_t sets,
                      VkDescriptorSetLayout& descriptors, VkPipelineLayout& layout, VkDescriptorPool& pool);
void writeSet(const Device& device, VkDescriptorSet set, unsigned count, unsigned storage, const VkImageView* images,
              const VkSampler* samplers);
bool allocateSets(const Device& device, VkDescriptorPool pool, VkDescriptorSetLayout layout, uint32_t count,
                  VkDescriptorSet* out);
bool upscaleSupported(const std::shared_ptr<Device>& d, const VkSwapchainCreateInfoKHR& info, VkExtent2D to);
bool prepareUpscale(UpscaleChain& u);
// The |member| effect of the swapchain |handle| presented on |queue|, made on
// first use (prepareEffect does the rest); null when the swapchain takes no
// effects or another queue family presents it now.
template <class T>
std::shared_ptr<T> findEffect(VkQueue queue, VkSwapchainKHR handle, std::shared_ptr<T> Swapchain::*member) {
    std::lock_guard<std::mutex> lock(registry);
    auto found = swapchains.find(handle);
    auto presenting = queues.find(queue);
    if (found == swapchains.end() || !found->second.effects || presenting == queues.end() ||
        presenting->second.device != found->second.device)
        return nullptr;
    const Swapchain& chain = found->second;
    auto& effect = found->second.*member;
    if (!effect) {
        effect = std::make_shared<T>();
        effect->device = chain.device;
        effect->handle = handle;
        effect->extent = chain.extent;
        effect->format = chain.format;
        effect->sharing = chain.sharing;
        effect->family = presenting->second.family;
    }
    return effect->family == presenting->second.family ? effect : nullptr;
}
// Makes |e|'s resources on first use; false when it cannot run.
template <class T>
bool prepareEffect(T& e, const char* tag, const char* name) {
    if (e.failed || e.prepared) return !e.failed;
    e.prepared = (!e.slots.empty() || e.attach()) && e.prepare();
    if (!e.prepared) {
        e.failed = true;
        e.release();
        __android_log_print(ANDROID_LOG_WARN, tag, "Vulkan %s unavailable for swapchain %ux%u format=%d", name,
                            e.extent.width, e.extent.height, int(e.format));
    }
    return e.prepared;
}
// Has |record|(command buffer, presented image) record a pass of |e| and
// submits it in place of the present's own wait: the wait semaphores of |info|
// are consumed exactly once, here, and |ready| is signaled when the pass is
// done. |ready| stays null when the frame is to be presented as it is.
template <class Record>
VkResult submitEffect(Effect& e, VkQueue queue, const VkPresentInfoKHR& info, VkSemaphore& ready, const char* tag,
                      Record record) {
    const uint32_t index = info.pImageIndices[0];
    if (e.failed || index >= e.slots.size()) return VK_SUCCESS;
    auto& a = e.device->api;
    const VkDevice device = e.device->handle;
    Slot& slot = e.slots[index];
    // The image was presented before, so its last pass has long finished.
    const VkResult waited = a.WaitForFences(device, 1, &slot.fence, VK_TRUE, 1000000000ULL);
    if (waited == VK_ERROR_DEVICE_LOST) return waited;
    if (waited != VK_SUCCESS) return VK_SUCCESS;
    // Passes share images, and only one queue runs them in order.
    if (e.queue != queue) {
        if (e.queue && !e.idle()) return VK_SUCCESS;
        e.queue = queue;
    }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    bool recorded =
        a.ResetCommandBuffer(slot.command, 0) == VK_SUCCESS && a.BeginCommandBuffer(slot.command, &begin) == VK_SUCCESS;
    if (recorded) {
        record(slot.command, e.images[index]);
        recorded = a.EndCommandBuffer(slot.command) == VK_SUCCESS;
    }
    if (!recorded || a.ResetFences(device, 1, &slot.fence) != VK_SUCCESS) {
        e.failed = true;
        __android_log_print(ANDROID_LOG_WARN, tag, "Vulkan pass could not be recorded");
        return VK_SUCCESS;
    }
    std::vector<VkPipelineStageFlags> stages(info.waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = info.waitSemaphoreCount;
    submit.pWaitSemaphores = info.pWaitSemaphores;
    submit.pWaitDstStageMask = stages.data();
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &slot.command;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &slot.ready;
    const VkResult status = a.QueueSubmit(queue, 1, &submit, slot.fence);
    if (status != VK_SUCCESS) {
        e.failed = true;
        __android_log_print(ANDROID_LOG_WARN, tag, "Vulkan pass could not be submitted VkResult=%d", int(status));
        return status;
    }
    e.initialized = e.submitted = true;
    ready = slot.ready;
    return VK_SUCCESS;
}
VkResult upscaleFrame(UpscaleChain& u, VkQueue queue, const VkPresentInfoKHR& info, int mode, VkSemaphore& ready);
// Anti-aliasing of a swapchain that is not upscaled.
struct AntiAliasChain : Effect {
    // The presented image; the unit's output is copied back over it.
    Image source;
    AntiAliasUnit unit;
    ~AntiAliasChain() { release(); }
    void release() {
        if (device) {
            detach();
            unit.release(*device);
            source.release(*device);
        }
    }
    bool prepare() {
        if (!allocateWorkImage(*device, source, extent, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                               orderedFormat(format)))
            return false;
        unit.setInput(source, extent);
        return true;
    }
};
VkResult antiAliasFrame(VkQueue queue, const VkPresentInfoKHR& info, int mode, VkSemaphore& ready);
// Frame blending of a swapchain: the presented image is blended into the
// history (half float) and, unless it starts the history over, replaced by it.
struct BlendChain : Effect {
    Image source, history, output;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptors = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    uint64_t last = 0;
    unsigned version = 0;
    bool valid = false, announced = false;
    ~BlendChain() { release(); }
    void release() {
        if (!device) return;
        detach();
        auto& a = device->api;
        auto d = device->handle;
        if (pipeline) a.DestroyPipeline(d, pipeline, nullptr);
        if (pool) a.DestroyDescriptorPool(d, pool, nullptr);
        if (layout) a.DestroyPipelineLayout(d, layout, nullptr);
        if (descriptors) a.DestroyDescriptorSetLayout(d, descriptors, nullptr);
        if (sampler) a.DestroySampler(d, sampler, nullptr);
        pipeline = VK_NULL_HANDLE;
        pool = VK_NULL_HANDLE;
        layout = VK_NULL_HANDLE;
        descriptors = VK_NULL_HANDLE;
        sampler = VK_NULL_HANDLE;
        set = VK_NULL_HANDLE;
        for (Image* i : {&source, &history, &output}) i->release(*device);
        valid = false;
    }
    bool prepare() {
        // Half-float storage images are required of every Vulkan device.
        if (!allocateWorkImage(*device, source, extent, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
            !allocateDeviceImage(*device, history, extent, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT,
                                 VK_FORMAT_R16G16B16A16_SFLOAT) ||
            !allocateWorkImage(*device, output, extent, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
            !createSampler(*device, VK_FILTER_NEAREST, sampler) ||
            !descriptorLayout(*device, 3, 0b110, 16, 1, descriptors, layout, pool) ||
            !allocateSets(*device, pool, descriptors, 1, &set) ||
            !computePipeline(*device, layout, frameBlendShader, sizeof(frameBlendShader), pipeline))
            return false;
        const VkImageView views[3] = {source.view, history.view, output.view};
        const VkSampler samplers[3] = {sampler, VK_NULL_HANDLE, VK_NULL_HANDLE};
        writeSet(*device, set, 3, 0b110, views, samplers);
        return true;
    }
};
VkResult blendFrame(VkQueue queue, const VkPresentInfoKHR& info, VkSemaphore& ready);
// Color correction in place, of an RGBA8 storage image the size of the effect.
struct ColorUnit {
    // The shader's push constants, laid out the same.
    struct Constants {
        float correction[4], tone[4], bands[20], extent[2], swapped;
    };
    static_assert(sizeof(Constants) == 124, "color push constants");
    VkDescriptorSetLayout descriptors = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    bool announced = false;
    void release(const Device& device) {
        auto& a = device.api;
        auto d = device.handle;
        if (pipeline) a.DestroyPipeline(d, pipeline, nullptr);
        if (pool) a.DestroyDescriptorPool(d, pool, nullptr);
        if (layout) a.DestroyPipelineLayout(d, layout, nullptr);
        if (descriptors) a.DestroyDescriptorSetLayout(d, descriptors, nullptr);
        *this = {};
    }
    bool prepare(const Device& device, const Image& target) {
        if (!descriptorLayout(device, 1, 0b1, sizeof(Constants), 1, descriptors, layout, pool) ||
            !allocateSets(device, pool, descriptors, 1, &set) ||
            !computePipeline(device, layout, colorShader, sizeof(colorShader), pipeline))
            return false;
        writeSet(device, set, 1, 0b1, &target.view, nullptr);
        return true;
    }
    // Leaves |target| readable by transfers.
    void record(const Effect& e, VkCommandBuffer cmd, const Image& target, const Settings& options) {
        auto& a = e.device->api;
        Constants constants{};
        std::copy(options.color.correction, options.color.correction + 4, constants.correction);
        std::copy(options.color.tone, options.color.tone + 4, constants.tone);
        std::copy(options.color.bands, options.color.bands + 20, constants.bands);
        constants.extent[0] = float(e.extent.width);
        constants.extent[1] = float(e.extent.height);
        constants.swapped = swapsChannels(e.format) ? 1.f : 0.f;
        barrier(a, cmd, target.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        a.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        a.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
        a.CmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), &constants);
        a.CmdDispatch(cmd, (e.extent.width + 7) / 8, (e.extent.height + 7) / 8, 1);
        barrier(a, cmd, target.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_READ_BIT);
        if (!announced) {
            announced = true;
            __android_log_print(ANDROID_LOG_INFO, "VirtualRender", "Vulkan color correction active %ux%u",
                                e.extent.width, e.extent.height);
        }
    }
};
// Color correction of a swapchain without motion blur, which else includes it.
struct ColorChain : Effect {
    Image frame;
    ColorUnit unit;
    ~ColorChain() { release(); }
    void release() {
        if (device) {
            detach();
            unit.release(*device);
            frame.release(*device);
        }
    }
    bool prepare() {
        return allocateWorkImage(
                   *device, frame, extent,
                   VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) &&
               unit.prepare(*device, frame);
    }
};
VkResult colorFrame(VkQueue queue, const VkPresentInfoKHR& info, VkSemaphore& ready);
// Motion blur of a swapchain, and color correction of what it makes.
struct BlurChain : Effect {
    // Those its images were made for (scale and memory), else the current ones.
    Settings options;
    VkExtent2D historyExtent{};
    // The last two frames, at the history's scale; raw is the full-size frame when that is smaller.
    Image frames[2], raw, flow, guide, output;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptors = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipelines[3]{};
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet sets[4]{};
    ColorUnit color;
    uint32_t write = 0;
    unsigned generation = 0;
    uint64_t last = 0;
    bool history = false, announced = false;
    ~BlurChain() { release(); }
    void release() {
        if (device) {
            detach();
            releaseResources();
        }
    }
    void releaseResources() {
        auto& a = device->api;
        auto d = device->handle;
        color.release(*device);
        for (auto& p : pipelines)
            if (p) {
                a.DestroyPipeline(d, p, nullptr);
                p = VK_NULL_HANDLE;
            }
        if (pool) a.DestroyDescriptorPool(d, pool, nullptr);
        if (layout) a.DestroyPipelineLayout(d, layout, nullptr);
        if (descriptors) a.DestroyDescriptorSetLayout(d, descriptors, nullptr);
        if (sampler) a.DestroySampler(d, sampler, nullptr);
        pool = VK_NULL_HANDLE;
        layout = VK_NULL_HANDLE;
        descriptors = VK_NULL_HANDLE;
        sampler = VK_NULL_HANDLE;
        for (Image* i : {&frames[0], &frames[1], &raw, &flow, &guide, &output}) i->release(*device);
        prepared = initialized = history = false;
    }
    bool prepare() {
        const uint32_t scale = uint32_t(options.scale);
        uint64_t budget = uint64_t(options.memoryMb) * 1024 * 1024;
        historyExtent = {(extent.width + scale - 1) / scale, (extent.height + scale - 1) / scale};
        const auto copied =
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        const auto computed = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
        const auto make = [&](Image& image, VkExtent2D size, VkImageUsageFlags usage) {
            return allocateWorkImage(*device, image, size, usage, VK_FORMAT_UNDEFINED, &budget);
        };
        if (!make(frames[0], historyExtent, copied) || !make(frames[1], historyExtent, copied) ||
            (scale > 1 && !make(raw, extent, copied)) ||
            !make(flow, {(historyExtent.width + 15) / 16, (historyExtent.height + 15) / 16}, computed) ||
            !make(guide, {1, 1}, computed) ||
            !make(output, extent,
                  VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
            !createSampler(*device, VK_FILTER_LINEAR, sampler) ||
            !descriptorLayout(*device, 8, 0b1010100, 24, 4, descriptors, layout, pool) ||
            !allocateSets(*device, pool, descriptors, 4, sets) ||
            !computePipeline(*device, layout, guideShader, sizeof(guideShader), pipelines[0]) ||
            !computePipeline(*device, layout, motionShader, sizeof(motionShader), pipelines[1]) ||
            !computePipeline(*device, layout, resolveShader, sizeof(resolveShader), pipelines[2]) ||
            !color.prepare(*device, output))
            return false;
        VkSampler samplers[8];
        std::fill(samplers, samplers + 8, sampler);
        for (unsigned n = 0; n < 4; ++n) {
            // Resolve (n>=2) uses full-detail raw input; estimation uses the smaller history.
            const unsigned current = n % 2;
            const VkImageView views[8] = {frames[1 - current].view,
                                          n >= 2 && raw.handle ? raw.view : frames[current].view,
                                          flow.view,
                                          flow.view,
                                          output.view,
                                          guide.view,
                                          guide.view,
                                          frames[current].view};
            writeSet(*device, sets[n], 8, 0b1010100, views, samplers);
        }
        return true;
    }
};
VkResult blurFrame(VkQueue queue, const VkPresentInfoKHR& info, bool correct, VkSemaphore& ready);
}  // namespace vulkan_effects
using namespace vulkan_effects;
}  // namespace virtual_blur
