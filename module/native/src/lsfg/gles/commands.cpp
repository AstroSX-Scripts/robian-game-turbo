#include "state.h"
#include "../runtime.h"
#include "../../log.h"
#include <unistd.h>

namespace rtx::lsfg::gles {
namespace {
void barrier(fg::State &s, VkImage image, VkImageLayout before, VkImageLayout after,
             VkAccessFlags source, VkAccessFlags destination, uint32_t from = VK_QUEUE_FAMILY_IGNORED, uint32_t to = VK_QUEUE_FAMILY_IGNORED) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = source; b.dstAccessMask = destination; b.oldLayout = before; b.newLayout = after;
    b.srcQueueFamilyIndex = from; b.dstQueueFamilyIndex = to;
    b.image = image; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    s.device->api.CmdPipelineBarrier(s.command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        0, 0, nullptr, 0, nullptr, 1, &b);
}
void transition(fg::State &s, fg::Image &image, VkImageLayout layout, VkAccessFlags access) {
    VkAccessFlags source = image.layout == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barrier(s, image.handle, image.layout, layout, source, access);
    image.layout = layout;
}
bool importFd(Gpu &gpu, VkSemaphore semaphore, int &descriptor) {
    VkImportSemaphoreFdInfoKHR info{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR};
    info.semaphore = semaphore; info.flags = VK_SEMAPHORE_IMPORT_TEMPORARY_BIT;
    info.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT; info.fd = descriptor;
    VkResult result = gpu.ImportFd(gpu.frame.device->handle, &info);
    if (result == VK_SUCCESS) { descriptor = -1; return true; }
    RTX_WARN("[LSFG.EGL] Vulkan sync-fd import failed: %d", int(result));
    return false;
}
}
bool Gpu::record(SharedImage &input, SharedImage &output, uint32_t count) {
    auto &s = frame; auto &a = s.device->api;
    if (a.ResetCommandPool(s.device->handle, s.commandPool, 0) != VK_SUCCESS) return false;
    auto begin = [&](unsigned index) {
        s.command = commands.at(index);
        VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        return a.BeginCommandBuffer(s.command, &info) == VK_SUCCESS;
    };
    if (!begin(0)) return false;
    uint32_t family = s.device->family;
    barrier(s, input.vk.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0, VK_ACCESS_TRANSFER_READ_BIT,
        VK_QUEUE_FAMILY_FOREIGN_EXT, family);
    VkImageCopy copy{};
    copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.extent = {s.extent.width, s.extent.height, 1};
    auto capture = [&](fg::Image &image) {
        transition(s, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT);
        a.CmdCopyImage(s.command, input.vk.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        transition(s, image, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_READ_BIT);
    };
    capture(s.frames[s.writeIndex]);
    if (!s.history) capture(s.frames[1 - s.writeIndex]);
    barrier(s, input.vk.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_READ_BIT, 0,
        family, VK_QUEUE_FAMILY_FOREIGN_EXT);
    if (!prepareRuntime(s) || a.EndCommandBuffer(s.command) != VK_SUCCESS) return false;
    for (uint32_t i = 0; i < count; ++i) {
        if (!begin(i + 1)) return false;
        transition(s, s.generated, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_WRITE_BIT);
        if (!generateRuntime(s, i, count)) return false;
        transition(s, s.generated, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT);
        barrier(s, output.vk.handle, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_QUEUE_FAMILY_FOREIGN_EXT, family);
        a.CmdCopyImage(s.command, s.generated.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            output.vk.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        barrier(s, output.vk.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_WRITE_BIT, 0,
            family, VK_QUEUE_FAMILY_FOREIGN_EXT);
        if (a.EndCommandBuffer(s.command) != VK_SUCCESS) return false;
    }
    return true;
}
bool Gpu::submitCapture(int &descriptor, bool captureOnly) {
    auto &s = frame; auto &a = s.device->api;
    if (!importFd(*this, capture, descriptor) || a.ResetFences(s.device->handle, 1, &s.fence) != VK_SUCCESS) return false;
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = 1; submit.pWaitSemaphores = &capture; submit.pWaitDstStageMask = &stage;
    submit.commandBufferCount = 1; submit.pCommandBuffers = &commands[0];
    VkResult result = a.QueueSubmit(s.queue, 1, &submit, captureOnly ? s.fence : VK_NULL_HANDLE);
    if (result != VK_SUCCESS) RTX_WARN("[LSFG.EGL] capture submission failed: %d", int(result));
    return result == VK_SUCCESS;
}
bool Gpu::submitOutput(uint32_t pass, uint32_t count, int &waitFd, int &readyFd) {
    auto &s = frame;
    bool wait = waitFd >= 0;
    if (wait && !importFd(*this, readWaits.at(pass), waitFd)) return false;
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    if (wait) { submit.waitSemaphoreCount = 1; submit.pWaitSemaphores = &readWaits[pass]; submit.pWaitDstStageMask = &stage; }
    submit.commandBufferCount = 1; submit.pCommandBuffers = &commands[pass + 1];
    submit.signalSemaphoreCount = 1; submit.pSignalSemaphores = &outputs[pass];
    VkResult result = s.device->api.QueueSubmit(s.queue, 1, &submit, pass + 1 == count ? s.fence : VK_NULL_HANDLE);
    if (result != VK_SUCCESS) { RTX_WARN("[LSFG.EGL] generation submission failed: %d", int(result)); return false; }
    VkSemaphoreGetFdInfoKHR info{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR};
    info.semaphore = outputs[pass]; info.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
    result = ExportFd(s.device->handle, &info, &readyFd);
    if (result != VK_SUCCESS) { RTX_WARN("[LSFG.EGL] Vulkan sync-fd export failed: %d", int(result)); return false; }
    return true;
}
}
