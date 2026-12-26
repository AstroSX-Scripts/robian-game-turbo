// Frame generation on the GPU: taking in a game frame, the scene inputs and the luma pyramid.
#include "gpu_util.h"

namespace framegen {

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
    scene_.luma =
        graphics(shaders::kVertex, (std::string("#version 300 es\n") + define + shaders::kLuma).c_str(), "scene-luma");
    scene_.decide = computeProgram(define, motion.c_str(), shaders::kDecide, "scene-decide");
    scene_.pick = computeProgram((std::string(define) + shaders::kPickFlags).c_str(), motion.c_str(), shaders::kPick,
                                 "scene-pick");
    const std::string vertex =
        std::string("#version 300 es\nprecision highp float;\nprecision highp int;\n") + shaders::kComposeVertex;
    const std::string fragment = windowFragment(std::string("#define CAMERA_VARYINGS 1\n") + define +
                                                shaders::kCameraFunctions + shaders::kCompose);
    scene_.compose = graphics(vertex.c_str(), fragment.c_str(), "scene-compose");
    scene_.ok = scene_.check && scene_.color && scene_.depth && scene_.hud && scene_.luma && scene_.decide &&
                scene_.pick && scene_.compose;
    if (!scene_.ok) {
        releaseScenePrograms();
        scene_.tried = true;
        FRAMEGEN_LOG(ANDROID_LOG_WARN, "The game's scene cannot be used on this GPU");
        return;
    }
    samplers(scene_.check, {"uShown", "uLast"});
    samplers(scene_.hud, {"uPrev", "uCur", "uPrevScene", "uCurScene"});
    samplers(scene_.luma, {"uSource", "uFade", "uSceneColor", "uScene"});
    samplers(scene_.decide, {"uPrevLuma", "uCurLuma", "uFieldF", "uFieldB", "uFlowF", "uFlowB", "uTiles", "uCamera",
                             "uPrevDepth", "uCurDepth", "uScene"});
    samplers(scene_.pick, {"uPrevLuma", "uCurLuma", "uTiles", "uBlocks", "", "", "", "uCamera", "uPrevDepth",
                           "uCurDepth", "uScene"});
    samplers(scene_.compose,
             {"uPrev", "uCur", "uPicks", "uStats", "uPrevScene", "uCurScene", "uHud", "uCamera", "uScene"});
}

void Gpu::releaseScenePrograms() {
    for (GLuint* program : {&scene_.check, &scene_.color, &scene_.depth, &scene_.hud, &scene_.luma, &scene_.decide,
                            &scene_.pick, &scene_.compose})
        deleteProgram(*program);
    scene_ = {};
}

bool Gpu::ingestScene(const SceneFrame& scene) {
    prepareScene();
    if (!scene_.ok || !sizeInterpolates_ || newest() < 0 || !scene.buffer || scene.width != width_ ||
        scene.height != height_)
        return false;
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

}  // namespace framegen
