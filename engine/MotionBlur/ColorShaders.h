#pragma once

// Color correction: saturation around Rec. 709 luma, then a gain per channel,
// on the gamma-encoded values the display gets. One function, colorCorrect(),
// is compiled into every path that shows a frame:
//   GLES 3.0          colorFragmentBody, a full-screen pass over the window
//   Vulkan            build_color_shader.py, COLOR_VULKAN, SPIR-V in
//                     color_spirv.h (regenerate after editing this file)
//   Frame generation  the presenter's last draw of each frame
//                     (FrameGenV2/Shaders.h, kShown), whatever API the game uses

namespace virtual_blur {

// Needs a default float precision. |correction|: the gains in rgb, the
// saturation in w; all 1 changes nothing.
constexpr const char* colorCorrectFunction = R"GLSL(
vec3 colorCorrect(vec3 rgb, vec4 correction) {
    float luma = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
    return clamp(mix(vec3(luma), rgb, correction.w) * correction.rgb, 0.0, 1.0);
}
)GLSL";

constexpr const char* colorFragmentHeader = "#version 300 es\nprecision highp float;\n";

constexpr const char* colorFragmentBody = R"GLSL(
#if defined(COLOR_VULKAN)
layout(local_size_x = 8, local_size_y = 8) in;
// Corrected in place. |swapped|: the copy of a BGRA image, red and blue swapped.
layout(set = 0, binding = 0, rgba8) uniform image2D frame;
layout(push_constant) uniform Constants { vec4 correction; vec2 extent; float swapped; } pc;
void main() {
    ivec2 at = ivec2(gl_GlobalInvocationID.xy);
    if (at.x >= int(pc.extent.x) || at.y >= int(pc.extent.y)) return;
    vec4 source = imageLoad(frame, at);
    vec3 rgb = colorCorrect(pc.swapped > 0.5 ? source.bgr : source.rgb, pc.correction);
    imageStore(frame, at, vec4(pc.swapped > 0.5 ? rgb.bgr : rgb, source.a));
}
#else
uniform sampler2D currentFrame;
uniform vec4 colorCorrection;
// An sRGB window: sampling decodes and drawing encodes, so the encoded values
// the correction works on are made here.
uniform bool colorLinear;
in vec2 uv;
out vec4 color;
vec3 encoded(vec3 c) {
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, vec3(greaterThan(c, vec3(0.0031308))));
}
vec3 decoded(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), vec3(greaterThan(c, vec3(0.04045))));
}
void main() {
    vec4 source = texture(currentFrame, uv);
    vec3 rgb = colorCorrect(colorLinear ? encoded(source.rgb) : source.rgb, colorCorrection);
    color = vec4(colorLinear ? decoded(rgb) : rgb, source.a);
}
#endif
)GLSL";

}
