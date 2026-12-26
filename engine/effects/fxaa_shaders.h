#pragma once

// FXAA for the virtual presentation path, after Timothy Lottes' FXAA 3.11
// (quality preset): luma edge detection, an edge-end search along the edge,
// and a sub-pixel blend. Green stands for luma (FXAA_GREEN_AS_LUMA), so a
// BGRA image read through an RGBA view gives the same result.
//
// The same body is compiled two ways:
//   GLES 3.0  fxaaFragmentHeader, a full-screen fragment pass
//   Vulkan    build_fxaa_shaders.py, FXAA_VULKAN, SPIR-V in fxaa_spirv.h
//             (regenerate after editing the body)
//
// fxaaParams: x = sub-pixel amount (0..1), y = edge threshold, z = edge
// threshold minimum, w = edge-end search steps. fxaaSize: image size in pixels.

namespace virtual_blur {

constexpr const char* fxaaFragmentHeader = "#version 300 es\n";

constexpr const char* fxaaFragmentBody = R"GLSL(
precision highp float;
precision highp int;

#if defined(FXAA_VULKAN)
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform highp sampler2D currentFrame;
layout(binding = 1, rgba8) uniform writeonly highp image2D outputFrame;
layout(push_constant) uniform Params { highp vec4 fxaaParams; highp vec2 fxaaSize; };
#define FXAA_DECODE 0.0
#else
uniform highp sampler2D currentFrame;
uniform highp vec4 fxaaParams;
uniform highp vec2 fxaaSize;
// 1 when sampling decodes sRGB: luma is then taken back to gamma space.
uniform float fxaaDecode;
#define FXAA_DECODE fxaaDecode
in highp vec2 uv;
out vec4 color;
#endif

float lumaOf(vec4 c) { return FXAA_DECODE > 0.5 ? sqrt(max(c.g, 0.0)) : c.g; }
float lumaAt(vec2 p) { return lumaOf(textureLod(currentFrame, p, 0.0)); }
float stepScale(int i) { return i < 4 ? 1.0 : i == 4 ? 1.5 : i < 9 ? 2.0 : i == 9 ? 4.0 : 8.0; }

vec4 fxaa(vec2 pos) {
    vec2 texel = 1.0 / fxaaSize;
    vec4 center = textureLod(currentFrame, pos, 0.0);
    float lM = lumaOf(center);
    float lN = lumaAt(pos + vec2(0.0, texel.y));
    float lS = lumaAt(pos - vec2(0.0, texel.y));
    float lE = lumaAt(pos + vec2(texel.x, 0.0));
    float lW = lumaAt(pos - vec2(texel.x, 0.0));
    float most = max(max(max(lN, lS), max(lE, lW)), lM);
    float least = min(min(min(lN, lS), min(lE, lW)), lM);
    float range = most - least;
    if (range < max(fxaaParams.z, most * fxaaParams.y)) return center;

    float lNW = lumaAt(pos + vec2(-texel.x, texel.y));
    float lNE = lumaAt(pos + texel);
    float lSW = lumaAt(pos - texel);
    float lSE = lumaAt(pos + vec2(texel.x, -texel.y));

    // Sub-pixel aliasing: how far the center stands out from its 3x3 average.
    float average = (2.0 * (lN + lS + lE + lW) + lNW + lNE + lSW + lSE) / 12.0;
    float subpixel = clamp(abs(average - lM) / range, 0.0, 1.0);
    subpixel = (-2.0 * subpixel + 3.0) * subpixel * subpixel;
    subpixel = subpixel * subpixel * fxaaParams.x;

    // Edge orientation.
    float edgeH = abs(lNW + lSW - 2.0 * lW) + 2.0 * abs(lN + lS - 2.0 * lM) + abs(lNE + lSE - 2.0 * lE);
    float edgeV = abs(lSW + lSE - 2.0 * lS) + 2.0 * abs(lW + lE - 2.0 * lM) + abs(lNW + lNE - 2.0 * lN);
    bool horizontal = edgeH >= edgeV;

    // The side of the edge with the larger gradient.
    float l1 = horizontal ? lS : lW;
    float l2 = horizontal ? lN : lE;
    float g1 = l1 - lM, g2 = l2 - lM;
    bool steepest1 = abs(g1) >= abs(g2);
    float gradient = 0.25 * max(abs(g1), abs(g2));
    float stepLength = horizontal ? texel.y : texel.x;
    float localAverage;
    if (steepest1) { stepLength = -stepLength; localAverage = 0.5 * (l1 + lM); }
    else localAverage = 0.5 * (l2 + lM);

    // Walk both ways along the edge until its ends.
    vec2 start = pos;
    if (horizontal) start.y += 0.5 * stepLength; else start.x += 0.5 * stepLength;
    vec2 offset = horizontal ? vec2(texel.x, 0.0) : vec2(0.0, texel.y);
    vec2 p1 = start - offset, p2 = start + offset;
    float e1 = lumaAt(p1) - localAverage, e2 = lumaAt(p2) - localAverage;
    bool done1 = abs(e1) >= gradient, done2 = abs(e2) >= gradient;
    int steps = int(fxaaParams.w);
    for (int i = 1; i < 12; ++i) {
        if (i >= steps || (done1 && done2)) break;
        float scale = stepScale(i);
        if (!done1) { p1 -= offset * scale; e1 = lumaAt(p1) - localAverage; done1 = abs(e1) >= gradient; }
        if (!done2) { p2 += offset * scale; e2 = lumaAt(p2) - localAverage; done2 = abs(e2) >= gradient; }
    }
    float d1 = horizontal ? pos.x - p1.x : pos.y - p1.y;
    float d2 = horizontal ? p2.x - pos.x : p2.y - pos.y;
    bool closer1 = d1 < d2;
    float span = d1 + d2;
    // Blend only on the side of the edge the center belongs to.
    bool centerSmaller = lM < localAverage;
    bool good = ((closer1 ? e1 : e2) < 0.0) != centerSmaller;
    float edgeOffset = good ? 0.5 - min(d1, d2) / span : 0.0;
    float amount = max(edgeOffset, subpixel);
    vec2 sampleAt = pos;
    if (horizontal) sampleAt.y += amount * stepLength; else sampleAt.x += amount * stepLength;
    return vec4(textureLod(currentFrame, sampleAt, 0.0).rgb, center.a);
}

#if defined(FXAA_VULKAN)
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(p, ivec2(fxaaSize)))) return;
    imageStore(outputFrame, p, fxaa((vec2(p) + 0.5) / fxaaSize));
}
#else
void main() { color = fxaa(uv); }
#endif
)GLSL";

}  // namespace virtual_blur
