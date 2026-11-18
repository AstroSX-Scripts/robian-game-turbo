#include "files.h"
#include "../log.h"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace rtx::lsfg {
namespace {
constexpr size_t maxDllBytes = 32 * 1024 * 1024;
struct Failure { std::string path; int error; };
void report(const std::string &path, const char *operation, int error, uint32_t user) {
    RTX_WARN("[LSFGFile] %s path=%s user=%u euid=%u errno=%d (%s)", operation, path.c_str(),
        user, unsigned(geteuid()), error, std::strerror(error));
}
}
DllFile::~DllFile() { if (descriptor >= 0) close(descriptor); }
bool openDll(const Config &config, uint32_t user, DllFile &file) {
    std::string configured(config.dllPath), suffix, number = std::to_string(user);
    std::vector<std::string> paths;
    auto add = [&](std::string path) {
        if (std::find(paths.begin(), paths.end(), path) == paths.end()) paths.push_back(std::move(path));
    };
    std::string storage = "/storage/emulated/" + number + "/";
    if (configured.compare(0, 8, "/sdcard/") == 0) suffix = configured.substr(8);
    else if (configured.compare(0, storage.size(), storage) == 0) suffix = configured.substr(storage.size());
    else if (configured.compare(0, 22, "/storage/self/primary/") == 0) suffix = configured.substr(22);
    if (!suffix.empty() && user != 0) add("/data/media/" + number + "/" + suffix);
    bool userRelative = configured.compare(0, 8, "/sdcard/") == 0 || configured.compare(0, 22, "/storage/self/primary/") == 0;
    if (user == 0 || !userRelative) add(configured);
    if (!suffix.empty()) {
        add("/data/media/" + number + "/" + suffix);
        add(storage + suffix);
        add("/mnt/runtime/default/emulated/" + number + "/" + suffix);
        add("/mnt/user/" + number + "/emulated/" + number + "/" + suffix);
    }
    if (configured == "/sdcard/lossless.dll") add("/data/adb/modules/zygisk-next-module-test/lossless.dll");
    std::vector<Failure> failures;
    for (const auto &path : paths) {
        int descriptor = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (descriptor < 0) { failures.push_back({path, errno}); continue; }
        struct stat st{};
        int error = fstat(descriptor, &st) ? errno : !S_ISREG(st.st_mode) ? EINVAL :
            st.st_size < 128 ? EINVAL : uint64_t(st.st_size) > maxDllBytes ? EFBIG : 0;
        if (error) { close(descriptor); failures.push_back({path, error}); continue; }
        file.descriptor = descriptor; file.path = path; file.size = size_t(st.st_size); file.user = user;
        file.key = path + ":" + std::to_string(st.st_dev) + ":" + std::to_string(st.st_ino) + ":" +
            std::to_string(st.st_size) + ":" + std::to_string(st.st_mtim.tv_sec) + ":" +
            std::to_string(st.st_mtim.tv_nsec) + ":" + std::to_string(config.fp16);
        return true;
    }
    for (const auto &failure : failures) report(failure.path, "open/stat failed", failure.error, user);
    return false;
}
bool readDll(const DllFile &file, std::vector<uint8_t> &bytes) {
    bytes.resize(file.size);
    size_t done = 0;
    while (done < bytes.size()) {
        ssize_t count = read(file.descriptor, bytes.data() + done, bytes.size() - done);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            report(file.path, "read failed", count < 0 ? errno : EIO, file.user);
            bytes.clear(); return false;
        }
        done += size_t(count);
    }
    return true;
}
}
