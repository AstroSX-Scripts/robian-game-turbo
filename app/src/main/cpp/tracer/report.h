// Formats breakpoint and watchpoint hits for rgt-breakpoints.txt
#pragma once

#include "hwdebug.h"
#include "maps.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

struct Target {
    int pid = 0;
    int memory = -1;
    std::vector<Mapping> maps;
};

bool read_memory(const Target &target, uint64_t address, void *buffer, size_t size);
std::string thread_name(int pid, int tid);
std::vector<uint64_t> backtrace(const Target &target, const Registers &registers);
std::string registers_line(const Target &target, const Registers &registers);
std::string backtrace_line(const Target &target, const Registers &registers);
std::string pointer_dumps(const Target &target, const Registers &registers);
std::string snapshot_report(const Target &target, int tid, const Registers &registers,
                            const std::vector<std::pair<int, Registers>> &threads);
