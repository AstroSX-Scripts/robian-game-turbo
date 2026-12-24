#pragma once
// Reaches games that open their own copy of Android's Vulkan loader

// Which loader the function being routed came from: 0 is the system's,
// others are private copies.
inline thread_local int routedVulkanLoader = 0;

void installPrivateVulkan();
