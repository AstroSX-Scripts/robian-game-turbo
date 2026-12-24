// RenderTap for Vulkan: the generated wrappers, frame ends at the present, and
// the objects frame generation cares about: images (depth formats), render
// passes with their load/store ops, framebuffers, pipelines (depth test),
// shader modules, mapped memory and push constants, plus draws and render
// passes per frame.
#include "RenderTapInternal.h"
#include <vulkan/vulkan.h>
#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace rgt::render_tap {
namespace vulkan {
namespace {
constexpr Api kApi = Api::Vulkan;
}
#include "generated/vulkan_observers.inc"
namespace {
void* gOriginals[512][2];
void* gTargets[512];
void* original(int index, int slot) { return gOriginals[index][slot]; }
#include "generated/vulkan_calls.inc"
static_assert(kCount <= kMaxPerApi, "raise kMaxPerApi");

// Handles as numbers: pointers on 64-bit, uint64_t on 32-bit ARM.
template <class H> unsigned long long id(H handle) {
    if constexpr (std::is_pointer_v<H>) return static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(handle));
    else return static_cast<unsigned long long>(handle);
}

bool isDepth(VkFormat format) {
    switch (format) {
        case VK_FORMAT_D16_UNORM: case VK_FORMAT_X8_D24_UNORM_PACK32: case VK_FORMAT_D32_SFLOAT:
        case VK_FORMAT_D16_UNORM_S8_UINT: case VK_FORMAT_D24_UNORM_S8_UINT: case VK_FORMAT_D32_SFLOAT_S8_UINT: return true;
        default: return false;
    }
}
const char* loadName(VkAttachmentLoadOp op) {
    switch (op) {
        case VK_ATTACHMENT_LOAD_OP_LOAD: return "load";
        case VK_ATTACHMENT_LOAD_OP_CLEAR: return "clear";
        case VK_ATTACHMENT_LOAD_OP_DONT_CARE: return "dont_care";
        default: return "other";
    }
}
const char* storeName(VkAttachmentStoreOp op) {
    switch (op) {
        case VK_ATTACHMENT_STORE_OP_STORE: return "store";
        case VK_ATTACHMENT_STORE_OP_DONT_CARE: return "dont_care";
        default: return "other";
    }
}

struct ImageInfo {
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0, samples = 1;
};
std::mutex gMutex;
std::map<unsigned long long, ImageInfo> gImages;
std::map<unsigned long long, unsigned long long> gViews;  // view -> image
std::map<unsigned long long, std::string> gRenderPasses;  // render pass -> its attachments, as logged
std::atomic<long long> gDraws{0}, gVertices{0}, gPasses{0}, gSubmits{0}, gDepthPasses{0};

std::string viewText(VkImageView view) {
    auto v = gViews.find(id(view));
    if (v == gViews.end()) return "view ?";
    auto image = gImages.find(v->second);
    if (image == gImages.end()) return "image ?";
    const ImageInfo& i = image->second;
    char text[96];
    std::snprintf(text, sizeof(text), "%ux%u format %d%s", i.width, i.height, int(i.format), isDepth(i.format) ? " DEPTH" : "");
    return text;
}
void countDraw(long long vertices) {
    gDraws.fetch_add(1, std::memory_order_relaxed);
    gVertices.fetch_add(vertices, std::memory_order_relaxed);
}
}  // namespace

void before_vkQueuePresentKHR(VkQueue, const VkPresentInfoKHR*) { frameEnd("vulkan"); }
void before_vkQueueSubmit(VkQueue, uint32_t submitCount, const VkSubmitInfo*, VkFence) { gSubmits += submitCount; }
void before_vkQueueSubmit2(VkQueue, uint32_t submitCount, const VkSubmitInfo2*, VkFence) { gSubmits += submitCount; }

void after_vkCreateImage(VkResult result, VkDevice, const VkImageCreateInfo* info, const VkAllocationCallbacks*, VkImage* image) {
    if (result != VK_SUCCESS || !info || !image) return;
    {
        std::lock_guard<std::mutex> lock(gMutex);
        gImages[id(*image)] = {info->format, info->extent.width, info->extent.height, uint32_t(info->samples)};
    }
    emitf("vk image %llx %ux%ux%u format %d samples %u usage 0x%x mips %u layers %u%s", id(*image), info->extent.width,
          info->extent.height, info->extent.depth, int(info->format), unsigned(info->samples), unsigned(info->usage),
          info->mipLevels, info->arrayLayers, isDepth(info->format) ? " DEPTH" : "");
}
void after_vkCreateImageView(VkResult result, VkDevice, const VkImageViewCreateInfo* info, const VkAllocationCallbacks*, VkImageView* view) {
    if (result != VK_SUCCESS || !info || !view) return;
    std::lock_guard<std::mutex> lock(gMutex);
    gViews[id(*view)] = id(info->image);
}
void after_vkCreateRenderPass(VkResult result, VkDevice, const VkRenderPassCreateInfo* info, const VkAllocationCallbacks*, VkRenderPass* pass) {
    if (result != VK_SUCCESS || !info || !pass) return;
    std::string text;
    for (uint32_t i = 0; i < info->attachmentCount; ++i) {
        const auto& a = info->pAttachments[i];
        char one[128];
        std::snprintf(one, sizeof(one), " [%u format %d%s x%u %s/%s stencil %s/%s]", i, int(a.format), isDepth(a.format) ? " DEPTH" : "",
                      unsigned(a.samples), loadName(a.loadOp), storeName(a.storeOp), loadName(a.stencilLoadOp), storeName(a.stencilStoreOp));
        text += one;
    }
    {
        std::lock_guard<std::mutex> lock(gMutex);
        gRenderPasses[id(*pass)] = text;
    }
    emitf("vk render pass %llx subpasses %u attachments%s", id(*pass), info->subpassCount, text.c_str());
}
void after_vkCreateRenderPass2(VkResult result, VkDevice, const VkRenderPassCreateInfo2* info, const VkAllocationCallbacks*, VkRenderPass* pass) {
    if (result != VK_SUCCESS || !info || !pass) return;
    std::string text;
    for (uint32_t i = 0; i < info->attachmentCount; ++i) {
        const auto& a = info->pAttachments[i];
        char one[128];
        std::snprintf(one, sizeof(one), " [%u format %d%s x%u %s/%s]", i, int(a.format), isDepth(a.format) ? " DEPTH" : "",
                      unsigned(a.samples), loadName(a.loadOp), storeName(a.storeOp));
        text += one;
    }
    {
        std::lock_guard<std::mutex> lock(gMutex);
        gRenderPasses[id(*pass)] = text;
    }
    emitf("vk render pass2 %llx subpasses %u attachments%s", id(*pass), info->subpassCount, text.c_str());
}
void after_vkCreateFramebuffer(VkResult result, VkDevice, const VkFramebufferCreateInfo* info, const VkAllocationCallbacks*, VkFramebuffer* fb) {
    if (result != VK_SUCCESS || !info || !fb) return;
    std::string text;
    {
        std::lock_guard<std::mutex> lock(gMutex);
        for (uint32_t i = 0; info->pAttachments && i < info->attachmentCount; ++i) text += " [" + viewText(info->pAttachments[i]) + "]";
    }
    emitf("vk framebuffer %llx %ux%u render pass %llx%s", id(*fb), info->width, info->height, id(info->renderPass), text.c_str());
}
void after_vkCreateShaderModule(VkResult result, VkDevice, const VkShaderModuleCreateInfo* info, const VkAllocationCallbacks*, VkShaderModule* module) {
    if (result != VK_SUCCESS || !info || !module) return;
    // FNV-1a of the SPIR-V, so the same shader can be recognised across runs.
    uint64_t hash = 1469598103934665603ull;
    const auto* bytes = reinterpret_cast<const unsigned char*>(info->pCode);
    for (size_t i = 0; bytes && i < info->codeSize; ++i) hash = (hash ^ bytes[i]) * 1099511628211ull;
    emitf("vk shader module %llx %zu bytes spirv hash %016llx", id(*module), info->codeSize, (unsigned long long)hash);
}
void after_vkCreateGraphicsPipelines(VkResult result, VkDevice, VkPipelineCache, uint32_t count, const VkGraphicsPipelineCreateInfo* infos,
                                     const VkAllocationCallbacks*, VkPipeline* pipelines) {
    if (result != VK_SUCCESS || !infos || !pipelines) return;
    for (uint32_t i = 0; i < count; ++i) {
        const auto& info = infos[i];
        const auto* depth = info.pDepthStencilState;
        emitf("vk pipeline %llx stages %u render pass %llx subpass %u depth test %d write %d compare %d", id(pipelines[i]), info.stageCount,
              id(info.renderPass), info.subpass, depth ? int(depth->depthTestEnable) : -1, depth ? int(depth->depthWriteEnable) : -1,
              depth ? int(depth->depthCompareOp) : -1);
    }
}
void after_vkMapMemory(VkResult result, VkDevice, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize size, VkMemoryMapFlags, void** data) {
    if (result != VK_SUCCESS || !data) return;
    emitf("vk map memory %llx offset %llu size %llu -> %p", id(memory), (unsigned long long)offset, (unsigned long long)size, *data);
}
void before_vkUpdateDescriptorSets(VkDevice, uint32_t writes, const VkWriteDescriptorSet* list, uint32_t, const VkCopyDescriptorSet*) {
    if (!capturing() || !list) return;
    for (uint32_t i = 0; i < writes && i < 64; ++i) {
        const auto& w = list[i];
        if ((w.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER || w.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC) && w.pBufferInfo)
            emitf("vk descriptor set %llx binding %u uniform buffer %llx offset %llu range %llu", id(w.dstSet), w.dstBinding,
                  id(w.pBufferInfo[0].buffer), (unsigned long long)w.pBufferInfo[0].offset, (unsigned long long)w.pBufferInfo[0].range);
    }
}
void before_vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline) {}
void before_vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t, const VkDescriptorSet*,
                                    uint32_t, const uint32_t*) {}
void before_vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout layout, VkShaderStageFlags stages, uint32_t offset, uint32_t size,
                               const void* values) {
    if (!capturing() || !values) return;
    char line[700];
    int length = std::snprintf(line, sizeof(line), "vk push constants layout %llx stages 0x%x offset %u size %u floats", id(layout),
                               unsigned(stages), offset, size);
    const float* f = static_cast<const float*>(values);
    for (uint32_t i = 0; i < size / 4 && i < 32 && length < int(sizeof(line)) - 16; ++i)
        length += std::snprintf(line + length, sizeof(line) - length, " %.6g", f[i]);
    emit(line);
}
void before_vkCmdDraw(VkCommandBuffer, uint32_t vertices, uint32_t instances, uint32_t, uint32_t) { countDraw((long long)vertices * instances); }
void before_vkCmdDrawIndexed(VkCommandBuffer, uint32_t indices, uint32_t instances, uint32_t, int32_t, uint32_t) {
    countDraw((long long)indices * instances);
}
void before_vkCmdDrawIndirect(VkCommandBuffer, VkBuffer, VkDeviceSize, uint32_t draws, uint32_t) { gDraws += draws; }
void before_vkCmdDrawIndexedIndirect(VkCommandBuffer, VkBuffer, VkDeviceSize, uint32_t draws, uint32_t) { gDraws += draws; }
void before_vkCmdDrawIndirectCount(VkCommandBuffer, VkBuffer, VkDeviceSize, VkBuffer, VkDeviceSize, uint32_t, uint32_t) { countDraw(0); }
void before_vkCmdDrawIndexedIndirectCount(VkCommandBuffer, VkBuffer, VkDeviceSize, VkBuffer, VkDeviceSize, uint32_t, uint32_t) { countDraw(0); }
void before_vkCmdBeginRenderPass(VkCommandBuffer, const VkRenderPassBeginInfo* info, VkSubpassContents) {
    ++gPasses;
    if (!info) return;
    std::string attachments;
    {
        std::lock_guard<std::mutex> lock(gMutex);
        auto found = gRenderPasses.find(id(info->renderPass));
        if (found != gRenderPasses.end()) attachments = found->second;
    }
    if (attachments.find("DEPTH") != std::string::npos) ++gDepthPasses;
    if (capturing())
        emitf("vk begin render pass %llx framebuffer %llx area %d,%d %ux%u%s", id(info->renderPass), id(info->framebuffer), info->renderArea.offset.x,
              info->renderArea.offset.y, info->renderArea.extent.width, info->renderArea.extent.height, attachments.c_str());
}
void before_vkCmdBeginRenderPass2(VkCommandBuffer buffer, const VkRenderPassBeginInfo* info, const VkSubpassBeginInfo* subpass) {
    before_vkCmdBeginRenderPass(buffer, info, subpass ? subpass->contents : VK_SUBPASS_CONTENTS_INLINE);
}
void before_vkCmdEndRenderPass(VkCommandBuffer) {}
void before_vkCmdBeginRendering(VkCommandBuffer, const VkRenderingInfo* info) {
    ++gPasses;
    if (!info) return;
    const bool depth = info->pDepthAttachment && info->pDepthAttachment->imageView != VK_NULL_HANDLE;
    if (depth) ++gDepthPasses;
    if (!capturing()) return;
    std::string text;
    {
        std::lock_guard<std::mutex> lock(gMutex);
        for (uint32_t i = 0; info->pColorAttachments && i < info->colorAttachmentCount; ++i)
            text += " [color " + viewText(info->pColorAttachments[i].imageView) + "]";
        if (depth) text += std::string(" [depth ") + viewText(info->pDepthAttachment->imageView) + " " +
                           loadName(info->pDepthAttachment->loadOp) + "/" + storeName(info->pDepthAttachment->storeOp) + "]";
    }
    emitf("vk begin rendering area %d,%d %ux%u%s", info->renderArea.offset.x, info->renderArea.offset.y, info->renderArea.extent.width,
          info->renderArea.extent.height, text.c_str());
}
void before_vkCmdEndRendering(VkCommandBuffer) {}
}  // namespace vulkan

const Table& vulkanTable() {
    static const Table table{Api::Vulkan, "vulkan", vulkan::kEntries, vulkan::kCount, vulkan::gOriginals, vulkan::gTargets};
    return table;
}

void vulkanFrameEnd(bool report) {
    using namespace vulkan;
    const long long draws = gDraws.exchange(0), vertices = gVertices.exchange(0), passes = gPasses.exchange(0),
                    submits = gSubmits.exchange(0), depthPasses = gDepthPasses.exchange(0);
    // Command buffers recorded once and submitted every frame show no draws
    // here: the counts are of recording.
    if (report && (draws || passes || submits))
        emitf("frame f%lld vulkan: recorded %lld render passes (%lld with depth), %lld draws, %lld vertices; %lld submits", frameNumber(),
              passes, depthPasses, draws, vertices, submits);
}

}  // namespace rgt::render_tap
