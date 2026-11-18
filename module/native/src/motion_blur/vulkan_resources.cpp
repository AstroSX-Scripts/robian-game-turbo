#include "vulkan_state.h"
#include "../settings.h"
#include "../log.h"
#include "motion_blur_shaders.h"

namespace rtx::blur {
Vulkan::~Vulkan() {
    auto &a = device->api; auto d = device->handle;
    if (motion) a.DestroyPipeline(d, motion, nullptr);
    if (resolve) a.DestroyPipeline(d, resolve, nullptr);
    if (layout) a.DestroyPipelineLayout(d, layout, nullptr);
    if (pool) a.DestroyDescriptorPool(d, pool, nullptr);
    if (descriptors) a.DestroyDescriptorSetLayout(d, descriptors, nullptr);
    if (sampler) a.DestroySampler(d, sampler, nullptr);
    for (auto image : {frames[0], frames[1], flow, output}) {
        if (image.view) a.DestroyImageView(d, image.view, nullptr);
        if (image.handle) a.DestroyImage(d, image.handle, nullptr);
        if (image.memory) a.FreeMemory(d, image.memory, nullptr);
    }
}
bool supportsVulkan(fg::Device &d, const VkSwapchainCreateInfoKHR &info, PFN_vkGetPhysicalDeviceFormatProperties format) {
    if (!motionBlurEnabled() || !format || info.imageColorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) return false;
    if (info.imageFormat != VK_FORMAT_R8G8B8A8_UNORM && info.imageFormat != VK_FORMAT_R8G8B8A8_SRGB &&
        info.imageFormat != VK_FORMAT_B8G8R8A8_UNORM && info.imageFormat != VK_FORMAT_B8G8R8A8_SRGB) return false;
    uint64_t pixels = uint64_t(info.imageExtent.width) * info.imageExtent.height;
    if (!pixels || pixels > 8388608 || (info.imageExtent.width + 7) / 8 > d.properties.limits.maxComputeWorkGroupCount[0] ||
        (info.imageExtent.height + 7) / 8 > d.properties.limits.maxComputeWorkGroupCount[1]) return false;
    VkFormatProperties source{}, work{};
    format(d.physical, info.imageFormat, &source); format(d.physical, VK_FORMAT_R8G8B8A8_UNORM, &work);
    auto transfers = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
    auto features = transfers | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    return (source.optimalTilingFeatures & transfers) == transfers && (work.optimalTilingFeatures & features) == features;
}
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
    return result == VK_SUCCESS;
}
}
bool initializeVulkan(fg::State &s, Vulkan &v) {
    auto &a = s.device->api; auto d = s.device->handle;
    v.grid = {(s.extent.width + 15) / 16, (s.extent.height + 15) / 16};
    for (auto &frame : v.frames) if (!fg::allocateImage(s, frame, "motion_blur_history", s.extent, VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT)) return false;
    if (!fg::allocateImage(s, v.flow, "motion_blur_flow", v.grid, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT) ||
        !fg::allocateImage(s, v.output, "motion_blur_output", s.extent, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) return false;
    VkSamplerCreateInfo sampling{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; sampling.minFilter = sampling.magFilter = VK_FILTER_LINEAR;
    sampling.addressModeU = sampling.addressModeV = sampling.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (a.CreateSampler(d, &sampling, nullptr, &v.sampler) != VK_SUCCESS) return false;
    VkDescriptorSetLayoutBinding bindings[5]{};
    for (uint32_t i = 0; i < 5; ++i) {
        bindings[i].binding = i; bindings[i].descriptorCount = 1; bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        bindings[i].descriptorType = i == 2 || i == 4 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    }
    VkDescriptorSetLayoutCreateInfo descriptors{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; descriptors.bindingCount = 5; descriptors.pBindings = bindings;
    if (a.CreateDescriptorSetLayout(d, &descriptors, nullptr, &v.descriptors) != VK_SUCCESS) return false;
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1; layout.pSetLayouts = &v.descriptors; layout.pushConstantRangeCount = 1; layout.pPushConstantRanges = &range;
    if (a.CreatePipelineLayout(d, &layout, nullptr, &v.layout) != VK_SUCCESS ||
        !pipeline(v, motionShader, sizeof(motionShader), v.motion) || !pipeline(v, resolveShader, sizeof(resolveShader), v.resolve)) return false;
    VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; pool.maxSets = 2; pool.poolSizeCount = 2; pool.pPoolSizes = sizes;
    if (a.CreateDescriptorPool(d, &pool, nullptr, &v.pool) != VK_SUCCESS) return false;
    VkDescriptorSetLayout layouts[] = {v.descriptors, v.descriptors};
    VkDescriptorSetAllocateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; set.descriptorPool = v.pool; set.descriptorSetCount = 2; set.pSetLayouts = layouts;
    if (a.AllocateDescriptorSets(d, &set, v.sets) != VK_SUCCESS) return false;
    for (unsigned n = 0; n < 2; ++n) {
        VkDescriptorImageInfo images[] = {
            {v.sampler, v.frames[1 - n].view, VK_IMAGE_LAYOUT_GENERAL}, {v.sampler, v.frames[n].view, VK_IMAGE_LAYOUT_GENERAL},
            {VK_NULL_HANDLE, v.flow.view, VK_IMAGE_LAYOUT_GENERAL}, {v.sampler, v.flow.view, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, v.output.view, VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet writes[5]{};
        for (unsigned i = 0; i < 5; ++i) {
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; writes[i].dstSet = v.sets[n]; writes[i].dstBinding = i; writes[i].descriptorCount = 1;
            writes[i].descriptorType = bindings[i].descriptorType; writes[i].pImageInfo = &images[i];
        }
        a.UpdateDescriptorSets(d, 5, writes, 0, nullptr);
    }
    return true;
}
void releaseVulkan(fg::State &s) { s.blur.reset(); }
}
