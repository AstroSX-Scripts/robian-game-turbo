#pragma once
// Occlusion, splatting of blocks to phase t and resolving their claims.
// GLSL conventions: see framegen/shaders.h.

namespace framegen::shaders {

// Occluded blocks have no true match, so block matching returns an arbitrary
// look-alike. A block whose vector the other direction does not confirm
// (forward/backward check at its destination) takes the confirmed vector of
// a 5x5 neighbour that is closest to the camera model (or, without one, the
// dominant motion): content that gets covered or uncovered is background.
// With no confirmed neighbour (content entering or leaving at a screen edge
// of a turning camera) it takes the camera model itself. It keeps a low
// confidence so the covering object wins the splat. z = 0 forward, z = 1
// backward.
inline constexpr const char* kOcclusion = R"(
precision highp float;
precision highp int;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
uniform highp sampler2D uFlowF;
uniform highp sampler2D uFlowB;
uniform highp sampler2D uStats;
layout(rgba16f, binding = 0) writeonly uniform highp image2D uOutF;
layout(rgba16f, binding = 1) writeonly uniform highp image2D uOutB;
uniform ivec2 uGrid;
uniform float uFilledCost;
uniform int uHardware;  // the vectors are from the GPU's motion engine

vec4 own(bool forward, ivec2 p) {
    return forward ? texelFetch(uFlowF, p, 0) : texelFetch(uFlowB, p, 0);
}
vec2 opposite(bool forward, ivec2 p) {
    return forward ? -texelFetch(uFlowB, p, 0).xy : -texelFetch(uFlowF, p, 0).xy;
}
// A hardware vector whose block matches this well (0..255) stays without the other direction: on the
// corners of a turning shape there is no way back, and the background's motion there showed the old
// and the new picture of the shape through each other. Set higher, covered background keeps chance matches.
const float kHardwareExact = 1.0;

bool confirmed(bool forward, ivec2 block, vec2 v) {
    if (uHardware != 0) {
        // The hardware sees what turns, and there the vectors change from block to block: the one
        // back lies between the four blocks nearest to where |v| ends.
        vec2 at = vec2(block) + v / 8.0;
        ivec2 base = ivec2(floor(at));
        for (int i = 0; i < 4; ++i) {
            ivec2 q = clamp(base + ivec2(i & 1, i >> 1), ivec2(0), uGrid - 1);
            if (length(opposite(forward, q) - v) <= 1.0 + 0.25 * length(v)) return true;
        }
        return false;
    }
    ivec2 destination = clamp(ivec2(floor((vec2(block) * 8.0 + 4.0 + v) / 8.0)), ivec2(0), uGrid - 1);
    return length(opposite(forward, destination) - v) <= 1.0 + 0.125 * length(v);
}

void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= uGrid.x || p.y >= uGrid.y) return;
    bool forward = gl_GlobalInvocationID.z == 0u;
    vec4 flow = own(forward, p);
    if (!confirmed(forward, p, flow.xy) && (uHardware == 0 || flow.z > kHardwareExact)) {
        vec2 centre = (vec2(p) * 8.0 + 4.0) * 2.0;
        bool haveCamera = cameraValid();
        vec2 camFull = haveCamera ? (forward ? cameraForward(centre) : cameraBackward(centre)) : vec2(0.0);
        vec2 dominant = haveCamera ? 0.5 * camFull
                                   : texelFetch(uStats, ivec2(0), 0).yz * (forward ? 1.0 : -1.0);
        float closest = 1e9;
        for (int i = 0; i < 25; ++i) {
            if (i == 12) continue;
            ivec2 q = clamp(p + ivec2(i % 5 - 2, i / 5 - 2), ivec2(0), uGrid - 1);
            vec2 u = own(forward, q).xy;
            if (!confirmed(forward, q, u)) continue;
            float d = length(u - dominant);
            if (d < closest) {
                closest = d;
                flow = vec4(u, max(flow.z, uFilledCost), flow.w);
            }
        }
        // With no confirmed neighbour, keep the camera model only for content
        // entering or leaving at a screen edge: there the block's own vector is
        // an unreliable look-alike. Away from the edges (a moving object that
        // covers another) forcing the background motion is wrong, so leave the
        // block's own vector alone.
        if (closest > 1e8 && haveCamera) {
            float margin = length(camFull) + 8.0;
            bool atEdge = centre.x < margin || centre.y < margin ||
                          centre.x > uCameraSize.x - margin || centre.y > uCameraSize.y - margin;
            if (atEdge) flow = vec4(dominant, max(flow.z, uFilledCost), flow.w);
        }
    }
    if (forward) imageStore(uOutF, p, flow);
    else imageStore(uOutB, p, flow);
}
)";

inline constexpr const char* kClear = R"(
precision highp int;
layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;
layout(std430, binding = 0) writeonly buffer ForwardKeys { uint forwardKeys[]; };
layout(std430, binding = 1) writeonly buffer BackwardKeys { uint backwardKeys[]; };
uniform int uCount;

void main() {
    int i = int(gl_GlobalInvocationID.x);
    if (i >= uCount) return;
    forwardKeys[i] = 0u;
    backwardKeys[i] = 0u;
}
)";

// Moves every L0 block along its vector to phase t (z = 0 forward flow from
// the previous frame, z = 1 backward flow from the current frame) and claims
// the up to four cells its footprint overlaps. The key keeps the block with
// the best match quality times overlap; the low 20 bits store the block.
inline constexpr const char* kSplat = R"(
precision highp float;
precision highp int;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(std430, binding = 0) buffer ForwardKeys { uint forwardKeys[]; };
layout(std430, binding = 1) buffer BackwardKeys { uint backwardKeys[]; };
uniform highp sampler2D uFlowF;
uniform highp sampler2D uFlowB;
uniform ivec2 uGrid;
uniform float uT;
uniform float uCell;
uniform float uConfidenceScale;

void main() {
    ivec2 block = ivec2(gl_GlobalInvocationID.xy);
    if (block.x >= uGrid.x || block.y >= uGrid.y) return;
    bool forward = gl_GlobalInvocationID.z == 0u;
    vec4 flow = forward ? texelFetch(uFlowF, block, 0) : texelFetch(uFlowB, block, 0);
    vec2 motion = flow.xy * 2.0;
    vec2 destination = (vec2(block) + 0.5) * uCell + (forward ? uT : 1.0 - uT) * motion;
    float confidence = clamp(1.0 - flow.z * uConfidenceScale, 0.0, 1.0);
    vec2 cell = destination / uCell - 0.5;
    ivec2 base = ivec2(floor(cell));
    vec2 f = cell - vec2(base);
    uint id = uint(block.y * uGrid.x + block.x) + 1u;
    for (int j = 0; j < 4; ++j) {
        ivec2 o = ivec2(j & 1, j >> 1);
        ivec2 c = base + o;
        if (c.x < 0 || c.y < 0 || c.x >= uGrid.x || c.y >= uGrid.y) continue;
        float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
        if (w < 0.01) continue;
        uint priority = uint(clamp(confidence * (0.25 + 0.75 * w), 0.0, 1.0) * 4095.0 + 0.5);
        uint key = (priority << 20) | id;
        int i = c.y * uGrid.x + c.x;
        if (forward) atomicMax(forwardKeys[i], key);
        else atomicMax(backwardKeys[i], key);
    }
}
)";

// Turns the claimed keys into two motion fields at phase t. Unclaimed cells
// borrow the best claim of their 3x3 neighbourhood at half confidence.
inline constexpr const char* kResolve = R"(
precision highp float;
precision highp int;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(std430, binding = 0) readonly buffer ForwardKeys { uint forwardKeys[]; };
layout(std430, binding = 1) readonly buffer BackwardKeys { uint backwardKeys[]; };
uniform highp sampler2D uFlowF;
uniform highp sampler2D uFlowB;
layout(rgba16f, binding = 0) writeonly uniform highp image2D uFieldF;
layout(rgba16f, binding = 1) writeonly uniform highp image2D uFieldB;
uniform ivec2 uGrid;

uint keyAt(bool forward, ivec2 p) {
    int i = p.y * uGrid.x + p.x;
    return forward ? forwardKeys[i] : backwardKeys[i];
}

void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= uGrid.x || p.y >= uGrid.y) return;
    bool forward = gl_GlobalInvocationID.z == 0u;
    uint key = keyAt(forward, p);
    float scale = 1.0;
    if (key == 0u) {
        scale = 0.5;
        for (int i = 0; i < 9; ++i) {
            ivec2 q = p + ivec2(i % 3 - 1, i / 3 - 1);
            if (q.x < 0 || q.y < 0 || q.x >= uGrid.x || q.y >= uGrid.y) continue;
            key = max(key, keyAt(forward, q));
        }
    }
    vec4 field = vec4(0.0);
    if (key != 0u) {
        int source = int(key & 0xFFFFFu) - 1;
        ivec2 block = ivec2(source % uGrid.x, source / uGrid.x);
        vec2 motion = forward ? texelFetch(uFlowF, block, 0).xy : -texelFetch(uFlowB, block, 0).xy;
        field = vec4(motion * 2.0, scale * float(key >> 20) / 4095.0, 1.0);
    }
    if (forward) imageStore(uFieldF, p, field);
    else imageStore(uFieldB, p, field);
}
)";

}  // namespace framegen::shaders
