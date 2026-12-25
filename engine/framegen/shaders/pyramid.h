#pragma once
// Half-resolution luma, fade correction, readback packing and the downsampled levels.
// GLSL conventions: see framegen/shaders.h.

namespace framegen::shaders {

// Half-resolution luma: one bilinear tap at the shared corner of each 2x2
// quad is the box average of the quad.
inline constexpr const char* kLuma = R"(
precision mediump float;
uniform sampler2D uSource;
uniform highp vec2 uScale;
uniform highp sampler2D uFade;  // kFade
uniform int uFaded;             // 1: apply it (the previous frame of a pair)
#ifdef SCENE
uniform sampler2D uSceneColor;
uniform highp sampler2D uScene;  // kSceneCheck
#endif
out vec4 oLuma;
void main() {
    vec3 color = texture(uSource, gl_FragCoord.xy * uScale).rgb;
#ifdef SCENE
    if (texelFetch(uScene, ivec2(0), 0).y > 0.5) color = texture(uSceneColor, gl_FragCoord.xy * uScale).rgb;
#endif
    highp float luma = dot(color, vec3(0.299, 0.587, 0.114));
    if (uFaded != 0) {
        highp vec2 fade = texelFetch(uFade, ivec2(0), 0).xy;
        luma = luma * fade.x + fade.y;
    }
    oLuma = vec4(luma);
}
)";

// Brightness change of the whole picture between the two frames, as a gain and
// an offset (1, 0 = none). Matching assumes that content keeps its brightness;
// during a fade nothing matches and the pair looks like a scene cut. The gain
// and offset come from the mean and spread of the two histograms, and count
// only when they bring the histograms at least four times as close: content that
// moves in or out changes a histogram in ways no gain explains.
inline constexpr const char* kFade = R"(
precision highp float;
precision highp int;
layout(local_size_x = 256, local_size_y = 1, local_size_z = 1) in;
uniform highp sampler2D uPrevLuma;
uniform highp sampler2D uCurLuma;
layout(rgba32f, binding = 0) writeonly uniform highp image2D uOut;
uniform ivec2 uSize;
uniform float uMinDistance;  // histograms closer than this (0..255) count as equal
shared uint sPrev[256];
shared uint sCur[256];

int faded(int value, float gain, float offset) {
    return clamp(int(float(value) * gain + offset + 0.5), 0, 255);
}

void main() {
    int index = int(gl_LocalInvocationIndex);
    sPrev[index] = 0u;
    sCur[index] = 0u;
    memoryBarrierShared();
    barrier();
    int count = uSize.x * uSize.y;
    for (int i = index; i < count; i += 256) {
        ivec2 p = ivec2(i % uSize.x, i / uSize.x);
        atomicAdd(sPrev[int(texelFetch(uPrevLuma, p, 0).r * 255.0 + 0.5)], 1u);
        atomicAdd(sCur[int(texelFetch(uCurLuma, p, 0).r * 255.0 + 0.5)], 1u);
    }
    memoryBarrierShared();
    barrier();
    if (index != 0) return;
    float total = float(max(count, 1));
    vec2 mean = vec2(0.0), square = vec2(0.0);
    for (int i = 0; i < 256; ++i) {
        vec2 n = vec2(float(sPrev[i]), float(sCur[i])) / total;
        mean += n * float(i);
        square += n * float(i * i);
    }
    vec2 spread = sqrt(max(square - mean * mean, vec2(0.0)));
    float gain = spread.x > 1.0 ? clamp(spread.y / spread.x, 0.1, 10.0) : 1.0;
    float offset = mean.y - gain * mean.x;
    // Distance of two histograms: the area between their running sums.
    float plain = 0.0, matched = 0.0, sumPrev = 0.0, sumCur = 0.0, sumFaded = 0.0;
    int from = 0;
    for (int i = 0; i < 256; ++i) {
        sumPrev += float(sPrev[i]);
        sumCur += float(sCur[i]);
        while (from < 256 && faded(from, gain, offset) <= i) {
            sumFaded += float(sPrev[from]);
            ++from;
        }
        plain += abs(sumPrev - sumCur);
        matched += abs(sumFaded - sumCur);
    }
    bool fade = plain > uMinDistance * total && matched * 4.0 < plain;
    imageStore(uOut, ivec2(0), fade ? vec4(gain, offset / 255.0, 1.0, 0.0) : vec4(1.0, 0.0, 0.0, 0.0));
}
)";

// The half-resolution luma as bytes the CPU can read, rows from the top.
inline constexpr const char* kPack = R"(
precision highp float;
precision highp int;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
uniform highp sampler2D uSource;
layout(std430, binding = 0) writeonly buffer Bytes { uint words[]; };
uniform ivec2 uSize;
uniform int uRow;  // words from one row to the next

// Four lumas side by side on two rows each.
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy) * ivec2(4, 2);
    if (p.x >= uSize.x || p.y >= uSize.y) return;
    vec2 scale = 1.0 / vec2(uSize);
    vec4 a = textureGather(uSource, (vec2(p) + 1.0) * scale), b = textureGather(uSource, (vec2(p) + vec2(3.0, 1.0)) * scale);
    int i = p.y * uRow + p.x / 4;
    words[i] = packUnorm4x8(vec4(a.wz, b.wz));
    if (p.y + 1 < uSize.y) words[i + uRow] = packUnorm4x8(vec4(a.xy, b.xy));
}
)";

inline constexpr const char* kDownsample = R"(#version 300 es
precision mediump float;
uniform sampler2D uSource;
uniform highp vec2 uScale;
out vec4 oLuma;
void main() { oLuma = vec4(texture(uSource, gl_FragCoord.xy * uScale).r); }
)";

}  // namespace framegen::shaders
