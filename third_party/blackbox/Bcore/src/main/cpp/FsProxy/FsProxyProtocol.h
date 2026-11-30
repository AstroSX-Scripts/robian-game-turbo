#pragma once

#include <cstddef>
#include <cstdint>

namespace fsproxy {

constexpr uint32_t kMagic = 0x46535052;
constexpr uint32_t kVersion = 1;
constexpr size_t kMaxPath = 4096;
constexpr size_t kMaxExtra = 64;

enum Op : uint32_t {
    OP_OPEN = 1,
    OP_OPENAT = 2,
    OP_STAT = 3,
    OP_LSTAT = 4,
    OP_FSTATAT = 5,
    OP_ACCESS = 6,
    OP_FACCESSAT = 7,
    OP_MKDIR = 8,
    OP_MKDIRAT = 9,
    OP_RMDIR = 10,
    OP_UNLINK = 11,
    OP_UNLINKAT = 12,
    OP_RENAME = 13,
    OP_RENAMEAT = 14,
    OP_CHMOD = 15,
    OP_FCHMODAT = 16,
    OP_TRUNCATE = 17,
    OP_UTIMENSAT = 18,
    OP_UTIMES = 19,
    OP_READLINK = 20,
    OP_READLINKAT = 21,
    OP_SYMLINK = 22,
    OP_LINK = 23,
    OP_LINKAT = 24,
    OP_REALPATH = 25,
    OP_STATFS = 26,
    OP_STATVFS = 27,
    OP_OPENDIR = 28,
    OP_FOPEN = 29,
};

struct StatData {
    uint64_t dev;
    uint64_t ino;
    uint64_t nlink;
    uint32_t mode;
    uint32_t uid;
    uint32_t gid;
    uint32_t pad;
    uint64_t rdev;
    int64_t size;
    int64_t blksize;
    int64_t blocks;
    int64_t atime_sec;
    int64_t atime_nsec;
    int64_t mtime_sec;
    int64_t mtime_nsec;
    int64_t ctime_sec;
    int64_t ctime_nsec;
};

struct StatFsData {
    int64_t type;
    int64_t bsize;
    int64_t blocks;
    int64_t bfree;
    int64_t bavail;
    int64_t files;
    int64_t ffree;
    int64_t namelen;
    int64_t frsize;
    int64_t flags;
    int64_t fsid0;
    int64_t fsid1;
};

struct Request {
    uint32_t magic;
    uint32_t version;
    uint32_t op;
    int32_t dirfd;
    int32_t flags;
    uint32_t mode;
    int32_t times_null;
    int32_t pad;
    int64_t length;
    int64_t times[4];
    char path[kMaxPath];
    char path2[kMaxPath];
    char extra[kMaxExtra];
};

struct Reply {
    uint32_t magic;
    uint32_t version;
    int32_t result;
    int32_t err;
    uint32_t has_fd;
    uint32_t pad;
    int64_t value;
    StatData stat;
    StatFsData statfs;
    char path[kMaxPath];
};

} // namespace fsproxy
