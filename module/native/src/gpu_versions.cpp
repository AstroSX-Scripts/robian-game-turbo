#include "gpu_versions.h"
#include "settings.h"
#include "log.h"
#include <GLES3/gl3.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <mutex>
#include <set>
#include <string>

namespace rtx {
namespace {
std::mutex stringsMutex;
std::set<std::string> strings;
std::atomic<uint32_t> clamped{0};
const char *keep(std::string value) {
    std::lock_guard<std::mutex> lock(stringsMutex);
    return strings.emplace(std::move(value)).first->c_str();
}
struct Version {
    unsigned major = 0, minor = 0;
    const char *digits = nullptr, *tail = nullptr;
};
bool parse(const char *real, Version &value) {
    if (!real) return false;
    const char *digits = real;
    while (*digits && !std::isdigit(static_cast<unsigned char>(*digits))) ++digits;
    int consumed = 0;
    if (std::sscanf(digits, "%u.%u%n", &value.major, &value.minor, &consumed) != 2) return false;
    value.digits = digits; value.tail = digits + consumed; return true;
}
void select(unsigned realMajor, unsigned realMinor, unsigned &major, unsigned &minor, uint32_t field, const char *name) {
    if (major < realMajor || (major == realMajor && minor <= realMinor)) return;
    if (!(clamped.fetch_or(field) & field))
        RTX_INFO("[Versions] %s requested=%u.%u reported=%u.%u (actual driver limit)", name, major, minor, realMajor, realMinor);
    major = realMajor; minor = realMinor;
}
}
const char *reportedGlVersion(const char *real, bool shading) {
    const auto &s = settings();
    uint32_t field = shading ? GlslVersion : GlesVersion;
    if (!real || !(s.fields & (field | (shading ? 0u : uint32_t(DriverVersion))))) return real;
    Version actual;
    if (!parse(real, actual)) return real;
    unsigned major = actual.major, minor = actual.minor;
    if (s.fields & field) {
        major = shading ? s.glslMajor : s.glesMajor;
        minor = shading ? s.glslMinor : s.glesMinor;
        select(actual.major, actual.minor, major, minor, field, shading ? "GLSL" : "GLES");
    }
    char number[48];
    std::snprintf(number, sizeof(number), shading ? "%u.%02u" : "%u.%u", major, minor);
    std::string out(real, size_t(actual.digits - real));
    out += number;
    if (!shading && (s.fields & DriverVersion)) {
        if (*s.driverVersion) { out += ' '; out += s.driverVersion; }
    } else out += actual.tail;
    return keep(std::move(out));
}
bool reportedGlInteger(const char *realVersion, unsigned name, int &value) {
    const auto &s = settings();
    if (!(s.fields & GlesVersion) || (name != GL_MAJOR_VERSION && name != GL_MINOR_VERSION)) return false;
    Version actual;
    if (!parse(realVersion, actual) || actual.major < 3) return false;
    unsigned major = s.glesMajor, minor = s.glesMinor;
    select(actual.major, actual.minor, major, minor, GlesVersion, "GLES");
    value = int(name == GL_MAJOR_VERSION ? major : minor); return true;
}
const char *reportedEglVersion(const char *real) {
    const auto &s = settings();
    if (!real || !(s.fields & EglVersion)) return real;
    Version actual;
    if (!parse(real, actual)) return real;
    unsigned major = s.eglMajor, minor = s.eglMinor;
    select(actual.major, actual.minor, major, minor, EglVersion, "EGL");
    return keep(std::to_string(major) + "." + std::to_string(minor) + actual.tail);
}
void reportedEglNumbers(int &major, int &minor) {
    const auto &s = settings();
    if (!(s.fields & EglVersion) || major < 0 || minor < 0) return;
    unsigned selectedMajor = s.eglMajor, selectedMinor = s.eglMinor;
    select(unsigned(major), unsigned(minor), selectedMajor, selectedMinor, EglVersion, "EGL");
    major = int(selectedMajor); minor = int(selectedMinor);
}
uint32_t reportedVulkanVersion(uint32_t real) {
    const auto &s = settings();
    if (!(s.fields & VulkanVersion)) return real;
    if (s.vulkanVersion > real && !(clamped.fetch_or(VulkanVersion) & VulkanVersion))
        RTX_INFO("[Versions] Vulkan requested=0x%x reported=0x%x (actual driver limit)", s.vulkanVersion, real);
    return std::min(real, s.vulkanVersion);
}
}
