// GPU side of frame generation: setup, buffers, upscaling and the state every pass binds. Runs only on the presenter
// thread.
#include "gpu_util.h"

namespace framegen {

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
        // The window and costs live in shared memory, which some GPUs (Adreno 610) cannot fit at
        // +-22: it failed to link and left interpolation off. Take the widest radius that links. Keep
        // every one above 8, where the shader's search loop covers more than 64 positions.
        for (const int radius : {22, 16, 12, 10}) {
            const std::string defines = "#define RADIUS " + std::to_string(radius) + "\n";
            flowTop_ = computeProgram(defines.c_str(), shaders::kCameraFunctions, shaders::kFlow, "flow-top");
            if (flowTop_) {
                FRAMEGEN_LOG(ANDROID_LOG_INFO, "Top motion search radius %d", radius);
                break;
            }
        }
        // The upscaled parent vector is within about one pixel at the finer
        // level, so +-3 is ample: 49 positions instead of 81, the same
        // in-between quality on the host check (src/test/cpp/framegen_quality).
        flowRefine_ = computeProgram("#define RADIUS 3\n#define PREDICT 1\n", shaders::kCameraFunctions, shaders::kFlow,
                                     "flow-refine");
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
                         flowTop_ && flowRefine_ && median_ && stats_ && occlusion_ && clear_ && splat_ && resolve_ &&
                         camera_ && fade_;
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
            for (GLuint* program :
                 {&luma_, &downsample_, &compose_, &staticTiles_, &classify_, &decide_, &pick_, &flowTop_, &flowRefine_,
                  &median_, &stats_, &occlusion_, &clear_, &splat_, &resolve_, &camera_, &fade_, &pack_})
                deleteProgram(*program);
        }
    }
    glUseProgram(0);
    readHardware();
    FRAMEGEN_LOG(ANDROID_LOG_INFO, "GPU ready: interpolation=%d ingest=%s", interpolation_ ? 1 : 0,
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
        if (flowHardware_) samplers(flowHardware_, {"uSource", "uTarget", "uCoarse", "uParent"});
    }
    drainErrors();
    FRAMEGEN_LOG(ANDROID_LOG_INFO, "GPU hardware: motion estimation=%d (block %dx%d) frame extrapolation=%d",
                 hwMotion_ ? 1 : 0, hwMotionBlockX_, hwMotionBlockY_, hwExtrapolate_ ? 1 : 0);
}

void Gpu::release() {
    freeSized();
    for (GLuint* program :
         {&ingest_, &blit_,    &mix_,     &luma_,       &downsample_,   &compose_, &staticTiles_, &classify_,
          &decide_, &pick_,    &flowTop_, &flowRefine_, &median_,       &stats_,   &occlusion_,   &clear_,
          &splat_,  &resolve_, &camera_,  &fade_,       &flowHardware_, &pack_})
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
            FRAMEGEN_LOG(ANDROID_LOG_ERROR, "Cannot allocate %dx%d frame textures", width, height);
            freeSized();
            return false;
        }
    }
    sizeInterpolates_ = interpolation_ && allocateAnalysis();
    if (interpolation_ && !sizeInterpolates_) {
        freeAnalysis();
        FRAMEGEN_LOG(ANDROID_LOG_WARN, "Interpolation unavailable at %dx%d; presenting real frames", width, height);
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
    for (GLuint* texture : {&smoothF_, &smoothB_, &fieldF_, &fieldB_, &statsTexture_, &lastStats_, &staticMask_,
                            &tiles_, &blocks_, &picks_, &cameraTexture_, &fadeTexture_})
        deleteTexture(*texture);
    for (int i = 0; i < 2; ++i) {
        deleteFramebuffer(hwLumaFbo_[i]);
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
    const std::string variant = mode == 3   ? "#define UPSCALE_NEAREST\n"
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
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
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
    const bool on = correct && !settings.color.identity();
    glUniform1i(at(program, "uColorOn"), on);
    if (!on) return;
    glUniform4fv(at(program, "uColor"), 1, settings.color.correction);
    glUniform4fv(at(program, "uColorTone"), 1, settings.color.tone);
    glUniform4fv(at(program, "uColorBands"), 5, settings.color.bands);
}

}  // namespace framegen
