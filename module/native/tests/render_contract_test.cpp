#include "../src/hooks.cpp"
#include "../src/gpu_name.cpp"
#include <cassert>
#include <cstdio>
using namespace rtx;
using namespace rtx::gpu_detail;
extern "C" int DobbyHook(void *, dobby_dummy_func_t, dobby_dummy_func_t *) { assert(false); return -1; }
extern "C" void dobby_enable_near_branch_trampoline() { assert(false); }
static bool contextReady = true;
static bool invalidEnum = false;
static int gl1Calls = 0, gl2Calls = 0;
static const GLubyte version[] = "OpenGL ES 3.0 real driver";
static const GLubyte shaderVersion[] = "OpenGL ES GLSL ES 3.00";
static const GLubyte extensions[] = "GL_EXT_real";
static const GLubyte gl1Version[] = "OpenGL ES-CM 1.1";
static const GLubyte *fakeGl2(GLenum name) {
    ++gl2Calls;
    if (!contextReady) return nullptr;
    switch (name) {
    case GL_RENDERER: return reinterpret_cast<const GLubyte *>("real GPU");
    case GL_VENDOR: return reinterpret_cast<const GLubyte *>("real vendor");
    case GL_VERSION: return version;
    case GL_SHADING_LANGUAGE_VERSION: return shaderVersion;
    case GL_EXTENSIONS: return extensions;
    default: invalidEnum = true; return nullptr;
    }
}
static const GLubyte *fakeGl1(GLenum name) { ++gl1Calls; return name == GL_VERSION ? gl1Version : nullptr; }
static const char *fakeEgl(EGLDisplay display, EGLint name) {
    return !display ? nullptr : name == EGL_VENDOR ? "real EGL vendor" : "real EGL version";
}
static void fakeProperties(VkPhysicalDevice, VkPhysicalDeviceProperties *props) {
    memset(props, 0x6b, sizeof(*props));
    props->apiVersion = 0x00401000;
    props->driverVersion = 123;
    props->limits.maxSamplerLodBias = 2.0f;
    strcpy(props->deviceName, "real GPU");
}
static void sentinel() {}
int main() {
    assert(config::isTarget("com.yassernull.test"));
    assert(config::isTarget("com.yassernull.test:render"));
    assert(!config::isTarget("com.yassernull.testing"));
    assert(!config::isTarget("surfaceflinger"));
    registerGpuNameHooks();
    for (const auto &spec : hook_detail::specs) {
        assert(strcmp(spec.library, "libc.so"));
        assert(!strstr(spec.symbol, "__system_property"));
        assert(strcmp(spec.symbol, "glGetStringi"));
    }
    orig_glGetString = fakeGl2;
    orig_glGetString_v1 = fakeGl1;
    assert(!strcmp(reinterpret_cast<const char *>(hook_glGetString(GL_RENDERER)), "rtx"));
    assert(hook_glGetString(GL_VERSION) == version);
    assert(hook_glGetString(GL_SHADING_LANGUAGE_VERSION) == shaderVersion);
    assert(hook_glGetString(GL_EXTENSIONS) == extensions);
    assert(!hook_glGetString(0xffffffff) && invalidEnum);
    contextReady = false;
    assert(!hook_glGetString(GL_RENDERER) && !hook_glGetString(GL_VENDOR));
    contextReady = true;
    int before = gl2Calls;
    assert(hook_glGetString_v1(GL_VERSION) == gl1Version && gl1Calls == 1 && before == gl2Calls);
    orig_eglQueryString = fakeEgl;
    assert(!hook_eglQueryString(nullptr, EGL_VENDOR));
    auto display = reinterpret_cast<EGLDisplay>(1);
    assert(!strcmp(hook_eglQueryString(display, EGL_VENDOR), config::gpuVendor));
    assert(!strcmp(hook_eglQueryString(display, EGL_VERSION), "real EGL version"));
    // Shared routers preserve unsupported queries and an existing trampoline.
    assert(!routeProc("glGetString", nullptr));
    assert(routeProc("unrelated", reinterpret_cast<void *>(sentinel)) == reinterpret_cast<void *>(sentinel));
    assert(routeProc("glGetString", reinterpret_cast<void *>(fakeGl1)) == reinterpret_cast<void *>(hook_glGetString));
    assert(orig_glGetString.get() == fakeGl2);
    VkPhysicalDeviceProperties props{}, expected{};
    fakeProperties(nullptr, &expected);
    orig_vkGetPhysicalDeviceProperties = fakeProperties;
    hook_vkGetPhysicalDeviceProperties(nullptr, &props);
    // Compare every capability/limit byte after allowing the existing identity changes.
    memset(expected.deviceName, 0, sizeof(expected.deviceName));
    strcpy(expected.deviceName, config::gpuName);
    expected.vendorID = 0x10de; expected.deviceID = 0x2684;
    expected.deviceType = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    assert(memcmp(&expected, &props, sizeof(props)) == 0);
    puts("PASS: target scope, identity, GL/GLSL/error contracts, GLES1 dispatch, capability bytes and shared query routing");
}
