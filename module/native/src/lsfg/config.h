#pragma once
#include <cstdint>
#include <string>

namespace rtx::lsfg {
enum Engine : uint32_t { Legacy = 0, Lossless = 1, Off = 2, Null = 3 };
struct Config {
    uint32_t engine = Lossless, performance = 1, fp16 = 0, hdr = 0;
    uint32_t adaptive = 1, stats = 0, memoryMiB = 256;
    float flowScale = 0.5f;
    char dllPath[512] = "/sdcard/lossless.dll";
};
bool parseProperty(const std::string &key, const std::string &value, Config &config);
}
