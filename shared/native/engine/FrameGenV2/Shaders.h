#pragma once
// GLSL sources for frame generation. Each compute source is prefixed with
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

// Half-resolution luma: one bilinear tap at the shared corner of each 2x2
// quad is the box average of the quad.
inline constexpr const char* kLuma = R"(
precision mediump float;
uniform sampler2D uSource;
uniform highp vec2 uScale;
uniform highp sampler2D uFade;  // kFade
uniform int uFaded;             // 1: apply it (the previous frame of a pair)
#ifdef SCENE
uniform sampler2D uSceneColor;
uniform highp sampler2D uScene;  // kSceneCheck
#endif
out vec4 oLuma;
void main() {
    vec3 color = texture(uSource, gl_FragCoord.xy * uScale).rgb;
#ifdef SCENE
    if (texelFetch(uScene, ivec2(0), 0).y > 0.5) color = texture(uSceneColor, gl_FragCoord.xy * uScale).rgb;
#endif
    highp float luma = dot(color, vec3(0.299, 0.587, 0.114));
    if (uFaded != 0) {
        highp vec2 fade = texelFetch(uFade, ivec2(0), 0).xy;
        luma = luma * fade.x + fade.y;
    }
    oLuma = vec4(luma);
}
)";

// Brightness change of the whole picture between the two frames, as a gain and
// an offset (1, 0 = none). Matching assumes that content keeps its brightness;
// during a fade nothing matches and the pair looks like a scene cut. The gain
// and offset come from the mean and spread of the two histograms, and count
// only when they bring the histograms at least four times as close: content that
// moves in or out changes a histogram in ways no gain explains.
inline constexpr const char* kFade = R"(
precision highp float;
precision highp int;
layout(local_size_x = 256, local_size_y = 1, local_size_z = 1) in;
uniform highp sampler2D uPrevLuma;
uniform highp sampler2D uCurLuma;
layout(rgba32f, binding = 0) writeonly uniform highp image2D uOut;
uniform ivec2 uSize;
uniform float uMinDistance;  // histograms closer than this (0..255) count as equal
shared uint sPrev[256];
shared uint sCur[256];

int faded(int value, float gain, float offset) {
    return clamp(int(float(value) * gain + offset + 0.5), 0, 255);
}

void main() {
    int index = int(gl_LocalInvocationIndex);
    sPrev[index] = 0u;
    sCur[index] = 0u;
    memoryBarrierShared();
    barrier();
    int count = uSize.x * uSize.y;
    for (int i = index; i < count; i += 256) {
        ivec2 p = ivec2(i % uSize.x, i / uSize.x);
        atomicAdd(sPrev[int(texelFetch(uPrevLuma, p, 0).r * 255.0 + 0.5)], 1u);
        atomicAdd(sCur[int(texelFetch(uCurLuma, p, 0).r * 255.0 + 0.5)], 1u);
    }
    memoryBarrierShared();
    barrier();
    if (index != 0) return;
    float total = float(max(count, 1));
    vec2 mean = vec2(0.0), square = vec2(0.0);
    for (int i = 0; i < 256; ++i) {
        vec2 n = vec2(float(sPrev[i]), float(sCur[i])) / total;
        mean += n * float(i);
        square += n * float(i * i);
    }
    vec2 spread = sqrt(max(square - mean * mean, vec2(0.0)));
    float gain = spread.x > 1.0 ? clamp(spread.y / spread.x, 0.1, 10.0) : 1.0;
    float offset = mean.y - gain * mean.x;
    // Distance of two histograms: the area between their running sums.
    float plain = 0.0, matched = 0.0, sumPrev = 0.0, sumCur = 0.0, sumFaded = 0.0;
    int from = 0;
    for (int i = 0; i < 256; ++i) {
        sumPrev += float(sPrev[i]);
        sumCur += float(sCur[i]);
        while (from < 256 && faded(from, gain, offset) <= i) {
            sumFaded += float(sPrev[from]);
            ++from;
        }
        plain += abs(sumPrev - sumCur);
        matched += abs(sumFaded - sumCur);
    }
    bool fade = plain > uMinDistance * total && matched * 4.0 < plain;
    imageStore(uOut, ivec2(0), fade ? vec4(gain, offset / 255.0, 1.0, 0.0) : vec4(1.0, 0.0, 0.0, 0.0));
}
)";

// The half-resolution luma as bytes the CPU can read, rows from the top.
inline constexpr const char* kPack = R"(
precision highp float;
precision highp int;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
uniform highp sampler2D uSource;
layout(std430, binding = 0) writeonly buffer Bytes { uint words[]; };
uniform ivec2 uSize;
uniform int uRow;  // words from one row to the next

// Four lumas side by side on two rows each.
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy) * ivec2(4, 2);
    if (p.x >= uSize.x || p.y >= uSize.y) return;
    vec2 scale = 1.0 / vec2(uSize);
    vec4 a = textureGather(uSource, (vec2(p) + 1.0) * scale), b = textureGather(uSource, (vec2(p) + vec2(3.0, 1.0)) * scale);
    int i = p.y * uRow + p.x / 4;
    words[i] = packUnorm4x8(vec4(a.wz, b.wz));
    if (p.y + 1 < uSize.y) words[i + uRow] = packUnorm4x8(vec4(a.xy, b.xy));
}
)";

inline constexpr const char* kDownsample = R"(#version 300 es
precision mediump float;
uniform sampler2D uSource;
uniform highp vec2 uScale;
out vec4 oLuma;
void main() { oLuma = vec4(texture(uSource, gl_FragCoord.xy * uScale).r); }
)";

// How the passes that draw the window end: |color| as the display gets it,
// with the color correction of MotionBlur/ColorShaders.h (colorCorrect(), put
// in front of this by windowFragment()). In the last draw it costs no pass of
// its own, needs nothing read back from the window, and the motion search has
// already seen the game's own colors.
inline constexpr const char* kShown = R"(
uniform mediump vec4 uColor;  // setColorCorrection
mediump vec4 shown(mediump vec3 color) {
    return vec4(uColor == vec4(1.0) ? color : colorCorrect(color, uColor), 1.0);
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

// Camera model of a frame pair (written by kCamera, read by the passes that
// include this source): a homography in normalised coordinates (frame centre
// 0, half the frame width 1). A camera turning in a 3D scene moves the whole
// image by a homography, with the screen edges moving up to twice as fast as
// the centre and rows bending, which one translation or a 16-pixel block
// field cannot follow at a low frame rate. uCamera texels 0-2 hold the rows
// of the forward map (previous frame to current frame), 3-5 the backward map,
// 6 = (valid, fraction of the sampled blocks that follow it, 0, 0).
// Positions and motion are in full-resolution source pixels.
inline constexpr const char* kCameraFunctions = R"(
precision highp float;
precision highp int;
uniform highp sampler2D uCamera;
uniform highp vec2 uCameraSize;

#ifdef CAMERA_VARYINGS
// The per-pixel pass gets the forward map (texels 0-2) and texel 6 once per
// triangle from its vertex shader instead of fetching them per pixel; the
// backward map (texels 3-5) is not available there.
flat in vec4 vCamera0;
flat in vec4 vCamera1;
flat in vec4 vCamera2;
flat in vec4 vCamera6;
vec4 cameraTexel(int i) { return i == 0 ? vCamera0 : i == 1 ? vCamera1 : i == 2 ? vCamera2 : vCamera6; }
#else
vec4 cameraTexel(int i) { return texelFetch(uCamera, ivec2(i, 0), 0); }
#endif

bool cameraValid() { return cameraTexel(6).x > 0.5; }
float cameraTrust() { return cameraValid() ? cameraTexel(6).y : 0.0; }

// first = 0: forward map, 3: backward map. Returns the motion at x.
vec2 cameraMap(vec2 x, int first) {
    float s = 0.5 * uCameraSize.x;
    vec2 c = 0.5 * uCameraSize;
    vec3 p = vec3((x - c) / s, 1.0);
    vec3 q = vec3(dot(cameraTexel(first).xyz, p),
                  dot(cameraTexel(first + 1).xyz, p),
                  dot(cameraTexel(first + 2).xyz, p));
    return q.z > 0.05 ? (q.xy / q.z) * s + c - x : vec2(0.0);
}
vec2 cameraForward(vec2 x) { return cameraValid() ? cameraMap(x, 0) : vec2(0.0); }
vec2 cameraBackward(vec2 x) { return cameraValid() ? cameraMap(x, 3) : vec2(0.0); }

// Motion v (previous to current) of the point at x at phase t, x = p + t*v(p).
vec2 cameraAt(vec2 x, float t) {
    vec2 v = cameraMap(x, 0);
    v = cameraMap(x - t * v, 0);
    return cameraMap(x - t * v, 0);
}

// Which frame sees the point at x moving with v at phase t: 0 both, 1 only
// the previous frame (it leaves the screen), 2 only the current frame (it
// enters the screen). Content at the screen edge of a turning camera exists
// in one frame alone; a blend there mixes in the clamped edge.
float visibleSide(vec2 x, vec2 v, float t) {
    vec2 p = x - t * v;
    vec2 c = x + (1.0 - t) * v;
    bool inP = all(greaterThanEqual(p, vec2(-0.5))) && all(lessThanEqual(p, uCameraSize + 0.5));
    bool inC = all(greaterThanEqual(c, vec2(-0.5))) && all(lessThanEqual(c, uCameraSize + 0.5));
    return inP == inC ? 0.0 : (inP ? 1.0 : 2.0);
}

// True when the fitted model is a 3D rotation (chosen rotation homography) and
// not a translation/zoom. Rotations interpolate exactly along the arc; a
// single linear pixel vector cannot represent the bend of a large turn.
// Below about 4 degrees the linear pixel approximation is already accurate
// (the rotation arc's sag is under half a pixel), so the free model stays.
bool cameraRotating() {
    if (cameraTexel(6).z < 0.5) return false;
    vec3 r0 = cameraTexel(0).xyz;
    vec3 r1 = cameraTexel(1).xyz;
    vec3 r2 = cameraTexel(2).xyz;
    return acos(clamp(0.5 * (r0.x + r1.y + r2.z - 1.0), -1.0, 1.0)) > 0.06;
}
vec3 rotateAxis(vec3 u, vec3 w, float a) {
    float ca = cos(a), sa = sin(a);
    return u * ca + cross(w, u) * sa + w * dot(w, u) * (1.0 - ca);
}
// Accurate rotation path of the point drawn at x at phase t: p in the
// previous frame, c in the current one. Exact for any rotation angle.
void cameraRotation(vec2 x, float t, out vec2 p, out vec2 c) {
    vec3 r0 = cameraTexel(0).xyz;
    vec3 r1 = cameraTexel(1).xyz;
    vec3 r2 = cameraTexel(2).xyz;
    float theta = acos(clamp(0.5 * (r0.x + r1.y + r2.z - 1.0), -1.0, 1.0));
    float sn = sin(theta);
    vec3 axis = sn > 1e-5 ? vec3(r2.y - r1.z, r0.z - r2.x, r1.x - r0.y) / (2.0 * sn) : vec3(0.0, 1.0, 0.0);
    float s = 0.5 * uCameraSize.x;
    vec2 ctr = 0.5 * uCameraSize;
    vec3 ut = vec3((x - ctr) / s, 1.0);
    vec3 up = rotateAxis(ut, axis, -t * theta);
    vec3 uc = rotateAxis(up, axis, theta);
    p = (up.xy / up.z) * s + ctr;
    c = (uc.xy / uc.z) * s + ctr;
}
bool cameraRotationSide(vec2 p, vec2 c, out float side) {
    bool inP = all(greaterThanEqual(p, vec2(-0.5))) && all(lessThanEqual(p, uCameraSize + 0.5));
    bool inC = all(greaterThanEqual(c, vec2(-0.5))) && all(lessThanEqual(c, uCameraSize + 0.5));
    side = inP == inC ? 0.0 : (inP ? 1.0 : 2.0);
    return inP != inC;
}
)";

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
const int CANDIDATES = 6;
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
    // The hardware vector, the same with y flipped (the extension does not
    // say which way its y axis runs), two neighbours' vectors, no motion and
    // the camera model; the search below then refines around the best.
    ivec2 own2 = hardware(block);
    candidates[0] = own2;
    candidates[1] = ivec2(own2.x, -own2.y);
    candidates[2] = hardware(block + ivec2(1, 0));
    candidates[3] = hardware(block + ivec2(0, 1));
    candidates[4] = ivec2(0);
    candidates[5] = ivec2(floor(camera / uLevelScale + 0.5));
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

// Frame statistics, one work group: r = no in-between frames for this pair
// (a scene change: most blocks found no good match in either direction; or a
// turn too fast to follow: many did not, and few vectors lead back to where
// they came from), gb = dominant motion of the forward flow
// (vector median of 256 blocks sampled on a grid; in games the camera's
// motion, i.e. the background layer), a = how far the blocks moved on average,
// negative when the pair before hardly moved: a game or a video that shows
// every picture twice, so nothing says that the motion goes on.
inline constexpr const char* kStats = R"(
precision highp float;
precision highp int;
layout(local_size_x = 256, local_size_y = 1, local_size_z = 1) in;
uniform highp sampler2D uFlowF;
uniform highp sampler2D uFlowB;
uniform highp sampler2D uBefore;  // the pair before's statistics
layout(rgba32f, binding = 0) writeonly uniform highp image2D uStats;
uniform ivec2 uGrid;
uniform float uThreshold;
uniform float uFraction;
uniform float uLostFraction;
uniform float uConfirmed;
shared uint sBad;
shared uint sMoved;
shared uint sConfirmed;
shared uint sBest;
shared vec2 sSample[256];

bool confirmed(vec2 v, ivec2 p, highp sampler2D opposite) {
    ivec2 q = clamp(ivec2(floor((vec2(p) * 8.0 + 4.0 + v) / 8.0)), ivec2(0), uGrid - 1);
    return length(texelFetch(opposite, q, 0).xy + v) <= 1.0 + 0.125 * length(v);
}

void main() {
    int index = int(gl_LocalInvocationIndex);
    if (index == 0) {
        sBad = 0u;
        sMoved = 0u;
        sConfirmed = 0u;
        sBest = 0xffffffffu;
    }
    ivec2 probe = clamp(ivec2((vec2(index % 16, index / 16) + 0.5) * vec2(uGrid) / 16.0), ivec2(0), uGrid - 1);
    sSample[index] = texelFetch(uFlowF, probe, 0).xy;
    memoryBarrierShared();
    barrier();
    int count = uGrid.x * uGrid.y;
    uint bad = 0u, agreed = 0u;
    float moved = 0.0;
    for (int i = index; i < count; i += 256) {
        ivec2 p = ivec2(i % uGrid.x, i / uGrid.x);
        vec3 f = texelFetch(uFlowF, p, 0).xyz, b = texelFetch(uFlowB, p, 0).xyz;
        if (min(f.z, b.z) > uThreshold) bad += 1u;
        moved += min(length(f.xy), 64.0);
        if (confirmed(f.xy, p, uFlowB)) agreed += 1u;
        if (confirmed(b.xy, p, uFlowF)) agreed += 1u;
    }
    atomicAdd(sBad, bad);
    atomicAdd(sMoved, uint(moved * 16.0));
    atomicAdd(sConfirmed, agreed);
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
        float agreed = float(sConfirmed) / float(max(2 * count, 1));
        float cut = bad > uFraction || (bad > uLostFraction && agreed < uConfirmed) ? 1.0 : 0.0;
        float motion = float(sMoved) / (16.0 * float(max(count, 1)));
        if (motion > 4.0 * abs(texelFetch(uBefore, ivec2(0), 0).a)) motion = -motion;
        imageStore(uStats, ivec2(0), vec4(cut, dominant, motion));
    }
}
)";

// Camera model of the frame pair, one work group. 256 L0 blocks sampled on a
// grid whose match is good and confirmed by the other direction give a
// least-squares homography (8 unknowns, in normalised coordinates, solved as
// the change from the identity with a small ridge so a degenerate sample
// stays near it). Four reweighted rounds with a shrinking tolerance drop the
// blocks of moving objects and the HUD. The model is valid when enough
// blocks follow it and it maps the frame corners plausibly.
inline constexpr const char* kCamera = R"(
precision highp float;
precision highp int;
layout(local_size_x = 256, local_size_y = 1, local_size_z = 1) in;
uniform highp sampler2D uFlowF;
uniform highp sampler2D uFlowB;
layout(rgba32f, binding = 0) writeonly uniform highp image2D uOut;
uniform ivec2 uGrid;
uniform vec2 uSize;
uniform float uMaxCost;
uniform int uMinInliers;
shared vec4 sPoint[256];
shared float sWeight[256];
shared float sNormal[44];
shared float sPartial[220];  // each entry of sNormal in five parts
shared float sModel[8];
shared float sMatrix[72];  // the 8 equations being solved, 9 columns each
shared int sPivot;
shared uint sInliers;
shared uint sInliersR;

// Entry k (0..7 unknowns, 8 right-hand side) of the x (e = 0) or y (e = 1)
// equation of a sample q = (X, Y, X', Y'), solved for H - I.
float entry(int k, int e, vec4 q) {
    float u = e == 0 ? q.z : q.w;
    if (k == 6) return -q.x * u;
    if (k == 7) return -q.y * u;
    if (k == 8) return u - (e == 0 ? q.x : q.y);
    int first = e == 0 ? 0 : 3;
    if (k == first) return q.x;
    if (k == first + 1) return q.y;
    if (k == first + 2) return 1.0;
    return 0.0;
}

mat3 model() {
    // Rows: (1 + d0, d1, d2), (d3, 1 + d4, d5), (h6, h7, 1); mat3 takes columns.
    return mat3(1.0 + sModel[0], sModel[3], sModel[6],
                sModel[1], 1.0 + sModel[4], sModel[7],
                sModel[2], sModel[5], 1.0);
}

vec2 apply(mat3 h, vec2 p) {
    vec3 q = h * vec3(p, 1.0);
    return q.xy / max(q.z, 1e-3);
}

void main() {
    int index = int(gl_LocalInvocationIndex);
    float s = 0.5 * uSize.x;
    vec2 c = 0.5 * uSize;
    ivec2 block = clamp(ivec2((vec2(index % 16, index / 16) + 0.5) * vec2(uGrid) / 16.0), ivec2(0), uGrid - 1);
    vec4 flow = texelFetch(uFlowF, block, 0);
    ivec2 destination = clamp(ivec2(floor((vec2(block) * 8.0 + 4.0 + flow.xy) / 8.0)), ivec2(0), uGrid - 1);
    bool confirmed = length(texelFetch(uFlowB, destination, 0).xy + flow.xy) <= 1.0 + 0.125 * length(flow.xy);
    vec2 x = (vec2(block) * 8.0 + 4.0) * 2.0;
    vec2 v = flow.xy * 2.0;
    sPoint[index] = vec4((x - c) / s, (x + v - c) / s);
    float base = confirmed && flow.z <= uMaxCost ? 1.0 : 0.0;
    sWeight[index] = base;
    if (index == 0) sInliers = 0u;
    for (int round = 0; round < 4; ++round) {
        memoryBarrierShared();
        barrier();
        int cell = index % 44;
        if (index < 220) {
            int r = 0, k = 0;
            if (cell < 36) {
                int i = cell;
                for (r = 0; r < 8 && i >= 8 - r; ++r) i -= 8 - r;
                k = r + i;
            } else {
                r = cell - 36;
                k = 8;
            }
            float sum = 0.0;
            for (int j = index / 44; j < 256; j += 5) {
                float w = sWeight[j];
                if (w <= 0.0) continue;
                vec4 q = sPoint[j];
                sum += w * (entry(r, 0, q) * entry(k, 0, q) + entry(r, 1, q) * entry(k, 1, q));
            }
            sPartial[index] = sum;
        }
        memoryBarrierShared();
        barrier();
        if (index < 44)
            sNormal[index] = sPartial[index] + sPartial[index + 44] + sPartial[index + 88] + sPartial[index + 132] +
                             sPartial[index + 176];
        memoryBarrierShared();
        barrier();
        if (index == 0) {
            float trace = 0.0;
            int i = 0;
            for (int r = 0; r < 8; ++r) {
                for (int k = r; k < 8; ++k) {
                    sMatrix[r * 9 + k] = sNormal[i];
                    sMatrix[k * 9 + r] = sNormal[i];
                    ++i;
                }
                trace += sMatrix[r * 10];
            }
            for (int r = 0; r < 8; ++r) {
                sMatrix[r * 9 + 8] = sNormal[36 + r];
                sMatrix[r * 10] += 1e-3 * trace / 8.0 + 1e-6;
            }
        }
        // Gauss-Jordan elimination, one invocation per matrix entry: done by a
        // single one, the rest of the group waited for it.
        for (int col = 0; col < 8; ++col) {
            memoryBarrierShared();
            barrier();
            if (index == 0) {
                int pivot = col;
                for (int r = col + 1; r < 8; ++r)
                    if (abs(sMatrix[r * 9 + col]) > abs(sMatrix[pivot * 9 + col])) pivot = r;
                sPivot = pivot;
            }
            memoryBarrierShared();
            barrier();
            if (index < 9) {
                float t = sMatrix[col * 9 + index];
                sMatrix[col * 9 + index] = sMatrix[sPivot * 9 + index];
                sMatrix[sPivot * 9 + index] = t;
            }
            memoryBarrierShared();
            barrier();
            // Column col itself is not read again, so it is left as it is and
            // every invocation can take its row's factor from it.
            int row = index / 9, k = index % 9;
            if (index < 72 && row != col && k > col) {
                float d = sMatrix[col * 10];
                if (abs(d) < 1e-12) d = 1e-12;
                float f = sMatrix[row * 9 + col] / d;
                sMatrix[index] -= f * sMatrix[col * 9 + k];
            }
        }
        memoryBarrierShared();
        barrier();
        if (index < 8) {
            float d = sMatrix[index * 10];
            sModel[index] = sMatrix[index * 9 + 8] / (abs(d) < 1e-12 ? 1e-12 : d);
        }
        memoryBarrierShared();
        barrier();
        float tolerance = (round == 0 ? 24.0 : round == 1 ? 10.0 : round == 2 ? 5.0 : 3.0) + 0.04 * length(v);
        vec4 q = sPoint[index];
        float residual = length(apply(model(), q.xy) - q.zw) * s;
        bool inlier = base > 0.0 && residual <= tolerance;
        sWeight[index] = inlier ? 1.0 : 0.0;
        if (round == 3 && inlier) atomicAdd(sInliers, 1u);
    }
    memoryBarrierShared();
    barrier();
    // A turning camera moves the image by a rotation homography: in these
    // normalised coordinates (principal point 0, focal 1) the map is an
    // orthonormal matrix. The free 8-degree fit is close to one but its rows
    // drift apart at large angles (the perspective terms fit noise), which
    // makes the screen edges wrong. Project the fit onto the rotation family
    // (Gram-Schmidt on its rows) and keep it when it explains almost as many
    // samples as the free fit. A translation/zoom keeps the free homography.
    mat3 h = model();
    vec3 r0 = normalize(vec3(h[0][0], h[1][0], h[2][0]));
    vec3 r1 = vec3(h[0][1], h[1][1], h[2][1]);
    r1 = normalize(r1 - dot(r1, r0) * r0);
    vec3 r2 = cross(r0, r1);
    mat3 rot = mat3(r0.x, r1.x, r2.x,
                    r0.y, r1.y, r2.y,
                    r0.z, r1.z, r2.z);
    if (index == 0) sInliersR = 0u;
    memoryBarrierShared();
    barrier();
    {
        vec4 q = sPoint[index];
        float residual = length(apply(rot, q.xy) - q.zw) * s;
        if (base > 0.0 && residual <= 3.0 + 0.04 * length(v)) atomicAdd(sInliersR, 1u);
    }
    memoryBarrierShared();
    barrier();
    if (index == 0) {
        bool isRot = sInliersR >= uint(uMinInliers) && sInliersR * 5u >= sInliers * 4u;
        mat3 chosen = isRot ? rot : h;
        bool valid = int(max(sInliers, sInliersR)) >= uMinInliers;
        vec2 corner = vec2(1.0, c.y / s);
        for (int i = 0; i < 4 && valid; ++i) {
            vec2 p = corner * vec2(i % 2 == 0 ? -1.0 : 1.0, i < 2 ? -1.0 : 1.0);
            vec3 q = chosen * vec3(p, 1.0);
            valid = q.z > 0.1 && length(q.xy / q.z - p) < 6.0;
        }
        mat3 back = inverse(chosen);
        back /= back[2][2];
        // Rows of a column-major mat3: (m[0][r], m[1][r], m[2][r]).
        for (int r = 0; r < 3; ++r) {
            imageStore(uOut, ivec2(r, 0), vec4(chosen[0][r], chosen[1][r], chosen[2][r], 0.0));
            imageStore(uOut, ivec2(3 + r, 0), vec4(back[0][r], back[1][r], back[2][r], 0.0));
        }
        imageStore(uOut, ivec2(6, 0), vec4(valid ? 1.0 : 0.0, float(max(sInliers, sInliersR)) / 256.0,
                                             isRot ? 1.0 : 0.0, 0.0));
    }
}
)";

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

}  // namespace fgv2::shaders
