#pragma once

// Frame blending: frames that come faster than the display refreshes are
// merged into the frame it shows, as a camera shutter would. The history is
// a running average: history = mix(history, current, weight), where weight is
// the frame's share of the shutter (see frameBlendWeight). A weight of 1
// starts the history over from the current frame.
//
// The same body is compiled two ways:
//   GLES 3.0  frameBlendFragmentHeader, a full-screen fragment pass into the
//             next history texture, then drawn over the window
//   Vulkan    build_frame_blend_shaders.py, FRAME_BLEND_VULKAN, SPIR-V in
//             frame_blend_spirv.h (regenerate after editing the body)

namespace virtual_blur {

constexpr const char* frameBlendFragmentHeader = "#version 300 es\n";

constexpr const char* frameBlendFragmentBody = R"GLSL(
precision highp float;
precision highp int;

#if defined(FRAME_BLEND_VULKAN)
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform highp sampler2D currentFrame;
layout(binding = 1, rgba16f) uniform highp image2D historyFrame;
layout(binding = 2, rgba8) uniform writeonly highp image2D outputFrame;
// x = weight of the current frame, yz = image size in pixels.
layout(push_constant) uniform Params { highp vec4 blendParams; };
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(p, ivec2(blendParams.yz)))) return;
    vec4 current = texelFetch(currentFrame, p, 0);
    vec4 blended = blendParams.x >= 1.0 ? current : mix(imageLoad(historyFrame, p), current, blendParams.x);
    imageStore(historyFrame, p, blended);
    imageStore(outputFrame, p, blended);
}
#else
uniform highp sampler2D previousFrame;
uniform highp sampler2D currentFrame;
uniform float blendWeight;
in highp vec2 uv;
out vec4 color;
void main() {
    vec4 current = texture(currentFrame, uv);
    color = blendWeight >= 1.0 ? current : mix(texture(previousFrame, uv), current, blendWeight);
}
#endif
)GLSL";

}  // namespace virtual_blur
