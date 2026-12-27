// The CPU motion search: occlusion filling (kOcclusion) and the standing tiles (kStaticTiles).
#include "cpu_util.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <pthread.h>
#include <sys/resource.h>

namespace framegen {
#if defined(__aarch64__)
// kOcclusion, and the result as half floats.
void CpuMotion::fillOccluded(bool forward, int fromRow, int toRow) {
    const Field& in = smooth_[forward ? 0 : 1];
    std::vector<uint16_t>& out = forward ? result_.forward : result_.backward;
    const bool haveCamera = result_.camera[6][0] > 0.5f;
    const float (*m)[4] = result_.camera + (forward ? 0 : 3);
    const float s = 0.5f * float(fullWidth_), midX = 0.5f * float(fullWidth_), midY = 0.5f * float(fullHeight_);
    std::vector<Vector> motions(size_t(in.width) + 8);
    std::vector<uint16_t> costs(size_t(in.width) + 8);
    for (int by = fromRow; by < toRow; ++by) {
        std::memcpy(motions.data(), in.row(by), size_t(in.width) * sizeof(Vector));
        std::memcpy(costs.data(), in.cost(by), size_t(in.width) * sizeof(uint16_t));
        const uint8_t* marks = in.mark(by);
        for (int bx = 0; bx < in.width; ++bx) {
            if (marks[bx]) continue;
            const float cx = float(bx * 8 + 4) * 2.f, cy = float(by * 8 + 4) * 2.f;
            float cameraX = 0.f, cameraY = 0.f, wantX, wantY;  // want: level 0 pixels
            if (haveCamera) {
                const float px = (cx - midX) / s, py = (cy - midY) / s;
                const float qz = m[2][0] * px + m[2][1] * py + m[2][2];
                if (qz > 0.05f) {
                    cameraX = (m[0][0] * px + m[0][1] * py + m[0][2]) / qz * s + midX - cx;
                    cameraY = (m[1][0] * px + m[1][1] * py + m[1][2]) / qz * s + midY - cy;
                }
                wantX = 0.5f * cameraX;
                wantY = 0.5f * cameraY;
            } else {
                wantX = forward ? result_.stats[1] : -result_.stats[1];
                wantY = forward ? result_.stats[2] : -result_.stats[2];
            }
            const float limit = 1000.f;
            const int16x8_t x = vdupq_n_s16(int16_t(std::clamp(wantX, -limit, limit) * kSub)),
                            y = vdupq_n_s16(int16_t(std::clamp(wantY, -limit, limit) * kSub));
            uint32_t closest = ~0u;
            for (int row = -2; row <= 2; ++row) {
                static constexpr uint16_t kFive[8] = {0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0, 0, 0};
                const uint16x8_t good =
                    vandq_u16(vreinterpretq_u16_s16(
                                  vmovl_s8(vld1_s8(reinterpret_cast<const int8_t*>(in.mark(by + row) + bx - 2)))),
                              vld1q_u16(kFive));
                if (vmaxvq_u16(good) == 0) continue;
                const Vector* near = in.row(by + row) + bx - 2;
                const int16x8x2_t v = vld2q_s16(&near->x);
                const int16x8_t dx = vqsubq_s16(v.val[0], x), dy = vqsubq_s16(v.val[1], y);
                uint32_t apart[8];
                vst1q_u32(
                    apart,
                    vorrq_u32(vreinterpretq_u32_s32(vmlal_s16(vmull_s16(vget_low_s16(dx), vget_low_s16(dx)),
                                                              vget_low_s16(dy), vget_low_s16(dy))),
                              vreinterpretq_u32_s32(vmovl_s16(vreinterpret_s16_u16(vmvn_u16(vget_low_u16(good)))))));
                vst1q_u32(
                    apart + 4,
                    vorrq_u32(vreinterpretq_u32_s32(vmlal_s16(vmull_s16(vget_high_s16(dx), vget_high_s16(dx)),
                                                              vget_high_s16(dy), vget_high_s16(dy))),
                              vreinterpretq_u32_s32(vmovl_s16(vreinterpret_s16_u16(vmvn_u16(vget_high_u16(good)))))));
                for (int i = 0; i < 5; ++i) {
                    if (apart[i] < closest) {
                        closest = apart[i];
                        motions[size_t(bx)] = near[i];
                    }
                }
            }
            if (closest != ~0u) {
                costs[size_t(bx)] = std::max<uint16_t>(costs[size_t(bx)], kFilledCost * 64);
            } else if (haveCamera) {
                const float margin = length(cameraX, cameraY) + 8.f;
                if (cx < margin || cy < margin || cx > float(fullWidth_) - margin || cy > float(fullHeight_) - margin) {
                    motions[size_t(bx)] = {int16_t(std::clamp(wantX, -limit, limit) * kSub),
                                           int16_t(std::clamp(wantY, -limit, limit) * kSub)};
                    costs[size_t(bx)] = std::max<uint16_t>(costs[size_t(bx)], kFilledCost * 64);
                }
            }
        }
        uint16_t* to = &out[size_t(by * in.width) * 4];
        for (int bx = 0; bx < in.width; bx += 4) {
            const int16x4x2_t v = vld2_s16(&motions[size_t(bx)].x);
            const auto half = [](float32x4_t value) { return vreinterpret_u16_f16(vcvt_f16_f32(value)); };
            const uint16x4x4_t texels{
                {half(vcvtq_n_f32_s32(vmovl_s16(v.val[0]), 5)), half(vcvtq_n_f32_s32(vmovl_s16(v.val[1]), 5)),
                 half(vcvtq_n_f32_u32(vmovl_u16(vld1_u16(&costs[size_t(bx)])), 6)), vdup_n_u16(0x3c00)}};
            uint16_t four[16];
            vst4_u16(four, texels);
            std::memcpy(to + bx * 4, four, size_t(std::min(4, in.width - bx)) * 8);
        }
    }
}

// kStaticTiles.
void CpuMotion::standingTiles(int fromRow, int toRow, int& detailed, int& stood) {
    const Plane &before = first().level[0], &after = second().level[0];
    const int width = gridWidth_[0];
    const uint8x16_t inside = vreinterpretq_u8_u64(vdupq_n_u64(0x00ffffffffffffffull)), step = vdupq_n_u8(10);
    for (int by = fromRow; by < toRow; ++by) {
        const Vector* motions = smooth_[0].row(by);
        const uint16_t *costF = smooth_[0].cost(by), *costB = smooth_[1].cost(by);
        uint16_t* out = &result_.still[size_t(by * width) * 4];
        for (int bx = 0; bx < width; bx += 2) {
            const uint8_t *a = before.row(by * 8) + bx * 8, *b = after.row(by * 8) + bx * 8;
            uint8x16_t moved = vdupq_n_u8(0), edges = moved, detail = moved;
            uint8x16_t p = vld1q_u8(a), q = vld1q_u8(b);
            for (int y = 0; y < 8; ++y) {
                const uint8x16_t belowP = y < 7 ? vld1q_u8(a + (y + 1) * before.stride) : p,
                                 belowQ = y < 7 ? vld1q_u8(b + (y + 1) * after.stride) : q;
                const uint8x16_t rightP = vandq_u8(vabdq_u8(p, vextq_u8(p, p, 1)), inside),
                                 rightQ = vandq_u8(vabdq_u8(q, vextq_u8(q, q, 1)), inside);
                const uint8x16_t downP = vabdq_u8(p, belowP), downQ = vabdq_u8(q, belowQ);
                const uint8x16_t apart = veorq_u8(p, q);
                moved = vorrq_u8(moved, apart);
                const uint8x16_t edge = vcgtq_u8(vmaxq_u8(vminq_u8(rightP, rightQ), vminq_u8(downP, downQ)), step);
                edges = vsubq_u8(edges, vbicq_u8(edge, vtstq_u8(apart, apart)));
                detail = vorrq_u8(detail, vcgtq_u8(vmaxq_u8(rightQ, downQ), step));
                p = belowP;
                q = belowQ;
            }
            const uint64x2_t movedBits = vreinterpretq_u64_u8(moved), detailBits = vreinterpretq_u64_u8(detail);
            const uint64x2_t edgeCounts = vpaddlq_u32(vpaddlq_u16(vpaddlq_u8(edges)));
            const uint64_t movedOf[2] = {vgetq_lane_u64(movedBits, 0), vgetq_lane_u64(movedBits, 1)};
            const uint64_t detailOf[2] = {vgetq_lane_u64(detailBits, 0), vgetq_lane_u64(detailBits, 1)};
            const uint64_t edgesOf[2] = {vgetq_lane_u64(edgeCounts, 0), vgetq_lane_u64(edgeCounts, 1)};
            for (int i = 0; i < 2 && bx + i < width; ++i) {
                float still = movedOf[i] ? 0.f : 1.f;
                const float cost = float(std::min(costF[bx + i], costB[bx + i])) / 64.f;
                if (movedOf[i] && cost >= 1.5f) {
                    uint32x4_t squareP = vdupq_n_u32(0), squareQ = squareP, product = squareP;
                    uint16x8_t sumP = vdupq_n_u16(0), sumQ = sumP;
                    for (int y = 0; y < 8; ++y) {
                        const uint8x8_t v = vld1_u8(a + y * before.stride + i * 8),
                                        w = vld1_u8(b + y * after.stride + i * 8);
                        sumP = vaddw_u8(sumP, v);
                        sumQ = vaddw_u8(sumQ, w);
                        squareP = vpadalq_u16(squareP, vmull_u8(v, v));
                        squareQ = vpadalq_u16(squareQ, vmull_u8(w, w));
                        product = vpadalq_u16(product, vmull_u8(v, w));
                    }
                    const float meanP = float(vaddlvq_u16(sumP)) / 64.f, meanQ = float(vaddlvq_u16(sumQ)) / 64.f;
                    const float varianceP = std::max(float(vaddvq_u32(squareP)) / 64.f - meanP * meanP, 0.f);
                    const float varianceQ = std::max(float(vaddvq_u32(squareQ)) / 64.f - meanQ * meanQ, 0.f);
                    const float covariance = float(vaddvq_u32(product)) / 64.f - meanP * meanQ;
                    if (covariance >= 0.f) {
                        // What is left of the new luma after the best contrast and brightness.
                        const float rest =
                            std::max(varianceQ - covariance * covariance / std::max(varianceP, 0.01f), 0.f);
                        if (rest < 0.49f * cost * cost && rest <= 0.3f * varianceQ + 4.f) still = 2.f;
                    }
                }
                const __fp16 texel[4] = {__fp16(still), __fp16(float(edgesOf[i]) / 64.f), 0, 0};
                std::memcpy(out + (bx + i) * 4, texel, sizeof(texel));
                if (detailOf[i]) {
                    ++detailed;
                    const Vector v = motions[bx + i];
                    stood += v.x * v.x + v.y * v.y < kSub * kSub / 4;
                }
            }
        }
    }
}
#endif
}  // namespace framegen
