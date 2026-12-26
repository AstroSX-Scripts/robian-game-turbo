// Frame generation on the GPU: the motion search, on the GPU or handed to the CPU through a packed readback.
#include "gpu_util.h"

namespace framegen {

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
        FRAMEGEN_LOG(ANDROID_LOG_WARN, "Hardware motion vectors unavailable (block %dx%d); using our own search",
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
        FRAMEGEN_LOG(ANDROID_LOG_WARN, "GL_QCOM_motion_estimation failed (0x%x); using our own search", error);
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
        FRAMEGEN_LOG(ANDROID_LOG_INFO,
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
    return cpuSearch_ && pack_ && interpolation_ && sizeInterpolates_ && use.cpuSearch != 0 && use.cameraModel != 0 &&
           use.confidentMedian != 0 && use.fades != 0 && !(pacing().hardwareMotion && flowHardware_ && !hwFlowFailed_);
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
        const void* data =
            glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, packedRow() * levelHeight_[0], GL_MAP_READ_BIT);
        ok = ok && data;
        frame.mapped = data != nullptr;
        job.luma[before ? 0 : 1] = static_cast<const uint8_t*>(data);
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    if (!ok) {
        FRAMEGEN_LOG(ANDROID_LOG_WARN, "The CPU cannot read the frames (0x%x); the GPU searches", glGetError());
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

}  // namespace framegen
