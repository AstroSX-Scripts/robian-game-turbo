// Frame generation on the GPU: motion statistics, the camera model and the still-picture check.
#include "gpu_util.h"

namespace framegen {

void Gpu::analyze(bool count) {
    if (!hasPair()) return;
    refreshSwitches();
    if (takeSearch(count)) return;
    // A kept pyramid is of the shown frame, HUD and all.
    if (!frames_[previous_].pyramid || scenePair()) buildPyramid(frames_[previous_]);
    if (!frames_[current_].pyramid || scenePair()) buildPyramid(frames_[current_]);
    if (switches().fades != 0) matchFade();
    if (scenePair()) findHud();
    const bool hardware = estimateHardware();
    if (!hardware) {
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
    glUniform1i(at(occlusion_, "uHardware"), hardware);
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

}  // namespace framegen
