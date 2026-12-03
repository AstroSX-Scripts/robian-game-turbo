#include "profile_config.h"
#include "log.h"
#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <fcntl.h>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace rtx {
namespace {
std::string trim(const std::string &value) {
    auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
}
bool integer(std::string value, unsigned base, uint32_t maximum, uint32_t &out) {
    if (value.size() > 2 && value[0] == '0' && (value[1] == 'x' || value[1] == 'X')) {
        value.erase(0, 2); base = 16;
    }
    if (value.empty()) return false;
    uint64_t result = 0;
    for (unsigned char c : value) {
        unsigned digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99;
        if (digit >= base) return false;
        result = result * base + digit;
        if (result > maximum) return false;
    }
    out = uint32_t(result); return true;
}
bool boolean(std::string value, uint32_t &out) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (value == "true" || value == "1") { out = 1; return true; }
    if (value == "false" || value == "0") { out = 0; return true; }
    return false;
}
bool version(const std::string &value, uint32_t &major, uint32_t &minor, uint32_t &patch) {
    std::istringstream stream(value);
    std::string part;
    uint32_t pieces[3]{}; unsigned count = 0;
    while (std::getline(stream, part, '.')) {
        if (count == 3 || !integer(part, 10, 1023, pieces[count])) return false;
        ++count;
    }
    if (count < 2 || value.back() == '.') return false;
    major = pieces[0]; minor = pieces[1]; patch = pieces[2]; return true;
}
bool text(const std::string &value, char (&target)[256]) {
    if (value.size() >= sizeof(target) || value.find('\0') != std::string::npos) return false;
    std::memcpy(target, value.c_str(), value.size() + 1); return true;
}
uint32_t identityField(const std::string &key) {
    static constexpr const char *keys[] = {"GPU_NAME", "GPU_VENDOR", "GPU_TYPE", "VENDOR_ID", "DEVICE_ID",
        "OPENGL_ES_VERSION", "VULKAN_VERSION", "GLSL_VERSION", "EGL_VERSION", "DRIVER_VERSION", "DRIVER_NAME", "DRIVER_INFO"};
    for (unsigned i = 0; i < sizeof(keys) / sizeof(*keys); ++i)
        if (key == keys[i]) return 1u << i;
    return 0;
}
}
bool validPackage(const std::string &package) {
    if (package.empty() || package.size() > 255 || package.front() == '.' || package.back() == '.' || package.find("..") != std::string::npos) return false;
    bool dot = false;
    for (unsigned char c : package) {
        if (c == '.') dot = true;
        else if (!std::isalnum(c) && c != '_') return false;
    }
    return dot;
}
bool readProperties(const std::string &path, std::string &out, int *error) {
    out.clear();
    if (error) *error = 0;
    int file = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (file < 0) { if (error) *error = errno; return false; }
    struct stat st{};
    int failure = fstat(file, &st) ? errno : !S_ISREG(st.st_mode) ? EINVAL : st.st_size > 8192 ? EFBIG : 0;
    if (failure) { if (error) *error = failure; close(file); return false; }
    char bytes[512];
    for (;;) {
        ssize_t n = read(file, bytes, sizeof(bytes));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 || out.size() + size_t(n) > 8192) {
            if (error) *error = n < 0 ? errno : EFBIG;
            close(file); out.clear(); return false;
        }
        if (!n) break;
        out.append(bytes, size_t(n));
    }
    close(file);
    if (out.compare(0, 3, "\xef\xbb\xbf") == 0) out.erase(0, 3);
    return true;
}
void parseProperties(const std::string &content, Settings &s, bool identity, overrides::Config *rules) {
    std::istringstream stream(content);
    std::string line;
    while (std::getline(stream, line)) {
        if (rules && overrides::parseLine(line, *rules)) continue;
        line = trim(line.substr(0, line.find('#')));
        auto equal = line.find('=');
        if (equal == std::string::npos) continue;
        auto key = trim(line.substr(0, equal));
        auto value = trim(line.substr(equal + 1));
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return char(std::toupper(c)); });
        if (value.size() >= 2 && ((value.front() == '"' && value.back() == '"') || (value.front() == '\'' && value.back() == '\''))) value = value.substr(1, value.size()-2);
        if (identity) {
            auto normalized = value;
            std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (normalized == "default" && identityField(key)) {
                uint32_t field = identityField(key);
                s.fields &= ~(field | (field == DriverVersion ? uint32_t(NumericDriverVersion) : 0u));
                continue;
            }
        }
        uint32_t number = 0, major = 0, minor = 0, patch = 0;
        bool valid = true; uint32_t field = 0;
        if (key == "ENABLED") {
            valid = boolean(value, number); s.enabled = valid ? number : 0;
        } else if (key == "GAME_FPS") {
            valid = integer(value, 10, 240, number);
            if (valid) s.gameFps = int32_t(number);
        } else if (key == "FPS_LIMIT") {
            valid = integer(value, 10, 10000, number); if (valid) s.fpsLimit = number;
        } else if (key == "CPU_FILE") {
            valid = boolean(value, number); if (valid) s.cpuFile = number;
        } else if (key == "FPS_OVERLAY") {
            valid = boolean(value, number); if (valid) s.fpsOverlay = number;
        } else if (key == "MOTION_BLUR") {
            valid = boolean(value, number); if (valid) s.motionBlur = number;
        } else if (key == "MOTION_BLUR_DEBUG") {
            valid = boolean(value, number); if (valid) s.motionBlurDebug = number;
        } else if (key == "MOTION_BLUR_STRENGTH") {
            char *end = nullptr;
            float strength = std::strtof(value.c_str(), &end);
            valid = !value.empty() && end == value.c_str() + value.size() && std::isfinite(strength) && strength >= 0 && strength <= 1;
            if (valid) s.motionBlurStrength = strength;
        } else if (key == "NULL_FG") {
            valid = boolean(value, number); if (valid) s.nullFg = number;
        } else if (key == "NULL_FG_FRAME_BLENDING") {
            valid = boolean(value, number); if (valid) s.nullFgFrameBlending = number;
        } else if (key == "NULL_FG_PRESENT_LOG") {
            valid = boolean(value, number); if (valid) s.nullFgPresentLog = number;
        } else if (key == "NULL_FG_PRESENT_PACING") {
            valid = boolean(value, number); if (valid) s.nullFgPresentPacing = number;
        } else if (key == "FRAMEGEN_LEVEL") {
            if (!value.empty() && (value[0] == 'x' || value[0] == 'X')) value.erase(0, 1);
            valid = integer(value, 10, 16, number) && number >= 1; if (valid) s.multiplier = number;
        } else if (lsfg::parseProperty(key, value, s.lsfg)) continue;
        else if (!identity || value.empty()) continue;
        else if (screen::parseProperty(key, value, s.screen)) continue;
        else if (key == "GPU_NAME") { valid = text(value, s.gpuName); field = GpuName; }
        else if (key == "GPU_VENDOR") { valid = text(value, s.gpuVendor); field = GpuVendor; }
        else if (key == "DRIVER_NAME") { valid = text(value, s.driverName); field = DriverName; }
        else if (key == "DRIVER_INFO") { valid = text(value, s.driverInfo); field = DriverInfo; }
        else if (key == "DRIVER_VERSION") {
            valid = text(value, s.driverVersion); field = DriverVersion;
            if (valid) {
                s.fields &= ~NumericDriverVersion;
                if (integer(value, 10, UINT32_MAX, number)) { s.driverNumber = number; s.fields |= NumericDriverVersion; }
            }
        } else if (key == "VENDOR_ID" || key == "DEVICE_ID") {
            valid = integer(value, 16, UINT32_MAX, number);
            field = key == "VENDOR_ID" ? VendorId : DeviceId;
            if (valid) { if (field == VendorId) s.vendorId = number; else s.deviceId = number; }
        } else if (key == "GPU_TYPE") {
            std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (value == "integrated gpu" || value == "integrated") number = 1;
            else if (value == "discrete gpu" || value == "discrete") number = 2;
            else if (value == "virtual gpu" || value == "virtual") number = 3;
            else if (value == "cpu") number = 4;
            else if (value == "other") number = 0;
            else valid = integer(value, 10, 4, number);
            if (valid) s.gpuType = number; field = GpuType;
        } else if (key == "OPENGL_ES_VERSION" || key == "GLSL_VERSION" || key == "EGL_VERSION" || key == "VULKAN_VERSION") {
            valid = version(value, major, minor, patch);
            if (key == "VULKAN_VERSION") {
                valid = valid && major == 1 && minor <= 4;
                if (valid) s.vulkanVersion = (major << 22) | (minor << 12) | patch;
                field = VulkanVersion;
            } else if (key == "OPENGL_ES_VERSION") {
                valid = valid && ((major == 1 && minor <= 1) || (major == 2 && minor == 0) || (major == 3 && minor <= 2));
                if (valid) { s.glesMajor = major; s.glesMinor = minor; } field = GlesVersion;
            } else if (key == "GLSL_VERSION") {
                valid = valid && ((major == 1 && minor == 0) || (major == 3 && (minor == 0 || minor == 10 || minor == 20)));
                if (valid) { s.glslMajor = major; s.glslMinor = minor; } field = GlslVersion;
            } else {
                valid = valid && major == 1 && minor <= 5;
                if (valid) { s.eglMajor = major; s.eglMinor = minor; } field = EglVersion;
            }
        } else continue;
        if (valid && field) s.fields |= field;
        if (!valid) RTX_WARN("[Settings] invalid %s; retaining supported value or disabling an invalid ENABLED field", key.c_str());
    }
}
}
