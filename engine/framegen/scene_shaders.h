#pragma once
// GLSL for in-between frames made from the game's scene: its depth and its
// picture without the HUD (SceneCapture). The passes in shaders.h that use them
// are compiled a second time with SCENE defined.

namespace framegen::shaders {

// A capture lies in a buffer, top row first. uDepth: 0 32-bit float, 1 24-bit
// unorm, 2 16-bit unorm. uColor: 0 RGBA8, 1 BGRA8, 2 RGB10A2.
inline constexpr const char* kSceneBuffer = R"(
precision highp float;
precision highp int;
layout(std430, binding = 0) readonly buffer Scene { uint scene[]; };
uniform ivec2 uSize;
uniform int uDepthWord, uColorWord, uDepth, uColor;

float sceneDepth(ivec2 at) {
    int pixel = at.y * uSize.x + at.x;
    if (uDepth == 0) return uintBitsToFloat(scene[uDepthWord + pixel]);
    if (uDepth == 1) return float(scene[uDepthWord + pixel] & 0xFFFFFFu) / 16777215.0;
    return float((scene[uDepthWord + (pixel >> 1)] >> uint((pixel & 1) * 16)) & 0xFFFFu) / 65535.0;
}
vec3 sceneColor(ivec2 at) {
    uint word = scene[uColorWord + at.y * uSize.x + at.x];
    if (uColor == 2) return vec3(uvec3(word, word >> 10, word >> 20) & 1023u) / 1023.0;
    vec3 color = unpackUnorm4x8(word).rgb;
    return uColor == 1 ? color.bgr : color;
}
)";

// Does the capture show the frame? 1 when enough of a grid of its pixels has
// the shown frame's colours; the rest is HUD. A fade, a loading screen or a
// pass that changes the whole picture after the capture fails this, and the
// pair is made from the shown frames. x: this frame (2 with its depth), y: this
// and the last, w: the depth of both is known.
inline constexpr const char* kSceneCheck = R"(
layout(local_size_x = 16, local_size_y = 8, local_size_z = 1) in;
uniform mediump sampler2D uShown;
uniform highp sampler2D uLast;
uniform int uDepthKnown;
layout(rgba32f, binding = 0) writeonly uniform highp image2D uOut;
shared uint sSame;
const ivec2 kGrid = ivec2(64, 36);
const float kEnough = 0.4;

void main() {
    if (gl_LocalInvocationIndex == 0u) sSame = 0u;
    memoryBarrierShared();
    barrier();
    uint same = 0u;
    for (int i = int(gl_LocalInvocationIndex); i < kGrid.x * kGrid.y; i += 128) {
        ivec2 at = (ivec2(i % kGrid.x, i / kGrid.x) * 2 + 1) * uSize / (kGrid * 2);
        if (all(lessThan(abs(sceneColor(at) - texelFetch(uShown, at, 0).rgb), vec3(2.5 / 255.0)))) ++same;
    }
    atomicAdd(sSame, same);
    memoryBarrierShared();
    barrier();
    if (gl_LocalInvocationIndex == 0u) {
        float share = float(sSame) / float(kGrid.x * kGrid.y);
        bool ok = share >= kEnough;
        float now = ok ? 1.0 + float(uDepthKnown) : 0.0, both = min(now, texelFetch(uLast, ivec2(0), 0).x);
        imageStore(uOut, ivec2(0), vec4(now, both > 0.5 ? 1.0 : 0.0, share, both > 1.5 ? 1.0 : 0.0));
    }
}
)";

inline constexpr const char* kSceneColor = R"(
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(rgba8, binding = 0) writeonly uniform mediump image2D uOut;
void main() {
    ivec2 at = ivec2(gl_GlobalInvocationID.xy);
    if (at.x < uSize.x && at.y < uSize.y) imageStore(uOut, at, vec4(sceneColor(at), 1.0));
}
)";

// Half resolution, the nearest of each 2x2 pixels, as the base-2 logarithm of
// what grows towards the camera (about 1/distance): a difference is a ratio of
// distances, whatever the game's units.
inline constexpr const char* kSceneDepth = R"(
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
uniform int uReversed;
layout(r32f, binding = 0) writeonly uniform highp image2D uOut;
void main() {
    ivec2 at = ivec2(gl_GlobalInvocationID.xy), half_ = max(uSize / 2, ivec2(1));
    if (at.x >= half_.x || at.y >= half_.y) return;
    float near = 0.0;
    for (int i = 0; i < 4; ++i) {
        float depth = sceneDepth(min(at * 2 + ivec2(i & 1, i >> 1), uSize - 1));
        near = max(near, uReversed != 0 ? depth : 1.0 - depth);
    }
    imageStore(uOut, at, vec4(log2(clamp(near, 0.0, 1.0) + 1e-6)));
}
)";

// How much of the scene shows through the HUD at each pixel, for each frame of
// the pair (x previous, y current): 1 no HUD, 0 opaque. shown = scene * w +
// hud * (1 - w), and a HUD that stays the same leaves out of the pair's
// difference: shown1 - shown0 = w * (scene1 - scene0). Where that does not
// hold the HUD itself changed, and it is taken as opaque: the real frame's.
inline constexpr const char* kSceneHud = R"(
precision highp float;
precision highp int;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
uniform mediump sampler2D uPrev;
uniform mediump sampler2D uCur;
uniform mediump sampler2D uPrevScene;
uniform mediump sampler2D uCurScene;
layout(rgba8, binding = 0) writeonly uniform mediump image2D uOut;
uniform ivec2 uSize;
const float kNoHud = 1.5 / 255.0;
const float kLeft = 6.0 / 255.0;

float largest(vec3 c) { return max(abs(c.r), max(abs(c.g), abs(c.b))); }

void main() {
    ivec2 at = ivec2(gl_GlobalInvocationID.xy);
    if (at.x >= uSize.x || at.y >= uSize.y) return;
    vec3 c0 = texelFetch(uPrev, at, 0).rgb, c1 = texelFetch(uCur, at, 0).rgb;
    vec3 s0 = texelFetch(uPrevScene, at, 0).rgb, s1 = texelFetch(uCurScene, at, 0).rgb;
    bool h0 = largest(c0 - s0) > kNoHud, h1 = largest(c1 - s1) > kNoHud;
    vec2 w = vec2(h0 ? 0.0 : 1.0, h1 ? 0.0 : 1.0);
    if (h0 && h1) {
        vec3 shown = c1 - c0, moved = s1 - s0;
        float size = dot(moved, moved);
        if (size > 0.0005) {
            float through = clamp(dot(shown, moved) / size, 0.0, 1.0);
            if (largest(shown - through * moved) <= kLeft) w = vec2(through);
        }
    }
    imageStore(uOut, at, vec4(w, 0.0, 1.0));
}
)";

// Depth for the motion decisions. Positions in full-resolution pixels.
inline constexpr const char* kSceneMotion = R"(
#ifdef SCENE
precision highp float;
precision highp int;
uniform highp sampler2D uPrevDepth;
uniform highp sampler2D uCurDepth;
uniform highp sampler2D uScene;  // kSceneCheck
// log2 of the ratio of two distances within which they are one surface.
const float kSameSurface = 0.25;
const float kDepthError = 0.06;  // luma difference a connection of two surfaces counts as
const float kNearerWins = 0.015;   // luma difference that does not outweigh being nearer

bool depthKnown() { return texelFetch(uScene, ivec2(0), 0).w > 0.5; }
float depthAt(highp sampler2D depth, vec2 at) {
    ivec2 size = textureSize(depth, 0);
    return texelFetch(depth, clamp(ivec2(floor(at * 0.5)), ivec2(0), size - 1), 0).r;
}
// What |v| connects at |x|: how near the previous and the current frame are.
vec2 depthsOf(vec2 x, vec2 v, float t) {
    return vec2(depthAt(uPrevDepth, x - t * v), depthAt(uCurDepth, x + (1.0 - t) * v));
}
// The frame that sees the surface when something nearer hides it in the
// other: 1 previous, 2 current, 0 both.
float seenIn(vec2 near) {
    float apart = near.x - near.y;
    return apart > 2.0 * kSameSurface ? 2.0 : apart < -2.0 * kSameSurface ? 1.0 : 0.0;
}
// A vector that connects two different surfaces is no motion.
float depthCost(vec2 near) { return smoothstep(kSameSurface, 4.0 * kSameSurface, abs(near.x - near.y)); }
#endif
)";

}  // namespace framegen::shaders
