#pragma once
// The camera model: its shared GLSL functions, the motion statistics and the homography fit.
// GLSL conventions: see framegen/shaders.h.

namespace framegen::shaders {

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

}  // namespace framegen::shaders
