// The phone's own GPU driver loads and offers what frame generation needs.
// These run first; when the context cannot be made, every GPU test after
// them is skipped with the reason.
#include "engine_stubs.h"
#include "env.h"
#include "fgtest.h"
#include "gpu_scene.h"
#include "pipeline.h"
#include "source.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <dlfcn.h>
#if defined(__has_include)
#if __has_include(<vulkan/vulkan.h>)
#include <vulkan/vulkan.h>
#define FGTEST_HAVE_VULKAN_HEADERS 1
#endif
#endif

using namespace fgtest;

namespace {
bool contains(const std::string& text, const char* word) {
    std::string a = text, b = word;
    for (auto& c : a) c = char(std::tolower(static_cast<unsigned char>(c)));
    for (auto& c : b) c = char(std::tolower(static_cast<unsigned char>(c)));
    return a.find(b) != std::string::npos;
}
}  // namespace

FG_TEST(driver, egl_loads, "the system EGL/GLES driver loads (not Termux's Mesa) and gives a GLES 3.1 context") {
    Env& env = ctx.env();
    std::string error;
    FG_REQUIRE(env.setup(error), "%s", error.c_str());
    ctx.info("EGL %d.%d from %s", env.eglMajor, env.eglMinor, env.eglLibrary.c_str());
    ctx.info("GLES from %s", env.glesLibrary.c_str());
    ctx.info("%s | %s | %s", env.vendor.c_str(), env.renderer.c_str(), env.version.c_str());
#ifdef __ANDROID__
    FG_CHECK(env.systemDriver(), "the driver did not come from /system or /vendor: EGL %s, GLES %s",
             env.eglLibrary.c_str(), env.glesLibrary.c_str());
    for (const char* software : {"llvmpipe", "softpipe", "swiftshader", "zink", "mesa"})
        FG_CHECK(!contains(env.renderer, software) && !contains(env.version, software),
                 "a software or Mesa renderer is in use (%s), not the phone's GPU driver", env.renderer.c_str());
#else
    if (contains(env.renderer, "llvmpipe") || contains(env.renderer, "softpipe"))
        ctx.warn("software renderer: timings say nothing about a phone");
#endif
}

FG_TEST(driver, gles31_compute, "GLES 3.1 with compute shaders and the limits the engine's passes use") {
    Env& env = ctx.gl();
    GLint major = 0, minor = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    FG_REQUIRE(major > 3 || (major == 3 && minor >= 1), "GLES %d.%d, frame generation needs 3.1", major, minor);
    GLint invocations = 0, shared = 0, images = 0, size[3] = {};
    glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS, &invocations);
    glGetIntegerv(GL_MAX_COMPUTE_SHARED_MEMORY_SIZE, &shared);
    glGetIntegerv(GL_MAX_COMPUTE_IMAGE_UNIFORMS, &images);
    for (int i = 0; i < 3; ++i) glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_SIZE, GLuint(i), &size[i]);
    ctx.info("compute: %d invocations, group %dx%dx%d, %d B shared, %d images", invocations, size[0], size[1],
             size[2], shared, images);
    // GLES 3.1 minimums; the engine's passes use 8x8 and 16x16 groups.
    FG_CHECK(invocations >= 128, "max compute invocations %d < 128", invocations);
    FG_CHECK(size[0] >= 16 && size[1] >= 16, "compute group size %dx%d < 16x16", size[0], size[1]);
    FG_CHECK(images >= 4, "only %d image units in compute shaders", images);
    GLint texture = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &texture);
    FG_CHECK(texture >= 4096, "max texture size %d < 4096", texture);
    (void)env;
}

FG_TEST(driver, extensions, "the EGL and GL extensions the presenter relies on") {
    Env& env = ctx.gl();
    struct Need {
        const char* name;
        bool egl;
        bool required;  // the presenter cannot run without it
    };
    const Need needs[] = {
        {"EGL_KHR_image_base", true, true},
        {"GL_OES_EGL_image_external", false, true},
#ifdef __ANDROID__
        {"EGL_ANDROID_image_native_buffer", true, true},
        {"EGL_ANDROID_get_native_client_buffer", true, true},
        {"EGL_ANDROID_native_fence_sync", true, false},
        {"EGL_ANDROID_presentation_time", true, false},
        {"EGL_IMG_context_priority", true, false},
#endif
        {"GL_EXT_disjoint_timer_query", false, false},
        {"GL_QCOM_motion_estimation", false, false},
        {"GL_QCOM_frame_extrapolation", false, false},
    };
    for (const Need& need : needs) {
        const bool has = need.egl ? env.hasEgl(need.name) : env.hasGl(need.name);
        if (need.required) FG_CHECK(has, "%s is missing", need.name);
        ctx.info("%-40s %s", need.name, has ? "yes" : need.required ? "MISSING" : "no");
    }
    ctx.info("context priority: %s", env.highPriority ? "high (as the presenter asks)" : "default");
    ctx.info("GPU stage times: %s", env.timerQueries ? "GPU timer queries" : "CPU around glFinish (less exact)");
}

FG_TEST(driver, shaders_build, "framegen::Gpu builds all its programs, and how long the first build takes") {
    Env& env = ctx.gl();
    framegen::Gpu gpu;
    const auto start = std::chrono::steady_clock::now();
    const bool ok = gpu.init(true);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    FG_CHECK(ok, "Gpu::init(true) failed: presenting itself is impossible");
    FG_CHECK(gpu.interpolationAvailable(), "the compute programs failed to build: no frames would be generated");
    ctx.info("built in %.1f ms", ms);
    ctx.metric("build_ms", ms, "ms", true);
    // A first build in the presenter happens while the game runs; on the
    // phone a cold build over 2 s shows as a hitch when generation starts.
    if (ms > 2000) ctx.warn("program build took %.0f ms", ms);
    gpu.release();
    FG_CHECK(env.glErrors() == 0, "GL errors after init/release");
}

FG_TEST(driver, frame_import, "a game frame reaches the engine as an external texture (AHardwareBuffer on the phone)") {
    Env& env = ctx.gl();
    for (const std::string& kind : {std::string("gltex"), FrameSource::defaultKind()}) {
        std::string error;
        auto source = FrameSource::create(env, kind, 256, 128, error);
        FG_REQUIRE(source, "%s source: %s", kind.c_str(), error.c_str());
        // Clear the frame to a colour and read it back through the external
        // texture by a draw, the way ingest() samples it.
        glBindFramebuffer(GL_FRAMEBUFFER, source->framebuffer());
        glViewport(0, 0, 256, 128);
        glClearColor(0.25f, 0.5f, 0.75f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        FG_REQUIRE(env.ensureSurface(256, 128), "no pbuffer");
        framegen::Gpu gpu;
        FG_REQUIRE(gpu.init(true), "Gpu::init failed");
        FG_CHECK(gpu.ingest(source->external(), 256, 128), "ingest() failed for the %s source", kind.c_str());
        gpu.drawCurrent(256, 128);
        const auto pixels = env.read(256, 128);
        const unsigned char* p = &pixels[(64 * 256 + 128) * 4];
        FG_CHECK(std::abs(p[0] - 64) <= 2 && std::abs(p[1] - 128) <= 2 && std::abs(p[2] - 191) <= 2,
                 "%s: presented %d,%d,%d instead of 64,128,191", kind.c_str(), p[0], p[1], p[2]);
        gpu.release();
        if (kind == FrameSource::defaultKind()) break;
    }
}

FG_TEST(driver, color_correction, "color correction reaches every kind of frame the presenter shows") {
    Env& env = ctx.gl();
    std::string error;
    auto source = FrameSource::create(env, ctx.options.source, 256, 128, error);
    FG_REQUIRE(source, "frame source: %s", error.c_str());
    glBindFramebuffer(GL_FRAMEBUFFER, source->framebuffer());
    glViewport(0, 0, 256, 128);
    glClearColor(0.25f, 0.5f, 0.75f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    FG_REQUIRE(env.ensureSurface(256, 128), "no pbuffer");
    framegen::Gpu gpu;
    FG_REQUIRE(gpu.init(true), "Gpu::init failed");
    FG_REQUIRE(gpu.ingest(source->external(), 256, 128) && gpu.ingest(source->external(), 256, 128), "ingest() failed");
    gpu.analyze();
    struct Reset {
        ~Reset() { std::fill(gColor, gColor + 4, 1.f); }
    } reset;
    const float halfRedGray[4] = {0.5f, 1.f, 1.f, 0.f};
    std::copy(halfRedGray, halfRedGray + 4, gColor);
    // Luma 0.2126 * 64 + 0.7152 * 128 + 0.0722 * 191 = 119, red at half of it.
    const auto check = [&](const char* frame) {
        const auto pixels = env.read(256, 128);
        const unsigned char* p = &pixels[(64 * 256 + 128) * 4];
        FG_CHECK(std::abs(p[0] - 60) <= 2 && std::abs(p[1] - 119) <= 2 && std::abs(p[2] - 119) <= 2,
                 "%s: %d,%d,%d instead of 60,119,119", frame, p[0], p[1], p[2]);
    };
    gpu.drawCurrent(256, 128);
    check("real frame");
    gpu.drawPhase(0.5f, 256, 128);
    check("in-between frame");
    gpu.drawMix(0.5f, 256, 128);
    check("cross-fade");
    gpu.release();
}

FG_TEST(driver, vulkan_loads, "the system Vulkan loader opens and lists the GPU (for games that render with Vulkan)") {
#ifdef __ANDROID__
    const char* path = sizeof(void*) == 8 ? "/system/lib64/libvulkan.so" : "/system/lib/libvulkan.so";
#else
    const char* path = "libvulkan.so.1";
#endif
    void* library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
#ifdef __ANDROID__
    FG_REQUIRE(library, "cannot open %s: %s", path, dlerror());
#else
    if (!library) ctx.skip("no Vulkan loader on this host");
#endif
#ifdef FGTEST_HAVE_VULKAN_HEADERS
    auto getProc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr"));
    FG_REQUIRE(getProc, "vkGetInstanceProcAddr missing in %s", path);
    auto create = reinterpret_cast<PFN_vkCreateInstance>(getProc(nullptr, "vkCreateInstance"));
    FG_REQUIRE(create, "vkCreateInstance missing");
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "fgtest";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    VkInstance instance = VK_NULL_HANDLE;
    const VkResult result = create(&info, nullptr, &instance);
#ifndef __ANDROID__
    if (result == VK_ERROR_INCOMPATIBLE_DRIVER) ctx.skip("no Vulkan driver installed on this host");
#endif
    FG_REQUIRE(result == VK_SUCCESS, "vkCreateInstance returned %d", int(result));
    auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(getProc(instance, "vkEnumeratePhysicalDevices"));
    auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(getProc(instance, "vkGetPhysicalDeviceProperties"));
    auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(getProc(instance, "vkDestroyInstance"));
    uint32_t count = 0;
    enumerate(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    if (count) enumerate(instance, &count, devices.data());
    FG_CHECK(count > 0, "Vulkan lists no GPU");
    for (VkPhysicalDevice device : devices) {
        VkPhysicalDeviceProperties p{};
        properties(device, &p);
        ctx.info("Vulkan %u.%u.%u: %s (driver %u)", VK_VERSION_MAJOR(p.apiVersion), VK_VERSION_MINOR(p.apiVersion),
                 VK_VERSION_PATCH(p.apiVersion), p.deviceName, p.driverVersion);
    }
    destroy(instance, nullptr);
#else
    ctx.info("opened %s; build with Vulkan headers (pkg install vulkan-headers) to list the GPU", path);
#endif
    dlclose(library);
}
