#include "vulkan.h"
#include "../framegen/state.h"
#include "../settings.h"
#include "../hooks.h"
#include "../log.h"
#include <algorithm>
#include <cstring>
#include <vector>

namespace rtx::display {
VkResult createDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo *info, const VkAllocationCallbacks *allocator,
    VkDevice *device, PFN_vkCreateDevice original, bool &owned) {
    owned=false;
    if (!settings().nullFg || !info || info->enabledExtensionCount>4096 || (info->enabledExtensionCount && !info->ppEnabledExtensionNames)) return original(physical,info,allocator,device);
    std::vector<const char *> names;
    if (info->enabledExtensionCount) names.assign(info->ppEnabledExtensionNames,info->ppEnabledExtensionNames+info->enabledExtensionCount);
    for (auto name:names) if (name && !std::strcmp(name,VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME)) {
        RTX_INFO("[NullFG.Display] api=Vulkan display timing requested by app; module will not consume its timing history; feedback unknown");
        return original(physical,info,allocator,device);
    }
    auto enumerate=reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(findOriginalSymbol("libvulkan.so","vkEnumerateDeviceExtensionProperties"));
    uint32_t count=0; bool available=false;
    if (enumerate && enumerate(physical,nullptr,&count,nullptr)==VK_SUCCESS && count && count<=4096) {
        std::vector<VkExtensionProperties> values(count);
        VkResult r=enumerate(physical,nullptr,&count,values.data());
        if (r==VK_SUCCESS || r==VK_INCOMPLETE) for (uint32_t i=0;i<count && i<values.size();++i)
            if (!std::strcmp(values[i].extensionName,VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME)) available=true;
    }
    if (!available) { RTX_INFO("[NullFG.Display] api=Vulkan VK_GOOGLE_display_timing unavailable; display feedback unknown"); return original(physical,info,allocator,device); }
    names.push_back(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);
    VkDeviceCreateInfo extended=*info; extended.enabledExtensionCount=uint32_t(names.size()); extended.ppEnabledExtensionNames=names.data();
    VkResult result=original(physical,&extended,allocator,device);
    if (result==VK_SUCCESS) { owned=true; RTX_INFO("[NullFG.Display] api=Vulkan enabled module-owned VK_GOOGLE_display_timing"); return result; }
    RTX_WARN("[NullFG.Display] api=Vulkan timing extension device creation failed result=%d; retrying unmodified configuration",int(result));
    return original(physical,info,allocator,device);
}
void initializeDevice(fg::Device &d, bool owned, PFN_vkGetDeviceProcAddr resolver) {
    d.presentTimingOwned=owned;
    if (!owned || !resolver) return;
    d.PastPresentationTiming=reinterpret_cast<PFN_vkGetPastPresentationTimingGOOGLE>(resolver(d.handle,"vkGetPastPresentationTimingGOOGLE"));
    d.RefreshCycleDuration=reinterpret_cast<PFN_vkGetRefreshCycleDurationGOOGLE>(resolver(d.handle,"vkGetRefreshCycleDurationGOOGLE"));
}
namespace {
void initializeTracker(fg::State &s) {
    auto &t=s.display; if (t.initialized) return;
    t.initialized=true; identify(t,"Vulkan",uint64_t(uintptr_t(s.handle)));
    auto &d=*s.device;
    t.supported=d.presentTimingOwned && d.PastPresentationTiming;
    if (d.presentTimingOwned && d.RefreshCycleDuration) {
        VkRefreshCycleDurationGOOGLE refresh{};
        if (d.RefreshCycleDuration(d.handle,s.handle,&refresh)==VK_SUCCESS && refresh.refreshDuration<=250000000ull) t.refresh=refresh.refreshDuration;
    }
    RTX_INFO("[NullFG.Display] api=Vulkan surface=0x%llx feedbackSupported=%d moduleOwnsTiming=%d refreshMs=%.3f presentMode=%d; missing timing records remain unknown, not dropped",
        static_cast<unsigned long long>(t.surface),int(t.supported),int(d.presentTimingOwned),double(t.refresh)/1e6,int(s.presentMode));
}
}
void pollVulkan(fg::State &s) {
    auto &t=s.display; uint64_t now=fg::nowNs();
    if (now-t.lastPoll<2000000ull) return;
    t.lastPoll=now;
    if (t.supported) {
        VkPastPresentationTimingGOOGLE values[64]{}; uint32_t count=64;
        VkResult result=s.device->PastPresentationTiming(s.device->handle,s.handle,&count,values);
        if (result==VK_SUCCESS || result==VK_INCOMPLETE) {
            for (uint32_t i=0;i<std::min(count,64u);++i) {
                const auto &v=values[i];
                auto found=std::find_if(t.pending.begin(),t.pending.end(),[&](const Frame &f) { return f.id==v.presentID; });
                if (found==t.pending.end()) {
                    if (settings().nullFgPresentLog) RTX_INFO("[NullFG.Feedback] api=Vulkan surface=0x%llx unmatchedId=%u actualNs=%llu",static_cast<unsigned long long>(t.surface),v.presentID,static_cast<unsigned long long>(v.actualPresentTime));
                    continue;
                }
                Frame frame=*found; t.pending.erase(found);
                resolved(t,frame,v.actualPresentTime ? Outcome::Presented : Outcome::Unknown,v.actualPresentTime,v.actualPresentTime ? "actualPresentTime" : "zero_actual_time");
                if (settings().nullFgPresentLog) RTX_INFO("[NullFG.FeedbackDetail] api=Vulkan id=%u desiredNs=%llu earliestNs=%llu marginMs=%.3f",v.presentID,
                    static_cast<unsigned long long>(v.desiredPresentTime),static_cast<unsigned long long>(v.earliestPresentTime),double(v.presentMargin)/1e6);
            }
        } else {
            RTX_WARN("[NullFG.Feedback] api=Vulkan surface=0x%llx query failed result=%d; feedback disabled, pending outcomes unknown",static_cast<unsigned long long>(t.surface),int(result));
            t.supported=false; expire(t,true);
        }
    }
    expire(t); report(t);
}
VkResult presentVulkan(fg::State &s, VkQueue queue, const VkPresentInfoKHR *info, PFN_vkQueuePresentKHR original, Kind kind) {
    paceOutputCeiling(s.display);
    if (!settings().nullFg || !info || info->swapchainCount!=1 || info->pNext) return original(queue,info);
    initializeTracker(s); pollVulkan(s); auto &t=s.display;
    traceSpacing(t,kind);
    uint32_t id=uint32_t(t.nextId++); if (!id) id=uint32_t(t.nextId++);
    VkPresentTimeGOOGLE time{id,0};
    VkPresentTimesInfoGOOGLE times{VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE}; times.swapchainCount=1; times.pTimes=&time;
    VkPresentInfoKHR present=*info;
    if (t.supported) present.pNext=&times;
    Frame frame=begin(t,kind,t.supported ? id : 0,t.supported);
    VkResult result=original(queue,&present);
    submitted(t,frame,result==VK_SUCCESS || result==VK_SUBOPTIMAL_KHR,int(result));
    if (result==VK_SUCCESS || result==VK_SUBOPTIMAL_KHR) pollVulkan(s);
    return result;
}
}
