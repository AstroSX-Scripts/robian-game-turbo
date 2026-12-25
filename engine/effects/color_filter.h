#pragma once

// The filters of a game's active filter profile (the FILTER_* settings), and
// how they are packed for colorCorrect() in color_shaders.h.

#include <algorithm>
#include <cmath>

namespace virtual_blur {

// In the units of the settings.
struct ColorFilterValues {
    int red = 255, green = 255, blue = 255;  // 0..255
    int saturation = 100;                    // 0..200 percent
    // -100..100.
    int exposure = 0, contrast = 0, vibrance = 0, temperature = 0, tint = 0, shadows = 0, highlights = 0;
    int hue = 0;  // -180..180 degrees
    // Hue, saturation and lightness of red, yellow, green, cyan, blue and
    // magenta, -100..100: the hues 0-5, the saturations 6-11, the lightnesses 12-17.
    int bands[18] = {};
};

// The values colorCorrect() takes. The defaults change nothing.
struct ColorFilter {
    float correction[4] = {1.f, 1.f, 1.f, 1.f};  // a gain per channel, the saturation
    float tone[4] = {};                           // contrast, shadows, highlights, vibrance, -1..1
    // The 18 bands of ColorFilterValues in -1..1, the hue of the whole image
    // in half turns, and 1 when any of them is set.
    float bands[20] = {};

    bool operator==(const ColorFilter& other) const {
        return std::equal(correction, correction + 4, other.correction) && std::equal(tone, tone + 4, other.tone) &&
               std::equal(bands, bands + 20, other.bands);
    }
    bool operator!=(const ColorFilter& other) const { return !(*this == other); }
    bool identity() const { return *this == ColorFilter{}; }
};

inline ColorFilter colorFilter(const ColorFilterValues& values) {
    const auto unit = [](int value) { return float(std::clamp(value, -100, 100)) / 100.f; };
    // Exposure is up to a stop either way. Temperature trades red for blue
    // and tint green for magenta, by up to a fifth.
    const float exposure = std::exp2(unit(values.exposure));
    const float warm = .2f * unit(values.temperature), magenta = .2f * unit(values.tint);
    ColorFilter filter;
    filter.correction[0] = float(std::clamp(values.red, 0, 255)) / 255.f * (1.f + warm) * exposure;
    filter.correction[1] = float(std::clamp(values.green, 0, 255)) / 255.f * (1.f - magenta) * exposure;
    filter.correction[2] = float(std::clamp(values.blue, 0, 255)) / 255.f * (1.f - warm) * exposure;
    filter.correction[3] = float(std::clamp(values.saturation, 0, 200)) / 100.f;
    filter.tone[0] = unit(values.contrast);
    filter.tone[1] = unit(values.shadows);
    filter.tone[2] = unit(values.highlights);
    filter.tone[3] = unit(values.vibrance);
    bool any = values.hue != 0;
    for (int i = 0; i < 18; ++i) {
        filter.bands[i] = unit(values.bands[i]);
        any = any || values.bands[i] != 0;
    }
    filter.bands[18] = float(std::clamp(values.hue, -180, 180)) / 180.f;
    filter.bands[19] = any ? 1.f : 0.f;
    return filter;
}

}  // namespace virtual_blur
