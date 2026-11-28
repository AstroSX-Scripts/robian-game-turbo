#pragma once
#include <vulkan/vulkan.h>
#include "target.h"
#include "presentation/common.h"
#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>
namespace rtx::lsfg { struct Runtime; }
namespace rtx::nullfg { struct Vulkan; }
namespace rtx::overlay { struct Vulkan; }
namespace rtx::blur { struct Vulkan; }

#define FG_FUNCTIONS(X) \
 X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindImageMemory) \
 X(CreateImageView) X(DestroyImageView) X(CreateSampler) X(DestroySampler) \
 X(CreateShaderModule) X(DestroyShaderModule) X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) \
 X(CreatePipelineLayout) X(DestroyPipelineLayout) X(CreateComputePipelines) X(DestroyPipeline) \
 X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
 X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) X(ResetCommandPool) \
 X(BeginCommandBuffer) X(EndCommandBuffer) X(CmdPipelineBarrier) X(CmdCopyImage) X(CmdBlitImage) \
 X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdDispatch) \
 X(CreateSemaphore) X(DestroySemaphore) X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) \
 X(QueueSubmit) X(DeviceWaitIdle) 

#define FG_LSFG_FUNCTIONS(X) \
 X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) X(MapMemory) X(UnmapMemory) \
 X(FreeDescriptorSets) X(CmdClearColorImage)

#define FG_QUERY_FUNCTIONS(X) \
 X(CreateQueryPool) X(DestroyQueryPool) X(CmdResetQueryPool) X(CmdWriteTimestamp) X(GetQueryPoolResults)

namespace rtx::fg {
struct Api {
#define FG_DECLARE(name) PFN_vk##name name = nullptr;
    FG_FUNCTIONS(FG_DECLARE)
    FG_LSFG_FUNCTIONS(FG_DECLARE)
    FG_QUERY_FUNCTIONS(FG_DECLARE)
#undef FG_DECLARE
    PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage = nullptr;
    PFN_vkGetSwapchainImagesKHR GetSwapchainImagesKHR = nullptr;
    bool load(VkDevice device, PFN_vkGetDeviceProcAddr resolver, bool swapchain = true);
};
struct Device {
    VkDevice handle = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    uint32_t family = 0;
    uint32_t timestampBits = 0;
    Api api;
    VkPhysicalDeviceMemoryProperties memory{};
    VkPhysicalDeviceProperties properties{};
    bool lsfgCapable = false, lsfgNullDescriptor = false;
    bool presentTimingOwned = false;
    PFN_vkGetPastPresentationTimingGOOGLE PastPresentationTiming = nullptr;
    PFN_vkGetRefreshCycleDurationGOOGLE RefreshCycleDuration = nullptr;
    struct Retired { VkSurfaceKHR surface; uint64_t epoch; VkSemaphore semaphore; };
    std::mutex retirementMutex;
    uint64_t retirementEpoch = 0;
    std::vector<Retired> retired;
};
struct Image {
    VkImage handle = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t mipLevels = 1;
};
inline constexpr uint32_t maxGeneratedFrames = 15;
inline constexpr uint32_t maxTimestampQueries = 3 + 2 * maxGeneratedFrames;
struct Acquisition {
    VkSemaphore semaphore = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool pending = false;
};
struct TimeSamples {
    uint64_t ns = 0, count = 0;
    void add(uint64_t duration) { ns += duration; ++count; }
    double milliseconds() const { return count ? double(ns) / double(count) / 1e6 : 0; }
};
struct Performance {
    TimeSamples capture, motion, interpolation, output;
    TimeSamples fence, acquire, record, submit, present;
};
enum class AdaptivePhase { Probe, Active, Cooldown };
struct Adaptive {
    AdaptivePhase phase = AdaptivePhase::Probe;
    uint64_t since = 0, activeSince = 0, lastProbe = 0;
    uint64_t baselineInterval = 0, baselinePresent = 0;
    uint64_t nativeStart = 0, generatedStart = 0;
    bool earlyChecked = false;
    unsigned acceleratedIntervals = 0;
    TimeSamples probePresent, work;
};
struct State {
    std::shared_ptr<Device> device;
    std::mutex mutex;
    std::recursive_mutex acquireMutex;
    VkSwapchainKHR handle = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkExtent2D extent{};
    VkExtent2D workExtent{};
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_MAX_ENUM_KHR;
    uint32_t minImages = 0;
    uint32_t multiplier = 2;
    uint32_t lastBatch = 0;
    uint64_t lastBatchLog = 0;
    bool generationAllowed = true, overlayAllowed = false;
    bool blurAllowed = false;
    bool linearSampling = false;
    bool outputLinearBlit = false;
    bool recordFallback = false;
    bool disabled = false, initialized = false, history = false, bypassLogged = false;
    unsigned writeIndex = 0;
    uint64_t lastCall = 0, nativePresents = 0, generatedPresents = 0, skipped = 0;
    uint64_t gpuBusySkips = 0, noImageSkips = 0, acquireSkips = 0, cadenceSkips = 0;
    uint64_t historyResets = 0;
    uint64_t reportTime = 0, reportNative = 0, reportGenerated = 0;
    VkQueue queue = VK_NULL_HANDLE;
    std::vector<VkImage> images;
    std::vector<bool> acquired;
    std::vector<VkSemaphore> ready;
    std::vector<uint64_t> readyEpoch;
    uint64_t drainEpoch = 0;
    VkDeviceSize imageMemoryBytes = 0;
    Performance performance;
    Adaptive adaptive;
    Target target;
    display::Tracker display;
    std::shared_ptr<lsfg::Runtime> lsfg;
    std::shared_ptr<nullfg::Vulkan> nullfg;
    std::shared_ptr<overlay::Vulkan> overlay;
    std::shared_ptr<blur::Vulkan> blur;
    VkQueryPool queries = VK_NULL_HANDLE;
    uint32_t recordedQueries = 0;
    bool queryPending = false;
    std::array<Image, 2> frames;
    Image motion, generated;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptorLayout = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    std::array<VkPipeline, 2> pipelines{};
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    std::array<Acquisition, maxGeneratedFrames> acquisitions;
};
bool allocateImage(State &state, Image &image, const char *purpose, VkExtent2D extent, VkFormat format, VkImageUsageFlags usage, uint32_t levels = 1);
bool initialize(State &state);
void release(State &state);
void drainRetired(Device &device, VkSurfaceKHR surface, uint64_t epoch, bool shutdown = false);
VkResult record(State &state, uint32_t source, const std::vector<uint32_t> &extras);
uint64_t nowNs();
void reportPresents(State &state, bool force = false);
void initializeQueries(State &state);
void collectQueries(State &state);
bool adaptiveEnabled();
bool chooseGeneration(State &state, uint64_t now, uint64_t sourceInterval);
void observeNativePresent(State &state, uint64_t duration);
void observeGenerationCost(State &state, uint64_t duration);
const char *adaptivePhaseName(AdaptivePhase phase);
uint64_t historyGapNs();
}
