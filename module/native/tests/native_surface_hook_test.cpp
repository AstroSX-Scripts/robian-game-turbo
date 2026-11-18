// Model the JNI bridge with fake windows. No Android surface or ART is modified.
#include "../src/resolution.cpp"
#include <cassert>
#include <cstdio>
#include <cstring>

namespace {
int fakeWindowStorage;
auto *fakeWindow = reinterpret_cast<ANativeWindow *>(&fakeWindowStorage);
bool resizeFails = false;
bool missingWindow = false;
int acquired = 0;
int released = 0;
int resizeCalls = 0;
int originalCalls = 0;
jint forwardedWidth = 0;
jint forwardedHeight = 0;
VkResult swapchainResult = VK_SUCCESS;
const VkSwapchainCreateInfoKHR *observedInfo = nullptr;

void createdOriginal(JNIEnv *, jobject, jlong, jobject) {
    assert(resizeCalls > 0 && acquired == released);
    ++originalCalls;
}
void changedOriginal(JNIEnv *, jobject, jlong, jobject, jint, jint width, jint height) {
    forwardedWidth = width;
    forwardedHeight = height;
    ++originalCalls;
}
VkResult fakeSwapchain(VkDevice, const VkSwapchainCreateInfoKHR *info,
                      const VkAllocationCallbacks *, VkSwapchainKHR *) {
    observedInfo = info;
    return swapchainResult;
}
}

extern "C" ANativeWindow *ANativeWindow_fromSurface(JNIEnv *, jobject) {
    if (missingWindow) return nullptr;
    ++acquired;
    return fakeWindow;
}
extern "C" int32_t ANativeWindow_setBuffersGeometry(ANativeWindow *window,
                                                    int32_t width, int32_t height, int32_t format) {
    assert(window == fakeWindow && width == 100 && height == 100 && format == 0);
    ++resizeCalls;
    return resizeFails ? -22 : 0;
}
extern "C" void ANativeWindow_release(ANativeWindow *window) {
    assert(window == fakeWindow);
    ++released;
}
namespace rtx { void addHook(HookSpec) {} }

int main() {
    auto surface = reinterpret_cast<jobject>(1);
    originalCreated = createdOriginal;
    originalRedraw = createdOriginal;
    originalChanged = changedOriginal;
    surfaceCreated(nullptr, nullptr, 1, surface);
    assert(originalCalls == 1 && resizeCalls == 1);
    surfaceChanged(nullptr, nullptr, 1, surface, 1, 720, 1600);
    assert(originalCalls == 2 && forwardedWidth == 100 && forwardedHeight == 100);
    surfaceRedraw(nullptr, nullptr, 1, surface);
    assert(originalCalls == 3 && resizeCalls == 3);

    resizeFails = true;
    surfaceChanged(nullptr, nullptr, 1, surface, 1, 720, 1600);
    assert(originalCalls == 4 && forwardedWidth == 720 && forwardedHeight == 1600);
    missingWindow = true;
    surfaceChanged(nullptr, nullptr, 1, surface, 1, 1080, 1920);
    assert(originalCalls == 5 && forwardedWidth == 1080 && forwardedHeight == 1920);
    surfaceChanged(nullptr, nullptr, 1, nullptr, 1, 360, 640);
    assert(originalCalls == 6 && forwardedWidth == 360 && forwardedHeight == 640);
    assert(acquired == released);

    originalSwapchain = fakeSwapchain;
    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.imageExtent = {720, 1600};
    auto before = info;
    assert(auditSwapchain(nullptr, &info, nullptr, nullptr) == VK_SUCCESS);
    assert(observedInfo == &info && memcmp(&before, &info, sizeof(info)) == 0);
    info.imageExtent = {100, 100};
    assert(auditSwapchain(nullptr, &info, nullptr, nullptr) == VK_SUCCESS);
    swapchainResult = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    assert(auditSwapchain(nullptr, &info, nullptr, nullptr) == VK_ERROR_OUT_OF_DEVICE_MEMORY);
    assert(info.imageExtent.width == 100 && info.imageExtent.height == 100);
    puts("PASS: NativeActivity resize-before-forward, failure/null fallback, window references and unchanged Vulkan requests/results");
}
