// Captures the depth buffer and the picture before the HUD from a Vulkan
// game's frame (see README.md in this directory).
#define VK_USE_PLATFORM_ANDROID_KHR 1
#include "vulkan.h"
#include "scenecapture.h"
#include <android/log.h>
#include <dlfcn.h>
#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#define SCENE_LOG(level, ...) __android_log_print(level, "SceneCapture", __VA_ARGS__)

namespace robian::scene_capture {
namespace {

constexpr int kSlots = 6;
constexpr size_t kMaxFinalImages = 8;
constexpr size_t kMaxPresented = 4;
// Presents without a reader after which nothing is copied.
constexpr uint64_t kReaderGone = 30;
// Captures after which a buffer of an old size is surely done with.
constexpr uint64_t kRetireAfter = 16;
constexpr uint32_t kFormatBlob = 0x21;
constexpr uint64_t kUsage = (1ULL << 24) | 2ULL;  // GPU_DATA_BUFFER | CPU_READ_RARELY

thread_local int tInternal = 0;

// Same layout as AHardwareBuffer_Desc: API 26, resolved at run time.
struct BufferDesc {
    uint32_t width, height, layers, format;
    uint64_t usage;
    uint32_t stride, rfu0;
    uint64_t rfu1;
};
struct Ndk {
    int (*allocate)(const BufferDesc*, AHardwareBuffer**) = nullptr;
    void (*acquire)(AHardwareBuffer*) = nullptr;
    void (*release)(AHardwareBuffer*) = nullptr;
    bool ok = false;
};
const Ndk& ndk() {
    static const Ndk api = [] {
        Ndk a;
        void* library = dlopen("libnativewindow.so", RTLD_NOW | RTLD_LOCAL);
        if (!library) library = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        if (!library) return a;
        a.allocate = reinterpret_cast<decltype(a.allocate)>(dlsym(library, "AHardwareBuffer_allocate"));
        a.acquire = reinterpret_cast<decltype(a.acquire)>(dlsym(library, "AHardwareBuffer_acquire"));
        a.release = reinterpret_cast<decltype(a.release)>(dlsym(library, "AHardwareBuffer_release"));
        a.ok = a.allocate && a.acquire && a.release;
        return a;
    }();
    return api;
}

#define SCENE_DEVICE_API(X)                                                                                            \
    X(CreateBuffer)                                                                                                    \
    X(DestroyBuffer) X(AllocateMemory) X(FreeMemory) X(BindBufferMemory) X(CmdPipelineBarrier) X(CmdCopyImageToBuffer) \
        X(GetAndroidHardwareBufferPropertiesANDROID)
struct Device {
    VkDevice handle = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memory{};
#define SCENE_DECLARE(name) PFN_vk##name name = nullptr;
    SCENE_DEVICE_API(SCENE_DECLARE)
#undef SCENE_DECLARE
};

struct Image {
    VkDevice device = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0;
    bool plain = false;   // one 2D layer and sample, may be copied from
    float farthest = -1;  // what its depth was last cleared to
};
struct View {
    VkImage image = VK_NULL_HANDLE;
    uint32_t mip = 0, layer = 0;
};
struct Attachment {
    uint32_t index = VK_ATTACHMENT_UNUSED;
    bool loaded = false, cleared = false;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;  // when the pass begins
};
struct Pass {
    Attachment color, depth;
};

// A buffer the frame is copied into. The GPU may still write the slot of a
// frame nobody took: later copies come after it on the same queue.
struct Slot {
    enum State { Free, Recorded, Presented, Held } state = Free;
    std::shared_ptr<Device> device;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    Frame frame;
    uint64_t used = 0;
};
// An image the game copies to the screen: passes drawn into it since the last
// copy, the command buffer they are recorded in, and this frame's capture.
// Within one command buffer the order of recording is the GPU's; a frame
// recorded across several is not captured.
struct Final {
    int passes = 0, slot = -1;
    VkCommandBuffer commands = VK_NULL_HANDLE;
};
struct Presented {
    int64_t startNs;
    int slot;
};

std::mutex gMutex;
std::map<VkDevice, std::shared_ptr<Device>> gDevices;
std::unordered_map<VkImage, Image> gImages;
std::unordered_map<VkImageView, View> gViews;
std::unordered_map<VkRenderPass, Pass> gPasses;
std::unordered_map<VkFramebuffer, std::vector<VkImageView>> gFramebuffers;
std::unordered_map<VkSwapchainKHR, std::vector<VkImage>> gSwapchains;
std::unordered_map<VkImage, int> gScreens;  // swapchain image -> the capture of the frame in it
std::map<VkImage, Final> gFinals;
Slot gSlots[kSlots];
std::vector<Slot> gRetired;
std::deque<Presented> gPresented;
uint64_t gCaptures = 0, gSlotIds = 0;
uint64_t gPresents = 0, gAskedAt = 0;  // presents so far, and when a reader last asked
bool gAsked = false;
Stats gStats;
bool gAnnounced = false, gFailed = false;

bool depthOf(VkFormat format, Depth& out, size_t& bytes) {
    switch (format) {
        case VK_FORMAT_D32_SFLOAT:
        case VK_FORMAT_D32_SFLOAT_S8_UINT:
            out = Depth::Float32;
            bytes = 4;
            return true;
        case VK_FORMAT_X8_D24_UNORM_PACK32:
        case VK_FORMAT_D24_UNORM_S8_UINT:
            out = Depth::Unorm24;
            bytes = 4;
            return true;
        case VK_FORMAT_D16_UNORM:
        case VK_FORMAT_D16_UNORM_S8_UINT:
            out = Depth::Unorm16;
            bytes = 2;
            return true;
        default:
            return false;
    }
}
bool colorOf(VkFormat format, Color& out) {
    switch (format) {
        case VK_FORMAT_R8G8B8A8_UNORM:
        case VK_FORMAT_R8G8B8A8_SRGB:
            out = Color::Rgba8;
            return true;
        case VK_FORMAT_B8G8R8A8_UNORM:
        case VK_FORMAT_B8G8R8A8_SRGB:
            out = Color::Bgra8;
            return true;
        case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
            out = Color::Rgb10A2;
            return true;
        default:
            return false;
    }
}
bool hasStencil(VkFormat format) {
    return format == VK_FORMAT_D32_SFLOAT_S8_UINT || format == VK_FORMAT_D24_UNORM_S8_UINT ||
           format == VK_FORMAT_D16_UNORM_S8_UINT;
}

// ---- Slots (gMutex held) ----

void destroy(Slot& slot) {
    if (slot.device) {
        if (slot.buffer) slot.device->DestroyBuffer(slot.device->handle, slot.buffer, nullptr);
        if (slot.memory) slot.device->FreeMemory(slot.device->handle, slot.memory, nullptr);
    }
    if (slot.frame.buffer) ndk().release(slot.frame.buffer);
    slot = {};
}
void freeSlot(int index) {
    if (index >= 0 && gSlots[index].state != Slot::Held) gSlots[index].state = Slot::Free;
}

void dropFinal(VkImage image) {
    auto found = gFinals.find(image);
    if (found == gFinals.end()) return;
    freeSlot(found->second.slot);
    gFinals.erase(found);
}
void dropScreens(const std::vector<VkImage>& images) {
    for (VkImage image : images) {
        auto screen = gScreens.find(image);
        if (screen == gScreens.end()) continue;
        freeSlot(screen->second);
        gScreens.erase(screen);
    }
}

bool allocate(Slot& slot, const std::shared_ptr<Device>& device, size_t bytes) {
    const Device& d = *device;
    slot.device = device;
    BufferDesc description{};
    description.width = uint32_t(bytes);
    description.height = description.layers = 1;
    description.format = kFormatBlob;
    description.usage = kUsage;
    if (ndk().allocate(&description, &slot.frame.buffer) != 0 || !slot.frame.buffer) {
        slot.frame.buffer = nullptr;
        return false;
    }
    VkAndroidHardwareBufferPropertiesANDROID properties{};
    properties.sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID;
    if (d.GetAndroidHardwareBufferPropertiesANDROID(d.handle, slot.frame.buffer, &properties) != VK_SUCCESS)
        return false;

    VkExternalMemoryBufferCreateInfo external{};
    external.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO;
    external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.pNext = &external;
    info.size = bytes;
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (d.CreateBuffer(d.handle, &info, nullptr, &slot.buffer) != VK_SUCCESS) return false;

    uint32_t type = 0;
    while (type < d.memory.memoryTypeCount && !(properties.memoryTypeBits & (1u << type))) ++type;
    if (type == d.memory.memoryTypeCount) return false;
    VkImportAndroidHardwareBufferInfoANDROID import{};
    import.sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID;
    import.buffer = slot.frame.buffer;
    VkMemoryAllocateInfo allocation{};
    allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocation.pNext = &import;
    allocation.allocationSize = properties.allocationSize;
    allocation.memoryTypeIndex = type;
    return d.AllocateMemory(d.handle, &allocation, nullptr, &slot.memory) == VK_SUCCESS &&
           d.BindBufferMemory(d.handle, slot.buffer, slot.memory, 0) == VK_SUCCESS;
}

// A free slot with room for |bytes|, the longest unused one; -1 when all are
// in use or memory is out.
int takeSlot(const std::shared_ptr<Device>& device, size_t bytes) {
    for (auto it = gRetired.begin(); it != gRetired.end();) {
        if (it->used + kRetireAfter > gCaptures) {
            ++it;
            continue;
        }
        destroy(*it);
        it = gRetired.erase(it);
    }
    auto longestFree = [] {
        int best = -1;
        for (int i = 0; i < kSlots; ++i)
            if (gSlots[i].state == Slot::Free && (best < 0 || gSlots[i].used < gSlots[best].used)) best = i;
        return best;
    };
    int best = longestFree();
    if (best < 0) {
        // Captures of frames cut short: their image never went to the screen
        // and may be gone.
        for (auto& [image, final] : gFinals) {
            freeSlot(final.slot);
            final.slot = -1;
        }
        best = longestFree();
    }
    if (best < 0) {
        ++gStats.noSlot;
        return -1;
    }
    Slot& slot = gSlots[best];
    if (slot.buffer && (slot.device != device || slot.frame.bytes != bytes)) {
        gRetired.push_back(slot);
        slot = {};
    }
    if (!slot.buffer) {
        if (!allocate(slot, device, bytes)) {
            destroy(slot);
            gFailed = true;
            SCENE_LOG(ANDROID_LOG_WARN, "No shared buffer of %zu bytes; the scene is not captured", bytes);
            return -1;
        }
        slot.frame.bytes = bytes;
        slot.frame.slot = ++gSlotIds;
    }
    slot.used = ++gCaptures;
    return best;
}

// ---- The copy ----

VkImageMemoryBarrier imageBarrier(VkImage image, VkImageAspectFlags aspect, const View& view, VkImageLayout from,
                                  VkImageLayout to, bool before) {
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = before ? VK_ACCESS_MEMORY_WRITE_BIT : 0;
    barrier.dstAccessMask =
        before ? VK_ACCESS_TRANSFER_READ_BIT : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {aspect, view.mip, 1, view.layer, 1};
    return barrier;
}

// Copies only: no pipeline, descriptor or dynamic state of the game's command
// buffer changes.
int capture(VkCommandBuffer commands, const Pass& pass, const View& colorView, const View& depthView) {
    const Image& color = gImages[colorView.image];
    const Image& depth = gImages[depthView.image];
    auto device = gDevices.find(color.device);
    if (device == gDevices.end()) return -1;
    Frame frame;
    size_t depthTexel = 0;
    if (!colorOf(color.format, frame.color) || !depthOf(depth.format, frame.depth, depthTexel)) return -1;
    const size_t pixels = size_t(color.width) * color.height;
    frame.colorOffset = (pixels * depthTexel + 255) & ~size_t(255);
    const int index = takeSlot(device->second, frame.colorOffset + pixels * 4);
    if (index < 0) return -1;
    Slot& slot = gSlots[index];
    slot.state = Slot::Recorded;
    slot.frame.width = int(color.width);
    slot.frame.height = int(color.height);
    slot.frame.depth = frame.depth;
    slot.frame.color = frame.color;
    slot.frame.depthOffset = 0;
    slot.frame.colorOffset = frame.colorOffset;
    slot.frame.farthest = depth.farthest;

    const Device& d = *device->second;
    const VkImageAspectFlags depthAspects =
        VK_IMAGE_ASPECT_DEPTH_BIT | (hasStencil(depth.format) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
    const VkImageLayout source = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    const VkImageMemoryBarrier before[] = {
        imageBarrier(colorView.image, VK_IMAGE_ASPECT_COLOR_BIT, colorView, pass.color.layout, source, true),
        imageBarrier(depthView.image, depthAspects, depthView, pass.depth.layout, source, true)};
    VkBufferMemoryBarrier target{};
    target.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    target.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    target.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    target.srcQueueFamilyIndex = target.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    target.buffer = slot.buffer;
    target.size = VK_WHOLE_SIZE;
    d.CmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1,
                         &target, 2, before);

    VkBufferImageCopy region{};
    region.imageExtent = {color.width, color.height, 1};
    region.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, depthView.mip, depthView.layer, 1};
    d.CmdCopyImageToBuffer(commands, depthView.image, source, slot.buffer, 1, &region);
    region.bufferOffset = frame.colorOffset;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, colorView.mip, colorView.layer, 1};
    d.CmdCopyImageToBuffer(commands, colorView.image, source, slot.buffer, 1, &region);

    // Readers outside this device wait for the frame's fence.
    target.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    const VkImageMemoryBarrier after[] = {
        imageBarrier(colorView.image, VK_IMAGE_ASPECT_COLOR_BIT, colorView, source, pass.color.layout, false),
        imageBarrier(depthView.image, depthAspects, depthView, source, pass.depth.layout, false)};
    d.CmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 1,
                         &target, 2, after);
    if (!gAnnounced) {
        gAnnounced = true;
        SCENE_LOG(ANDROID_LOG_INFO, "Capturing %ux%u: depth format %d, picture format %d", color.width, color.height,
                  int(depth.format), int(color.format));
    }
    return index;
}

void depthCleared(VkImage image, float to) {
    auto found = gImages.find(image);
    if (found != gImages.end()) found->second.farthest = to;
}

// The pass that draws the HUD: it goes on drawing into the finished picture
// (another pass drew it since the last copy to the screen) and still has the
// scene's depth attached. Both must be loaded, so both hold this frame.
void beginning(VkCommandBuffer commands, const VkRenderPassBeginInfo* begin) {
    if (tInternal > 0 || !begin) return;
    std::lock_guard<std::mutex> lock(gMutex);
    if (gFailed) return;
    auto pass = gPasses.find(begin->renderPass);
    auto framebuffer = gFramebuffers.find(begin->framebuffer);
    if (pass == gPasses.end() || framebuffer == gFramebuffers.end()) return;
    const std::vector<VkImageView>& views = framebuffer->second;
    const Attachment& color = pass->second.color;
    const Attachment& depth = pass->second.depth;
    if (depth.cleared && depth.index < views.size() && depth.index < begin->clearValueCount && begin->pClearValues) {
        auto view = gViews.find(views[depth.index]);
        if (view != gViews.end()) depthCleared(view->second.image, begin->pClearValues[depth.index].depthStencil.depth);
    }
    if (gFinals.empty()) return;
    if (color.index >= views.size()) return;
    auto colorView = gViews.find(views[color.index]);
    if (colorView == gViews.end()) return;
    auto final = gFinals.find(colorView->second.image);
    if (final == gFinals.end()) return;
    if (final->second.commands != commands) {
        freeSlot(final->second.slot);
        if (final->second.passes > 0) ++gStats.apart;
        final->second = {};
        final->second.commands = commands;
    }
    const bool drawn = final->second.passes++ > 0;
    if (!drawn || final->second.slot >= 0 || !color.loaded || !depth.loaded || depth.index >= views.size()) return;
    auto depthView = gViews.find(views[depth.index]);
    if (depthView == gViews.end()) return;
    const Image& picture = gImages[colorView->second.image];
    const Image& scene = gImages[depthView->second.image];
    if (!picture.plain || !scene.plain || picture.width != scene.width || picture.height != scene.height) return;
    if (!gAsked || gPresents - gAskedAt > kReaderGone) return;
    final->second.slot = capture(commands, pass->second, colorView->second, depthView->second);
}

void copied(VkCommandBuffer commands, VkImage from, VkImage to) {
    if (tInternal > 0) return;
    std::lock_guard<std::mutex> lock(gMutex);
    auto screen = gScreens.find(to);
    if (screen == gScreens.end()) return;
    auto found = gFinals.find(from);
    if (found == gFinals.end()) {
        while (gFinals.size() >= kMaxFinalImages) dropFinal(gFinals.begin()->first);
        found = gFinals.emplace(from, Final{}).first;
    }
    freeSlot(screen->second);  // a frame recorded into this image and never presented
    Final& final = found->second;
    if (final.passes > 0 && final.commands != commands) {
        ++gStats.apart;
        freeSlot(final.slot);
        final.slot = -1;
    }
    screen->second = final.slot;
    final = {};
}

// ---- Hooks: slot 0 behind an export hook, slot 1 behind a proc address ----

enum Function {
    kCreateImage,
    kCreateView,
    kCreatePass,
    kCreateFramebuffer,
    kSwapchainImages,
    kBeginPass,
    kCopyImage,
    kBlitImage,
    kClearDepth,
    kFunctions
};
void* gOriginals[kFunctions][2];
void* gTargets[kFunctions];
template <class F>
F original(Function function, int slot) {
    return reinterpret_cast<F>(gOriginals[function][slot]);
}

template <int S>
VkResult createImage(VkDevice device, const VkImageCreateInfo* info, const VkAllocationCallbacks* allocator,
                     VkImage* out) {
    const VkResult result = original<PFN_vkCreateImage>(kCreateImage, S)(device, info, allocator, out);
    if (result == VK_SUCCESS && info && out) {
        std::lock_guard<std::mutex> lock(gMutex);
        dropFinal(*out);  // the handle of an image that is gone
        gImages[*out] = {device, info->format, info->extent.width, info->extent.height,
                         info->imageType == VK_IMAGE_TYPE_2D && info->samples == VK_SAMPLE_COUNT_1_BIT &&
                             (info->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) &&
                             !(info->flags & VK_IMAGE_CREATE_PROTECTED_BIT)};
    }
    return result;
}
template <int S>
VkResult createView(VkDevice device, const VkImageViewCreateInfo* info, const VkAllocationCallbacks* allocator,
                    VkImageView* out) {
    const VkResult result = original<PFN_vkCreateImageView>(kCreateView, S)(device, info, allocator, out);
    if (result == VK_SUCCESS && info && out) {
        std::lock_guard<std::mutex> lock(gMutex);
        gViews[*out] = {info->image, info->subresourceRange.baseMipLevel, info->subresourceRange.baseArrayLayer};
    }
    return result;
}
template <int S>
VkResult createPass(VkDevice device, const VkRenderPassCreateInfo* info, const VkAllocationCallbacks* allocator,
                    VkRenderPass* out) {
    const VkResult result = original<PFN_vkCreateRenderPass>(kCreatePass, S)(device, info, allocator, out);
    if (result != VK_SUCCESS || !info || !out) return result;
    Pass pass;
    auto attachment = [&](const VkAttachmentReference* reference, Attachment& to) {
        if (!reference || reference->attachment >= info->attachmentCount) return;
        const VkAttachmentDescription& description = info->pAttachments[reference->attachment];
        to = {
            reference->attachment,
            description.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD && description.initialLayout != VK_IMAGE_LAYOUT_UNDEFINED,
            description.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR, description.initialLayout};
    };
    if (info->subpassCount > 0) {
        const VkSubpassDescription& first = info->pSubpasses[0];
        if (first.colorAttachmentCount == 1) attachment(first.pColorAttachments, pass.color);
        attachment(first.pDepthStencilAttachment, pass.depth);
    }
    std::lock_guard<std::mutex> lock(gMutex);
    gPasses[*out] = pass;
    return result;
}
template <int S>
VkResult createFramebuffer(VkDevice device, const VkFramebufferCreateInfo* info, const VkAllocationCallbacks* allocator,
                           VkFramebuffer* out) {
    const VkResult result = original<PFN_vkCreateFramebuffer>(kCreateFramebuffer, S)(device, info, allocator, out);
    if (result != VK_SUCCESS || !info || !out) return result;
    std::vector<VkImageView> views;
    if (!(info->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT) && info->pAttachments)
        views.assign(info->pAttachments, info->pAttachments + info->attachmentCount);
    std::lock_guard<std::mutex> lock(gMutex);
    gFramebuffers[*out] = std::move(views);
    return result;
}
template <int S>
VkResult swapchainImages(VkDevice device, VkSwapchainKHR swapchain, uint32_t* count, VkImage* images) {
    const VkResult result =
        original<PFN_vkGetSwapchainImagesKHR>(kSwapchainImages, S)(device, swapchain, count, images);
    if ((result != VK_SUCCESS && result != VK_INCOMPLETE) || !count || !images || tInternal > 0) return result;
    std::lock_guard<std::mutex> lock(gMutex);
    auto& known = gSwapchains[swapchain];
    if (known.size() == *count && std::equal(known.begin(), known.end(), images)) return result;
    dropScreens(known);
    known.assign(images, images + *count);
    for (VkImage image : known) gScreens[image] = -1;
    return result;
}
template <int S>
void beginPass(VkCommandBuffer commands, const VkRenderPassBeginInfo* begin, VkSubpassContents contents) {
    beginning(commands, begin);
    original<PFN_vkCmdBeginRenderPass>(kBeginPass, S)(commands, begin, contents);
}
template <int S>
void copyImage(VkCommandBuffer commands, VkImage from, VkImageLayout fromLayout, VkImage to, VkImageLayout toLayout,
               uint32_t count, const VkImageCopy* regions) {
    copied(commands, from, to);
    original<PFN_vkCmdCopyImage>(kCopyImage, S)(commands, from, fromLayout, to, toLayout, count, regions);
}
template <int S>
void blitImage(VkCommandBuffer commands, VkImage from, VkImageLayout fromLayout, VkImage to, VkImageLayout toLayout,
               uint32_t count, const VkImageBlit* regions, VkFilter filter) {
    copied(commands, from, to);
    original<PFN_vkCmdBlitImage>(kBlitImage, S)(commands, from, fromLayout, to, toLayout, count, regions, filter);
}

template <int S>
void clearDepth(VkCommandBuffer commands, VkImage image, VkImageLayout layout, const VkClearDepthStencilValue* value,
                uint32_t count, const VkImageSubresourceRange* ranges) {
    if (tInternal == 0 && value) {
        std::lock_guard<std::mutex> lock(gMutex);
        depthCleared(image, value->depth);
    }
    original<PFN_vkCmdClearDepthStencilImage>(kClearDepth, S)(commands, image, layout, value, count, ranges);
}

struct Entry {
    const char* name;
    void* wrapper[2];
};
#define SCENE_ENTRY(name, function)                                                            \
    {                                                                                          \
        name, { reinterpret_cast<void*>(&function<0>), reinterpret_cast<void*>(&function<1>) } \
    }
const Entry kEntries[kFunctions] = {
    SCENE_ENTRY("vkCreateImage", createImage),
    SCENE_ENTRY("vkCreateImageView", createView),
    SCENE_ENTRY("vkCreateRenderPass", createPass),
    SCENE_ENTRY("vkCreateFramebuffer", createFramebuffer),
    SCENE_ENTRY("vkGetSwapchainImagesKHR", swapchainImages),
    SCENE_ENTRY("vkCmdBeginRenderPass", beginPass),
    SCENE_ENTRY("vkCmdCopyImage", copyImage),
    SCENE_ENTRY("vkCmdBlitImage", blitImage),
    SCENE_ENTRY("vkCmdClearDepthStencilImage", clearDepth),
};
#undef SCENE_ENTRY
int indexOf(const char* name) {
    for (int i = 0; i < kFunctions; ++i)
        if (std::strcmp(kEntries[i].name, name) == 0) return i;
    return -1;
}
bool ours(int index, void* function) {
    return function == kEntries[index].wrapper[0] || function == kEntries[index].wrapper[1] ||
           (function && function == gTargets[index]);
}

const char* const kExtensions[] = {VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME,
                                   VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME,
                                   VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
                                   VK_KHR_SAMPLER_YCBCR_CONVERSION_EXTENSION_NAME,
                                   VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME,
                                   VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME,
                                   VK_KHR_BIND_MEMORY_2_EXTENSION_NAME,
                                   VK_KHR_MAINTENANCE1_EXTENSION_NAME};

}  // namespace

Internal::Internal() { ++tInternal; }
Internal::~Internal() { --tInternal; }

void* route(const char* name, void* resolved) {
    if (!enabled() || !name || !resolved) return resolved;
    const int index = indexOf(name);
    if (index < 0 || ours(index, resolved)) return resolved;
    void*& slot = gOriginals[index][1];
    if (!slot) slot = resolved;
    return slot == resolved ? kEntries[index].wrapper[1] : resolved;
}
void* behind(const char* name, void* original) {
    if (!enabled() || !name || !original) return original;
    const int index = indexOf(name);
    if (index < 0 || gOriginals[index][0] || ours(index, original)) return original;
    gOriginals[index][0] = original;
    return kEntries[index].wrapper[0];
}

VkResult createDevice(CreateDevice next, PFN_vkCreateDevice original, VkPhysicalDevice physical,
                      const VkDeviceCreateInfo* info, const VkAllocationCallbacks* allocator, VkDevice* out) {
    if (!enabled() || !info || !out || !ndk().ok) return next(original, physical, info, allocator, out);
    void* library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    auto symbol = [&](const char* name) { return library ? dlsym(library, name) : nullptr; };
    const auto enumerate =
        reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(symbol("vkEnumerateDeviceExtensionProperties"));
    const auto memory =
        reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(symbol("vkGetPhysicalDeviceMemoryProperties"));
    const auto deviceProc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(symbol("vkGetDeviceProcAddr"));
    std::vector<VkExtensionProperties> offered;
    uint32_t count = 0;
    if (enumerate && memory && deviceProc && enumerate(physical, nullptr, &count, nullptr) == VK_SUCCESS) {
        offered.resize(count);
        enumerate(physical, nullptr, &count, offered.data());
        offered.resize(count);
    }
    std::vector<const char*> names(info->ppEnabledExtensionNames,
                                   info->ppEnabledExtensionNames + info->enabledExtensionCount);
    bool buffers = false;
    for (const char* wanted : kExtensions) {
        const bool has = std::any_of(offered.begin(), offered.end(),
                                     [&](const auto& e) { return !std::strcmp(e.extensionName, wanted); });
        if (has && wanted == kExtensions[0]) buffers = true;
        if (has &&
            std::none_of(names.begin(), names.end(), [&](const char* name) { return !std::strcmp(name, wanted); }))
            names.push_back(wanted);
    }
    if (!buffers) {
        SCENE_LOG(ANDROID_LOG_WARN, "The driver cannot share buffers; the scene is not captured");
        return next(original, physical, info, allocator, out);
    }
    VkDeviceCreateInfo copy = *info;
    copy.enabledExtensionCount = uint32_t(names.size());
    copy.ppEnabledExtensionNames = names.data();
    const VkResult result = next(original, physical, &copy, allocator, out);
    if (result != VK_SUCCESS) {
        SCENE_LOG(ANDROID_LOG_WARN, "Device with shared buffers refused (%d); the scene is not captured", int(result));
        return next(original, physical, info, allocator, out);
    }
    auto device = std::make_shared<Device>();
    device->handle = *out;
    memory(physical, &device->memory);
    bool ok = true;
#define SCENE_LOAD(name)                                                         \
    device->name = reinterpret_cast<PFN_vk##name>(deviceProc(*out, "vk" #name)); \
    ok = ok && device->name;
    SCENE_DEVICE_API(SCENE_LOAD)
#undef SCENE_LOAD
    if (!ok) {
        SCENE_LOG(ANDROID_LOG_WARN, "Device functions missing; the scene is not captured");
        return result;
    }
    std::lock_guard<std::mutex> lock(gMutex);
    gDevices[*out] = device;
    return result;
}

void destroyDevice(VkDevice handle) {
    std::lock_guard<std::mutex> lock(gMutex);
    if (!gDevices.erase(handle)) return;
    auto here = [&](const Slot& slot) { return slot.device && slot.device->handle == handle; };
    for (Slot& slot : gSlots)
        if (here(slot)) destroy(slot);
    for (Slot& slot : gRetired)
        if (here(slot)) destroy(slot);
    gRetired.erase(std::remove_if(gRetired.begin(), gRetired.end(), [](const Slot& slot) { return !slot.device; }),
                   gRetired.end());
    gPresented.clear();
    gFinals.clear();
    gScreens.clear();
    gSwapchains.clear();
}

void destroySwapchain(VkSwapchainKHR swapchain) {
    if (!enabled()) return;
    std::lock_guard<std::mutex> lock(gMutex);
    auto found = gSwapchains.find(swapchain);
    if (found == gSwapchains.end()) return;
    dropScreens(found->second);
    gSwapchains.erase(found);
}

void presenting(const VkPresentInfoKHR& info, int64_t nowNs) {
    if (!enabled()) return;
    std::lock_guard<std::mutex> lock(gMutex);
    int slot = -1;
    for (uint32_t i = 0; i < info.swapchainCount; ++i) {
        auto swapchain = gSwapchains.find(info.pSwapchains[i]);
        if (swapchain == gSwapchains.end() || info.pImageIndices[i] >= swapchain->second.size()) continue;
        auto screen = gScreens.find(swapchain->second[info.pImageIndices[i]]);
        if (screen == gScreens.end()) continue;
        if (slot < 0)
            slot = screen->second;
        else
            freeSlot(screen->second);
        screen->second = -1;
    }
    ++gPresents;
    ++gStats.presented;
    if (slot >= 0) {
        gSlots[slot].state = Slot::Presented;
        ++gStats.captured;
    }
    // Frames without a capture count too: the next frame must not get this one's.
    gPresented.push_back({nowNs, slot});
    while (gPresented.size() > kMaxPresented) {
        freeSlot(gPresented.front().slot);
        gPresented.pop_front();
    }
}

bool acquire(int64_t stampNs, Frame& out) {
    std::lock_guard<std::mutex> lock(gMutex);
    gAsked = true;
    gAskedAt = gPresents;
    // A present queues its frame after it starts and before the next starts.
    int slot = -1;
    while (!gPresented.empty() && gPresented.front().startNs <= stampNs) {
        freeSlot(slot);
        slot = gPresented.front().slot;
        gPresented.pop_front();
    }
    if (slot < 0) return false;
    gSlots[slot].state = Slot::Held;
    out = gSlots[slot].frame;
    ndk().acquire(out.buffer);
    return true;
}
void release(const Frame& frame) {
    if (!frame.buffer) return;
    std::lock_guard<std::mutex> lock(gMutex);
    for (Slot& slot : gSlots)
        if (slot.frame.slot == frame.slot && slot.state == Slot::Held) slot.state = Slot::Free;
    ndk().release(frame.buffer);
}
Stats takeStats() {
    std::lock_guard<std::mutex> lock(gMutex);
    const Stats stats = gStats;
    gStats = {};
    return stats;
}

int hookCount() { return kFunctions; }
const char* hookName(int index) { return kEntries[index].name; }
void* hookWrapper(int index) { return kEntries[index].wrapper[0]; }
void setHook(int index, void* target, void* original) {
    if (target) gTargets[index] = target;
    gOriginals[index][0] = original;
}
void* hookOriginal(int index) { return gOriginals[index][0]; }

}  // namespace robian::scene_capture
