#include "FsProxyProtocol.h"

#include <android/log.h>
#include <jni.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/vfs.h>
#include <unistd.h>
#include <utime.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr const char* kTag = "FsProxyServer";
constexpr size_t kPathMax = fsproxy::kMaxPath;

std::mutex gRootsMutex;
std::vector<std::string> gRoots;
std::atomic<bool> gRunning{false};
std::atomic<int> gListenFd{-1};
std::atomic<int> gHostPid{0};
std::atomic<int> gHostUid{-1};
std::thread gAcceptThread;
std::thread gWatchdogThread;

std::string trimTrailingSlash(std::string value) {
    while (value.size() > 1 && value.back() == '/') value.pop_back();
    return value;
}

std::string lexicalNormalize(const std::string& input) {
    std::vector<std::string> parts;
    size_t index = 0;
    while (index < input.size()) {
        while (index < input.size() && input[index] == '/') ++index;
        const size_t start = index;
        while (index < input.size() && input[index] != '/') ++index;
        if (start == index) continue;
        const std::string part = input.substr(start, index - start);
        if (part == ".") continue;
        if (part == "..") {
            if (!parts.empty()) parts.pop_back();
            continue;
        }
        parts.push_back(part);
    }
    std::string result = "/";
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i != 0) result += '/';
        result += parts[i];
    }
    return result;
}

std::string primaryStorageRoot() {
    std::lock_guard<std::mutex> lock(gRootsMutex);
    for (const std::string& root : gRoots) {
        const size_t marker = root.find("/Android/");
        if (marker != std::string::npos) return root.substr(0, marker);
    }
    return "/storage/emulated/0";
}

std::string normalizeInput(const std::string& input) {
    const std::string root = primaryStorageRoot();
    const std::string sdcard = "/sdcard";
    const std::string mntSdcard = "/mnt/sdcard";
    const std::string selfPrimary = "/storage/self/primary";
    const std::string dataMedia = "/data/media/0";
    if (input == sdcard) return root;
    if (input.rfind(sdcard + "/", 0) == 0) return root + input.substr(sdcard.size());
    if (input == mntSdcard) return root;
    if (input.rfind(mntSdcard + "/", 0) == 0) return root + input.substr(mntSdcard.size());
    if (input == selfPrimary) return root;
    if (input.rfind(selfPrimary + "/", 0) == 0) return root + input.substr(selfPrimary.size());
    if (input == dataMedia) return root;
    if (input.rfind(dataMedia + "/", 0) == 0) return root + input.substr(dataMedia.size());
    return input;
}

bool pathAllowed(const std::string& path) {
    std::lock_guard<std::mutex> lock(gRootsMutex);
    for (const std::string& root : gRoots) {
        if (path == root) return true;
        if (path.size() > root.size() && path.compare(0, root.size(), root) == 0 && path[root.size()] == '/') {
            return true;
        }
    }
    return false;
}

std::string matchingRoot(const std::string& path) {
    std::lock_guard<std::mutex> lock(gRootsMutex);
    for (const std::string& root : gRoots) {
        if (path == root || (path.size() > root.size() && path.compare(0, root.size(), root) == 0 &&
                             path[root.size()] == '/')) {
            return root;
        }
    }
    return {};
}

int resolvePath(const std::string& input, bool followFinal, bool allowMissing, std::string& resolved) {
    const std::string path = lexicalNormalize(normalizeInput(input));
    if (path.empty() || path[0] != '/') return EINVAL;
    if (!pathAllowed(path)) return EACCES;

    std::string probe = path;
    std::string finalComponent;
    if (!followFinal) {
        const size_t slash = path.find_last_of('/');
        if (slash == 0) {
            probe = "/";
            finalComponent = path.substr(1);
        } else {
            probe = path.substr(0, slash);
            finalComponent = path.substr(slash + 1);
        }
    }

    std::vector<std::string> missing;
    while (true) {
        char buffer[PATH_MAX];
        if (realpath(probe.c_str(), buffer) != nullptr) {
            resolved = buffer;
            break;
        }
        const int error = errno;
        if (error != ENOENT && error != ENOTDIR) return error;
        if (!allowMissing) return error;
        const size_t slash = probe.find_last_of('/');
        if (slash == std::string::npos) return error;
        if (slash == 0) {
            missing.push_back(probe.substr(1));
            probe = "/";
        } else {
            missing.push_back(probe.substr(slash + 1));
            probe = probe.substr(0, slash);
        }
        if (missing.size() > 128) return ELOOP;
    }

    for (auto it = missing.rbegin(); it != missing.rend(); ++it) {
        if (resolved.empty() || resolved.back() != '/') resolved += '/';
        resolved += *it;
    }
    if (!followFinal) {
        if (resolved.empty() || resolved.back() != '/') resolved += '/';
        resolved += finalComponent;
    }
    if (!pathAllowed(resolved)) return EACCES;
    return 0;
}

int ensureParents(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    if (slash == 0 || slash == std::string::npos) return 0;
    const std::string parent = path.substr(0, slash);
    const std::string root = matchingRoot(parent);
    if (root.empty()) return EACCES;
    size_t index = root.size();
    while (index < parent.size()) {
        size_t next = parent.find('/', index + 1);
        if (next == std::string::npos) next = parent.size();
        const std::string part = parent.substr(0, next);
        if (mkdir(part.c_str(), 0777) == 0) {
            chmod(part.c_str(), 0777);
        } else if (errno != EEXIST) {
            return errno;
        }
        if (next == parent.size()) break;
        index = next;
    }
    return 0;
}

int ensureRoot(const std::string& root, bool chmodFinal = true) {
    if (root.empty() || root == "/") return EINVAL;
    if (mkdir(root.c_str(), 0777) == 0) {
        if (chmodFinal) chmod(root.c_str(), 0777);
        return 0;
    }
    if (errno == EEXIST) {
        if (chmodFinal) chmod(root.c_str(), 0777);
        return 0;
    }
    if (errno != ENOENT) return errno;
    const size_t slash = root.find_last_of('/');
    if (slash != 0) {
        const int parentResult = ensureRoot(root.substr(0, slash), false);
        if (parentResult != 0) return parentResult;
    }
    if (mkdir(root.c_str(), 0777) != 0 && errno != EEXIST) return errno;
    if (chmodFinal) chmod(root.c_str(), 0777);
    return 0;
}

std::string boundedString(const char* value, size_t maximum) {
    return std::string(value, strnlen(value, maximum));
}

void copyString(char* target, size_t size, const std::string& value) {
    const size_t length = std::min(value.size(), size - 1);
    memcpy(target, value.data(), length);
    target[length] = '\0';
}

void fillStat(fsproxy::StatData& target, const struct stat& source) {
    target.dev = static_cast<uint64_t>(source.st_dev);
    target.ino = static_cast<uint64_t>(source.st_ino);
    target.nlink = static_cast<uint64_t>(source.st_nlink);
    target.mode = static_cast<uint32_t>(source.st_mode);
    target.uid = static_cast<uint32_t>(source.st_uid);
    target.gid = static_cast<uint32_t>(source.st_gid);
    target.rdev = static_cast<uint64_t>(source.st_rdev);
    target.size = static_cast<int64_t>(source.st_size);
    target.blksize = static_cast<int64_t>(source.st_blksize);
    target.blocks = static_cast<int64_t>(source.st_blocks);
    target.atime_sec = static_cast<int64_t>(source.st_atim.tv_sec);
    target.atime_nsec = static_cast<int64_t>(source.st_atim.tv_nsec);
    target.mtime_sec = static_cast<int64_t>(source.st_mtim.tv_sec);
    target.mtime_nsec = static_cast<int64_t>(source.st_mtim.tv_nsec);
    target.ctime_sec = static_cast<int64_t>(source.st_ctim.tv_sec);
    target.ctime_nsec = static_cast<int64_t>(source.st_ctim.tv_nsec);
}

void fillStatFs(fsproxy::StatFsData& target, const struct statfs& source) {
    target.type = static_cast<int64_t>(source.f_type);
    target.bsize = static_cast<int64_t>(source.f_bsize);
    target.blocks = static_cast<int64_t>(source.f_blocks);
    target.bfree = static_cast<int64_t>(source.f_bfree);
    target.bavail = static_cast<int64_t>(source.f_bavail);
    target.files = static_cast<int64_t>(source.f_files);
    target.ffree = static_cast<int64_t>(source.f_ffree);
    target.namelen = static_cast<int64_t>(source.f_namelen);
    target.frsize = static_cast<int64_t>(source.f_frsize);
    target.flags = static_cast<int64_t>(source.f_flags);
    target.fsid0 = static_cast<int64_t>(source.f_fsid.__val[0]);
    target.fsid1 = static_cast<int64_t>(source.f_fsid.__val[1]);
}

void fillStatVfs(fsproxy::StatFsData& target, const struct statvfs& source) {
    target.bsize = static_cast<int64_t>(source.f_bsize);
    target.frsize = static_cast<int64_t>(source.f_frsize);
    target.blocks = static_cast<int64_t>(source.f_blocks);
    target.bfree = static_cast<int64_t>(source.f_bfree);
    target.bavail = static_cast<int64_t>(source.f_bavail);
    target.files = static_cast<int64_t>(source.f_files);
    target.ffree = static_cast<int64_t>(source.f_ffree);
    target.namelen = static_cast<int64_t>(source.f_namemax);
    target.flags = static_cast<int64_t>(source.f_flag);
    target.fsid0 = static_cast<int64_t>(source.f_fsid);
}

void ok(fsproxy::Reply& reply) {
    reply.result = 0;
    reply.err = 0;
}

void fail(fsproxy::Reply& reply, int error) {
    reply.result = -1;
    reply.err = error;
}

void statReply(fsproxy::Reply& reply, const struct stat& status) {
    fillStat(reply.stat, status);
    ok(reply);
}

void dispatch(const fsproxy::Request& request, fsproxy::Reply& reply, int& outFd) {
    const uint32_t op = request.op;
    const int flags = request.flags;
    const mode_t mode = static_cast<mode_t>(request.mode);
    const std::string path = boundedString(request.path, kPathMax);
    const std::string path2 = boundedString(request.path2, kPathMax);
    std::string resolved;
    std::string resolved2;

    switch (op) {
        case fsproxy::OP_OPEN:
        case fsproxy::OP_OPENAT: {
            const bool create = (flags & O_CREAT) != 0;
            const bool follow = (flags & O_NOFOLLOW) == 0;
            int error = resolvePath(path, follow, create, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            if (create) {
                error = ensureParents(resolved);
                if (error != 0) {
                    fail(reply, error);
                    return;
                }
            }
            const int fd = open(resolved.c_str(), flags, mode | 0666);
            if (fd < 0) {
                fail(reply, errno);
                return;
            }
            if (create) fchmod(fd, mode | 0666);
            outFd = fd;
            reply.has_fd = 1;
            ok(reply);
            return;
        }
        case fsproxy::OP_OPENDIR: {
            int error = resolvePath(path, true, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            const int fd = open(resolved.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (fd < 0) {
                fail(reply, errno);
                return;
            }
            outFd = fd;
            reply.has_fd = 1;
            ok(reply);
            return;
        }
        case fsproxy::OP_FOPEN: {
            const bool create = (flags & O_CREAT) != 0;
            int error = resolvePath(path, true, create, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            if (create) {
                error = ensureParents(resolved);
                if (error != 0) {
                    fail(reply, error);
                    return;
                }
            }
            const int fd = open(resolved.c_str(), flags, mode | 0666);
            if (fd < 0) {
                fail(reply, errno);
                return;
            }
            if (create) fchmod(fd, mode | 0666);
            outFd = fd;
            reply.has_fd = 1;
            ok(reply);
            return;
        }
        case fsproxy::OP_STAT: {
            int error = resolvePath(path, true, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            struct stat status{};
            if (stat(resolved.c_str(), &status) != 0) {
                fail(reply, errno);
                return;
            }
            statReply(reply, status);
            return;
        }
        case fsproxy::OP_LSTAT: {
            int error = resolvePath(path, false, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            struct stat status{};
            if (lstat(resolved.c_str(), &status) != 0) {
                fail(reply, errno);
                return;
            }
            statReply(reply, status);
            return;
        }
        case fsproxy::OP_FSTATAT: {
            const bool follow = (flags & AT_SYMLINK_NOFOLLOW) == 0;
            int error = resolvePath(path, follow, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            struct stat status{};
            const int result = follow ? stat(resolved.c_str(), &status) : lstat(resolved.c_str(), &status);
            if (result != 0) {
                fail(reply, errno);
                return;
            }
            statReply(reply, status);
            return;
        }
        case fsproxy::OP_ACCESS: {
            int error = resolvePath(path, true, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            if (access(resolved.c_str(), static_cast<int>(mode)) != 0) {
                fail(reply, errno);
                return;
            }
            ok(reply);
            return;
        }
        case fsproxy::OP_FACCESSAT: {
            const bool follow = (flags & AT_SYMLINK_NOFOLLOW) == 0;
            int error = resolvePath(path, follow, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            if (faccessat(AT_FDCWD, resolved.c_str(), static_cast<int>(mode), flags) != 0) {
                fail(reply, errno);
                return;
            }
            ok(reply);
            return;
        }
        case fsproxy::OP_MKDIR:
        case fsproxy::OP_MKDIRAT: {
            int error = resolvePath(path, false, true, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            error = ensureParents(resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            if (mkdir(resolved.c_str(), 0777) != 0) {
                fail(reply, errno);
                return;
            }
            chmod(resolved.c_str(), 0777);
            ok(reply);
            return;
        }
        case fsproxy::OP_RMDIR: {
            int error = resolvePath(path, false, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            if (rmdir(resolved.c_str()) != 0) {
                fail(reply, errno);
                return;
            }
            ok(reply);
            return;
        }
        case fsproxy::OP_UNLINK: {
            int error = resolvePath(path, false, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            if (unlink(resolved.c_str()) != 0) {
                fail(reply, errno);
                return;
            }
            ok(reply);
            return;
        }
        case fsproxy::OP_UNLINKAT: {
            int error = resolvePath(path, false, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            if (unlinkat(AT_FDCWD, resolved.c_str(), flags) != 0) {
                fail(reply, errno);
                return;
            }
            ok(reply);
            return;
        }
        case fsproxy::OP_RENAME:
        case fsproxy::OP_RENAMEAT: {
            int error = resolvePath(path, false, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            error = resolvePath(path2, false, true, resolved2);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            error = ensureParents(resolved2);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            if (rename(resolved.c_str(), resolved2.c_str()) != 0) {
                fail(reply, errno);
                return;
            }
            ok(reply);
            return;
        }
        case fsproxy::OP_CHMOD: {
            int error = resolvePath(path, true, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            if (chmod(resolved.c_str(), mode) != 0) {
                fail(reply, errno);
                return;
            }
            ok(reply);
            return;
        }
        case fsproxy::OP_FCHMODAT: {
            const bool follow = (flags & AT_SYMLINK_NOFOLLOW) == 0;
            int error = resolvePath(path, follow, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            if (fchmodat(AT_FDCWD, resolved.c_str(), mode, flags) != 0) {
                fail(reply, errno);
                return;
            }
            ok(reply);
            return;
        }
        case fsproxy::OP_TRUNCATE: {
            int error = resolvePath(path, true, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            if (truncate(resolved.c_str(), static_cast<off_t>(request.length)) != 0) {
                fail(reply, errno);
                return;
            }
            ok(reply);
            return;
        }
        case fsproxy::OP_UTIMENSAT: {
            const bool follow = (flags & AT_SYMLINK_NOFOLLOW) == 0;
            int error = resolvePath(path, follow, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            struct timespec times[2];
            struct timespec* timesPtr = nullptr;
            if (request.times_null == 0) {
                times[0].tv_sec = static_cast<time_t>(request.times[0]);
                times[0].tv_nsec = static_cast<long>(request.times[1]);
                times[1].tv_sec = static_cast<time_t>(request.times[2]);
                times[1].tv_nsec = static_cast<long>(request.times[3]);
                timesPtr = times;
            }
            if (utimensat(AT_FDCWD, resolved.c_str(), timesPtr, flags) != 0) {
                fail(reply, errno);
                return;
            }
            ok(reply);
            return;
        }
        case fsproxy::OP_UTIMES: {
            int error = resolvePath(path, true, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            struct timeval times[2];
            times[0].tv_sec = static_cast<time_t>(request.times[0]);
            times[0].tv_usec = static_cast<suseconds_t>(request.times[1] / 1000);
            times[1].tv_sec = static_cast<time_t>(request.times[2]);
            times[1].tv_usec = static_cast<suseconds_t>(request.times[3] / 1000);
            if (utimes(resolved.c_str(), times) != 0) {
                fail(reply, errno);
                return;
            }
            ok(reply);
            return;
        }
        case fsproxy::OP_READLINK:
        case fsproxy::OP_READLINKAT: {
            int error = resolvePath(path, false, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            char buffer[kPathMax];
            const ssize_t length = readlink(resolved.c_str(), buffer, sizeof(buffer) - 1);
            if (length < 0) {
                fail(reply, errno);
                return;
            }
            buffer[length] = '\0';
            copyString(reply.path, sizeof(reply.path), buffer);
            ok(reply);
            return;
        }
        case fsproxy::OP_SYMLINK: {
            int error = resolvePath(path2, false, true, resolved2);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            error = ensureParents(resolved2);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            if (symlink(path.c_str(), resolved2.c_str()) != 0) {
                fail(reply, errno);
                return;
            }
            ok(reply);
            return;
        }
        case fsproxy::OP_LINK:
        case fsproxy::OP_LINKAT: {
            const bool follow = op == fsproxy::OP_LINKAT && (flags & AT_SYMLINK_FOLLOW) != 0;
            int error = resolvePath(path, follow, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            error = resolvePath(path2, false, true, resolved2);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            error = ensureParents(resolved2);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            if (link(resolved.c_str(), resolved2.c_str()) != 0) {
                fail(reply, errno);
                return;
            }
            ok(reply);
            return;
        }
        case fsproxy::OP_REALPATH: {
            int error = resolvePath(path, true, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            copyString(reply.path, sizeof(reply.path), resolved);
            ok(reply);
            return;
        }
        case fsproxy::OP_STATFS: {
            int error = resolvePath(path, true, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            struct statfs status{};
            if (statfs(resolved.c_str(), &status) != 0) {
                fail(reply, errno);
                return;
            }
            fillStatFs(reply.statfs, status);
            ok(reply);
            return;
        }
        case fsproxy::OP_STATVFS: {
            int error = resolvePath(path, true, false, resolved);
            if (error != 0) {
                fail(reply, error);
                return;
            }
            struct statvfs status{};
            if (statvfs(resolved.c_str(), &status) != 0) {
                fail(reply, errno);
                return;
            }
            fillStatVfs(reply.statfs, status);
            ok(reply);
            return;
        }
        default:
            fail(reply, ENOSYS);
            return;
    }
}

void sendReply(int fd, fsproxy::Reply& reply, int outFd) {
    iovec iov{&reply, sizeof(reply)};
    msghdr message{};
    message.msg_iov = &iov;
    message.msg_iovlen = 1;
    char control[CMSG_SPACE(sizeof(int))];
    if (outFd >= 0) {
        memset(control, 0, sizeof(control));
        message.msg_control = control;
        message.msg_controllen = sizeof(control);
        cmsghdr* header = CMSG_FIRSTHDR(&message);
        header->cmsg_level = SOL_SOCKET;
        header->cmsg_type = SCM_RIGHTS;
        header->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(header), &outFd, sizeof(int));
    }
    sendmsg(fd, &message, MSG_NOSIGNAL);
}

void handleClient(int fd) {
    while (gRunning.load()) {
        fsproxy::Request request{};
        char control[CMSG_SPACE(sizeof(int))];
        iovec iov{&request, sizeof(request)};
        msghdr message{};
        message.msg_iov = &iov;
        message.msg_iovlen = 1;
        message.msg_control = control;
        message.msg_controllen = sizeof(control);
        const ssize_t received = recvmsg(fd, &message, MSG_CMSG_CLOEXEC);
        if (received <= 0) {
            if (received < 0 && errno == EINTR) continue;
            break;
        }
        for (cmsghdr* header = CMSG_FIRSTHDR(&message); header != nullptr;
             header = CMSG_NXTHDR(&message, header)) {
            if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS &&
                header->cmsg_len >= CMSG_LEN(sizeof(int))) {
                int unexpected = -1;
                memcpy(&unexpected, CMSG_DATA(header), sizeof(int));
                if (unexpected >= 0) close(unexpected);
            }
        }
        if (received != static_cast<ssize_t>(sizeof(request)) ||
            request.magic != fsproxy::kMagic || request.version != fsproxy::kVersion) {
            fsproxy::Reply reply{};
            reply.magic = fsproxy::kMagic;
            reply.version = fsproxy::kVersion;
            fail(reply, EINVAL);
            sendReply(fd, reply, -1);
            continue;
        }

        fsproxy::Reply reply{};
        reply.magic = fsproxy::kMagic;
        reply.version = fsproxy::kVersion;
        int outFd = -1;
        dispatch(request, reply, outFd);
        sendReply(fd, reply, outFd);
        if (outFd >= 0) close(outFd);
    }
    close(fd);
}

bool isAuthorizedClient(int fd) {
    struct ucred credentials{};
    socklen_t length = sizeof(credentials);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &length) != 0 ||
        length != sizeof(credentials)) return false;
    const int expectedUid = gHostUid.load();
    return expectedUid >= 0 && credentials.uid == expectedUid;
}

void acceptLoop() {
    while (gRunning.load()) {
        const int listenFd = gListenFd.load();
        if (listenFd < 0) break;
        pollfd descriptor{listenFd, POLLIN, 0};
        const int ready = poll(&descriptor, 1, 500);
        if (ready <= 0) {
            if (ready < 0 && errno == EINTR) continue;
            continue;
        }
        const int client = accept4(listenFd, nullptr, nullptr, SOCK_CLOEXEC);
        if (client < 0) {
            if (errno == EINTR) continue;
            if (!gRunning.load()) break;
            continue;
        }
        if (!isAuthorizedClient(client)) {
            __android_log_print(ANDROID_LOG_WARN, kTag,
                                "Rejected file proxy client uid/pid from SO_PEERCRED");
            close(client);
            continue;
        }
        std::thread(handleClient, client).detach();
    }
}

void requestStop() {
    gRunning.store(false);
    const int fd = gListenFd.exchange(-1);
    if (fd >= 0) close(fd);
}

void watchdogLoop() {
    while (gRunning.load()) {
        for (int i = 0; i < 5 && gRunning.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        if (!gRunning.load()) break;
        const int pid = gHostPid.load();
        if (pid > 0) {
            char path[64];
            snprintf(path, sizeof(path), "/proc/%d", pid);
            if (access(path, F_OK) != 0) {
                requestStop();
                break;
            }
        }
    }
}

void stopServer() {
    requestStop();
    if (gAcceptThread.joinable()) gAcceptThread.join();
    if (gWatchdogThread.joinable()) gWatchdogThread.join();
}

int startServer(const std::string& socketName, const std::vector<std::string>& roots, int hostPid) {
    stopServer();
    if (socketName.empty() || roots.empty()) return EINVAL;
    sockaddr_un address{};
    if (socketName.size() + 1 >= sizeof(address.sun_path)) return ENAMETOOLONG;

    {
        std::lock_guard<std::mutex> lock(gRootsMutex);
        gRoots.clear();
        for (const std::string& root : roots) {
            const std::string normalized = trimTrailingSlash(root);
            if (!normalized.empty()) gRoots.push_back(normalized);
        }
    }
    for (const std::string& root : roots) {
        ensureRoot(trimTrailingSlash(root));
    }

    const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0) return errno;
    address.sun_family = AF_UNIX;
    address.sun_path[0] = '\0';
    memcpy(address.sun_path + 1, socketName.data(), socketName.size());
    const socklen_t length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + socketName.size());
    if (bind(fd, reinterpret_cast<sockaddr*>(&address), length) != 0) {
        const int error = errno;
        close(fd);
        return error;
    }
    if (listen(fd, 64) != 0) {
        const int error = errno;
        close(fd);
        return error;
    }

    // The Shizuku process runs as shell, while all guest app processes use the
    // host app UID. Authenticate every abstract-socket client before granting
    // access to Android/data through this privileged service.
    char statusPath[64];
    snprintf(statusPath, sizeof(statusPath), "/proc/%d/status", hostPid);
    FILE* status = fopen(statusPath, "re");
    int hostUid = -1;
    if (status) {
        char line[256];
        while (fgets(line, sizeof(line), status)) {
            if (strncmp(line, "Uid:", 4) == 0) {
                int realUid = -1;
                if (sscanf(line + 4, "%d", &realUid) == 1) hostUid = realUid;
                break;
            }
        }
        fclose(status);
    }
    if (hostUid < 0) {
        close(fd);
        return ESRCH;
    }
    gHostUid.store(hostUid);
    gHostPid.store(hostPid);
    gListenFd.store(fd);
    gRunning.store(true);
    gAcceptThread = std::thread(acceptLoop);
    gWatchdogThread = std::thread(watchdogLoop);
    __android_log_print(ANDROID_LOG_INFO, kTag, "Server started socket=%s roots=%zu uid=%d",
                        socketName.c_str(), roots.size(), getuid());
    return 0;
}

std::vector<std::string> readRoots(JNIEnv* env, jobjectArray array) {
    std::vector<std::string> roots;
    if (array == nullptr) return roots;
    const jsize count = env->GetArrayLength(array);
    for (jsize i = 0; i < count; ++i) {
        jstring value = static_cast<jstring>(env->GetObjectArrayElement(array, i));
        if (value == nullptr) continue;
        const char* text = env->GetStringUTFChars(value, nullptr);
        if (text != nullptr) {
            roots.emplace_back(text);
            env->ReleaseStringUTFChars(value, text);
        }
        env->DeleteLocalRef(value);
    }
    return roots;
}

std::string readString(JNIEnv* env, jstring value) {
    if (value == nullptr) return {};
    const char* text = env->GetStringUTFChars(value, nullptr);
    if (text == nullptr) return {};
    std::string result(text);
    env->ReleaseStringUTFChars(value, text);
    return result;
}

} // namespace

extern "C" JNIEXPORT jint JNICALL
Java_com_yassernull_robiangameturbo_services_FileProxyUserService_nativeStartServer(
    JNIEnv* env, jobject, jstring socketName, jobjectArray roots, jint hostPid) {
    return startServer(readString(env, socketName), readRoots(env, roots), hostPid);
}

extern "C" JNIEXPORT jint JNICALL
Java_com_yassernull_robiangameturbo_services_FileProxyUserService_nativeUpdateRoots(
    JNIEnv* env, jobject, jobjectArray roots) {
    const std::vector<std::string> values = readRoots(env, roots);
    {
        std::lock_guard<std::mutex> lock(gRootsMutex);
        gRoots.clear();
        for (const std::string& root : values) {
            const std::string normalized = trimTrailingSlash(root);
            if (!normalized.empty()) gRoots.push_back(normalized);
        }
    }
    for (const std::string& root : values) {
        ensureRoot(trimTrailingSlash(root));
    }
    return 0;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_yassernull_robiangameturbo_services_FileProxyUserService_nativeStopServer(
    JNIEnv*, jobject) {
    stopServer();
    return 0;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_yassernull_robiangameturbo_services_FileProxyUserService_nativeDescribe(
    JNIEnv* env, jobject) {
    size_t rootCount = 0;
    {
        std::lock_guard<std::mutex> lock(gRootsMutex);
        rootCount = gRoots.size();
    }
    char description[128];
    snprintf(description, sizeof(description), "uid=%d running=%d roots=%zu",
             getuid(), gRunning.load() ? 1 : 0, rootCount);
    return env->NewStringUTF(description);
}
