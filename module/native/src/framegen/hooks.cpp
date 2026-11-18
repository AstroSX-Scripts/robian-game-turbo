#include "framegen.h"
#include "state.h"
#include "surface.h"
#include "config.h"
#include "hooks.h"
#include "log.h"
#include "settings.h"
#include "fps_limiter.h"
#include "screen/render_resolution.h"
#include "lsfg/device.h"
#include "lsfg/shaders.h"
#include "overlay/vulkan.h"
#include "motion_blur/vulkan.h"
#include "presentation/vulkan.h"
#include <algorithm>
#include <atomic>
#include <map>

namespace rtx::fg {
namespace {
Original<PFN_vkCreateDevice> createDevice;
Original<PFN_vkDestroyDevice> destroyDevice;
Original<PFN_vkGetDeviceQueue> getQueue;
Original<PFN_vkGetDeviceQueue2> getQueue2;
Original<PFN_vkCreateSwapchainKHR> createSwapchain;
Original<PFN_vkDestroySwapchainKHR> destroySwapchain;
Original<PFN_vkAcquireNextImageKHR> acquire;
Original<PFN_vkAcquireNextImage2KHR> acquire2;
Original<PFN_vkQueuePresentKHR> present;
PFN_vkGetDeviceProcAddr deviceResolver = nullptr;
PFN_vkGetPhysicalDeviceQueueFamilyProperties queueProperties = nullptr;
PFN_vkGetPhysicalDeviceMemoryProperties memoryProperties = nullptr;
PFN_vkGetPhysicalDeviceProperties physicalProperties = nullptr;
PFN_vkGetPhysicalDeviceFormatProperties formatProperties = nullptr;
PFN_vkGetPhysicalDeviceImageFormatProperties imageProperties = nullptr;
PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR surfaceCapabilities = nullptr;
std::atomic<bool> enabled{false}, generationEnabled{false};
thread_local bool internalAcquire = false;
std::mutex registry;
std::map<VkDevice, std::shared_ptr<Device>> devices;
std::map<VkQueue, std::shared_ptr<Device>> queues;
std::map<VkSwapchainKHR, std::shared_ptr<State>> swapchains;
std::shared_ptr<Device> deviceFor(VkDevice device) {
    std::lock_guard<std::mutex> lock(registry);
    auto found = devices.find(device);
    return found == devices.end() ? nullptr : found->second;
}
std::shared_ptr<State> stateFor(VkSwapchainKHR swapchain) {
    std::lock_guard<std::mutex> lock(registry);
    auto found = swapchains.find(swapchain);
    return found == swapchains.end() ? nullptr : found->second;
}
VkResult created(VkPhysicalDevice physical, const VkDeviceCreateInfo *info,
                 const VkAllocationCallbacks *allocator, VkDevice *result) {
    auto original = createDevice.get();
    if (!original) return VK_ERROR_INITIALIZATION_FAILED;
    bool lossless = generationEnabled && framegenEngine() == lsfg::Lossless;
    lsfg::DeviceSetup setup;
    bool prepared = lossless && lsfg::prepareDevice(physical, info, setup);
    bool timingOwned=false;
    auto make=[&](const VkDeviceCreateInfo *configuration) {
        if (enabled) return display::createDevice(physical,configuration,allocator,result,original,timingOwned);
        return original(physical,configuration,allocator,result);
    };
    VkResult status = make(prepared ? &setup.info : info);
    if (status != VK_SUCCESS && prepared) {
        RTX_WARN("[LSFG] device creation failed: %d; retrying original device configuration", int(status));
        prepared = false;
        status = make(info);
    }
    if (status != VK_SUCCESS || !enabled || !result || !*result || !info) return status;
    if (info->flags || !info->queueCreateInfoCount || info->queueCreateInfoCount > 128 || !info->pQueueCreateInfos ||
        (!lossless && !settings().nullFg && !settings().fpsOverlay && !motionBlurEnabled() && info->pNext)) {
        RTX_WARN("[FrameGen] bypass device: unsupported device configuration");
        return status;
    }
    uint32_t count = 0;
    queueProperties(physical, &count, nullptr);
    if (!count || count > 128) return status;
    std::vector<VkQueueFamilyProperties> families(count);
    queueProperties(physical, &count, families.data());
    uint32_t family = UINT32_MAX;
    auto flags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    for (uint32_t i = 0; i < info->queueCreateInfoCount; ++i) {
        const auto &q = info->pQueueCreateInfos[i];
        if (!q.flags && q.queueCount && q.queueFamilyIndex < count &&
            (families[q.queueFamilyIndex].queueFlags & flags) == flags) { family = q.queueFamilyIndex; break; }
    }
    if (family == UINT32_MAX) {
        RTX_WARN("[FrameGen] bypass device: no ordinary shared graphics/compute family"); return status;
    }
    auto device = std::make_shared<Device>();
    device->handle = *result; device->physical = physical; device->family = family;
    device->lsfgCapable = prepared; device->lsfgNullDescriptor = prepared && setup.nullDescriptor;
    device->timestampBits = families[family].timestampValidBits;
    display::initializeDevice(*device,timingOwned,deviceResolver);
    if (!device->api.load(*result, deviceResolver)) { RTX_WARN("[FrameGen] missing device functions; native presentation retained"); return status; }
    memoryProperties(physical, &device->memory);
    physicalProperties(physical, &device->properties);
    std::lock_guard<std::mutex> lock(registry);
    devices[*result] = device;
    return status;
}
void destroyed(VkDevice device, const VkAllocationCallbacks *allocator) {
    auto d = deviceFor(device);
    std::vector<std::shared_ptr<State>> retired;
    if (d) {
        std::lock_guard<std::mutex> lock(registry);
        for (auto it = swapchains.begin(); it != swapchains.end();) {
            if (it->second->device == d) { retired.push_back(it->second); it = swapchains.erase(it); }
            else ++it;
        }
        for (auto it = queues.begin(); it != queues.end();) {
            if (it->second == d) it = queues.erase(it); else ++it;
        }
        devices.erase(device);
    }
    if (d) {
        d->api.DeviceWaitIdle(device);
        for (auto &s : retired) {
            std::lock_guard<std::mutex> lock(s->mutex);
            if (s->display.initialized) { display::pollVulkan(*s); display::expire(s->display,true); display::report(s->display,true); }
            release(*s);
        }
        drainRetired(*d, VK_NULL_HANDLE, UINT64_MAX, true);
    }
    if (auto original = destroyDevice.get()) original(device, allocator);
}
void queue(VkDevice device, uint32_t family, uint32_t index, VkQueue *out) {
    if (auto original = getQueue.get()) original(device, family, index, out);
    auto d = deviceFor(device);
    if (d && family == d->family && out && *out) {
        std::lock_guard<std::mutex> lock(registry); queues[*out] = d;
    }
}
void queue2(VkDevice device, const VkDeviceQueueInfo2 *info, VkQueue *out) {
    if (auto original = getQueue2.get()) original(device, info, out);
    auto d = deviceFor(device);
    if (d && info && !info->flags && info->queueFamilyIndex == d->family && out && *out) {
        std::lock_guard<std::mutex> lock(registry); queues[*out] = d;
    }
}
VkResult swapchainCreatedImpl(VkDevice device, const VkSwapchainCreateInfoKHR *info,
                         const VkAllocationCallbacks *allocator, VkSwapchainKHR *out) {
    auto original = createSwapchain.get();
    if (!original) return VK_ERROR_INITIALIZATION_FAILED;
    auto d = deviceFor(device);
    auto fallback = [&] { return original(device, info, allocator, out); };
    if (!enabled || !d || !info || !out) return fallback();
    SurfaceQueries queries{surfaceCapabilities, formatProperties, imageProperties};
    VkSwapchainCreateInfoKHR tuned{};
    uint32_t minimumImages = 0;
    bool generation = generationEnabled && prepareSwapchain(*d, queries, *info, tuned, minimumImages);
    if (!generation && !overlay::prepareSurface(*d, *info, tuned, surfaceCapabilities, formatProperties)) return fallback();
    VkResult result = original(device, &tuned, allocator, out);
    if (result != VK_SUCCESS) {
        RTX_WARN("[FrameGen] extended swapchain failed: %d; old swapchain will not be reused", result);
        return result;
    }
    auto s = std::make_shared<State>();
    s->device = d; s->handle = *out; s->surface = info->surface;
    display::identify(s->display,"Vulkan",uint64_t(uintptr_t(*out)));
    s->generationAllowed = generation;
    s->overlayAllowed = settings().fpsOverlay && overlay::supports(info->imageFormat) &&
        info->imageColorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR && (tuned.imageUsage & VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto transfers = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    s->blurAllowed = blur::supportsVulkan(*d, *info, formatProperties) && (tuned.imageUsage & transfers) == transfers;
    if (motionBlurEnabled()) RTX_INFO("[MotionBlur.Vulkan] surface eligible=%d extent=%ux%u; present mode retained", int(s->blurAllowed), info->imageExtent.width, info->imageExtent.height);
    s->extent = info->imageExtent; s->format = info->imageFormat; s->minImages = minimumImages;
    s->presentMode = tuned.presentMode;
    s->multiplier = framegenMultiplier();
    s->workExtent = workingExtent(info->imageExtent);
    VkFormatProperties props{};
    formatProperties(d->physical, s->format, &props);
    s->linearSampling = props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    formatProperties(d->physical, framegenEngine() == lsfg::Lossless && settings().lsfg.hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM, &props);
    s->outputLinearBlit = props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    uint32_t count = 0;
    if (d->api.GetSwapchainImagesKHR(device, *out, &count, nullptr) != VK_SUCCESS || !count || count > 16) return result;
    s->images.resize(count);
    if (d->api.GetSwapchainImagesKHR(device, *out, &count, s->images.data()) != VK_SUCCESS) return result;
    s->images.resize(count); s->acquired.resize(count, false);
    if (s->overlayAllowed) RTX_INFO("[FPSOverlay.Vulkan] surface tracked generation=%d; app image count and mode retained when generation is off", int(generation));
    RTX_INFO("[FrameGen] surface configured: %ux%u, appMode=%s(%d) effectiveMode=%s(%d), native images=%u requested=%u extraTarget=%u acquireWait=%.2f ms",
        s->extent.width, s->extent.height, presentModeName(info->presentMode), int(info->presentMode),
        presentModeName(tuned.presentMode), int(tuned.presentMode), info->minImageCount, tuned.minImageCount, std::max(config::framegenExtraImages, s->multiplier - 1),
        double(config::framegenAcquireWaitNs)/1e6);
    if (s->presentMode == VK_PRESENT_MODE_MAILBOX_KHR)
        RTX_INFO("[FrameGen] MAILBOX preserved: newer requests can replace queued generated frames; counters measure submissions only");
    std::lock_guard<std::mutex> lock(registry); swapchains[*out] = s;
    return result;
}
VkResult swapchainCreated(VkDevice device, const VkSwapchainCreateInfoKHR *info,
                         const VkAllocationCallbacks *allocator, VkSwapchainKHR *out) {
    VkResult result = swapchainCreatedImpl(device, info, allocator, out);
    screen::observeSwapchain(info, result);
    return result;
}
void swapchainDestroyed(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks *allocator) {
    std::shared_ptr<State> s;
    {
        std::lock_guard<std::mutex> lock(registry);
        auto it = swapchains.find(swapchain);
        if (it != swapchains.end()) { s = it->second; swapchains.erase(it); }
    }
    if (s) {
        std::lock_guard<std::mutex> lock(s->mutex);
        s->device->api.DeviceWaitIdle(device);
        if (s->display.initialized) { display::pollVulkan(*s); display::expire(s->display,true); display::report(s->display,true); }
        release(*s);
    }
    if (auto original = destroySwapchain.get()) original(device, swapchain, allocator);
}
void acquired(VkSwapchainKHR swapchain, VkResult result, const uint32_t *image) {
    if ((result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) || !image) return;
    if (auto s = stateFor(swapchain)) {
        std::lock_guard<std::mutex> lock(s->mutex);
        if (*image < s->acquired.size()) s->acquired[*image] = true;
    }
}
VkResult acquireImage(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore, VkFence fence, uint32_t *image) {
    auto original = acquire.get();
    if (!original) return VK_ERROR_INITIALIZATION_FAILED;
    if (internalAcquire) return original(device, swapchain, timeout, semaphore, fence, image);
    auto state = stateFor(swapchain);
    std::unique_lock<std::recursive_mutex> gate;
    if (state) gate = std::unique_lock<std::recursive_mutex>(state->acquireMutex);
    VkResult result = original(device, swapchain, timeout, semaphore, fence, image);
    acquired(swapchain, result, image); return result;
}
VkResult acquireImage2(VkDevice device, const VkAcquireNextImageInfoKHR *info, uint32_t *image) {
    auto original = acquire2.get();
    if (!original) return VK_ERROR_INITIALIZATION_FAILED;
    if (internalAcquire) return original(device, info, image);
    auto state = info ? stateFor(info->swapchain) : nullptr;
    std::unique_lock<std::recursive_mutex> gate;
    if (state) gate = std::unique_lock<std::recursive_mutex>(state->acquireMutex);
    VkResult result = original(device, info, image);
    if (info) acquired(info->swapchain, result, image);
    return result;
}
VkResult presented(VkQueue queue, const VkPresentInfoKHR *info) {
    auto original = present.get();
    if (!original) return VK_ERROR_INITIALIZATION_FAILED;
    auto fallback = [&] { paceFrame(); return original(queue, info); };
    if (!enabled || !info || !info->pSwapchains || !info->pImageIndices ||
        info->waitSemaphoreCount > 64 || (info->waitSemaphoreCount && !info->pWaitSemaphores)) return fallback();
    if (info->pNext || info->swapchainCount != 1) {
        for (uint32_t i = 0; i < std::min(info->swapchainCount, 16u); ++i) {
            if (auto state = stateFor(info->pSwapchains[i])) {
                std::lock_guard<std::mutex> lock(state->mutex);
                if (!state->disabled) RTX_WARN("[FrameGen] bypass present extensions or multiple swapchains");
                state->disabled = true;
                if (info->pImageIndices[i] < state->acquired.size()) state->acquired[info->pImageIndices[i]] = false;
            }
        }
        return fallback();
    }
    auto s = stateFor(info->pSwapchains[0]);
    if (!s) return fallback();
    std::shared_ptr<Device> d;
    { std::lock_guard<std::mutex> lock(registry); auto found = queues.find(queue); if (found != queues.end()) d = found->second; }
    std::lock_guard<std::mutex> lock(s->mutex);
    uint32_t real = info->pImageIndices[0];
    auto pass = [&] {
        s->history = false;
        uint64_t started = nowNs();
        bool tracked = d == s->device && real < s->images.size() && s->acquired[real] && (!s->queue || s->queue == queue);
        VkResult result;
        if (tracked) result=overlay::presentVulkan(*s, queue, info, original);
        else { paceFrame(); result=display::presentVulkan(*s,queue,info,original,display::Kind::Native); }
        if (real < s->acquired.size()) s->acquired[real] = false;
        uint64_t duration = nowNs() - started;
        s->performance.present.add(duration);
        if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) observeNativePresent(*s, duration);
        if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) ++s->nativePresents;
        reportPresents(*s);
        return result;
    };
    if (!s->generationAllowed || s->disabled || d != s->device || real >= s->acquired.size() || !s->acquired[real] || (s->queue && s->queue != queue)) {
        if (s->generationAllowed && !s->disabled && !s->bypassLogged) {
            RTX_WARN("[FrameGen] bypass: queue or acquired image was not tracked by required hooks");
            s->bypassLogged = true;
        }
        return pass();
    }
    uint64_t now = nowNs(), delta = s->lastCall ? now - s->lastCall : 0;
    s->lastCall = now;
    bool selected=chooseGeneration(*s, now, delta);
    display::decision(*s,"Vulkan",delta,selected);
    if (!selected) return pass();
    if (delta && delta < config::framegenMinSourceIntervalNs) {
        ++s->skipped; ++s->cadenceSkips;
        if (s->cadenceSkips == 1 || s->cadenceSkips % 240 == 0)
            RTX_INFO("[FrameGen] bypass cadence: source interval=%.2f ms minimum=%.2f ms", double(delta)/1e6,
                double(config::framegenMinSourceIntervalNs)/1e6);
        return pass();
    }
    if (delta > historyGapNs()) {
        s->history = false; ++s->historyResets;
        RTX_INFO("[FrameGen] reset history after %.2f ms source gap", double(delta)/1e6);
    }
    if (!s->initialized) {
        if (!initialize(*s)) {
            release(*s); s->disabled = true; RTX_WARN("[FrameGen] GPU resource setup failed; native presentation retained"); return pass();
        }
        s->lastCall = nowNs();
        targetResourcesPrepared(*s, s->lastCall);
    }
    s->queue = queue;
    uint64_t workStarted = nowNs();
    auto &a = d->api;
    uint64_t started = nowNs();
    VkResult fenceResult = a.WaitForFences(d->handle, 1, &s->fence, VK_TRUE, config::framegenGpuWaitNs);
    s->performance.fence.add(nowNs() - started);
    if (fenceResult == VK_TIMEOUT) {
        ++s->skipped; ++s->gpuBusySkips;
        if (s->gpuBusySkips == 1 || s->gpuBusySkips % 240 == 0)
            RTX_INFO("[FrameGen] GPU busy; native frame only, retry next frame, skipped=%llu", static_cast<unsigned long long>(s->gpuBusySkips));
        return pass();
    }
    if (fenceResult != VK_SUCCESS) {
        s->disabled = true; RTX_WARN("[FrameGen] previous GPU work incomplete: %d; bypass", fenceResult); return pass();
    }
    drainRetired(*d, s->surface, s->drainEpoch);
    collectQueries(*s);
    std::vector<uint32_t> extras;
    uint32_t requested = generatedFrameBudget(*s);
    std::unique_lock<std::recursive_mutex> acquireGate(s->acquireMutex, std::try_to_lock);
    auto held = std::count(s->acquired.begin(), s->acquired.end(), true);
    if (s->history && requested && acquireGate.owns_lock()) {
        for (uint32_t i = 0; i < requested; ++i) {
            auto &slot = s->acquisitions[i];
            if (held > int64_t(s->images.size() - s->minImages) ||
                (slot.pending && a.WaitForFences(d->handle, 1, &slot.fence, VK_TRUE, 0) != VK_SUCCESS)) {
                ++s->acquireSkips;
                break;
            }
            VkResult result = a.ResetFences(d->handle, 1, &slot.fence);
            if (result != VK_SUCCESS) {
                s->disabled = true;
                RTX_WARN("[FrameGen] acquisition fence reset failed: %d; draining acquired images before bypass", result);
                break;
            }
            slot.pending = false;
            uint32_t image = UINT32_MAX;
            internalAcquire = true;
            started = nowNs();
            result = acquire.get()(d->handle, s->handle, config::framegenAcquireWaitNs, slot.semaphore, slot.fence, &image);
            s->performance.acquire.add(nowNs() - started);
            internalAcquire = false;
            if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) {
                slot.pending = true; s->acquired[image] = true;
                extras.push_back(image); ++held;
                continue;
            }
            ++s->noImageSkips;
            if (s->noImageSkips == 1 || s->noImageSkips % 240 == 0)
                RTX_INFO("[FrameGen] no additional image: acquired=%zu requested=%u timeout=%.2f ms",
                    extras.size(), requested, double(config::framegenAcquireWaitNs)/1e6);
            if (result != VK_NOT_READY && result != VK_TIMEOUT) {
                s->disabled = true;
                RTX_WARN("[FrameGen] extra acquire failed: %d; draining acquired images before bypass", result);
            }
            break;
        }
    } else if (s->history && requested) {
        ++s->acquireSkips;
        if (s->acquireSkips == 1 || s->acquireSkips % 240 == 0)
            RTX_INFO("[FrameGen] acquire busy/budget: lock=%d held=%llu capacity=%llu; native frame only",
                int(acquireGate.owns_lock()), static_cast<unsigned long long>(held),
                static_cast<unsigned long long>(s->images.size() - s->minImages));
    }
    if (s->history && requested && extras.empty()) { ++s->skipped; if (!settings().nullFg) return pass(); }
    uint32_t generatedCount = uint32_t(extras.size());
    if (generatedCount && s->lastBatch != generatedCount) {
        if (!s->lastBatchLog || now - s->lastBatchLog >= config::framegenReportIntervalNs) {
            RTX_INFO("[FrameGen] batch: target=x%u effective=x%u phases=%u; successful presentation counters determine output",
                s->multiplier, generatedCount + 1, generatedCount);
            s->lastBatchLog = now;
        }
        s->lastBatch = generatedCount;
    }
    started = nowNs();
    VkResult result = record(*s, real, extras);
    s->performance.record.add(nowNs() - started);
    if (result == VK_SUCCESS) result = a.ResetFences(d->handle, 1, &s->fence);
    if (result != VK_SUCCESS) {
        s->disabled = true; RTX_ERROR("[FrameGen] command preparation failed: %d; swapchain recreation required", result);
        if (info->pResults) info->pResults[0] = result;
        return result;
    }
    std::vector<VkSemaphore> waits;
    if (info->waitSemaphoreCount) waits.assign(info->pWaitSemaphores, info->pWaitSemaphores + info->waitSemaphoreCount);
    for (uint32_t i = 0; i < generatedCount; ++i) waits.push_back(s->acquisitions[i].semaphore);
    std::vector<VkPipelineStageFlags> stages(waits.size(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    std::vector<VkSemaphore> signals{s->ready[real]};
    for (auto image : extras) signals.push_back(s->ready[image]);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = uint32_t(waits.size()); submit.pWaitSemaphores = waits.data(); submit.pWaitDstStageMask = stages.data();
    submit.commandBufferCount = 1; submit.pCommandBuffers = &s->command;
    submit.signalSemaphoreCount = uint32_t(signals.size()); submit.pSignalSemaphores = signals.data();
    started = nowNs();
    result = a.QueueSubmit(queue, 1, &submit, s->fence);
    s->performance.submit.add(nowNs() - started);
    if (result != VK_SUCCESS) {
        s->disabled = true; RTX_ERROR("[FrameGen] submit failed: %d", result);
        if (info->pResults) info->pResults[0] = result;
        return result;
    }
    blur::commitVulkan(*s);
    s->queryPending = s->queries != VK_NULL_HANDLE && !s->recordFallback;
    s->drainEpoch = s->readyEpoch[real];
    for (auto image : extras) s->drainEpoch = std::max(s->drainEpoch, s->readyEpoch[image]);
    uint64_t epoch;
    { std::lock_guard<std::mutex> lock(d->retirementMutex); epoch = d->retirementEpoch; }
    s->history = !s->recordFallback; s->writeIndex = 1 - s->writeIndex;
    bool firstGenerated = false;
    for (auto extra : extras) {
        VkPresentInfoKHR middle{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        middle.waitSemaphoreCount = 1; middle.pWaitSemaphores = &s->ready[extra];
        middle.swapchainCount = 1; middle.pSwapchains = &s->handle; middle.pImageIndices = &extra;
        started = nowNs();
        VkResult mid = display::presentVulkan(*s, queue, &middle, original, display::Kind::Generated);
        s->performance.present.add(nowNs() - started);
        s->acquired[extra] = false;
        s->readyEpoch[extra] = epoch;
        if (mid == VK_SUCCESS || mid == VK_SUBOPTIMAL_KHR) {
            if (!s->recordFallback) {
                firstGenerated = firstGenerated || s->generatedPresents == 0;
                ++s->generatedPresents;
            }
        }
        else { s->disabled = true; RTX_WARN("[FrameGen] generated present failed: %d; bypass", mid); }
    }
    VkPresentInfoKHR native = *info;
    native.waitSemaphoreCount = 1; native.pWaitSemaphores = &s->ready[real];
    started = nowNs();
    paceFrame();
    result = display::presentVulkan(*s, queue, &native, original, display::Kind::Native);
    s->performance.present.add(nowNs() - started);
    s->readyEpoch[real] = epoch;
    s->acquired[real] = false;
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) ++s->nativePresents;
    else { s->disabled = true; RTX_WARN("[FrameGen] native present failed: %d; bypass", result); }
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) observeGenerationCost(*s, nowNs() - workStarted);
    reportPresents(*s, firstGenerated);
    if (settings().nullFg && firstGenerated) RTX_INFO("[NullFG.Vulkan] first midpoint submitted method=%s; maxMultiplier=x2; counters measure submissions, not app-rendered or displayed FPS", nullFgFrameBlending() ? "blend" : "motion");
    return result;
}
}
}
namespace rtx {
void registerFrameGenerationHooks() {
    using namespace fg;
    lsfg::initializeDeviceQueries();
#define FG_GLOBAL(name, slot) slot = reinterpret_cast<PFN_##name>(findSymbol("libvulkan.so", #name));
    FG_GLOBAL(vkGetDeviceProcAddr, deviceResolver)
    FG_GLOBAL(vkGetPhysicalDeviceQueueFamilyProperties, queueProperties)
    FG_GLOBAL(vkGetPhysicalDeviceMemoryProperties, memoryProperties)
    FG_GLOBAL(vkGetPhysicalDeviceProperties, physicalProperties)
    FG_GLOBAL(vkGetPhysicalDeviceFormatProperties, formatProperties)
    FG_GLOBAL(vkGetPhysicalDeviceImageFormatProperties, imageProperties)
    FG_GLOBAL(vkGetPhysicalDeviceSurfaceCapabilitiesKHR, surfaceCapabilities)
#undef FG_GLOBAL
    addHook(hook("libvulkan.so", "vkCreateDevice", created, createDevice));
    addHook(hook("libvulkan.so", "vkDestroyDevice", destroyed, destroyDevice));
    addHook(hook("libvulkan.so", "vkGetDeviceQueue", queue, getQueue));
    addHook(hook("libvulkan.so", "vkGetDeviceQueue2", queue2, getQueue2));
    addHook(hook("libvulkan.so", "vkCreateSwapchainKHR", swapchainCreated, createSwapchain));
    addHook(hook("libvulkan.so", "vkDestroySwapchainKHR", swapchainDestroyed, destroySwapchain));
    addHook(hook("libvulkan.so", "vkAcquireNextImageKHR", acquireImage, acquire));
    addHook(hook("libvulkan.so", "vkAcquireNextImage2KHR", acquireImage2, acquire2));
    addHook(hook("libvulkan.so", "vkQueuePresentKHR", presented, present));
}
void finishFrameGenerationSetup() {
    using namespace fg;
    lsfg::initializeDeviceQueries();
    bool hooksReady = deviceResolver && queueProperties && memoryProperties && physicalProperties && formatProperties && imageProperties && surfaceCapabilities &&
        createDevice.get() && destroyDevice.get() && getQueue.get() && createSwapchain.get() && destroySwapchain.get() && acquire.get() && present.get();
    generationEnabled = hooksReady && framegenPolicyAllowsGeneration() && framegenEngine() != lsfg::Off && (framegenEngine() != lsfg::Lossless || lsfg::shaders()) && framegenMultiplier() > 1;
    enabled = hooksReady && (generationEnabled || settings().fpsOverlay || motionBlurEnabled());
    if (motionBlurEnabled()) RTX_INFO("[MotionBlur.Vulkan] hooks ready=%d; directional screen effect selected independently of frame generation", int(hooksReady));
    if (settings().fpsOverlay) RTX_INFO("[FPSOverlay.Vulkan] hooks ready=%d; native and generated submission counter selected", int(hooksReady));
    if (settings().nullFg && !framegenPolicyAllowsGeneration()) RTX_WARN("[FrameGenTarget] bypass reason=missing_target; NullFG requires positive FPS_LIMIT or SCREEN_FPS; SCREEN_MODES alone does not set a target; no generator capture, extra acquire or generated present");
    if (frameLimitHz() > 0) RTX_INFO("[FrameGenTarget] configured target=%.3f/s startupWarmup=2.0s once per surface deficitWindows=2; sparse adjacent-pair capture, recent native baseline, setup timing separated and native regression guards", frameLimitHz());
    if (settings().nullFg) RTX_INFO("[FrameGenTarget] NullFG native-only probe=250ms recheck=500ms deficitWindows=2; fresh baseline after slowdown, generation quota reduced on native recovery; output spacing never sleeps on render thread");
    RTX_INFO("[FrameGen] backend=%s shaderBundle=%d", settings().nullFg ? "null_fg" : settings().lsfg.engine == lsfg::Lossless ? "lsfg" : settings().lsfg.engine == lsfg::Legacy ? "legacy" : "off", int(bool(lsfg::shaders())));
    const char *status = framegenEngine() == lsfg::Off ? "disabled by backend=off" :
        !framegenPolicyAllowsGeneration() ? "bypassed: missing FPS target; native-only output" :
        framegenMultiplier() == 1 ? "disabled by x1" :
        framegenEngine() == lsfg::Lossless && !lsfg::shaders() ? "bypassed: DLL shaders unavailable" :
        generationEnabled ? "armed; Vulkan device and surface checks pending" : "bypassed: required hooks unavailable";
    RTX_INFO("[FrameGen] Vulkan x%u %s; app present mode preserved", framegenMultiplier(), status);
    RTX_INFO("[FrameGen] policy: MAILBOX generation=%d; disabled mode retains original swapchain and native presentation", int(config::framegenAllowMailbox));
    RTX_INFO("[FrameGenAdaptive] policy: enabled=%d sourceAdmission=unlimited probe=%.2f s trial=%.2f s cooldown=%.2f s requiredTotalGain=%.1f%%; compares native plus generated submissions against baseline",
        int(adaptiveEnabled()), double(config::framegenProbeNs)/1e9,
        double(config::framegenTrialNs)/1e9, double(config::framegenCooldownNs)/1e9,
        100*(config::framegenMinSubmitGain-1));
    RTX_INFO("[FrameGen] timing: minSource=%.2f ms historyGap=%.2f ms gpuWait=%.2f ms acquireWait=%.2f ms extraImages=%u",
        double(config::framegenMinSourceIntervalNs)/1e6, double(historyGapNs())/1e6,
        double(config::framegenGpuWaitNs)/1e6, double(config::framegenAcquireWaitNs)/1e6, config::framegenExtraImages);
}
}
