#include "engine/VirtualScreen.h"
#include "VirtualCrashCapture.h"
#include "Dobby/dobby.h"

#include <android/log.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

namespace {
std::atomic<int> recordFd{-1};
std::atomic<bool> installed{false};
std::atomic<bool> abortRecorded{false};
std::atomic_flag recording = ATOMIC_FLAG_INIT;
constexpr int signals[] = {SIGABRT, SIGBUS, SIGSEGV, SIGILL, SIGFPE};
struct sigaction previousActions[sizeof(signals) / sizeof(signals[0])];
void (*originalAbort)() = nullptr;
int (*backtraceFunction)(void**, int) = nullptr;
pid_t (*originalKill)(pid_t, int) = nullptr;
int (*originalRaise)(int) = nullptr;
constexpr size_t maxOriginFrames = 24;
std::atomic<int> originSignal{0};
std::atomic<int> originKind{0};
std::atomic<pid_t> originPid{0};
std::atomic<pid_t> originTid{0};
std::atomic<int64_t> originTimeNs{0};
std::atomic<size_t> originFrameCount{0};
std::atomic<uintptr_t> originFrames[maxOriginFrames];

struct MemoryMap {
    uintptr_t start = 0;
    uintptr_t end = 0;
    uintptr_t fileOffset = 0;
    bool readable = false;
    bool executable = false;
};
constexpr size_t maxMemoryMaps = 512;

bool readHex(const char*& cursor, uintptr_t& value) {
    value = 0;
    bool any = false;
    while ((*cursor >= '0' && *cursor <= '9') ||
           (*cursor >= 'a' && *cursor <= 'f') ||
           (*cursor >= 'A' && *cursor <= 'F')) {
        const char c = *cursor++;
        const unsigned digit = c >= '0' && c <= '9' ? unsigned(c - '0')
            : c >= 'a' && c <= 'f' ? unsigned(c - 'a' + 10)
            : unsigned(c - 'A' + 10);
        if (value > (UINTPTR_MAX - digit) / 16) return false;
        value = value * 16 + digit;
        any = true;
    }
    return any;
}

bool parseMemoryMapLine(const char* line, MemoryMap& result) {
    const char* cursor = line;
    if (!readHex(cursor, result.start) || *cursor++ != '-' ||
        !readHex(cursor, result.end) || *cursor++ != ' ') return false;
    if (cursor[0] != 'r' && cursor[0] != '-') return false;
    result.readable = cursor[0] == 'r';
    result.executable = cursor[2] == 'x';
    while (*cursor && *cursor != ' ') ++cursor;
    if (!*cursor) return false;
    ++cursor;
    while (*cursor == ' ') ++cursor;
    if (!readHex(cursor, result.fileOffset)) return false;
    return result.end > result.start;
}

size_t readMemoryMaps(MemoryMap* maps, size_t capacity) {
    const int fd = static_cast<int>(syscall(SYS_openat, AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0));
    if (fd < 0) return 0;
    char line[512];
    size_t used = 0, count = 0;
    bool overflow = false;
    char chunk[4096];
    while (count < capacity) {
        const ssize_t bytes = syscall(SYS_read, fd, chunk, sizeof(chunk));
        if (bytes <= 0) break;
        for (ssize_t i = 0; i < bytes; ++i) {
            const char c = chunk[i];
            if (c == '\n') {
                if (!overflow) {
                    line[used] = '\0';
                    MemoryMap map;
                    if (parseMemoryMapLine(line, map)) maps[count++] = map;
                }
                used = 0;
                overflow = false;
            } else if (used + 1 < sizeof(line)) {
                line[used++] = c;
            } else {
                overflow = true;
            }
            if (count == capacity) break;
        }
    }
    syscall(SYS_close, fd);
    return count;
}

bool containsAddress(const MemoryMap* maps, size_t count, uintptr_t address,
                     bool requireRead, bool requireExecute, uintptr_t* end = nullptr) {
    for (size_t i = 0; i < count; ++i) {
        if (address >= maps[i].start && address < maps[i].end &&
            (!requireRead || maps[i].readable) &&
            (!requireExecute || maps[i].executable)) {
            if (end) *end = maps[i].end;
            return true;
        }
    }
    return false;
}

int64_t monotonicNowNs() {
    timespec time{};
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) return 0;
    return int64_t(time.tv_sec) * 1000000000LL + time.tv_nsec;
}

bool isCapturedSignal(int signal) {
    for (int captured : signals) if (captured == signal) return true;
    return false;
}

enum OriginKind { ORIGIN_NONE = 0, ORIGIN_KILL = 1, ORIGIN_RAISE = 2 };

__attribute__((noinline)) void captureSignalOrigin(int signal, int kind) {
    originSignal.store(0, std::memory_order_release);
    originFrameCount.store(0, std::memory_order_relaxed);
    originPid.store(getpid(), std::memory_order_relaxed);
    originTid.store(static_cast<pid_t>(syscall(SYS_gettid)), std::memory_order_relaxed);
    originKind.store(kind, std::memory_order_relaxed);
    originTimeNs.store(monotonicNowNs(), std::memory_order_relaxed);
    if (backtraceFunction) {
        void* frames[32];
        const int count = backtraceFunction(frames, 32);
        // Skip this helper and the libc hook wrapper; frame 2 is its caller.
        for (int i = 2; i < count && originFrameCount.load(std::memory_order_relaxed) < maxOriginFrames; ++i) {
            const size_t index = originFrameCount.load(std::memory_order_relaxed);
            originFrames[index].store(reinterpret_cast<uintptr_t>(frames[i]), std::memory_order_relaxed);
            originFrameCount.store(index + 1, std::memory_order_relaxed);
        }
    }
    originSignal.store(signal, std::memory_order_release);
}

bool readSignalOrigin(int signal, pid_t signalSenderPid, int& kind, pid_t& pid, pid_t& tid,
                      uintptr_t* frames, size_t& count) {
    if (originSignal.load(std::memory_order_acquire) != signal) return false;
    if (signalSenderPid != originPid.load(std::memory_order_relaxed)) return false;
    const int64_t now = monotonicNowNs();
    const int64_t recorded = originTimeNs.load(std::memory_order_relaxed);
    if (!now || !recorded || now - recorded > 5000000000LL) return false;
    kind = originKind.load(std::memory_order_relaxed);
    pid = originPid.load(std::memory_order_relaxed);
    tid = originTid.load(std::memory_order_relaxed);
    count = std::min(originFrameCount.load(std::memory_order_relaxed), maxOriginFrames);
    for (size_t i = 0; i < count; ++i)
        frames[i] = originFrames[i].load(std::memory_order_relaxed);
    int expected = signal;
    originSignal.compare_exchange_strong(expected, 0, std::memory_order_release);
    return true;
}

__attribute__((noinline)) int captureKill(pid_t pid, int signal) {
    if (!originalKill) { errno = ENOSYS; return -1; }
    if (isCapturedSignal(signal) && (pid == 0 || pid == getpid()))
        captureSignalOrigin(signal, ORIGIN_KILL);
    return originalKill(pid, signal);
}

__attribute__((noinline)) int captureRaise(int signal) {
    if (!originalRaise) { errno = ENOSYS; return -1; }
    if (isCapturedSignal(signal)) captureSignalOrigin(signal, ORIGIN_RAISE);
    return originalRaise(signal);
}

size_t appendText(char* out, size_t used, size_t capacity, const char* value) {
    while (*value && used < capacity) out[used++] = *value++;
    return used;
}

size_t appendDec(char* out, size_t used, size_t capacity, uint64_t value) {
    char digits[24];
    size_t count = 0;
    do {
        digits[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value && count < sizeof(digits));
    while (count && used < capacity) out[used++] = digits[--count];
    return used;
}

size_t appendHex(char* out, size_t used, size_t capacity, uintptr_t value) {
    static const char digits[] = "0123456789abcdef";
    used = appendText(out, used, capacity, "0x");
    bool started = false;
    for (int shift = static_cast<int>(sizeof(value) * 8) - 4; shift >= 0; shift -= 4) {
        unsigned nibble = (value >> shift) & 15U;
        if (nibble || started || shift == 0) {
            if (used < capacity) out[used++] = digits[nibble];
            started = true;
        }
    }
    return used;
}

void writeText(const char* value) {
    int fd = recordFd.load(std::memory_order_relaxed);
    if (fd < 0) return;
    size_t length = 0;
    while (value[length]) ++length;
    while (length) {
        ssize_t written = write(fd, value, length);
        if (written <= 0) return;
        value += written;
        length -= static_cast<size_t>(written);
    }
}

void writeNumber(const char* name, uintptr_t value, bool hexadecimal) {
    char line[96];
    size_t used = appendText(line, 0, sizeof(line), name);
    used = hexadecimal ? appendHex(line, used, sizeof(line), value)
                       : appendDec(line, used, sizeof(line), value);
    if (used < sizeof(line)) line[used++] = '\n';
    int fd = recordFd.load(std::memory_order_relaxed);
    if (fd >= 0) write(fd, line, used);
}

void writeSigned(const char* name, int value) {
    char line[96];
    size_t used = appendText(line, 0, sizeof(line), name);
    if (value < 0 && used < sizeof(line)) line[used++] = '-';
    uint64_t magnitude = value < 0 ? static_cast<uint64_t>(-static_cast<int64_t>(value))
                                   : static_cast<uint64_t>(value);
    used = appendDec(line, used, sizeof(line), magnitude);
    if (used < sizeof(line)) line[used++] = '\n';
    int fd = recordFd.load(std::memory_order_relaxed);
    if (fd >= 0) write(fd, line, used);
}

void writeMachineFrames(uintptr_t pc, uintptr_t lr, uintptr_t fp, uintptr_t sp,
                        const MemoryMap* maps, size_t mapCount) {
    if (pc && containsAddress(maps, mapCount, pc, false, true)) writeNumber("frame: ", pc, true);
    if (lr && lr != pc && containsAddress(maps, mapCount, lr, false, true))
        writeNumber("frame: ", lr, true);

    uintptr_t stackEnd = 0;
    if (!fp || fp <= sp || !containsAddress(maps, mapCount, sp, true, false, &stackEnd)) return;
    uintptr_t previous = 0;
    for (size_t i = 0; i < 24; ++i) {
        if ((fp & (alignof(uintptr_t) - 1)) != 0 || fp < sp || fp > stackEnd ||
            2 * sizeof(uintptr_t) > stackEnd - fp || fp <= previous) break;
        const auto* record = reinterpret_cast<const uintptr_t*>(fp);
        const uintptr_t next = record[0];
        const uintptr_t returnAddress = record[1];
        if (!returnAddress || !containsAddress(maps, mapCount, returnAddress, false, true)) break;
        writeNumber("frame: ", returnAddress, true);
        if (!next || next <= fp || next >= stackEnd) break;
        previous = fp;
        fp = next;
    }
}

void writeMaps() {
    // open/read/write are async-signal-safe. Keep the map with the recorded PC
    // so an address can be resolved even if Android did not create a tombstone.
    int maps = static_cast<int>(syscall(SYS_openat, AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0));
    if (maps < 0) return;
    writeText("maps:\n");
    char buffer[4096];
    size_t total = 0;
    while (total < 1024 * 1024) {
        ssize_t count = syscall(SYS_read, maps, buffer, sizeof(buffer));
        if (count <= 0) break;
        int fd = recordFd.load(std::memory_order_relaxed);
        if (fd < 0 || write(fd, buffer, static_cast<size_t>(count)) < 0) break;
        total += static_cast<size_t>(count);
    }
    syscall(SYS_close, maps);
    writeText("\n--- END NATIVE EVENT ---\n");
}

void recordEvent(const char* kind, int signal, const siginfo_t* info, uintptr_t fault,
                 uintptr_t pc, uintptr_t lr, uintptr_t fp, uintptr_t sp) {
    if (recordFd.load(std::memory_order_relaxed) < 0 ||
        recording.test_and_set(std::memory_order_acquire)) return;
    int savedErrno = errno;
    int fd = recordFd.load(std::memory_order_relaxed);
    // Keep the latest fault. ART may handle earlier signals and continue, so
    // an append-only first-N-events file can miss the later fatal signal.
    ftruncate(fd, 0);
    lseek(fd, 0, SEEK_SET);
    writeText("\n--- NATIVE EVENT ---\n");
    writeText(kind);
    writeText("\n");
    writeNumber("pid: ", static_cast<uintptr_t>(getpid()), false);
    writeNumber("tid: ", static_cast<uintptr_t>(syscall(SYS_gettid)), false);
    writeNumber("signal: ", static_cast<uintptr_t>(signal), false);
    const int code = info ? info->si_code : 0;
    writeSigned("signal code: ", code);
    if (info && code <= 0) {
        writeNumber("signal sender pid: ", static_cast<uintptr_t>(info->si_pid), false);
        writeNumber("signal sender uid: ", static_cast<uintptr_t>(info->si_uid), false);
    }
    writeNumber("fault address: ", fault, true);
    writeNumber("pc: ", pc, true);
    writeNumber("lr: ", lr, true);
    writeNumber("fp: ", fp, true);
    writeNumber("sp: ", sp, true);
    // Do not dereference potentially corrupt stack memory in a fatal signal handler.
    if (pc) writeNumber("frame: ", pc, true);
    if (lr && lr != pc) writeNumber("frame: ", lr, true);

    uintptr_t origin[ maxOriginFrames ];
    size_t originCount = 0;
    int originKindValue = ORIGIN_NONE;
    pid_t senderPid = 0, senderTid = 0;
    const pid_t signalSenderPid = info && info->si_code <= 0 ? info->si_pid : 0;
    if (readSignalOrigin(signal, signalSenderPid, originKindValue, senderPid, senderTid, origin, originCount)) {
        const char* originName = originKindValue == ORIGIN_RAISE ? "raise"
            : originKindValue == ORIGIN_KILL ? "kill" : "signal API";
        writeText("signal origin: ");
        writeText(originName);
        writeText("\n");
        writeNumber("signal origin pid: ", static_cast<uintptr_t>(senderPid), false);
        writeNumber("signal origin tid: ", static_cast<uintptr_t>(senderTid), false);
        for (size_t i = 0; i < originCount; ++i)
            writeNumber("origin frame: ", origin[i], true);
    }
    writeMaps();
    errno = savedErrno;
    recording.clear(std::memory_order_release);
}

void captureSignal(int signal, siginfo_t* info, void* rawContext) {
    uintptr_t pc = 0, lr = 0, fp = 0, sp = 0;
    auto* context = static_cast<ucontext_t*>(rawContext);
    if (context) {
#if defined(__aarch64__)
        pc = context->uc_mcontext.pc;
        lr = context->uc_mcontext.regs[30];
        fp = context->uc_mcontext.regs[29];
        sp = context->uc_mcontext.sp;
#elif defined(__arm__)
        pc = context->uc_mcontext.arm_pc;
        lr = context->uc_mcontext.arm_lr;
        fp = context->uc_mcontext.arm_fp;
        sp = context->uc_mcontext.arm_sp;
#endif
    }
    if (signal != SIGABRT || !abortRecorded.load(std::memory_order_relaxed)) {
        const uintptr_t fault = signal == SIGSEGV || signal == SIGBUS || signal == SIGILL || signal == SIGFPE
            ? reinterpret_cast<uintptr_t>(info ? info->si_addr : nullptr) : 0;
        recordEvent("signal", signal, info, fault, pc, lr, fp, sp);
    }

    for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); ++i) {
        if (signals[i] != signal) continue;
        const auto& old = previousActions[i];
        // sa_handler and sa_sigaction share a union. Check the special values
        // before treating the pointer as an SA_SIGINFO function.
        if (old.sa_handler == SIG_IGN) {
            return;
        }
        if (old.sa_handler != SIG_DFL && old.sa_handler &&
            (old.sa_flags & SA_SIGINFO) && old.sa_sigaction != captureSignal) {
            old.sa_sigaction(signal, info, rawContext);
            return;
        }
        if (old.sa_handler != SIG_DFL && old.sa_handler && !(old.sa_flags & SA_SIGINFO)) {
            old.sa_handler(signal);
            return;
        }
        sigaction(signal, &old, nullptr);
        syscall(SYS_tgkill, getpid(), syscall(SYS_gettid), signal);
        return;
    }
}

__attribute__((noinline)) void captureAbort() {
    abortRecorded.store(true, std::memory_order_relaxed);
    recordEvent("abort", SIGABRT, nullptr, 0,
                reinterpret_cast<uintptr_t>(__builtin_return_address(0)), 0, 0, 0);
    if (backtraceFunction) {
        void* frames[32];
        int count = backtraceFunction(frames, 32);
        for (int i = 0; i < count; ++i) writeNumber("frame: ", reinterpret_cast<uintptr_t>(frames[i]), true);
    }
    if (originalAbort) originalAbort();
    _exit(128 + SIGABRT);
}
}

void installVirtualCrashCapture(const char* path) {
    initializeVirtualShortHooks();
    if (!path || !*path) return;
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return;
    int oldFd = recordFd.exchange(fd);
    if (oldFd >= 0) close(oldFd);
    abortRecorded.store(false);
    if (installed.exchange(true)) return;

    backtraceFunction = reinterpret_cast<int (*)(void**, int)>(dlsym(RTLD_DEFAULT, "backtrace"));
    void* libc = dlopen("libc.so", RTLD_NOW | RTLD_LOCAL);
    int abortHookResult = -1;
    if (libc) {
        void* symbol = dlsym(libc, "abort");
        if (symbol) abortHookResult = DobbyHook(symbol, reinterpret_cast<void*>(captureAbort),
                                               reinterpret_cast<void**>(&originalAbort));
        if (abortHookResult != 0) {
            originalAbort = nullptr;
            __android_log_print(ANDROID_LOG_WARN, "VirtualCrash", "abort hook unavailable");
        }
        symbol = dlsym(libc, "kill");
        if (symbol && DobbyHook(symbol, reinterpret_cast<void*>(captureKill),
                                reinterpret_cast<void**>(&originalKill)) != 0)
            originalKill = nullptr;
        symbol = dlsym(libc, "raise");
        if (symbol && DobbyHook(symbol, reinterpret_cast<void*>(captureRaise),
                                reinterpret_cast<void**>(&originalRaise)) != 0)
            originalRaise = nullptr;
        dlclose(libc);
    }
    for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); ++i) {
        struct sigaction action{};
        action.sa_sigaction = captureSignal;
        sigemptyset(&action.sa_mask);
        action.sa_flags = SA_SIGINFO | SA_ONSTACK;
        if (sigaction(signals[i], &action, &previousActions[i]) != 0)
            __android_log_print(ANDROID_LOG_WARN, "VirtualCrash", "signal %d hook unavailable", signals[i]);
    }
    __android_log_print(ANDROID_LOG_INFO, "VirtualCrash",
                        "capture installed pid=%d abortHook=%d killHook=%d raiseHook=%d",
                        getpid(), abortHookResult, originalKill != nullptr, originalRaise != nullptr);
}
