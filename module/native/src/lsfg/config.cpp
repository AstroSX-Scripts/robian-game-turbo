#include "config.h"
#include "../log.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace rtx::lsfg {
bool parseProperty(const std::string &key, const std::string &value, Config &s) {
    auto lower = value;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    bool valid = false;
    if (key == "FRAMEGEN_BACKEND") {
        if (lower == "lsfg") { s.engine = Lossless; valid = true; }
        else if (lower == "legacy") { s.engine = Legacy; valid = true; }
        else if (lower == "off") { s.engine = Off; valid = true; }
    } else if (key == "LSFG_DLL_PATH") {
        valid = !value.empty() && value.front() == '/' && value.size() < sizeof(s.dllPath) && value.find('\0') == value.npos;
        if (valid) std::memcpy(s.dllPath, value.c_str(), value.size() + 1);
    } else if (key == "LSFG_FLOW_SCALE") {
        char *end = nullptr;
        float scale = std::strtof(value.c_str(), &end);
        valid = !value.empty() && end && !*end && std::isfinite(scale) && scale >= .25f && scale <= 1.f;
        if (valid) s.flowScale = scale;
    } else if (key == "LSFG_MEMORY_MIB") {
        valid = !value.empty() && value.find_first_not_of("0123456789") == value.npos && value.size() <= 4;
        auto size = valid ? std::strtoul(value.c_str(), nullptr, 10) : 0;
        valid = valid && size >= 64 && size <= 1024;
        if (valid) s.memoryMiB = uint32_t(size);
    } else {
        uint32_t *field = key == "LSFG_PERFORMANCE" ? &s.performance : key == "LSFG_FP16" ? &s.fp16 :
            key == "LSFG_HDR" ? &s.hdr : key == "LSFG_ADAPTIVE" ? &s.adaptive : key == "LSFG_LOG_STATS" ? &s.stats : nullptr;
        if (!field) return false;
        if (lower == "true" || lower == "1") { *field = 1; valid = true; }
        else if (lower == "false" || lower == "0") { *field = 0; valid = true; }
    }
    if (!valid) RTX_WARN("[LSFG] invalid %s; retaining preceding value", key.c_str());
    return true;
}
}
