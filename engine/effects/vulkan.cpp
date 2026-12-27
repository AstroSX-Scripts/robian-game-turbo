// The Vulkan effects: device and queue tracking, the effect swapchains, the hooks and the present path.
#include "vulkan_internal.h"

namespace virtual_blur {
namespace vulkan_effects {
static PFN_vkCreateDevice originalCreateDevice = nullptr;
static PFN_vkDestroyDevice originalDestroyDevice = nullptr;
static PFN_vkGetDeviceQueue originalGetQueue = nullptr;
static PFN_vkGetDeviceQueue2 originalGetQueue2 = nullptr;
static PFN_vkDestroySwapchainKHR originalDestroySwapchain = nullptr;
static PFN_vkGetDeviceProcAddr deviceProc = nullptr;
static PFN_vkGetPhysicalDeviceMemoryProperties memoryProperties = nullptr;
static PFN_vkGetPhysicalDeviceQueueFamilyProperties familyProperties = nullptr;
PFN_vkGetPhysicalDeviceFormatProperties formatProperties = nullptr;
PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR surfaceCaps = nullptr;
static std::once_flag installOnce;
static std::atomic_bool installed{false};
uint64_t nowNs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return uint64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}
std::mutex registry;
static std::map<VkDevice, std::shared_ptr<Device>> devices;
std::map<VkQueue, Queue> queues;
std::map<VkSwapchainKHR, Swapchain> swapchains;
static std::shared_ptr<Device> findDevice(VkDevice device) {
    std::lock_guard<std::mutex> lock(registry);
    auto i = devices.find(device);
    return i == devices.end() ? nullptr : i->second;
}
static VkResult createdDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo* info,
                              const VkAllocationCallbacks* allocator, VkDevice* out) {
    VkResult result = robian::scene_capture::createDevice(&virtual_texture::createDevice, originalCreateDevice,
                                                          physical, info, allocator, out);
    if (result != VK_SUCCESS || !out) return result;
    virtual_msaa::deviceCreated(physical, *out);
    auto d = std::make_shared<Device>();
    d->handle = *out;
    d->physical = physical;
    bool okay = true;
#define LOAD(name)                                                              \
    d->api.name = reinterpret_cast<PFN_vk##name>(deviceProc(*out, "vk" #name)); \
    okay = okay && d->api.name;
    DEVICE_API(LOAD)
#undef LOAD
    if (info && info->queueCreateInfoCount == 1 && info->pQueueCreateInfos)
        d->onlyFamily = info->pQueueCreateInfos[0].queueFamilyIndex;
    if (info) {
        d->createdFamilies = info->queueCreateInfoCount;
        for (uint32_t i = 0; i < info->queueCreateInfoCount; ++i)
            d->protectedQueues =
                d->protectedQueues || bool(info->pQueueCreateInfos[i].flags & VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT);
    }
    if (memoryProperties)
        memoryProperties(physical, &d->memory);
    else
        okay = false;
    uint32_t count = 0;
    if (familyProperties) {
        familyProperties(physical, &count, nullptr);
        d->families.resize(count);
        familyProperties(physical, &count, d->families.data());
    } else
        okay = false;
    d->ready = okay;
    std::lock_guard<std::mutex> lock(registry);
    devices[*out] = d;
    return result;
}
static void gotQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue* queue) {
    originalGetQueue(device, family, index, queue);
    auto d = findDevice(device);
    if (!d || !queue || !*queue) return;
    std::lock_guard<std::mutex> lock(registry);
    if (!queues.count(*queue)) queues[*queue] = {d, family};
}
static void gotQueue2(VkDevice device, const VkDeviceQueueInfo2* info, VkQueue* queue) {
    originalGetQueue2(device, info, queue);
    auto d = findDevice(device);
    if (!d || !queue || !*queue || !info || info->flags) return;
    std::lock_guard<std::mutex> lock(registry);
    if (!queues.count(*queue)) queues[*queue] = {d, info->queueFamilyIndex};
}
static void destroyedChain(VkDevice device, VkSwapchainKHR handle, const VkAllocationCallbacks* allocator) {
    Swapchain retired;
    {
        std::lock_guard<std::mutex> lock(registry);
        auto i = swapchains.find(handle);
        if (i != swapchains.end()) {
            retired = std::move(i->second);
            swapchains.erase(i);
        }
    }
    robian::scene_capture::destroySwapchain(handle);
    retired = {};
    originalDestroySwapchain(device, handle, allocator);
}
static void destroyedDevice(VkDevice device, const VkAllocationCallbacks* allocator) {
    std::vector<Swapchain> retired;
    {
        std::lock_guard<std::mutex> lock(registry);
        for (auto i = swapchains.begin(); i != swapchains.end();)
            if (i->second.device->handle == device) {
                retired.push_back(std::move(i->second));
                i = swapchains.erase(i);
            } else
                ++i;
        for (auto i = queues.begin(); i != queues.end();)
            if (i->second.device->handle == device) {
                for (VkFence mark : i->second.marks)
                    if (mark) i->second.device->api.DestroyFence(device, mark, nullptr);
                i = queues.erase(i);
            } else
                ++i;
        devices.erase(device);
    }
    retired.clear();
    robian::scene_capture::destroyDevice(device);
    virtual_texture::deviceDestroyed(device);
    virtual_msaa::deviceDestroyed(device);
    originalDestroyDevice(device, allocator);
}
// Whether effects can run over the images of a swapchain like |info| on |d|.
static bool effectsSupported(const Device& d, const VkSwapchainCreateInfoKHR& info) {
    const Transfer kind = transferOf(info.imageFormat);
    // The effects work on gamma-encoded values: no linear or HDR color spaces.
    if (!d.ready || kind == Transfer::None || !surfaceCaps || !formatProperties || info.imageArrayLayers != 1 ||
        (info.imageColorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
         info.imageColorSpace != VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT) ||
        (info.flags & VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR) || !info.imageExtent.width || !info.imageExtent.height ||
        uint64_t(info.imageExtent.width) * info.imageExtent.height > kMostPixels)
        return false;
    // Shared presentable images are not in the present layout the passes expect.
    if (info.presentMode == VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR ||
        info.presentMode == VK_PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR)
        return false;
    VkSurfaceCapabilitiesKHR caps{};
    VkFormatProperties source{}, work{};
    formatProperties(d.physical, info.imageFormat, &source);
    formatProperties(d.physical, VK_FORMAT_R8G8B8A8_UNORM, &work);
    const auto transfers = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const auto blits = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
    const auto features = blits | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT |
                          VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    return surfaceCaps(d.physical, info.surface, &caps) == VK_SUCCESS &&
           (caps.supportedUsageFlags & transfers) == transfers &&
           (kind == Transfer::Copy || (source.optimalTilingFeatures & blits) == blits) &&
           (work.optimalTilingFeatures & features) == features;
}
static VkResult createEffectSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info,
                                      const VkAllocationCallbacks* allocator, VkSwapchainKHR* out,
                                      PFN_vkCreateSwapchainKHR original) {
    const auto d = findDevice(device);
    if (!d || !info || !out) return original(device, info, allocator, out);
    VkSwapchainCreateInfoKHR copy = *info;
    bool effects = effectsSupported(*d, *info);
    // The switches are live, so transfer usage is fixed at creation.
    if (effects) copy.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkResult result = original(device, &copy, allocator, out);
    if (result != VK_SUCCESS && copy.imageUsage != info->imageUsage) {
        effects = false;
        result = original(device, info, allocator, out);
    }
    if (result != VK_SUCCESS) return result;
    if (!effects)
        __android_log_print(ANDROID_LOG_WARN, "VirtualRender",
                            "Vulkan swapchain %ux%u format=%d color space=%d present mode=%d takes no effects",
                            info->imageExtent.width, info->imageExtent.height, int(info->imageFormat),
                            int(info->imageColorSpace), int(info->presentMode));
    Swapchain chain;
    chain.device = d;
    chain.extent = info->imageExtent;
    chain.format = info->imageFormat;
    chain.effects = effects;
    if (info->imageSharingMode == VK_SHARING_MODE_CONCURRENT && info->pQueueFamilyIndices)
        chain.sharing.assign(info->pQueueFamilyIndices, info->pQueueFamilyIndices + info->queueFamilyIndexCount);
    Swapchain stale;
    {
        std::lock_guard<std::mutex> lock(registry);
        stale = std::exchange(swapchains[*out], std::move(chain));
    }
    return result;
}
// A present that passes run before: each takes over the wait of the one before.
struct PresentInfo {
    VkPresentInfoKHR info;
    VkSemaphore wait = VK_NULL_HANDLE;
    // The struct of the app's chain that damage regions were taken out behind.
    VkBaseOutStructure* before = nullptr;
    VkBaseOutStructure* regions = nullptr;
    explicit PresentInfo(const VkPresentInfoKHR& app) : info(app) {}
    PresentInfo(const PresentInfo&) = delete;
    ~PresentInfo() {
        if (before) before->pNext = regions;
    }
    void after(VkSemaphore ready) {
        wait = ready;
        info.waitSemaphoreCount = 1;
        info.pWaitSemaphores = &wait;
        // The whole image changed: the app's damage regions no longer hold it.
        auto node = static_cast<VkBaseOutStructure*>(const_cast<void*>(info.pNext));
        if (node && node->sType == VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR)
            info.pNext = node->pNext;
        else
            for (; node && node->pNext; node = node->pNext)
                if (node->pNext->sType == VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR) {
                    before = node;
                    regions = node->pNext;
                    node->pNext = regions->pNext;
                    return;
                }
    }
};
template <class Function>
void hook(void* lib, const char* name, void* callback, Function& original) {
    void* target = lib ? dlsym(lib, name) : nullptr;
    const int result =
        target ? robian::engine::hookFunction(target, callback, reinterpret_cast<void**>(&original)) : -1;
    if (result) original = nullptr;
    __android_log_print(result ? ANDROID_LOG_WARN : ANDROID_LOG_INFO, "VirtualMotionBlurHooks",
                        "api=%s target=%p replacement=%p trampoline=%p result=%d", name, target, callback,
                        reinterpret_cast<void*>(original), result);
}
}  // namespace vulkan_effects
void installVulkan() {
    initializeVirtualShortHooks();
    std::call_once(installOnce, [] {
        void* lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return;
        deviceProc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(dlsym(lib, "vkGetDeviceProcAddr"));
        memoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
            dlsym(lib, "vkGetPhysicalDeviceMemoryProperties"));
        familyProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
            dlsym(lib, "vkGetPhysicalDeviceQueueFamilyProperties"));
        formatProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(
            dlsym(lib, "vkGetPhysicalDeviceFormatProperties"));
        surfaceCaps = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(
            dlsym(lib, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"));
        if (!deviceProc) return;
        hook(lib, "vkCreateDevice", reinterpret_cast<void*>(createdDevice), originalCreateDevice);
        hook(lib, "vkDestroyDevice", reinterpret_cast<void*>(destroyedDevice), originalDestroyDevice);
        hook(lib, "vkGetDeviceQueue", reinterpret_cast<void*>(gotQueue), originalGetQueue);
        hook(lib, "vkGetDeviceQueue2", reinterpret_cast<void*>(gotQueue2), originalGetQueue2);
        hook(lib, "vkDestroySwapchainKHR", reinterpret_cast<void*>(destroyedChain), originalDestroySwapchain);
        installed = true;
    });
}
void* routeVulkan(const char* name, void* resolved) {
    if (!installed || !name || !resolved) return resolved;
#define ROUTE(symbol, original, callback)                                         \
    if (!strcmp(name, symbol)) {                                                  \
        if (!original) original = reinterpret_cast<decltype(original)>(resolved); \
        return reinterpret_cast<void*>(callback);                                 \
    }
    ROUTE("vkCreateDevice", originalCreateDevice, createdDevice);
    ROUTE("vkDestroyDevice", originalDestroyDevice, destroyedDevice);
    ROUTE("vkGetDeviceQueue", originalGetQueue, gotQueue);
    ROUTE("vkGetDeviceQueue2", originalGetQueue2, gotQueue2);
    ROUTE("vkDestroySwapchainKHR", originalDestroySwapchain, destroyedChain);
#undef ROUTE
    return resolved;
}
VkResult createSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* allocator,
                         VkSwapchainKHR* out, PFN_vkCreateSwapchainKHR original, VkExtent2D upscaleTo, bool* upscaled) {
    if (upscaled) *upscaled = false;
    if (!upscaleTo.width || !upscaleTo.height || !info || !out)
        return createEffectSwapchain(device, info, allocator, out, original);
    auto d = findDevice(device);
    if (!upscaleSupported(d, *info, upscaleTo)) {
        __android_log_print(ANDROID_LOG_INFO, "VirtualUpscale",
                            "Vulkan swapchain %ux%u format=%d cannot be upscaled; using system scaling",
                            info->imageExtent.width, info->imageExtent.height, int(info->imageFormat));
        return createEffectSwapchain(device, info, allocator, out, original);
    }
    auto u = std::make_shared<UpscaleChain>();
    u->device = d;
    u->input = info->imageExtent;
    u->extent = upscaleTo;
    u->format = info->imageFormat;
    u->family = d->onlyFamily;
    if (!prepareUpscale(*u)) {
        u->release();
        __android_log_print(ANDROID_LOG_WARN, "VirtualUpscale", "Vulkan upscaler setup failed; using system scaling");
        return createEffectSwapchain(device, info, allocator, out, original);
    }
    VkSwapchainCreateInfoKHR enlarged = *info;
    enlarged.imageExtent = upscaleTo;
    enlarged.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkResult result = createEffectSwapchain(device, &enlarged, allocator, out, original);
    if (result != VK_SUCCESS) {
        u->release();
        // oldSwapchain is retired even by a failed creation and cannot be
        // named again; the surface has no other swapchain to replace.
        VkSwapchainCreateInfoKHR retry = *info;
        retry.oldSwapchain = VK_NULL_HANDLE;
        return createEffectSwapchain(device, &retry, allocator, out, original);
    }
    u->handle = *out;
    // The images already have the full size: without the pass the game's
    // corner would be shown as it is, so a failure here is reported loudly.
    if (!u->attach()) {
        u->failed = true;
        __android_log_print(ANDROID_LOG_ERROR, "VirtualUpscale", "Vulkan upscaler could not attach to swapchain %ux%u",
                            upscaleTo.width, upscaleTo.height);
    }
    {
        std::lock_guard<std::mutex> lock(registry);
        swapchains[*out].upscale = u;
    }
    if (upscaled) *upscaled = true;
    __android_log_print(ANDROID_LOG_INFO, "VirtualUpscale", "Vulkan swapchain %ux%u rendered into %ux%u images",
                        info->imageExtent.width, info->imageExtent.height, upscaleTo.width, upscaleTo.height);
    return result;
}
bool VulkanMarks::mark() {
    std::lock_guard<std::mutex> lock(registry);
    auto found = queues.find(queue_);
    if (found == queues.end() || !found->second.device->ready) return false;
    Queue& q = found->second;
    auto& a = q.device->api;
    auto d = q.device->handle;
    VkFence& fence = q.marks[q.marked % 3];
    if (!fence) {
        VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (a.CreateFence(d, &info, nullptr, &fence) != VK_SUCCESS) {
            fence = VK_NULL_HANDLE;
            return false;
        }
    } else if (a.WaitForFences(d, 1, &fence, VK_TRUE, 0) != VK_SUCCESS || a.ResetFences(d, 1, &fence) != VK_SUCCESS)
        return false;
    if (a.QueueSubmit(queue_, 0, nullptr, fence) != VK_SUCCESS) {
        // Reset and never submitted: a wait for it would not end.
        a.DestroyFence(d, fence, nullptr);
        fence = VK_NULL_HANDLE;
        return false;
    }
    ++q.marked;
    return true;
}
int VulkanMarks::wait(int age, int64_t timeoutNs) {
    std::shared_ptr<Device> device;
    VkFence fence = VK_NULL_HANDLE;
    {
        std::lock_guard<std::mutex> lock(registry);
        auto found = queues.find(queue_);
        if (found == queues.end() || found->second.marked <= uint64_t(age)) return -1;
        device = found->second.device;
        fence = found->second.marks[(found->second.marked - 1 - uint64_t(age)) % 3];
    }
    if (!fence) return -1;
    const VkResult result = device->api.WaitForFences(device->handle, 1, &fence, VK_TRUE, uint64_t(timeoutNs));
    return result == VK_SUCCESS ? 1 : result == VK_TIMEOUT ? 0 : -1;
}
VkResult present(VkQueue queue, const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR original, int upscaleMode,
                 bool outputEffects) {
    if (!info || info->swapchainCount != 1 || !info->pSwapchains || !info->pImageIndices) return original(queue, info);
    PresentInfo frame(*info);
    VkResult status = VK_SUCCESS;
    // Runs |pass|(present info, semaphore to set) unless one before it lost the
    // frame. True when it was submitted: the present then waits for it.
    const auto run = [&](auto pass) {
        VkSemaphore ready = VK_NULL_HANDLE;
        if (status == VK_SUCCESS) status = pass(frame.info, ready);
        if (ready) frame.after(ready);
        return ready != VK_NULL_HANDLE;
    };
    if (auto u = findUpscale(info->pSwapchains[0]))
        run([&](const VkPresentInfoKHR& present, VkSemaphore& ready) {
            return upscaleFrame(*u, queue, present, upscaleMode, ready);
        });
    else if (const int mode = antiAliasing(); mode != AntiAliasOff)
        run([&](const VkPresentInfoKHR& present, VkSemaphore& ready) {
            return antiAliasFrame(queue, present, mode, ready);
        });
    if (outputEffects) {
        const bool correct = colorCorrectionEnabled();
        run([&](const VkPresentInfoKHR& present, VkSemaphore& ready) { return blendFrame(queue, present, ready); });
        const bool blurred = enabled() && run([&](const VkPresentInfoKHR& present, VkSemaphore& ready) {
                                 return blurFrame(queue, present, correct, ready);
                             });
        if (correct && !blurred)
            run([&](const VkPresentInfoKHR& present, VkSemaphore& ready) { return colorFrame(queue, present, ready); });
    }
    if (status != VK_SUCCESS) {
        if (info->pResults) info->pResults[0] = status;
        return status;
    }
    return original(queue, &frame.info);
}
}  // namespace virtual_blur
