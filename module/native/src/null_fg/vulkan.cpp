#include "vulkan.h"
#include "../framegen/state.h"
#include "../log.h"
#include "../settings.h"
#include "null_fg_shaders.h"
#include <algorithm>

namespace rtx::nullfg {
struct Vulkan {
    std::shared_ptr<fg::Device> device;
    fg::Image forward, backward;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptors = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline motion = VK_NULL_HANDLE, resolve = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkExtent2D grid{};
    bool blending = false;
    ~Vulkan() {
        auto &a = device->api; auto d = device->handle;
        if (motion) a.DestroyPipeline(d, motion, nullptr);
        if (resolve) a.DestroyPipeline(d, resolve, nullptr);
        if (layout) a.DestroyPipelineLayout(d, layout, nullptr);
        if (pool) a.DestroyDescriptorPool(d, pool, nullptr);
        if (descriptors) a.DestroyDescriptorSetLayout(d, descriptors, nullptr);
        if (sampler) a.DestroySampler(d, sampler, nullptr);
        for (auto image : {forward, backward}) {
            if (image.view) a.DestroyImageView(d, image.view, nullptr);
            if (image.handle) a.DestroyImage(d, image.handle, nullptr);
            if (image.memory) a.FreeMemory(d, image.memory, nullptr);
        }
    }
};
namespace {
bool pipeline(Vulkan &v, const uint32_t *code, size_t size, VkPipeline &out) {
    auto &a = v.device->api; auto d = v.device->handle;
    VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; module.codeSize = size; module.pCode = code;
    VkShaderModule shader = VK_NULL_HANDLE;
    if (a.CreateShaderModule(d, &module, nullptr, &shader) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; info.stage.module = shader; info.stage.pName = "main"; info.layout = v.layout;
    VkResult result = a.CreateComputePipelines(d, VK_NULL_HANDLE, 1, &info, nullptr, &out);
    a.DestroyShaderModule(d, shader, nullptr);
    if (result != VK_SUCCESS) RTX_WARN("[NullFG.Vulkan] pipeline creation failed: %d", int(result));
    return result == VK_SUCCESS;
}
void flowBarrier(fg::State &s, fg::Image &image, VkAccessFlags destination) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = image.layout; b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcAccessMask = image.layout == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    b.dstAccessMask = destination; b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image.handle; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    s.device->api.CmdPipelineBarrier(s.command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0, 0, nullptr, 0, nullptr, 1, &b);
    image.layout = VK_IMAGE_LAYOUT_GENERAL;
}
}
bool initialize(fg::State &s) {
    s.nullfg = std::make_shared<Vulkan>();
    auto &v = *s.nullfg; v.device = s.device;
    v.blending = nullFgFrameBlending();
    auto &a = s.device->api; auto d = s.device->handle;
    if (!v.blending) {
        v.grid = {(s.extent.width + 7) / 8, (s.extent.height + 7) / 8};
        for (auto image : {&v.forward, &v.backward})
            if (!fg::allocateImage(s, *image, "null_fg_flow", v.grid, VK_FORMAT_R8G8B8A8_UNORM,
                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT)) return false;
    }
    VkSamplerCreateInfo sampling{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampling.minFilter = sampling.magFilter = VK_FILTER_LINEAR;
    sampling.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampling.maxLod = v.blending ? 0 : 2;
    sampling.addressModeU = sampling.addressModeV = sampling.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (a.CreateSampler(d, &sampling, nullptr, &v.sampler) != VK_SUCCESS) return false;
    VkDescriptorSetLayoutBinding bindings[7]{};
    uint32_t bindingCount = v.blending ? 3 : 7;
    for (uint32_t i = 0; i < bindingCount; ++i) {
        uint32_t binding = v.blending && i == 2 ? 6 : i;
        bindings[i].binding = binding; bindings[i].descriptorCount = 1; bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        bindings[i].descriptorType = binding < 2 || binding == 4 || binding == 5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    }
    VkDescriptorSetLayoutCreateInfo descriptors{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    descriptors.bindingCount = bindingCount; descriptors.pBindings = bindings;
    if (a.CreateDescriptorSetLayout(d, &descriptors, nullptr, &v.descriptors) != VK_SUCCESS) return false;
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1; layout.pSetLayouts = &v.descriptors; layout.pushConstantRangeCount = 1; layout.pPushConstantRanges = &range;
    if (a.CreatePipelineLayout(d, &layout, nullptr, &v.layout) != VK_SUCCESS) return false;
    if (v.blending) {
        if (!pipeline(v, blendShader, sizeof(blendShader), v.resolve)) return false;
    } else if (!pipeline(v, motionShader, sizeof(motionShader), v.motion) || !pipeline(v, resolveShader, sizeof(resolveShader), v.resolve)) return false;
    VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, v.blending ? 2u : 4u}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, v.blending ? 1u : 3u}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; pool.maxSets = 1; pool.poolSizeCount = 2; pool.pPoolSizes = sizes;
    if (a.CreateDescriptorPool(d, &pool, nullptr, &v.pool) != VK_SUCCESS) return false;
    VkDescriptorSetAllocateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    set.descriptorPool = v.pool; set.descriptorSetCount = 1; set.pSetLayouts = &v.descriptors;
    if (a.AllocateDescriptorSets(d, &set, &v.set) != VK_SUCCESS) return false;
    RTX_INFO("[NullFG.Vulkan] ready x2: method=%s native=%ux%u flow=%ux%u; native resolution retained",
        v.blending ? "blend" : "motion", s.extent.width, s.extent.height, v.grid.width, v.grid.height);
    return true;
}
void prepare(fg::State &s) {
    if (s.nullfg->blending) return;
    auto &image = s.frames[s.writeIndex]; auto &a = s.device->api;
    auto barrier = [&](uint32_t level, VkImageLayout from, VkImageLayout to, VkAccessFlags source, VkAccessFlags destination) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; b.oldLayout = from; b.newLayout = to;
        b.srcAccessMask = source; b.dstAccessMask = destination; b.image = image.handle;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1};
        a.CmdPipelineBarrier(s.command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    };
    barrier(0, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    for (uint32_t level = 1; level < image.mipLevels; ++level) {
        barrier(level, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        VkImageBlit blit{}; blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1}; blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
        blit.srcOffsets[1] = {int32_t(std::max(1u, s.extent.width >> (level - 1))), int32_t(std::max(1u, s.extent.height >> (level - 1))), 1};
        blit.dstOffsets[1] = {int32_t(std::max(1u, s.extent.width >> level)), int32_t(std::max(1u, s.extent.height >> level)), 1};
        a.CmdBlitImage(s.command, image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        barrier(level - 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT);
        barrier(level, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, level + 1 == image.mipLevels ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, level + 1 == image.mipLevels ? VK_ACCESS_SHADER_READ_BIT : VK_ACCESS_TRANSFER_READ_BIT);
    }
}
void motion(fg::State &s) {
    auto &v = *s.nullfg; auto &a = s.device->api;
    VkDescriptorImageInfo images[] = {
        {v.sampler, s.frames[1 - s.writeIndex].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {v.sampler, s.frames[s.writeIndex].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {VK_NULL_HANDLE, v.forward.view, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, v.backward.view, VK_IMAGE_LAYOUT_GENERAL},
        {v.sampler, v.forward.view, VK_IMAGE_LAYOUT_GENERAL}, {v.sampler, v.backward.view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, s.generated.view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet writes[7]{};
    uint32_t bindingCount = v.blending ? 3 : 7;
    for (uint32_t i = 0; i < bindingCount; ++i) {
        uint32_t binding = v.blending && i == 2 ? 6 : i;
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; writes[i].dstSet = v.set; writes[i].dstBinding = binding; writes[i].descriptorCount = 1;
        writes[i].descriptorType = binding < 2 || binding == 4 || binding == 5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes[i].pImageInfo = &images[binding];
    }
    a.UpdateDescriptorSets(s.device->handle, bindingCount, writes, 0, nullptr);
    a.CmdBindDescriptorSets(s.command, VK_PIPELINE_BIND_POINT_COMPUTE, v.layout, 0, 1, &v.set, 0, nullptr);
    float params[4] = {float(s.extent.width), float(s.extent.height), 0, 0};
    a.CmdPushConstants(s.command, v.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(params), params);
    if (v.blending) return;
    flowBarrier(s, v.forward, VK_ACCESS_SHADER_WRITE_BIT); flowBarrier(s, v.backward, VK_ACCESS_SHADER_WRITE_BIT);
    a.CmdBindPipeline(s.command, VK_PIPELINE_BIND_POINT_COMPUTE, v.motion);
    a.CmdDispatch(s.command, (v.grid.width + 7) / 8, (v.grid.height + 7) / 8, 1);
    flowBarrier(s, v.forward, VK_ACCESS_SHADER_READ_BIT); flowBarrier(s, v.backward, VK_ACCESS_SHADER_READ_BIT);
}
void generate(fg::State &s) {
    auto &v = *s.nullfg; auto &a = s.device->api;
    a.CmdBindPipeline(s.command, VK_PIPELINE_BIND_POINT_COMPUTE, v.resolve);
    a.CmdDispatch(s.command, (s.extent.width + 7) / 8, (s.extent.height + 7) / 8, 1);
}
}
