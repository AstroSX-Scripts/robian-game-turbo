// Vulkan motion blur pass.
#include "vulkan_internal.h"

namespace virtual_blur {
namespace vulkan_effects {
static void recordBlur(BlurChain& s, VkCommandBuffer cmd, VkImage image, bool blurred, float strength, bool correct) {
    auto& a = s.device->api;
    if (!s.initialized)
        initializeLayouts(
            a, cmd,
            {s.frames[0].handle, s.frames[1].handle, s.raw.handle, s.flow.handle, s.guide.handle, s.output.handle});
    const VkImage current = s.frames[s.write].handle, full = s.raw.handle ? s.raw.handle : current;
    // Retain the raw image; a processed output never becomes the next history frame.
    copyOut(s, cmd, image, full);
    if (s.raw.handle) {
        VkImageBlit smaller{};
        smaller.srcSubresource = smaller.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        smaller.srcOffsets[1] = {int32_t(s.extent.width), int32_t(s.extent.height), 1};
        smaller.dstOffsets[1] = {int32_t(s.historyExtent.width), int32_t(s.historyExtent.height), 1};
        barrier(a, cmd, current, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_WRITE_BIT);
        a.CmdBlitImage(cmd, s.raw.handle, VK_IMAGE_LAYOUT_GENERAL, current, VK_IMAGE_LAYOUT_GENERAL, 1, &smaller,
                       VK_FILTER_LINEAR);
        barrier(a, cmd, current, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_READ_BIT);
    }
    if (!blurred && !correct) {
        keepImage(s, cmd, image);
        return;
    }
    if (blurred)
        for (unsigned stage = 0; stage < 3u; ++stage) {
            const float constants[] = {float(stage == 2 ? s.extent.width : s.historyExtent.width),
                                       float(stage == 2 ? s.extent.height : s.historyExtent.height),
                                       strength,
                                       s.options.debug ? 1.f : 0.f,
                                       float(s.extent.width) / s.historyExtent.width,
                                       float(s.extent.height) / s.historyExtent.height};
            a.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.layout, 0, 1,
                                    &s.sets[s.write + (stage == 2 ? 2 : 0)], 0, nullptr);
            a.CmdPushConstants(cmd, s.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), constants);
            const VkImage out = stage == 0 ? s.guide.handle : stage == 1 ? s.flow.handle : s.output.handle;
            barrier(a, cmd, out, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_WRITE_BIT);
            a.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipelines[stage]);
            const uint32_t w = stage == 0 ? 1 : stage == 1 ? (s.historyExtent.width + 15) / 16 : s.extent.width;
            const uint32_t h = stage == 0 ? 1 : stage == 1 ? (s.historyExtent.height + 15) / 16 : s.extent.height;
            a.CmdDispatch(cmd, (w + 7) / 8, (h + 7) / 8, 1);
            barrier(a, cmd, out, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    stage == 2 ? VK_ACCESS_TRANSFER_READ_BIT : VK_ACCESS_SHADER_READ_BIT);
        }
    else {
        // No blur this frame: the color pass works on a full-size copy.
        VkImageCopy whole{};
        whole.srcSubresource = whole.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        whole.extent = {s.extent.width, s.extent.height, 1};
        barrier(a, cmd, s.output.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_ACCESS_TRANSFER_WRITE_BIT);
        a.CmdCopyImage(cmd, full, VK_IMAGE_LAYOUT_GENERAL, s.output.handle, VK_IMAGE_LAYOUT_GENERAL, 1, &whole);
    }
    if (correct) s.color.record(s, cmd, s.output, s.options);
    copyIn(s, cmd, s.output.handle, image);
}
// |correct|: the frame's colors are also corrected here, when |ready| is set.
VkResult blurFrame(VkQueue queue, const VkPresentInfoKHR& info, bool correct, VkSemaphore& ready) {
    auto s = findEffect(queue, info.pSwapchains[0], &Swapchain::blur);
    if (!s) return VK_SUCCESS;
    std::lock_guard<std::mutex> lock(s->mutex);
    const Settings options = settings();
    if ((s->prepared || s->failed) && (s->options.scale != options.scale || s->options.memoryMb != options.memoryMb)) {
        if (!s->idle()) return VK_SUCCESS;
        s->releaseResources();
        s->failed = false;
    }
    s->options = options;
    if (!prepareEffect(*s, "VirtualMotionBlur", "motion blur")) return VK_SUCCESS;
    const uint64_t now = nowNs(), delta = now - s->last;
    const bool blurred = s->history && s->generation == configGeneration() && delta > 0 &&
                         delta <= uint64_t(options.timeoutMs) * 1000000;
    const float strength =
        options.strength * std::clamp(options.exposureMs * 1000000.f / float(delta ? delta : 16666667), 0.1f, 2.f);
    const VkResult status = submitEffect(
        *s, queue, info, ready, "VirtualMotionBlur",
        [&](VkCommandBuffer cmd, VkImage image) { recordBlur(*s, cmd, image, blurred, strength, correct); });
    s->history = ready != VK_NULL_HANDLE;
    if (!ready) return status;
    s->last = now;
    s->generation = configGeneration();
    s->write = 1 - s->write;
    if (blurred && !s->announced && options.blurLog) {
        s->announced = true;
        __android_log_print(ANDROID_LOG_INFO, "VirtualMotionBlur", "Vulkan active %ux%u", s->extent.width,
                            s->extent.height);
    }
    return status;
}
}  // namespace vulkan_effects
}  // namespace virtual_blur
