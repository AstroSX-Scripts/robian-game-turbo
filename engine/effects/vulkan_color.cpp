// Vulkan color correction pass.
#include "vulkan_internal.h"

namespace virtual_blur {
namespace vulkan_effects {
VkResult colorFrame(VkQueue queue, const VkPresentInfoKHR& info, VkSemaphore& ready) {
    auto c = findEffect(queue, info.pSwapchains[0], &Swapchain::color);
    if (!c) return VK_SUCCESS;
    std::lock_guard<std::mutex> lock(c->mutex);
    if (!prepareEffect(*c, "VirtualRender", "color correction")) return VK_SUCCESS;
    return submitEffect(*c, queue, info, ready, "VirtualRender", [&](VkCommandBuffer cmd, VkImage image) {
        if (!c->initialized) initializeLayouts(c->device->api, cmd, {c->frame.handle});
        copyOut(*c, cmd, image, c->frame.handle);
        c->unit.record(*c, cmd, c->frame, settings());
        copyIn(*c, cmd, c->frame.handle, image);
    });
}
}  // namespace vulkan_effects
}  // namespace virtual_blur
