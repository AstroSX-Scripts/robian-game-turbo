#pragma once
// The frame map: one Vulkan frame as a short list of its render passes, copies
// and depth transitions, in the order the GPU runs them.
//
// Games record secondary command buffers on several threads, so the order of
// the calls says nothing about the order of the work. Each command buffer
// keeps its own events and the frame is put together when it is submitted.
#include <vulkan/vulkan.h>
#include <string>
#include <vector>

namespace robian::render_tap::frame_map {

// Objects, kept from the start of the game: a log read late still has them.
void image(VkImage image, const VkImageCreateInfo& info);
void swapchainImages(VkSwapchainKHR swapchain, uint32_t count, const VkImage* images);
void swapchain(VkSwapchainKHR swapchain, const VkSwapchainCreateInfoKHR& info);
void view(VkImageView view, VkImage image);
void renderPass(VkRenderPass pass, const VkRenderPassCreateInfo& info);
void renderPass(VkRenderPass pass, const VkRenderPassCreateInfo2& info);
void framebuffer(VkFramebuffer framebuffer, const VkFramebufferCreateInfo& info);
void pipeline(VkPipeline pipeline, const VkGraphicsPipelineCreateInfo& info);

std::string viewText(VkImageView view);
// The attachments of a render pass; |depth| tells whether one is a depth buffer.
std::string renderPassText(VkRenderPass pass, bool* depth);
bool isDepth(VkFormat format);

// Commands. Free while no map is being recorded.
bool recording();
void begin(VkCommandBuffer buffer);
void beginPass(VkCommandBuffer buffer, const VkRenderPassBeginInfo& info);
void beginRendering(VkCommandBuffer buffer, const VkRenderingInfo& info);
void bindPipeline(VkCommandBuffer buffer, VkPipeline pipeline);
void viewport(VkCommandBuffer buffer, const VkViewport& viewport);
void draw(VkCommandBuffer buffer, long long draws, long long vertices);
void dispatch(VkCommandBuffer buffer);
void copy(VkCommandBuffer buffer, const char* what, VkImage from, VkImage to);
void transition(VkCommandBuffer buffer, VkImage image, VkImageLayout from, VkImageLayout to);
void execute(VkCommandBuffer buffer, uint32_t count, const VkCommandBuffer* secondaries);
void submit(const std::vector<VkCommandBuffer>& buffers);

// Starts a map: it holds the third frame from here, so the command buffers
// recorded ahead of their frame are in it.
void request();
// At each frame end. Writes a finished map a few lines a frame: logcat drops
// lines of a process that writes hundreds at once.
void frameEnd(long long frame);

}  // namespace robian::render_tap::frame_map
