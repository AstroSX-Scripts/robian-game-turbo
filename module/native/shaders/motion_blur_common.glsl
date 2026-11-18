vec4 mbAt(vec2 p, bool previous) {
    p = clamp(p, 0.5 / mbExtent, vec2(1.0) - 0.5 / mbExtent);
    return previous ? textureLod(previousFrame, p, 0.0) : textureLod(currentFrame, p, 0.0);
}
float mbDifference(vec3 a, vec3 b) { return dot(abs(a - b), vec3(0.25, 0.5, 0.25)); }
const vec2 mbTaps[9] = vec2[](vec2(0), vec2(-8, 0), vec2(8, 0), vec2(0, -8), vec2(0, 8), vec2(-8, -8), vec2(8, -8), vec2(-8, 8), vec2(8, 8));
float mbCost(vec2 p, vec2 offset, vec3 reference[9]) {
    float cost = 0.0;
    for (int i = 0; i < 9; ++i)
        cost += mbDifference(mbAt(p + (mbTaps[i] + offset) / mbExtent, true).rgb, reference[i]);
    return cost / 9.0;
}
vec4 mbMotion(vec2 p) {
    vec3 reference[9];
    for (int i = 0; i < 9; ++i) reference[i] = mbAt(p + mbTaps[i] / mbExtent, false).rgb;
    vec2 best = vec2(0);
    float zero = mbCost(p, best, reference), cost = zero, score = zero;
    if (zero < 0.0005) return vec4(vec2(128.0 / 255.0), 0.0, 0.0);
    for (int level = 0; level < 5; ++level) {
        float stepSize = exp2(float(4 - level));
        vec2 center = best;
        int count = level == 0 ? 9 : 5;
        for (int i = 1; i < count; ++i) {
            vec2 candidate = clamp(center + mbTaps[i] / 8.0 * stepSize, vec2(-31), vec2(31));
            float error = mbCost(p, candidate, reference);
            float candidateScore = error + 0.00002 * length(candidate);
            if (candidateScore < score) { cost = error; score = candidateScore; best = candidate; }
        }
    }
    float improvement = max(0.0, zero - cost) / max(zero, 0.001);
    float confidence = (1.0 - smoothstep(0.05, 0.20, cost)) * smoothstep(0.03, 0.25, improvement);
    return vec4((best + 128.0) / 255.0, confidence, 0.0);
}
vec3 mbVelocity(vec2 p) {
    ivec2 size = textureSize(flowFrame, 0);
    vec2 point = p * vec2(size) - 0.5;
    ivec2 base = ivec2(floor(point));
    vec2 fraction = fract(point), velocity = vec2(0);
    float weight = 0.0, confidence = 0.0;
    for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) {
        vec4 flow = texelFetch(flowFrame, clamp(base + ivec2(x, y), ivec2(0), size - 1), 0);
        float spatial = (x == 0 ? 1.0 - fraction.x : fraction.x) * (y == 0 ? 1.0 - fraction.y : fraction.y);
        float valid = spatial * flow.z;
        velocity += (flow.xy * 255.0 - 128.0) * valid;
        weight += valid;
        if (spatial > 0.05) confidence = max(confidence, flow.z);
    }
    return vec3(weight > 0.0001 ? velocity / weight : vec2(0), confidence);
}
vec4 mbResolve(vec2 p) {
    vec4 original = mbAt(p, false);
    vec3 flow = mbVelocity(p);
    if (mbDebug > 0.5) {
        if (abs(p.x - 0.5) < 1.0 / mbExtent.x) return vec4(vec3(1), original.a);
        if (p.x < 0.5) return vec4(clamp(vec3(0.5 + flow.xy / 62.0, flow.z), 0.0, 1.0), original.a);
    }
    float change = mbDifference(original.rgb, mbAt(p, true).rgb);
    float amount = mbStrength * flow.z * smoothstep(0.0005, 0.008, change);
    if (amount < 0.01 || length(flow.xy) < 0.75) return original;
    vec3 sum = original.rgb * 2.0;
    for (int i = 1; i <= 4; ++i) {
        vec2 offset = flow.xy * amount * (float(i) / 4.0) / mbExtent;
        sum += mbAt(p + offset, false).rgb + mbAt(p - offset, false).rgb;
    }
    return vec4(sum * 0.1, original.a);
}
