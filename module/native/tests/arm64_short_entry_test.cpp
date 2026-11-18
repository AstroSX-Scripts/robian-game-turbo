// Local ARM64 regression test. Only patches private, synthetic code pages.
#include "dobby.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

#if !defined(__aarch64__)
#error This executable tests ARM64 instructions and must run on ARM64.
#endif

using IntFunction = int (*)();

static int replacement() { return 41; }

static uint32_t *makeShortEntries() {
    auto pageSize = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    auto *page = static_cast<uint32_t *>(mmap(nullptr, pageSize,
        PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    assert(page != MAP_FAILED);
    const uint32_t entries[] = {
        0x528000e0, 0xd65f03c0, // mov w0, #7; ret (eight-byte function)
        0x52800c60, 0xd65f03c0, // mov w0, #99; ret (adjacent function)
        0xd503201f, 0xd503201f, 0xd503201f, 0xd503201f,
    };
    memcpy(page, entries, sizeof(entries));
    __builtin___clear_cache(reinterpret_cast<char *>(page),
                            reinterpret_cast<char *>(page + 8));
    assert(mprotect(page, pageSize, PROT_READ | PROT_EXEC) == 0);
    return page;
}

int main(int argc, char **argv) {
    uint32_t *entries = makeShortEntries();
    uint32_t before[8];
    memcpy(before, entries, sizeof(before));
    auto target = reinterpret_cast<IntFunction>(entries);
    auto neighbor = reinterpret_cast<IntFunction>(entries + 2);
    assert(target() == 7 && neighbor() == 99);
    dobby_dummy_func_t original = nullptr;

    if (argc == 2 && strcmp(argv[1], "--measure-wide-patch") == 0) {
        int result = DobbyHook(entries,
            reinterpret_cast<dobby_dummy_func_t>(replacement), &original);
        bool neighborChanged = memcmp(before + 2, entries + 2, 8) != 0;
        printf("Old engine without runtime near-branch activation: rc=%d, neighbor overwritten=%s\n",
               result, neighborChanged ? "YES" : "no");
        assert(result == 0 && neighborChanged);
        // Do not execute the corrupted neighbor; the bytes prove the overflow.
        return 0;
    }

    // An unavailable near branch must fail before writing a wide fallback.
    int result = DobbyHook(entries,
        reinterpret_cast<dobby_dummy_func_t>(replacement), &original);
    assert(result != 0 && original == nullptr);
    assert(memcmp(before, entries, sizeof(before)) == 0);
    assert(target() == 7 && neighbor() == 99);

    dobby_enable_near_branch_trampoline();
    result = DobbyHook(entries,
        reinterpret_cast<dobby_dummy_func_t>(replacement), &original);
    assert(result == 0 && original);
    assert((entries[0] & 0xfc000000) == 0x14000000); // one ARM64 B instruction
    assert(memcmp(before + 1, entries + 1, sizeof(before) - 4) == 0);
    assert(target() == 41);
    assert(reinterpret_cast<IntFunction>(original)() == 7);
    assert(neighbor() == 99);
    assert(DobbyDestroy(entries) == 0);
    assert(memcmp(before, entries, sizeof(before)) == 0);
    assert(target() == 7 && neighbor() == 99);
    puts("PASS: wide fallback rejected; four-byte hook, original trampoline, neighbor and unhook all work");
}
