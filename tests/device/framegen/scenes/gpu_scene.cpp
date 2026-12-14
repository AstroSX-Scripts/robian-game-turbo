#include "gpu_scene.h"

namespace fgtest {
namespace {

const char* kVertex = R"(#version 310 es
void main() {
    vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
    gl_Position = vec4(p, 0.0, 1.0);
}
)";

const char* kFragment = R"(#version 310 es
precision highp float;
precision highp int;
uniform float uS;
uniform vec2 uSize;
uniform vec2 uPan;
uniform vec2 uTurn;      // yaw, pitch in degrees per frame
uniform int uObjects;
uniform float uSpeed;
uniform int uHud;
uniform float uNoise;
out vec4 oColor;

float hashf(ivec2 p, int s) {
    uint h = uint(p.x) * 374761393u + uint(p.y) * 668265263u + uint(s) * 2246822519u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    return float((h ^ (h >> 16u)) & 0xffffu) / 65535.0;
}
float vnoise(vec2 q, int s) {
    vec2 i = floor(q);
    vec2 f = q - i;
    ivec2 c = ivec2(i);
    return mix(mix(hashf(c, s), hashf(c + ivec2(1, 0), s), f.x),
               mix(hashf(c + ivec2(0, 1), s), hashf(c + ivec2(1, 1), s), f.x), f.y);
}
vec3 texel(vec2 p, int s) {
    float n = 0.55 * vnoise(p / 24.0, s) + 0.3 * vnoise(p / 7.0, s + 1) + 0.15 * vnoise(p / 2.5, s + 2);
    return vec3(n, 0.6 * n + 0.4 * vnoise(p / 40.0, s + 3), 1.0 - n);
}
vec3 sphere(vec2 p) {
    float f = 0.5 * uSize.x;
    vec2 a = radians(uTurn * uS);
    vec3 d = vec3(p - 0.5 * uSize, f);
    float ry = d.y * cos(a.y) - d.z * sin(a.y);
    float rz = d.y * sin(a.y) + d.z * cos(a.y);
    float rx = d.x * cos(a.x) + rz * sin(a.x);
    rz = -d.x * sin(a.x) + rz * cos(a.x);
    float lon = atan(rx, rz), lat = atan(ry, sqrt(rx * rx + rz * rz));
    return texel(vec2(lon, lat) * f + 4000.0, 7);
}
void main() {
    vec2 p = gl_FragCoord.xy;
    if (uHud != 0 && p.x > 24.0 && p.x < 330.0 && p.y > 24.0 && p.y < 70.0) {
        float v = ((int(p.x) / 3 + int(p.y) / 9) % 2) == 1 ? 0.95 : 0.1;
        oColor = vec4(vec3(v), 1.0);
        return;
    }
    vec3 c;
    bool done = false;
    for (int i = uObjects - 1; i >= 0 && !done; --i) {
        vec2 size = vec2(40.0 + 120.0 * hashf(ivec2(i, 1), 9), 40.0 + 100.0 * hashf(ivec2(i, 2), 9));
        vec2 start = vec2(hashf(ivec2(i, 3), 9), hashf(ivec2(i, 4), 9)) * uSize;
        float angle = 6.2831853 * hashf(ivec2(i, 5), 9);
        vec2 v = uSpeed * (0.4 + 0.6 * hashf(ivec2(i, 6), 9)) * vec2(cos(angle), sin(angle));
        // Wraps around the picture so objects stay on screen in long runs.
        vec2 o = mod(start + v * uS, uSize + size) - size;
        vec2 q = p - o;
        if (all(greaterThanEqual(q, vec2(0.0))) && all(lessThan(q, size))) {
            c = (i % 2) == 1 ? texel(q, 31 + i) : vec3(hashf(ivec2(i, 1), 3), hashf(ivec2(i, 2), 3), hashf(ivec2(i, 3), 3));
            done = true;
        }
    }
    if (!done) c = uTurn != vec2(0.0) ? sphere(p) : texel(p + uPan * uS, 7);
    if (uNoise > 0.0) {
        int seed = 900 + int(uS);
        c += (vec3(hashf(ivec2(p), seed), hashf(ivec2(p), seed + 1), hashf(ivec2(p), seed + 2)) - 0.5) * uNoise;
    }
    oColor = vec4(clamp(c, 0.0, 1.0), 1.0);
}
)";

GLuint compile(GLenum type, const char* source, std::string& error) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048] = {};
        glGetShaderInfoLog(shader, sizeof log, nullptr, log);
        error = std::string("shader compile failed: ") + log;
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint link(GLuint program, std::string& error) {
    glLinkProgram(program);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048] = {};
        glGetProgramInfoLog(program, sizeof log, nullptr, log);
        error = std::string("program link failed: ") + log;
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

const char* const kNames[] = {"pan", "turn", "busy", "grain", "still", nullptr};

}  // namespace

GLuint buildProgram(const char* vertex, const char* fragment, std::string& error) {
    GLuint vs = compile(GL_VERTEX_SHADER, vertex, error);
    if (!vs) return 0;
    GLuint fs = compile(GL_FRAGMENT_SHADER, fragment, error);
    if (!fs) {
        glDeleteShader(vs);
        return 0;
    }
    GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    program = link(program, error);
    glDeleteShader(vs);
    glDeleteShader(fs);
    return program;
}

GLuint buildCompute(const char* source, std::string& error) {
    GLuint cs = compile(GL_COMPUTE_SHADER, source, error);
    if (!cs) return 0;
    GLuint program = glCreateProgram();
    glAttachShader(program, cs);
    program = link(program, error);
    glDeleteShader(cs);
    return program;
}

const char* const* gpuSceneNames() { return kNames; }

GpuSceneParams gpuScene(const std::string& name) {
    GpuSceneParams p;
    p.name = name;
    if (name == "turn") {
        p.panX = p.panY = 0;
        p.yaw = 6;
        p.pitch = 1;
    } else if (name == "busy") {
        p.objects = 20;
        p.objectSpeed = 40;
    } else if (name == "grain") {
        p.noise = 0.25f;
    } else if (name == "still") {
        p.still = true;
    }
    return p;
}

GpuScene::~GpuScene() {
    if (program_) glDeleteProgram(program_);
    if (vao_) glDeleteVertexArrays(1, &vao_);
}

bool GpuScene::init(std::string& error) {
    program_ = buildProgram(kVertex, kFragment, error);
    if (!program_) return false;
    glGenVertexArrays(1, &vao_);
    uS_ = glGetUniformLocation(program_, "uS");
    uSize_ = glGetUniformLocation(program_, "uSize");
    uPan_ = glGetUniformLocation(program_, "uPan");
    uTurn_ = glGetUniformLocation(program_, "uTurn");
    uObjects_ = glGetUniformLocation(program_, "uObjects");
    uSpeed_ = glGetUniformLocation(program_, "uSpeed");
    uHud_ = glGetUniformLocation(program_, "uHud");
    uNoise_ = glGetUniformLocation(program_, "uNoise");
    return true;
}

void GpuScene::draw(const GpuSceneParams& params, int index, FrameSource& target) {
    glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer());
    glViewport(0, 0, target.width, target.height);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glUseProgram(program_);
    glUniform1f(uS_, params.still ? 0.f : float(index));
    glUniform2f(uSize_, float(target.width), float(target.height));
    glUniform2f(uPan_, params.panX, params.panY);
    glUniform2f(uTurn_, params.yaw, params.pitch);
    glUniform1i(uObjects_, params.objects);
    glUniform1f(uSpeed_, params.objectSpeed);
    glUniform1i(uHud_, params.hud ? 1 : 0);
    glUniform1f(uNoise_, params.noise);
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glUseProgram(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

}  // namespace fgtest
