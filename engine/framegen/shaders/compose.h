#pragma once
// Tile classification, the per-block decision, the per-pixel pick and the final compose.
// GLSL conventions: see framegen/shaders.h.

namespace framegen::shaders {

// Vertex shader for compose_: computes the 3D rotation matrices once per
// triangle (3 vertices) instead of evaluating acos/sin/cos and fetching
// uCamera per pixel in the fragment shader.
inline constexpr const char* kComposeVertex = R"(
layout(location = 0) in vec2 aPos;
uniform highp sampler2D uCamera;
uniform float uT;
uniform highp sampler2D uStats;
flat out int vCamRot;
flat out mat3 vRotPrev;
flat out mat3 vRotCur;
flat out vec4 vCamera0;
flat out vec4 vCamera1;
flat out vec4 vCamera2;
flat out vec4 vCamera6;
flat out vec4 vStats;

mat3 rotationMatrix(vec3 w, float a) {
    float c = cos(a), s = sin(a), oc = 1.0 - c;
    return mat3(
        c + w.x * w.x * oc,       w.y * w.x * oc + w.z * s, w.z * w.x * oc - w.y * s,
        w.x * w.y * oc - w.z * s, c + w.y * w.y * oc,       w.z * w.y * oc + w.x * s,
        w.x * w.z * oc + w.y * s, w.y * w.z * oc - w.x * s, c + w.z * w.z * oc
    );
}

void main() {
    gl_Position = vec4(aPos, 0.0, 1.0);
    vCamera0 = texelFetch(uCamera, ivec2(0, 0), 0);
    vCamera1 = texelFetch(uCamera, ivec2(1, 0), 0);
    vCamera2 = texelFetch(uCamera, ivec2(2, 0), 0);
    vCamera6 = texelFetch(uCamera, ivec2(6, 0), 0);
    vStats = texelFetch(uStats, ivec2(0), 0);
    vCamRot = 0;
    if (texelFetch(uCamera, ivec2(6, 0), 0).z > 0.5) {
        vec3 r0 = texelFetch(uCamera, ivec2(0, 0), 0).xyz;
        vec3 r1 = texelFetch(uCamera, ivec2(1, 0), 0).xyz;
        vec3 r2 = texelFetch(uCamera, ivec2(2, 0), 0).xyz;
        float theta = acos(clamp(0.5 * (r0.x + r1.y + r2.z - 1.0), -1.0, 1.0));
        if (theta > 0.06) {
            float sn = sin(theta);
            vec3 axis = sn > 1e-5
                ? vec3(r2.y - r1.z, r0.z - r2.x, r1.x - r0.y) / (2.0 * sn)
                : vec3(0.0, 1.0, 0.0);
            vCamRot = 1;
            vRotPrev = rotationMatrix(axis, -uT * theta);
            vRotCur  = rotationMatrix(axis, (1.0 - uT) * theta);
        }
    }
}
)";

// Once per real frame: a 16x16 tile whose half-resolution luma did not
// change between the two frames (HUD, menus, static scenery) is marked still
// (r = 1, or 2 when it only changed colour in place). Its in-between pixels are
// a plain blend and skip every other pass, unless kClassify finds that
// something passes there. g = the share of its texels that are standing edges.
// One 8x8 group per tile (its 8x8 half-resolution luma texels). A change the
// luma misses is below about 2/255 per pixel, and a blend shows it correctly.
inline constexpr const char* kStaticTiles = R"(
precision highp float;
precision highp int;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
uniform highp sampler2D uPrevLuma;
uniform highp sampler2D uCurLuma;
uniform highp sampler2D uFlowF;
uniform highp sampler2D uFlowB;
layout(rgba16f, binding = 0) writeonly uniform highp image2D uStatic;
layout(std430, binding = 0) buffer Detail { uint uDetailed, uStood; };  // see DetailCount
uniform ivec2 uSize;
uniform int uFades;  // Switches::fades
uniform int uCount;  // 1: count the tiles with detail
shared uint sMoved;
shared uint sEdges;
shared uint sDetail;
shared vec2 sLuma[64];

// Content that changed colour where it stands (a menu, an effect or an object
// fading in or out) finds no match in either direction, yet the same place
// explains it better than any motion does: the new luma is the old one with
// another contrast and brightness. A tile like that is still: its two frames
// are blended. An uncovered or covered tile is not: the content that left it
// or came to it matches elsewhere in one direction.
bool changedInPlace(ivec2 tile) {
    float cost = min(texelFetch(uFlowF, tile, 0).z, texelFetch(uFlowB, tile, 0).z);
    if (cost < 1.5) return false;
    vec2 mean = vec2(0.0), square = vec2(0.0);
    float product = 0.0;
    for (int i = 0; i < 64; ++i) {
        vec2 v = sLuma[i];
        mean += v;
        square += v * v;
        product += v.x * v.y;
    }
    mean /= 64.0;
    vec2 variance = max(square / 64.0 - mean * mean, vec2(0.0));
    float covariance = product / 64.0 - mean.x * mean.y;
    if (covariance < 0.0) return false;
    // What is left of the new luma after the best contrast and brightness.
    float rest = sqrt(max(variance.y - covariance * covariance / max(variance.x, 0.01), 0.0));
    return rest < 0.7 * cost && rest * rest <= 0.3 * variance.y + 4.0;
}

void main() {
    if (gl_LocalInvocationIndex == 0u) { sMoved = 0u; sEdges = 0u; sDetail = 0u; }
    memoryBarrierShared();
    barrier();
    ivec2 p = min(ivec2(gl_GlobalInvocationID.xy), uSize - 1);
    vec2 luma = vec2(texelFetch(uPrevLuma, p, 0).r, texelFetch(uCurLuma, p, 0).r) * 255.0;
    sLuma[gl_LocalInvocationIndex] = luma;
    if (abs(luma.y - luma.x) > 0.5) atomicOr(sMoved, 1u);
    memoryBarrierShared();
    barrier();
    // An edge stands still when both frames show it here.
    bool same = abs(luma.y - luma.x) <= 0.5;
    if (same || uCount != 0) {
        uint i = gl_LocalInvocationIndex;
        vec2 right = abs(sLuma[(i & 7u) < 7u ? i + 1u : i] - luma), below = abs(sLuma[i < 56u ? i + 8u : i] - luma);
        if (same && max(min(right.x, right.y), min(below.x, below.y)) > 10.0) atomicAdd(sEdges, 1u);
        if (max(right.y, below.y) > 10.0) atomicOr(sDetail, 1u);
    }
    memoryBarrierShared();
    barrier();
    if (gl_LocalInvocationIndex == 0u) {
        ivec2 tile = ivec2(gl_WorkGroupID.xy);
        float still = sMoved == 0u ? 1.0 : uFades != 0 && changedInPlace(tile) ? 2.0 : 0.0;
        imageStore(uStatic, tile, vec4(still, float(sEdges) / 64.0, 0.0, 0.0));
        // Half-resolution pixels: less than one of the frame's.
        if (uCount != 0 && sDetail != 0u) {
            atomicAdd(uDetailed, 1u);
            if (length(texelFetch(uFlowF, tile, 0).xy) < 0.5) atomicAdd(uStood, 1u);
        }
    }
}
)";

// Per in-between frame, per 16x16 tile: r = 0 still, 1 uniform motion (both
// fields agree over the tile and its 8 neighbours; gb = that motion), 2
// complex (motion boundaries, occlusion, disagreement). Only complex tiles
// get the full search. a = 1: something may pass over still content here.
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

// Share of a tile's half-resolution texels, summed over 3x3 tiles, that may be
// edges standing still.
const float kStillEdges = 0.12;

void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= uGrid.x || p.y >= uGrid.y) return;
    vec4 tile = vec4(2.0, 0.0, 0.0, 0.0);
    if (texelFetch(uStatic, p, 0).r > 0.5) {
        tile = vec4(0.0);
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
        if (uniformMotion) tile = vec4(1.0, 0.5 * (f.xy + b.xy), 0.0);
    }
    // Something moves past here and nothing near that stands still has edges (a
    // HUD does): what moves is in front, so still pixels are not surely still.
    vec4 f = texelFetch(uFieldF, p, 0), b = texelFetch(uFieldB, p, 0);
    if (max(dot(f.xy, f.xy), dot(b.xy, b.xy)) > 4.0) {
        float edges = 0.0;
        for (int i = 0; i < 9; ++i)
            edges += texelFetch(uStatic, clamp(p + ivec2(i % 3 - 1, i / 3 - 1), ivec2(0), uGrid - 1), 0).g;
        if (edges < kStillEdges) {
            tile.a = 1.0;
            if (tile.r < 0.5 && texelFetch(uStatic, p, 0).r < 1.5) tile.r = 2.0;
        }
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
//    used. A block no candidate explains blends both along its best vector.
//  * The camera model at phase t is one more candidate. Where it carries the
//    block out of one frame (screen edge of a turning camera) and zero does
//    not explain the block (not a HUD), the camera model is taken from the
//    frame that sees it. With uCameraCandidate it is scored after the flow
//    candidates (a tie keeps the flow) and that edge shortcut applies only
//    when no flow candidate explains the block in both frames.
// Output: xy = motion in source pixels, z = 0 blend, 1 previous frame only,
// 2 current frame only, w = 1, or 2 for the camera model (the final pass
// evaluates it per pixel).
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
uniform int uCameraCandidate;  // Switches::cameraCandidate
uniform int uOneSided;         // Switches::oneSided

// Sum of three luma differences above which no candidate explains the block.
const float kOcclusionError = 0.08;
// With uCameraCandidate, a flow vector at least kOwnPathApart pixels from the
// camera model and matching below kOwnPathError keeps its own path at the
// screen edges.
const float kOwnPathError = 0.02;
const float kOwnPathApart = 2.0;

float matchError(vec2 x, vec2 v) {
    vec2 p = (x - uT * v) * uInvSource;
    vec2 c = (x + (1.0 - uT) * v) * uInvSource;
    vec2 a = vec2(2.5, 1.0) * uInvSource;
    vec2 b = vec2(-1.0, 2.5) * uInvSource;
    return abs(textureLod(uPrevLuma, p, 0.0).r - textureLod(uCurLuma, c, 0.0).r)
         + abs(textureLod(uPrevLuma, p + a, 0.0).r - textureLod(uCurLuma, c + a, 0.0).r)
         + abs(textureLod(uPrevLuma, p + b, 0.0).r - textureLod(uCurLuma, c + b, 0.0).r);
}

// How badly |v| explains something that passes over still content at |x|: its
// match error over its contrast with that content. What passes leaves both of
// its places showing still content again; a background that moves behind a
// still panel does not.
float passing(vec2 x, vec2 v) {
    float error = 0.0, contrast = 0.0, left = 0.0, reached = 0.0;
    for (int i = 0; i < 3; ++i) {
        vec2 o = i == 0 ? vec2(0.0) : i == 1 ? vec2(2.5, 1.0) : vec2(-1.0, 2.5);
        vec2 p = (x + o - uT * v) * uInvSource, c = (x + o + (1.0 - uT) * v) * uInvSource;
        float still = textureLod(uPrevLuma, (x + o) * uInvSource, 0.0).r;
        float from = textureLod(uPrevLuma, p, 0.0).r;
        error += abs(from - textureLod(uCurLuma, c, 0.0).r);
        contrast += abs(from - still);
        left += abs(textureLod(uCurLuma, p, 0.0).r - still);
        reached += abs(textureLod(uPrevLuma, c, 0.0).r - still);
    }
    return contrast < 0.02 || max(left, reached) > 0.5 * contrast ? 1.0 : error / contrast;
}

// With the depth known (haveDepth): a vector that connects two surfaces is no
// motion, and of the motions that match, the nearest surface's is the one
// seen. |near| is how near the best vector's surface is.
bool haveDepth = false;
float depthError(vec2 x, vec2 v, out float near) {
    near = 0.0;
#ifdef SCENE
    if (haveDepth) {
        vec2 ends = depthsOf(x, v, uT);
        near = min(ends.x, ends.y);
        return kDepthError * depthCost(ends);
    }
#endif
    return 0.0;
}
bool beats(float e, float near, float bestError, float bestNear) {
#ifdef SCENE
    if (near > bestNear + kSameSurface) return e < bestError + kNearerWins;
    if (bestNear > near + kSameSurface) return e < bestError - kNearerWins;
#endif
    return e < bestError;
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
    float zeroError = bestError;
    float bestNear = 0.0, near = 0.0;
#ifdef SCENE
    haveDepth = depthKnown();
#endif
    bestError += depthError(x, best, bestNear);
    float kind = 1.0;
    if (uCameraCandidate == 0) {
        if (cameraValid()) {
            vec2 camera = cameraAt(x, uT);
            float edge = visibleSide(x, camera, uT);
            if (edge > 0.5 && zeroError > 0.02) {
                imageStore(uBlocks, block, vec4(camera, uOneSided != 0 ? edge : 0.0, 2.0));
                return;
            }
            float e = matchError(x, camera) + 0.04 * (1.0 - cameraTrust());
            if (e < bestError) { bestError = e; best = camera; kind = 2.0; }
        }
        for (int i = 0; i < 6; ++i) {
            if (candidates[i].w < 0.5) continue;
            float e = matchError(x, candidates[i].xy) + 0.04 * (1.0 - candidates[i].z) + (i == 2 || i == 3 ? 0.01 : 0.0);
            if (e < bestError) { bestError = e; best = candidates[i].xy; kind = 1.0; }
        }
    } else {
        // The camera model is one candidate among the others: an object that
        // moves on its own, above all near the screen edges during a turn,
        // keeps its own vector when that vector explains it in both frames.
        for (int i = 0; i < 6; ++i) {
            if (candidates[i].w < 0.5) continue;
            float e = matchError(x, candidates[i].xy) + 0.04 * (1.0 - candidates[i].z) + (i == 2 || i == 3 ? 0.01 : 0.0) +
                      depthError(x, candidates[i].xy, near);
            if (beats(e, near, bestError, bestNear)) { bestError = e; best = candidates[i].xy; kind = 1.0; bestNear = near; }
        }
        if (cameraValid()) {
            vec2 camera = cameraAt(x, uT);
            float edge = visibleSide(x, camera, uT);
            // Content the camera carries on or off screen exists in one frame
            // alone, so no two-frame match can confirm it: take the camera
            // model from the frame that sees it, unless a flow candidate that
            // moves clearly unlike the camera (an object on its own path)
            // matches the block closely in both frames. A looser test lets
            // chance matches of the background replace the camera.
            if (edge > 0.5 && zeroError > 0.02 &&
                !(bestError < kOwnPathError && distance(best, camera) > kOwnPathApart)) {
                imageStore(uBlocks, block, vec4(camera, uOneSided != 0 ? edge : 0.0, 2.0));
                return;
            }
            // Elsewhere a tie goes to the camera model, as before.
            float e = matchError(x, camera) + 0.04 * (1.0 - cameraTrust()) + depthError(x, camera, near);
            if (e <= bestError || beats(e, near, bestError, bestNear)) { bestError = e; best = camera; kind = 2.0; bestNear = near; }
        }
    }
    // Nothing seems to move here, but something may pass between the two frames.
    if (tile.a > 0.5 && dot(best, best) < 1.0) {
        float over = 0.5;
        for (int i = 0; i < 6; ++i) {
            if (candidates[i].w < 0.5 || dot(candidates[i].xy, candidates[i].xy) < 4.0) continue;
            float e = passing(x, candidates[i].xy) + (i == 2 || i == 3 ? 0.05 : 0.0);
            if (e < over) { over = e; best = candidates[i].xy; }
        }
        if (over < 0.5) {
            imageStore(uBlocks, block, vec4(best, 0.0, 1.0));
            return;
        }
    }
    float side = 0.0;
    if (bestError > kOcclusionError) {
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
            float d;
#ifdef SCENE
            if (haveDepth) {
                // The depths tell which end is covered: by something nearer.
                float seen = seenIn(depthsOf(x, v, uT));
                if (seen < 0.5 || seenP == seenC) continue;
                seenP = seen < 1.5;
                d = seenP ? dP : dC;
                if (d >= 1.0) continue;
            } else
#endif
            {
                if (seenP == seenC) continue;
                d = seenP ? dP : dC;
            }
            if (d < oneSided) {
                oneSided = d;
                best = v;
                side = seenP ? 1.0 : 2.0;
                kind = 1.0;
            }
        }
    }
    if (side < 0.5 && uOneSided != 0) side = visibleSide(x, best, uT);
    imageStore(uBlocks, block, vec4(best, side, kind));
}
)";

// Final full-resolution pass, drawn straight to the window. Light per pixel:
//  * Scene cuts and lost pairs (kStats) show the nearer real frame, unless
//    enough of the frame follows the camera model: a fast camera turn is
//    interpolated with it.
//    Blocks without a match are interpolated with the vectors around them:
//    holding them froze the picture at the game's own rate.
//  * Still tiles and still pixels (HUD) are a plain blend, exact. Where
//    something may pass, a pixel that is the same in both frames shows what
//    crosses it in between: a line, a letter or a ring thinner than its own
//    motion is over still content in both frames and would vanish.
//  * Uniform tiles warp with the tile's motion, or zero where that fits the
//    pixel clearly better (HUD over a moving scene).
//  * Complex tiles choose per pixel between the block's decision, the most
//    different of its four neighbour blocks (motion edges stay pixel-sharp)
//    and zero.
//  * Blocks decided for the camera model evaluate the homography per pixel at
//    phase t, so the bending and edge stretch of a turning camera are followed.
//  * A pixel nothing explains tries the camera model, then blends both frames
//    along its best vector. Taking the nearer frame alone looks sharper in a
//    still, but every such pixel then changes at t = 0.5 at once: one jump per
//    real frame, which reads as the game's own rate.
// Compiled after "#version 300 es" and kCameraFunctions.
// The vector of every 2x2 pixels at phase t: kDecide's for their block, or a
// neighbour's, no motion or the camera model where that matches better. The
// lumas have half the resolution, so a test per pixel would tell no more; this
// leaves the final pass four colour reads a pixel.
// xy: motion. z: the frame that sees it (visibleSide). w: kPick* below.
inline constexpr const char* kPick = R"(
precision highp float;
precision highp int;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
uniform highp sampler2D uPrevLuma;
uniform highp sampler2D uCurLuma;
uniform highp sampler2D uTiles;
uniform highp sampler2D uBlocks;
layout(rgba16f, binding = 0) writeonly uniform highp image2D uPicks;
uniform ivec2 uSize;
uniform vec2 uInvSource;
uniform ivec2 uGrid;
uniform ivec2 uBlockGrid;
uniform float uCell;
uniform float uBlock;
uniform float uT;
uniform int uOneSided;   // Switches::oneSided

// Two luma differences above which a vector does not explain the pixels.
const float kUnexplained = 0.06;

float matchError(vec2 x, vec2 v) {
    vec2 p = (x - uT * v) * uInvSource;
    vec2 c = (x + (1.0 - uT) * v) * uInvSource;
    vec2 a = vec2(2.5, 1.0) * uInvSource;
    return abs(textureLod(uPrevLuma, p, 0.0).r - textureLod(uCurLuma, c, 0.0).r)
         + abs(textureLod(uPrevLuma, p + a, 0.0).r - textureLod(uCurLuma, c + a, 0.0).r);
}

// kDecide's passing() for one point.
float passing(vec2 x, vec2 v, float still) {
    vec2 p = (x - uT * v) * uInvSource, c = (x + (1.0 - uT) * v) * uInvSource;
    float from = textureLod(uPrevLuma, p, 0.0).r, to = textureLod(uCurLuma, c, 0.0).r;
    float contrast = abs(from - still);
    if (contrast < 0.01) return 1.0;
    float left = max(abs(textureLod(uCurLuma, p, 0.0).r - still), abs(textureLod(uPrevLuma, c, 0.0).r - still));
    return left > 0.5 * contrast ? 1.0 : abs(from - to) / contrast;
}

ivec2 around(int i) { return i == 0 ? ivec2(-1, 0) : i == 1 ? ivec2(1, 0) : i == 2 ? ivec2(0, -1) : ivec2(0, 1); }

void main() {
    ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
    if (pixel.x >= uSize.x || pixel.y >= uSize.y) return;
    vec2 x = vec2(pixel) * 2.0 + 1.0;
    vec4 tile = texelFetch(uTiles, clamp(ivec2(x / uCell), ivec2(0), uGrid - 1), 0);
    float pass = tile.a > 0.5 ? kPickPass : 0.0;
    if (tile.r < 0.5) {
        imageStore(uPicks, pixel, vec4(0.0, 0.0, 0.0, kPickStill));
        return;
    }
    vec2 v = tile.gb;
    float side = 0.0, best;
    vec4 near[4];
    vec4 own = vec4(v, 0.0, 1.0);
    if (tile.r < 1.5) {
        best = matchError(x, v);
        for (int i = 0; i < 4; ++i) near[i] = own;
    } else {
        ivec2 b = clamp(ivec2(x / uBlock), ivec2(0), uBlockGrid - 1);
        own = texelFetch(uBlocks, b, 0);
        vec4 other = own;
        float spread = 0.25;
        bool edge = false;
        for (int i = 0; i < 4; ++i) {
            near[i] = texelFetch(uBlocks, clamp(b + around(i), ivec2(0), uBlockGrid - 1), 0);
            vec2 d = near[i].xy - own.xy;
            if (dot(d, d) > spread) { spread = dot(d, d); other = near[i]; edge = true; }
        }
        // A camera-decided block of a rotation uses the exact arc per pixel;
        // its stored linear vector is only an approximation.
        if (own.w > 1.5 && cameraRotating()) {
            imageStore(uPicks, pixel, vec4(own.xyz, kPickArc));
            return;
        }
        v = own.xy;
        side = own.z;
        best = matchError(x, v);
        if (edge) {
            float e = matchError(x, other.xy), tie = 0.005, cost = 0.0, otherCost = 0.0;
#ifdef SCENE
            // As between blocks: no motion connects two surfaces, and the
            // nearer one wins a tie.
            if (depthKnown()) {
                vec2 ends = depthsOf(x, v, uT), otherEnds = depthsOf(x, other.xy, uT);
                float apart = min(otherEnds.x, otherEnds.y) - min(ends.x, ends.y);
                if (side < 0.5) cost = kDepthError * depthCost(ends);
                if (other.z < 0.5) otherCost = kDepthError * depthCost(otherEnds);
                if (abs(apart) > kSameSurface) tie = apart > 0.0 ? -kNearerWins : kNearerWins;
            }
#endif
            if (e + otherCost + tie < best + cost) { best = e; v = other.xy; side = other.z; }
        }
    }
    // Standing still wins only by more than 0.02: not worth its reads when the
    // vector already matches that closely.
    if (best > 0.02) {
        float still = matchError(x, vec2(0.0));
        if (still + 0.02 < best) { best = still; v = vec2(0.0); side = 0.0; }
    }
    if (side < 0.5 && best > kUnexplained && cameraValid()) {
        vec2 camera = cameraAt(x, uT);
        float e = matchError(x, camera);
        if (e < best) { best = e; v = camera; side = uOneSided != 0 ? visibleSide(x, v, uT) : 0.0; }
    }
    if (side < 0.5 && dot(v, v) < 1.0 && pass > 0.0) {
        // Still, unless something passes over: the vector it would have.
        float still = textureLod(uPrevLuma, x * uInvSource, 0.0).r, over = 0.6;
        vec2 found = vec2(0.0);
        for (int i = -1; i < 4; ++i) {
            vec2 u = i < 0 ? own.xy : near[i].xy;
            if (dot(u, u) < 4.0 || (i >= 0 && distance(u, own.xy) < 0.5)) continue;
            float e = passing(x, u, still);
            if (e < over) { over = e; found = u; }
        }
        imageStore(uPicks, pixel, vec4(found, 0.0, over < 0.6 ? kPickStill + kPickPass : kPickStill));
        return;
    }
    imageStore(uPicks, pixel, vec4(v, side, pass));
}
)";

inline constexpr const char* kPickFlags = R"(
const float kPickPass = 1.0;   // something may pass over what stands still here
const float kPickStill = 2.0;  // stands still
const float kPickArc = 4.0;    // on the arc of the turning camera
)";

inline constexpr const char* kCompose = R"(
uniform mediump sampler2D uPrev;
uniform mediump sampler2D uCur;
uniform highp sampler2D uPicks;
uniform highp sampler2D uStats;
uniform vec2 uSourceSize;
uniform vec2 uInvSource;
uniform vec2 uInvOutput;
uniform ivec2 uPickGrid;
uniform float uT;
uniform float uCameraTrust;
uniform int uOneSided;   // Switches::oneSided
#ifdef SCENE
uniform mediump sampler2D uPrevScene;
uniform mediump sampler2D uCurScene;
uniform mediump sampler2D uHud;  // kSceneHud
uniform highp sampler2D uScene;  // kSceneCheck
bool haveScene;
mediump vec3 previousAt(vec2 uv) { return haveScene ? texture(uPrevScene, uv).rgb : texture(uPrev, uv).rgb; }
mediump vec3 currentAt(vec2 uv) { return haveScene ? texture(uCurScene, uv).rgb : texture(uCur, uv).rgb; }
#else
mediump vec3 previousAt(vec2 uv) { return texture(uPrev, uv).rgb; }
mediump vec3 currentAt(vec2 uv) { return texture(uCur, uv).rgb; }
#endif
flat in int vCamRot;
flat in vec4 vStats;
flat in mat3 vRotPrev;
flat in mat3 vRotCur;
out mediump vec4 oColor;

// Past the newest frame (uT above 1) the pictures are moved on along the pair's
// motion, and the colours are the newest frame's.
mediump vec3 atPhase(mediump vec3 a, mediump vec3 b) { return mix(a, b, min(uT, 1.0)); }

mediump float largest(mediump vec3 c) { return max(c.r, max(c.g, c.b)); }

// Something passes over a still pixel between the two frames: both ends of |v|
// show the same thing, not what stands here, and each end shows what stands
// here in the other frame (kDecide, passing()).
mediump vec3 passes(vec2 x, vec2 v, mediump vec3 still) {
    if (dot(v, v) < 4.0) return still;
    vec2 p = (x - uT * v) * uInvSource, c = (x + (1.0 - uT) * v) * uInvSource;
    mediump vec3 a = previousAt(p), b = currentAt(c), moved = atPhase(a, b);
    mediump float contrast = largest(abs(moved - still)), apart = largest(abs(a - b));
    if (contrast < 4.0 / 255.0 || apart > 0.6 * contrast) return still;
    if (max(largest(abs(currentAt(p) - still)), largest(abs(previousAt(c) - still))) > 0.5 * contrast) return still;
    return moved;
}

// The frame at |uv|, without the HUD when the game's scene is known.
mediump vec3 between(vec2 uv) {
    vec2 x = uv * uSourceSize;
    vec4 pick = texelFetch(uPicks, min(ivec2(x * 0.5), uPickGrid - 1), 0);
    mediump vec3 a = previousAt(uv);
    mediump vec3 b = currentAt(uv);
    int kind = int(pick.w + 0.5);
    if ((kind & 2) != 0 || all(lessThan(abs(b - a), vec3(1.5 / 255.0)))) {
        a = atPhase(a, b);
        return (kind & 1) != 0 ? passes(x, pick.xy, a) : a;
    }
    vec2 p = x - uT * pick.xy, c = x + (1.0 - uT) * pick.xy;
    mediump float side = pick.z;
    if ((kind & 4) != 0 && vCamRot != 0) {
        float s = 0.5 * uCameraSize.x;
        vec2 centre = 0.5 * uCameraSize;
        vec3 at = vec3((x - centre) / s, 1.0), up = vRotPrev * at, uc = vRotCur * at;
        p = (up.xy / up.z) * s + centre;
        c = (uc.xy / uc.z) * s + centre;
        cameraRotationSide(p, c, side);
        if (uOneSided == 0) side = 0.0;
    }
    if (side < 1.5) a = previousAt(p * uInvSource);
    if (side < 0.5 || side > 1.5) b = currentAt(c * uInvSource);
    return side > 1.5 ? b : side > 0.5 ? a : atPhase(a, b);
}

void main() {
    vec2 uv = gl_FragCoord.xy * uInvOutput;
    uv.y = 1.0 - uv.y;
    mediump vec3 color;
    if ((vStats.r > 0.5 && cameraTrust() < uCameraTrust) || (uT > 1.0 && vStats.a < 0.0)) {
        oColor = shown(uT < 0.5 ? texture(uPrev, uv).rgb : texture(uCur, uv).rgb);
        return;
    }
#ifdef SCENE
    haveScene = texelFetch(uScene, ivec2(0), 0).y > 0.5;
    color = between(uv);
    if (haveScene) {
        // The nearer real frame's HUD, over the moving scene where it shows through.
        mediump vec2 through = texture(uHud, uv).xy;
        mediump float w = uT < 0.5 ? through.x : through.y;
        if (w < 0.999) {
            mediump vec3 real = uT < 0.5 ? texture(uPrev, uv).rgb : texture(uCur, uv).rgb;
            color = real + w * (color - (uT < 0.5 ? previousAt(uv) : currentAt(uv)));
        }
    }
#else
    color = between(uv);
#endif
    oColor = shown(color);
}
)";

}  // namespace framegen::shaders
