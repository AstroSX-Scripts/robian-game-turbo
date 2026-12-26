// ARM64 hardware breakpoint and watchpoint registers via ptrace regsets
#pragma once

#include <cstdint>
#include <sys/types.h>
#include <vector>

struct HwSlot {
    uint64_t address = 0;
    uint32_t control = 0;
};

struct Registers {
    uint64_t x[31];
    uint64_t sp;
    uint64_t pc;
    uint64_t pstate;
};

bool read_registers(pid_t tid, Registers* registers, bool* compat);
int hw_slot_count(pid_t tid, bool watch, uint32_t* info);
bool hw_write(pid_t tid, bool watch, const std::vector<HwSlot>& slots);
uint32_t breakpoint_control();
uint32_t watchpoint_control(int access, int length, int byte_offset);
