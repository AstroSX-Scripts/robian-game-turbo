vec4 nfAt(vec2 p, bool previous) {
    vec2 halfPixel = 0.5 / nfExtent;
    p = clamp(p, halfPixel, vec2(1.0) - halfPixel);
    return previous ? textureLod(previousFrame, p, 0.0) : textureLod(currentFrame, p, 0.0);
}
vec4 nfBlend(vec2 p) { return mix(nfAt(p, true), nfAt(p, false), 0.5); }
float nfLuma(vec3 color) { return dot(color, vec3(0.25, 0.5, 0.25)); }
float nfAnalyze(vec2 p, bool previous) {
    p = clamp(p, 0.5 / nfExtent, vec2(1.0) - 0.5 / nfExtent);
    return nfLuma(previous ? textureLod(previousFrame, p, 2.0).rgb : textureLod(currentFrame, p, 2.0).rgb);
}
const vec2 nfTaps[5] = vec2[](vec2(0), vec2(-4, 0), vec2(4, 0), vec2(0, -4), vec2(0, 4));
float nfCost(vec2 p, vec2 offset, bool reverse, float reference[5]) {
    float cost = 0.0;
    for (int i = 0; i < 5; ++i)
        cost += abs(nfAnalyze(p + (nfTaps[i] + offset) / nfExtent, !reverse) - reference[i]);
    return cost * 0.2;
}
vec4 nfMotion(vec2 p, bool reverse) {
    float reference[5];
    for (int i = 0; i < 5; ++i) reference[i] = nfAnalyze(p + nfTaps[i] / nfExtent, reverse);
    float zero = nfCost(p, vec2(0), reverse, reference);
    if (zero < 0.002) return vec4(vec2(128.0 / 255.0), 1.0, 0.0);
    vec2 best = vec2(0);
    float cost = zero;
    for (int level = 0; level < 5; ++level) {
        float stepSize = exp2(float(4 - level));
        vec2 center = best;
        for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) continue;
            vec2 offset = clamp(center + vec2(x, y) * stepSize, vec2(-31), vec2(31));
            float candidate = nfCost(p, offset, reverse, reference) + 0.00008 * length(offset);
            if (candidate < cost) { cost = candidate; best = offset; }
        }
    }
    float centerCost = nfCost(p, best, reverse, reference);
    float left = nfCost(p, best - vec2(1, 0), reverse, reference);
    float right = nfCost(p, best + vec2(1, 0), reverse, reference);
    float down = nfCost(p, best - vec2(0, 1), reverse, reference);
    float up = nfCost(p, best + vec2(0, 1), reverse, reference);
    vec2 curvature = vec2(left + right, down + up) - 2.0 * centerCost;
    vec2 refine = clamp(0.5 * vec2(left - right, down - up) / max(curvature, vec2(0.0001)), vec2(-0.5), vec2(0.5));
    best += refine;
    float confidence = 1.0 - smoothstep(0.025, 0.13, centerCost);
    vec2 encoded = clamp(round(best * 4.0) + 128.0, vec2(0), vec2(255)) / 255.0;
    return vec4(encoded, confidence, clamp(centerCost, 0.0, 1.0));
}
vec2 nfDecode(vec4 value) { return (value.xy * 255.0 - 128.0) * 0.25; }
vec4 nfMiddle(vec2 p) {
    vec2 forward = nfDecode(nfFlow(p, false));
    vec2 backward = nfDecode(nfFlow(p, true));
    vec2 oldPosition = p - 0.5 * forward / nfExtent;
    vec2 newPosition = p - 0.5 * backward / nfExtent;
    vec4 oldFlow = nfFlow(oldPosition, false), newFlow = nfFlow(newPosition, true);
    oldPosition = p - 0.5 * nfDecode(oldFlow) / nfExtent;
    newPosition = p - 0.5 * nfDecode(newFlow) / nfExtent;
    vec4 older = nfAt(oldPosition, true), newer = nfAt(newPosition, false);
    float consistency = length(nfDecode(oldFlow) + nfDecode(newFlow));
    float disagreement = dot(abs(older.rgb - newer.rgb), vec3(0.25, 0.5, 0.25));
    if (min(oldFlow.z, newFlow.z) < 0.45 || consistency > 4.0 || disagreement > 0.12)
        return nfAt(p, false);
    return mix(older, newer, 0.5);
}
