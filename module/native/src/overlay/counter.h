#pragma once
#include <cstdint>
#include <vector>

namespace rtx::overlay {
struct Counter {
    uint32_t width = 0, height = 0, scale = 1;
    uint64_t since = 0, last = 0, native = 0, generated = 0, revision = 0;
    double nativeRate = 0, generatedRate = 0;
    bool measured = false;
    std::vector<uint8_t> pixels;
    void initialize(uint32_t surfaceWidth, uint32_t surfaceHeight);
    void update(uint64_t now, uint64_t nativeCount, uint64_t generatedCount);
    void copy(void *destination, bool bgra = false, bool bottomUp = false) const;
private:
    void render();
};
}
