#pragma once

// Color correction, the filters of the active filter profile (color_filter.h)
// on the gamma-encoded values the display gets: contrast, shadows and
// highlights, then the hue, saturation and lightness of each color, then
// saturation and vibrance around Rec. 709 luma, then a gain per channel
// (exposure, temperature, tint and the channel levels). One function,
// colorCorrect(), is compiled into every path that shows a frame:
//   GLES 3.0          colorFragmentBody, a full-screen pass over the window
//   Vulkan            build_color_shader.py, COLOR_VULKAN, SPIR-V in
//                     color_spirv.h (regenerate after editing this file)
//   Frame generation  the presenter's last draw of each frame
//                     (framegen/shaders.h, kShown), whatever API the game uses

namespace virtual_blur {

// Needs a default float precision. |correction|, |tone| and |bands| are
// ColorFilter's; its defaults change nothing.
constexpr const char* colorCorrectFunction = R"GLSL(
vec3 colorHsl(vec3 c) {
    float high = max(c.r, max(c.g, c.b)), low = min(c.r, min(c.g, c.b));
    float lightness = (high + low) * 0.5, chroma = high - low;
    if (chroma <= 0.0) return vec3(0.0, 0.0, lightness);
    float hue = high == c.r ? (c.g - c.b) / chroma : high == c.g ? (c.b - c.r) / chroma + 2.0 : (c.r - c.g) / chroma + 4.0;
    return vec3(fract(hue / 6.0), chroma / max(1.0 - abs(2.0 * lightness - 1.0), 1e-4), lightness);
}
vec3 colorRgb(vec3 hsl) {
    vec3 k = clamp(abs(mod(hsl.x * 6.0 + vec3(0.0, 4.0, 2.0), 6.0) - 3.0) - 1.0, 0.0, 1.0);
    return hsl.z + hsl.y * (k - 0.5) * (1.0 - abs(2.0 * hsl.z - 1.0));
}
float colorBand(vec4 bands[5], int at) {
    return bands[at / 4][at - at / 4 * 4];
}
vec3 colorCorrect(vec3 rgb, vec4 correction, vec4 tone, vec4 bands[5]) {
    const vec3 weights = vec3(0.2126, 0.7152, 0.0722);
    if (tone.x != 0.0 || tone.y != 0.0 || tone.z != 0.0) {
        rgb = (rgb - 0.5) * (1.0 + tone.x) + 0.5;
        float luma = clamp(dot(rgb, weights), 0.0, 1.0);
        rgb = clamp(rgb + tone.y * 0.25 * (1.0 - luma) * (1.0 - luma) + tone.z * 0.25 * luma * luma, 0.0, 1.0);
    }
    if (bands[4].w > 0.5) {
        // Each color moves its neighbours on the wheel less; grays not at all.
        vec3 hsl = colorHsl(rgb);
        float hue = bands[4].z * 0.5, saturation = 0.0, lightness = 0.0;
        for (int i = 0; i < 6; ++i) {
            float share = max(0.0, 1.0 - abs(fract(hsl.x - float(i) / 6.0 + 0.5) - 0.5) * 6.0) * hsl.y;
            hue += share * colorBand(bands, i) / 12.0;
            saturation += share * colorBand(bands, i + 6);
            lightness += share * colorBand(bands, i + 12);
        }
        rgb = colorRgb(vec3(fract(hsl.x + hue), clamp(hsl.y * (1.0 + saturation), 0.0, 1.0), clamp(hsl.z + lightness * 0.25, 0.0, 1.0)));
    }
    float amount = correction.w;
    if (tone.w != 0.0) amount *= 1.0 + tone.w * (1.0 - (max(rgb.r, max(rgb.g, rgb.b)) - min(rgb.r, min(rgb.g, rgb.b))));
    return clamp(mix(vec3(dot(rgb, weights)), rgb, amount) * correction.rgb, 0.0, 1.0);
}
)GLSL";

constexpr const char* colorFragmentHeader = "#version 300 es\nprecision highp float;\n";

constexpr const char* colorFragmentBody = R"GLSL(
#if defined(COLOR_VULKAN)
layout(local_size_x = 8, local_size_y = 8) in;
// Corrected in place. |swapped|: the copy of a BGRA image, red and blue swapped.
layout(set = 0, binding = 0, rgba8) uniform image2D frame;
layout(push_constant) uniform Constants { vec4 correction; vec4 tone; vec4 bands[5]; vec2 extent; float swapped; } pc;
void main() {
    ivec2 at = ivec2(gl_GlobalInvocationID.xy);
    if (at.x >= int(pc.extent.x) || at.y >= int(pc.extent.y)) return;
    vec4 source = imageLoad(frame, at);
    vec3 rgb = colorCorrect(pc.swapped > 0.5 ? source.bgr : source.rgb, pc.correction, pc.tone, pc.bands);
    imageStore(frame, at, vec4(pc.swapped > 0.5 ? rgb.bgr : rgb, source.a));
}
#else
uniform sampler2D currentFrame;
uniform vec4 colorCorrection, colorTone, colorBands[5];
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
    vec3 rgb = colorCorrect(colorLinear ? encoded(source.rgb) : source.rgb, colorCorrection, colorTone, colorBands);
    color = vec4(colorLinear ? decoded(rgb) : rgb, source.a);
}
#endif
)GLSL";

}  // namespace virtual_blur
