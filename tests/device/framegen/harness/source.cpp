#include "source.h"
#include <cstdint>
#include <dlfcn.h>

namespace fgtest {
namespace {

GLuint externalFor(Env& env, EGLImageKHR image) {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, texture);
    env.imageTarget(GL_TEXTURE_EXTERNAL_OES, image);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, 0);
    return texture;
}

GLuint framebufferFor(GLuint texture) {
    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!complete) glDeleteFramebuffers(1, &framebuffer);
    return complete ? framebuffer : 0;
}

GLuint storage(int width, int height) {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, width, height);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glBindTexture(GL_TEXTURE_2D, 0);
    return texture;
}

// Pixels from the CPU reach a source by a blit out of this texture. Written
// straight into a texture an EGLImage was made from, an Adreno driver gives the
// texture new storage and the image keeps showing the old picture.
class Staging {
public:
    ~Staging() {
        if (framebuffer_) glDeleteFramebuffers(1, &framebuffer_);
        if (texture_) glDeleteTextures(1, &texture_);
    }
    void copyTo(GLuint framebuffer, const std::vector<unsigned char>& rgba, int width, int height) {
        if (!texture_) {
            texture_ = storage(width, height);
            framebuffer_ = framebufferFor(texture_);
        }
        glBindTexture(GL_TEXTURE_2D, texture_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer_);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
        glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }

private:
    GLuint texture_ = 0, framebuffer_ = 0;
};

// EGLImage over a GL texture.
class GlTextureSource : public FrameSource {
public:
    explicit GlTextureSource(Env& env) : env_(env) {}
    ~GlTextureSource() override {
        if (external_) glDeleteTextures(1, &external_);
        if (image_ != EGL_NO_IMAGE_KHR) env_.destroyImage(env_.display, image_);
        if (framebuffer_) glDeleteFramebuffers(1, &framebuffer_);
        if (texture_) glDeleteTextures(1, &texture_);
    }
    bool init(int w, int h, std::string& error) {
        if (!env_.createImage || !env_.destroyImage || !env_.imageTarget) {
            error = "EGL_KHR_image_base / GL_OES_EGL_image_external entry points missing";
            return false;
        }
        width = w;
        height = h;
        kind = "gltex";
        texture_ = storage(w, h);
        framebuffer_ = framebufferFor(texture_);
        image_ = env_.createImage(env_.display, env_.context, EGL_GL_TEXTURE_2D_KHR,
                                  reinterpret_cast<EGLClientBuffer>(uintptr_t(texture_)), nullptr);
        if (image_ == EGL_NO_IMAGE_KHR || !framebuffer_) {
            error = "cannot make an EGLImage from a GL texture (EGL_KHR_gl_texture_2D_image)";
            return false;
        }
        external_ = externalFor(env_, image_);
        return glGetError() == GL_NO_ERROR || (error = "GL error while importing the EGLImage", false);
    }
    void upload(const std::vector<unsigned char>& rgba) override {
        staging_.copyTo(framebuffer_, rgba, width, height);
    }
    GLuint framebuffer() const override { return framebuffer_; }
    GLuint external() const override { return external_; }

private:
    Env& env_;
    Staging staging_;
    GLuint texture_ = 0, framebuffer_ = 0, external_ = 0;
    EGLImageKHR image_ = EGL_NO_IMAGE_KHR;
};

#ifdef __ANDROID__
// AHardwareBuffer_Desc, resolved at run time like the engine does (Internal.h).
struct BufferDesc {
    uint32_t width, height, layers, format;
    uint64_t usage;
    uint32_t stride, rfu0;
    uint64_t rfu1;
};
struct BufferApi {
    int (*allocate)(const BufferDesc*, void**) = nullptr;
    void (*release)(void*) = nullptr;
    bool ok = false;
};
const BufferApi& bufferApi() {
    static BufferApi api = [] {
        BufferApi a;
        void* library = dlopen("libnativewindow.so", RTLD_NOW);
        if (!library) library = dlopen("libandroid.so", RTLD_NOW);
        if (library) {
            a.allocate = reinterpret_cast<decltype(a.allocate)>(dlsym(library, "AHardwareBuffer_allocate"));
            a.release = reinterpret_cast<decltype(a.release)>(dlsym(library, "AHardwareBuffer_release"));
        }
        a.ok = a.allocate && a.release;
        return a;
    }();
    return api;
}

constexpr uint32_t kFormatRgba8 = 1;                 // AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM
constexpr uint64_t kUsageSampled = 1ull << 8;        // AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE
constexpr uint64_t kUsageColorOutput = 1ull << 9;    // AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT

// A GPU-only AHardwareBuffer, like the buffers a game queues to the reader.
// It has no CPU access, as a game's buffers have none.
class HardwareBufferSource : public FrameSource {
public:
    explicit HardwareBufferSource(Env& env) : env_(env) {}
    ~HardwareBufferSource() override {
        if (external_) glDeleteTextures(1, &external_);
        if (framebuffer_) glDeleteFramebuffers(1, &framebuffer_);
        if (target_) glDeleteTextures(1, &target_);
        if (image_ != EGL_NO_IMAGE_KHR) env_.destroyImage(env_.display, image_);
        if (buffer_) bufferApi().release(buffer_);
    }
    bool init(int w, int h, std::string& error) {
        if (!bufferApi().ok) {
            error = "AHardwareBuffer_allocate not found in libnativewindow.so / libandroid.so";
            return false;
        }
        if (!env_.nativeClientBuffer || !env_.createImage || !env_.imageTarget) {
            error = "EGL_ANDROID_get_native_client_buffer or EGL image entry points missing";
            return false;
        }
        width = w;
        height = h;
        kind = "ahb";
        BufferDesc desc{uint32_t(w), uint32_t(h), 1, kFormatRgba8, kUsageSampled | kUsageColorOutput, 0, 0, 0};
        if (bufferApi().allocate(&desc, &buffer_) != 0 || !buffer_) {
            error = "AHardwareBuffer_allocate failed for " + std::to_string(w) + "x" + std::to_string(h);
            return false;
        }
        EGLClientBuffer client = env_.nativeClientBuffer(reinterpret_cast<const AHardwareBuffer*>(buffer_));
        const EGLint attributes[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
        image_ = env_.createImage(env_.display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, client, attributes);
        if (image_ == EGL_NO_IMAGE_KHR) {
            error = "eglCreateImageKHR(EGL_NATIVE_BUFFER_ANDROID) failed";
            return false;
        }
        glGenTextures(1, &target_);
        glBindTexture(GL_TEXTURE_2D, target_);
        env_.imageTarget(GL_TEXTURE_2D, image_);
        glBindTexture(GL_TEXTURE_2D, 0);
        framebuffer_ = framebufferFor(target_);
        external_ = externalFor(env_, image_);
        if (!framebuffer_) {
            error = "the AHardwareBuffer cannot be rendered into (incomplete framebuffer)";
            return false;
        }
        return glGetError() == GL_NO_ERROR || (error = "GL error while importing the AHardwareBuffer", false);
    }
    void upload(const std::vector<unsigned char>& rgba) override {
        staging_.copyTo(framebuffer_, rgba, width, height);
    }
    GLuint framebuffer() const override { return framebuffer_; }
    GLuint external() const override { return external_; }

private:
    Env& env_;
    void* buffer_ = nullptr;
    EGLImageKHR image_ = EGL_NO_IMAGE_KHR;
    Staging staging_;
    GLuint target_ = 0, framebuffer_ = 0, external_ = 0;
};
#endif

}  // namespace

std::string FrameSource::defaultKind() {
#ifdef __ANDROID__
    return "ahb";
#else
    return "gltex";
#endif
}

std::unique_ptr<FrameSource> FrameSource::create(Env& env, std::string kind, int width, int height,
                                                 std::string& error) {
    if (kind.empty()) kind = defaultKind();
    if (kind == "gltex") {
        auto source = std::make_unique<GlTextureSource>(env);
        if (source->init(width, height, error)) return source;
        return nullptr;
    }
#ifdef __ANDROID__
    if (kind == "ahb") {
        auto source = std::make_unique<HardwareBufferSource>(env);
        if (source->init(width, height, error)) return source;
        return nullptr;
    }
#endif
    error = "frame source \"" + kind + "\" is not available here";
    return nullptr;
}

}  // namespace fgtest
