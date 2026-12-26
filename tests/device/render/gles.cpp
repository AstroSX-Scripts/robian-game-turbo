// Games drawn with OpenGL ES 1.1 to 3.2, and one drawn by the CPU.
#include "render.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES/gl.h>
#include <GLES3/gl32.h>
#include <dlfcn.h>
#include <cstddef>
#include <cstring>

namespace render {
namespace {
// OpenGL ES 1 games call libGLESv1_CM, whose functions have the same names.
struct One {
    void* library = dlopen("libGLESv1_CM.so", RTLD_NOW);
#define ONE(name) decltype(&::name) name = reinterpret_cast<decltype(&::name)>(dlsym(library, #name))
    ONE(glViewport);
    ONE(glClearColor);
    ONE(glClear);
    ONE(glEnableClientState);
    ONE(glVertexPointer);
    ONE(glColorPointer);
    ONE(glDrawArrays);
    ONE(glGetError);
    ONE(glGetString);
#undef ONE
};
const One& one() {
    static const One functions;
    return functions;
}

class GlesGame final : public Game {
public:
    GlesGame(int major, int minor) : major_(major), minor_(minor) {}

    bool start(ANativeWindow* window) override {
        display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        eglInitialize(display_, nullptr, nullptr);
        const EGLint kind = major_ == 1 ? EGL_OPENGL_ES_BIT : major_ == 2 ? EGL_OPENGL_ES2_BIT : EGL_OPENGL_ES3_BIT;
        const EGLint attributes[] = {EGL_RENDERABLE_TYPE,
                                     kind,
                                     EGL_SURFACE_TYPE,
                                     EGL_WINDOW_BIT,
                                     EGL_RED_SIZE,
                                     8,
                                     EGL_GREEN_SIZE,
                                     8,
                                     EGL_BLUE_SIZE,
                                     8,
                                     EGL_ALPHA_SIZE,
                                     8,
                                     EGL_SAMPLE_BUFFERS,
                                     samples ? 1 : 0,
                                     EGL_SAMPLES,
                                     samples,
                                     EGL_NONE};
        EGLint count = 0;
        if (!eglChooseConfig(display_, attributes, &config_, 1, &count) || !count) return fail("no EGL config");
        const EGLint version[] = {EGL_CONTEXT_MAJOR_VERSION, major_, major_ == 3 ? EGL_CONTEXT_MINOR_VERSION : EGL_NONE,
                                  minor_, EGL_NONE};
        context_ = eglCreateContext(display_, config_, EGL_NO_CONTEXT, version);
        if (!context_) return fail("no context");
        return open(window) && (major_ == 1 || prepare());
    }

    bool open(ANativeWindow* window) {
        surface_ = eglCreateWindowSurface(display_, config_, window, nullptr);
        if (!surface_) return fail("no window surface");
        if (!eglMakeCurrent(display_, surface_, surface_, context_)) return fail("eglMakeCurrent failed");
        eglQuerySurface(display_, surface_, EGL_WIDTH, &width);
        eglQuerySurface(display_, surface_, EGL_HEIGHT, &height);
        auto text = [this](GLenum name) {
            const GLubyte* value = major_ == 1 ? one().glGetString(name) : glGetString(name);
            return std::string(value ? reinterpret_cast<const char*>(value) : "");
        };
        gpu = text(GL_RENDERER);
        vendor = text(GL_VENDOR);
        this->version = text(GL_VERSION);
        glGetIntegerv(GL_SAMPLES, &gotSamples);
        return true;
    }

    bool draw(int frame) override {
        eglQuerySurface(display_, surface_, EGL_WIDTH, &width);
        eglQuerySurface(display_, surface_, EGL_HEIGHT, &height);
        const int viewWidth = screenPixels ? displayWidth : width, viewHeight = screenPixels ? displayHeight : height;
        const auto points = triangles(frame);
        GLenum code = 0;
        if (major_ == 1) {
            const One& gl = one();
            gl.glViewport(0, 0, viewWidth, viewHeight);
            gl.glClearColor(0, 0, 0, 1);
            gl.glClear(GL_COLOR_BUFFER_BIT);
            gl.glEnableClientState(GL_VERTEX_ARRAY);
            gl.glEnableClientState(GL_COLOR_ARRAY);
            std::vector<float> colors;
            for (const Vertex& v : points) colors.insert(colors.end(), {v.r, v.g, v.b, 1.f});
            gl.glVertexPointer(2, GL_FLOAT, sizeof(Vertex), points.data());
            gl.glColorPointer(4, GL_FLOAT, 0, colors.data());
            gl.glDrawArrays(GL_TRIANGLES, 0, GLsizei(points.size()));
            code = gl.glGetError();
        } else {
            // 3.0 and later draw off screen first and copy, as games with effects do. The copy cannot go into an MSAA
            // window.
            const bool offScreen = major_ == 3 && !samples;
            if (offScreen) glBindFramebuffer(GL_FRAMEBUFFER, target(width, height));
            if (offScreen)
                glViewport(0, 0, width, height);
            else
                glViewport(0, 0, viewWidth, viewHeight);
            glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            glUseProgram(program_);
            glBindBuffer(GL_ARRAY_BUFFER, buffer_);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(points.size() * sizeof(Vertex)), points.data(), GL_STREAM_DRAW);
            attribute(position_, 2, sizeof(Vertex), 0);
            attribute(color_, 3, sizeof(Vertex), offsetof(Vertex, r));
            glDrawArrays(GL_TRIANGLES, 0, GLsizei(points.size()));
            if (major_ == 3 && minor_ >= 1) compute();
            if (offScreen) {
                glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer_);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
                glBlitFramebuffer(0, 0, width, height, 0, 0, viewWidth, viewHeight, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                glViewport(0, 0, viewWidth, viewHeight);
            }
            square();
            code = glGetError();
            // What the engine puts under the game must not show through.
            GLint bound = -1, view[4] = {};
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound);
            glGetIntegerv(GL_VIEWPORT, view);
            if (bound != 0) return fail("framebuffer " + std::to_string(bound) + " is bound instead of the window");
            if (view[2] != viewWidth || view[3] != viewHeight)
                return fail("the viewport reads " + std::to_string(view[2]) + "x" + std::to_string(view[3]));
        }
        if (code) return fail("GL error " + std::to_string(code));
        return eglSwapBuffers(display_, surface_) || fail("eglSwapBuffers failed");
    }

    void stop() override {
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (surface_) eglDestroySurface(display_, surface_);
        if (context_) eglDestroyContext(display_, context_);
        surface_ = EGL_NO_SURFACE;
        context_ = EGL_NO_CONTEXT;
        framebuffer_ = texture_ = 0;
        targetWidth_ = targetHeight_ = 0;
    }

private:
    bool fail(const std::string& why) {
        if (error.empty()) error = why + " (EGL " + std::to_string(eglGetError()) + ")";
        return false;
    }
    static GLuint compile(GLenum kind, const std::string& text) {
        const GLuint shader = glCreateShader(kind);
        const char* source = text.c_str();
        glShaderSource(shader, 1, &source, nullptr);
        glCompileShader(shader);
        return shader;
    }
    GLuint link(std::initializer_list<GLuint> shaders) {
        const GLuint program = glCreateProgram();
        for (GLuint shader : shaders) glAttachShader(program, shader);
        glLinkProgram(program);
        GLint done = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &done);
        if (!done) {
            char log[300] = {};
            glGetProgramInfoLog(program, sizeof log, nullptr, log);
            fail(std::string("shader: ") + log);
        }
        return program;
    }
    static void attribute(GLint index, int size, int stride, size_t offset) {
        glEnableVertexAttribArray(GLuint(index));
        glVertexAttribPointer(GLuint(index), size, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offset));
    }
    bool prepare() {
        const bool modern = major_ == 3;
        const std::string head = modern ? "#version 3" + std::to_string(minor_) + "0 es\n" : "";
        const char* in = modern ? "in" : "attribute";
        const char* out = modern ? "out" : "varying";
        const char* fragmentIn = modern ? "in" : "varying";
        const std::string result = modern ? "out vec4 result;\n" : "";
        const char* target = modern ? "result" : "gl_FragColor";
        auto vertex = [&](const std::string& extra) {
            return head + in + " vec2 position;\n" + in + " vec3 color;\n" + out +
                   " vec3 c;\nvoid main(){gl_Position=vec4(position,0.,1.);c=color;" + extra + "}";
        };
        program_ = link({compile(GL_VERTEX_SHADER, vertex("")),
                         compile(GL_FRAGMENT_SHADER, head + "precision mediump float;\n" + fragmentIn + " vec3 c;\n" +
                                                         result + "void main(){" + target + "=vec4(c,1.);}")});
        textured_ =
            link({compile(GL_VERTEX_SHADER, vertex("")),
                  compile(GL_FRAGMENT_SHADER, head + "precision mediump float;\nuniform sampler2D image;\n" +
                                                  fragmentIn + " vec3 c;\n" + result + "void main(){" + target + "=" +
                                                  (modern ? "texture" : "texture2D") + "(image,c.xy);}")});
        position_ = glGetAttribLocation(program_, "position");
        color_ = glGetAttribLocation(program_, "color");
        glGenBuffers(1, &buffer_);
        if (modern) {
            GLuint arrays = 0;
            glGenVertexArrays(1, &arrays);
            glBindVertexArray(arrays);
        }
        if (modern && minor_ >= 1) {
            // Counts frames: the picture stays, the compute path is used.
            compute_ = link({compile(
                GL_COMPUTE_SHADER,
                head +
                    "layout(local_size_x=1) in;\nlayout(std430,binding=0) buffer Data{uint count;};\nvoid main(){count+=1u;}")});
            glGenBuffers(1, &storage_);
            const GLuint zero = 0;
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, storage_);
            glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof zero, &zero, GL_DYNAMIC_COPY);
        }
        // Levels 0 to 3 are black, the smaller ones yellow: which shows tells the LOD bias.
        glGenTextures(1, &levels_);
        glBindTexture(GL_TEXTURE_2D, levels_);
        for (int level = 0, size = 1024; size; ++level, size /= 2) {
            std::vector<uint8_t> pixels(size_t(size) * size * 4, 0);
            for (size_t i = 0; i < pixels.size(); i += 4) {
                pixels[i] = pixels[i + 1] = level > 3 ? 255 : 0;
                pixels[i + 3] = 255;
            }
            glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        }
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        return error.empty();
    }
    GLuint target(int w, int h) {
        if (framebuffer_ && w == targetWidth_ && h == targetHeight_) return framebuffer_;
        if (!framebuffer_) {
            glGenFramebuffers(1, &framebuffer_);
            glGenTextures(1, &texture_);
        }
        targetWidth_ = w;
        targetHeight_ = h;
        glBindTexture(GL_TEXTURE_2D, texture_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture_, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) fail("incomplete framebuffer");
        return framebuffer_;
    }
    void compute() {
        glUseProgram(compute_);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, storage_);
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_ALL_BARRIER_BITS);
    }
    // A square over the lower middle, small enough for level 2 or 3 of its texture.
    void square() {
        const float x = .15f, top = 1 - 2 * .60f, bottom = 1 - 2 * .78f;
        const Vertex points[] = {
            {-x, top, 0, 0, 0}, {x, top, 1, 0, 0}, {-x, bottom, 0, .25f, 0}, {x, bottom, 1, .25f, 0}};
        glUseProgram(textured_);
        glBindTexture(GL_TEXTURE_2D, levels_);
        glBindBuffer(GL_ARRAY_BUFFER, buffer_);
        glBufferData(GL_ARRAY_BUFFER, sizeof points, points, GL_STREAM_DRAW);
        attribute(glGetAttribLocation(textured_, "position"), 2, sizeof(Vertex), 0);
        attribute(glGetAttribLocation(textured_, "color"), 3, sizeof(Vertex), offsetof(Vertex, r));
        if (major_ == 3 && minor_ == 2) {
            const GLushort order[] = {0, 1, 2, 3};
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
            glDrawElementsBaseVertex(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, order, 0);
        } else {
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
    }

    const int major_, minor_;
    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLConfig config_ = nullptr;
    EGLContext context_ = EGL_NO_CONTEXT;
    EGLSurface surface_ = EGL_NO_SURFACE;
    GLuint program_ = 0, textured_ = 0, compute_ = 0, buffer_ = 0, storage_ = 0, levels_ = 0;
    GLuint framebuffer_ = 0, texture_ = 0;
    GLint position_ = 0, color_ = 0;
    int targetWidth_ = 0, targetHeight_ = 0;
};

class CpuGame final : public Game {
public:
    bool start(ANativeWindow* window) override {
        window_ = window;
        ANativeWindow_acquire(window);
        gpu = "none";
        return ANativeWindow_setBuffersGeometry(window, 0, 0, WINDOW_FORMAT_RGBA_8888) == 0;
    }
    bool draw(int frame) override {
        ANativeWindow_Buffer buffer{};
        if (ANativeWindow_lock(window_, &buffer, nullptr)) {
            error = "ANativeWindow_lock failed";
            return false;
        }
        width = buffer.width;
        height = buffer.height;
        for (const Rect& rect : scene(frame))
            for (int y = int(rect.y0 * height + .5f); y < int(rect.y1 * height + .5f); ++y)
                for (int x = int(rect.x0 * width + .5f); x < int(rect.x1 * width + .5f); ++x)
                    static_cast<uint32_t*>(buffer.bits)[y * buffer.stride + x] =
                        0xff000000u | uint32_t(rect.color.b) << 16 | uint32_t(rect.color.g) << 8 |
                        uint32_t(rect.color.r);
        return ANativeWindow_unlockAndPost(window_) == 0;
    }
    void stop() override { ANativeWindow_release(window_); }

private:
    ANativeWindow* window_ = nullptr;
};
}  // namespace

std::unique_ptr<Game> glesGame(int major, int minor) { return std::make_unique<GlesGame>(major, minor); }
std::unique_ptr<Game> cpuGame() { return std::make_unique<CpuGame>(); }
}  // namespace render
