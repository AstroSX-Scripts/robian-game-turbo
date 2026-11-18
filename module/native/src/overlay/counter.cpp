#include "counter.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

namespace rtx::overlay {
namespace {
std::array<uint8_t, 7> glyph(char c) {
    switch (c) {
        case '0': return {14,17,19,21,25,17,14};
        case '1': return {4,12,4,4,4,4,14};
        case '2': return {14,17,1,2,4,8,31};
        case '3': return {30,1,1,14,1,1,30};
        case '4': return {2,6,10,18,31,2,2};
        case '5': return {31,16,16,30,1,1,30};
        case '6': return {14,16,16,30,17,17,14};
        case '7': return {31,1,2,4,8,8,8};
        case '8': return {14,17,17,14,17,17,14};
        case '9': return {14,17,17,15,1,1,14};
        case 'A': return {14,17,17,31,17,17,17};
        case 'B': return {30,17,17,30,17,17,30};
        case 'D': return {30,17,17,17,17,17,30};
        case 'E': return {31,16,16,30,16,16,31};
        case 'G': return {14,17,16,23,17,17,15};
        case 'I': return {14,4,4,4,4,4,14};
        case 'L': return {16,16,16,16,16,16,31};
        case 'M': return {17,27,21,21,17,17,17};
        case 'N': return {17,25,21,19,17,17,17};
        case 'O': return {14,17,17,17,17,17,14};
        case 'R': return {30,17,17,30,20,18,17};
        case 'S': return {15,16,16,14,1,1,30};
        case 'T': return {31,4,4,4,4,4,4};
        case 'U': return {17,17,17,17,17,17,14};
        case 'V': return {17,17,17,17,17,10,4};
        case '/': return {1,1,2,4,8,16,16};
        case '-': return {0,0,0,31,0,0,0};
        default: return {};
    }
}
}
void Counter::initialize(uint32_t surfaceWidth, uint32_t surfaceHeight) {
    scale = surfaceWidth >= 960 && surfaceHeight >= 144 ? 3 : surfaceWidth >= 400 && surfaceHeight >= 96 ? 2 : 1;
    width = std::min(surfaceWidth, 122u * scale);
    height = std::min(surfaceHeight, 39u * scale);
    pixels.resize(size_t(width) * height * 4);
    render();
}
void Counter::update(uint64_t now, uint64_t nativeCount, uint64_t generatedCount) {
    bool gap = last && now - last > 1000000000;
    last = now;
    if (!since || gap || nativeCount < native || generatedCount < generated) {
        since = now; native = nativeCount; generated = generatedCount;
        measured = false; render(); return;
    }
    if (now - since < 500000000) return;
    double seconds = double(now - since) / 1e9;
    nativeRate = double(nativeCount - native) / seconds;
    generatedRate = double(generatedCount - generated) / seconds;
    measured = true;
    since = now; native = nativeCount; generated = generatedCount;
    render();
}
void Counter::render() {
    if (pixels.empty()) return;
    for (size_t i = 0; i < pixels.size(); i += 4) {
        pixels[i] = pixels[i+1] = pixels[i+2] = 12; pixels[i+3] = 255;
    }
    auto text = [&](unsigned line, const char *value, std::array<uint8_t, 3> color) {
        uint32_t x = 2 * scale, y = (2 + line * 9) * scale;
        for (; *value; ++value, x += 6 * scale) {
            auto rows = glyph(*value);
            for (uint32_t row = 0; row < 7; ++row) for (uint32_t col = 0; col < 5; ++col) {
                if (!(rows[row] & (1u << (4-col)))) continue;
                for (uint32_t dy = 0; dy < scale; ++dy) for (uint32_t dx = 0; dx < scale; ++dx) {
                    uint32_t px = x + col * scale + dx, py = y + row * scale + dy;
                    if (px >= width || py >= height) continue;
                    size_t at = (size_t(py) * width + px) * 4;
                    std::copy(color.begin(), color.end(), pixels.begin() + at);
                }
            }
        }
    };
    text(0, "SUBMIT/S", {160,180,200});
    bool compact = width < 110 * scale, narrow = width < 80 * scale;
    const char *labels[] = {narrow ? "ALL" : "TOTAL", narrow ? "NAT" : "NATIVE", compact ? "GEN" : "GENERATED"};
    int labelWidth = narrow ? 3 : compact ? 6 : 9;
    int numberWidth = compact ? 4 : 7;
    double rates[] = {nativeRate + generatedRate, nativeRate, generatedRate};
    for (unsigned i = 0; i < 3; ++i) {
        char line[48];
        if (measured) std::snprintf(line, sizeof(line), "%-*s %*.0f", labelWidth, labels[i], numberWidth, std::min(rates[i], compact ? 9999.0 : 9999999.0));
        else std::snprintf(line, sizeof(line), "%-*s %*s", labelWidth, labels[i], numberWidth, "-");
        text(i+1, line, i == 0 ? std::array<uint8_t,3>{100,255,150} : std::array<uint8_t,3>{240,240,240});
    }
    ++revision;
}
void Counter::copy(void *destination, bool bgra, bool bottomUp) const {
    auto *out = static_cast<uint8_t *>(destination);
    if (!bgra && !bottomUp) { std::memcpy(out, pixels.data(), pixels.size()); return; }
    for (uint32_t y = 0; y < height; ++y) {
        const auto *row = pixels.data() + size_t(bottomUp ? height - 1 - y : y) * width * 4;
        for (uint32_t x = 0; x < width; ++x) {
            *out++ = row[x*4 + (bgra ? 2 : 0)]; *out++ = row[x*4+1];
            *out++ = row[x*4 + (bgra ? 0 : 2)]; *out++ = 255;
        }
    }
}
}
