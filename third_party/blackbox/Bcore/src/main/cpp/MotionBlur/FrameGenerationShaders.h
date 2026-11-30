#pragma once

namespace virtual_blur {
inline constexpr char frameGenMotionFragment[] = R"FG(#version 300 es
precision highp float;
precision highp int;
uniform sampler2D previousFrame;
uniform sampler2D currentFrame;
uniform vec2 fgExtent;
uniform int fgReverse;
in vec2 uv;
out vec4 color;

float luma(vec3 rgb) { return dot(rgb, vec3(0.25, 0.5, 0.25)); }
float sampleFrame(vec2 p, bool previous) {
    p = clamp(p, 0.5 / fgExtent, 1.0 - 0.5 / fgExtent);
    return luma(previous ? textureLod(previousFrame, p, 0.0).rgb : textureLod(currentFrame, p, 0.0).rgb);
}
float difference(vec2 p, vec2 offset, bool reverse) {
    vec2 shift = offset / fgExtent;
    float cost = 0.0;
    for (int i = 0; i < 5; ++i) {
        vec2 tap = i == 0 ? vec2(0.0) : i == 1 ? vec2(-4.0, 0.0) : i == 2 ? vec2(4.0, 0.0) : i == 3 ? vec2(0.0, -4.0) : vec2(0.0, 4.0);
        vec2 at = p + tap / fgExtent;
        cost += abs(sampleFrame(at, reverse) - sampleFrame(at + shift, !reverse));
    }
    return cost * 0.2;
}
void main() {
    bool reverse = fgReverse != 0;
    float zero = difference(uv, vec2(0.0), reverse);
    vec2 best = vec2(0.0);
    float score = zero;
    for (int level = 0; level < 4; ++level) {
        float stepSize = exp2(float(3 - level));
        vec2 center = best;
        for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) continue;
            vec2 candidate = clamp(center + vec2(x, y) * stepSize, vec2(-31.0), vec2(31.0));
            float cost = difference(uv, candidate, reverse) + 0.00008 * length(candidate);
            if (cost < score) { score = cost; best = candidate; }
        }
    }
    float confidence = (1.0 - smoothstep(0.025, 0.13, score)) * smoothstep(0.01, 0.20, zero - score);
    color = vec4((round(best * 4.0) + 128.0) / 255.0, confidence, 0.0);
}
)FG";

inline constexpr char frameGenResolveFragment[] = R"FG(#version 300 es
precision highp float;
uniform sampler2D previousFrame;
uniform sampler2D currentFrame;
uniform sampler2D forwardFlow;
uniform sampler2D backwardFlow;
uniform vec2 fgExtent;
uniform float fgPhase;
in vec2 uv;
out vec4 color;

vec2 decode(vec4 flow) { return (flow.xy * 255.0 - 128.0) * 0.25; }
void main() {
    vec4 forward = texture(forwardFlow, uv);
    vec4 backward = texture(backwardFlow, uv);
    vec2 oldPosition = uv + fgPhase * decode(forward) / fgExtent;
    vec2 newPosition = uv + (1.0 - fgPhase) * decode(backward) / fgExtent;
    vec4 oldColor = textureLod(previousFrame, clamp(oldPosition, 0.0, 1.0), 0.0);
    vec4 newColor = textureLod(currentFrame, clamp(newPosition, 0.0, 1.0), 0.0);
    float consistency = length(decode(forward) + decode(backward));
    float disagreement = dot(abs(oldColor.rgb - newColor.rgb), vec3(0.25, 0.5, 0.25));
    if (min(forward.z, backward.z) < 0.35 || consistency > 5.0 || disagreement > 0.18) {
        color = vec4(mix(textureLod(previousFrame, uv, 0.0), textureLod(currentFrame, uv, 0.0), fgPhase).rgb, 1.0);
    } else {
        color = vec4(mix(oldColor, newColor, fgPhase).rgb, 1.0);
    }
}
)FG";
}
