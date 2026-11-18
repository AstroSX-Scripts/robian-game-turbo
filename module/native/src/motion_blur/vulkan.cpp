#include "vulkan_state.h"
#include "../settings.h"
#include "../log.h"

namespace rtx::blur {
bool availableVulkan(const fg::State &s) { return motionBlurEnabled() && s.blurAllowed && (!s.blur || !s.blur->failed); }
void beginVulkan(fg::State &s) {
    if (s.blur) { s.blur->pending = s.blur->committed; s.blur->recorded = false; }
}
void discardVulkan(fg::State &s) { beginVulkan(s); }
void commitVulkan(fg::State &s) {
    if (!s.blur) return;
    auto &v = *s.blur; v.committed = v.pending;
    if (v.recorded && !v.announced) {
        v.announced = true;
        RTX_INFO("[MotionBlur.Vulkan] active strength=%.2f extent=%ux%u; image-based directional 9-tap blur before overlay, no generated FPS", settings().motionBlurStrength, s.extent.width, s.extent.height);
    }
}
namespace {
void barrier(fg::State &s, VkCommandBuffer command, VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags destination) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; b.oldLayout = from; b.newLayout = to;
    b.srcAccessMask = from == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = destination; b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    s.device->api.CmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}
}
bool drawVulkan(fg::State &s, VkCommandBuffer command, VkImage image, VkImageLayout layout) {
    if (!availableVulkan(s)) return false;
    if (!s.blur) {
        s.blur = std::make_shared<Vulkan>(); s.blur->device = s.device;
        s.blur->failed = !initializeVulkan(s, *s.blur);
        if (s.blur->failed) RTX_WARN("[MotionBlur.Vulkan] setup failed; unmodified presentation retained");
    }
    auto &v = *s.blur;
    if (v.failed) return false;
    auto &h = v.pending; auto &a = s.device->api;
    if (!h.initialized) {
        for (auto raw : {v.frames[0], v.frames[1], v.flow, v.output})
            barrier(s, command, raw.handle, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
        h.initialized = true;
    }
    uint64_t now = fg::nowNs();
    if (h.last && now - h.last > 250000000ull) h.valid = false;
    h.last = now;
    barrier(s, command, image, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT);
    barrier(s, command, v.frames[h.write].handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageBlit copy{}; copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.srcOffsets[1] = copy.dstOffsets[1] = {int32_t(s.extent.width), int32_t(s.extent.height), 1};
    a.CmdBlitImage(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, v.frames[h.write].handle, VK_IMAGE_LAYOUT_GENERAL, 1, &copy, VK_FILTER_NEAREST);
    barrier(s, command, v.frames[h.write].handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_READ_BIT);
    if (h.valid) {
        barrier(s, command, v.flow.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_WRITE_BIT);
        a.CmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, v.layout, 0, 1, &v.sets[h.write], 0, nullptr);
        float params[] = {float(s.extent.width), float(s.extent.height), settings().motionBlurStrength, float(settings().motionBlurDebug)};
        a.CmdPushConstants(command, v.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(params), params);
        a.CmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, v.motion);
        a.CmdDispatch(command, (v.grid.width + 7) / 8, (v.grid.height + 7) / 8, 1);
        barrier(s, command, v.flow.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_READ_BIT);
        barrier(s, command, v.output.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_WRITE_BIT);
        a.CmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, v.resolve);
        a.CmdDispatch(command, (s.extent.width + 7) / 8, (s.extent.height + 7) / 8, 1);
        barrier(s, command, v.output.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_READ_BIT);
        barrier(s, command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT);
        a.CmdBlitImage(command, v.output.handle, VK_IMAGE_LAYOUT_GENERAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy, VK_FILTER_NEAREST);
        barrier(s, command, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, 0);
        v.recorded = true;
    } else barrier(s, command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, 0);
    h.write = 1 - h.write; h.valid = true;
    return true;
}
}
