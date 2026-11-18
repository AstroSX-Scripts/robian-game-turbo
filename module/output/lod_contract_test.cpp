#include "../src/lod.cpp"
#include "../src/shaders.cpp"
#include "../src/geometry.cpp"
#include "../src/frame_pacing.cpp"
#include <cassert>
#include <climits>
#include <cstdio>
#include <limits>

namespace rtx {
std::vector<HookSpec> collected;
void addHook(HookSpec spec) { collected.push_back(spec); }
void *findSymbol(const char *, const char *) { return nullptr; }
}
using namespace rtx;
struct GlCall { GLenum name; float value; };
std::vector<GlCall> calls;
const char *version = "OpenGL ES 2.0 driver";
const GLubyte *query(GLenum) { return reinterpret_cast<const GLubyte *>(version); }
void textureInt(GLenum, GLenum name, GLint value) { calls.push_back({name, float(value)}); }
void textureFloat(GLenum, GLenum name, GLfloat value) { calls.push_back({name, value}); }
void samplerInt(GLuint, GLenum name, GLint value) { calls.push_back({name, float(value)}); }
void samplerFloat(GLuint, GLenum name, GLfloat value) { calls.push_back({name, value}); }
VkSamplerCreateInfo observed{};
const VkSamplerCreateInfo *observedPointer = nullptr;
VkResult createResult = VK_SUCCESS;
auto deviceHandle = reinterpret_cast<VkDevice>(1);
VkResult fakeCreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo *, const VkAllocationCallbacks *, VkDevice *device) {
    *device = deviceHandle; return VK_SUCCESS;
}
void fakeProperties(VkPhysicalDevice, VkPhysicalDeviceProperties *properties) { properties->limits.maxSamplerLodBias = 0.5f; }
void fakeDestroyDevice(VkDevice, const VkAllocationCallbacks *) {}
VkResult fakeSampler(VkDevice, const VkSamplerCreateInfo *info, const VkAllocationCallbacks *, VkSampler *) {
    observedPointer = info;
    if (info) observed = *info;
    return createResult;
}
EGLBoolean swapResult = EGL_FALSE;
EGLBoolean fakeSwap(EGLDisplay, EGLSurface) { return swapResult; }
EGLint observedInterval = -1;
EGLBoolean fakeInterval(EGLDisplay, EGLint interval) { observedInterval = interval; return EGL_FALSE; }
VkResult presentResult = VK_SUCCESS;
VkResult fakePresent(VkQueue, const VkPresentInfoKHR *) { return presentResult; }
int shaderCalls = 0;
GLsizei observedCount = 0;
const GLchar *const *observedStrings = nullptr;
const GLint *observedLengths = nullptr;
void fakeSource(GLuint, GLsizei count, const GLchar *const *strings, const GLint *lengths) {
    ++shaderCalls; observedCount = count; observedStrings = strings; observedLengths = lengths;
}
int main() {
    registerLodHooks(); registerShaderHooks(); registerGeometryHooks(); registerFramePacingHooks();
    for (const auto &spec : collected) {
        assert(!strstr(spec.symbol, "GetString") && !strstr(spec.symbol, "Properties"));
        assert(!strstr(spec.symbol, "GetProcAddr") && !strstr(spec.symbol, "property"));
        assert(strcmp(spec.library, "libc.so"));
    }
    using namespace lod_detail;
    queryString = query; texI = textureInt; texF = textureFloat;
    samplerI = ::samplerInt; samplerF = ::samplerFloat;
    textureI(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    assert(calls.size() == 1 && calls[0].value == GL_LINEAR_MIPMAP_NEAREST);
    calls.clear(); version = "OpenGL ES 3.2 driver";
    textureI(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    assert(calls.size() == 2 && calls[1].name == GL_TEXTURE_MIN_LOD && calls[1].value == 1.75f);
    calls.clear(); textureI(GL_TEXTURE_2D, GL_TEXTURE_MIN_LOD, 0);
    assert(calls.size() == 1 && calls[0].value == 1.75f); // not an integer truncation
    calls.clear(); textureF(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, std::numeric_limits<float>::quiet_NaN());
    assert(calls.size() == 1 && std::isnan(calls[0].value));
    calls.clear(); textureF(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 16);
    assert(calls.size() == 1 && calls[0].value == 1);
    calls.clear(); lod_detail::samplerInt(1, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    assert(calls.size() == 2 && calls[0].value == GL_LINEAR_MIPMAP_NEAREST && calls[1].value == 1.75f);
    calls.clear(); lod_detail::samplerFloat(1, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_LINEAR);
    assert(calls.size() == 2 && calls[0].value == GL_NEAREST_MIPMAP_NEAREST);

    createDevice = fakeCreateDevice; destroyDevice = fakeDestroyDevice; properties = fakeProperties;
    createSampler = fakeSampler;
    VkDevice outputDevice = nullptr;
    assert(deviceCreated(nullptr, nullptr, nullptr, &outputDevice) == VK_SUCCESS);
    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    info.minLod = 0; info.maxLod = 8; info.mipLodBias = 0.25f;
    info.anisotropyEnable = VK_TRUE; info.maxAnisotropy = 8;
    auto before = info;
    assert(samplerCreated(outputDevice, &info, nullptr, nullptr) == VK_SUCCESS);
    assert(memcmp(&before, &info, sizeof(info)) == 0);
    assert(observed.mipLodBias == 0.5f && observed.minLod <= observed.maxLod);
    assert(observed.mipmapMode == VK_SAMPLER_MIPMAP_MODE_NEAREST && observed.anisotropyEnable == VK_FALSE);
    info.unnormalizedCoordinates = VK_TRUE;
    samplerCreated(outputDevice, &info, nullptr, nullptr);
    assert(observedPointer == &info && memcmp(&info, &observed, sizeof(info)) == 0);
    info.unnormalizedCoordinates = VK_FALSE; info.pNext = reinterpret_cast<const void *>(1);
    samplerCreated(outputDevice, &info, nullptr, nullptr);
    assert(observedPointer == &info);
    info.pNext = nullptr; createResult = VK_ERROR_OUT_OF_HOST_MEMORY;
    info.flags = VK_SAMPLER_CREATE_SUBSAMPLED_BIT_EXT;
    samplerCreated(outputDevice, &info, nullptr, nullptr);
    assert(observedPointer == &info && memcmp(&info, &observed, sizeof(info)) == 0);
    info.flags = 0;
    assert(samplerCreated(outputDevice, &info, nullptr, nullptr) == createResult);
    deviceDestroyed(outputDevice, nullptr);
    assert(biasLimits.count(outputDevice) == 0);
    samplerCreated(outputDevice, &info, nullptr, nullptr);
    assert(observed.mipLodBias == info.mipLodBias); // unknown hardware limit: retain bias

    std::string fragment = "#version 300 es\n#define HIGH highp\nprecision highp float;\nuniform highp vec4 v;\n// highp float comment\nvoid main(){ highp float x=1.0; highp int i=1; highpValue(); }";
    assert(shader_detail::rewriteShader(fragment, GL_FRAGMENT_SHADER, true, false));
    assert(fragment.find("mediump float x") != std::string::npos);
    assert(fragment.find("uniform highp vec4") != std::string::npos);
    assert(fragment.find("precision highp float") != std::string::npos);
    assert(fragment.find("highp int i") != std::string::npos);
    assert(fragment.find("#define HIGH highp") != std::string::npos);
    std::string vertex = "void main(void){ gl_Position=vec4(1.0); if (true) return; }\nvoid helper(){ }";
    assert(shader_detail::rewriteShader(vertex, GL_VERTEX_SHADER, false, true));
    assert(vertex.find("void rtx_lod_original_main(void)") != std::string::npos);
    assert(vertex.find("void helper(){ }") != std::string::npos);
    assert(vertex.find("return;") != std::string::npos);
    assert(!shader_detail::rewriteShader(vertex, GL_VERTEX_SHADER, false, true));
    std::string broken = "/* unclosed highp";
    assert(!shader_detail::rewriteShader(broken, GL_FRAGMENT_SHADER, true, false));
    shader_detail::source = fakeSource;
    const char part[] = {'v','o','i','d',0,'x'};
    const char *parts[] = {part}; GLint lengths[] = {6};
    shader_detail::shaderSource(1, 1, parts, lengths);
    assert(shaderCalls == 1 && observedCount == 1 && observedStrings == parts && observedLengths == lengths);
    lengths[0] = INT_MAX;
    shader_detail::shaderSource(1, 1, parts, lengths);
    assert(shaderCalls == 2 && observedStrings == parts);
    assert(geometry_detail::instanceCount(100, 20, false) == 100);
    assert(geometry_detail::instanceCount(-1, 20, true) == -1);
    assert(geometry_detail::instanceCount(15, 20, true) == 15);
    assert(geometry_detail::instanceCount(100, 16, true) == 65);
    assert(geometry_detail::instanceCount(100, 20, true) == 40);
    assert(geometry_detail::instanceCount(INT_MAX, 20, true) > 0);

    using namespace pacing_detail;
    trackers.clear(); frameMs.store(16);
    recordFrame(1, 1000000000);
    recordFrame(1, 1016666667);
    assert(trackers[1].intervals == 1 && frameTimeMs() > 16 && frameTimeMs() < 17);
    interval = fakeInterval;
    assert(swapInterval(nullptr, 1) == EGL_FALSE && observedInterval == 0);
    swap = fakeSwap;
    auto surface = reinterpret_cast<EGLSurface>(2);
    assert(swapBuffers(nullptr, surface) == EGL_FALSE && trackers.count(2) == 0);
    swapResult = EGL_TRUE;
    assert(swapBuffers(nullptr, surface) == EGL_TRUE && trackers.count(2) == 1);
    present = fakePresent;
    presentResult = VK_ERROR_DEVICE_LOST;
    assert(queuePresent(reinterpret_cast<VkQueue>(3), nullptr) == VK_ERROR_DEVICE_LOST && trackers.count(3) == 0);
    presentResult = VK_SUCCESS;
    assert(queuePresent(reinterpret_cast<VkQueue>(3), nullptr) == VK_SUCCESS && trackers.count(3) == 1);
    puts("PASS: GLES2/3 LOD, filtering/NaN, Vulkan limits and exceptions, shader token/source contracts, geometry and frame telemetry");
}
