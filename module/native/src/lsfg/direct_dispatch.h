#pragma once
#include "../framegen/state.h"
#include <memory>
#include <stdexcept>

namespace rtx::lsfg {
struct Budget { uint64_t used = 0, limit = 0; };
struct Functions {
    fg::Api api;
    VkPhysicalDeviceMemoryProperties memory;
    std::shared_ptr<Budget> budget;
};
extern thread_local Functions *activeFunctions;
inline Functions &dispatch() {
    if (!activeFunctions) throw std::logic_error("LSFG dispatch scope missing");
    return *activeFunctions;
}
struct Scope {
    Functions *previous;
    explicit Scope(Functions &functions) : previous(activeFunctions) { activeFunctions = &functions; }
    ~Scope() { activeFunctions = previous; }
};
inline void memoryProperties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *out) { *out = dispatch().memory; }
}

#define vkAllocateDescriptorSets (::rtx::lsfg::dispatch().api.AllocateDescriptorSets)
#define vkAllocateMemory (::rtx::lsfg::dispatch().api.AllocateMemory)
#define vkBindBufferMemory (::rtx::lsfg::dispatch().api.BindBufferMemory)
#define vkBindImageMemory (::rtx::lsfg::dispatch().api.BindImageMemory)
#define vkCmdBindDescriptorSets (::rtx::lsfg::dispatch().api.CmdBindDescriptorSets)
#define vkCmdBindPipeline (::rtx::lsfg::dispatch().api.CmdBindPipeline)
#define vkCmdClearColorImage (::rtx::lsfg::dispatch().api.CmdClearColorImage)
#define vkCmdDispatch (::rtx::lsfg::dispatch().api.CmdDispatch)
#define vkCmdPipelineBarrier (::rtx::lsfg::dispatch().api.CmdPipelineBarrier)
#define vkCreateBuffer (::rtx::lsfg::dispatch().api.CreateBuffer)
#define vkCreateComputePipelines (::rtx::lsfg::dispatch().api.CreateComputePipelines)
#define vkCreateDescriptorPool (::rtx::lsfg::dispatch().api.CreateDescriptorPool)
#define vkCreateDescriptorSetLayout (::rtx::lsfg::dispatch().api.CreateDescriptorSetLayout)
#define vkCreateImage (::rtx::lsfg::dispatch().api.CreateImage)
#define vkCreateImageView (::rtx::lsfg::dispatch().api.CreateImageView)
#define vkCreatePipelineLayout (::rtx::lsfg::dispatch().api.CreatePipelineLayout)
#define vkCreateSampler (::rtx::lsfg::dispatch().api.CreateSampler)
#define vkCreateShaderModule (::rtx::lsfg::dispatch().api.CreateShaderModule)
#define vkDestroyBuffer (::rtx::lsfg::dispatch().api.DestroyBuffer)
#define vkDestroyDescriptorPool (::rtx::lsfg::dispatch().api.DestroyDescriptorPool)
#define vkDestroyDescriptorSetLayout (::rtx::lsfg::dispatch().api.DestroyDescriptorSetLayout)
#define vkDestroyImage (::rtx::lsfg::dispatch().api.DestroyImage)
#define vkDestroyImageView (::rtx::lsfg::dispatch().api.DestroyImageView)
#define vkDestroyPipeline (::rtx::lsfg::dispatch().api.DestroyPipeline)
#define vkDestroyPipelineLayout (::rtx::lsfg::dispatch().api.DestroyPipelineLayout)
#define vkDestroySampler (::rtx::lsfg::dispatch().api.DestroySampler)
#define vkDestroyShaderModule (::rtx::lsfg::dispatch().api.DestroyShaderModule)
#define vkFreeDescriptorSets (::rtx::lsfg::dispatch().api.FreeDescriptorSets)
#define vkFreeMemory (::rtx::lsfg::dispatch().api.FreeMemory)
#define vkGetBufferMemoryRequirements (::rtx::lsfg::dispatch().api.GetBufferMemoryRequirements)
#define vkGetImageMemoryRequirements (::rtx::lsfg::dispatch().api.GetImageMemoryRequirements)
#define vkMapMemory (::rtx::lsfg::dispatch().api.MapMemory)
#define vkUnmapMemory (::rtx::lsfg::dispatch().api.UnmapMemory)
#define vkUpdateDescriptorSets (::rtx::lsfg::dispatch().api.UpdateDescriptorSets)
#define vkGetPhysicalDeviceMemoryProperties ::rtx::lsfg::memoryProperties
