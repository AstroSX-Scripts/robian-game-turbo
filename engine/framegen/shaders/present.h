#pragma once
// Vertex, ingest and present shaders: the passes that read the game's buffer and draw to the window.
// GLSL conventions: see framegen/shaders.h.

namespace framegen::shaders {

inline constexpr const char* kVertex = R"(#version 300 es
layout(location = 0) in vec2 aPosition;
void main() { gl_Position = vec4(aPosition, 0.0, 1.0); }
)";

// For the shared upscale pass, after a #version line.
inline constexpr const char* kVertexUv = R"(
layout(location = 0) in vec2 aPosition;
out highp vec2 uv;
void main() {
    uv = aPosition * 0.5 + 0.5;
    gl_Position = vec4(aPosition, 0.0, 1.0);
}
)";

inline constexpr const char* kVertexLegacy = R"(#version 100
attribute vec2 aPosition;
void main() { gl_Position = vec4(aPosition, 0.0, 1.0); }
)";

// Copies the game's buffer (any AHardwareBuffer format) into an RGBA8 texture.
inline constexpr const char* kIngest = R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision mediump float;
uniform samplerExternalOES uSource;
uniform highp vec2 uInvSize;
out vec4 oColor;
void main() { oColor = vec4(texture(uSource, gl_FragCoord.xy * uInvSize).rgb, 1.0); }
)";

inline constexpr const char* kIngestLegacy = R"(#version 100
#extension GL_OES_EGL_image_external : require
precision mediump float;
uniform samplerExternalOES uSource;
uniform highp vec2 uInvSize;
void main() { gl_FragColor = vec4(texture2D(uSource, gl_FragCoord.xy * uInvSize).rgb, 1.0); }
)";

// How the passes that draw the window end: |color| as the display gets it,
// with the color correction of effects/color_shaders.h (colorCorrect(), put
// in front of this by windowFragment()). In the last draw it costs no pass of
// its own, needs nothing read back from the window, and the motion search has
// already seen the game's own colors.
inline constexpr const char* kShown = R"(
uniform mediump vec4 uColor, uColorTone, uColorBands[5];  // setColorCorrection
uniform bool uColorOn;
mediump vec4 shown(mediump vec3 color) {
    return vec4(uColorOn ? colorCorrect(color, uColor, uColorTone, uColorBands) : color, 1.0);
}
)";

// Presents a real frame.
inline constexpr const char* kBlit = R"(
uniform sampler2D uSource;
uniform highp vec2 uInvOutput;
uniform int uUpright;  // 1: the source has the window's own orientation
out vec4 oColor;
void main() {
    highp vec2 uv = gl_FragCoord.xy * uInvOutput;
    if (uUpright == 0) uv.y = 1.0 - uv.y;
    oColor = shown(texture(uSource, uv).rgb);
}
)";

// Cross-fade of two real frames, for game rates where the motion between them is tiny.
inline constexpr const char* kMix = R"(
uniform sampler2D uPrevious;
uniform sampler2D uCurrent;
uniform highp vec2 uInvOutput;
uniform float uT;
out vec4 oColor;
void main() {
    highp vec2 uv = gl_FragCoord.xy * uInvOutput;
    uv.y = 1.0 - uv.y;
    oColor = shown(mix(texture(uPrevious, uv).rgb, texture(uCurrent, uv).rgb, uT));
}
)";

}  // namespace framegen::shaders
