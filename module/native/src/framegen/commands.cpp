#include "state.h"
#include "lsfg/runtime.h"
#include "null_fg/vulkan.h"
#include "overlay/vulkan.h"
#include "motion_blur/vulkan.h"
#include "log.h"
#include <chrono>

namespace rtx::fg {
uint64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
namespace {
void barrier(State &s, VkImage image, VkImageLayout oldLayout, VkImageLayout layout,
             VkAccessFlags source, VkAccessFlags destination, uint32_t levels = 1) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = source; b.dstAccessMask = destination;
    b.oldLayout = oldLayout; b.newLayout = layout;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    s.device->api.CmdPipelineBarrier(s.command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}
void transition(State &s, Image &image, VkImageLayout layout, VkAccessFlags destination) {
    VkAccessFlags source = 0;
    switch (image.layout) {
        case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: source = VK_ACCESS_TRANSFER_WRITE_BIT; break;
        case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL: source = VK_ACCESS_TRANSFER_READ_BIT; break;
        case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: source = VK_ACCESS_SHADER_READ_BIT; break;
        case VK_IMAGE_LAYOUT_GENERAL: source = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT; break;
        default: break;
    }
    barrier(s, image.handle, image.layout, layout, source, destination, image.mipLevels);
    image.layout = layout;
}
void descriptors(State &s) {
    VkDescriptorImageInfo images[] = {
        {s.sampler, s.frames[1-s.writeIndex].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {s.sampler, s.frames[s.writeIndex].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {VK_NULL_HANDLE, s.motion.view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, s.generated.view, VK_IMAGE_LAYOUT_GENERAL}
    };
    VkWriteDescriptorSet writes[4]{};
    for (uint32_t i = 0; i < 4; ++i) {
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = s.descriptorSet; writes[i].dstBinding = i; writes[i].descriptorCount = 1;
        writes[i].descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes[i].pImageInfo = &images[i];
    }
    s.device->api.UpdateDescriptorSets(s.device->handle, 4, writes, 0, nullptr);
}
}
VkResult record(State &s, uint32_t source, const std::vector<uint32_t> &extras) {
    auto &a = s.device->api;
    s.recordFallback = false;
    VkImageLayout saved[] = {s.frames[0].layout, s.frames[1].layout, s.generated.layout};
    VkResult result = a.ResetCommandPool(s.device->handle, s.commandPool, 0);
    if (result != VK_SUCCESS) return result;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    result = a.BeginCommandBuffer(s.command, &begin);
    if (result != VK_SUCCESS) return result;
    blur::beginVulkan(s);
    overlay::prepareVulkan(s);
    s.recordedQueries = s.queries ? (extras.empty() ? 2 : 3 + 2 * uint32_t(extras.size())) : 0;
    auto timestamp = [&](uint32_t index) {
        if (s.queries) a.CmdWriteTimestamp(s.command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.queries, index);
    };
    if (s.queries) a.CmdResetQueryPool(s.command, s.queries, 0, maxTimestampQueries);
    timestamp(0);
    auto &current = s.frames[s.writeIndex];
    barrier(s, s.images[source], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    auto capture = [&](Image &target) {
    transition(s, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT);
    if (s.workExtent.width == s.extent.width && s.workExtent.height == s.extent.height) {
        VkImageCopy copy{};
        copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.extent = {s.extent.width, s.extent.height, 1};
        a.CmdCopyImage(s.command, s.images[source], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            target.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    } else {
        VkImageBlit capture{};
        capture.srcSubresource = capture.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        capture.srcOffsets[1] = {int32_t(s.extent.width), int32_t(s.extent.height), 1};
        capture.dstOffsets[1] = {int32_t(s.workExtent.width), int32_t(s.workExtent.height), 1};
        a.CmdBlitImage(s.command, s.images[source], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            target.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &capture, s.linearSampling ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    }
    };
    capture(current);
    if (s.lsfg && !s.history) capture(s.frames[1 - s.writeIndex]);
    transition(s, current, s.lsfg ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_READ_BIT);
    if (s.lsfg && !s.history) transition(s, s.frames[1 - s.writeIndex], VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_READ_BIT);
    if (s.nullfg) nullfg::prepare(s);
    timestamp(1);
    auto drain = [&]() {
        blur::discardVulkan(s);
        s.disabled = true; s.recordFallback = true; s.recordedQueries = 0;
        s.frames[0].layout = saved[0]; s.frames[1].layout = saved[1]; s.generated.layout = saved[2];
        VkResult status = a.ResetCommandPool(s.device->handle, s.commandPool, 0);
        if (status != VK_SUCCESS) return status;
        status = a.BeginCommandBuffer(s.command, &begin);
        if (status != VK_SUCCESS) return status;
        barrier(s, s.images[source], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        VkImageCopy copy{};
        copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.extent = {s.extent.width, s.extent.height, 1};
        for (auto extra : extras) {
            barrier(s, s.images[extra], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
            a.CmdCopyImage(s.command, s.images[source], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                s.images[extra], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
            barrier(s, s.images[extra], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT, 0);
        }
        barrier(s, s.images[source], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_READ_BIT, 0);
        RTX_WARN("[LSFG] command graph bypassed; acquired images drained with native copies, generation disabled");
        return a.EndCommandBuffer(s.command);
    };
    if (s.lsfg && !lsfg::prepareRuntime(s)) return drain();
    if (!extras.empty()) {
        struct Push { VkExtent2D extent; float phase; float padding; } push{s.workExtent, 0.5f, 0};
        if (s.nullfg) nullfg::motion(s);
        else if (!s.lsfg) {
        descriptors(s);
        transition(s, s.motion, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_WRITE_BIT);
        a.CmdBindDescriptorSets(s.command, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipelineLayout, 0, 1, &s.descriptorSet, 0, nullptr);
        static_assert(sizeof(Push) == 16);
        a.CmdPushConstants(s.command, s.pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        a.CmdBindPipeline(s.command, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipelines[0]);
        a.CmdDispatch(s.command, (s.workExtent.width+127)/128, (s.workExtent.height+127)/128, 1);
        transition(s, s.motion, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_READ_BIT);
        }
        timestamp(2);
        for (uint32_t i = 0; i < extras.size(); ++i) {
            transition(s, s.generated, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_WRITE_BIT);
            if (s.nullfg) nullfg::generate(s);
            else if (s.lsfg) {
                if (!lsfg::generateRuntime(s, i, uint32_t(extras.size()))) return drain();
            } else {
            push.phase = float(i + 1) / float(extras.size() + 1);
            a.CmdPushConstants(s.command, s.pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
            a.CmdBindPipeline(s.command, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipelines[1]);
            a.CmdDispatch(s.command, (s.workExtent.width+7)/8, (s.workExtent.height+7)/8, 1);
            }
            transition(s, s.generated, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT);
            timestamp(3 + 2*i);
            barrier(s, s.images[extras[i]], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
            VkImageBlit blit{};
            blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            blit.srcOffsets[1] = {int32_t(s.workExtent.width), int32_t(s.workExtent.height), 1};
            blit.dstOffsets[1] = {int32_t(s.extent.width), int32_t(s.extent.height), 1};
            if (s.nullfg && s.format == VK_FORMAT_R8G8B8A8_UNORM) {
                VkImageCopy copy{}; copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                copy.extent = {s.extent.width, s.extent.height, 1};
                a.CmdCopyImage(s.command, s.generated.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    s.images[extras[i]], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
            } else a.CmdBlitImage(s.command, s.generated.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                s.images[extras[i]], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, s.outputLinearBlit ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
            barrier(s, s.images[extras[i]], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT, 0);
            timestamp(4 + 2*i);
        }
    }
    for (auto extra : extras) overlay::drawVulkan(s, s.images[extra], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    if (!overlay::drawVulkan(s, s.images[source], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL))
        barrier(s, s.images[source], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_READ_BIT, 0);
    return a.EndCommandBuffer(s.command);
}
}
