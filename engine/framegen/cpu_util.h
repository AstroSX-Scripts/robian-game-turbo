#pragma once
// Constants and vector-unit helpers shared by the CPU motion search (cpu_motion.cpp,
// cpu_camera.cpp and cpu_occlusion.cpp). ARM64 only.
#include "cpu_motion.h"
#if defined(__aarch64__)
#include <arm_neon.h>
#include <cmath>
#include <cstring>

namespace framegen {
namespace cpu_util {

constexpr int kSub = 32;  // steps to a half-resolution pixel
constexpr int kLambda = 4;
constexpr float kSceneCutCost = 6.f;
constexpr float kSceneCutFraction = 0.65f;
constexpr float kLostFraction = 0.3f;
constexpr float kConfirmed = 0.42f;
constexpr int kFilledCost = 32;
constexpr float kCameraMaxCost = 12.f;
constexpr int kCameraMinInliers = 48;
constexpr float kKeepCost = 6.f;
constexpr float kKeepRatio = 1.5f;
constexpr float kKeepMargin = 1.5f;
constexpr float kFadeMinDistance = 1.5f;
constexpr int kTopRadius = 22, kSteps = 3;

inline int groups(int count, int size) { return (count + size - 1) / size; }

// An 8x8 block, two rows to a register.
struct Block {
    uint8x16_t rows[4];
};
inline uint8x16_t twoRows(const uint8_t* p, int stride) { return vcombine_u8(vld1_u8(p), vld1_u8(p + stride)); }
inline Block load(const uint8_t* p, int stride) {
    return {{twoRows(p, stride), twoRows(p + 2 * stride, stride), twoRows(p + 4 * stride, stride),
             twoRows(p + 6 * stride, stride)}};
}
inline int difference(const Block& a, const uint8_t* p, int stride) {
    uint16x8_t sum = vpaddlq_u8(vabdq_u8(a.rows[0], twoRows(p, stride)));
    sum = vpadalq_u8(sum, vabdq_u8(a.rows[1], twoRows(p + 2 * stride, stride)));
    sum = vpadalq_u8(sum, vabdq_u8(a.rows[2], twoRows(p + 4 * stride, stride)));
    sum = vpadalq_u8(sum, vabdq_u8(a.rows[3], twoRows(p + 6 * stride, stride)));
    return int(vaddlvq_u16(sum));
}

// The same for a place between pixels: |x|, |y| in steps of 1 / kSub.
int differenceBetween(const uint8_t* own, int ownStride, const uint8_t* at, int stride, int x, int y);

inline float length(float x, float y) { return std::sqrt(x * x + y * y); }
inline uint32_t bitsOf(const void* vector) {
    uint32_t bits;
    std::memcpy(&bits, vector, sizeof(bits));
    return bits;
}

}  // namespace cpu_util
using namespace cpu_util;
}  // namespace framegen
#endif
