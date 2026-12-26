// Frame generation on the GPU: drawing an in-between frame, a real frame or a cross-fade.
#include "gpu_util.h"

namespace framegen {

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
    if (!scaled)
        freeCompose();
    else if (composeWidth != composeWidth_ || composeHeight != composeHeight_ || !composeFbo_) {
        freeCompose();
        drainErrors();
        composeTexture_ = makeTexture(GL_RGBA8, composeWidth, composeHeight, GL_LINEAR);
        composeFbo_ = makeFramebuffer(composeTexture_);
        if (composeFbo_ && glGetError() == GL_NO_ERROR) {
            composeWidth_ = composeWidth;
            composeHeight_ = composeHeight;
            FRAMEGEN_LOG(ANDROID_LOG_INFO, "In-between frames composed at %dx%d for a %dx%d window", composeWidth,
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
    if (scaled)
        bindTarget(composeFbo_, composeWidth, composeHeight);
    else
        bindWindow(outputWidth, outputHeight);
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

}  // namespace framegen
