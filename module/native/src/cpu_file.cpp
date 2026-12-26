#include "cpu_file.h"
#include "engine/device/device.h"
#include "settings.h"
#include "log.h"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace game_module::cpu {
namespace {
std::string snapshot;
bool snapshotReady = false;
bool readFile(const std::string& path, std::string& content, int& error) {
    int file = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (file < 0) {
        error = errno;
        return false;
    }
    struct stat st {};
    error = fstat(file, &st)                                           ? errno
            : !S_ISREG(st.st_mode)                                     ? EINVAL
            : st.st_size < 0 || uint64_t(st.st_size) > maxContentBytes ? EFBIG
                                                                       : 0;
    content.clear();
    char buffer[4096];
    while (!error) {
        ssize_t count = read(file, buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) {
            error = errno;
            break;
        }
        if (!count) break;
        if (content.size() + size_t(count) > maxContentBytes) {
            error = EFBIG;
            break;
        }
        content.append(buffer, size_t(count));
    }
    close(file);
    if (error) content.clear();
    return !error;
}
}  // namespace
bool readContent(uint32_t user, std::string& content) {
    content.clear();
    int error = 0;
    if (user == 0 && readFile("/sdcard/cpuinfo", content, error)) return true;
    std::string path = "/data/media/" + std::to_string(user) + "/cpuinfo";
    if (readFile(path, content, error)) return true;
    MODULE_WARN("[CpuFile] cannot read cpuinfo for user=%u errno=%d (%s); original cpuinfo retained", user, error,
                std::strerror(error));
    return false;
}
bool readPath(const std::string& path, std::string& content) {
    content.clear();
    int error = 0;
    if (readFile(path, content, error) && !content.empty()) return true;
    if (error && error != ENOENT)
        MODULE_WARN("[CpuFile] cannot read %s errno=%d (%s)", path.c_str(), error, std::strerror(error));
    content.clear();
    return false;
}
void setContent(std::string content, bool ready) {
    snapshot = std::move(content);
    snapshotReady = ready;
}
void registerHooks() {
    if (!settings().cpuFile) return;
    if (!snapshotReady) {
        MODULE_WARN("[CpuFile] CPU_FILE=true but no readable snapshot; original cpuinfo retained");
        return;
    }
    robian::device::serveCpuInfo(snapshot);
}
}  // namespace game_module::cpu
