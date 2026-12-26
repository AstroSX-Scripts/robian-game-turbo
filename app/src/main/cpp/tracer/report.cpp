// Formats breakpoint and watchpoint hits for breakpoints.txt
#include "report.h"

#include <cinttypes>
#include <cstdio>
#include <fstream>
#include <unistd.h>

static constexpr uint64_t ADDRESS_MASK = 0x0000ffffffffffffull;
static constexpr size_t DUMP_BYTES = 512;

static std::string hex(uint64_t value) {
    char text[24];
    snprintf(text, sizeof(text), "0x%" PRIx64, value);
    return text;
}

static std::string register_name(int index) {
    if (index == 29) return "fp";
    if (index == 30) return "lr";
    return "x" + std::to_string(index);
}

bool read_memory(const Target& target, uint64_t address, void* buffer, size_t size) {
    return target.memory >= 0 &&
           pread64(target.memory, buffer, size, static_cast<off64_t>(address)) == static_cast<ssize_t>(size);
}

std::string thread_name(int pid, int tid) {
    std::ifstream file("/proc/" + std::to_string(pid) + "/task/" + std::to_string(tid) + "/comm");
    std::string name;
    std::getline(file, name);
    return name.empty() ? "?" : name;
}

std::vector<uint64_t> backtrace(const Target& target, const Registers& registers) {
    std::vector<uint64_t> frames{registers.pc, registers.x[30] & ADDRESS_MASK};
    uint64_t frame = registers.x[29];
    for (int depth = 0; depth < 32 && frame != 0 && (frame & 0xf) == 0; depth++) {
        uint64_t record[2];
        if (!read_memory(target, frame, record, sizeof(record))) break;
        uint64_t ret = record[1] & ADDRESS_MASK;
        if (ret == 0) break;
        if (frames.size() > 2 || ret != frames[1]) frames.push_back(ret);
        if (record[0] <= frame) break;
        frame = record[0];
    }
    return frames;
}

std::string registers_line(const Target& target, const Registers& registers) {
    std::string line = "pc=" + describe_address(target.maps, registers.pc) +
                       " lr=" + describe_address(target.maps, registers.x[30] & ADDRESS_MASK) +
                       " sp=" + hex(registers.sp);
    for (int i = 0; i < 30; i++) line += " " + register_name(i) + "=" + hex(registers.x[i]);
    return line;
}

std::string backtrace_line(const Target& target, const Registers& registers) {
    std::string line = "bt=";
    std::vector<uint64_t> frames = backtrace(target, registers);
    for (size_t i = 0; i < frames.size(); i++) {
        if (i) line += " < ";
        line += describe_address(target.maps, frames[i]);
    }
    return line;
}

static std::string hex_dump(const Target& target, const std::string& label, uint64_t value) {
    const Mapping* mapping = find_mapping(target.maps, value);
    if (!mapping || !mapping->readable) return "";
    uint64_t start = value >= mapping->start + DUMP_BYTES / 2 ? value - DUMP_BYTES / 2 : mapping->start;
    start &= ~0xfull;
    uint64_t end = start + DUMP_BYTES < mapping->end ? start + DUMP_BYTES : mapping->end;
    std::vector<uint8_t> bytes(end - start);
    if (bytes.empty() || !read_memory(target, start, bytes.data(), bytes.size())) return "";
    std::string text = "  " + label + "=" + hex(value) + " (" + describe_address(target.maps, value) + ")\n";
    char line[128];
    for (size_t row = 0; row < bytes.size(); row += 16) {
        int used = snprintf(line, sizeof(line), "    %016" PRIx64 "%s", start + row,
                            value >= start + row && value < start + row + 16 ? " >" : "  ");
        for (size_t i = row; i < row + 16 && i < bytes.size(); i++) {
            used += snprintf(line + used, sizeof(line) - used, " %02x", bytes[i]);
        }
        text += line;
        text += '\n';
    }
    return text;
}

std::string pointer_dumps(const Target& target, const Registers& registers) {
    std::string text;
    for (int i = 0; i < 31; i++) text += hex_dump(target, register_name(i), registers.x[i] & ADDRESS_MASK);
    text += hex_dump(target, "sp", registers.sp);
    return text;
}

std::string snapshot_report(const Target& target, int tid, const Registers& registers,
                            const std::vector<std::pair<int, Registers>>& threads) {
    std::string text = "pid: " + std::to_string(target.pid) + ", tid: " + std::to_string(tid) +
                       ", name: " + thread_name(target.pid, tid) + "\n";
    text += "registers:\n";
    for (int i = 0; i < 31; i++) {
        text += "  " + register_name(i) + " " + hex(registers.x[i]) + "  " +
                describe_address(target.maps, registers.x[i] & ADDRESS_MASK) + "\n";
    }
    text += "  sp " + hex(registers.sp) + "\n  pc " + hex(registers.pc) + "  " +
            describe_address(target.maps, registers.pc) + "\n";
    text += "  pstate " + hex(registers.pstate) + "\nbacktrace:\n";
    std::vector<uint64_t> frames = backtrace(target, registers);
    for (size_t i = 0; i < frames.size(); i++) {
        text +=
            "  #" + std::to_string(i) + " " + hex(frames[i]) + "  " + describe_address(target.maps, frames[i]) + "\n";
    }
    text += "memory near pointer registers:\n" + pointer_dumps(target, registers);
    text += "threads:\n";
    for (const auto& [other, state] : threads) {
        text += "  " + std::to_string(other) + " " + thread_name(target.pid, other) +
                " pc=" + describe_address(target.maps, state.pc) +
                " lr=" + describe_address(target.maps, state.x[30] & ADDRESS_MASK) + "\n";
    }
    text += "maps:\n";
    for (const Mapping& mapping : target.maps) {
        char line[96];
        snprintf(line, sizeof(line), "  %012" PRIx64 "-%012" PRIx64 " %c %08" PRIx64 " ", mapping.start, mapping.end,
                 mapping.readable ? 'r' : '-', mapping.offset);
        text += line + mapping.path + "\n";
    }
    return text;
}
