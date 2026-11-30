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

float difference(vec3 a, vec3 b) {
    vec3 d = abs(a - b);
    return dot(d, vec3(0.25, 0.5, 0.25));
}
bool inside(vec2 p) {
    return all(greaterThanEqual(p, vec2(0.0))) && all(lessThanEqual(p, vec2(1.0)));
}
const vec2 taps[5] = vec2[](vec2(0), vec2(-4,0), vec2(4,0), vec2(0,-4), vec2(0,4));
float patchCost(sampler2D target, vec2 p, vec2 offset, vec2 invExtent, vec3 reference[5]) {
    if (!inside(p + offset * invExtent)) return 1.0;
    float error = 0.0;
    for (int i = 0; i < 5; ++i) {
        vec2 at = clamp(p + (taps[i] + offset) * invExtent, 0.5 * invExtent, 1.0 - 0.5 * invExtent);
        error += difference(reference[i], textureLod(target, at, 0.0).rgb);
    }
    return error * 0.2;
}
vec4 estimate(sampler2D source, sampler2D target, vec2 p, vec2 extent) {
    vec2 invExtent = 1.0 / extent;
    vec3 reference[5];
    for (int i = 0; i < 5; ++i)
        reference[i] = textureLod(source, clamp(p + taps[i] * invExtent, 0.5 * invExtent, 1.0 - 0.5 * invExtent), 0.0).rgb;
    vec2 best = vec2(0);
    float zero = patchCost(target, p, best, invExtent, reference);
    // A matching stationary patch is valid, not a failed motion estimate.
    if (zero < 0.008) return vec4(vec2(128.0 / 255.0), 1.0, zero);
    float cost = zero;
    float score = zero;
    for (int level = 0; level < 7; ++level) {
        float stepSize = exp2(float(5 - level));
        vec2 center = best;
        for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) continue;
            vec2 candidate = clamp(center + vec2(x,y) * stepSize, vec2(-63), vec2(63));
            float error = patchCost(target, p, candidate, invExtent, reference);
            float ranked = error + 0.00008 * length(candidate);
            if (ranked < score) { best = candidate; cost = error; score = ranked; }
        }
        if (cost < 0.003) break;
    }
    float improvement = max(0.0, zero - cost) / max(zero, 0.008);
    // Flat/low-texture blocks admit many equally plausible offsets.
    // Do not let them confidently drag neighboring geometry.
    float textureVariation = 0.0;
    for (int i = 1; i < 5; ++i)
        textureVariation = max(textureVariation, difference(reference[0], reference[i]));
    float confidence = (1.0 - smoothstep(0.025, 0.12, cost)) *
                       smoothstep(0.12, 0.55, improvement) *
                       smoothstep(0.015, 0.07, textureVariation);
    // Independent vector and confidence; half-pixel precision, +/-63 pixels.
    return vec4((round(best * 2.0) + 128.0) / 255.0, confidence, clamp(cost, 0.0, 1.0));
}

void main() {
    if (fgReverse == 0) color=estimate(previousFrame,currentFrame,uv,fgExtent);
    else color=estimate(currentFrame,previousFrame,uv,fgExtent);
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

float difference(vec3 a, vec3 b) {
    return dot(abs(a - b), vec3(0.25, 0.5, 0.25));
}
bool inside(vec2 p) {
    return all(greaterThanEqual(p, vec2(0.0))) && all(lessThanEqual(p, vec2(1.0)));
}
vec2 decode(vec4 flow) { return (flow.xy * 255.0 - 128.0) * 0.5; }

// Reject ambiguous matches before moving any image pixels. In particular,
// a single confident block is not enough to warp an occluded region.
bool reliable(vec4 flow) {
    return flow.z >= 0.60 && flow.w <= 0.065;
}
bool closedPair(vec4 a, vec4 b) {
    return reliable(a) && reliable(b) &&
           length(decode(a) + decode(b)) <= 1.25 + 0.06 * max(length(decode(a)), length(decode(b)));
}
vec4 synthesize(vec2 uv, float t, vec2 motionExtent) {
    vec4 unwarpedOld = textureLod(previousFrame, uv, 0.0);
    vec4 unwarpedNew = textureLod(currentFrame, uv, 0.0);
    vec4 fallback = t < 0.5 ? unwarpedOld : unwarpedNew;
    // Protect stable image content and HUD, even when adjacent blocks move.
    if (difference(unwarpedOld.rgb, unwarpedNew.rgb) < 0.012)
        return unwarpedNew;
    vec4 f = textureLod(forwardFlow, uv, 0.0);
    vec4 b = textureLod(backwardFlow, uv, 0.0);
    if (!reliable(f) || !reliable(b)) return fallback;
    vec2 oldPos = uv - t * decode(f) / motionExtent;
    vec2 newPos = uv - (1.0 - t) * decode(b) / motionExtent;
    if (!inside(oldPos) || !inside(newPos)) return fallback;
    // One bounded inverse refinement; reject divergent refinements.
    f = textureLod(forwardFlow, oldPos, 0.0);
    b = textureLod(backwardFlow, newPos, 0.0);
    if (!closedPair(f, b)) return fallback;
    vec2 nextOld = uv - t * decode(f) / motionExtent;
    vec2 nextNew = uv - (1.0 - t) * decode(b) / motionExtent;
    if (!inside(nextOld) || !inside(nextNew) ||
        length((nextOld-oldPos)*motionExtent) > 2.0 ||
        length((nextNew-newPos)*motionExtent) > 2.0) return fallback;
    oldPos = nextOld;
    newPos = nextNew;
    vec2 forwardEnd = oldPos + decode(f) / motionExtent;
    vec2 backwardEnd = newPos + decode(b) / motionExtent;
    if (!inside(forwardEnd) || !inside(backwardEnd)) return fallback;
    if (!closedPair(f, textureLod(backwardFlow, forwardEnd, 0.0)) ||
        !closedPair(b, textureLod(forwardFlow, backwardEnd, 0.0))) return fallback;
    // Cap displacement in output pixels, not in downscaled history pixels.
    // Large or uncertain camera pans retain the real endpoint rather than
    // bending buildings and roads with unverified block motion.
    vec2 outputScale = motionExtent / motionExtent;
    if (max(length(decode(f)*outputScale), length(decode(b)*outputScale)) > 48.0)
        return fallback;
    vec4 oldColor = textureLod(previousFrame, oldPos, 0.0);
    vec4 newColor = textureLod(currentFrame, newPos, 0.0);
    if (difference(oldColor.rgb, newColor.rgb) > 0.065) return fallback;
    return mix(oldColor, newColor, t);
}

void main() { color=synthesize(uv,fgPhase,fgExtent); }
)FG";
}
