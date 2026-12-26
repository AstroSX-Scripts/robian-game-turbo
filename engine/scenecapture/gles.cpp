// Imports SceneCapture's shared buffers into GLES (see gles.h).
#include "gles.h"
#include <android/log.h>
#include <cstring>

namespace robian::scene_capture {
namespace {
constexpr size_t kMaxImports = 8;
constexpr GLbitfield kStorageFlags = 0;

template <class F>
F proc(const char* name) {
    return reinterpret_cast<F>(eglGetProcAddress(name));
}

const char* const kProbe = R"(#version 310 es
layout(local_size_x = 8, local_size_y = 4) in;
layout(std430, binding = 0) readonly buffer Scene { uint scene[]; };
layout(std430, binding = 1) buffer Result { uint lowest, highest, cleared, same; };
uniform highp sampler2D uFrame;
uniform ivec2 uSize;
uniform int uColorWord, uDepth, uColor;  // uDepth, uColor: Depth and Color
const ivec2 kGrid = ivec2(64, 36);
void main() {
    ivec2 at = (ivec2(gl_GlobalInvocationID.xy) * 2 + 1) * uSize / (kGrid * 2);
    int pixel = at.y * uSize.x + at.x;
    float depth;
    if (uDepth == 0) depth = uintBitsToFloat(scene[pixel]);
    else if (uDepth == 1) depth = float(scene[pixel] & 0xFFFFFFu) / 16777215.0;
    else depth = float((scene[pixel >> 1] >> uint((pixel & 1) * 16)) & 0xFFFFu) / 65535.0;
    // Not negative: the bits order as the values do.
    uint bits = floatBitsToUint(max(depth, 0.0));
    atomicMin(lowest, bits);
    atomicMax(highest, bits);
    if (depth <= 0.0 || depth >= 1.0) atomicAdd(cleared, 1u);
    uint word = scene[uColorWord + pixel];
    vec3 color = uColor == 2 ? vec3(uvec3(word, word >> 10, word >> 20) & 1023u) / 1023.0 : unpackUnorm4x8(word).rgb;
    if (uColor == 1) color = color.bgr;
    if (all(lessThan(abs(color - texelFetch(uFrame, at, 0).rgb), vec3(2.5 / 255.0)))) atomicAdd(same, 1u);
}
)";
constexpr int kSamples = 64 * 36;

GLuint compile() {
    const GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
    glShaderSource(shader, 1, &kProbe, nullptr);
    glCompileShader(shader);
    const GLuint program = glCreateProgram();
    glAttachShader(program, shader);
    glLinkProgram(program);
    glDeleteShader(shader);
    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok == GL_TRUE) return program;
    char log[512] = {};
    glGetProgramInfoLog(program, sizeof(log), nullptr, log);
    __android_log_print(ANDROID_LOG_WARN, "SceneCapture", "Probe shader: %s", log);
    glDeleteProgram(program);
    return 0;
}
}  // namespace

GLuint GlReader::buffer(const Frame& frame) {
    if (failed_ || !frame.buffer) return 0;
    for (const Import& entry : imports_)
        if (entry.slot == frame.slot) return entry.buffer;
    using ClientBuffer = EGLClientBuffer (*)(const AHardwareBuffer*);
    static const auto clientBuffer = proc<ClientBuffer>("eglGetNativeClientBufferANDROID");
    static const auto storage = proc<PFNGLBUFFERSTORAGEEXTERNALEXTPROC>("glBufferStorageExternalEXT");
    const char* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    const EGLClientBuffer client = clientBuffer ? clientBuffer(frame.buffer) : nullptr;
    if (!client || !storage || !extensions || !std::strstr(extensions, "GL_EXT_external_buffer")) {
        failed_ = true;
        __android_log_print(ANDROID_LOG_WARN, "SceneCapture", "GLES cannot import shared buffers");
        return 0;
    }
    while (glGetError() != GL_NO_ERROR) {}
    GLuint name = 0;
    glGenBuffers(1, &name);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, name);
    storage(GL_SHADER_STORAGE_BUFFER, 0, GLsizeiptr(frame.bytes), client, kStorageFlags);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    if (const GLenum error = glGetError()) {
        glDeleteBuffers(1, &name);
        failed_ = true;
        __android_log_print(ANDROID_LOG_WARN, "SceneCapture", "Shared buffer of %zu bytes refused by GLES (0x%x)",
                            frame.bytes, error);
        return 0;
    }
    if (imports_.size() >= kMaxImports) {
        glDeleteBuffers(1, &imports_.front().buffer);
        imports_.erase(imports_.begin());
    }
    imports_.push_back({frame.slot, name});
    return name;
}

bool GlReader::probe(const Frame& frame, GLuint texture, Probe& out) {
    using MapRange = void* (*)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
    using Unmap = GLboolean (*)(GLenum);
    static const auto mapRange = proc<MapRange>("glMapBufferRange");
    static const auto unmap = proc<Unmap>("glUnmapBuffer");
    const GLuint scene = buffer(frame);
    if (!scene || !mapRange || !unmap) return false;
    if (!program_ && !(program_ = compile())) {
        failed_ = true;
        return false;
    }
    if (!result_) glGenBuffers(1, &result_);
    const GLuint start[4] = {0xFFFFFFFFu, 0, 0, 0};
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, result_);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(start), start, GL_DYNAMIC_READ);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, scene);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, result_);
    glUseProgram(program_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    glUniform1i(glGetUniformLocation(program_, "uFrame"), 0);
    glUniform2i(glGetUniformLocation(program_, "uSize"), frame.width, frame.height);
    glUniform1i(glGetUniformLocation(program_, "uColorWord"), GLint(frame.colorOffset / 4));
    glUniform1i(glGetUniformLocation(program_, "uDepth"), GLint(frame.depth));
    glUniform1i(glGetUniformLocation(program_, "uColor"), GLint(frame.color));
    glDispatchCompute(8, 9, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    GLuint got[4] = {};
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, result_);
    const void* data = mapRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(got), GL_MAP_READ_BIT);
    if (data) {
        std::memcpy(got, data, sizeof(got));
        unmap(GL_SHADER_STORAGE_BUFFER);
    }
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, 0);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    if (!data) return false;
    std::memcpy(&out.lowest, &got[0], 4);
    std::memcpy(&out.highest, &got[1], 4);
    out.cleared = float(got[2]) / float(kSamples);
    out.same = float(got[3]) / float(kSamples);
    return true;
}

void GlReader::release() {
    for (const Import& entry : imports_) glDeleteBuffers(1, &entry.buffer);
    imports_.clear();
    if (result_) glDeleteBuffers(1, &result_);
    if (program_) glDeleteProgram(program_);
    result_ = program_ = 0;
}

}  // namespace robian::scene_capture
