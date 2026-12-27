// MSAA limit for virtual Vulkan apps (VIRTUAL_MSAA). Only lowers the game's
// sample counts, by one rule applied wherever a count is chosen: images,
// render pass attachments and pipelines then still agree with each other.
//
// Down to one sample (1x) a multisample resolve is no longer possible:
// - a render pass subpass renders straight into its resolve attachment, which
//   takes over the multisampled attachment's load operation and clear value;
// - dynamic rendering does the same with its resolve image view;
// - vkCmdResolveImage of an image made single-sampled becomes a copy.
// Shaders that read multisampled images themselves are not adapted: 2x keeps
// those games working.
#include "msaa.h"
#include "screen.h"
#include "private_vulkan.h"
#include "hook.h"
#include "engine.h"
#include "renderlog/renderlog.h"
#include "scenecapture/vulkan.h"
#include <vulkan/vulkan.h>
#include <android/log.h>
#include <dlfcn.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#define MSAA_VK_LOG(level, ...) __android_log_print(level, "VirtualMsaa", __VA_ARGS__)

namespace virtual_msaa {
namespace {
std::atomic_bool active{false};
std::atomic<unsigned> logged{0};
bool shouldLog() {
    unsigned count = ++logged;
    return count <= 24 || count % 200 == 0;
}

PFN_vkGetPhysicalDeviceProperties physicalProperties = nullptr;
PFN_vkCmdCopyImage copyImage = nullptr;

std::mutex mutex;
// Sample counts usable for both color and depth attachments, per device.
std::unordered_map<VkDevice, VkSampleCountFlags> deviceCounts;
// Multisampled images, and their views, made single-sampled.
std::unordered_set<VkImage> singleImages;
std::unordered_set<VkImageView> singleViews;
// Render passes whose resolve attachments took over a clear: (to, from) attachment indexes.
std::unordered_map<VkRenderPass, std::vector<std::pair<uint32_t, uint32_t>>> clearMoves;
std::atomic<size_t> singleViewCount{0}, clearMoveCount{0};

// The count a request of |samples| gets on |device|; the same for every object.
VkSampleCountFlagBits target(VkDevice device, VkSampleCountFlagBits samples) {
    int most = limit();
    if (most <= 0 || int(samples) <= most) return samples;
    VkSampleCountFlags supported = VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_2_BIT | VK_SAMPLE_COUNT_4_BIT;
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto found = deviceCounts.find(device);
        if (found != deviceCounts.end()) supported = found->second;
    }
    for (int count = most; count > 1; count >>= 1)
        if (supported & VkSampleCountFlags(count)) return VkSampleCountFlagBits(count);
    return VK_SAMPLE_COUNT_1_BIT;
}

// ---- Objects ----

PFN_vkCreateImage createImageVk = nullptr;
PFN_vkCreateImageView createViewVk = nullptr;
PFN_vkCreateRenderPass createPassVk = nullptr;
PFN_vkCreateRenderPass2 createPass2Vk = nullptr, createPass2KhrVk = nullptr;
PFN_vkCreateGraphicsPipelines createPipelinesVk = nullptr;
PFN_vkCmdBeginRenderPass beginPassVk = nullptr;
PFN_vkCmdBeginRenderPass2 beginPass2Vk = nullptr, beginPass2KhrVk = nullptr;
PFN_vkCmdResolveImage resolveVk = nullptr;
PFN_vkCmdResolveImage2 resolve2Vk = nullptr, resolve2KhrVk = nullptr;
PFN_vkCmdBeginRendering beginRenderingVk = nullptr, beginRenderingKhrVk = nullptr;

VkResult createdImage(VkDevice device, const VkImageCreateInfo* info, const VkAllocationCallbacks* allocator,
                      VkImage* out) {
    VkImageCreateInfo copy{};
    bool changed = false;
    if (active.load(std::memory_order_relaxed) && info && info->samples > VK_SAMPLE_COUNT_1_BIT) {
        copy = *info;
        copy.samples = target(device, info->samples);
        changed = copy.samples != info->samples;
    }
    VkResult result = createImageVk(device, changed ? &copy : info, allocator, out);
    if (changed && result != VK_SUCCESS) {
        MSAA_VK_LOG(ANDROID_LOG_WARN, "Image %ux%u samples %d -> %d refused (%d); keeping the game's",
                    info->extent.width, info->extent.height, int(info->samples), int(copy.samples), int(result));
        changed = false;
        result = createImageVk(device, info, allocator, out);
    }
    if (result != VK_SUCCESS || !out) return result;
    bool single = changed && copy.samples == VK_SAMPLE_COUNT_1_BIT;
    {
        // Handles are reused: every creation sets or clears the entry.
        std::lock_guard<std::mutex> lock(mutex);
        if (single)
            singleImages.insert(*out);
        else if (!singleImages.empty())
            singleImages.erase(*out);
    }
    if (changed && shouldLog())
        MSAA_VK_LOG(ANDROID_LOG_INFO, "Image %ux%u format=%d samples %d -> %d", info->extent.width, info->extent.height,
                    int(info->format), int(info->samples), int(copy.samples));
    return result;
}

VkResult createdView(VkDevice device, const VkImageViewCreateInfo* info, const VkAllocationCallbacks* allocator,
                     VkImageView* out) {
    VkResult result = createViewVk(device, info, allocator, out);
    if (result != VK_SUCCESS || !out || !info) return result;
    std::lock_guard<std::mutex> lock(mutex);
    if (singleImages.count(info->image))
        singleViews.insert(*out);
    else if (!singleViews.empty())
        singleViews.erase(*out);
    singleViewCount = singleViews.size();
    return result;
}

void recordClears(VkRenderPass pass, std::vector<std::pair<uint32_t, uint32_t>>&& clears) {
    std::lock_guard<std::mutex> lock(mutex);
    if (clears.empty())
        clearMoves.erase(pass);
    else
        clearMoves[pass] = std::move(clears);
    clearMoveCount = clearMoves.size();
}

// Render pass rewrite shared by both versions. Attachment and Reference are
// VkAttachmentDescription(2) and VkAttachmentReference(2).
template <typename Attachment, typename Reference>
struct PassRewrite {
    std::vector<Attachment> attachments;
    std::vector<bool> single;            // made single-sampled from multisampled
    std::map<uint32_t, uint32_t> moves;  // attachment -> its resolve attachment
    std::vector<std::pair<uint32_t, uint32_t>> clears;
    std::vector<std::vector<Reference>> references;  // owned copies of remapped arrays
    bool changed = false;

    void start(VkDevice device, const Attachment* source, uint32_t count) {
        attachments.assign(source, source + count);
        single.assign(count, false);
        for (auto& attachment : attachments) {
            VkSampleCountFlagBits samples = target(device, attachment.samples);
            if (samples == attachment.samples) continue;
            single[&attachment - attachments.data()] = samples == VK_SAMPLE_COUNT_1_BIT;
            attachment.samples = samples;
            changed = true;
        }
    }
    bool isSingle(uint32_t index) const { return index < single.size() && single[index]; }
    void move(uint32_t from, uint32_t to) {
        if (from == to || to >= attachments.size() || moves.count(from)) return;
        moves[from] = to;
        attachments[to].loadOp = attachments[from].loadOp;
        attachments[to].stencilLoadOp = attachments[from].stencilLoadOp;
        if (attachments[from].loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR ||
            attachments[from].stencilLoadOp == VK_ATTACHMENT_LOAD_OP_CLEAR)
            clears.emplace_back(to, from);
    }
    uint32_t mapped(uint32_t index) const {
        auto found = moves.find(index);
        return found == moves.end() ? index : found->second;
    }
    const Reference* remap(const Reference* source, uint32_t count) {
        if (!source || !count || moves.empty()) return source;
        references.emplace_back(source, source + count);
        for (auto& reference : references.back())
            reference.attachment =
                reference.attachment == VK_ATTACHMENT_UNUSED ? reference.attachment : mapped(reference.attachment);
        return references.back().data();
    }
};

VkResult createdPass(VkDevice device, const VkRenderPassCreateInfo* info, const VkAllocationCallbacks* allocator,
                     VkRenderPass* out) {
    if (!active.load(std::memory_order_relaxed) || !info || !info->pAttachments)
        return createPassVk(device, info, allocator, out);
    PassRewrite<VkAttachmentDescription, VkAttachmentReference> rewrite;
    rewrite.start(device, info->pAttachments, info->attachmentCount);
    if (!rewrite.changed) {
        VkResult result = createPassVk(device, info, allocator, out);
        if (result == VK_SUCCESS && out) recordClears(*out, {});
        return result;
    }
    std::vector<VkSubpassDescription> subpasses(info->pSubpasses, info->pSubpasses + info->subpassCount);
    for (auto& subpass : subpasses) {
        if (!subpass.pResolveAttachments || !subpass.pColorAttachments) continue;
        bool singleColors = false;
        for (uint32_t i = 0; i < subpass.colorAttachmentCount; ++i) {
            uint32_t color = subpass.pColorAttachments[i].attachment;
            if (color == VK_ATTACHMENT_UNUSED || !rewrite.isSingle(color)) continue;
            singleColors = true;
            uint32_t resolve = subpass.pResolveAttachments[i].attachment;
            if (resolve != VK_ATTACHMENT_UNUSED) rewrite.move(color, resolve);
        }
        if (singleColors) subpass.pResolveAttachments = nullptr;
    }
    for (auto& subpass : subpasses) {
        subpass.pColorAttachments = rewrite.remap(subpass.pColorAttachments, subpass.colorAttachmentCount);
        subpass.pInputAttachments = rewrite.remap(subpass.pInputAttachments, subpass.inputAttachmentCount);
    }
    VkRenderPassCreateInfo copy = *info;
    copy.pAttachments = rewrite.attachments.data();
    copy.pSubpasses = subpasses.data();
    VkResult result = createPassVk(device, &copy, allocator, out);
    if (result != VK_SUCCESS) {
        MSAA_VK_LOG(ANDROID_LOG_WARN, "Render pass rewrite refused (%d); keeping the game's", int(result));
        result = createPassVk(device, info, allocator, out);
        if (result == VK_SUCCESS && out) recordClears(*out, {});
        return result;
    }
    if (out) recordClears(*out, std::move(rewrite.clears));
    if (shouldLog())
        MSAA_VK_LOG(ANDROID_LOG_INFO, "Render pass attachments=%u subpasses=%u reduced; resolves rendered directly=%zu",
                    info->attachmentCount, info->subpassCount, rewrite.moves.size());
    return result;
}

template <PFN_vkCreateRenderPass2* Original>
VkResult createdPass2(VkDevice device, const VkRenderPassCreateInfo2* info, const VkAllocationCallbacks* allocator,
                      VkRenderPass* out) {
    if (!active.load(std::memory_order_relaxed) || !info || !info->pAttachments)
        return (*Original)(device, info, allocator, out);
    PassRewrite<VkAttachmentDescription2, VkAttachmentReference2> rewrite;
    rewrite.start(device, info->pAttachments, info->attachmentCount);
    if (!rewrite.changed) {
        VkResult result = (*Original)(device, info, allocator, out);
        if (result == VK_SUCCESS && out) recordClears(*out, {});
        return result;
    }
    std::vector<VkSubpassDescription2> subpasses(info->pSubpasses, info->pSubpasses + info->subpassCount);
    // Depth/stencil resolves of a single-sampled depth: the game's structures,
    // patched for the call and restored after it.
    std::vector<std::pair<VkSubpassDescriptionDepthStencilResolve*, const VkAttachmentReference2*>> patched;
    std::vector<VkAttachmentReference2> depths;
    depths.reserve(subpasses.size());
    for (auto& subpass : subpasses) {
        if (subpass.pResolveAttachments && subpass.pColorAttachments) {
            bool singleColors = false;
            for (uint32_t i = 0; i < subpass.colorAttachmentCount; ++i) {
                uint32_t color = subpass.pColorAttachments[i].attachment;
                if (color == VK_ATTACHMENT_UNUSED || !rewrite.isSingle(color)) continue;
                singleColors = true;
                uint32_t resolve = subpass.pResolveAttachments[i].attachment;
                if (resolve != VK_ATTACHMENT_UNUSED) rewrite.move(color, resolve);
            }
            if (singleColors) subpass.pResolveAttachments = nullptr;
        }
        auto* node = static_cast<const VkBaseInStructure*>(subpass.pNext);
        for (int depth = 0; node && depth < 32; ++depth, node = node->pNext) {
            if (node->sType != VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE) continue;
            auto* resolve = const_cast<VkSubpassDescriptionDepthStencilResolve*>(
                reinterpret_cast<const VkSubpassDescriptionDepthStencilResolve*>(node));
            uint32_t depthIndex =
                subpass.pDepthStencilAttachment ? subpass.pDepthStencilAttachment->attachment : VK_ATTACHMENT_UNUSED;
            if (depthIndex == VK_ATTACHMENT_UNUSED || !rewrite.isSingle(depthIndex) ||
                !resolve->pDepthStencilResolveAttachment)
                break;
            uint32_t target = resolve->pDepthStencilResolveAttachment->attachment;
            if (target != VK_ATTACHMENT_UNUSED) rewrite.move(depthIndex, target);
            patched.emplace_back(resolve, resolve->pDepthStencilResolveAttachment);
            resolve->pDepthStencilResolveAttachment = nullptr;
            break;
        }
    }
    for (auto& subpass : subpasses) {
        subpass.pColorAttachments = rewrite.remap(subpass.pColorAttachments, subpass.colorAttachmentCount);
        subpass.pInputAttachments = rewrite.remap(subpass.pInputAttachments, subpass.inputAttachmentCount);
        if (subpass.pDepthStencilAttachment && subpass.pDepthStencilAttachment->attachment != VK_ATTACHMENT_UNUSED &&
            rewrite.moves.count(subpass.pDepthStencilAttachment->attachment)) {
            depths.push_back(*subpass.pDepthStencilAttachment);
            depths.back().attachment = rewrite.mapped(depths.back().attachment);
            subpass.pDepthStencilAttachment = &depths.back();
        }
    }
    VkRenderPassCreateInfo2 copy = *info;
    copy.pAttachments = rewrite.attachments.data();
    copy.pSubpasses = subpasses.data();
    VkResult result = (*Original)(device, &copy, allocator, out);
    for (auto& entry : patched) entry.first->pDepthStencilResolveAttachment = entry.second;
    if (result != VK_SUCCESS) {
        MSAA_VK_LOG(ANDROID_LOG_WARN, "Render pass 2 rewrite refused (%d); keeping the game's", int(result));
        result = (*Original)(device, info, allocator, out);
        if (result == VK_SUCCESS && out) recordClears(*out, {});
        return result;
    }
    if (out) recordClears(*out, std::move(rewrite.clears));
    if (shouldLog())
        MSAA_VK_LOG(ANDROID_LOG_INFO,
                    "Render pass 2 attachments=%u subpasses=%u reduced; resolves rendered directly=%zu",
                    info->attachmentCount, info->subpassCount, rewrite.moves.size());
    return result;
}

VkResult createdPipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                          const VkGraphicsPipelineCreateInfo* infos, const VkAllocationCallbacks* allocator,
                          VkPipeline* out) {
    if (!active.load(std::memory_order_relaxed) || !infos || !count)
        return createPipelinesVk(device, cache, count, infos, allocator, out);
    std::vector<VkGraphicsPipelineCreateInfo> copies;
    std::vector<VkPipelineMultisampleStateCreateInfo> states;
    for (uint32_t i = 0; i < count; ++i) {
        const auto* state = infos[i].pMultisampleState;
        if (!state || target(device, state->rasterizationSamples) == state->rasterizationSamples) continue;
        if (copies.empty()) {
            copies.assign(infos, infos + count);
            states.reserve(count);
        }
        states.push_back(*state);
        states.back().rasterizationSamples = target(device, state->rasterizationSamples);
        copies[i].pMultisampleState = &states.back();
    }
    if (copies.empty()) return createPipelinesVk(device, cache, count, infos, allocator, out);
    if (shouldLog()) MSAA_VK_LOG(ANDROID_LOG_INFO, "Pipelines: %zu of %u with fewer samples", states.size(), count);
    return createPipelinesVk(device, cache, count, copies.data(), allocator, out);
}

// ---- Commands ----

// The begin info with clears moved to the resolve attachments, if the pass has any.
bool movedClears(const VkRenderPassBeginInfo* begin, VkRenderPassBeginInfo& copy, std::vector<VkClearValue>& values) {
    if (!begin || !clearMoveCount.load(std::memory_order_relaxed)) return false;
    std::vector<std::pair<uint32_t, uint32_t>> moves;
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto found = clearMoves.find(begin->renderPass);
        if (found == clearMoves.end()) return false;
        moves = found->second;
    }
    uint32_t size = begin->clearValueCount;
    for (auto& move : moves) size = std::max(size, move.first + 1);
    values.assign(size, VkClearValue{});
    if (begin->pClearValues)
        std::copy(begin->pClearValues, begin->pClearValues + begin->clearValueCount, values.begin());
    for (auto& move : moves)
        if (move.second < begin->clearValueCount && begin->pClearValues)
            values[move.first] = begin->pClearValues[move.second];
    copy = *begin;
    copy.clearValueCount = size;
    copy.pClearValues = values.data();
    return true;
}
void beganPass(VkCommandBuffer command, const VkRenderPassBeginInfo* begin, VkSubpassContents contents) {
    VkRenderPassBeginInfo copy{};
    std::vector<VkClearValue> values;
    beginPassVk(command, movedClears(begin, copy, values) ? &copy : begin, contents);
}
template <PFN_vkCmdBeginRenderPass2* Original>
void beganPass2(VkCommandBuffer command, const VkRenderPassBeginInfo* begin, const VkSubpassBeginInfo* subpass) {
    VkRenderPassBeginInfo copy{};
    std::vector<VkClearValue> values;
    (*Original)(command, movedClears(begin, copy, values) ? &copy : begin, subpass);
}

bool isSingle(VkImage image) {
    std::lock_guard<std::mutex> lock(mutex);
    return singleImages.count(image) != 0;
}
// VkImageResolve and VkImageCopy have the same members in the same order.
static_assert(sizeof(VkImageResolve) == sizeof(VkImageCopy), "resolve and copy regions differ");
void resolvedImage(VkCommandBuffer command, VkImage source, VkImageLayout sourceLayout, VkImage destination,
                   VkImageLayout destinationLayout, uint32_t count, const VkImageResolve* regions) {
    if (copyImage && isSingle(source)) {
        copyImage(command, source, sourceLayout, destination, destinationLayout, count,
                  reinterpret_cast<const VkImageCopy*>(regions));
        return;
    }
    resolveVk(command, source, sourceLayout, destination, destinationLayout, count, regions);
}
template <PFN_vkCmdResolveImage2* Original>
void resolvedImage2(VkCommandBuffer command, const VkResolveImageInfo2* info) {
    if (!copyImage || !info || !isSingle(info->srcImage)) {
        (*Original)(command, info);
        return;
    }
    std::vector<VkImageCopy> regions(info->regionCount);
    for (uint32_t i = 0; i < info->regionCount; ++i) {
        const auto& region = info->pRegions[i];
        regions[i] = {region.srcSubresource, region.srcOffset, region.dstSubresource, region.dstOffset, region.extent};
    }
    copyImage(command, info->srcImage, info->srcImageLayout, info->dstImage, info->dstImageLayout,
              uint32_t(regions.size()), regions.data());
}

// Dynamic rendering: an attachment made single-sampled renders into its resolve view.
bool direct(VkRenderingAttachmentInfo& attachment) {
    if (attachment.resolveMode == VK_RESOLVE_MODE_NONE || attachment.resolveImageView == VK_NULL_HANDLE ||
        attachment.imageView == VK_NULL_HANDLE || !singleViews.count(attachment.imageView))
        return false;
    attachment.imageView = attachment.resolveImageView;
    attachment.imageLayout = attachment.resolveImageLayout;
    attachment.resolveMode = VK_RESOLVE_MODE_NONE;
    attachment.resolveImageView = VK_NULL_HANDLE;
    return true;
}
template <PFN_vkCmdBeginRendering* Original>
void beganRendering(VkCommandBuffer command, const VkRenderingInfo* info) {
    if (!info || !singleViewCount.load(std::memory_order_relaxed)) {
        (*Original)(command, info);
        return;
    }
    VkRenderingInfo copy = *info;
    std::vector<VkRenderingAttachmentInfo> colors;
    VkRenderingAttachmentInfo depth{}, stencil{};
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (info->pColorAttachments && info->colorAttachmentCount) {
            colors.assign(info->pColorAttachments, info->pColorAttachments + info->colorAttachmentCount);
            for (auto& color : colors) changed = direct(color) || changed;
            copy.pColorAttachments = colors.data();
        }
        if (info->pDepthAttachment) {
            depth = *info->pDepthAttachment;
            if (direct(depth)) {
                copy.pDepthAttachment = &depth;
                changed = true;
            }
        }
        if (info->pStencilAttachment) {
            stencil = *info->pStencilAttachment;
            if (direct(stencil)) {
                copy.pStencilAttachment = &stencil;
                changed = true;
            }
        }
    }
    (*Original)(command, changed ? &copy : info);
}

template <typename Function>
void hook(void* library, const char* name, void* replacement, Function& original) {
    void* target = library ? dlsym(library, name) : nullptr;
    if (!target) return;
    int result = robian::engine::hookFunction(target, replacement, reinterpret_cast<void**>(&original));
    if (result) original = nullptr;
    MSAA_VK_LOG(result ? ANDROID_LOG_WARN : ANDROID_LOG_INFO, "Hook %s target=%p result=%d", name, target, result);
}
}  // namespace

void installVulkan() {
    static std::once_flag once;
    std::call_once(once, [] {
        void* vulkan = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        if (!vulkan) return;
        physicalProperties =
            reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(dlsym(vulkan, "vkGetPhysicalDeviceProperties"));
        copyImage = reinterpret_cast<PFN_vkCmdCopyImage>(dlsym(vulkan, "vkCmdCopyImage"));
        hook(vulkan, "vkCreateImage", reinterpret_cast<void*>(createdImage), createImageVk);
        hook(vulkan, "vkCreateImageView", reinterpret_cast<void*>(createdView), createViewVk);
        hook(vulkan, "vkCreateRenderPass", reinterpret_cast<void*>(createdPass), createPassVk);
        hook(vulkan, "vkCreateRenderPass2", reinterpret_cast<void*>(&createdPass2<&createPass2Vk>), createPass2Vk);
        hook(vulkan, "vkCreateGraphicsPipelines", reinterpret_cast<void*>(createdPipelines), createPipelinesVk);
        hook(vulkan, "vkCmdBeginRenderPass", reinterpret_cast<void*>(beganPass), beginPassVk);
        hook(vulkan, "vkCmdBeginRenderPass2", reinterpret_cast<void*>(&beganPass2<&beginPass2Vk>), beginPass2Vk);
        hook(vulkan, "vkCmdResolveImage", reinterpret_cast<void*>(resolvedImage), resolveVk);
        hook(vulkan, "vkCmdResolveImage2", reinterpret_cast<void*>(&resolvedImage2<&resolve2Vk>), resolve2Vk);
        hook(vulkan, "vkCmdBeginRendering", reinterpret_cast<void*>(&beganRendering<&beginRenderingVk>),
             beginRenderingVk);
        active = true;
    });
}

void chainVulkan(void* (*chain)(const char* name, void* original)) {
#define CHAIN(symbol, original) \
    original = reinterpret_cast<decltype(original)>(chain(symbol, reinterpret_cast<void*>(original)));
    CHAIN("vkCreateImage", createImageVk)
    CHAIN("vkCreateImageView", createViewVk)
    CHAIN("vkCreateRenderPass", createPassVk)
    CHAIN("vkCreateRenderPass2", createPass2Vk)
    CHAIN("vkCreateGraphicsPipelines", createPipelinesVk)
    CHAIN("vkCmdBeginRenderPass", beginPassVk)
    CHAIN("vkCmdBeginRenderPass2", beginPass2Vk)
    CHAIN("vkCmdResolveImage", resolveVk)
    CHAIN("vkCmdBeginRendering", beginRenderingVk)
#undef CHAIN
}

void deviceCreated(VkPhysicalDevice physical, VkDevice device) {
    if (!active.load(std::memory_order_relaxed) || !physicalProperties || !physical || !device) return;
    VkPhysicalDeviceProperties properties{};
    physicalProperties(physical, &properties);
    VkSampleCountFlags counts =
        properties.limits.framebufferColorSampleCounts & properties.limits.framebufferDepthSampleCounts;
    std::lock_guard<std::mutex> lock(mutex);
    deviceCounts[device] = counts | VK_SAMPLE_COUNT_1_BIT;
    MSAA_VK_LOG(ANDROID_LOG_INFO, "Vulkan device %p sample counts 0x%x, limit %d", device, counts, limit());
}

void deviceDestroyed(VkDevice device) {
    std::lock_guard<std::mutex> lock(mutex);
    deviceCounts.erase(device);
}

void* routeVulkan(const char* name, void* resolved) {
    if (!active.load(std::memory_order_relaxed) || !name || !resolved || std::strncmp(name, "vk", 2) != 0)
        return nullptr;
#define ROUTE(symbol, original, replacement)                                                    \
    if (std::strcmp(name, symbol) == 0) {                                                       \
        /* Without an export to hook, the original is one driver's own function: */             \
        /* another loader's handles must not reach it. */                                       \
        static std::atomic<int> owner{-1};                                                      \
        if (!original) {                                                                        \
            original = reinterpret_cast<decltype(original)>(                                    \
                robian::scene_capture::route(name, robian::render_log::route(name, resolved))); \
            owner = routedVulkanLoader;                                                         \
        }                                                                                       \
        if (owner >= 0 && owner != routedVulkanLoader) return nullptr;                          \
        return reinterpret_cast<void*>(replacement);                                            \
    }
    ROUTE("vkCreateImage", createImageVk, createdImage)
    ROUTE("vkCreateImageView", createViewVk, createdView)
    ROUTE("vkCreateRenderPass", createPassVk, createdPass)
    ROUTE("vkCreateRenderPass2", createPass2Vk, (&createdPass2<&createPass2Vk>))
    ROUTE("vkCreateRenderPass2KHR", createPass2KhrVk, (&createdPass2<&createPass2KhrVk>))
    ROUTE("vkCreateGraphicsPipelines", createPipelinesVk, createdPipelines)
    ROUTE("vkCmdBeginRenderPass", beginPassVk, beganPass)
    ROUTE("vkCmdBeginRenderPass2", beginPass2Vk, (&beganPass2<&beginPass2Vk>))
    ROUTE("vkCmdBeginRenderPass2KHR", beginPass2KhrVk, (&beganPass2<&beginPass2KhrVk>))
    ROUTE("vkCmdResolveImage", resolveVk, resolvedImage)
    ROUTE("vkCmdResolveImage2", resolve2Vk, (&resolvedImage2<&resolve2Vk>))
    ROUTE("vkCmdResolveImage2KHR", resolve2KhrVk, (&resolvedImage2<&resolve2KhrVk>))
    ROUTE("vkCmdBeginRendering", beginRenderingVk, (&beganRendering<&beginRenderingVk>))
    ROUTE("vkCmdBeginRenderingKHR", beginRenderingKhrVk, (&beganRendering<&beginRenderingKhrVk>))
#undef ROUTE
    return nullptr;
}
}  // namespace virtual_msaa
