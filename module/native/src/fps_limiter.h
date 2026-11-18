#pragma once
#include <cstdint>
namespace rtx {
double frameLimitHz();
uint64_t frameIntervalNs();
void paceFrame();
void registerFrameLimitHooks();
}
