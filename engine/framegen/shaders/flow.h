#pragma once
// Block motion search and the median filter over its vectors.
// GLSL conventions: see framegen/shaders.h.

namespace framegen::shaders {

// Block matching for one pyramid level, one 8x8 work group per 8x8 block.
// Without PREDICT (coarsest level) it scores zero and the camera model of
// the previous frame pair, then searches +-RADIUS around the better one: a
// camera keeps turning at about the same rate from frame to frame, so the
// search reaches motion beyond +-RADIUS. With PREDICT it first scores the
// upscaled parent vector, its four neighbours, the diagonal one closest to
// this block, those two blocks away, zero and the previous camera model, then
// searches +-RADIUS around the winner: a small or fast shape often lies in a
// neighbour only. The search window is staged in shared memory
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
uniform float uLevelScale;  // full-resolution pixels per pixel of this level
uniform int uForward;

// First pixels of the quads the search window needs, per side.
const int WIN = 7 + 2 * RADIUS;
#if defined(PREDICT)
const int CANDIDATES = 12;
#elif defined(HWPREDICT)
const int CANDIDATES = 15;
#else
const int CANDIDATES = 2;
#endif
const int SPAN = 2 * RADIUS + 1;
const int POSITIONS = SPAN * SPAN;

// Lumas are kept as 2x2 quads, so one shared read gives four of them: the
// block's 16, and the window's quad at every pixel, packed into one word.
shared ivec4 sBlock[16];
shared uint sWindow[WIN * WIN];
shared int sCost[POSITIONS];
shared int sCandidate[CANDIDATES * 4];
shared int sCenterScore;
shared int sBestScore[64];
shared int sBestIndex[64];
shared ivec2 sCenter;
shared ivec2 sPrediction;

// The four lumas of the 2x2 quad at p in one read, in the order p, p + (1, 0),
// p + (0, 1), p + (1, 1). The textures clamp to their edges.
ivec4 quad(highp sampler2D source, ivec2 p) {
    return ivec4(textureGather(source, (vec2(p) + 1.0) / vec2(uSize)) * 255.0 + 0.5).wzxy;
}
uint packQuad(ivec4 q) { return uint(q.x) | uint(q.y) << 8 | uint(q.z) << 16 | uint(q.w) << 24; }
ivec4 unpackQuad(uint w) { return ivec4(uvec4(w) >> uvec4(0u, 8u, 16u, 24u)) & 255; }
int sum(ivec4 v) { return v.x + v.y + v.z + v.w; }
// Difference of two pixel rows of the block (row 0..3) at a window position.
int rowCost(ivec2 offset, int row) {
    int first = (offset.y + row * 2) * WIN + offset.x;
    int cost = 0;
    for (int x = 0; x < 4; ++x) cost += sum(abs(sBlock[row * 4 + x] - unpackQuad(sWindow[first + x * 2])));
    return cost;
}
#ifdef HWPREDICT
// GL_QCOM_motion_estimation vectors on this level's own 8x8 grid (pixels of
// this level, from the source block into the target).
uniform highp sampler2D uParent;  // our own search one level up, on uParentGrid; no blocks: none
uniform ivec2 uParentGrid;
ivec2 parentAt(ivec2 p) {
    if (uParentGrid.x == 0) return ivec2(0);
    return ivec2(floor(texelFetch(uParent, clamp(p, ivec2(0), uParentGrid - 1), 0).xy * 2.0 + 0.5));
}
ivec2 hardware(ivec2 p) {
    vec2 v = texelFetch(uCoarse, clamp(p, ivec2(0), uCoarseGrid - 1), 0).xy;
    return ivec2(floor(v + 0.5));
}
#endif
#ifdef PREDICT
ivec2 coarse(ivec2 p) {
    vec2 v = texelFetch(uCoarse, clamp(p, ivec2(0), uCoarseGrid - 1), 0).xy * 2.0;
    return ivec2(floor(v + 0.5));
}
#endif

void main() {
    ivec2 block = ivec2(gl_WorkGroupID.xy);
    int index = int(gl_LocalInvocationIndex);
    ivec2 origin = block * 8;
    if (index < 16) sBlock[index] = quad(uSource, origin + ivec2(index % 4, index / 4) * 2);
    vec2 centre = (vec2(origin) + 4.0) * uLevelScale;
    vec2 camera = uForward != 0 ? cameraForward(centre) : cameraBackward(centre);
    ivec2 candidates[CANDIDATES];
#ifdef PREDICT
    ivec2 parent = block / 2;
    ivec2 side = (block - parent * 2) * 2 - 1;
    candidates[0] = coarse(parent);
    candidates[1] = coarse(parent + ivec2(side.x, 0));
    candidates[2] = coarse(parent + ivec2(0, side.y));
    candidates[3] = coarse(parent + side);
    candidates[4] = ivec2(0);
    candidates[5] = ivec2(floor(camera / uLevelScale + 0.5));
    candidates[6] = coarse(parent - ivec2(side.x, 0));
    candidates[7] = coarse(parent - ivec2(0, side.y));
    candidates[8] = coarse(parent + ivec2(2, 0));
    candidates[9] = coarse(parent - ivec2(2, 0));
    candidates[10] = coarse(parent + ivec2(0, 2));
    candidates[11] = coarse(parent - ivec2(0, 2));
#elif defined(HWPREDICT)
    // The hardware vectors of the block and of all around it, no motion, the camera model and, for
    // small or fast shapes the hardware does not find, our own search one level up. The search below
    // then refines around the best.
    for (int i = 0; i < 9; ++i) candidates[i] = hardware(block + ivec2((i + 1) % 3 - 1, (i + 4) / 3 % 3 - 1));
    ivec2 parent = block / 2;
    ivec2 side = (block - parent * 2) * 2 - 1;
    candidates[9] = ivec2(0);
    candidates[10] = ivec2(floor(camera / uLevelScale + 0.5));
    candidates[11] = parentAt(parent);
    candidates[12] = parentAt(parent + ivec2(side.x, 0));
    candidates[13] = parentAt(parent + ivec2(0, side.y));
    candidates[14] = parentAt(parent + side);
#else
    candidates[0] = ivec2(0);
    candidates[1] = ivec2(floor(camera / uLevelScale + 0.5));
#endif
    memoryBarrierShared();
    barrier();
    // A quarter of a candidate's cost per invocation.
    if (index < CANDIDATES * 4) {
        ivec2 at = origin + candidates[index / 4];
        int row = index % 4;
        int cost = 0;
        for (int x = 0; x < 4; ++x) cost += sum(abs(sBlock[row * 4 + x] - quad(uTarget, at + ivec2(x, row) * 2)));
        sCandidate[index] = cost;
    }
    memoryBarrierShared();
    barrier();
    if (index == 0) {
        int best = 0;
        int bestCost = 0x7fffffff;
        for (int k = 0; k < CANDIDATES; ++k) {
            int cost = sCandidate[k * 4] + sCandidate[k * 4 + 1] + sCandidate[k * 4 + 2] + sCandidate[k * 4 + 3];
#ifdef PREDICT
            ivec2 delta = abs(candidates[k] - candidates[0]);
            cost += int(uLambda * float(delta.x + delta.y));
#elif !defined(HWPREDICT)
            // The camera of the pair before moves the whole window, so it has
            // to match clearly better than no motion. A camera that turns back
            // was otherwise searched for on the wrong side, out of reach.
            if (k == 1 && cost * 2 > bestCost) continue;
#endif
            if (cost < bestCost) { bestCost = cost; best = k; }
        }
        sCenter = candidates[best];
        sCenterScore = bestCost;
#ifdef PREDICT
        sPrediction = candidates[0];
#else
        sPrediction = candidates[best];
#endif
    }
    memoryBarrierShared();
    barrier();
    ivec2 center = sCenter;
    ivec2 windowOrigin = origin + center - RADIUS;
    for (int i = index; i < WIN * WIN; i += 64)
        sWindow[i] = packQuad(quad(uTarget, windowOrigin + ivec2(i % WIN, i / WIN)));
    memoryBarrierShared();
    barrier();
    // Lowest score, the lowest position on a tie. Each invocation searches its
    // share, starting from the centre, whose score is known.
    {
        ivec2 prediction = sPrediction;
        int best = (POSITIONS - 1) / 2;
        int bestScore = sCenterScore;
#if RADIUS > 8
        // A position is left as soon as it cannot win. One flat loop, so an
        // invocation moves on without waiting for the others of its wave.
        int i = index, row = 0, cost = 0;
        while (i < POSITIONS) {
            ivec2 offset = ivec2(i % SPAN, i / SPAN);
            ivec2 delta = abs(center + offset - RADIUS - prediction);
            cost += rowCost(offset, row);
            ++row;
            int score = cost + int(uLambda * float(delta.x + delta.y));
            if (row == 4 || (score > bestScore && uSubpixel == 0)) {
                sCost[i] = cost;
                if (row == 4 && (score < bestScore || (score == bestScore && i < best))) {
                    bestScore = score;
                    best = i;
                }
                i += 64;
                row = 0;
                cost = 0;
            }
        }
#else
        if (index < POSITIONS) {
            ivec2 offset = ivec2(index % SPAN, index / SPAN);
            ivec2 delta = abs(center + offset - RADIUS - prediction);
            int cost = rowCost(offset, 0) + rowCost(offset, 1) + rowCost(offset, 2) + rowCost(offset, 3);
            sCost[index] = cost;
            int score = cost + int(uLambda * float(delta.x + delta.y));
            if (score < bestScore || (score == bestScore && index < best)) {
                bestScore = score;
                best = index;
            }
        }
#endif
        sBestScore[index] = bestScore;
        sBestIndex[index] = best;
    }
    // The best of 64 in two steps of eight.
    for (int stride = 1; stride < 64; stride *= 8) {
        memoryBarrierShared();
        barrier();
        if (index % (stride * 8) == 0) {
            for (int n = 1; n < 8; ++n) {
                int other = index + n * stride;
                int a = sBestScore[index], b = sBestScore[other];
                int ia = sBestIndex[index], ib = sBestIndex[other];
                if (b < a || (b == a && ib < ia)) { sBestScore[index] = b; sBestIndex[index] = ib; }
            }
        }
    }
    memoryBarrierShared();
    barrier();
    if (index == 0) {
        int best = sBestIndex[0];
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
// One 16-pixel cell is too coarse for a small object: one that covers three
// or four of the nine cells would take the background motion. With
// uConfident the median vector replaces the block's own only when it matches
// the block about as well; a block whose own vector matches clearly better
// (mean absolute difference on the half-resolution luma) and well in
// absolute terms keeps it. Flat areas, where both match equally, still take
// the median.
inline constexpr const char* kMedian = R"(
precision highp float;
precision highp int;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
uniform highp sampler2D uFlow;
uniform highp sampler2D uSource;  // L0 luma of the frame the blocks belong to
uniform highp sampler2D uTarget;  // L0 luma of the frame the vectors point into
layout(rgba16f, binding = 0) writeonly uniform highp image2D uOutput;
uniform ivec2 uGrid;
uniform ivec2 uSize;        // L0 size
uniform int uConfident;     // Switches::confidentMedian
uniform float uKeepCost;    // own match at most this (0..255 mean difference)
uniform float uKeepRatio;   // median match at least this times worse
uniform float uKeepMargin;  // and this much worse

// Mean absolute luma difference of the 8x8 block at p moved by v (0..255).
float blockCost(ivec2 p, vec2 v) {
    vec2 inv = 1.0 / vec2(uSize);
    float sum = 0.0;
    for (int i = 0; i < 64; ++i) {
        ivec2 q = p * 8 + ivec2(i % 8, i / 8);
        float own = texelFetch(uSource, clamp(q, ivec2(0), uSize - 1), 0).r;
        sum += abs(own - textureLod(uTarget, (vec2(q) + 0.5 + v) * inv, 0.0).r);
    }
    return sum * (255.0 / 64.0);
}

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
    if (uConfident != 0 && best != 4 && length(v[best] - v[4]) > 0.5) {
        float ownCost = blockCost(p, v[4]);
        if (ownCost <= uKeepCost) {
            float medianCost = blockCost(p, v[best]);
            if (medianCost > ownCost * uKeepRatio + uKeepMargin) best = 4;
        }
    }
    imageStore(uOutput, p, vec4(v[best], own.zw));
}
)";

}  // namespace framegen::shaders
