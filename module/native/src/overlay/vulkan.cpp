#include "vulkan.h"
#include "counter.h"
#include "../framegen/state.h"
#include "../settings.h"
#include "../fps_limiter.h"
#include "../log.h"
#include "../motion_blur/vulkan.h"
#include "../presentation/vulkan.h"
#include <cstring>

namespace rtx::overlay {
struct Vulkan {
    struct Upload { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; void *mapped = nullptr; uint64_t revision = 0; };
    Counter counter;
    Upload generation, native;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool pending = false, failed = false, generationReady = false, announced = false;
    bool hudReady = false, hudFailed = false;
    std::vector<VkSemaphore> ready;
    std::vector<uint64_t> epochs;
};
bool supports(VkFormat f) {
    return f == VK_FORMAT_R8G8B8A8_UNORM || f == VK_FORMAT_R8G8B8A8_SRGB ||
        f == VK_FORMAT_B8G8R8A8_UNORM || f == VK_FORMAT_B8G8R8A8_SRGB;
}
bool prepareSurface(fg::Device &d, const VkSwapchainCreateInfoKHR &info, VkSwapchainCreateInfoKHR &tuned,
                    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR capabilities, PFN_vkGetPhysicalDeviceFormatProperties format) {
    if ((!settings().fpsOverlay && !motionBlurEnabled()) || info.pNext || info.flags || info.imageArrayLayers != 1 ||
        !info.imageExtent.width || !info.imageExtent.height || !supports(info.imageFormat) ||
        info.imageColorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR ||
        (info.presentMode != VK_PRESENT_MODE_MAILBOX_KHR && info.presentMode != VK_PRESENT_MODE_IMMEDIATE_KHR &&
         info.presentMode != VK_PRESENT_MODE_FIFO_KHR && info.presentMode != VK_PRESENT_MODE_FIFO_RELAXED_KHR)) return false;
    if (info.imageSharingMode == VK_SHARING_MODE_CONCURRENT) {
        bool shared = false;
        if (!info.pQueueFamilyIndices) return false;
        for (uint32_t i = 0; i < info.queueFamilyIndexCount; ++i) shared |= info.pQueueFamilyIndices[i] == d.family;
        if (!shared) return false;
    }
    VkSurfaceCapabilitiesKHR caps{};
    if (capabilities(d.physical, info.surface, &caps) != VK_SUCCESS || !(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return false;
    bool blurSupported = blur::supportsVulkan(d, info, format) && (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    if (!settings().fpsOverlay && !blurSupported) { RTX_WARN("[MotionBlur.Vulkan] surface bypass: unsupported format, extent or transfer usage"); return false; }
    tuned = info; tuned.imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (blurSupported) { tuned.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT; tuned.clipped = VK_FALSE; }
    return true;
}
namespace {
bool allocate(fg::State &s, Vulkan::Upload &upload) {
    auto &d = *s.device; auto &a = d.api;
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = s.overlay->counter.pixels.size(); ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT; ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (a.CreateBuffer(d.handle, &ci, nullptr, &upload.buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements req{}; a.GetBufferMemoryRequirements(d.handle, upload.buffer, &req);
    uint32_t type = UINT32_MAX;
    auto flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t i = 0; i < d.memory.memoryTypeCount; ++i)
        if ((req.memoryTypeBits & (1u << i)) && (d.memory.memoryTypes[i].propertyFlags & flags) == flags) { type = i; break; }
    if (type == UINT32_MAX) return false;
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = req.size; allocation.memoryTypeIndex = type;
    return a.AllocateMemory(d.handle, &allocation, nullptr, &upload.memory) == VK_SUCCESS &&
        a.BindBufferMemory(d.handle, upload.buffer, upload.memory, 0) == VK_SUCCESS &&
        a.MapMemory(d.handle, upload.memory, 0, VK_WHOLE_SIZE, 0, &upload.mapped) == VK_SUCCESS;
}
bool ensure(fg::State &s) {
    bool hud = settings().fpsOverlay && s.overlayAllowed && supports(s.format);
    if (!hud && !blur::availableVulkan(s)) return false;
    if (!s.overlay) s.overlay = std::make_shared<Vulkan>();
    auto &h = *s.overlay;
    if (h.failed) return false;
    if (hud && !h.hudReady && !h.hudFailed) {
        h.counter.initialize(s.extent.width, s.extent.height);
        h.hudReady = s.device->api.CmdCopyBufferToImage && allocate(s, h.generation) && allocate(s, h.native);
        h.hudFailed = !h.hudReady;
        if (h.hudFailed) RTX_WARN("[FPSOverlay.Vulkan] upload allocation failed; overlay disabled");
        else RTX_INFO("[FPSOverlay.Vulkan] resources ready %ux%u; measured native/generated/total submissions per second", h.counter.width, h.counter.height);
    }
    return h.hudReady || blur::availableVulkan(s);
}
void update(fg::State &s, Vulkan::Upload &upload) {
    auto &h = *s.overlay; h.counter.update(fg::nowNs(), s.nativePresents, s.generatedPresents);
    if (upload.revision != h.counter.revision) {
        h.counter.copy(upload.mapped, s.format == VK_FORMAT_B8G8R8A8_UNORM || s.format == VK_FORMAT_B8G8R8A8_SRGB);
        upload.revision = h.counter.revision;
    }
}
void draw(fg::State &s, VkCommandBuffer command, VkImage image, VkImageLayout layout, VkBuffer buffer) {
    auto &a = s.device->api; auto &h = *s.overlay;
    VkBufferMemoryBarrier upload{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    upload.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT; upload.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    upload.srcQueueFamilyIndex = upload.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    upload.buffer = buffer; upload.size = VK_WHOLE_SIZE;
    VkImageMemoryBarrier imageBarrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    imageBarrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    imageBarrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    imageBarrier.oldLayout = layout; imageBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    imageBarrier.srcQueueFamilyIndex = imageBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    imageBarrier.image = image; imageBarrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    a.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &upload, 1, &imageBarrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {h.counter.width, h.counter.height, 1};
    a.CmdCopyBufferToImage(command, buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    imageBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; imageBarrier.dstAccessMask = 0;
    imageBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; imageBarrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    a.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
        0, 0, nullptr, 0, nullptr, 1, &imageBarrier);
    if (!h.announced) { h.announced = true; RTX_INFO("[FPSOverlay.Vulkan] drawing SUBMIT/S overlay; game counter unchanged; not displayed FPS"); }
}
bool nativeResources(fg::State &s) {
    auto &h = *s.overlay; auto &d = *s.device; auto &a = d.api;
    if (h.command) return true;
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pool.queueFamilyIndex = d.family;
    if (a.CreateCommandPool(d.handle, &pool, nullptr, &h.pool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cb.commandPool = h.pool; cb.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cb.commandBufferCount = 1;
    if (a.AllocateCommandBuffers(d.handle, &cb, &h.command) != VK_SUCCESS) return false;
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (a.CreateFence(d.handle, &fence, nullptr, &h.fence) != VK_SUCCESS) return false;
    h.ready.resize(s.images.size()); h.epochs.resize(s.images.size());
    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (auto &ready : h.ready) if (a.CreateSemaphore(d.handle, &semaphore, nullptr, &ready) != VK_SUCCESS) return false;
    return true;
}
}
bool prepareVulkan(fg::State &s) {
    if (!ensure(s) || !s.overlay->hudReady) return false;
    update(s, s.overlay->generation); s.overlay->generationReady = true;
    return true;
}
bool drawVulkan(fg::State &s, VkImage image, VkImageLayout layout) {
    bool blurred = blur::drawVulkan(s, s.command, image, layout);
    if (blurred) layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    if (!s.overlay || s.overlay->failed || !s.overlay->generationReady) return blurred;
    draw(s, s.command, image, layout, s.overlay->generation.buffer);
    return true;
}
VkResult presentVulkan(fg::State &s, VkQueue queue, const VkPresentInfoKHR *info, PFN_vkQueuePresentKHR original) {
    auto pass = [&] { paceFrame(); return display::presentVulkan(s,queue,info,original,display::Kind::Native); };
    if (!ensure(s)) return pass();
    auto &h = *s.overlay; auto &d = *s.device; auto &a = d.api;
    if (!nativeResources(s)) { h.failed = true; RTX_WARN("[Presentation.Vulkan] effect/overlay native command setup failed; native presentation retained"); return pass(); }
    if (h.pending && a.WaitForFences(d.handle, 1, &h.fence, VK_TRUE, 0) != VK_SUCCESS) return pass();
    h.pending = false;
    s.queue = queue;
    uint32_t image = info->pImageIndices[0];
    fg::drainRetired(d, s.surface, h.epochs[image]);
    if (h.hudReady) update(s, h.native);
    VkResult result = a.ResetCommandPool(d.handle, h.pool, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (result == VK_SUCCESS) result = a.BeginCommandBuffer(h.command, &begin);
    if (result == VK_SUCCESS) {
        blur::beginVulkan(s);
        bool blurred = blur::drawVulkan(s, h.command, s.images[image], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        if (h.hudReady) draw(s, h.command, s.images[image], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, h.native.buffer);
        if (!blurred && !h.hudReady) { blur::discardVulkan(s); return pass(); }
        result = a.EndCommandBuffer(h.command);
    }
    if (result == VK_SUCCESS) result = a.ResetFences(d.handle, 1, &h.fence);
    if (result != VK_SUCCESS) { h.failed = true; RTX_WARN("[Presentation.Vulkan] effect/overlay command preparation failed result=%d; native presentation retained", result); return pass(); }
    std::vector<VkPipelineStageFlags> stages(info->waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = info->waitSemaphoreCount; submit.pWaitSemaphores = info->pWaitSemaphores; submit.pWaitDstStageMask = stages.data();
    submit.commandBufferCount = 1; submit.pCommandBuffers = &h.command;
    submit.signalSemaphoreCount = 1; submit.pSignalSemaphores = &h.ready[image];
    result = a.QueueSubmit(queue, 1, &submit, h.fence);
    if (result != VK_SUCCESS) {
        h.failed = true; RTX_ERROR("[Presentation.Vulkan] effect/overlay submit failed result=%d", result);
        if (info->pResults) info->pResults[0] = result;
        return result;
    }
    h.pending = true;
    blur::commitVulkan(s);
    { std::lock_guard<std::mutex> lock(d.retirementMutex); h.epochs[image] = d.retirementEpoch; }
    VkPresentInfoKHR present = *info; present.waitSemaphoreCount = 1; present.pWaitSemaphores = &h.ready[image];
    paceFrame(); return display::presentVulkan(s,queue,&present,original,display::Kind::Native);
}
void releaseVulkan(fg::State &s) {
    if (!s.overlay) return;
    auto &h = *s.overlay; auto &d = *s.device; auto &a = d.api;
    if (h.pending) a.WaitForFences(d.handle, 1, &h.fence, VK_TRUE, UINT64_MAX);
    if (h.pool) a.DestroyCommandPool(d.handle, h.pool, nullptr);
    if (h.fence) a.DestroyFence(d.handle, h.fence, nullptr);
    for (auto *u : {&h.generation, &h.native}) {
        if (u->mapped) a.UnmapMemory(d.handle, u->memory);
        if (u->buffer) a.DestroyBuffer(d.handle, u->buffer, nullptr);
        if (u->memory) a.FreeMemory(d.handle, u->memory, nullptr);
    }
    { std::lock_guard<std::mutex> lock(d.retirementMutex);
      uint64_t epoch = ++d.retirementEpoch;
      for (auto semaphore : h.ready) if (semaphore) d.retired.push_back({s.surface, epoch, semaphore}); }
    s.overlay.reset();
}
}
