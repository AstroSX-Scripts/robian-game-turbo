// Hooks 32-bit functions too short for Dobby's patch
#include "thumb_hook.h"

#if defined(__arm__)
#include <sys/mman.h>
#include <unistd.h>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

namespace robian::engine {
namespace {

constexpr uintptr_t kDobbyPatch = 10;
constexpr intptr_t kReach = 15 << 20;  // a B.W reaches 16 MB either way
constexpr size_t kStub = 40;           // a jump (8), and a copy of the function with its last jump

uint16_t half(uintptr_t address) {
    uint16_t value;
    std::memcpy(&value, reinterpret_cast<void*>(address), 2);
    return value;
}
bool isWide(uint16_t first) { return (first & 0xf800) >= 0xe800; }
bool isWideBranch(uint16_t first, uint16_t second) { return (first & 0xf800) == 0xf000 && (second & 0xd000) == 0x9000; }
bool isReturn(uint16_t code) { return (code & 0xff87) == 0x4700 || (code & 0xff00) == 0xbd00; }  // BX, POP {pc}

// The bytes up to and including the instruction that leaves the function, or 0
// when it is longer than |kDobbyPatch|.
uintptr_t tinySize(uintptr_t start) {
    for (uintptr_t at = 0; at < kDobbyPatch;) {
        const uint16_t first = half(start + at);
        if (isWide(first)) {
            const bool leaves = isWideBranch(first, half(start + at + 2));
            at += 4;
            if (leaves) return at <= kDobbyPatch ? at : 0;
        } else {
            at += 2;
            if (isReturn(first) || (first & 0xf800) == 0xe000) return at;
        }
    }
    return 0;
}

// Means the same at another address. |next|: the half word after a short one.
bool movable(uint16_t first, uint16_t next) {
    if (isWide(first)) return (first & 0xfff0) == 0xf8d0 && (first & 15) != 15;  // LDR.W, not from the pc
    if ((first & 0xff00) == 0x4700) return (first >> 3 & 15) != 15;              // BX
    if ((first & 0xfc00) == 0x4400)
        return (first >> 3 & 15) != 15 && ((first & 7) | (first >> 4 & 8)) != 15;  // high registers, not the pc
    if ((first & 0xff0f) == 0xbf08) return !isWide(next);                          // IT, for one short instruction
    return (first & 0xf800) != 0x4800 && (first & 0xf800) != 0xa000 &&             // LDR and ADR from the pc
           (first & 0xf000) != 0xd000 && (first & 0xf800) != 0xe000 &&             // B
           (first & 0xf500) != 0xb100 && (first & 0xff00) != 0xbf00;               // CBZ, IT
}

uintptr_t wideBranchTarget(uintptr_t at) {
    const uint32_t first = half(at), second = half(at + 2);
    const uint32_t s = first >> 10 & 1, i1 = !((second >> 13 & 1) ^ s), i2 = !((second >> 11 & 1) ^ s);
    const uint32_t offset = s << 24 | i1 << 23 | i2 << 22 | (first & 0x3ff) << 12 | (second & 0x7ff) << 1;
    return at + 4 + uintptr_t(int32_t(offset << 7) >> 7);
}

void putHalf(uint8_t*& out, uint16_t value) {
    std::memcpy(out, &value, 2);
    out += 2;
}
// LDR.W pc, [pc] and the address, on a word boundary.
void putJump(uint8_t*& out, uintptr_t to) {
    if (reinterpret_cast<uintptr_t>(out) & 2) putHalf(out, 0xbf00);
    putHalf(out, 0xf8df);
    putHalf(out, 0xf000);
    std::memcpy(out, &to, 4);
    out += 4;
}

struct Page {
    uint8_t* start;
    size_t used;
};
bool reaches(uintptr_t from, uintptr_t to) {
    const intptr_t distance = intptr_t(to - from);
    return distance > -kReach && distance < kReach;
}

// Memory for a stub that a branch at |target| reaches.
uint8_t* stubNear(uintptr_t target) {
    static std::vector<Page> pages;
    const size_t size = size_t(sysconf(_SC_PAGESIZE));
    for (Page& page : pages)
        if (page.used + kStub <= size && reaches(target, uintptr_t(page.start))) {
            uint8_t* stub = page.start + page.used;
            page.used += kStub;
            return stub;
        }
    const uintptr_t home = target & ~uintptr_t(size - 1);
    for (intptr_t step = 0x10000; step < kReach; step += 0x10000)
        for (const intptr_t offset : {step, -step}) {
            void* made = mmap(reinterpret_cast<void*>(home + uintptr_t(offset)), size,
                              PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (made == MAP_FAILED) return nullptr;
            if (reaches(target, uintptr_t(made))) {
                pages.push_back({static_cast<uint8_t*>(made), kStub});
                return static_cast<uint8_t*>(made);
            }
            munmap(made, size);
        }
    return nullptr;
}

}  // namespace

bool thumbFunctionIsTiny(void* target) {
    const uintptr_t address = uintptr_t(target);
    return (address & 1) && tinySize(address & ~uintptr_t(1)) != 0;
}

int hookTinyThumbFunction(void* target, void* replacement, void** original) {
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    const uintptr_t start = uintptr_t(target) & ~uintptr_t(1), size = tinySize(start);
    if (size < 4) return -1;
    uint8_t* stub = stubNear(start);
    if (!stub) return -1;
    uint8_t* out = stub;
    putJump(out, uintptr_t(replacement));
    uint8_t* const copy = out;
    for (uintptr_t at = start; at < start + size;) {
        const uint16_t first = half(at);
        if (isWide(first) && isWideBranch(first, half(at + 2))) {
            putJump(out, wideBranchTarget(at) | 1);
            break;
        }
        if (!movable(first, half(at + 2))) return -1;
        putHalf(out, first);
        if (isWide(first)) putHalf(out, half(at + 2));
        at += isWide(first) ? 4 : 2;
    }
    __builtin___clear_cache(reinterpret_cast<char*>(stub), reinterpret_cast<char*>(stub + kStub));

    const uintptr_t page = uintptr_t(sysconf(_SC_PAGESIZE)), from = start & ~(page - 1);
    const size_t length = ((start + 4 + page - 1) & ~(page - 1)) - from;
    if (mprotect(reinterpret_cast<void*>(from), length, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) return -1;
    if (original) *original = reinterpret_cast<void*>(uintptr_t(copy) | 1);
    const uint32_t offset = uint32_t(uintptr_t(stub) - (start + 4));
    const uint32_t s = offset >> 24 & 1, j1 = !((offset >> 23 & 1) ^ s), j2 = !((offset >> 22 & 1) ^ s);
    const uint16_t branch[2] = {uint16_t(0xf000 | s << 10 | (offset >> 12 & 0x3ff)),
                                uint16_t(0x9000 | j1 << 13 | j2 << 11 | (offset >> 1 & 0x7ff))};
    std::memcpy(reinterpret_cast<void*>(start), branch, 4);
    __builtin___clear_cache(reinterpret_cast<char*>(start), reinterpret_cast<char*>(start + 4));
    mprotect(reinterpret_cast<void*>(from), length, PROT_READ | PROT_EXEC);
    return 0;
}

}  // namespace robian::engine
#endif
