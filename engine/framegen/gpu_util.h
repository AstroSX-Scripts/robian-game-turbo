#pragma once
// Tuning constants and GLES helpers shared by the GPU side of frame generation (Gpu, in interpolator.cpp and the files
// next to it).
#include "internal.h"
#include "scene_shaders.h"
#include "shaders.h"
#include "switches.h"
#include "../effects/color_shaders.h"
#include "../effects/upscale_shaders.h"
#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>

namespace framegen {
namespace gpu_util {
constexpr float kLambda = 4.f;                  // SAD penalty per pixel of distance to the prediction
constexpr float kCell = 16.f;                   // L0 block (8 half-resolution pixels) in full-resolution pixels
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
constexpr float kFilledCost = 32.f;  // occlusion-filled blocks: zero splat confidence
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
GLuint compileShader(GLenum type, const std::string& source, const char* name);
GLuint linkProgram(std::initializer_list<GLuint> shaders, const char* name, bool bindPosition);
GLuint graphics(const char* vertex, const char* fragment, const char* name);
std::string windowFragment(const std::string& body);
GLuint computeProgram(const char* defines, const char* prelude, const char* body, const char* name);
void samplers(GLuint program, std::initializer_list<const char*> names);
GLint at(GLuint program, const char* name);
GLuint makeTexture(GLenum format, int width, int height, GLenum filter);
GLuint makeFramebuffer(GLuint texture);
void deleteTexture(GLuint& texture);
void deleteFramebuffer(GLuint& framebuffer);
void deleteProgram(GLuint& program);
void bindTexture(int unit, GLuint texture);
int groups(int count, int size);
void drainErrors();
void bindTarget(GLuint framebuffer, int width, int height);
}  // namespace gpu_util
using namespace gpu_util;
}  // namespace framegen
