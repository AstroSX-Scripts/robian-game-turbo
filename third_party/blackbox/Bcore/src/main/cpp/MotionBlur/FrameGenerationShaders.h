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
    float confidence = (1.0 - smoothstep(0.035, 0.18, cost)) *
                       smoothstep(0.06, 0.40, improvement);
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

vec4 synthesize(vec2 uv, float t, vec2 motionExtent) {
    vec4 unwarpedOld = textureLod(previousFrame, uv, 0.0);
    vec4 unwarpedNew = textureLod(currentFrame, uv, 0.0);
    // The flow is defined on its source endpoint, not the intermediate grid.
    // Two inverse-warp iterations re-evaluate it at the estimated endpoint.
    vec2 oldPos = uv, newPos = uv;
    vec4 f = textureLod(forwardFlow, uv, 0.0);
    vec4 b = textureLod(backwardFlow, uv, 0.0);
    for (int i = 0; i < 2; ++i) {
        oldPos = uv - t * decode(f) / motionExtent;
        newPos = uv - (1.0 - t) * decode(b) / motionExtent;
        f = textureLod(forwardFlow, clamp(oldPos, 0.0, 1.0), 0.0);
        b = textureLod(backwardFlow, clamp(newPos, 0.0, 1.0), 0.0);
    }
    oldPos = uv - t * decode(f) / motionExtent;
    newPos = uv - (1.0 - t) * decode(b) / motionExtent;
    // Preserve unchanged regions (including stationary HUD) rather than
    // blending a sharp endpoint with an older/downscaled history image.
    if (length(decode(f)) < 0.75 && length(decode(b)) < 0.75 &&
        difference(unwarpedOld.rgb, unwarpedNew.rgb) < 0.015)
        return unwarpedNew;
    vec4 oldColor = textureLod(previousFrame, clamp(oldPos, 0.0, 1.0), 0.0);
    vec4 newColor = textureLod(currentFrame, clamp(newPos, 0.0, 1.0), 0.0);
    float oldWeight = inside(oldPos) ? f.z * (1.0 - smoothstep(0.04, 0.18, f.w)) : 0.0;
    float newWeight = inside(newPos) ? b.z * (1.0 - smoothstep(0.04, 0.18, b.w)) : 0.0;
    float consistency = length(decode(f) + decode(b));
    float tolerance = 1.5 + 0.12 * max(length(decode(f)), length(decode(b)));
    float disagreement = difference(oldColor.rgb, newColor.rgb);
    // Consistent estimates interpolate normally. At occlusions or poor
    // correspondence, prefer a reliable endpoint rather than ghosting both.
    if (min(oldWeight, newWeight) > 0.25 && consistency <= tolerance && disagreement < 0.12)
        return mix(oldColor, newColor, t);
    if (max(oldWeight, newWeight) > 0.45)
        return (oldWeight * (1.0 - t) > newWeight * t) ? oldColor : newColor;
    return t < 0.5 ? unwarpedOld : unwarpedNew;
}

void main() { color=synthesize(uv,fgPhase,fgExtent); }
)FG";
}
