// ARM64 hardware breakpoint and watchpoint registers via ptrace regsets
#include "hwdebug.h"

#include <cstddef>
#include <cstring>
#include <elf.h>
#include <sys/ptrace.h>
#include <sys/uio.h>

#ifndef NT_ARM_HW_BREAK
#define NT_ARM_HW_BREAK 0x402
#endif
#ifndef NT_ARM_HW_WATCH
#define NT_ARM_HW_WATCH 0x403
#endif

struct DebugState {
    uint32_t info;
    uint32_t pad;
    struct {
        uint64_t address;
        uint32_t control;
        uint32_t pad;
    } slots[16];
};

bool read_registers(pid_t tid, Registers* registers, bool* compat) {
    iovec io{registers, sizeof(*registers)};
    if (ptrace(PTRACE_GETREGSET, tid, reinterpret_cast<void*>(NT_PRSTATUS), &io) != 0) return false;
    if (compat) *compat = io.iov_len != sizeof(*registers);
    return true;
}

int hw_slot_count(pid_t tid, bool watch, uint32_t* info) {
    DebugState state{};
    iovec io{&state, sizeof(state)};
    if (ptrace(PTRACE_GETREGSET, tid, reinterpret_cast<void*>(watch ? NT_ARM_HW_WATCH : NT_ARM_HW_BREAK), &io) != 0)
        return -1;
    if (info) *info = state.info;
    return static_cast<int>(state.info & 0xff);
}

bool hw_write(pid_t tid, bool watch, const std::vector<HwSlot>& slots) {
    if (slots.empty()) return true;
    DebugState state{};
    for (size_t i = 0; i < slots.size() && i < 16; i++) {
        state.slots[i].address = slots[i].address;
        state.slots[i].control = slots[i].control;
    }
    iovec io{&state, offsetof(DebugState, slots) + sizeof(state.slots[0]) * slots.size()};
    return ptrace(PTRACE_SETREGSET, tid, reinterpret_cast<void*>(watch ? NT_ARM_HW_WATCH : NT_ARM_HW_BREAK), &io) == 0;
}

uint32_t breakpoint_control() { return (0xfu << 5) | (2u << 1) | 1u; }

uint32_t watchpoint_control(int access, int length, int byte_offset) {
    uint32_t mask = ((1u << length) - 1u) << byte_offset;
    return (mask << 5) | (static_cast<uint32_t>(access) << 3) | (2u << 1) | 1u;
}
