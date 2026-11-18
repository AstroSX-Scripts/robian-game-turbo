#pragma once
#include "api.h"
#include "../../framegen/state.h"
#include <memory>
#include <vector>
#include <mutex>
namespace rtx::nullfg { struct Gles; }
namespace rtx::overlay { struct Gles; }
namespace rtx::blur { struct Gles; }

namespace rtx::lsfg::gles {
struct SharedImage {
    AHardwareBuffer *buffer = nullptr;
    EGLImageKHR egl = EGL_NO_IMAGE_KHR;
    GLuint texture = 0;
    fg::Image vk;
};
struct Gpu {
    VkInstance instance = VK_NULL_HANDLE;
    fg::State frame;
    PFN_vkDestroyInstance DestroyInstance = nullptr;
    PFN_vkDestroyDevice DestroyDevice = nullptr;
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID BufferProperties = nullptr;
    PFN_vkImportSemaphoreFdKHR ImportFd = nullptr;
    PFN_vkGetSemaphoreFdKHR ExportFd = nullptr;
    uint64_t bufferUsage = 0;
    std::vector<VkCommandBuffer> commands;
    VkSemaphore capture = VK_NULL_HANDLE;
    std::vector<VkSemaphore> readWaits, outputs;
    bool create(VkExtent2D extent);
    bool importImage(SharedImage &image, VkImageUsageFlags usage);
    bool initialize();
    bool complete();
    bool record(SharedImage &capture, SharedImage &output, uint32_t count);
    bool submitCapture(int &descriptor, bool captureOnly);
    bool submitOutput(uint32_t pass, uint32_t count, int &waitFd, int &readyFd);
    void releaseImage(SharedImage &image);
    void finish();
    void destroy();
    ~Gpu();
};
struct State {
    std::mutex mutex;
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE, pbuffer = EGL_NO_SURFACE;
    EGLContext application = EGL_NO_CONTEXT, context = EGL_NO_CONTEXT;
    EGLConfig config = nullptr;
    VkExtent2D extent{};
    bool disabled = false, initialized = false, presentationReady = false, presentationFailed = false;
    SharedImage input, output;
    Gpu gpu;
    std::shared_ptr<nullfg::Gles> nullfg;
    std::shared_ptr<overlay::Gles> overlay;
    std::shared_ptr<blur::Gles> blur;
    GLuint program = 0, captureFramebuffer = 0;
    int readFd = -1, captureReadFd = -1, cleanupCaptureFd = -1;
    uint64_t lastCall = 0;
    bool initializePresentation();
    bool initialize();
    bool capture(int &descriptor);
    bool draw(GLuint texture);
    bool bindPrivate(EGLSurface draw);
    void report();
    void release();
    ~State();
};
bool createShared(State &state, SharedImage &image, VkImageUsageFlags usage);
void destroyShared(State &state, SharedImage &image);
}
