#pragma once

// Spatial upscaling shaders for the virtual GLES presentation path.
//
// The SGSR passes are adapted from Snapdragon Game Super Resolution v1
// (sgsr/v1/include/glsl/sgsr1_shader_mobile*.frag,
// https://github.com/SnapdragonStudios/snapdragon-gsr):
//   Copyright (c) 2023-2025, Qualcomm Innovation Center, Inc. All rights reserved.
//   SPDX-License-Identifier: BSD-3-Clause (see SGSR-LICENSE in this directory).
//
// Changes from upstream: on GLES 3.0 contexts textureGather (GLES 3.1) is
// replaced by four texelFetch reads with edge clamping; only the RGBA
// operation mode is kept; the sampler, viewport uniform and outputs are
// renamed for this pipeline; a compute entry point serves Vulkan.
//
// The same body is compiled three ways:
//   GLES 3.0      upscaleFragmentHeader, texelFetch gathers
//   GLES 3.1/3.2  upscaleGatherFragmentHeader, UPSCALE_GATHER (textureGather)
//   Vulkan        build_upscale_shaders.py, UPSCALE_VULKAN and UPSCALE_GATHER,
//                 SPIR-V in upscale_spirv.h (regenerate after editing the body)

namespace virtual_blur {

// Prepended to upscaleFragmentBody. One of UPSCALE_NEAREST / UPSCALE_SGSR is
// defined, and SGSR_EDGE_DIRECTION selects the higher quality SGSR variant.
constexpr const char* upscaleFragmentHeader = "#version 300 es\n";
constexpr const char* upscaleGatherFragmentHeader = "#version 310 es\n#define UPSCALE_GATHER\n";

constexpr const char* upscaleFragmentBody = R"GLSL(
precision mediump float;
precision highp int;

// upscaleViewport: xy = 1 / input size, zw = input size in pixels.
#if defined(UPSCALE_VULKAN)
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform mediump sampler2D currentFrame;
layout(binding = 1, rgba8) uniform writeonly mediump image2D outputFrame;
layout(push_constant) uniform Params { highp vec4 upscaleViewport; highp vec2 outputSize; };
#else
uniform mediump sampler2D currentFrame;
uniform highp vec4 upscaleViewport;
in highp vec2 uv;
out vec4 color;
#endif

#define EdgeThreshold (8.0 / 255.0)
#define EdgeSharpness 2.0

highp ivec2 maxTexel;

float luma(ivec2 p) {
    return texelFetch(currentFrame, clamp(p, ivec2(0), maxTexel), 0).g;
}

// Green of the 2x2 texels around the corner c, in textureGather order:
// x=(c-1,c) y=(c,c) z=(c,c-1) w=(c-1,c-1).
vec4 gatherLuma(ivec2 c) {
#if defined(UPSCALE_GATHER)
    return textureGather(currentFrame, vec2(c) * upscaleViewport.xy, 1);
#else
    return vec4(luma(c + ivec2(-1, 0)), luma(c), luma(c + ivec2(0, -1)), luma(c + ivec2(-1, -1)));
#endif
}

float fastLanczos2(float x) {
    float wA = x - 4.0;
    float wB = x * wA - wA;
    wA *= wA;
    return wB * wA;
}

#if defined(SGSR_EDGE_DIRECTION)
vec2 weightY(float dx, float dy, float c, vec3 data) {
    float std = data.x;
    vec2 dir = data.yz;
    float edgeDis = dx * dir.y + dy * dir.x;
    float x = (dx * dx + dy * dy) + (edgeDis * edgeDis) * (clamp(c * c * std, 0.0, 1.0) * 0.7 - 1.0);
    float w = fastLanczos2(x);
    return vec2(w, w * c);
}

vec2 edgeDirection(vec4 left, vec4 right) {
    float RxLz = right.x - left.z;
    float RwLy = right.w - left.y;
    vec2 delta = vec2(RxLz + RwLy, RxLz - RwLy);
    float lengthInv = inversesqrt(delta.x * delta.x + 3.075740e-05 + delta.y * delta.y);
    return delta * lengthInv;
}
#else
vec2 weightY(float dx, float dy, float c, float std) {
    float x = (dx * dx + dy * dy) * 0.55 + clamp(abs(c) * std, 0.0, 1.0);
    float w = fastLanczos2(x);
    return vec2(w, w * c);
}
#endif

vec4 upscale(highp vec2 coord) {
    highp vec2 size = upscaleViewport.zw;
    maxTexel = ivec2(size) - 1;

#if defined(UPSCALE_NEAREST)
    return vec4(texelFetch(currentFrame, clamp(ivec2(coord * size), ivec2(0), maxTexel), 0).rgb, 1.0);
#else
    vec4 base = vec4(textureLod(currentFrame, coord, 0.0).rgb, 0.0);

    highp vec2 imgCoord = coord * size + vec2(-0.5, 0.5);
    highp vec2 imgCoordPixel = floor(imgCoord);
    ivec2 corner = ivec2(imgCoordPixel);
    vec2 pl = vec2(imgCoord - imgCoordPixel);
    vec4 left = gatherLuma(corner);

    float edgeVote = abs(left.z - left.y) + abs(base.g - left.y) + abs(base.g - left.z);
    if (edgeVote > EdgeThreshold) {
        corner.x += 1;
        vec4 right = gatherLuma(corner + ivec2(1, 0));
        vec4 upDown;
        upDown.xy = gatherLuma(corner + ivec2(0, -1)).wz;
        upDown.zw = gatherLuma(corner + ivec2(0, 1)).yx;

        float mean = (left.y + left.z + right.x + right.w) * 0.25;
        left -= vec4(mean);
        right -= vec4(mean);
        upDown -= vec4(mean);
        base.w = base.g - mean;

        float sum = abs(left.x) + abs(left.y) + abs(left.z) + abs(left.w)
                  + abs(right.x) + abs(right.y) + abs(right.z) + abs(right.w)
                  + abs(upDown.x) + abs(upDown.y) + abs(upDown.z) + abs(upDown.w);
#if defined(SGSR_EDGE_DIRECTION)
        float sumMean = 1.014185e+01 / sum;
        vec3 data = vec3(sumMean * sumMean, edgeDirection(left, right));
#else
        float data = 2.181818 / sum;
#endif
        vec2 aWY = weightY(pl.x, pl.y + 1.0, upDown.x, data);
        aWY += weightY(pl.x - 1.0, pl.y + 1.0, upDown.y, data);
        aWY += weightY(pl.x - 1.0, pl.y - 2.0, upDown.z, data);
        aWY += weightY(pl.x, pl.y - 2.0, upDown.w, data);
        aWY += weightY(pl.x + 1.0, pl.y - 1.0, left.x, data);
        aWY += weightY(pl.x, pl.y - 1.0, left.y, data);
        aWY += weightY(pl.x, pl.y, left.z, data);
        aWY += weightY(pl.x + 1.0, pl.y, left.w, data);
        aWY += weightY(pl.x - 1.0, pl.y - 1.0, right.x, data);
        aWY += weightY(pl.x - 2.0, pl.y - 1.0, right.y, data);
        aWY += weightY(pl.x - 2.0, pl.y, right.z, data);
        aWY += weightY(pl.x - 1.0, pl.y, right.w, data);

        float finalY = aWY.y / aWY.x;
        float maxY = max(max(left.y, left.z), max(right.x, right.w));
        float minY = min(min(left.y, left.z), min(right.x, right.w));
        float deltaY = clamp(EdgeSharpness * finalY, minY, maxY) - base.w;
        // Smooth high contrast input.
        deltaY = clamp(deltaY, -23.0 / 255.0, 23.0 / 255.0);
        base.rgb = clamp(base.rgb + deltaY, 0.0, 1.0);
    }
    return vec4(base.rgb, 1.0);
#endif
}

#if defined(UPSCALE_VULKAN)
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(p, ivec2(outputSize)))) return;
    imageStore(outputFrame, p, upscale((vec2(p) + 0.5) / outputSize));
}
#else
void main() {
    color = upscale(uv);
}
#endif
)GLSL";

}  // namespace virtual_blur
