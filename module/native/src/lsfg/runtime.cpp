#include "runtime.h"
#include "direct_dispatch.h"
#include "shaders.h"
#include "../settings.h"
#include "../log.h"
#include "v3_1/context.hpp"
#include "v3_1p/context.hpp"
#include <array>
#include <algorithm>

namespace rtx::lsfg {
thread_local Functions *activeFunctions = nullptr;
namespace {
struct Graph {
    virtual ~Graph() = default;
    virtual void prepare(VkCommandBuffer command, uint64_t frame) = 0;
    virtual void generate(VkCommandBuffer command, uint64_t frame, uint32_t pass) = 0;
};
template<class Mipmaps, class Alpha, class Beta, class Gamma, class Delta, class Generate> struct Chain : Graph {
    Mipmaps mipmaps;
    std::array<Alpha, 7> alpha;
    Beta beta;
    std::array<Gamma, 7> gamma;
    std::array<Delta, 3> delta;
    Generate generateStage;
    Chain(LSFG::Vulkan &vk, LSFG::Core::Image first, LSFG::Core::Image second, LSFG::Core::Image output) {
        mipmaps = Mipmaps(vk, first, second);
        for (size_t i = 0; i < 7; ++i) alpha[i] = Alpha(vk, mipmaps.getOutImages().at(i));
        beta = Beta(vk, alpha[0].getOutImages());
        for (size_t i = 0; i < 7; ++i) {
            gamma[i] = Gamma(vk, alpha[6 - i].getOutImages(), beta.getOutImages().at(std::min<size_t>(6 - i, 5)),
                i == 0 ? std::nullopt : std::make_optional(gamma[i - 1].getOutImage()));
            if (i < 4) continue;
            delta[i - 4] = Delta(vk, alpha[6 - i].getOutImages(), beta.getOutImages().at(6 - i),
                i == 4 ? std::nullopt : std::make_optional(gamma[i - 1].getOutImage()),
                i == 4 ? std::nullopt : std::make_optional(delta[i - 5].getOutImage1()),
                i == 4 ? std::nullopt : std::make_optional(delta[i - 5].getOutImage2()));
        }
        generateStage = Generate(vk, first, second, gamma[6].getOutImage(), delta[2].getOutImage1(),
            delta[2].getOutImage2(), std::vector<LSFG::Core::Image>(vk.generationCount, output));
    }
    void prepare(VkCommandBuffer command, uint64_t frame) override {
        LSFG::Core::CommandBuffer buffer(command);
        mipmaps.Dispatch(buffer, frame);
        for (size_t i = 0; i < 7; ++i) alpha[6 - i].Dispatch(buffer, frame);
        beta.Dispatch(buffer, frame);
    }
    void generate(VkCommandBuffer command, uint64_t frame, uint32_t pass) override {
        LSFG::Core::CommandBuffer buffer(command);
        for (size_t i = 0; i < 7; ++i) {
            gamma[i].Dispatch(buffer, frame, pass);
            if (i >= 4) delta[i - 4].Dispatch(buffer, frame, pass);
        }
        generateStage.Dispatch(buffer, frame, pass);
    }
};
using Quality = Chain<LSFG_3_1::Shaders::Mipmaps, LSFG_3_1::Shaders::Alpha, LSFG_3_1::Shaders::Beta,
    LSFG_3_1::Shaders::Gamma, LSFG_3_1::Shaders::Delta, LSFG_3_1::Shaders::Generate>;
using Performance = Chain<LSFG_3_1P::Shaders::Mipmaps, LSFG_3_1P::Shaders::Alpha, LSFG_3_1P::Shaders::Beta,
    LSFG_3_1P::Shaders::Gamma, LSFG_3_1P::Shaders::Delta, LSFG_3_1P::Shaders::Generate>;
}
struct Runtime {
    Functions functions;
    std::unique_ptr<LSFG::Vulkan> vk;
    std::unique_ptr<Graph> graph;
    uint64_t nextFrame = 0, currentFrame = 0;
    bool fallbackReady = false;
};
bool initializeRuntime(fg::State &s) {
    try {
        auto source = shaders();
        if (!source || !s.device->lsfgCapable) return false;
        auto runtime = std::shared_ptr<Runtime>(new Runtime{}, [](Runtime *value) {
            Scope scope(value->functions); delete value;
        });
        runtime->functions.api = s.device->api;
        runtime->functions.memory = s.device->memory;
        runtime->functions.budget = std::make_shared<Budget>(Budget{s.imageMemoryBytes, uint64_t(settings().lsfg.memoryMiB) << 20});
        Scope scope(runtime->functions);
        LSFG::Core::Device device(s.device->handle, s.device->physical, s.device->family, s.device->lsfgNullDescriptor);
        float scale = 1.f / settings().lsfg.flowScale;
        runtime->vk = std::make_unique<LSFG::Vulkan>(LSFG::Vulkan{
            device, {}, LSFG::Core::DescriptorPool(device), s.multiplier - 1, scale, bool(settings().lsfg.hdr),
            LSFG::Pool::ShaderPool([source](const std::string &name) { return source->load(name); }),
            LSFG::Pool::ResourcePool(bool(settings().lsfg.hdr), scale)});
        LSFG::Core::Image first(s.frames[0].handle, s.frames[0].view, s.workExtent, s.format);
        LSFG::Core::Image second(s.frames[1].handle, s.frames[1].view, s.workExtent, s.format);
        VkFormat outputFormat = settings().lsfg.hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
        LSFG::Core::Image output(s.generated.handle, s.generated.view, s.workExtent, outputFormat);
        if (settings().lsfg.performance) runtime->graph = std::make_unique<Performance>(*runtime->vk, first, second, output);
        else runtime->graph = std::make_unique<Quality>(*runtime->vk, first, second, output);
        s.lsfg = std::move(runtime);
        RTX_INFO("[LSFG] direct Vulkan pipeline ready: model=3.1%s precision=%s native=%ux%u flow=%.2f x%u memory=%llu; no screen capture or overlay",
            settings().lsfg.performance ? "P" : "", source->fp16 ? "FP16" : "FP32", s.extent.width, s.extent.height,
            settings().lsfg.flowScale, s.multiplier, static_cast<unsigned long long>(runtimeMemory(s)));
        return true;
    } catch (const std::exception &error) {
        RTX_WARN("[LSFG] GPU setup failed: %s; native presentation retained", error.what());
        return false;
    }
}
bool prepareRuntime(fg::State &s) {
    try {
        auto &runtime = *s.lsfg;
        Scope scope(runtime.functions);
        if (!runtime.vk->device.supportsNullDescriptor() && !runtime.fallbackReady) {
            auto fallback = runtime.vk->device.getFallbackDescriptorImage();
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = fallback.handle(); barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(s.command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                0, 0, nullptr, 0, nullptr, 1, &barrier);
            VkClearColorValue zero{};
            vkCmdClearColorImage(s.command, fallback.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &barrier.subresourceRange);
            barrier.oldLayout = barrier.newLayout; barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(s.command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                0, 0, nullptr, 0, nullptr, 1, &barrier);
            fallback.setLayout(VK_IMAGE_LAYOUT_GENERAL); runtime.fallbackReady = true;
        }
        uint64_t frame = runtime.nextFrame;
        if ((frame & 1) != s.writeIndex) ++frame;
        if (!s.history) {
            runtime.graph->prepare(s.command, frame++);
            runtime.graph->prepare(s.command, frame++);
        }
        runtime.currentFrame = frame; runtime.nextFrame = frame + 1;
        runtime.graph->prepare(s.command, frame);
        return true;
    } catch (const std::exception &error) { RTX_WARN("[LSFG] prepare failed: %s", error.what()); return false; }
}
bool generateRuntime(fg::State &s, uint32_t pass, uint32_t count) {
    try {
        auto &runtime = *s.lsfg;
        Scope scope(runtime.functions);
        runtime.vk->resources.retimePhases(runtime.vk->device, float(s.multiplier) / float(count + 1));
        runtime.graph->generate(s.command, runtime.currentFrame, pass);
        return true;
    } catch (const std::exception &error) { RTX_WARN("[LSFG] generation failed: %s", error.what()); return false; }
}
uint64_t runtimeMemory(const fg::State &s) { return s.lsfg ? s.lsfg->functions.budget->used : s.imageMemoryBytes; }
}
