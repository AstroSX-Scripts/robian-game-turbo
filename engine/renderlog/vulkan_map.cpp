// Builds and writes the Vulkan frame map (see vulkan_map.h).
#include "vulkan_map.h"
#include "internal.h"
#include <algorithm>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace robian::render_log::frame_map {
namespace {
constexpr int kLinesPerFrame = 6;
constexpr size_t kMaxLines = 400;

struct Image {
    int number = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0, samples = 1;
    VkImageUsageFlags usage = 0;
    bool screen = false;
};
struct Attachment {
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t samples = 1;
    VkAttachmentLoadOp load = VK_ATTACHMENT_LOAD_OP_LOAD, stencilLoad = VK_ATTACHMENT_LOAD_OP_LOAD;
    VkAttachmentStoreOp store = VK_ATTACHMENT_STORE_OP_STORE, stencilStore = VK_ATTACHMENT_STORE_OP_STORE;
};
struct RenderPass {
    std::vector<Attachment> attachments;
    uint32_t subpasses = 1;
};
struct Framebuffer {
    uint32_t width = 0, height = 0;
    std::vector<VkImageView> views;
};
struct Pipeline {
    bool test = false, write = false, bounds = false;
    VkCompareOp compare = VK_COMPARE_OP_NEVER;
};

struct Draws {
    long long draws = 0, vertices = 0, tested = 0, written = 0, bounded = 0;
    unsigned compares = 0;  // bit per VkCompareOp of the depth tested draws
    float viewportWidth = 0, viewportHeight = 0;

    void add(const Draws& other) {
        draws += other.draws;
        vertices += other.vertices;
        tested += other.tested;
        written += other.written;
        bounded += other.bounded;
        compares |= other.compares;
        if (other.viewportWidth * other.viewportHeight > viewportWidth * viewportHeight) {
            viewportWidth = other.viewportWidth;
            viewportHeight = other.viewportHeight;
        }
    }
};
struct Event {
    enum Kind { Pass, Inherited, Note, Dispatch, Execute } kind = Note;
    std::string text;
    Draws draws;
    long long count = 0;
    std::vector<VkCommandBuffer> secondaries;
};
struct Commands {
    unsigned epoch = 0;
    std::vector<Event> events;
    int pass = -1;  // the event draws go to
    Pipeline pipeline;
    float viewportWidth = 0, viewportHeight = 0;
};

std::mutex gObjects;
std::unordered_map<VkImage, Image> gImages;
std::unordered_map<VkImageView, VkImage> gViews;
std::unordered_map<VkRenderPass, RenderPass> gPasses;
std::unordered_map<VkFramebuffer, Framebuffer> gFramebuffers;
std::unordered_map<VkPipeline, Pipeline> gPipelines;
std::unordered_map<VkSwapchainKHR, Image> gSwapchains;
int gImageCount = 0;

std::mutex gCommandsMutex;
std::unordered_map<VkCommandBuffer, std::unique_ptr<Commands>> gCommands;  // never erased: threads keep pointers

std::atomic<unsigned> gEpoch{0};  // odd while recording
std::atomic<bool> gLastFrame{false};
int gFramesLeft = 0;

std::mutex gSubmitMutex;
std::vector<VkCommandBuffer> gSubmitted;
std::vector<Event> gFrameEvents;
int gUnknownBuffers = 0;
std::deque<std::string> gLines;

const char* name(VkAttachmentLoadOp op) {
    switch (op) {
        case VK_ATTACHMENT_LOAD_OP_LOAD:
            return "load";
        case VK_ATTACHMENT_LOAD_OP_CLEAR:
            return "clear";
        case VK_ATTACHMENT_LOAD_OP_DONT_CARE:
            return "dont_care";
        default:
            return "none";
    }
}
const char* name(VkAttachmentStoreOp op) {
    switch (op) {
        case VK_ATTACHMENT_STORE_OP_STORE:
            return "store";
        case VK_ATTACHMENT_STORE_OP_DONT_CARE:
            return "dont_care";
        default:
            return "none";
    }
}
const char* name(VkImageLayout layout, char* buffer, size_t size) {
    switch (layout) {
        case VK_IMAGE_LAYOUT_UNDEFINED:
            return "undefined";
        case VK_IMAGE_LAYOUT_GENERAL:
            return "general";
        case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
        case VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL:
            return "attachment";
        case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:
        case VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL:
            return "read_only";
        case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
            return "shader_read";
        case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
            return "transfer_src";
        case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
            return "transfer_dst";
        default:
            std::snprintf(buffer, size, "layout_%d", int(layout));
            return buffer;
    }
}
bool hasStencil(VkFormat format) {
    return format == VK_FORMAT_D16_UNORM_S8_UINT || format == VK_FORMAT_D24_UNORM_S8_UINT ||
           format == VK_FORMAT_D32_SFLOAT_S8_UINT;
}
Attachment attachmentOf(VkFormat format, VkSampleCountFlagBits samples, VkAttachmentLoadOp load,
                        VkAttachmentStoreOp store, VkAttachmentLoadOp stencilLoad, VkAttachmentStoreOp stencilStore) {
    Attachment a;
    a.format = format;
    a.samples = uint32_t(samples);
    a.load = load;
    a.store = store;
    a.stencilLoad = stencilLoad;
    a.stencilStore = stencilStore;
    return a;
}

// gObjects held.
std::string imageText(VkImage image) {
    auto found = gImages.find(image);
    if (found == gImages.end()) return "image?";
    const Image& i = found->second;
    char text[160];
    int length = std::snprintf(text, sizeof(text), "i%d %ux%u format %d", i.number, i.width, i.height, int(i.format));
    if (i.samples > 1) length += std::snprintf(text + length, sizeof(text) - length, " x%u", i.samples);
    if (isDepth(i.format))
        std::snprintf(text + length, sizeof(text) - length, " DEPTH%s%s%s",
                      i.usage & VK_IMAGE_USAGE_SAMPLED_BIT ? " sampled" : "",
                      i.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ? " copyable" : "",
                      i.usage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT ? " transient" : "");
    else if (i.screen)
        std::snprintf(text + length, sizeof(text) - length, " SCREEN");
    return text;
}
std::string textOf(VkImageView view) {
    auto found = gViews.find(view);
    return found == gViews.end() ? "view?" : imageText(found->second);
}
std::string opsText(const Attachment& a, const VkClearValue* clear) {
    std::string text = std::string(name(a.load));
    if (isDepth(a.format) && a.load == VK_ATTACHMENT_LOAD_OP_CLEAR && clear) {
        char value[32];
        std::snprintf(value, sizeof(value), "(%g)", clear->depthStencil.depth);
        text += value;
    }
    text += std::string("/") + name(a.store);
    if (hasStencil(a.format)) text += std::string(" stencil ") + name(a.stencilLoad) + "/" + name(a.stencilStore);
    return text;
}

Commands& commandsOf(VkCommandBuffer buffer) {
    thread_local VkCommandBuffer lastBuffer = VK_NULL_HANDLE;
    thread_local Commands* last = nullptr;
    if (buffer != lastBuffer || !last) {
        std::lock_guard<std::mutex> lock(gCommandsMutex);
        auto& slot = gCommands[buffer];
        if (!slot) slot = std::make_unique<Commands>();
        last = slot.get();
        lastBuffer = buffer;
    }
    return *last;
}
void reset(Commands& commands, unsigned epoch) {
    commands.epoch = epoch;
    commands.events.clear();
    commands.pass = -1;
    commands.pipeline = {};
    commands.viewportWidth = commands.viewportHeight = 0;
}
// The buffer's events, or null when it was begun before this map.
Commands* current(VkCommandBuffer buffer) {
    const unsigned epoch = gEpoch.load(std::memory_order_acquire);
    if (!(epoch & 1)) return nullptr;
    Commands& commands = commandsOf(buffer);
    return commands.epoch == epoch ? &commands : nullptr;
}
void startPass(Commands& commands, std::string text) {
    Event event;
    event.kind = Event::Pass;
    event.text = std::move(text);
    commands.events.push_back(std::move(event));
    commands.pass = int(commands.events.size()) - 1;
}
void note(Commands& commands, std::string text) {
    Event event;
    event.text = std::move(text);
    commands.events.push_back(std::move(event));
}

// gSubmitMutex held. |pass| is the frame event a secondary's draws belong to.
void append(VkCommandBuffer buffer, unsigned epoch, int pass, int depth) {
    Commands* commands = nullptr;
    {
        std::lock_guard<std::mutex> lock(gCommandsMutex);
        auto found = gCommands.find(buffer);
        if (found != gCommands.end()) commands = found->second.get();
    }
    if (!commands || commands->epoch != epoch) {
        ++gUnknownBuffers;
        return;
    }
    for (const Event& event : commands->events) {
        switch (event.kind) {
            case Event::Inherited:
                if (pass >= 0) {
                    gFrameEvents[pass].draws.add(event.draws);
                    break;
                }
                gFrameEvents.push_back(event);
                break;
            case Event::Execute:
                if (depth < 4)
                    for (VkCommandBuffer secondary : event.secondaries) append(secondary, epoch, pass, depth + 1);
                if (pass >= 0) gFrameEvents[pass].count += (long long)event.secondaries.size();
                break;
            case Event::Dispatch:
                if (!gFrameEvents.empty() && gFrameEvents.back().kind == Event::Dispatch)
                    gFrameEvents.back().count += event.count;
                else
                    gFrameEvents.push_back(event);
                break;
            default:
                gFrameEvents.push_back(event);
                if (event.kind == Event::Pass) pass = int(gFrameEvents.size()) - 1;
        }
    }
}

std::string lineOf(const Event& event) {
    char text[256];
    if (event.kind == Event::Dispatch) {
        std::snprintf(text, sizeof(text), "compute x%lld", event.count);
        return text;
    }
    if (event.kind == Event::Note) return event.text;
    const Draws& d = event.draws;
    int length = std::snprintf(text, sizeof(text), "%s draws %lld verts %lld",
                               event.kind == Event::Pass ? "pass" : "draws outside a known pass", d.draws, d.vertices);
    if (d.tested)
        length += std::snprintf(text + length, sizeof(text) - length, " depth test %lld write %lld compare 0x%x",
                                d.tested, d.written, d.compares);
    if (d.bounded) length += std::snprintf(text + length, sizeof(text) - length, " bounds %lld", d.bounded);
    if (d.viewportWidth > 0)
        length += std::snprintf(text + length, sizeof(text) - length, " viewport %.0fx%.0f", d.viewportWidth,
                                d.viewportHeight);
    if (event.count) std::snprintf(text + length, sizeof(text) - length, " secondaries %lld", event.count);
    return text + event.text;
}

void finish(long long frame) {
    std::lock_guard<std::mutex> lock(gSubmitMutex);
    int passes = 0;
    for (const Event& event : gFrameEvents) passes += event.kind == Event::Pass;
    char text[192];
    std::snprintf(text, sizeof(text),
                  "=== map begin f%lld: %d render passes, %zu command buffers submitted, %d recorded before the map",
                  frame, passes, gSubmitted.size(), gUnknownBuffers);
    gLines.push_back(text);
    size_t written = 0;
    for (const Event& event : gFrameEvents) {
        if (++written > kMaxLines) {
            std::snprintf(text, sizeof(text), "map: cut, %zu more lines", gFrameEvents.size() - kMaxLines);
            gLines.push_back(text);
            break;
        }
        std::snprintf(text, sizeof(text), "map %zu: ", written);
        gLines.push_back(text + lineOf(event));
    }
    std::snprintf(text, sizeof(text), "=== map end f%lld", frame);
    gLines.push_back(text);
    gFrameEvents.clear();
    gSubmitted.clear();
    gUnknownBuffers = 0;
}
}  // namespace

bool isDepth(VkFormat format) {
    switch (format) {
        case VK_FORMAT_D16_UNORM:
        case VK_FORMAT_X8_D24_UNORM_PACK32:
        case VK_FORMAT_D32_SFLOAT:
        case VK_FORMAT_D16_UNORM_S8_UINT:
        case VK_FORMAT_D24_UNORM_S8_UINT:
        case VK_FORMAT_D32_SFLOAT_S8_UINT:
            return true;
        default:
            return false;
    }
}

void image(VkImage image, const VkImageCreateInfo& info) {
    std::lock_guard<std::mutex> lock(gObjects);
    gImages[image] = {++gImageCount, info.format, info.extent.width, info.extent.height, uint32_t(info.samples),
                      info.usage,    false};
}
void swapchain(VkSwapchainKHR swapchain, const VkSwapchainCreateInfoKHR& info) {
    std::lock_guard<std::mutex> lock(gObjects);
    gSwapchains[swapchain] = {
        0, info.imageFormat, info.imageExtent.width, info.imageExtent.height, 1, info.imageUsage, true};
}
void swapchainImages(VkSwapchainKHR swapchain, uint32_t count, const VkImage* images) {
    std::lock_guard<std::mutex> lock(gObjects);
    Image info;
    auto found = gSwapchains.find(swapchain);
    if (found != gSwapchains.end()) info = found->second;
    info.screen = true;
    for (uint32_t i = 0; i < count; ++i) {
        auto known = gImages.find(images[i]);
        info.number = known != gImages.end() && known->second.screen ? known->second.number : ++gImageCount;
        gImages[images[i]] = info;
    }
}
void view(VkImageView view, VkImage image) {
    std::lock_guard<std::mutex> lock(gObjects);
    gViews[view] = image;
}
void renderPass(VkRenderPass pass, const VkRenderPassCreateInfo& info) {
    RenderPass out;
    out.subpasses = info.subpassCount;
    for (uint32_t i = 0; i < info.attachmentCount; ++i) {
        const auto& a = info.pAttachments[i];
        out.attachments.push_back(
            attachmentOf(a.format, a.samples, a.loadOp, a.storeOp, a.stencilLoadOp, a.stencilStoreOp));
    }
    std::lock_guard<std::mutex> lock(gObjects);
    gPasses[pass] = std::move(out);
}
void renderPass(VkRenderPass pass, const VkRenderPassCreateInfo2& info) {
    RenderPass out;
    out.subpasses = info.subpassCount;
    for (uint32_t i = 0; i < info.attachmentCount; ++i) {
        const auto& a = info.pAttachments[i];
        out.attachments.push_back(
            attachmentOf(a.format, a.samples, a.loadOp, a.storeOp, a.stencilLoadOp, a.stencilStoreOp));
    }
    std::lock_guard<std::mutex> lock(gObjects);
    gPasses[pass] = std::move(out);
}
void framebuffer(VkFramebuffer framebuffer, const VkFramebufferCreateInfo& info) {
    Framebuffer out;
    out.width = info.width;
    out.height = info.height;
    if (!(info.flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT) && info.pAttachments)
        out.views.assign(info.pAttachments, info.pAttachments + info.attachmentCount);
    std::lock_guard<std::mutex> lock(gObjects);
    gFramebuffers[framebuffer] = std::move(out);
}
void pipeline(VkPipeline pipeline, const VkGraphicsPipelineCreateInfo& info) {
    Pipeline out;
    if (const auto* depth = info.pDepthStencilState) {
        out.test = depth->depthTestEnable;
        out.write = depth->depthTestEnable && depth->depthWriteEnable;
        out.bounds = depth->depthBoundsTestEnable;
        out.compare = depth->depthCompareOp;
    }
    std::lock_guard<std::mutex> lock(gObjects);
    gPipelines[pipeline] = out;
}

std::string viewText(VkImageView view) {
    std::lock_guard<std::mutex> lock(gObjects);
    return textOf(view);
}
std::string renderPassText(VkRenderPass pass, bool* depth) {
    std::lock_guard<std::mutex> lock(gObjects);
    std::string text;
    if (depth) *depth = false;
    auto found = gPasses.find(pass);
    if (found == gPasses.end()) return " attachments?";
    for (size_t i = 0; i < found->second.attachments.size(); ++i) {
        const Attachment& a = found->second.attachments[i];
        if (depth && isDepth(a.format)) *depth = true;
        text += " [" + std::to_string(i) + " format " + std::to_string(int(a.format)) +
                (isDepth(a.format) ? " DEPTH x" : " x") + std::to_string(a.samples) + " " + opsText(a, nullptr) + "]";
    }
    return text;
}

bool recording() { return gEpoch.load(std::memory_order_acquire) & 1; }

void begin(VkCommandBuffer buffer) {
    const unsigned epoch = gEpoch.load(std::memory_order_acquire);
    if (epoch & 1) reset(commandsOf(buffer), epoch);
}
void beginPass(VkCommandBuffer buffer, const VkRenderPassBeginInfo& info) {
    Commands* commands = current(buffer);
    if (!commands) return;
    std::vector<VkImageView> views;
    char head[96];
    std::string text;
    {
        std::lock_guard<std::mutex> lock(gObjects);
        std::snprintf(head, sizeof(head), " area %ux%u", info.renderArea.extent.width, info.renderArea.extent.height);
        text = head;
        auto target = gFramebuffers.find(info.framebuffer);
        if (target != gFramebuffers.end()) views = target->second.views;
        const auto* node = static_cast<const VkBaseInStructure*>(info.pNext);
        for (int i = 0; views.empty() && node && i < 16; ++i, node = node->pNext) {
            if (node->sType != VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO) continue;
            const auto* imageless = reinterpret_cast<const VkRenderPassAttachmentBeginInfo*>(node);
            views.assign(imageless->pAttachments, imageless->pAttachments + imageless->attachmentCount);
        }
        auto pass = gPasses.find(info.renderPass);
        if (pass == gPasses.end())
            text += " | attachments?";
        else {
            if (pass->second.subpasses > 1) text += " subpasses " + std::to_string(pass->second.subpasses);
            for (size_t i = 0; i < pass->second.attachments.size(); ++i) {
                const VkClearValue* clear =
                    info.pClearValues && i < info.clearValueCount ? &info.pClearValues[i] : nullptr;
                text += " | " + (i < views.size() ? textOf(views[i]) : std::string("view?")) + " " +
                        opsText(pass->second.attachments[i], clear);
            }
        }
    }
    startPass(*commands, std::move(text));
}
void beginRendering(VkCommandBuffer buffer, const VkRenderingInfo& info) {
    Commands* commands = current(buffer);
    if (!commands) return;
    char head[96];
    std::snprintf(head, sizeof(head), " area %ux%u", info.renderArea.extent.width, info.renderArea.extent.height);
    std::string text = head;
    {
        std::lock_guard<std::mutex> lock(gObjects);
        auto add = [&](const VkRenderingAttachmentInfo* a, bool depth) {
            if (!a || a->imageView == VK_NULL_HANDLE) return;
            Attachment ops = attachmentOf(depth ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_UNDEFINED, VK_SAMPLE_COUNT_1_BIT,
                                          a->loadOp, a->storeOp, a->loadOp, a->storeOp);
            text += " | " + textOf(a->imageView) + " " + opsText(ops, &a->clearValue);
        };
        for (uint32_t i = 0; info.pColorAttachments && i < info.colorAttachmentCount; ++i)
            add(&info.pColorAttachments[i], false);
        add(info.pDepthAttachment, true);
    }
    startPass(*commands, std::move(text));
}
void bindPipeline(VkCommandBuffer buffer, VkPipeline pipeline) {
    Commands* commands = current(buffer);
    if (!commands) return;
    std::lock_guard<std::mutex> lock(gObjects);
    auto found = gPipelines.find(pipeline);
    commands->pipeline = found == gPipelines.end() ? Pipeline{} : found->second;
}
void viewport(VkCommandBuffer buffer, const VkViewport& viewport) {
    if (Commands* commands = current(buffer)) {
        commands->viewportWidth = viewport.width;
        commands->viewportHeight = viewport.height < 0 ? -viewport.height : viewport.height;
    }
}
void draw(VkCommandBuffer buffer, long long draws, long long vertices) {
    Commands* commands = current(buffer);
    if (!commands) return;
    if (commands->pass < 0) {
        Event event;
        event.kind = Event::Inherited;
        commands->events.push_back(std::move(event));
        commands->pass = int(commands->events.size()) - 1;
    }
    Draws one;
    one.draws = draws;
    one.vertices = vertices;
    if (commands->pipeline.test) {
        one.tested = draws;
        one.compares = 1u << unsigned(commands->pipeline.compare);
    }
    if (commands->pipeline.write) one.written = draws;
    if (commands->pipeline.bounds) one.bounded = draws;
    one.viewportWidth = commands->viewportWidth;
    one.viewportHeight = commands->viewportHeight;
    commands->events[commands->pass].draws.add(one);
}
void dispatch(VkCommandBuffer buffer) {
    Commands* commands = current(buffer);
    if (!commands) return;
    Event event;
    event.kind = Event::Dispatch;
    event.count = 1;
    commands->events.push_back(std::move(event));
}
void copy(VkCommandBuffer buffer, const char* what, VkImage from, VkImage to) {
    Commands* commands = current(buffer);
    if (!commands) return;
    std::string text;
    {
        std::lock_guard<std::mutex> lock(gObjects);
        text = std::string(what) + " " + imageText(from) + " -> " + imageText(to);
    }
    note(*commands, std::move(text));
}
void transition(VkCommandBuffer buffer, VkImage image, VkImageLayout from, VkImageLayout to) {
    if (from == to) return;
    Commands* commands = current(buffer);
    if (!commands) return;
    std::string text;
    {
        std::lock_guard<std::mutex> lock(gObjects);
        auto found = gImages.find(image);
        if (found == gImages.end() || !isDepth(found->second.format)) return;
        char a[24], b[24];
        text = "depth " + imageText(image) + ": " + name(from, a, sizeof(a)) + " -> " + name(to, b, sizeof(b));
    }
    note(*commands, std::move(text));
}
void execute(VkCommandBuffer buffer, uint32_t count, const VkCommandBuffer* secondaries) {
    Commands* commands = current(buffer);
    if (!commands || !secondaries) return;
    Event event;
    event.kind = Event::Execute;
    event.secondaries.assign(secondaries, secondaries + count);
    commands->events.push_back(std::move(event));
}
void submit(const std::vector<VkCommandBuffer>& buffers) {
    if (!gLastFrame.load(std::memory_order_acquire)) return;
    const unsigned epoch = gEpoch.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lock(gSubmitMutex);
    for (VkCommandBuffer buffer : buffers) {
        gSubmitted.push_back(buffer);
        append(buffer, epoch, -1, 0);
    }
}

void request() {
    if (recording()) return;
    {
        std::lock_guard<std::mutex> lock(gSubmitMutex);
        if (!gLines.empty()) return;  // the last map is still being written
    }
    gFramesLeft = 3;
    gEpoch.fetch_add(1, std::memory_order_release);
}
void frameEnd(long long frame) {
    if (recording()) {
        --gFramesLeft;
        if (gFramesLeft == 1) gLastFrame = true;
        if (gFramesLeft == 0) {
            gLastFrame = false;
            gEpoch.fetch_add(1, std::memory_order_release);
            finish(frame);
        }
    }
    for (int i = 0; i < kLinesPerFrame; ++i) {
        std::string line;
        {
            std::lock_guard<std::mutex> lock(gSubmitMutex);
            if (gLines.empty()) return;
            line = std::move(gLines.front());
            gLines.pop_front();
        }
        emit(line.c_str());
    }
}

}  // namespace robian::render_log::frame_map
