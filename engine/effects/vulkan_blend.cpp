// Vulkan frame blending pass.
#include "vulkan_internal.h"

namespace virtual_blur {
namespace vulkan_effects {
static void recordBlend(BlendChain& b, VkCommandBuffer cmd, VkImage image, float weight) {
    auto& a = b.device->api;
    if (!b.initialized) initializeLayouts(a, cmd, {b.source.handle, b.history.handle, b.output.handle});
    copyOut(b, cmd, image, b.source.handle);
    // The previous frame's blend is read here; its output copy must be done.
    barrier(a, cmd, b.history.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    barrier(a, cmd, b.output.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_WRITE_BIT);
    const float constants[4] = {weight, float(b.extent.width), float(b.extent.height), 0.f};
    a.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, b.pipeline);
    a.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, b.layout, 0, 1, &b.set, 0, nullptr);
    a.CmdPushConstants(cmd, b.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), constants);
    a.CmdDispatch(cmd, (b.extent.width + 7) / 8, (b.extent.height + 7) / 8, 1);
    // Starting over: the frame is shown as it is.
    if (weight >= 1.f) {
        keepImage(b, cmd, image);
        return;
    }
    barrier(a, cmd, b.output.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_READ_BIT);
    copyIn(b, cmd, b.output.handle, image);
}
VkResult blendFrame(VkQueue queue, const VkPresentInfoKHR& info, VkSemaphore& ready) {
    const Settings options = settings();
    if (options.frameBlend <= 0.f || options.displayHz <= 0.f) return VK_SUCCESS;
    auto b = findEffect(queue, info.pSwapchains[0], &Swapchain::blend);
    if (!b) return VK_SUCCESS;
    std::lock_guard<std::mutex> lock(b->mutex);
    if (!prepareEffect(*b, "VirtualFrameBlend", "frame blending")) return VK_SUCCESS;
    const uint64_t now = nowNs();
    float weight = frameBlendWeight(options, b->last ? int64_t(now - b->last) : 0);
    // A settings change starts over.
    if (!b->valid || b->version != configGeneration()) weight = 1.f;
    const VkResult status =
        submitEffect(*b, queue, info, ready, "VirtualFrameBlend",
                     [&](VkCommandBuffer cmd, VkImage image) { recordBlend(*b, cmd, image, weight); });
    b->valid = ready != VK_NULL_HANDLE;
    if (!ready) return status;
    b->last = now;
    b->version = configGeneration();
    if (!b->announced && weight < 1.f) {
        b->announced = true;
        __android_log_print(ANDROID_LOG_INFO, "VirtualFrameBlend", "Vulkan active %ux%u to %.0f Hz, shutter %.0f%%",
                            b->extent.width, b->extent.height, options.displayHz, options.frameBlend * 100.f);
    }
    return status;
}
}  // namespace vulkan_effects
}  // namespace virtual_blur
