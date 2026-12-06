#pragma once
// GLSL sources for Frame Generation v2. Each compute source is prefixed with
// "#version 310 es" and its defines at compile time (see Interpolator.cpp).
//
// Conventions shared by every pass:
//  * Internal textures store the image top row first (row 0 = top), which is
//    how AHardwareBuffer memory is laid out for both GLES and Vulkan games.
//    Only the passes that draw to the window flip Y.
//  * L0 is the half-resolution luma level. Flow at level l is per 8x8 block
//    of that level, in level-l pixels: xy = motion, z = mean absolute
//    difference of the best match (0..255 scale).
//  * Forward flow maps a block of the previous frame to the current frame,
//    backward flow maps a block of the current frame to the previous frame.
//  * Interpolated motion v always points from the previous to the current
//    frame (full-resolution pixels): pixel x at phase t samples previous at
//    x - t*v and current at x + (1-t)*v.

namespace fgv2::shaders {

inline constexpr const char* kVertex = R"(#version 300 es
layout(location = 0) in vec2 aPosition;
void main() { gl_Position = vec4(aPosition, 0.0, 1.0); }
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

// Half-resolution luma: one bilinear tap at the shared corner of each 2x2
// quad is the box average of the quad.
inline constexpr const char* kLuma = R"(#version 300 es
precision mediump float;
uniform sampler2D uSource;
uniform highp vec2 uScale;
out vec4 oLuma;
void main() {
    vec3 color = texture(uSource, gl_FragCoord.xy * uScale).rgb;
    oLuma = vec4(dot(color, vec3(0.299, 0.587, 0.114)));
}
)";

inline constexpr const char* kDownsample = R"(#version 300 es
precision mediump float;
uniform sampler2D uSource;
uniform highp vec2 uScale;
out vec4 oLuma;
void main() { oLuma = vec4(texture(uSource, gl_FragCoord.xy * uScale).r); }
)";

// Presents a real frame.
inline constexpr const char* kBlit = R"(#version 300 es
precision mediump float;
uniform sampler2D uSource;
uniform highp vec2 uInvOutput;
out vec4 oColor;
void main() {
    highp vec2 uv = gl_FragCoord.xy * uInvOutput;
    uv.y = 1.0 - uv.y;
    oColor = vec4(texture(uSource, uv).rgb, 1.0);
}
)";

// Block matching for one pyramid level, one 8x8 work group per 8x8 block.
// Without PREDICT (coarsest level) it searches +-RADIUS around zero. With
// PREDICT it first scores the upscaled parent vector, the two parent
// neighbours closest to this block, their diagonal and zero, then searches
// +-RADIUS around the winner. The search window is staged in shared memory
// so every SAD reads shared memory only. A small penalty on the distance to
// the parent prediction keeps vectors coherent in flat areas. On L0 the
// minimum is refined to sub-pixel precision with a parabola fit.
inline constexpr const char* kFlow = R"(
precision highp float;
precision highp int;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
uniform highp sampler2D uSource;
uniform highp sampler2D uTarget;
uniform highp sampler2D uCoarse;
layout(rgba16f, binding = 0) writeonly uniform highp image2D uFlow;
uniform ivec2 uSize;
uniform ivec2 uCoarseGrid;
uniform int uSubpixel;
uniform float uLambda;

const int WIN = 8 + 2 * RADIUS;
const int SPAN = 2 * RADIUS + 1;
const int POSITIONS = SPAN * SPAN;

shared int sBlock[64];
shared int sWindow[WIN * WIN];
shared int sCost[POSITIONS];
shared int sCandidate[5];
shared ivec2 sCenter;
shared ivec2 sPrediction;

int lumaSource(ivec2 p) {
    return int(texelFetch(uSource, clamp(p, ivec2(0), uSize - 1), 0).r * 255.0 + 0.5);
}
int lumaTarget(ivec2 p) {
    return int(texelFetch(uTarget, clamp(p, ivec2(0), uSize - 1), 0).r * 255.0 + 0.5);
}
#ifdef PREDICT
ivec2 coarse(ivec2 p) {
    vec2 v = texelFetch(uCoarse, clamp(p, ivec2(0), uCoarseGrid - 1), 0).xy * 2.0;
    return ivec2(floor(v + 0.5));
}
#endif

void main() {
    ivec2 block = ivec2(gl_WorkGroupID.xy);
    ivec2 local = ivec2(gl_LocalInvocationID.xy);
    int index = int(gl_LocalInvocationIndex);
    ivec2 origin = block * 8;
    int own = lumaSource(origin + local);
    sBlock[index] = own;
#ifdef PREDICT
    ivec2 parent = block / 2;
    ivec2 side = (block - parent * 2) * 2 - 1;
    ivec2 candidates[5];
    candidates[0] = coarse(parent);
    candidates[1] = coarse(parent + ivec2(side.x, 0));
    candidates[2] = coarse(parent + ivec2(0, side.y));
    candidates[3] = coarse(parent + side);
    candidates[4] = ivec2(0);
    if (index < 5) sCandidate[index] = 0;
    memoryBarrierShared();
    barrier();
    for (int k = 0; k < 5; ++k)
        atomicAdd(sCandidate[k], abs(own - lumaTarget(origin + local + candidates[k])));
    memoryBarrierShared();
    barrier();
    if (index == 0) {
        int best = 0;
        int bestCost = 0x7fffffff;
        for (int k = 0; k < 5; ++k) {
            ivec2 delta = abs(candidates[k] - candidates[0]);
            int cost = sCandidate[k] + int(uLambda * float(delta.x + delta.y));
            if (cost < bestCost) { bestCost = cost; best = k; }
        }
        sCenter = candidates[best];
        sPrediction = candidates[0];
    }
#else
    if (index == 0) {
        sCenter = ivec2(0);
        sPrediction = ivec2(0);
    }
#endif
    memoryBarrierShared();
    barrier();
    ivec2 center = sCenter;
    ivec2 windowOrigin = origin + center - RADIUS;
    for (int i = index; i < WIN * WIN; i += 64)
        sWindow[i] = lumaTarget(windowOrigin + ivec2(i % WIN, i / WIN));
    memoryBarrierShared();
    barrier();
    for (int i = index; i < POSITIONS; i += 64) {
        ivec2 offset = ivec2(i % SPAN, i / SPAN);
        int sad = 0;
        for (int y = 0; y < 8; ++y) {
            int row = (y + offset.y) * WIN + offset.x;
            for (int x = 0; x < 8; ++x) sad += abs(sBlock[y * 8 + x] - sWindow[row + x]);
        }
        sCost[i] = sad;
    }
    memoryBarrierShared();
    barrier();
    if (index == 0) {
        ivec2 prediction = sPrediction;
        int best = (POSITIONS - 1) / 2;
        int bestScore = 0x7fffffff;
        for (int i = 0; i < POSITIONS; ++i) {
            ivec2 delta = abs(center + ivec2(i % SPAN, i / SPAN) - RADIUS - prediction);
            int score = sCost[i] + int(uLambda * float(delta.x + delta.y));
            if (score < bestScore) { bestScore = score; best = i; }
        }
        ivec2 offset = ivec2(best % SPAN, best / SPAN);
        vec2 motion = vec2(center + offset - RADIUS);
        if (uSubpixel != 0) {
            if (offset.x > 0 && offset.x < SPAN - 1) {
                float a = float(sCost[best - 1]);
                float b = float(sCost[best]);
                float c = float(sCost[best + 1]);
                float d = a - 2.0 * b + c;
                if (d > 0.0) motion.x += clamp(0.5 * (a - c) / d, -0.5, 0.5);
            }
            if (offset.y > 0 && offset.y < SPAN - 1) {
                float a = float(sCost[best - SPAN]);
                float b = float(sCost[best]);
                float c = float(sCost[best + SPAN]);
                float d = a - 2.0 * b + c;
                if (d > 0.0) motion.y += clamp(0.5 * (a - c) / d, -0.5, 0.5);
            }
        }
        imageStore(uFlow, block, vec4(motion, float(sCost[best]) / 64.0, 1.0));
    }
}
)";

// 3x3 vector median: removes isolated wrong vectors, keeps motion edges.
inline constexpr const char* kMedian = R"(
precision highp float;
precision highp int;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
uniform highp sampler2D uFlow;
layout(rgba16f, binding = 0) writeonly uniform highp image2D uOutput;
uniform ivec2 uGrid;

void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= uGrid.x || p.y >= uGrid.y) return;
    vec2 v[9];
    for (int i = 0; i < 9; ++i)
        v[i] = texelFetch(uFlow, clamp(p + ivec2(i % 3 - 1, i / 3 - 1), ivec2(0), uGrid - 1), 0).xy;
    int best = 4;
    float bestDistance = 0.0;
    for (int j = 0; j < 9; ++j) { vec2 e = abs(v[4] - v[j]); bestDistance += e.x + e.y; }
    for (int i = 0; i < 9; ++i) {
        if (i == 4) continue;
        float distance = 0.0;
        for (int j = 0; j < 9; ++j) { vec2 e = abs(v[i] - v[j]); distance += e.x + e.y; }
        if (distance < bestDistance) { bestDistance = distance; best = i; }
    }
    vec4 own = texelFetch(uFlow, p, 0);
    imageStore(uOutput, p, vec4(v[best], own.zw));
}
)";

// Frame statistics, one work group: r = scene change (most blocks found no
// good match in either direction), gb = dominant motion of the forward flow
// (vector median of 256 blocks sampled on a grid; in games the camera's
// motion, i.e. the background layer), a = fraction of blocks without a good
// match (fast motion beyond what the flow tracks).
inline constexpr const char* kStats = R"(
precision highp float;
precision highp int;
layout(local_size_x = 256, local_size_y = 1, local_size_z = 1) in;
uniform highp sampler2D uFlowF;
uniform highp sampler2D uFlowB;
layout(rgba32f, binding = 0) writeonly uniform highp image2D uStats;
uniform ivec2 uGrid;
uniform float uThreshold;
uniform float uFraction;
shared uint sBad;
shared uint sBest;
shared vec2 sSample[256];

void main() {
    int index = int(gl_LocalInvocationIndex);
    if (index == 0) {
        sBad = 0u;
        sBest = 0xffffffffu;
    }
    ivec2 probe = clamp(ivec2((vec2(index % 16, index / 16) + 0.5) * vec2(uGrid) / 16.0), ivec2(0), uGrid - 1);
    sSample[index] = texelFetch(uFlowF, probe, 0).xy;
    memoryBarrierShared();
    barrier();
    int count = uGrid.x * uGrid.y;
    uint bad = 0u;
    for (int i = index; i < count; i += 256) {
        ivec2 p = ivec2(i % uGrid.x, i / uGrid.x);
        float cost = min(texelFetch(uFlowF, p, 0).z, texelFetch(uFlowB, p, 0).z);
        if (cost > uThreshold) bad += 1u;
    }
    atomicAdd(sBad, bad);
    vec2 own = sSample[index];
    float distance = 0.0;
    for (int j = 0; j < 256; ++j) {
        vec2 d = abs(own - sSample[j]);
        distance += d.x + d.y;
    }
    atomicMin(sBest, (uint(min(distance, 16000000.0)) << 8) | uint(index));
    memoryBarrierShared();
    barrier();
    if (index == 0) {
        vec2 dominant = sSample[int(sBest & 255u)];
        float bad = float(sBad) / float(max(count, 1));
        float cut = bad > uFraction ? 1.0 : 0.0;
        imageStore(uStats, ivec2(0), vec4(cut, dominant, bad));
    }
}
)";

// Occluded blocks have no true match, so block matching returns an arbitrary
// look-alike. A block whose vector the other direction does not confirm
// (forward/backward check at its destination) takes the confirmed vector of
// a 5x5 neighbour that is closest to the dominant motion: content that gets
// covered or uncovered is background. It keeps a low confidence so the
// covering object wins the splat. z = 0 forward, z = 1 backward.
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

vec4 own(bool forward, ivec2 p) {
    return forward ? texelFetch(uFlowF, p, 0) : texelFetch(uFlowB, p, 0);
}
vec2 opposite(bool forward, ivec2 p) {
    return forward ? -texelFetch(uFlowB, p, 0).xy : -texelFetch(uFlowF, p, 0).xy;
}
bool confirmed(bool forward, ivec2 block, vec2 v) {
    ivec2 destination = clamp(ivec2(floor((vec2(block) * 8.0 + 4.0 + v) / 8.0)), ivec2(0), uGrid - 1);
    return length(opposite(forward, destination) - v) <= 1.0 + 0.125 * length(v);
}

void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= uGrid.x || p.y >= uGrid.y) return;
    bool forward = gl_GlobalInvocationID.z == 0u;
    vec4 flow = own(forward, p);
    if (!confirmed(forward, p, flow.xy)) {
        vec2 dominant = texelFetch(uStats, ivec2(0), 0).yz * (forward ? 1.0 : -1.0);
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

// Once per real frame: a 16x16 tile whose half-resolution luma did not
// change between the two frames (HUD, menus, static scenery) is marked still
// (r = 1). Its in-between pixels are a plain blend and skip every other pass.
// One 8x8 group per tile (its 8x8 half-resolution luma texels). A change the
// luma misses is below about 2/255 per pixel, and a blend shows it correctly.
inline constexpr const char* kStaticTiles = R"(
precision highp float;
precision highp int;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
uniform highp sampler2D uPrevLuma;
uniform highp sampler2D uCurLuma;
layout(r32f, binding = 0) writeonly uniform highp image2D uStatic;
uniform ivec2 uSize;
shared uint sMoved;

void main() {
    if (gl_LocalInvocationIndex == 0u) sMoved = 0u;
    memoryBarrierShared();
    barrier();
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x < uSize.x && p.y < uSize.y &&
        abs(texelFetch(uCurLuma, p, 0).r - texelFetch(uPrevLuma, p, 0).r) > 0.5 / 255.0) {
        atomicOr(sMoved, 1u);
    }
    memoryBarrierShared();
    barrier();
    if (gl_LocalInvocationIndex == 0u)
        imageStore(uStatic, ivec2(gl_WorkGroupID.xy), vec4(sMoved == 0u ? 1.0 : 0.0));
}
)";

// Per in-between frame, per 16x16 tile: r = 0 still, 1 uniform motion (both
// fields agree over the tile and its 8 neighbours; gb = that motion), 2
// complex (motion boundaries, occlusion, disagreement). Only complex tiles
// get the full per-block candidate search.
inline constexpr const char* kClassify = R"(
precision highp float;
precision highp int;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
uniform highp sampler2D uFieldF;
uniform highp sampler2D uFieldB;
uniform highp sampler2D uStatic;
layout(rgba16f, binding = 0) writeonly uniform highp image2D uTiles;
uniform ivec2 uGrid;
uniform float uTolerance;

void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= uGrid.x || p.y >= uGrid.y) return;
    vec4 tile = vec4(2.0, 0.0, 0.0, 1.0);
    if (texelFetch(uStatic, p, 0).r > 0.5) {
        tile = vec4(0.0, 0.0, 0.0, 1.0);
    } else {
        vec4 f = texelFetch(uFieldF, p, 0);
        vec4 b = texelFetch(uFieldB, p, 0);
        bool uniformMotion = f.w > 0.5 && b.w > 0.5 && f.z > 0.05 && b.z > 0.05 &&
                             distance(f.xy, b.xy) <= uTolerance;
        for (int i = 0; i < 9 && uniformMotion; ++i) {
            if (i == 4) continue;
            ivec2 q = clamp(p + ivec2(i % 3 - 1, i / 3 - 1), ivec2(0), uGrid - 1);
            vec4 nf = texelFetch(uFieldF, q, 0);
            vec4 nb = texelFetch(uFieldB, q, 0);
            uniformMotion = nf.w > 0.5 && nb.w > 0.5 &&
                            distance(nf.xy, f.xy) <= uTolerance && distance(nb.xy, f.xy) <= uTolerance;
        }
        if (uniformMotion) tile = vec4(1.0, 0.5 * (f.xy + b.xy), 1.0);
    }
    imageStore(uTiles, p, tile);
}
)";

// Per in-between frame, per 4x4-pixel block (1/16 of the pixels): the motion
// decision. Blocks in still or uniform tiles take the tile's answer. Blocks in
// complex tiles score the candidates at the block centre against the luma of
// both frames:
//  * both fields at the cell, the most different vector of each field in the
//    3x3 cells around it (near a motion boundary, the motion of the other
//    side), zero, and both fields blended over the four nearest cells
//    (overlapped block motion compensation: no 16-pixel block edges).
//  * When even the best candidate disagrees, the block is being covered or
//    uncovered: forward/backward consistency at both endpoints finds the
//    candidate exactly one frame's flow confirms, and that frame alone is
//    used. A block no candidate explains takes the nearer frame alone.
// Output: xy = motion in source pixels, z = 0 blend, 1 previous frame only,
// 2 current frame only, w = 1.
inline constexpr const char* kDecide = R"(
precision highp float;
precision highp int;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
uniform highp sampler2D uPrevLuma;
uniform highp sampler2D uCurLuma;
uniform highp sampler2D uFieldF;
uniform highp sampler2D uFieldB;
uniform highp sampler2D uFlowF;
uniform highp sampler2D uFlowB;
uniform highp sampler2D uTiles;
layout(rgba16f, binding = 0) writeonly uniform highp image2D uBlocks;
uniform vec2 uInvSource;
uniform ivec2 uGrid;
uniform ivec2 uBlockGrid;
uniform float uCell;
uniform float uBlock;
uniform float uT;

// Sum of three luma differences above which no candidate explains the block.
const float kOcclusionError = 0.08;

float matchError(vec2 x, vec2 v) {
    vec2 p = (x - uT * v) * uInvSource;
    vec2 c = (x + (1.0 - uT) * v) * uInvSource;
    vec2 a = vec2(2.5, 1.0) * uInvSource;
    vec2 b = vec2(-1.0, 2.5) * uInvSource;
    return abs(textureLod(uPrevLuma, p, 0.0).r - textureLod(uCurLuma, c, 0.0).r)
         + abs(textureLod(uPrevLuma, p + a, 0.0).r - textureLod(uCurLuma, c + a, 0.0).r)
         + abs(textureLod(uPrevLuma, p + b, 0.0).r - textureLod(uCurLuma, c + b, 0.0).r);
}

ivec2 cellOf(vec2 position) {
    return clamp(ivec2(floor(position / uCell)), ivec2(0), uGrid - 1);
}

vec4 blended(highp sampler2D field, vec2 x) {
    vec2 cell = x / uCell - 0.5;
    ivec2 base = ivec2(floor(cell));
    vec2 f = cell - vec2(base);
    vec4 sum = vec4(0.0);
    float weight = 0.0;
    for (int j = 0; j < 4; ++j) {
        ivec2 o = ivec2(j & 1, j >> 1);
        vec4 v = texelFetch(field, clamp(base + o, ivec2(0), uGrid - 1), 0);
        float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y) * v.w;
        sum += v * w;
        weight += w;
    }
    return weight > 0.001 ? vec4(sum.xyz / weight, 1.0) : vec4(0.0);
}

void main() {
    ivec2 block = ivec2(gl_GlobalInvocationID.xy);
    if (block.x >= uBlockGrid.x || block.y >= uBlockGrid.y) return;
    vec2 x = (vec2(block) + 0.5) * uBlock;
    ivec2 n0 = cellOf(x);
    vec4 tile = texelFetch(uTiles, n0, 0);
    if (tile.r < 1.5) {
        imageStore(uBlocks, block, vec4(tile.r > 0.5 ? tile.gb : vec2(0.0), 0.0, 1.0));
        return;
    }
    vec4 candidates[6];
    candidates[0] = texelFetch(uFieldF, n0, 0);
    candidates[1] = texelFetch(uFieldB, n0, 0);
    candidates[2] = vec4(0.0);
    candidates[3] = vec4(0.0);
    candidates[4] = blended(uFieldF, x);
    candidates[5] = blended(uFieldB, x);
    if (candidates[0].w > 0.5 && distance(candidates[4].xy, candidates[0].xy) < 0.5) candidates[4].w = 0.0;
    if (candidates[1].w > 0.5 && distance(candidates[5].xy, candidates[1].xy) < 0.5) candidates[5].w = 0.0;
    float spreadF = 0.25, spreadB = 0.25;
    for (int i = 0; i < 9; ++i) {
        if (i == 4) continue;
        ivec2 q = clamp(n0 + ivec2(i % 3 - 1, i / 3 - 1), ivec2(0), uGrid - 1);
        vec4 f = texelFetch(uFieldF, q, 0);
        vec4 b = texelFetch(uFieldB, q, 0);
        vec2 df = f.xy - candidates[0].xy;
        vec2 db = b.xy - candidates[1].xy;
        if (f.w > 0.5 && dot(df, df) > spreadF) { spreadF = dot(df, df); candidates[2] = f; }
        if (b.w > 0.5 && dot(db, db) > spreadB) { spreadB = dot(db, db); candidates[3] = b; }
    }
    vec2 best = vec2(0.0);
    float bestError = matchError(x, best) - 0.005;
    for (int i = 0; i < 6; ++i) {
        if (candidates[i].w < 0.5) continue;
        float e = matchError(x, candidates[i].xy) + 0.04 * (1.0 - candidates[i].z) + (i == 2 || i == 3 ? 0.01 : 0.0);
        if (e < bestError) { bestError = e; best = candidates[i].xy; }
    }
    float side = 0.0;
    if (bestError > kOcclusionError) {
        side = uT < 0.5 ? 1.0 : 2.0;
        float oneSided = 1e9;
        for (int i = 0; i < 6; ++i) {
            if (candidates[i].w < 0.5) continue;
            vec2 v = candidates[i].xy;
            vec2 forward = texelFetch(uFlowF, cellOf(x - uT * v), 0).xy * 2.0;
            vec2 backward = -texelFetch(uFlowB, cellOf(x + (1.0 - uT) * v), 0).xy * 2.0;
            float tolerance = 2.0 + 0.25 * length(v);
            float dP = length(forward - v) / tolerance;
            float dC = length(backward - v) / tolerance;
            bool seenP = dP < 1.0, seenC = dC < 1.0;
            if (seenP == seenC) continue;
            float d = seenP ? dP : dC;
            if (d < oneSided) {
                oneSided = d;
                best = v;
                side = seenP ? 1.0 : 2.0;
            }
        }
    }
    imageStore(uBlocks, block, vec4(best, side, 1.0));
}
)";

// Final full-resolution pass, drawn straight to the window. Light per pixel:
//  * Scene cuts and motion too fast for the flow (many blocks without a
//    match) show the nearer real frame, like the fast-motion response of AMD
//    Fluid Motion Frames 2.1.
//  * Still tiles and still pixels (HUD) are a plain blend, exact.
//  * Uniform tiles warp with the tile's motion, or zero where that fits the
//    pixel clearly better (HUD over a moving scene).
//  * Complex tiles choose per pixel between the block's decision, the most
//    different of its four neighbour blocks (motion edges stay pixel-sharp)
//    and zero.
//  * A pixel nothing explains comes from the nearer frame alone: a blend of
//    two mismatched images reads as a smeared double image.
inline constexpr const char* kCompose = R"(#version 300 es
precision highp float;
precision highp int;
uniform highp sampler2D uPrev;
uniform highp sampler2D uCur;
uniform highp sampler2D uPrevLuma;
uniform highp sampler2D uCurLuma;
uniform highp sampler2D uTiles;
uniform highp sampler2D uBlocks;
uniform highp sampler2D uStats;
uniform vec2 uSourceSize;
uniform vec2 uInvSource;
uniform vec2 uInvOutput;
uniform ivec2 uGrid;
uniform ivec2 uBlockGrid;
uniform float uCell;
uniform float uBlock;
uniform float uT;
uniform float uHoldFraction;
out vec4 oColor;

// Two luma differences above which a vector does not explain the pixel.
const float kUnexplained = 0.06;

float matchError(vec2 x, vec2 v) {
    vec2 p = (x - uT * v) * uInvSource;
    vec2 c = (x + (1.0 - uT) * v) * uInvSource;
    vec2 a = vec2(2.5, 1.0) * uInvSource;
    return abs(texture(uPrevLuma, p).r - texture(uCurLuma, c).r)
         + abs(texture(uPrevLuma, p + a).r - texture(uCurLuma, c + a).r);
}

vec3 warp(vec2 x, vec2 v, float side) {
    if (side > 1.5) return texture(uCur, (x + (1.0 - uT) * v) * uInvSource).rgb;
    if (side > 0.5) return texture(uPrev, (x - uT * v) * uInvSource).rgb;
    return mix(texture(uPrev, (x - uT * v) * uInvSource).rgb,
               texture(uCur, (x + (1.0 - uT) * v) * uInvSource).rgb, uT);
}

void main() {
    vec2 uv = gl_FragCoord.xy * uInvOutput;
    uv.y = 1.0 - uv.y;
    vec4 stats = texelFetch(uStats, ivec2(0), 0);
    if (stats.r > 0.5 || stats.a > uHoldFraction) {
        if (uT < 0.5) oColor = vec4(texture(uPrev, uv).rgb, 1.0);
        else oColor = vec4(texture(uCur, uv).rgb, 1.0);
        return;
    }
    vec2 x = uv * uSourceSize;
    vec4 tile = texelFetch(uTiles, clamp(ivec2(floor(x / uCell)), ivec2(0), uGrid - 1), 0);
    vec3 stillP = texture(uPrev, uv).rgb;
    vec3 stillC = texture(uCur, uv).rgb;
    if (tile.r < 0.5 || all(lessThan(abs(stillC - stillP), vec3(1.5 / 255.0)))) {
        oColor = vec4(mix(stillP, stillC, uT), 1.0);
        return;
    }
    vec2 v;
    float side;
    float best;
    if (tile.r < 1.5) {
        v = tile.gb;
        side = 0.0;
        best = matchError(x, v);
    } else {
        ivec2 b = clamp(ivec2(floor(x / uBlock)), ivec2(0), uBlockGrid - 1);
        vec4 own = texelFetch(uBlocks, b, 0);
        vec4 other = own;
        float spread = 0.25;
        bool edge = false;
        for (int i = 0; i < 4; ++i) {
            ivec2 o = i == 0 ? ivec2(-1, 0) : i == 1 ? ivec2(1, 0) : i == 2 ? ivec2(0, -1) : ivec2(0, 1);
            vec4 n = texelFetch(uBlocks, clamp(b + o, ivec2(0), uBlockGrid - 1), 0);
            vec2 d = n.xy - own.xy;
            if (dot(d, d) > spread) { spread = dot(d, d); other = n; edge = true; }
        }
        v = own.xy;
        side = own.z;
        best = matchError(x, v);
        if (edge) {
            float e = matchError(x, other.xy);
            if (e + 0.005 < best) { best = e; v = other.xy; side = other.z; }
        }
    }
    float still = matchError(x, vec2(0.0));
    if (still + 0.02 < best) { best = still; v = vec2(0.0); side = 0.0; }
    if (side < 0.5 && best > kUnexplained) side = uT < 0.5 ? 1.0 : 2.0;
    oColor = vec4(warp(x, v, side), 1.0);
}
)";

}  // namespace fgv2::shaders
