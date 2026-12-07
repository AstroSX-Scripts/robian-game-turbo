#include "settings.h"
#include <cmath>
#include "profile_config.h"
#include "cpu_file.h"
#include <sys/types.h>
#include "zygisk.hpp"
#include "log.h"
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/xattr.h>
#include <type_traits>
#include <utility>
#include <unistd.h>

namespace rtx {
namespace {
constexpr uint32_t wireMagic = 0x52475419, fpsMagic = 0x52475446, protocol = 16;
Settings current;
std::string currentPackage;
std::string currentProfile;
struct Request {
    uint32_t magic = wireMagic, version = protocol, user = 0;
    char package[256]{};
};
struct Reply {
    uint32_t magic = wireMagic, version = protocol, configured = 0;
    uint32_t cpuInfoReady = 0, cpuInfoBytes = 0;
    uint32_t overrideBytes = 0;
    uint32_t profileBytes = 0;
    // 1: the companion keeps this connection open to publish frame counters.
    uint32_t keepOpen = 0;
    Settings value;
};
struct FpsMessage {
    uint32_t magic = fpsMagic;
    int32_t nativeFps = 0, generatedFps = 0, displayedFps = -1;
    uint32_t pid = 0;
};
static_assert(std::is_trivially_copyable<Reply>::value && sizeof(Reply) <= 4096);
static_assert(std::is_trivially_copyable<FpsMessage>::value);
constexpr uint32_t maxProfileBytes = 8192;
int fpsSocket = -1;
std::mutex fpsMutex;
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
std::string profileDirectory(const Request &request) {
    std::string directory = request.user == 0 ? "/data/data/" : "/data/user/" + std::to_string(request.user) + "/";
    return directory + "com.yassernull.rootgameturbo/files/config/";
}
Reply readProfile(const Request &request, std::string &cpuContent, std::string &overrideContent, std::string &profile) {
    Reply reply;
    std::string package(request.package);
    if (request.user > 21474 || !validPackage(package)) return reply;
    std::string directory = profileDirectory(request);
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
    if (found) parseProperties(global, parsed, &rules);
    uint32_t master = parsed.enabled;
    parsed.enabled = 0;
    parseProperties(profile, parsed, &rules);
    parsed.enabled = master && parsed.enabled;
    reply.configured = 1; reply.value = parsed;
    if (parsed.enabled) {
        overrideContent = overrides::encode(rules);
        reply.overrideBytes = uint32_t(overrideContent.size());
        reply.profileBytes = uint32_t(profile.size());
        // Only a profile with the counter on needs the connection afterwards.
        reply.keepOpen = profile.find("VIRTUAL_FPS_OVERLAY=true") != std::string::npos;
    } else profile.clear();
    if (parsed.enabled && parsed.cpuFile && cpu::readContent(request.user, cpuContent)) {
        reply.cpuInfoReady = 1;
        reply.cpuInfoBytes = uint32_t(cpuContent.size());
    }
    return reply;
}
// Writes <profile>.fps.<pid> where the app's floating counter looks for it. The
// companion is root, so the file is handed to the app's user and label.
void writeFps(const std::string &directory, const std::string &package, const FpsMessage &message) {
    const std::string path = directory + package + ".fps." + std::to_string(message.pid), temporary = path + ".tmp";
    int file = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (file < 0) return;
    char text[96];
    int length = std::snprintf(text, sizeof(text), "%d %d 0 %d\n", message.nativeFps, message.generatedFps, message.displayedFps);
    struct stat info{};
    char label[256];
    ssize_t labelBytes = getxattr(directory.c_str(), "security.selinux", label, sizeof(label));
    bool ok = length > 0 && write(file, text, size_t(length)) == length;
    if (ok && stat(directory.c_str(), &info) == 0) ok = fchown(file, info.st_uid, info.st_gid) == 0;
    if (ok && labelBytes > 0) fsetxattr(file, "security.selinux", label, size_t(labelBytes), 0);
    close(file);
    if (ok) rename(temporary.c_str(), path.c_str()); else unlink(temporary.c_str());
}
void servePublisher(int socket, const Request &request) {
    timeval value{120, 0};
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &value, sizeof(value));
    const std::string directory = profileDirectory(request), package(request.package);
    uint32_t lastPid = 0;
    FpsMessage message;
    auto next = [&] {
        char *data = reinterpret_cast<char *>(&message);
        size_t done = 0;
        while (done < sizeof(message)) {
            ssize_t n = read(socket, data + done, sizeof(message) - done);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;  // The game exited or went quiet.
            done += size_t(n);
        }
        return message.magic == fpsMagic;
    };
    while (next()) {
        lastPid = message.pid;
        writeFps(directory, package, message);
    }
    if (lastPid) unlink((directory + package + ".fps." + std::to_string(lastPid)).c_str());
}
}
const Settings &settings() { return current; }
const std::string &profileText() { return currentProfile; }
const char *packageName() { return currentPackage.c_str(); }
void settingsCompanion(int socket) {
    static std::atomic<bool> announced{false};
    if (!announced.exchange(true)) RTX_INFO("[SettingsCompanion] online protocol=%u requestBytes=%zu replyBytes=%zu", protocol, sizeof(Request), sizeof(Reply));
    timeout(socket);
    Request request;
    if (!receive(socket, &request, sizeof(request), "companion request")) return;
    if (request.magic != wireMagic || request.version != protocol || !std::memchr(request.package, 0, sizeof(request.package))) {
        RTX_WARN("[SettingsIPC] invalid request magic=0x%x protocol=%u; reboot after updating the module", request.magic, request.version);
        return;
    }
    std::string cpuContent, overrideContent, profile;
    Reply reply = readProfile(request, cpuContent, overrideContent, profile);
    if (!sendAll(socket, &reply, sizeof(reply), "companion reply")) return;
    if (reply.cpuInfoBytes && !sendAll(socket, cpuContent.data(), cpuContent.size(), "companion cpuinfo")) return;
    if (reply.overrideBytes && !sendAll(socket, overrideContent.data(), overrideContent.size(), "companion overrides")) return;
    if (reply.profileBytes && !sendAll(socket, profile.data(), profile.size(), "companion profile")) return;
    if (reply.keepOpen) servePublisher(socket, request);
}
void publishFps(int nativeFps, int generatedFps, int displayedFps) {
    std::lock_guard<std::mutex> lock(fpsMutex);
    if (fpsSocket < 0) return;
    FpsMessage message;
    message.nativeFps = nativeFps; message.generatedFps = generatedFps; message.displayedFps = displayedFps;
    message.pid = uint32_t(getpid());
    if (!sendAll(fpsSocket, &message, sizeof(message), "app fps")) { close(fpsSocket); fpsSocket = -1; }
}
bool loadSettings(zygisk::Api *api, const char *package, uint32_t uid) {
    current = {}; currentPackage = package ? package : ""; currentProfile.clear();
    cpu::setContent({});
    overrides::setConfig({});
    if (!validPackage(currentPackage)) return false;
    Request request;
    request.user = uid / 100000;
    std::memcpy(request.package, currentPackage.c_str(), currentPackage.size() + 1);
    errno = 0;
    int socket = api->connectCompanion();
    int connectionError = errno;
    Reply reply;
    std::string cpuContent, overrideContent, profile;
    overrides::Config rules;
    bool valid = false, keep = false;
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
        if (valid && (reply.keepOpen > 1 || reply.cpuInfoReady > 1 || reply.cpuInfoBytes > cpu::maxContentBytes ||
            reply.profileBytes > maxProfileBytes || (reply.profileBytes && (reply.configured != 1 || reply.value.enabled != 1)) ||
            reply.overrideBytes > overrides::maxWireBytes ||
            (reply.overrideBytes && (reply.configured != 1 || reply.value.enabled != 1)) ||
            (!reply.cpuInfoReady && reply.cpuInfoBytes) ||
            (reply.cpuInfoReady && (reply.configured != 1 || reply.value.enabled != 1 || reply.value.cpuFile != 1)))) {
            RTX_WARN("[SettingsIPC] invalid payload cpuReady=%u cpuBytes=%u overrideBytes=%u profileBytes=%u",
                reply.cpuInfoReady, reply.cpuInfoBytes, reply.overrideBytes, reply.profileBytes);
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
        if (valid && reply.profileBytes) {
            profile.resize(reply.profileBytes);
            valid = receive(socket, profile.data(), profile.size(), "app profile");
        }
        keep = valid && reply.configured && reply.value.enabled && reply.keepOpen == 1;
        if (keep) {
            // The socket outlives specialization so the engine can publish counters.
            timeval send{0, 50000};
            setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &send, sizeof(send));
            keep = api->exemptFd(socket);
        }
        if (keep) { std::lock_guard<std::mutex> lock(fpsMutex); fpsSocket = socket; }
        else close(socket);
    } else {
        RTX_WARN("[SettingsIPC] connectCompanion failed package=%s errno=%d (%s)", currentPackage.c_str(), connectionError,
            connectionError ? std::strerror(connectionError) : "API returned no descriptor; inspect Zygisk companion startup logs");
    }
    if (valid && (reply.configured > 1 || reply.value.enabled > 1 || reply.value.cpuFile > 1 ||
        reply.value.screen.modeCount > screen::maxModes)) {
        RTX_WARN("[SettingsIPC] invalid reply configured=%u enabled=%u", reply.configured, reply.value.enabled);
        valid = false;
    }
    if (!valid) {
        RTX_WARN("[Settings] profile lookup failed for %s; no hooks installed", currentPackage.c_str());
        return false;
    }
    if (!reply.configured) return false;
    current = reply.value;
    currentProfile = std::move(profile);
    cpu::setContent(std::move(cpuContent), reply.cpuInfoReady == 1);
    overrides::setConfig(std::move(rules));
    RTX_INFO("[Settings] package=%s ENABLED=%s GAME_FPS=%d CPU_FILE=%s profileBytes=%zu; changes apply after app restart",
        packageName(), current.enabled ? "true" : "false", current.gameFps, current.cpuFile ? "true" : "false", currentProfile.size());
    if (!overrides::config().empty()) RTX_INFO("[Overrides] loaded prop=%zu system=%zu global=%zu secure=%zu",
        overrides::count(overrides::Kind::Property), overrides::count(overrides::Kind::System),
        overrides::count(overrides::Kind::Global), overrides::count(overrides::Kind::Secure));
    return current.enabled;
}
}
