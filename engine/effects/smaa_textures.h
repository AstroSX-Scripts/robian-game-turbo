#pragma once
#include <cstdint>

// SMAA's precomputed lookup textures (smaa/AreaTex.h and smaa/SearchTex.h,
// from https://github.com/iryoku/smaa; MIT, see SMAA-LICENSE), rows first.
namespace virtual_blur {
// R8G8, 160 x 560.
constexpr int smaaAreaWidth = 160, smaaAreaHeight = 560;
extern const unsigned char* const smaaAreaTexture;
// R8, 64 x 16.
constexpr int smaaSearchWidth = 64, smaaSearchHeight = 16;
extern const unsigned char* const smaaSearchTexture;
}  // namespace virtual_blur
