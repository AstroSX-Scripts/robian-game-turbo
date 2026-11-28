#include "settings.h"
#include <cmath>
#include "profile_config.h"
#include "cpu_file.h"
#ifdef RTX_FRAME_GENERATION
#include "lsfg/shaders.h"
#endif
#include <sys/types.h>
#include "zygisk.hpp"
#include "log.h"
#include <atomic>
#include <cerrno>
#include <cstring>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <type_traits>
#include <utility>
#include <unistd.h>

namespace rtx {
namespace {
constexpr uint32_t wireMagic = 0x52475419, protocol = 14;
Settings current;
std::string currentPackage;
struct Request {
    uint32_t magic = wireMagic, version = protocol, user = 0;
    char package[256]{};
};
struct Reply {
    uint32_t magic = wireMagic, version = protocol, configured = 0;
    uint32_t cpuInfoReady = 0, cpuInfoBytes = 0;
    uint32_t overrideBytes = 0;
    uint32_t shaderBytes = 0;
    Settings value;
};
static_assert(std::is_trivially_copyable<Reply>::value && sizeof(Reply) <= 4096);
bool receive(int socket, void *buffer, size_t bytes, const char *phase) {
    auto *data = static_cast<char *>(buffer);
    size_t done = 0;
    while (done < bytes) {
        ssize_t n = read(socket, data + done, bytes - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            int error = n < 0 ? errno : 0;
            RTX_WARN("[SettingsIPC] %s received=%zu/%zu errno=%d (%s)", phase, done, bytes, error,
                error ? std::strerror(error) : "peer closed; check companion loading and reboot after module updates");
            return false;
        }
        done += size_t(n);
    }
    return true;
}
bool sendAll(int socket, const void *buffer, size_t bytes, const char *phase) {
    auto *data = static_cast<const char *>(buffer);
    size_t done = 0;
    while (done < bytes) {
        ssize_t n = send(socket, data + done, bytes - done, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            int error = n < 0 ? errno : 0;
            RTX_WARN("[SettingsIPC] %s sent=%zu/%zu errno=%d (%s)", phase, done, bytes, error,
                error ? std::strerror(error) : "zero-byte send");
            return false;
        }
        done += size_t(n);
    }
    return true;
}
void timeout(int socket) {
    timeval value{30, 0};
    if (setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &value, sizeof(value)) < 0) {
        int error = errno;
        RTX_WARN("[SettingsIPC] receive timeout setup errno=%d (%s)", error, std::strerror(error));
    }
    if (setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &value, sizeof(value)) < 0) {
        int error = errno;
        RTX_WARN("[SettingsIPC] send timeout setup errno=%d (%s)", error, std::strerror(error));
    }
}
Reply readProfile(const Request &request, std::string &cpuContent, std::string &overrideContent, std::string &shaderContent) {
    Reply reply;
    std::string package(request.package);
    if (request.user > 21474 || !validPackage(package)) return reply;
    std::string directory = request.user == 0 ? "/data/data/" : "/data/user/" + std::to_string(request.user) + "/";
    directory += "com.yassernull.rootgameturbo/files/config/";
    std::string profile;
    int error = 0;
    if (!readProperties(directory + package, profile, &error)) {
        if (error != ENOENT && error != ENOTDIR)
            RTX_WARN("[SettingsFile] path=%s%s errno=%d (%s)", directory.c_str(), package.c_str(), error, std::strerror(error));
        return reply;
    }
    Settings parsed;
    overrides::Config rules;
    parsed.enabled = 1;
    std::string global;
    bool found = request.user == 0 && readProperties("/sdcard/settings.prop", global);
    if (!found) found = readProperties("/data/media/" + std::to_string(request.user) + "/settings.prop", global);
    if (found) parseProperties(global, parsed, false, &rules);
    uint32_t master = parsed.enabled;
    parsed.enabled = 0;
    parseProperties(profile, parsed, true, &rules);
    parsed.enabled = master && parsed.enabled;
    reply.configured = 1; reply.value = parsed;
    if (parsed.enabled) {
        overrideContent = overrides::encode(rules);
        reply.overrideBytes = uint32_t(overrideContent.size());
    }
    if (parsed.enabled && parsed.cpuFile && cpu::readContent(request.user, cpuContent)) {
        reply.cpuInfoReady = 1;
        reply.cpuInfoBytes = uint32_t(cpuContent.size());
    }
#ifdef RTX_FRAME_GENERATION
    if (parsed.enabled && !parsed.nullFg && parsed.multiplier > 1 && parsed.lsfg.engine == lsfg::Lossless &&
        lsfg::loadShaderBundle(parsed.lsfg, request.user, shaderContent)) reply.shaderBytes = uint32_t(shaderContent.size());
#endif
    return reply;
}
}
const Settings &settings() { return current; }
const char *packageName() { return currentPackage.c_str(); }
void settingsCompanion(int socket) {
    static std::atomic<bool> announced{false};
    if (!announced.exchange(true)) RTX_INFO("[SettingsCompanion] online build=40 protocol=%u requestBytes=%zu replyBytes=%zu", protocol, sizeof(Request), sizeof(Reply));
    timeout(socket);
    Request request;
    if (!receive(socket, &request, sizeof(request), "companion request")) return;
    if (request.magic != wireMagic || request.version != protocol || !std::memchr(request.package, 0, sizeof(request.package))) {
        RTX_WARN("[SettingsIPC] invalid request magic=0x%x protocol=%u; reboot after updating the module", request.magic, request.version);
        return;
    }
    std::string cpuContent, overrideContent, shaderContent;
    Reply reply = readProfile(request, cpuContent, overrideContent, shaderContent);
    if (!sendAll(socket, &reply, sizeof(reply), "companion reply")) return;
    if (reply.cpuInfoBytes && !sendAll(socket, cpuContent.data(), cpuContent.size(), "companion cpuinfo")) return;
    if (reply.overrideBytes && !sendAll(socket, overrideContent.data(), overrideContent.size(), "companion overrides")) return;
    if (reply.shaderBytes) sendAll(socket, shaderContent.data(), shaderContent.size(), "companion LSFG shaders");
}
bool loadSettings(zygisk::Api *api, const char *package, uint32_t uid) {
    current = {}; currentPackage = package ? package : "";
    cpu::setContent({});
    overrides::setConfig({});
#ifdef RTX_FRAME_GENERATION
    lsfg::clearShaders();
#endif
    if (!validPackage(currentPackage)) return false;
    Request request;
    request.user = uid / 100000;
    std::memcpy(request.package, currentPackage.c_str(), currentPackage.size() + 1);
    errno = 0;
    int socket = api->connectCompanion();
    int connectionError = errno;
    Reply reply;
    std::string cpuContent, overrideContent, shaderContent;
    overrides::Config rules;
    bool valid = false;
    if (socket >= 0) {
        timeout(socket);
        valid = sendAll(socket, &request, sizeof(request), "app request") &&
            receive(socket, &reply, sizeof(uint32_t) * 2, "app reply header");
        if (valid && (reply.magic != wireMagic || reply.version != protocol)) {
            RTX_WARN("[SettingsIPC] incompatible companion magic=0x%x protocol=%u expected=0x%x/%u; reboot after updating the module",
                reply.magic, reply.version, wireMagic, protocol);
            valid = false;
        }
        if (valid) valid = receive(socket, reinterpret_cast<char *>(&reply) + sizeof(uint32_t) * 2,
            sizeof(reply) - sizeof(uint32_t) * 2, "app reply body");
        if (valid && (reply.cpuInfoReady > 1 || reply.cpuInfoBytes > cpu::maxContentBytes ||
            reply.shaderBytes > 32 * 1024 * 1024 ||
            (reply.shaderBytes && (reply.configured != 1 || reply.value.enabled != 1 || reply.value.lsfg.engine != lsfg::Lossless)) ||
            reply.overrideBytes > overrides::maxWireBytes ||
            (reply.overrideBytes && (reply.configured != 1 || reply.value.enabled != 1)) ||
            (!reply.cpuInfoReady && reply.cpuInfoBytes) ||
            (reply.cpuInfoReady && (reply.configured != 1 || reply.value.enabled != 1 || reply.value.cpuFile != 1)))) {
            RTX_WARN("[SettingsIPC] invalid payload cpuReady=%u cpuBytes=%u overrideBytes=%u",
                reply.cpuInfoReady, reply.cpuInfoBytes, reply.overrideBytes);
            valid = false;
        }
        if (valid && reply.cpuInfoBytes) {
            cpuContent.resize(reply.cpuInfoBytes);
            valid = receive(socket, cpuContent.data(), cpuContent.size(), "app cpuinfo");
        }
        if (valid && reply.overrideBytes) {
            overrideContent.resize(reply.overrideBytes);
            valid = receive(socket, overrideContent.data(), overrideContent.size(), "app overrides") &&
                overrides::decode(overrideContent, rules);
            if (!valid) RTX_WARN("[SettingsIPC] override payload unavailable or invalid");
        }
#ifdef RTX_FRAME_GENERATION
        if (valid && reply.shaderBytes) {
            shaderContent.resize(reply.shaderBytes);
            bool loaded = receive(socket, shaderContent.data(), shaderContent.size(), "app LSFG shaders") &&
                lsfg::acceptShaderBundle(shaderContent);
            if (!loaded) RTX_WARN("[LSFG] shader payload unavailable or invalid; native presentation retained");
        }
#endif
        close(socket);
    } else {
        RTX_WARN("[SettingsIPC] connectCompanion failed package=%s errno=%d (%s)", currentPackage.c_str(), connectionError,
            connectionError ? std::strerror(connectionError) : "API returned no descriptor; inspect Zygisk companion startup logs");
    }
    if (valid && (reply.configured > 1 || reply.value.enabled > 1 || reply.value.cpuFile > 1 || reply.value.nullFg > 1 || reply.value.fpsOverlay > 1 || reply.value.motionBlur > 1 || reply.value.motionBlurDebug > 1 || reply.value.nullFgFrameBlending > 1 || reply.value.nullFgPresentLog > 1 || reply.value.nullFgPresentPacing > 1 ||
        !std::isfinite(reply.value.motionBlurStrength) || reply.value.motionBlurStrength < 0 || reply.value.motionBlurStrength > 1 ||
        reply.value.fpsLimit > 10000 || reply.value.multiplier < 1 || reply.value.multiplier > 16 || reply.value.screen.modeCount > screen::maxModes ||
        reply.value.lsfg.engine > lsfg::Off || reply.value.lsfg.performance > 1 || reply.value.lsfg.fp16 > 1 || reply.value.lsfg.hdr > 1 ||
        reply.value.lsfg.adaptive > 1 || reply.value.lsfg.stats > 1 || !std::isfinite(reply.value.lsfg.flowScale) || reply.value.lsfg.flowScale < .25f || reply.value.lsfg.flowScale > 1.f ||
        reply.value.lsfg.memoryMiB < 64 || reply.value.lsfg.memoryMiB > 1024 || !std::memchr(reply.value.lsfg.dllPath, 0, sizeof(reply.value.lsfg.dllPath)))) {
        RTX_WARN("[SettingsIPC] invalid reply configured=%u enabled=%u fpsLimit=%u multiplier=%u", reply.configured,
            reply.value.enabled, reply.value.fpsLimit, reply.value.multiplier);
        valid = false;
    }
    if (!valid) {
        RTX_WARN("[Settings] profile lookup failed for %s; no hooks installed", currentPackage.c_str());
        return false;
    }
    if (!reply.configured) return false;
    current = reply.value;
    cpu::setContent(std::move(cpuContent), reply.cpuInfoReady == 1);
    overrides::setConfig(std::move(rules));
    current.gpuName[255] = current.gpuVendor[255] = current.driverVersion[255] = current.driverName[255] = current.driverInfo[255] = 0;
    if (current.fpsOverlay) RTX_INFO("[FPSOverlay] enabled; SUBMIT/S shows successful native plus generated submissions, not displayed FPS; restart required");
    if (motionBlurEnabled()) RTX_INFO("[MotionBlur] selected strength=%.2f debug=%u; experimental directional screen effect; Vulkan/GLES surface checks pending; no FPS increase", current.motionBlurStrength, current.motionBlurDebug);
    if (motionBlurEnabled() && current.motionBlurDebug) RTX_INFO("[MotionBlur.Debug] left half shows estimated motion: red=X green=Y blue=confidence; right half shows blur; static/invalid flow is neutral yellow; diagnostic colors are not blur");
    if (current.nullFg) RTX_INFO("[NullFG] selected x2 target=%.3f generationAllowed=%d; positive FPS_LIMIT or SCREEN_FPS required; DLL not required; changes apply after app restart", frameLimitHz(), int(framegenPolicyAllowsGeneration()));
    if (current.nullFg) RTX_INFO("[NullFG] frameBlending=%u method=%s; frame blending uses a 50/50 adjacent native pair without motion estimation; FPS target and native regression guards retained", current.nullFgFrameBlending, nullFgFrameBlending() ? "blend" : "motion");
    if (current.nullFg) RTX_INFO("[NullFG.Display] selected verbose=%u legacyPacingRequested=%u blockingOutputWait=0; platform feedback optional; composition latch and physical display confirmation are separate; accepted submissions do not prove unique displayed content", current.nullFgPresentLog, current.nullFgPresentPacing);
    RTX_INFO("[Settings] package=%s ENABLED=%s FPS_LIMIT=%u FRAMEGEN_LEVEL=x%u NULL_FG=%s effectiveFrameGen=x%u CPU_FILE=%s profileFields=0x%x; changes apply after app restart",
        packageName(), current.enabled ? "true" : "false", current.fpsLimit, current.multiplier, current.nullFg ? "true" : "false", framegenMultiplier(), current.cpuFile ? "true" : "false", current.fields);
    if (!overrides::config().empty()) RTX_INFO("[Overrides] loaded prop=%zu system=%zu global=%zu secure=%zu",
        overrides::count(overrides::Kind::Property), overrides::count(overrides::Kind::System),
        overrides::count(overrides::Kind::Global), overrides::count(overrides::Kind::Secure));
    return current.enabled;
}
}
