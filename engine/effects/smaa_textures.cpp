#include "smaa_textures.h"
#include "smaa/AreaTex.h"
#include "smaa/SearchTex.h"

namespace virtual_blur {
static_assert(sizeof(areaTexBytes) == smaaAreaWidth * smaaAreaHeight * 2, "SMAA area texture size");
static_assert(sizeof(searchTexBytes) == smaaSearchWidth * smaaSearchHeight, "SMAA search texture size");
extern const unsigned char* const smaaAreaTexture = areaTexBytes;
extern const unsigned char* const smaaSearchTexture = searchTexBytes;
}  // namespace virtual_blur
