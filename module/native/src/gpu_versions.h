#pragma once
#include <cstdint>
namespace rtx {
const char *reportedGlVersion(const char *real, bool shading);
bool reportedGlInteger(const char *realVersion, unsigned name, int &value);
const char *reportedEglVersion(const char *real);
void reportedEglNumbers(int &major, int &minor);
uint32_t reportedVulkanVersion(uint32_t real);
}
