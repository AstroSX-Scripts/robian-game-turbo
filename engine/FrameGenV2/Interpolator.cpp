// GPU side of Frame generation: frame ring, luma pyramid, hierarchical
// bidirectional block matching, per-phase motion field splatting and the
// final occlusion-aware interpolation. Runs only on the presenter thread.
#include "Internal.h"
#include "SceneShaders.h"
#include "Shaders.h"
#include "Switches.h"
#include "../MotionBlur/ColorShaders.h"
#include "../MotionBlur/UpscaleShaders.h"
#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>

namespace fgv2 {
namespace {

constexpr float kLambda = 4.f;            // SAD penalty per pixel of distance to the prediction
constexpr float kCell = 16.f;             // L0 block (8 half-resolution pixels) in full-resolution pixels
constexpr float kConfidenceScale = 1.f / 32.f;  // mean absolute difference at which confidence reaches 0
// A block whose best match still differs by more than this (0..255 luma) found
// no counterpart; when most blocks are like that in both directions the frames
// show different scenes, and only then is the nearer real frame shown. Between
// unrelated frames of a driving game 80 to 90% of the blocks fail; between
// successive frames at 10 to 25 fps 20 to 35%, with one skipped up to 46%. A
// limit of 30% there made most in-between frames copies of real ones.
constexpr float kSceneCutCost = 6.f;
constexpr float kSceneCutFraction = 0.65f;
// A turn too fast to follow keeps enough cheap chance matches (sky, road) to
// stay below that limit. There the two directions disagree: with fewer than
// kConfirmed of the vectors confirmed by the other direction the in-between
// frames were worse than a plain blend, from 0.44 up they were better. Dark or
// repeating scenes also confirm few vectors but match well, hence the second
// condition, kLostFraction of the blocks without a match.
constexpr float kLostFraction = 0.3f;
constexpr float kConfirmed = 0.42f;
constexpr float kFilledCost = 32.f;       // occlusion-filled blocks: zero splat confidence
// The motion decision runs per block of this many source pixels square (1/16
// of the pixels); the final pass refines motion edges per pixel.
constexpr float kBlock = 4.f;
// A tile is uniform when both fields of it and its 8 neighbours agree within
// this many pixels.
constexpr float kUniformTolerance = 0.75f;
// Camera model: sample blocks whose best match costs more than this are left
// out, and at least this many of the 256 sampled blocks must follow the fitted
// homography for it to be trusted.
constexpr float kCameraMaxCost = 12.f;
constexpr int kCameraMinInliers = 48;
// Fraction of the 256 sampled blocks that must follow the camera model before
// the final pass interpolates a pair that fails the scene-cut test.
constexpr float kCameraTrust = 0.35f;
// Confidence-aware median (Switches::confidentMedian): a block keeps its own
// vector over the 3x3 median when its own match costs at most kKeepCost and
// the median vector's match at this block costs more than kKeepRatio times
// that plus kKeepMargin (mean absolute luma difference, 0..255).
constexpr float kKeepCost = 6.f;
constexpr float kKeepRatio = 1.5f;
constexpr float kKeepMargin = 1.5f;

// Switches::fades: whole-picture histograms closer than this many luma steps on
// average (0..255) are the same brightness.
constexpr float kFadeMinDistance = 1.5f;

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
        FGV2_LOG(ANDROID_LOG_WARN, "Shader %s failed to compile: %s", name, log);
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
        FGV2_LOG(ANDROID_LOG_WARN, "Program %s failed to link: %s", name, log);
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

}  // namespace

bool Gpu::init(bool compute) {
    drainErrors();
    static const GLfloat triangle[] = {-1.f, -1.f, 3.f, -1.f, -1.f, 3.f};
    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(triangle), triangle, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DITHER);

    ingest_ = graphics(shaders::kVertex, shaders::kIngest, "ingest");
    if (!ingest_) {
        ingest_ = graphics(shaders::kVertexLegacy, shaders::kIngestLegacy, "ingest-legacy");
        legacyIngest_ = ingest_ != 0;
    }
    blit_ = graphics(shaders::kVertex, windowFragment(shaders::kBlit).c_str(), "blit");
    mix_ = graphics(shaders::kVertex, windowFragment(shaders::kMix).c_str(), "mix");
    if (!ingest_ || !blit_ || !mix_) {
        release();
        return false;
    }
    samplers(ingest_, {"uSource"});
    samplers(blit_, {"uSource"});
    samplers(mix_, {"uPrevious", "uCurrent"});

    if (compute) {
        luma_ = graphics(shaders::kVertex, (std::string("#version 300 es\n") + shaders::kLuma).c_str(), "luma");
        downsample_ = graphics(shaders::kVertex, shaders::kDownsample, "downsample");
        // compose needs the camera snippet, which sets its precisions, in front of it.
        const std::string composeVertex =
            std::string("#version 300 es\nprecision highp float;\nprecision highp int;\n") + shaders::kComposeVertex;
        const std::string composeFragment =
            windowFragment(std::string("#define CAMERA_VARYINGS 1\n") + shaders::kCameraFunctions + shaders::kCompose);
        compose_ = graphics(composeVertex.c_str(), composeFragment.c_str(), "compose");
        staticTiles_ = computeProgram("", "", shaders::kStaticTiles, "static-tiles");
        classify_ = computeProgram("", "", shaders::kClassify, "classify");
        decide_ = computeProgram("", shaders::kCameraFunctions, shaders::kDecide, "decide");
        pick_ = computeProgram(shaders::kPickFlags, shaders::kCameraFunctions, shaders::kPick, "pick");
        flowTop_ = computeProgram("#define RADIUS 22\n", shaders::kCameraFunctions, shaders::kFlow, "flow-top");
        // The upscaled parent vector is within about one pixel at the finer
        // level, so +-3 is ample: 49 positions instead of 81, the same
        // in-between quality on the host check (src/test/cpp/framegen_v2_quality).
        flowRefine_ = computeProgram("#define RADIUS 3\n#define PREDICT 1\n", shaders::kCameraFunctions,
                                     shaders::kFlow, "flow-refine");
        median_ = computeProgram("", "", shaders::kMedian, "median");
        stats_ = computeProgram("", "", shaders::kStats, "stats");
        occlusion_ = computeProgram("", shaders::kCameraFunctions, shaders::kOcclusion, "occlusion");
        camera_ = computeProgram("", "", shaders::kCamera, "camera");
        fade_ = computeProgram("", "", shaders::kFade, "fade");
        clear_ = computeProgram("", "", shaders::kClear, "clear");
        if (kCpuMotion) pack_ = computeProgram("", "", shaders::kPack, "pack");
        splat_ = computeProgram("", "", shaders::kSplat, "splat");
        resolve_ = computeProgram("", "", shaders::kResolve, "resolve");
        interpolation_ = luma_ && downsample_ && compose_ && staticTiles_ && classify_ && decide_ && pick_ &&
                         flowTop_ && flowRefine_ && median_ && stats_ && occlusion_ && clear_ && splat_ &&
                         resolve_ && camera_ && fade_;
        if (interpolation_) {
            samplers(luma_, {"uSource", "uFade"});
            samplers(fade_, {"uPrevLuma", "uCurLuma"});
            if (pack_) samplers(pack_, {"uSource"});
            samplers(downsample_, {"uSource"});
            samplers(compose_, {"uPrev", "uCur", "uPicks", "uStats"});
            samplers(pick_, {"uPrevLuma", "uCurLuma", "uTiles", "uBlocks"});
            samplers(staticTiles_, {"uPrevLuma", "uCurLuma", "uFlowF", "uFlowB"});
            samplers(classify_, {"uFieldF", "uFieldB", "uStatic"});
            samplers(decide_, {"uPrevLuma", "uCurLuma", "uFieldF", "uFieldB", "uFlowF", "uFlowB", "uTiles"});
            samplers(flowTop_, {"uSource", "uTarget", "uCoarse"});
            samplers(flowRefine_, {"uSource", "uTarget", "uCoarse"});
            samplers(median_, {"uFlow", "uSource", "uTarget"});
            samplers(stats_, {"uFlowF", "uFlowB", "uBefore"});
            samplers(occlusion_, {"uFlowF", "uFlowB", "uStats"});
            samplers(camera_, {"uFlowF", "uFlowB"});
            samplers(splat_, {"uFlowF", "uFlowB"});
            samplers(resolve_, {"uFlowF", "uFlowB"});
        } else {
            for (GLuint* program : {&luma_, &downsample_, &compose_, &staticTiles_, &classify_, &decide_, &pick_,
                                    &flowTop_, &flowRefine_, &median_, &stats_, &occlusion_, &clear_, &splat_,
                                    &resolve_, &camera_, &fade_, &pack_})
                deleteProgram(*program);
        }
    }
    glUseProgram(0);
    readHardware();
    FGV2_LOG(ANDROID_LOG_INFO, "GPU ready: interpolation=%d ingest=%s", interpolation_ ? 1 : 0,
             legacyIngest_ ? "essl1" : "essl3");
    return true;
}

void Gpu::readHardware() {
    const char* list = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    const auto has = [list](const char* name) {
        if (!list) return false;
        const size_t length = std::strlen(name);
        for (const char* at = list; (at = std::strstr(at, name)) != nullptr; at += length) {
            if ((at == list || at[-1] == ' ') && (at[length] == '\0' || at[length] == ' ')) return true;
        }
        return false;
    };
    hwMotion_ = has("GL_QCOM_motion_estimation");
    hwMotionBlockX_ = hwMotionBlockY_ = 0;
    if (hwMotion_) {
        // MOTION_ESTIMATION_SEARCH_BLOCK_X_QCOM / _Y_QCOM
        glGetIntegerv(0x8C90, &hwMotionBlockX_);
        glGetIntegerv(0x8C91, &hwMotionBlockY_);
    }
    hwExtrapolate_ = has("GL_QCOM_frame_extrapolation")
                         ? reinterpret_cast<ExtrapolateProc>(eglGetProcAddress("glExtrapolateTex2DQCOM"))
                         : nullptr;
    hwEstimate_ = hwMotion_ ? reinterpret_cast<EstimateProc>(eglGetProcAddress("glTexEstimateMotionQCOM")) : nullptr;
    if (hwEstimate_ && interpolation_) {
        flowHardware_ = computeProgram("#define RADIUS 3\n#define HWPREDICT 1\n", shaders::kCameraFunctions,
                                       shaders::kFlow, "flow-hardware");
        if (flowHardware_) samplers(flowHardware_, {"uSource", "uTarget", "uCoarse"});
    }
    drainErrors();
    FGV2_LOG(ANDROID_LOG_INFO, "GPU hardware: motion estimation=%d (block %dx%d) frame extrapolation=%d",
             hwMotion_ ? 1 : 0, hwMotionBlockX_, hwMotionBlockY_, hwExtrapolate_ ? 1 : 0);
}

void Gpu::release() {
    freeSized();
    for (GLuint* program : {&ingest_, &blit_, &mix_, &luma_, &downsample_, &compose_, &staticTiles_, &classify_,
                            &decide_, &pick_, &flowTop_, &flowRefine_, &median_, &stats_, &occlusion_, &clear_, &splat_,
                            &resolve_, &camera_, &fade_, &flowHardware_, &pack_})
        deleteProgram(*program);
    motion_.reset();
    releaseScenePrograms();
    freeUpscale();
    freeCounts();
    if (vbo_) glDeleteBuffers(1, &vbo_);
    if (vao_) glDeleteVertexArrays(1, &vao_);
    vbo_ = vao_ = 0;
    interpolation_ = false;
}

bool Gpu::allocate(int width, int height) {
    freeSized();
    drainErrors();
    width_ = width;
    height_ = height;
    for (Frame& frame : frames_) {
        frame.color = makeTexture(GL_RGBA8, width, height, GL_LINEAR);
        frame.colorFbo = makeFramebuffer(frame.color);
        if (!frame.colorFbo || glGetError() != GL_NO_ERROR) {
            FGV2_LOG(ANDROID_LOG_ERROR, "Cannot allocate %dx%d frame textures", width, height);
            freeSized();
            return false;
        }
    }
    sizeInterpolates_ = interpolation_ && allocateAnalysis();
    if (interpolation_ && !sizeInterpolates_) {
        freeAnalysis();
        FGV2_LOG(ANDROID_LOG_WARN, "Interpolation unavailable at %dx%d; presenting real frames", width, height);
    }
    return true;
}

bool Gpu::allocateAnalysis() {
    const int width0 = std::max(1, width_ / 2), height0 = std::max(1, height_ / 2);
    if (width0 < 16 || height0 < 16) return false;
    levels_ = 1;
    while (levels_ < kMaxLevels && (width0 >> levels_) >= 32 && (height0 >> levels_) >= 32) ++levels_;
    for (int level = 0; level < levels_; ++level) {
        levelWidth_[level] = std::max(1, width0 >> level);
        levelHeight_[level] = std::max(1, height0 >> level);
        gridWidth_[level] = groups(levelWidth_[level], 8);
        gridHeight_[level] = groups(levelHeight_[level], 8);
    }
    const int cells = gridWidth_[0] * gridHeight_[0];
    if (cells >= (1 << 20) - 1) return false;  // block ids use 20 bits of the splat key
    for (Frame& frame : frames_) {
        for (int level = 0; level < levels_; ++level) {
            frame.luma[level] = makeTexture(GL_R8, levelWidth_[level], levelHeight_[level], GL_LINEAR);
            frame.lumaFbo[level] = makeFramebuffer(frame.luma[level]);
            if (!frame.lumaFbo[level]) return false;
        }
        frame.plain = frame.pyramid = frame.onCpu = false;
        if (!pack_) continue;
        glGenBuffers(1, &frame.bytes);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, frame.bytes);
        glBufferData(GL_SHADER_STORAGE_BUFFER, packedRow() * levelHeight_[0], nullptr, GL_DYNAMIC_READ);
    }
    if (motion_) motion_->resize(width_, height_);
    for (int level = 0; level < levels_; ++level) {
        flowF_[level] = makeTexture(GL_RGBA16F, gridWidth_[level], gridHeight_[level], GL_NEAREST);
        flowB_[level] = makeTexture(GL_RGBA16F, gridWidth_[level], gridHeight_[level], GL_NEAREST);
    }
    smoothF_ = makeTexture(GL_RGBA16F, gridWidth_[0], gridHeight_[0], GL_NEAREST);
    smoothB_ = makeTexture(GL_RGBA16F, gridWidth_[0], gridHeight_[0], GL_NEAREST);
    fieldF_ = makeTexture(GL_RGBA16F, gridWidth_[0], gridHeight_[0], GL_NEAREST);
    fieldB_ = makeTexture(GL_RGBA16F, gridWidth_[0], gridHeight_[0], GL_NEAREST);
    statsTexture_ = makeTexture(GL_RGBA32F, 1, 1, GL_NEAREST);
    lastStats_ = makeTexture(GL_RGBA32F, 1, 1, GL_NEAREST);
    fadeTexture_ = makeTexture(GL_RGBA32F, 1, 1, GL_NEAREST);
    // Camera model: 7x1 RGBA32F. Explicitly zeroed so valid = 0 for the first
    // pair (the flow pass of that pair has no previous model to predict from).
    cameraTexture_ = makeTexture(GL_RGBA32F, 7, 1, GL_NEAREST);
    const float zeros[28] = {};
    glBindTexture(GL_TEXTURE_2D, cameraTexture_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 7, 1, GL_RGBA, GL_FLOAT, zeros);
    glBindTexture(GL_TEXTURE_2D, statsTexture_);  // no pair before the first
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, zeros);
    staticMask_ = makeTexture(GL_RGBA16F, gridWidth_[0], gridHeight_[0], GL_NEAREST);
    tiles_ = makeTexture(GL_RGBA16F, gridWidth_[0], gridHeight_[0], GL_NEAREST);
    blockWidth_ = groups(width_, int(kBlock));
    blockHeight_ = groups(height_, int(kBlock));
    blocks_ = makeTexture(GL_RGBA16F, blockWidth_, blockHeight_, GL_NEAREST);
    picks_ = makeTexture(GL_RGBA16F, groups(width_, 2), groups(height_, 2), GL_NEAREST);
    glGenBuffers(2, keys_);
    for (GLuint buffer : keys_) {
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
        glBufferData(GL_SHADER_STORAGE_BUFFER, GLsizeiptr(cells) * 4, nullptr, GL_DYNAMIC_COPY);
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    return glGetError() == GL_NO_ERROR;
}

void Gpu::freeAnalysis() {
    if (motion_) motion_->wait();
    unmap();
    search_ = Search::None;
    for (Frame& frame : frames_) {
        for (int level = 0; level < kMaxLevels; ++level) {
            deleteFramebuffer(frame.lumaFbo[level]);
            deleteTexture(frame.luma[level]);
        }
        if (frame.bytes) glDeleteBuffers(1, &frame.bytes);
        frame.bytes = 0;
        frame.plain = frame.pyramid = frame.onCpu = false;
    }
    for (int level = 0; level < kMaxLevels; ++level) {
        deleteTexture(flowF_[level]);
        deleteTexture(flowB_[level]);
    }
    for (GLuint* texture : {&smoothF_, &smoothB_, &fieldF_, &fieldB_, &statsTexture_, &lastStats_, &staticMask_, &tiles_,
                            &blocks_, &picks_, &cameraTexture_, &fadeTexture_})
        deleteTexture(*texture);
    for (int i = 0; i < 2; ++i) {
        deleteFramebuffer(hwLumaFbo_[i]);
        deleteFramebuffer(hwVectorFbo_[i]);
        deleteTexture(hwLuma_[i]);
        deleteTexture(hwVectors_[i]);
    }
    hwLumaWidth_ = hwLumaHeight_ = 0;
    blockWidth_ = blockHeight_ = 0;
    if (keys_[0] || keys_[1]) glDeleteBuffers(2, keys_);
    keys_[0] = keys_[1] = 0;
    levels_ = 0;
    sizeInterpolates_ = false;
}

void Gpu::freeCompose() {
    deleteFramebuffer(composeFbo_);
    deleteTexture(composeTexture_);
    composeWidth_ = composeHeight_ = 0;
}

void Gpu::freeSized() {
    freeAnalysis();
    freeCompose();
    for (Frame& frame : frames_) {
        deleteFramebuffer(frame.colorFbo);
        deleteTexture(frame.color);
        for (GLuint* texture : {&frame.sceneColor, &frame.sceneDepth, &frame.sceneCheck}) deleteTexture(*texture);
        frame.scene = false;
    }
    deleteTexture(hud_);
    previous_ = current_ = next_ = -1;
    width_ = height_ = 0;
}

void Gpu::bindWindow(int width, int height) {
    if (weight_ >= 1.f) {
        bindTarget(shownFbo_, width, height);
        return;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, shownFbo_);
    glViewport(0, 0, width, height);
    glEnable(GL_BLEND);
    glBlendColor(0.f, 0.f, 0.f, weight_);
    glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
}

void Gpu::freeUpscale() {
    deleteFramebuffer(shownFbo_);
    deleteTexture(shownTexture_);
    deleteProgram(upscale_);
    shownWidth_ = shownHeight_ = upscaleMode_ = 0;
}

bool Gpu::setUpscale(int mode, int width, int height) {
    if (mode == upscaleMode_ && (mode == 0 || (width == shownWidth_ && height == shownHeight_))) return true;
    freeUpscale();
    if (mode == 0) return true;
    drainErrors();
    const std::string variant = mode == 3 ? "#define UPSCALE_NEAREST\n"
                              : mode == 2 ? "#define UPSCALE_SGSR\n#define SGSR_EDGE_DIRECTION\n"
                                          : "#define UPSCALE_SGSR\n";
    // Gathers need GLES 3.1, and both shaders the same version.
    for (const char* header : {virtual_blur::upscaleGatherFragmentHeader, virtual_blur::upscaleFragmentHeader}) {
        const bool gather = header == virtual_blur::upscaleGatherFragmentHeader;
        if (gather && mode == 3) continue;
        const std::string vertex = std::string(gather ? "#version 310 es\n" : "#version 300 es\n") + shaders::kVertexUv;
        upscale_ = graphics(vertex.c_str(), (header + variant + virtual_blur::upscaleFragmentBody).c_str(), "upscale");
        if (upscale_) break;
        drainErrors();
    }
    shownTexture_ = makeTexture(GL_RGBA8, width, height, GL_LINEAR);
    shownFbo_ = makeFramebuffer(shownTexture_);
    if (!upscale_ || !shownFbo_ || glGetError() != GL_NO_ERROR) {
        freeUpscale();
        return false;
    }
    samplers(upscale_, {"currentFrame"});
    upscaleMode_ = mode;
    shownWidth_ = width;
    shownHeight_ = height;
    return true;
}

void Gpu::upscale(int outputWidth, int outputHeight) {
    if (!shownFbo_) return;
    bindTarget(0, outputWidth, outputHeight);
    glUseProgram(upscale_);
    bindTexture(0, shownTexture_);
    glUniform4f(at(upscale_, "upscaleViewport"), 1.f / float(shownWidth_), 1.f / float(shownHeight_),
                float(shownWidth_), float(shownHeight_));
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void Gpu::drawTriangle() {
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    if (weight_ < 1.f) glDisable(GL_BLEND);
}

void Gpu::barrier() {
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT |
                    GL_SHADER_STORAGE_BARRIER_BIT);
}

void Gpu::bindCamera(GLuint program) {
    bindTexture(7, cameraTexture_);
    const GLint location = at(program, "uCamera");
    if (location >= 0) glUniform1i(location, 7);
    const GLint size = at(program, "uCameraSize");
    if (size >= 0) glUniform2f(size, float(width_), float(height_));
}

void Gpu::setColor(GLuint program, bool correct) {
    const Pacing settings = pacing();
    if (correct) glUniform4fv(at(program, "uColor"), 1, settings.color);
    else glUniform4f(at(program, "uColor"), 1.f, 1.f, 1.f, 1.f);
}

bool Gpu::prepare(GLuint externalTexture, int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (width != width_ || height != height_ || !frames_[0].colorFbo) {
        if (!allocate(width, height)) return false;
    }
    int slot = 0;
    while (slot == previous_ || slot == current_) ++slot;
    Frame& frame = frames_[slot];
    bindTarget(frame.colorFbo, width, height);
    glUseProgram(ingest_);
    glUniform2f(at(ingest_, "uInvSize"), 1.f / float(width), 1.f / float(height));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, externalTexture);
    drawTriangle();
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, 0);
    next_ = slot;
    frame.plain = frame.pyramid = frame.onCpu = frame.scene = false;
    frame.serial = ++serial_;
    return true;
}

void Gpu::advance() {
    if (next_ < 0) return;
    previous_ = current_;
    current_ = next_;
    next_ = -1;
}

bool Gpu::ingest(GLuint externalTexture, int width, int height) {
    if (!prepare(externalTexture, width, height)) return false;
    advance();
    return true;
}

void Gpu::prepareScene() {
    if (scene_.tried || !interpolation_) return;
    scene_.tried = true;
    const std::string buffer = shaders::kSceneBuffer;
    const char* define = "#define SCENE 1\n";
    const std::string motion = std::string(shaders::kCameraFunctions) + shaders::kSceneMotion;
    scene_.check = computeProgram("", buffer.c_str(), shaders::kSceneCheck, "scene-check");
    scene_.color = computeProgram("", buffer.c_str(), shaders::kSceneColor, "scene-color");
    scene_.depth = computeProgram("", buffer.c_str(), shaders::kSceneDepth, "scene-depth");
    scene_.hud = computeProgram("", "", shaders::kSceneHud, "scene-hud");
    scene_.luma = graphics(shaders::kVertex, (std::string("#version 300 es\n") + define + shaders::kLuma).c_str(), "scene-luma");
    scene_.decide = computeProgram(define, motion.c_str(), shaders::kDecide, "scene-decide");
    scene_.pick = computeProgram((std::string(define) + shaders::kPickFlags).c_str(), motion.c_str(), shaders::kPick, "scene-pick");
    const std::string vertex =
        std::string("#version 300 es\nprecision highp float;\nprecision highp int;\n") + shaders::kComposeVertex;
    const std::string fragment =
        windowFragment(std::string("#define CAMERA_VARYINGS 1\n") + define + shaders::kCameraFunctions + shaders::kCompose);
    scene_.compose = graphics(vertex.c_str(), fragment.c_str(), "scene-compose");
    scene_.ok = scene_.check && scene_.color && scene_.depth && scene_.hud && scene_.luma && scene_.decide && scene_.pick && scene_.compose;
    if (!scene_.ok) {
        releaseScenePrograms();
        scene_.tried = true;
        FGV2_LOG(ANDROID_LOG_WARN, "The game's scene cannot be used on this GPU");
        return;
    }
    samplers(scene_.check, {"uShown", "uLast"});
    samplers(scene_.hud, {"uPrev", "uCur", "uPrevScene", "uCurScene"});
    samplers(scene_.luma, {"uSource", "uFade", "uSceneColor", "uScene"});
    samplers(scene_.decide, {"uPrevLuma", "uCurLuma", "uFieldF", "uFieldB", "uFlowF", "uFlowB", "uTiles", "uCamera", "uPrevDepth", "uCurDepth", "uScene"});
    samplers(scene_.pick, {"uPrevLuma", "uCurLuma", "uTiles", "uBlocks", "", "", "", "uCamera", "uPrevDepth", "uCurDepth", "uScene"});
    samplers(scene_.compose, {"uPrev", "uCur", "uPicks", "uStats", "uPrevScene", "uCurScene", "uHud", "uCamera", "uScene"});
}

void Gpu::releaseScenePrograms() {
    for (GLuint* program : {&scene_.check, &scene_.color, &scene_.depth, &scene_.hud, &scene_.luma, &scene_.decide, &scene_.pick, &scene_.compose})
        deleteProgram(*program);
    scene_ = {};
}

bool Gpu::ingestScene(const SceneFrame& scene) {
    prepareScene();
    if (!scene_.ok || !sizeInterpolates_ || newest() < 0 || !scene.buffer || scene.width != width_ || scene.height != height_) return false;
    Frame& frame = frames_[newest()];
    if (!frame.sceneColor) {
        drainErrors();
        frame.sceneColor = makeTexture(GL_RGBA8, width_, height_, GL_LINEAR);
        frame.sceneDepth = makeTexture(GL_R32F, std::max(1, width_ / 2), std::max(1, height_ / 2), GL_NEAREST);
        frame.sceneCheck = makeTexture(GL_RGBA32F, 1, 1, GL_NEAREST);
        if (!hud_) hud_ = makeTexture(GL_RGBA8, width_, height_, GL_NEAREST);
        if (glGetError() != GL_NO_ERROR) {
            for (GLuint* texture : {&frame.sceneColor, &frame.sceneDepth, &frame.sceneCheck}) deleteTexture(*texture);
            return false;
        }
    }
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, scene.buffer);
    auto run = [&](GLuint program, GLuint target, GLenum format, int groupsX, int groupsY) {
        glUseProgram(program);
        glUniform2i(at(program, "uSize"), width_, height_);
        glUniform1i(at(program, "uDepthWord"), scene.depthWord);
        glUniform1i(at(program, "uColorWord"), scene.colorWord);
        glUniform1i(at(program, "uDepth"), scene.depth);
        glUniform1i(at(program, "uColor"), scene.color);
        glUniform1i(at(program, "uReversed"), scene.reversed ? 1 : 0);
        glUniform1i(at(program, "uDepthKnown"), scene.depthKnown ? 1 : 0);
        glBindImageTexture(0, target, 0, GL_FALSE, 0, GL_WRITE_ONLY, format);
        glDispatchCompute(GLuint(groupsX), GLuint(groupsY), 1);
    };
    bindTexture(0, frame.color);
    const bool before = beforeNewest() >= 0 && frames_[beforeNewest()].scene;
    bindTexture(1, before ? frames_[beforeNewest()].sceneCheck : 0);
    run(scene_.check, frame.sceneCheck, GL_RGBA32F, 1, 1);
    run(scene_.color, frame.sceneColor, GL_RGBA8, groups(width_, 8), groups(height_, 8));
    run(scene_.depth, frame.sceneDepth, GL_R32F, groups(width_ / 2, 8), groups(height_ / 2, 8));
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
    barrier();
    frame.scene = true;
    return true;
}

void Gpu::findHud() {
    glUseProgram(scene_.hud);
    bindTexture(0, frames_[previous_].color);
    bindTexture(1, frames_[current_].color);
    bindTexture(2, frames_[previous_].sceneColor);
    bindTexture(3, frames_[current_].sceneColor);
    glUniform2i(at(scene_.hud, "uSize"), width_, height_);
    glBindImageTexture(0, hud_, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
    glDispatchCompute(GLuint(groups(width_, 8)), GLuint(groups(height_, 8)), 1);
    barrier();
}

void Gpu::bindDepth() {
    bindTexture(8, frames_[previous_].sceneDepth);
    bindTexture(9, frames_[current_].sceneDepth);
    bindTexture(10, frames_[current_].sceneCheck);
}

void Gpu::drawLuma(Frame& frame, const Frame* scene, bool faded) {
    const GLuint luma = scene ? scene_.luma : luma_;
    glUseProgram(luma);
    bindTexture(0, frame.color);
    bindTexture(1, faded ? fadeTexture_ : 0);
    if (scene) {
        bindTexture(2, frame.sceneColor);
        bindTexture(3, scene->sceneCheck);
    }
    glUniform1i(at(luma, "uFaded"), faded ? 1 : 0);
    bindTarget(frame.lumaFbo[0], levelWidth_[0], levelHeight_[0]);
    glUniform2f(at(luma, "uScale"), 2.f / float(width_), 2.f / float(height_));
    drawTriangle();
    // Only its own luma serves the next pair again. The scene's picture serves
    // only pairs whose other frame has one too.
    frame.plain = !faded && !scene;
    frame.pyramid = false;
}

void Gpu::buildPyramid(Frame& frame, bool faded) {
    if (faded || scenePair() || !frame.plain) drawLuma(frame, scenePair() ? &frames_[current_] : nullptr, faded);
    glUseProgram(downsample_);
    for (int level = 1; level < levels_; ++level) {
        bindTexture(0, frame.luma[level - 1]);
        bindTarget(frame.lumaFbo[level], levelWidth_[level], levelHeight_[level]);
        glUniform2f(at(downsample_, "uScale"), 2.f / float(levelWidth_[level - 1]),
                    2.f / float(levelHeight_[level - 1]));
        drawTriangle();
    }
    frame.pyramid = frame.plain;
}

// During a fade the previous frame's luma gets the current frame's brightness,
// so every later pass compares like with like; the colours stay as they are and
// the final blend carries the fade. The previous frame is in no later pair.
void Gpu::matchFade() {
    const int level = std::min(3, levels_ - 1);
    glUseProgram(fade_);
    bindTexture(0, frames_[previous_].luma[level]);
    bindTexture(1, frames_[current_].luma[level]);
    glBindImageTexture(0, fadeTexture_, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);
    glUniform2i(at(fade_, "uSize"), levelWidth_[level], levelHeight_[level]);
    glUniform1f(at(fade_, "uMinDistance"), kFadeMinDistance);
    glDispatchCompute(1, 1, 1);
    barrier();
    buildPyramid(frames_[previous_], true);
}

void Gpu::estimate(int level, bool forward) {
    const Frame& source = frames_[forward ? previous_ : current_];
    const Frame& target = frames_[forward ? current_ : previous_];
    const bool top = level == levels_ - 1;
    const GLuint program = top ? flowTop_ : flowRefine_;
    GLuint* flow = forward ? flowF_ : flowB_;
    glUseProgram(program);
    bindTexture(0, source.luma[level]);
    bindTexture(1, target.luma[level]);
    bindTexture(2, top ? 0 : flow[level + 1]);
    bindCamera(program);
    glBindImageTexture(0, flow[level], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    glUniform2i(at(program, "uSize"), levelWidth_[level], levelHeight_[level]);
    glUniform2i(at(program, "uCoarseGrid"), top ? 1 : gridWidth_[level + 1], top ? 1 : gridHeight_[level + 1]);
    glUniform1i(at(program, "uSubpixel"), level == 0 ? 1 : 0);
    glUniform1f(at(program, "uLambda"), kLambda);
    glUniform1f(at(program, "uLevelScale"), 2.f * float(1 << level));
    glUniform1i(at(program, "uForward"), forward ? 1 : 0);
    glDispatchCompute(GLuint(gridWidth_[level]), GLuint(gridHeight_[level]), 1);
}

bool Gpu::ensureHwFlowTargets() {
    const int width = (levelWidth_[0] + 7) / 8 * 8, height = (levelHeight_[0] + 7) / 8 * 8;
    if (hwLuma_[0] && width == hwLumaWidth_ && height == hwLumaHeight_) return true;
    for (int i = 0; i < 2; ++i) {
        deleteFramebuffer(hwLumaFbo_[i]);
        deleteFramebuffer(hwVectorFbo_[i]);
        deleteTexture(hwLuma_[i]);
        deleteTexture(hwVectors_[i]);
    }
    hwLumaWidth_ = width;
    hwLumaHeight_ = height;
    for (int i = 0; i < 2; ++i) {
        hwLuma_[i] = makeTexture(GL_R8, width, height, GL_NEAREST);
        hwLumaFbo_[i] = makeFramebuffer(hwLuma_[i]);
        hwVectors_[i] = makeTexture(GL_RGBA16F, width / 8, height / 8, GL_NEAREST);
        hwVectorFbo_[i] = makeFramebuffer(hwVectors_[i]);  // only for the first-use readback; may be 0
        if (!hwLumaFbo_[i]) return false;
        glBindFramebuffer(GL_FRAMEBUFFER, hwLumaFbo_[i]);
        glClearColor(0.f, 0.f, 0.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return true;
}

// Level-0 flow from GL_QCOM_motion_estimation (setHardwareMotion). The
// extension needs R8 inputs whose size divides into its blocks, so the
// half-resolution luma is copied into textures padded to a multiple of 8;
// the vector grid is then the level-0 grid. False when the path is off or
// failed, and the caller runs our own search.
bool Gpu::estimateHardware() {
    if (!pacing().hardwareMotion || !hwEstimate_ || !flowHardware_ || hwFlowFailed_) return false;
    if (hwMotionBlockX_ != 8 || hwMotionBlockY_ != 8 || !ensureHwFlowTargets()) {
        hwFlowFailed_ = true;
        FGV2_LOG(ANDROID_LOG_WARN, "Hardware motion vectors unavailable (block %dx%d); using our own search",
                 hwMotionBlockX_, hwMotionBlockY_);
        return false;
    }
    const GLuint sources[2] = {frames_[previous_].lumaFbo[0], frames_[current_].lumaFbo[0]};
    for (int i = 0; i < 2; ++i) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, sources[i]);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, hwLumaFbo_[i]);
        glBlitFramebuffer(0, 0, levelWidth_[0], levelHeight_[0], 0, 0, levelWidth_[0], levelHeight_[0],
                          GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    drainErrors();
    hwEstimate_(hwLuma_[0], hwLuma_[1], hwVectors_[0]);  // forward: previous -> current
    hwEstimate_(hwLuma_[1], hwLuma_[0], hwVectors_[1]);  // backward
    const GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
        hwFlowFailed_ = true;
        FGV2_LOG(ANDROID_LOG_WARN, "GL_QCOM_motion_estimation failed (0x%x); using our own search", error);
        return false;
    }
    if (!hwFlowLogged_) {
        hwFlowLogged_ = true;
        // One readback of the centre vectors, so the log shows whether the
        // hardware returns motion at all (it waits for the GPU once).
        float f[4] = {}, b[4] = {};
        for (int i = 0; i < 2 && hwVectorFbo_[i]; ++i) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, hwVectorFbo_[i]);
            glReadPixels(hwLumaWidth_ / 16, hwLumaHeight_ / 16, 1, 1, GL_RGBA, GL_FLOAT, i == 0 ? f : b);
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        const GLenum readError = glGetError();
        FGV2_LOG(ANDROID_LOG_INFO,
                 "Motion search from GL_QCOM_motion_estimation: luma %dx%d padded %dx%d, centre vector forward "
                 "(%.2f, %.2f) backward (%.2f, %.2f)%s",
                 levelWidth_[0], levelHeight_[0], hwLumaWidth_, hwLumaHeight_, f[0], f[1], b[0], b[1],
                 readError != GL_NO_ERROR || !hwVectorFbo_[0] ? " (readback unavailable)" : "");
    }
    for (int direction = 0; direction < 2; ++direction) {
        const bool forward = direction == 0;
        const Frame& source = frames_[forward ? previous_ : current_];
        const Frame& target = frames_[forward ? current_ : previous_];
        glUseProgram(flowHardware_);
        bindTexture(0, source.luma[0]);
        bindTexture(1, target.luma[0]);
        bindTexture(2, hwVectors_[direction]);
        bindCamera(flowHardware_);
        glBindImageTexture(0, forward ? flowF_[0] : flowB_[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
        glUniform2i(at(flowHardware_, "uSize"), levelWidth_[0], levelHeight_[0]);
        glUniform2i(at(flowHardware_, "uCoarseGrid"), hwLumaWidth_ / 8, hwLumaHeight_ / 8);
        glUniform1i(at(flowHardware_, "uSubpixel"), 1);
        glUniform1f(at(flowHardware_, "uLambda"), kLambda);
        glUniform1f(at(flowHardware_, "uLevelScale"), 2.f);
        glUniform1i(at(flowHardware_, "uForward"), forward ? 1 : 0);
        glDispatchCompute(GLuint(gridWidth_[0]), GLuint(gridHeight_[0]), 1);
    }
    barrier();
    return true;
}

// The passes the CPU stands in for follow the switches; it does not.
bool Gpu::canSearch() const {
    const Switches use = switches();
    return cpuSearch_ && pack_ && interpolation_ && sizeInterpolates_ && use.cpuSearch != 0 && use.cameraModel != 0 && use.confidentMedian != 0 &&
           use.fades != 0 && !(pacing().hardwareMotion && flowHardware_ && !hwFlowFailed_);
}

bool Gpu::canPack() const {
    // With scenes a frame's luma depends on the pair it is in, and the pair on
    // show still needs its own.
    if (next_ >= 0 && (scenePair() || (frames_[current_].scene && frames_[next_].scene))) return false;
    return search_ == Search::None && beforeNewest() >= 0 && canSearch() && !(motion_ && motion_->busy());
}

bool Gpu::wantsPack() const { return canPack() && searchAfter_ != frames_[newest()].serial; }

bool Gpu::searched() const {
    return search_ == Search::Started && hasPair() && searchAfter_ == frames_[current_].serial && !motion_->busy();
}

void Gpu::dropSearch() {
    if (next_ >= 0 && searchAfter_ == frames_[next_].serial) return;
    search_ = Search::None;
}

GLsizeiptr Gpu::packedRow() const { return GLsizeiptr(groups(levelWidth_[0], 4)) * 4; }

void Gpu::unmap() {
    for (Frame& frame : frames_) {
        if (!frame.mapped) continue;
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, frame.bytes);
        glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        frame.mapped = false;
    }
}

void Gpu::pack() {
    if (!canPack()) return;
    unmap();
    Frame &before = frames_[beforeNewest()], &after = frames_[newest()];
    const bool scene = before.scene && after.scene;
    if (scene) before.onCpu = after.onCpu = false;
    for (Frame* frame : {&before, &after}) {
        if (frame->onCpu) continue;
        if (scene || !frame->plain) drawLuma(*frame, scene ? &after : nullptr, false);
        glUseProgram(pack_);
        bindTexture(0, frame->luma[0]);
        glUniform2i(at(pack_, "uSize"), levelWidth_[0], levelHeight_[0]);
        glUniform1i(at(pack_, "uRow"), int(packedRow() / 4));
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, frame->bytes);
        glDispatchCompute(GLuint(groups(levelWidth_[0], 32)), GLuint(groups(levelHeight_[0], 16)), 1);
    }
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
    search_ = Search::Packed;
    searchBefore_ = before.serial;
    searchAfter_ = after.serial;
}

void Gpu::startSearch() {
    if (search_ != Search::Packed) return;
    MotionThread::Job job;
    job.stride = int(packedRow());
    bool ok = true;
    for (int i = 0; i < CpuMotion::kFrames; ++i) {
        Frame& frame = frames_[i];
        const bool before = frame.serial == searchBefore_;
        if (!before && frame.serial != searchAfter_) continue;
        (before ? job.before : job.after) = i;
        if (frame.onCpu) continue;
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, frame.bytes);
        const void* data = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, packedRow() * levelHeight_[0], GL_MAP_READ_BIT);
        ok = ok && data;
        frame.mapped = data != nullptr;
        job.luma[before ? 0 : 1] = static_cast<const uint8_t*>(data);
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    if (!ok) {
        FGV2_LOG(ANDROID_LOG_WARN, "The CPU cannot read the frames (0x%x); the GPU searches", glGetError());
        unmap();
        search_ = Search::None;
        deleteProgram(pack_);
        return;
    }
    if (!motion_) {
        motion_ = std::make_unique<MotionThread>(onSearched_);
        motion_->resize(width_, height_);
    }
    job.follows = motionEnd_ == searchBefore_;
    motionEnd_ = searchAfter_;
    for (int i : {job.before, job.after}) frames_[i].onCpu = frames_[i].plain;
    search_ = Search::Started;
    motion_->start(job);
}

// The CPU's result, put where the passes after the search read it.
bool Gpu::takeSearch(bool count) {
    if (search_ == Search::None ? next_ >= 0 : searchAfter_ != frames_[current_].serial) return false;
    if (search_ == Search::None) pack();
    startSearch();
    if (search_ != Search::Started) return false;
    motion_->wait();
    unmap();
    search_ = Search::None;
    const CpuMotion::Result& found = motion_->result();
    if (count) standing_ = found.standing;
    const auto put = [&](GLuint texture, int width, int height, GLenum type, const void* texels) {
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, type, texels);
    };
    glActiveTexture(GL_TEXTURE0);
    put(flowF_[0], gridWidth_[0], gridHeight_[0], GL_HALF_FLOAT, found.forward.data());
    put(flowB_[0], gridWidth_[0], gridHeight_[0], GL_HALF_FLOAT, found.backward.data());
    put(staticMask_, gridWidth_[0], gridHeight_[0], GL_HALF_FLOAT, found.still.data());
    put(cameraTexture_, 7, 1, GL_FLOAT, found.camera);
    put(statsTexture_, 1, 1, GL_FLOAT, found.stats);
    if (found.faded) {
        const float fade[4] = {found.gain, found.offset, 1.f, 0.f};
        put(fadeTexture_, 1, 1, GL_FLOAT, fade);
        drawLuma(frames_[previous_], scenePair() ? &frames_[current_] : nullptr, true);
    }
    if (scenePair()) findHud();
    return true;
}

void Gpu::analyze(bool count) {
    if (!hasPair()) return;
    refreshSwitches();
    if (takeSearch(count)) return;
    // A kept pyramid is of the shown frame, HUD and all.
    if (!frames_[previous_].pyramid || scenePair()) buildPyramid(frames_[previous_]);
    if (!frames_[current_].pyramid || scenePair()) buildPyramid(frames_[current_]);
    if (switches().fades != 0) matchFade();
    if (scenePair()) findHud();
    if (!estimateHardware()) {
        for (int level = levels_ - 1; level >= 0; --level) {
            estimate(level, true);
            estimate(level, false);
            barrier();
        }
    }
    const GLuint gx = GLuint(groups(gridWidth_[0], 8)), gy = GLuint(groups(gridHeight_[0], 8));
    glUseProgram(median_);
    glUniform2i(at(median_, "uGrid"), gridWidth_[0], gridHeight_[0]);
    glUniform2i(at(median_, "uSize"), levelWidth_[0], levelHeight_[0]);
    glUniform1i(at(median_, "uConfident"), switches().confidentMedian);
    glUniform1f(at(median_, "uKeepCost"), kKeepCost);
    glUniform1f(at(median_, "uKeepRatio"), kKeepRatio);
    glUniform1f(at(median_, "uKeepMargin"), kKeepMargin);
    bindTexture(0, flowF_[0]);
    bindTexture(1, frames_[previous_].luma[0]);
    bindTexture(2, frames_[current_].luma[0]);
    glBindImageTexture(0, smoothF_, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    glDispatchCompute(gx, gy, 1);
    bindTexture(0, flowB_[0]);
    bindTexture(1, frames_[current_].luma[0]);
    bindTexture(2, frames_[previous_].luma[0]);
    glBindImageTexture(0, smoothB_, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    glDispatchCompute(gx, gy, 1);
    barrier();
    // Camera model of this pair from the median-filtered flow. Written in
    // place: the flow pass of this pair has already read the previous model,
    // and the next pair's flow pass will read this one.
    if (switches().cameraModel != 0) {
        glUseProgram(camera_);
        glUniform2i(at(camera_, "uGrid"), gridWidth_[0], gridHeight_[0]);
        glUniform2f(at(camera_, "uSize"), float(width_), float(height_));
        glUniform1f(at(camera_, "uMaxCost"), kCameraMaxCost);
        glUniform1i(at(camera_, "uMinInliers"), kCameraMinInliers);
        bindTexture(0, smoothF_);
        bindTexture(1, smoothB_);
        glBindImageTexture(0, cameraTexture_, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);
        glDispatchCompute(1, 1, 1);
        barrier();
    } else {
        const float zeros[28] = {};
        glBindTexture(GL_TEXTURE_2D, cameraTexture_);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 7, 1, GL_RGBA, GL_FLOAT, zeros);
    }
    std::swap(statsTexture_, lastStats_);
    glUseProgram(stats_);
    glUniform2i(at(stats_, "uGrid"), gridWidth_[0], gridHeight_[0]);
    glUniform1f(at(stats_, "uThreshold"), kSceneCutCost);
    glUniform1f(at(stats_, "uFraction"), kSceneCutFraction);
    glUniform1f(at(stats_, "uLostFraction"), kLostFraction);
    glUniform1f(at(stats_, "uConfirmed"), kConfirmed);
    bindTexture(0, smoothF_);
    bindTexture(1, smoothB_);
    bindTexture(2, lastStats_);
    glBindImageTexture(0, statsTexture_, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);
    glDispatchCompute(1, 1, 1);
    barrier();
    // The median-filtered flow is final except in occluded blocks; the result
    // goes back into the L0 flow textures, which are free at this point.
    glUseProgram(occlusion_);
    bindCamera(occlusion_);
    glUniform2i(at(occlusion_, "uGrid"), gridWidth_[0], gridHeight_[0]);
    glUniform1f(at(occlusion_, "uFilledCost"), kFilledCost);
    bindTexture(0, smoothF_);
    bindTexture(1, smoothB_);
    bindTexture(2, statsTexture_);
    glBindImageTexture(0, flowF_[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    glBindImageTexture(1, flowB_[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    glDispatchCompute(gx, gy, 2);
    // Once per real frame: tiles that did not change (one 8x8 group per tile).
    glUseProgram(staticTiles_);
    bindTexture(0, frames_[previous_].luma[0]);
    bindTexture(1, frames_[current_].luma[0]);
    bindTexture(2, smoothF_);
    bindTexture(3, smoothB_);
    glUniform1i(at(staticTiles_, "uFades"), switches().fades);
    glBindImageTexture(0, staticMask_, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    glUniform2i(at(staticTiles_, "uSize"), levelWidth_[0], levelHeight_[0]);
    DetailCount& counted = counts_[nextCount_];
    count = count && !counted.done;  // the GPU is that far behind: not this pair
    glUniform1i(at(staticTiles_, "uCount"), count);
    if (count) {
        const GLuint zeros[2] = {};
        if (!counted.buffer) glGenBuffers(1, &counted.buffer);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, counted.buffer);
        glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(zeros), zeros, GL_DYNAMIC_READ);
    }
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, count ? counted.buffer : keys_[0]);
    glDispatchCompute(GLuint(gridWidth_[0]), GLuint(gridHeight_[0]), 1);
    barrier();
    if (!count) return;
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    counted.done = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    nextCount_ = (nextCount_ + 1) % int(std::size(counts_));
}

float Gpu::takeStill() {
    if (standing_ >= 0.f) return std::exchange(standing_, -1.f);
    const int size = int(std::size(counts_));
    for (int i = 0; i < size; ++i) {
        DetailCount& counted = counts_[(nextCount_ + i) % size];  // the oldest first
        if (!counted.done) continue;
        const GLenum state = glClientWaitSync(counted.done, 0, 0);
        if (state == GL_TIMEOUT_EXPIRED) return -1.f;
        glDeleteSync(counted.done);
        counted.done = nullptr;
        if (state == GL_WAIT_FAILED) continue;
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, counted.buffer);
        const void* data = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 2 * sizeof(GLuint), GL_MAP_READ_BIT);
        GLuint tiles[2] = {};
        if (data) {
            std::memcpy(tiles, data, sizeof(tiles));
            glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
        }
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        if (data) return tiles[0] ? float(tiles[1]) / float(tiles[0]) : 1.f;
    }
    return -1.f;
}

void Gpu::freeCounts() {
    for (DetailCount& counted : counts_) {
        if (counted.done) glDeleteSync(counted.done);
        if (counted.buffer) glDeleteBuffers(1, &counted.buffer);
        counted = {};
    }
}

void Gpu::drawPhase(float t, int outputWidth, int outputHeight) {
    if (!hasPair()) {
        drawCurrent(outputWidth, outputHeight);
        return;
    }
    const int cells = gridWidth_[0] * gridHeight_[0];
    const GLuint gx = GLuint(groups(gridWidth_[0], 8)), gy = GLuint(groups(gridHeight_[0], 8));
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, keys_[0]);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, keys_[1]);

    glUseProgram(clear_);
    glUniform1i(at(clear_, "uCount"), cells);
    glDispatchCompute(GLuint(groups(cells, 64)), 1, 1);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    glUseProgram(splat_);
    bindTexture(0, flowF_[0]);
    bindTexture(1, flowB_[0]);
    glUniform2i(at(splat_, "uGrid"), gridWidth_[0], gridHeight_[0]);
    glUniform1f(at(splat_, "uT"), t);
    glUniform1f(at(splat_, "uCell"), kCell);
    glUniform1f(at(splat_, "uConfidenceScale"), kConfidenceScale);
    glDispatchCompute(gx, gy, 2);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    glUseProgram(resolve_);
    bindTexture(0, flowF_[0]);
    bindTexture(1, flowB_[0]);
    glBindImageTexture(0, fieldF_, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    glBindImageTexture(1, fieldB_, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    glUniform2i(at(resolve_, "uGrid"), gridWidth_[0], gridHeight_[0]);
    glDispatchCompute(gx, gy, 2);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);

    // Tile classes at phase t: only complex tiles get the full search.
    glUseProgram(classify_);
    bindTexture(0, fieldF_);
    bindTexture(1, fieldB_);
    bindTexture(2, staticMask_);
    glBindImageTexture(0, tiles_, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    glUniform2i(at(classify_, "uGrid"), gridWidth_[0], gridHeight_[0]);
    glUniform1f(at(classify_, "uTolerance"), kUniformTolerance);
    glDispatchCompute(gx, gy, 1);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);

    const Frame& previous = frames_[previous_];
    const Frame& current = frames_[current_];
    // The motion decision per 4x4-pixel block.
    const bool withScene = scenePair();
    const GLuint decide = withScene ? scene_.decide : decide_, pick = withScene ? scene_.pick : pick_,
                 compose = withScene ? scene_.compose : compose_;
    glUseProgram(decide);
    bindCamera(decide);
    if (withScene) bindDepth();
    const GLuint decideUnits[] = {previous.luma[0], current.luma[0], fieldF_, fieldB_, flowF_[0], flowB_[0], tiles_};
    for (int unit = 0; unit < 7; ++unit) bindTexture(unit, decideUnits[unit]);
    glBindImageTexture(0, blocks_, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    glUniform2f(at(decide, "uInvSource"), 1.f / float(width_), 1.f / float(height_));
    glUniform2i(at(decide, "uGrid"), gridWidth_[0], gridHeight_[0]);
    glUniform2i(at(decide, "uBlockGrid"), blockWidth_, blockHeight_);
    glUniform1f(at(decide, "uCell"), kCell);
    glUniform1f(at(decide, "uBlock"), kBlock);
    glUniform1f(at(decide, "uT"), t);
    glUniform1i(at(decide, "uCameraCandidate"), switches().cameraCandidate);
    glUniform1i(at(decide, "uOneSided"), switches().oneSided);
    glDispatchCompute(GLuint(groups(blockWidth_, 8)), GLuint(groups(blockHeight_, 8)), 1);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);

    // The vector per 2x2 pixels.
    const int pickWidth = groups(width_, 2), pickHeight = groups(height_, 2);
    glUseProgram(pick);
    bindCamera(pick);
    if (withScene) bindDepth();
    const GLuint pickUnits[] = {previous.luma[0], current.luma[0], tiles_, blocks_};
    for (int unit = 0; unit < 4; ++unit) bindTexture(unit, pickUnits[unit]);
    glBindImageTexture(0, picks_, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    glUniform2i(at(pick, "uSize"), pickWidth, pickHeight);
    glUniform2f(at(pick, "uInvSource"), 1.f / float(width_), 1.f / float(height_));
    glUniform2i(at(pick, "uGrid"), gridWidth_[0], gridHeight_[0]);
    glUniform2i(at(pick, "uBlockGrid"), blockWidth_, blockHeight_);
    glUniform1f(at(pick, "uCell"), kCell);
    glUniform1f(at(pick, "uBlock"), kBlock);
    glUniform1f(at(pick, "uT"), t);
    glUniform1i(at(pick, "uOneSided"), switches().oneSided);
    glDispatchCompute(GLuint(groups(pickWidth, 8)), GLuint(groups(pickHeight, 8)), 1);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);

    // Full resolution composes straight into the window.
    const int percent = pacing().scale;
    int composeWidth = std::max(1, (outputWidth * percent + 50) / 100);
    int composeHeight = std::max(1, (outputHeight * percent + 50) / 100);
    bool scaled = composeWidth != outputWidth || composeHeight != outputHeight;
    if (!scaled) freeCompose();
    else if (composeWidth != composeWidth_ || composeHeight != composeHeight_ || !composeFbo_) {
        freeCompose();
        drainErrors();
        composeTexture_ = makeTexture(GL_RGBA8, composeWidth, composeHeight, GL_LINEAR);
        composeFbo_ = makeFramebuffer(composeTexture_);
        if (composeFbo_ && glGetError() == GL_NO_ERROR) {
            composeWidth_ = composeWidth;
            composeHeight_ = composeHeight;
            FGV2_LOG(ANDROID_LOG_INFO, "In-between frames composed at %dx%d for a %dx%d window", composeWidth,
                     composeHeight, outputWidth, outputHeight);
        } else {
            freeCompose();
        }
    }
    if (scaled && !composeFbo_) {
        scaled = false;
        composeWidth = outputWidth;
        composeHeight = outputHeight;
    }
    if (scaled) bindTarget(composeFbo_, composeWidth, composeHeight);
    else bindWindow(outputWidth, outputHeight);
    glUseProgram(compose);
    bindCamera(compose);
    if (withScene) {
        bindTexture(4, previous.sceneColor);
        bindTexture(5, current.sceneColor);
        bindTexture(6, hud_);
        bindTexture(8, current.sceneCheck);
    }
    const GLuint units[] = {previous.color, current.color, picks_, statsTexture_};
    for (int unit = 0; unit < 4; ++unit) bindTexture(unit, units[unit]);
    glUniform2f(at(compose, "uSourceSize"), float(width_), float(height_));
    glUniform2f(at(compose, "uInvSource"), 1.f / float(width_), 1.f / float(height_));
    glUniform2f(at(compose, "uInvOutput"), 1.f / float(composeWidth), 1.f / float(composeHeight));
    glUniform2i(at(compose, "uPickGrid"), pickWidth, pickHeight);
    glUniform1f(at(compose, "uT"), t);
    glUniform1f(at(compose, "uCameraTrust"), kCameraTrust);
    glUniform1i(at(compose, "uOneSided"), switches().oneSided);
    setColor(compose);
    drawTriangle();
    if (!scaled) return;
    bindWindow(outputWidth, outputHeight);
    if (weight_ < 1.f) {  // a blit does not blend
        glUseProgram(blit_);
        bindTexture(0, composeTexture_);
        glUniform2f(at(blit_, "uInvOutput"), 1.f / float(outputWidth), 1.f / float(outputHeight));
        glUniform1i(at(blit_, "uUpright"), 1);
        setColor(blit_, false);  // compose has corrected it
        drawTriangle();
        glUniform1i(at(blit_, "uUpright"), 0);
        return;
    }
    // Both framebuffers have their origin bottom-left: a straight scaled copy.
    glBindFramebuffer(GL_READ_FRAMEBUFFER, composeFbo_);
    glBlitFramebuffer(0, 0, composeWidth, composeHeight, 0, 0, outputWidth, outputHeight, GL_COLOR_BUFFER_BIT,
                      GL_LINEAR);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
}

void Gpu::drawCurrent(int outputWidth, int outputHeight) {
    if (current_ < 0) return;
    bindWindow(outputWidth, outputHeight);
    glUseProgram(blit_);
    bindTexture(0, frames_[current_].color);
    glUniform2f(at(blit_, "uInvOutput"), 1.f / float(outputWidth), 1.f / float(outputHeight));
    setColor(blit_);
    drawTriangle();
}

void Gpu::drawMix(float t, int outputWidth, int outputHeight) {
    if (!hasPair()) {
        drawCurrent(outputWidth, outputHeight);
        return;
    }
    bindWindow(outputWidth, outputHeight);
    glUseProgram(mix_);
    bindTexture(0, frames_[previous_].color);
    bindTexture(1, frames_[current_].color);
    glUniform2f(at(mix_, "uInvOutput"), 1.f / float(outputWidth), 1.f / float(outputHeight));
    glUniform1f(at(mix_, "uT"), t);
    setColor(mix_);
    drawTriangle();
}

}  // namespace fgv2
