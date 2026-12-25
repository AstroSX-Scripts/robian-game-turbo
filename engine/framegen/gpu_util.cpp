// Tuning constants and GLES helpers shared by the GPU side of frame generation (Gpu, in interpolator.cpp and the files next to it).
#include "gpu_util.h"

namespace framegen::gpu_util {
GLuint compileShader(GLenum type, const std::string& source, const char* name) {
    GLuint shader = glCreateShader(type);
    if (!shader) return 0;
    const char* text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok != GL_TRUE) {
        char log[1024] = {};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        FRAMEGEN_LOG(ANDROID_LOG_WARN, "Shader %s failed to compile: %s", name, log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint linkProgram(std::initializer_list<GLuint> shaders, const char* name, bool bindPosition) {
    bool complete = true;
    for (GLuint shader : shaders) complete = complete && shader != 0;
    GLuint program = complete ? glCreateProgram() : 0;
    if (program) {
        for (GLuint shader : shaders) glAttachShader(program, shader);
        if (bindPosition) glBindAttribLocation(program, 0, "aPosition");
        glLinkProgram(program);
    }
    for (GLuint shader : shaders) if (shader) glDeleteShader(shader);
    if (!program) return 0;
    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok != GL_TRUE) {
        char log[1024] = {};
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        FRAMEGEN_LOG(ANDROID_LOG_WARN, "Program %s failed to link: %s", name, log);
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

GLuint graphics(const char* vertex, const char* fragment, const char* name) {
    return linkProgram({compileShader(GL_VERTEX_SHADER, vertex, name),
                        compileShader(GL_FRAGMENT_SHADER, fragment, name)}, name, true);
}

// A fragment shader that draws the window: |body| writes its color through shown().
std::string windowFragment(const std::string& body) {
    return std::string("#version 300 es\nprecision mediump float;\n") + virtual_blur::colorCorrectFunction +
           shaders::kShown + body;
}

GLuint computeProgram(const char* defines, const char* prelude, const char* body, const char* name) {
    return linkProgram({compileShader(GL_COMPUTE_SHADER,
                                      std::string("#version 310 es\n") + defines + prelude + body, name)},
                       name, false);
}

void samplers(GLuint program, std::initializer_list<const char*> names) {
    glUseProgram(program);
    GLint unit = 0;
    for (const char* name : names) {
        const GLint location = glGetUniformLocation(program, name);
        if (location >= 0) glUniform1i(location, unit);
        ++unit;
    }
}

GLint at(GLuint program, const char* name) { return glGetUniformLocation(program, name); }

GLuint makeTexture(GLenum format, int width, int height, GLenum filter) {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorage2D(GL_TEXTURE_2D, 1, format, width, height);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return texture;
}

GLuint makeFramebuffer(GLuint texture) {
    if (!texture) return 0;
    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glDeleteFramebuffers(1, &framebuffer);
        framebuffer = 0;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return framebuffer;
}

void deleteTexture(GLuint& texture) {
    if (texture) glDeleteTextures(1, &texture);
    texture = 0;
}

void deleteFramebuffer(GLuint& framebuffer) {
    if (framebuffer) glDeleteFramebuffers(1, &framebuffer);
    framebuffer = 0;
}

void deleteProgram(GLuint& program) {
    if (program) glDeleteProgram(program);
    program = 0;
}

void bindTexture(int unit, GLuint texture) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, texture);
}

int groups(int count, int size) { return (count + size - 1) / size; }

void drainErrors() {
    for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i) {}
}

// Tilers can skip loading the old contents of a target that is fully redrawn.
void bindTarget(GLuint framebuffer, int width, int height) {
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    const GLenum attachment = framebuffer ? GL_COLOR_ATTACHMENT0 : GL_COLOR;
    glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &attachment);
    glViewport(0, 0, width, height);
}
}  // namespace framegen::gpu_util
