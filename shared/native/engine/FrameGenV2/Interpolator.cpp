// GPU side of Frame generation: frame ring, luma pyramid, hierarchical
// bidirectional block matching, per-phase motion field splatting and the
// final occlusion-aware interpolation. Runs only on the presenter thread.
#include "Internal.h"
#include "Shaders.h"
#include "Switches.h"
#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <string>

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
    blit_ = graphics(shaders::kVertex, shaders::kBlit, "blit");
    mix_ = graphics(shaders::kVertex, shaders::kMix, "mix");
    if (!ingest_ || !blit_ || !mix_) {
        release();
        return false;
    }
    samplers(ingest_, {"uSource"});
    samplers(blit_, {"uSource"});
    samplers(mix_, {"uPrevious", "uCurrent"});

    if (compute) {
        luma_ = graphics(shaders::kVertex, shaders::kLuma, "luma");
        downsample_ = graphics(shaders::kVertex, shaders::kDownsample, "downsample");
        // compose needs the camera snippet in front of it, so it cannot use the
        // raw kCompose source (which starts with its own precision statements).
        const std::string composeVertex =
            std::string("#version 300 es\nprecision highp float;\nprecision highp int;\n") + shaders::kComposeVertex;
        const std::string composeFragment =
            std::string("#version 300 es\n#define CAMERA_VARYINGS 1\n") + shaders::kCameraFunctions + shaders::kCompose;
        compose_ = graphics(composeVertex.c_str(), composeFragment.c_str(), "compose");
        staticTiles_ = computeProgram("", "", shaders::kStaticTiles, "static-tiles");
        classify_ = computeProgram("", "", shaders::kClassify, "classify");
        decide_ = computeProgram("", shaders::kCameraFunctions, shaders::kDecide, "decide");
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
        warp_ = graphics(shaders::kVertex, shaders::kView, "view");
        const std::string holdFragment = std::string("#version 300 es\n") + shaders::kCameraFunctions + shaders::kHold;
        hold_ = graphics(shaders::kVertex, holdFragment.c_str(), "hold");
        clear_ = computeProgram("", "", shaders::kClear, "clear");
        splat_ = computeProgram("", "", shaders::kSplat, "splat");
        resolve_ = computeProgram("", "", shaders::kResolve, "resolve");
        interpolation_ = luma_ && downsample_ && compose_ && staticTiles_ && classify_ && decide_ &&
                         flowTop_ && flowRefine_ && median_ && stats_ && occlusion_ && clear_ && splat_ &&
                         resolve_ && camera_ && fade_ && warp_ && hold_;
        if (interpolation_) {
            samplers(luma_, {"uSource", "uFade"});
            samplers(fade_, {"uPrevLuma", "uCurLuma"});
            samplers(downsample_, {"uSource"});
            samplers(compose_, {"uPrev", "uCur", "uPrevLuma", "uCurLuma", "uTiles", "uBlocks", "uStats"});
            samplers(staticTiles_, {"uPrevLuma", "uCurLuma", "uFlowF", "uFlowB"});
            samplers(classify_, {"uFieldF", "uFieldB", "uStatic"});
            samplers(decide_, {"uPrevLuma", "uCurLuma", "uFieldF", "uFieldB", "uFlowF", "uFlowB", "uTiles"});
            samplers(flowTop_, {"uSource", "uTarget", "uCoarse"});
            samplers(flowRefine_, {"uSource", "uTarget", "uCoarse"});
            samplers(median_, {"uFlow", "uSource", "uTarget"});
            samplers(stats_, {"uFlowF", "uFlowB"});
            samplers(occlusion_, {"uFlowF", "uFlowB", "uStats"});
            samplers(camera_, {"uFlowF", "uFlowB"});
            samplers(splat_, {"uFlowF", "uFlowB"});
            samplers(resolve_, {"uFlowF", "uFlowB"});
            samplers(warp_, {"uSource", "uNewest", "uHeld"});
            samplers(hold_, {"uPrevLuma", "uCurLuma", "uHeld"});
        } else {
            for (GLuint* program : {&luma_, &downsample_, &compose_, &staticTiles_, &classify_, &decide_,
                                    &flowTop_, &flowRefine_, &median_, &stats_, &occlusion_, &clear_, &splat_,
                                    &resolve_, &camera_, &fade_, &warp_, &hold_})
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
    for (GLuint* program : {&ingest_, &blit_, &mix_, &warp_, &luma_, &downsample_, &compose_, &staticTiles_, &classify_,
                            &decide_, &flowTop_, &flowRefine_, &median_, &stats_, &occlusion_, &clear_, &splat_,
                            &resolve_, &camera_, &fade_, &hold_, &flowHardware_})
        deleteProgram(*program);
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
        frame.pyramid = false;
    }
    for (int level = 0; level < levels_; ++level) {
        flowF_[level] = makeTexture(GL_RGBA16F, gridWidth_[level], gridHeight_[level], GL_NEAREST);
        flowB_[level] = makeTexture(GL_RGBA16F, gridWidth_[level], gridHeight_[level], GL_NEAREST);
    }
    smoothF_ = makeTexture(GL_RGBA16F, gridWidth_[0], gridHeight_[0], GL_NEAREST);
    smoothB_ = makeTexture(GL_RGBA16F, gridWidth_[0], gridHeight_[0], GL_NEAREST);
    fieldF_ = makeTexture(GL_RGBA16F, gridWidth_[0], gridHeight_[0], GL_NEAREST);
    fieldB_ = makeTexture(GL_RGBA16F, gridWidth_[0], gridHeight_[0], GL_NEAREST);
    statsTexture_ = makeTexture(GL_RGBA32F, 1, 1, GL_NEAREST);
    fadeTexture_ = makeTexture(GL_RGBA32F, 1, 1, GL_NEAREST);
    // Camera model: 7x1 RGBA32F. Explicitly zeroed so valid = 0 for the first
    // pair (the flow pass of that pair has no previous model to predict from).
    cameraTexture_ = makeTexture(GL_RGBA32F, 7, 1, GL_NEAREST);
    const float zeros[28] = {};
    glBindTexture(GL_TEXTURE_2D, cameraTexture_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 7, 1, GL_RGBA, GL_FLOAT, zeros);
    staticMask_ = makeTexture(GL_RGBA16F, gridWidth_[0], gridHeight_[0], GL_NEAREST);
    tiles_ = makeTexture(GL_RGBA16F, gridWidth_[0], gridHeight_[0], GL_NEAREST);
    blockWidth_ = groups(width_, int(kBlock));
    blockHeight_ = groups(height_, int(kBlock));
    blocks_ = makeTexture(GL_RGBA16F, blockWidth_, blockHeight_, GL_NEAREST);
    glGenBuffers(2, keys_);
    for (GLuint buffer : keys_) {
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
        glBufferData(GL_SHADER_STORAGE_BUFFER, GLsizeiptr(cells) * 4, nullptr, GL_DYNAMIC_COPY);
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    return glGetError() == GL_NO_ERROR;
}

void Gpu::freeAnalysis() {
    dropSmall();
    for (int i = 0; i < 2; ++i) {
        deleteFramebuffer(heldFbo_[i]);
        deleteTexture(held_[i]);
    }
    for (Frame& frame : frames_) {
        for (int level = 0; level < kMaxLevels; ++level) {
            deleteFramebuffer(frame.lumaFbo[level]);
            deleteTexture(frame.luma[level]);
        }
        frame.pyramid = false;
    }
    for (int level = 0; level < kMaxLevels; ++level) {
        deleteTexture(flowF_[level]);
        deleteTexture(flowB_[level]);
    }
    for (GLuint* texture : {&smoothF_, &smoothB_, &fieldF_, &fieldB_, &statsTexture_, &staticMask_, &tiles_,
                            &blocks_, &cameraTexture_, &fadeTexture_})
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
    }
    previous_ = current_ = -1;
    width_ = height_ = 0;
    drawn_ = 0;
}

void Gpu::bindWindow(int width, int height) {
    if (weight_ >= 1.f) {
        bindTarget(0, width, height);
        return;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, width, height);
    glEnable(GL_BLEND);
    glBlendColor(0.f, 0.f, 0.f, weight_);
    glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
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

bool Gpu::ingest(GLuint externalTexture, int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (width != width_ || height != height_ || !frames_[0].colorFbo) {
        if (!allocate(width, height)) return false;
    }
    const int slot = current_ < 0 ? 0 : 1 - current_;
    bindTarget(frames_[slot].colorFbo, width, height);
    glUseProgram(ingest_);
    glUniform2f(at(ingest_, "uInvSize"), 1.f / float(width), 1.f / float(height));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, externalTexture);
    drawTriangle();
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, 0);
    previous_ = current_;
    current_ = slot;
    frames_[slot].pyramid = false;
    return true;
}

void Gpu::buildPyramid(Frame& frame, bool faded) {
    glUseProgram(luma_);
    bindTexture(0, frame.color);
    bindTexture(1, faded ? fadeTexture_ : 0);
    glUniform1i(at(luma_, "uFaded"), faded ? 1 : 0);
    bindTarget(frame.lumaFbo[0], levelWidth_[0], levelHeight_[0]);
    glUniform2f(at(luma_, "uScale"), 2.f / float(width_), 2.f / float(height_));
    drawTriangle();
    glUseProgram(downsample_);
    for (int level = 1; level < levels_; ++level) {
        bindTexture(0, frame.luma[level - 1]);
        bindTarget(frame.lumaFbo[level], levelWidth_[level], levelHeight_[level]);
        glUniform2f(at(downsample_, "uScale"), 2.f / float(levelWidth_[level - 1]),
                    2.f / float(levelHeight_[level - 1]));
        drawTriangle();
    }
    // The next analysis of this frame starts from its own luma again.
    frame.pyramid = !faded;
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

// Notes what stands still over the moving picture; needs the pair's camera.
void Gpu::holdStill() {
    if (!heldFbo_[0]) {
        drainErrors();
        for (int i = 0; i < 2; ++i) {
            held_[i] = makeTexture(GL_R8, levelWidth_[0], levelHeight_[0], GL_LINEAR);
            heldFbo_[i] = makeFramebuffer(held_[i]);
            if (!heldFbo_[i]) continue;
            glBindFramebuffer(GL_FRAMEBUFFER, heldFbo_[i]);
            glClearColor(0.f, 0.f, 0.f, 0.f);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        heldNow_ = 0;
    }
    bindTarget(heldFbo_[1 - heldNow_], levelWidth_[0], levelHeight_[0]);
    glUseProgram(hold_);
    bindCamera(hold_);
    bindTexture(0, frames_[previous_].luma[0]);
    bindTexture(1, frames_[current_].luma[0]);
    bindTexture(2, held_[heldNow_]);
    glUniform2f(at(hold_, "uInvSize"), 1.f / float(levelWidth_[0]), 1.f / float(levelHeight_[0]));
    drawTriangle();
    heldNow_ = 1 - heldNow_;
}

// Copies the current frame's luma, some 150 pixels wide, to a buffer the CPU
// reads once the GPU is done.
void Gpu::askSmall(int64_t stamp) {
    if (smallFence_) return;
    if (!smallBuffer_) {
        for (smallLevel_ = 0; smallLevel_ < levels_ - 1 && levelWidth_[smallLevel_] > 200;) ++smallLevel_;
        glGenBuffers(1, &smallBuffer_);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, smallBuffer_);
        glBufferData(GL_PIXEL_PACK_BUFFER, GLsizeiptr(levelWidth_[smallLevel_]) * levelHeight_[smallLevel_] * 4, nullptr,
                     GL_STREAM_READ);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, frames_[current_].lumaFbo[smallLevel_]);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, smallBuffer_);
    glReadPixels(0, 0, levelWidth_[smallLevel_], levelHeight_[smallLevel_], GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    smallFence_ = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    smallStamp_ = stamp;
}

bool Gpu::takeSmall(Small& small) {
    if (!smallFence_) return false;
    const GLenum done = glClientWaitSync(smallFence_, 0, 0);
    if (done != GL_ALREADY_SIGNALED && done != GL_CONDITION_SATISFIED) return false;
    glDeleteSync(smallFence_);
    smallFence_ = nullptr;
    const int width = levelWidth_[smallLevel_], height = levelHeight_[smallLevel_];
    const size_t count = size_t(width) * size_t(height);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, smallBuffer_);
    const auto* bytes = static_cast<const uint8_t*>(glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, GLsizeiptr(count * 4), GL_MAP_READ_BIT));
    if (bytes) {
        small.width = width;
        small.height = height;
        small.stamp = smallStamp_;
        small.pixels.resize(count);
        for (size_t i = 0; i < count; ++i) small.pixels[i] = bytes[i * 4];
        glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    return bytes != nullptr;
}

void Gpu::dropSmall() {
    if (smallFence_) glDeleteSync(smallFence_);
    smallFence_ = nullptr;
    if (smallBuffer_) glDeleteBuffers(1, &smallBuffer_);
    smallBuffer_ = 0;
}

void Gpu::analyze(int64_t stamp, const float* turn) {
    if (!hasPair()) return;
    refreshSwitches();
    if (!frames_[previous_].pyramid) buildPyramid(frames_[previous_]);
    if (!frames_[current_].pyramid) buildPyramid(frames_[current_]);
    if (switches().fades != 0) matchFade();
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
        glUniform1i(at(camera_, "uGiven"), turn ? 1 : 0);
        if (turn) {
            glUniform1f(at(camera_, "uGivenBelow"), kCameraTrust);
            glUniform3f(at(camera_, "uBackX"), turn[0], turn[1], turn[2]);
            glUniform3f(at(camera_, "uBackY"), turn[3], turn[4], turn[5]);
            glUniform3f(at(camera_, "uBackW"), turn[6], turn[7], turn[8]);
        }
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
    glUseProgram(stats_);
    glUniform2i(at(stats_, "uGrid"), gridWidth_[0], gridHeight_[0]);
    glUniform1f(at(stats_, "uThreshold"), kSceneCutCost);
    glUniform1f(at(stats_, "uFraction"), kSceneCutFraction);
    glUniform1f(at(stats_, "uLostFraction"), kLostFraction);
    glUniform1f(at(stats_, "uConfirmed"), kConfirmed);
    bindTexture(0, smoothF_);
    bindTexture(1, smoothB_);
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
    glDispatchCompute(GLuint(gridWidth_[0]), GLuint(gridHeight_[0]), 1);
    barrier();
    if (stamp > 0) {
        holdStill();
        askSmall(stamp);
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
    glUseProgram(decide_);
    bindCamera(decide_);
    const GLuint decideUnits[] = {previous.luma[0], current.luma[0], fieldF_, fieldB_, flowF_[0], flowB_[0], tiles_};
    for (int unit = 0; unit < 7; ++unit) bindTexture(unit, decideUnits[unit]);
    glBindImageTexture(0, blocks_, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    glUniform2f(at(decide_, "uInvSource"), 1.f / float(width_), 1.f / float(height_));
    glUniform2i(at(decide_, "uGrid"), gridWidth_[0], gridHeight_[0]);
    glUniform2i(at(decide_, "uBlockGrid"), blockWidth_, blockHeight_);
    glUniform1f(at(decide_, "uCell"), kCell);
    glUniform1f(at(decide_, "uBlock"), kBlock);
    glUniform1f(at(decide_, "uT"), t);
    glUniform1i(at(decide_, "uCameraCandidate"), switches().cameraCandidate);
    glUniform1i(at(decide_, "uOneSided"), switches().oneSided);
    glDispatchCompute(GLuint(groups(blockWidth_, 8)), GLuint(groups(blockHeight_, 8)), 1);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);

    // Full resolution composes straight into the window, unless it is moved.
    const int percent = pacing().scale;
    int composeWidth = std::max(1, (outputWidth * percent + 50) / 100);
    int composeHeight = std::max(1, (outputHeight * percent + 50) / 100);
    bool scaled = viewSet_ || composeWidth != outputWidth || composeHeight != outputHeight;
    if (!scaled) freeCompose();
    else if (!composeOffscreen(composeWidth, composeHeight)) {
        scaled = false;
        composeWidth = outputWidth;
        composeHeight = outputHeight;
    }
    if (scaled) bindTarget(composeFbo_, composeWidth, composeHeight);
    else bindWindow(outputWidth, outputHeight);
    glUseProgram(compose_);
    bindCamera(compose_);
    const GLuint units[] = {previous.color, current.color, previous.luma[0], current.luma[0],
                            tiles_, blocks_, statsTexture_};
    for (int unit = 0; unit < 7; ++unit) bindTexture(unit, units[unit]);
    glUniform2f(at(compose_, "uSourceSize"), float(width_), float(height_));
    glUniform2f(at(compose_, "uInvSource"), 1.f / float(width_), 1.f / float(height_));
    glUniform2f(at(compose_, "uInvOutput"), 1.f / float(composeWidth), 1.f / float(composeHeight));
    glUniform2i(at(compose_, "uGrid"), gridWidth_[0], gridHeight_[0]);
    glUniform2i(at(compose_, "uBlockGrid"), blockWidth_, blockHeight_);
    glUniform1f(at(compose_, "uCell"), kCell);
    glUniform1f(at(compose_, "uBlock"), kBlock);
    glUniform1f(at(compose_, "uT"), t);
    glUniform1f(at(compose_, "uCameraTrust"), kCameraTrust);
    glUniform1i(at(compose_, "uOneSided"), switches().oneSided);
    drawTriangle();
    if (!scaled) return;
    if (viewSet_) {
        drawView(composeTexture_, true, outputWidth, outputHeight);
        return;
    }
    bindWindow(outputWidth, outputHeight);
    if (weight_ < 1.f) {  // a blit does not blend
        glUseProgram(blit_);
        bindTexture(0, composeTexture_);
        glUniform2f(at(blit_, "uInvOutput"), 1.f / float(outputWidth), 1.f / float(outputHeight));
        glUniform1i(at(blit_, "uUpright"), 1);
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

bool Gpu::composeOffscreen(int width, int height) {
    if (composeFbo_ && width == composeWidth_ && height == composeHeight_) return true;
    freeCompose();
    drainErrors();
    composeTexture_ = makeTexture(GL_RGBA8, width, height, GL_LINEAR);
    composeFbo_ = makeFramebuffer(composeTexture_);
    if (!composeFbo_ || glGetError() != GL_NO_ERROR) {
        freeCompose();
        return false;
    }
    composeWidth_ = width;
    composeHeight_ = height;
    FGV2_LOG(ANDROID_LOG_INFO, "In-between frames composed at %dx%d", width, height);
    return true;
}

void Gpu::setView(const View* view) {
    viewSet_ = view && warp_ && sizeInterpolates_ && heldFbo_[0];
    if (viewSet_) view_ = *view;
    else drawn_ = 0;
}

void Gpu::drawView(GLuint texture, bool upright, int outputWidth, int outputHeight) {
    drawn_ = texture;
    drawnUpright_ = upright;
    bindWindow(outputWidth, outputHeight);
    glUseProgram(warp_);
    bindTexture(0, texture);
    bindTexture(1, frames_[current_].color);
    bindTexture(2, held_[heldNow_]);
    glUniform2f(at(warp_, "uInvOutput"), 1.f / float(outputWidth), 1.f / float(outputHeight));
    glUniform2f(at(warp_, "uHeldTexel"), 1.f / float(levelWidth_[0]), 1.f / float(levelHeight_[0]));
    glUniform1f(at(warp_, "uAspect"), float(height_) / float(width_));
    glUniform1i(at(warp_, "uUpright"), upright ? 1 : 0);
    static const char* const kRows[] = {"uRowX", "uRowY", "uRowW", "uNewX", "uNewY", "uNewW"};
    for (int i = 0; i < 6; ++i) {
        const float* row = (i < 3 ? view_.frame : view_.newest) + i % 3 * 3;
        glUniform3f(at(warp_, kRows[i]), row[0], row[1], row[2]);
    }
    drawTriangle();
}

void Gpu::drawAgain(int outputWidth, int outputHeight) {
    if (!viewSet_) return;
    // Nothing moved yet: the last frame shown was the previous real one.
    if (!drawn_) drawView(frames_[previous_ >= 0 ? previous_ : current_].color, false, outputWidth, outputHeight);
    else drawView(drawn_, drawnUpright_, outputWidth, outputHeight);
}

void Gpu::drawCurrent(int outputWidth, int outputHeight) {
    if (current_ < 0) return;
    if (viewSet_) {
        drawView(frames_[current_].color, false, outputWidth, outputHeight);
        return;
    }
    bindWindow(outputWidth, outputHeight);
    glUseProgram(blit_);
    bindTexture(0, frames_[current_].color);
    glUniform2f(at(blit_, "uInvOutput"), 1.f / float(outputWidth), 1.f / float(outputHeight));
    drawTriangle();
}

void Gpu::drawMix(float t, int outputWidth, int outputHeight) {
    if (!hasPair()) {
        drawCurrent(outputWidth, outputHeight);
        return;
    }
    const bool offscreen = viewSet_ && composeOffscreen(outputWidth, outputHeight);
    if (offscreen) bindTarget(composeFbo_, outputWidth, outputHeight);
    else bindWindow(outputWidth, outputHeight);
    glUseProgram(mix_);
    bindTexture(0, frames_[previous_].color);
    bindTexture(1, frames_[current_].color);
    glUniform2f(at(mix_, "uInvOutput"), 1.f / float(outputWidth), 1.f / float(outputHeight));
    glUniform1f(at(mix_, "uT"), t);
    drawTriangle();
    if (offscreen) drawView(composeTexture_, true, outputWidth, outputHeight);
}

}  // namespace fgv2
