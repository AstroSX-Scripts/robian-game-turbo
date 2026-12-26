// Tracer: ptrace breakpoints and watchpoints for one guest process
#include "hwdebug.h"
#include "maps.h"
#include "report.h"
#include "rules.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <iostream>
#include <map>
#include <poll.h>
#include <set>
#include <string>
#include <sys/ptrace.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#ifndef TRAP_BRKPT
#define TRAP_BRKPT 1
#endif
#ifndef TRAP_HWBKPT
#define TRAP_HWBKPT 4
#endif

static constexpr uint32_t BRK_INSTRUCTION = 0xd4200000;

struct Thread {
    bool stopped = false;
    bool pending = false;
    bool configured = false;
    int status = 0;
};

struct Breakpoint {
    std::vector<int> rules;
    int slot = -1;
    uint32_t original = 0;
};

struct WatchSlot {
    int rule = -1;
    uint64_t address = 0;
    uint64_t aligned = 0;
    int length = 0;
    int access = 0;
};

static Target target;
static std::map<int, Thread> threads;
static std::vector<Rule> rules;
static std::map<uint64_t, Breakpoint> breakpoints;
static std::vector<uint64_t> break_slots;
static std::vector<WatchSlot> watch_slots;
static volatile sig_atomic_t tick_due = 0;
static volatile sig_atomic_t quit = 0;
static auto started = std::chrono::steady_clock::now();

static void emit(const std::string& text) {
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    printf("[%9.3f] %s\n", seconds, text.c_str());
    fflush(stdout);
}

static void info(const std::string& text) { emit("# " + text); }

static std::string hex(uint64_t value) {
    char text[24];
    snprintf(text, sizeof(text), "0x%" PRIx64, value);
    return text;
}

static Rule* rule_by_id(int id) {
    for (Rule& rule : rules) {
        if (rule.id == id) return &rule;
    }
    return nullptr;
}

static bool is_job_stop(int status) {
    int signal = WSTOPSIG(status);
    return signal == SIGSTOP || signal == SIGTSTP || signal == SIGTTIN || signal == SIGTTOU;
}

static void resume(int tid, int signal) {
    auto found = threads.find(tid);
    if (found == threads.end()) return;
    ptrace(PTRACE_CONT, tid, nullptr, reinterpret_cast<void*>(static_cast<intptr_t>(signal)));
    found->second.stopped = false;
}

static std::vector<HwSlot> break_registers(int skip) {
    std::vector<HwSlot> slots(break_slots.size());
    for (size_t i = 0; i < break_slots.size(); i++) {
        if (break_slots[i] && static_cast<int>(i) != skip) slots[i] = {break_slots[i], breakpoint_control()};
    }
    return slots;
}

static std::vector<HwSlot> watch_registers(int skip) {
    std::vector<HwSlot> slots(watch_slots.size());
    for (size_t i = 0; i < watch_slots.size(); i++) {
        const WatchSlot& slot = watch_slots[i];
        if (slot.rule >= 0 && static_cast<int>(i) != skip) {
            slots[i] = {slot.aligned,
                        watchpoint_control(slot.access, slot.length, static_cast<int>(slot.address - slot.aligned))};
        }
    }
    return slots;
}

static void apply_thread(int tid, int skip_break, int skip_watch) {
    hw_write(tid, false, break_registers(skip_break));
    hw_write(tid, true, watch_registers(skip_watch));
}

static void forget(int tid) { threads.erase(tid); }

static void stop_all(int except) {
    std::vector<int> waiting;
    for (auto& [tid, thread] : threads) {
        if (tid != except && !thread.stopped) {
            ptrace(PTRACE_INTERRUPT, tid, nullptr, nullptr);
            waiting.push_back(tid);
        }
    }
    for (int tid : waiting) {
        int status;
        pid_t result;
        while ((result = waitpid(tid, &status, __WALL)) < 0 && errno == EINTR) {}
        if (result < 0 || WIFEXITED(status) || WIFSIGNALED(status)) {
            forget(tid);
            continue;
        }
        Thread& thread = threads[tid];
        thread.stopped = true;
        if (!thread.configured) {
            apply_thread(tid, -1, -1);
            thread.configured = true;
        }
        bool interrupt = (status >> 16) == PTRACE_EVENT_STOP && !is_job_stop(status);
        if (!interrupt) {
            thread.pending = true;
            thread.status = status;
        }
    }
}

static void resume_all(int except) {
    for (auto& [tid, thread] : threads) {
        if (tid != except && thread.stopped && !thread.pending) resume(tid, 0);
    }
}

static void apply_all(int except) {
    stop_all(except);
    for (auto& [tid, thread] : threads) {
        if (thread.stopped) apply_thread(tid, -1, -1);
    }
    resume_all(except);
}

static int any_stopped(int except) {
    if (except && threads.count(except)) return except;
    for (auto& [tid, thread] : threads) {
        if (thread.stopped) return tid;
    }
    return 0;
}

static bool patch_instruction(int tid, uint64_t address, uint32_t instruction, uint32_t* previous) {
    uint64_t aligned = address & ~7ull;
    int shift = (address & 4) ? 32 : 0;
    errno = 0;
    long word = ptrace(PTRACE_PEEKTEXT, tid, reinterpret_cast<void*>(aligned), nullptr);
    if (errno) return false;
    uint64_t value = static_cast<uint64_t>(word);
    if (previous) *previous = static_cast<uint32_t>(value >> shift);
    value = (value & ~(0xffffffffull << shift)) | (static_cast<uint64_t>(instruction) << shift);
    return ptrace(PTRACE_POKETEXT, tid, reinterpret_cast<void*>(aligned), reinterpret_cast<void*>(value)) == 0;
}

static void register_clone(int tid) {
    unsigned long child = 0;
    if (ptrace(PTRACE_GETEVENTMSG, tid, nullptr, &child) == 0 && child && !threads.count(static_cast<int>(child))) {
        threads[static_cast<int>(child)] = Thread{};
    }
}

static int single_step(int tid) {
    for (;;) {
        ptrace(PTRACE_SINGLESTEP, tid, nullptr, nullptr);
        int status;
        pid_t result;
        while ((result = waitpid(tid, &status, __WALL)) < 0 && errno == EINTR) {}
        if (result < 0 || WIFEXITED(status) || WIFSIGNALED(status)) {
            forget(tid);
            return -1;
        }
        int event = status >> 16;
        if (event == PTRACE_EVENT_CLONE) {
            register_clone(tid);
            return 0;
        }
        if (event == PTRACE_EVENT_STOP && !is_job_stop(status)) continue;
        if (event) return 0;
        int signal = WSTOPSIG(status);
        return signal == SIGTRAP ? 0 : signal;
    }
}

static bool use_rule(Rule& rule) {
    rule.hits++;
    return rule.action != Action::Count && rule.hits <= rule.cap;
}

static bool rule_active(const Rule& rule) { return rule.action == Action::Count || rule.hits < rule.cap; }

static std::vector<std::pair<int, Registers>> thread_registers(int tid) {
    std::vector<std::pair<int, Registers>> result;
    stop_all(tid);
    for (auto& [other, thread] : threads) {
        Registers registers{};
        if (thread.stopped && read_registers(other, &registers, nullptr)) result.emplace_back(other, registers);
    }
    resume_all(tid);
    return result;
}

static void write_hit(const Rule& rule, int tid, const Registers& registers, const std::string& headline) {
    if (!find_mapping(target.maps, registers.pc)) target.maps = read_maps(target.pid);
    std::string name = thread_name(target.pid, tid);
    std::string line = headline + " tid=" + std::to_string(tid) + " thread=\"" + name + "\" " +
                       registers_line(target, registers) + " " + backtrace_line(target, registers);
    if (rule.action == Action::Snapshot) {
        target.maps = read_maps(target.pid);
        emit("--- SNAPSHOT rule #" + std::to_string(rule.id) + " hit " + std::to_string(rule.hits) + " ---\n" + line +
             "\n" + snapshot_report(target, tid, registers, thread_registers(tid)) + "--- END SNAPSHOT ---");
    } else if (rule.action == Action::Dump) {
        emit(line + "\n" + pointer_dumps(target, registers));
    } else {
        emit(line);
    }
    if (rule.hits == rule.cap && rule.action != Action::Count) {
        info("rule #" + std::to_string(rule.id) + " reached count=" + std::to_string(rule.cap) +
             "; later hits are not recorded");
    }
}

static void release_watch(int rule_id) {
    for (WatchSlot& slot : watch_slots) {
        if (slot.rule == rule_id) slot = WatchSlot{};
    }
}

static bool arm_watch(Rule& rule, uint64_t address, int stopped) {
    int byte_offset = static_cast<int>(address & 7);
    if (byte_offset + rule.length > 8) {
        info("rule #" + std::to_string(rule.id) + ": watch " + hex(address) + " len=" + std::to_string(rule.length) +
             " crosses an 8-byte boundary; not armed");
        return false;
    }
    int free_slot = -1;
    for (size_t i = 0; i < watch_slots.size(); i++) {
        if (watch_slots[i].rule == rule.id) {
            free_slot = static_cast<int>(i);
            break;
        }
        if (free_slot < 0 && watch_slots[i].rule < 0) free_slot = static_cast<int>(i);
    }
    if (free_slot < 0) {
        info("rule #" + std::to_string(rule.id) + ": no free hardware watchpoint slot for " + hex(address));
        return false;
    }
    watch_slots[free_slot] = {rule.id, address, address & ~7ull, rule.length, rule.access};
    rule.watch_address = address;
    apply_all(stopped);
    if (++rule.arms > 20) return true;
    info("rule #" + std::to_string(rule.id) + ": watching " + hex(address) + " (" +
         describe_address(target.maps, address) + ") len=" + std::to_string(rule.length) +
         (rule.access == ACCESS_WRITE ? " w" : " rw") + " in slot " + std::to_string(free_slot));
    return true;
}

static void install_breakpoint(Rule& rule, uint64_t address) {
    auto found = breakpoints.find(address);
    if (found != breakpoints.end()) {
        found->second.rules.push_back(rule.id);
        info("rule #" + std::to_string(rule.id) + " shares the breakpoint at " + hex(address));
        return;
    }
    if (address & 3) {
        info("rule #" + std::to_string(rule.id) + ": " + hex(address) + " is not 4-byte aligned; not armed");
        return;
    }
    Breakpoint breakpoint;
    breakpoint.rules.push_back(rule.id);
    auto free_slot = std::find(break_slots.begin(), break_slots.end(), 0ull);
    if (free_slot != break_slots.end()) {
        *free_slot = address;
        breakpoint.slot = static_cast<int>(free_slot - break_slots.begin());
        breakpoints[address] = breakpoint;
        apply_all(0);
        info("rule #" + std::to_string(rule.id) + ": hardware breakpoint " + std::to_string(breakpoint.slot) + " at " +
             hex(address));
        return;
    }
    stop_all(0);
    int tid = any_stopped(0);
    if (tid && patch_instruction(tid, address, BRK_INSTRUCTION, &breakpoint.original)) {
        breakpoints[address] = breakpoint;
        info("rule #" + std::to_string(rule.id) + ": hardware slots are full; software breakpoint (BRK #0) at " +
             hex(address));
    } else {
        info("rule #" + std::to_string(rule.id) + ": could not write BRK at " + hex(address) + ": " + strerror(errno));
    }
    resume_all(0);
}

static void remove_breakpoint(uint64_t address, int stopped) {
    auto found = breakpoints.find(address);
    if (found == breakpoints.end()) return;
    if (found->second.slot >= 0) {
        break_slots[found->second.slot] = 0;
        breakpoints.erase(found);
        apply_all(stopped);
        return;
    }
    stop_all(stopped);
    int tid = any_stopped(stopped);
    if (tid) patch_instruction(tid, address, found->second.original, nullptr);
    breakpoints.erase(found);
    resume_all(stopped);
}

static void resolve_rules() {
    for (Rule& rule : rules) {
        if (rule.resolved) continue;
        uint64_t address;
        if (!resolve_location(target.maps, rule.module, rule.offset, &address)) continue;
        if (rule.kind == RuleKind::Watch) {
            if (rule.deref) {
                uint64_t pointer = 0;
                if (!read_memory(target, address, &pointer, sizeof(pointer)) || pointer == 0) continue;
                address = pointer;
            }
            address += rule.target_offset;
            rule.resolved = true;
            info("rule #" + std::to_string(rule.id) + " resolved " + location_text(rule) + " -> " + hex(address));
            arm_watch(rule, address, 0);
        } else {
            rule.resolved = true;
            rule.address = address;
            info("rule #" + std::to_string(rule.id) + " resolved " + location_text(rule) + " -> " + hex(address));
            install_breakpoint(rule, address);
        }
    }
}

static bool unresolved() {
    return std::any_of(rules.begin(), rules.end(), [](const Rule& rule) { return !rule.resolved; });
}

static void report_counts(bool final) {
    for (Rule& rule : rules) {
        if ((rule.action == Action::Count || final) && rule.hits != rule.reported_hits) {
            info("count rule #" + std::to_string(rule.id) + " " + location_text(rule) +
                 " hits=" + std::to_string(rule.hits));
            rule.reported_hits = rule.hits;
        }
    }
}

static void hit_breakpoint(int tid, uint64_t address) {
    Breakpoint breakpoint = breakpoints[address];
    Registers registers{};
    read_registers(tid, &registers, nullptr);
    bool keep = false;
    for (int id : breakpoint.rules) {
        Rule* rule = rule_by_id(id);
        if (!rule) continue;
        if (rule->kind == RuleKind::Break) {
            if (use_rule(*rule)) {
                write_hit(*rule, tid, registers,
                          "break #" + std::to_string(rule->id) + " hit " + std::to_string(rule->hits) + " " +
                              location_text(*rule) + (breakpoint.slot >= 0 ? " [hw]" : " [sw]"));
            }
            keep = keep || rule_active(*rule);
        } else if (rule->kind == RuleKind::On && rule_active(*rule)) {
            uint64_t base = rule->reg == REG_SP   ? registers.sp
                            : rule->reg == REG_PC ? registers.pc
                                                  : registers.x[rule->reg];
            uint64_t watched = base + static_cast<uint64_t>(rule->target_offset);
            if (watched != rule->watch_address) arm_watch(*rule, watched, tid);
            keep = true;
        }
    }
    int signal;
    if (breakpoint.slot >= 0) {
        apply_thread(tid, breakpoint.slot, -1);
        signal = single_step(tid);
        if (signal >= 0) apply_thread(tid, -1, -1);
    } else {
        stop_all(tid);
        patch_instruction(tid, address, breakpoint.original, nullptr);
        signal = single_step(tid);
        int writer = any_stopped(signal >= 0 ? tid : 0);
        if (writer) patch_instruction(writer, address, BRK_INSTRUCTION, nullptr);
        resume_all(signal >= 0 ? tid : 0);
    }
    if (!keep) {
        info("breakpoint at " + hex(address) + " disarmed: every rule reached its count");
        remove_breakpoint(address, signal >= 0 ? tid : 0);
    }
    if (signal >= 0) resume(tid, signal);
}

static uint64_t read_value(uint64_t address, int length) {
    uint64_t value = 0;
    read_memory(target, address, &value, static_cast<size_t>(length));
    return value;
}

static void hit_watch(int tid, int slot_index, const Registers& registers) {
    WatchSlot slot = watch_slots[slot_index];
    Rule* rule = rule_by_id(slot.rule);
    uint64_t before = read_value(slot.address, slot.length);
    apply_thread(tid, -1, slot_index);
    int signal = single_step(tid);
    if (signal >= 0) apply_thread(tid, -1, -1);
    uint64_t after = read_value(slot.address, slot.length);
    if (rule && use_rule(*rule)) {
        std::string headline =
            "watch #" + std::to_string(rule->id) + " hit " + std::to_string(rule->hits) + " addr=" + hex(slot.address) +
            " len=" + std::to_string(slot.length) + " before=" + hex(before) + " after=" + hex(after) +
            (before == after ? " (unchanged)" : "") + (after == 0 && before != 0 ? " NULL-WRITE" : "") +
            " writer_pc=" + describe_address(target.maps, registers.pc);
        write_hit(*rule, tid, registers, headline);
    }
    if (rule && !rule_active(*rule)) {
        release_watch(rule->id);
        apply_all(signal >= 0 ? tid : 0);
        info("watch rule #" + std::to_string(rule->id) + " disarmed: reached its count");
    }
    if (signal >= 0) resume(tid, signal);
}

static bool handle_trap(int tid) {
    siginfo_t signal_info{};
    if (ptrace(PTRACE_GETSIGINFO, tid, nullptr, &signal_info) != 0) return false;
    Registers registers{};
    if (!read_registers(tid, &registers, nullptr)) return false;
    if (signal_info.si_code == TRAP_BRKPT) {
        auto found = breakpoints.find(registers.pc);
        if (found != breakpoints.end() && found->second.slot < 0) {
            hit_breakpoint(tid, registers.pc);
            return true;
        }
        uint32_t instruction = 0;
        if (!read_memory(target, registers.pc, &instruction, sizeof(instruction)) || instruction == BRK_INSTRUCTION)
            return false;
        resume(tid, 0);
        return true;
    }
    if (signal_info.si_code != TRAP_HWBKPT) return false;
    auto found = breakpoints.find(registers.pc);
    if (found != breakpoints.end() && found->second.slot >= 0) {
        hit_breakpoint(tid, registers.pc);
        return true;
    }
    uint64_t address = reinterpret_cast<uint64_t>(signal_info.si_addr);
    int best = -1;
    uint64_t best_distance = UINT64_MAX;
    for (size_t i = 0; i < watch_slots.size(); i++) {
        if (watch_slots[i].rule < 0) continue;
        uint64_t start = watch_slots[i].address;
        uint64_t distance =
            address >= start ? (address < start + watch_slots[i].length ? 0 : address - start) : start - address;
        if (distance < best_distance) {
            best_distance = distance;
            best = static_cast<int>(i);
        }
    }
    if (best < 0 || best_distance > 64) {
        resume(tid, 0);
        return true;
    }
    hit_watch(tid, best, registers);
    return true;
}

static bool runtime_fault(int signal, uint64_t pc) {
    if (signal != SIGSEGV && signal != SIGBUS) return false;
    const Mapping* mapping = find_mapping(target.maps, pc);
    if (!mapping) return false;
    std::string name = mapping_name(mapping->path);
    auto ends_with = [&](const char* suffix) {
        size_t length = strlen(suffix);
        return name.size() >= length && name.compare(name.size() - length, length, suffix) == 0;
    };
    return name == "libart.so" || ends_with(".oat") || ends_with(".odex");
}

static void handle(int tid, int status) {
    if (WIFEXITED(status) || WIFSIGNALED(status)) {
        forget(tid);
        return;
    }
    if (!WIFSTOPPED(status)) return;
    Thread& thread = threads[tid];
    thread.stopped = true;
    thread.pending = false;
    if (!thread.configured) {
        apply_thread(tid, -1, -1);
        thread.configured = true;
    }
    int event = status >> 16;
    int signal = WSTOPSIG(status);
    if (event == PTRACE_EVENT_CLONE) {
        register_clone(tid);
        resume(tid, 0);
        return;
    }
    if (event == PTRACE_EVENT_STOP) {
        if (is_job_stop(status)) {
            ptrace(PTRACE_LISTEN, tid, nullptr, nullptr);
            thread.stopped = false;
        } else {
            resume(tid, 0);
        }
        return;
    }
    if (event) {
        resume(tid, 0);
        return;
    }
    if (signal == SIGTRAP && handle_trap(tid)) return;
    static int reported_signals = 0;
    Registers registers{};
    read_registers(tid, &registers, nullptr);
    if (reported_signals < 100 && !runtime_fault(signal, registers.pc)) {
        reported_signals++;
        siginfo_t signal_info{};
        ptrace(PTRACE_GETSIGINFO, tid, nullptr, &signal_info);
        info("signal " + std::to_string(signal) + " (" + strsignal(signal) +
             ") code=" + std::to_string(signal_info.si_code) +
             " addr=" + hex(reinterpret_cast<uint64_t>(signal_info.si_addr)) + " tid=" + std::to_string(tid) +
             " thread=\"" + thread_name(target.pid, tid) + "\" pc=" + describe_address(target.maps, registers.pc) +
             " lr=" + describe_address(target.maps, registers.x[30] & 0x0000ffffffffffffull));
    }
    resume(tid, signal);
}

static int seize_threads() {
    int error = 0;
    for (bool found = true; found;) {
        found = false;
        DIR* directory = opendir(("/proc/" + std::to_string(target.pid) + "/task").c_str());
        if (!directory) return errno;
        while (dirent* entry = readdir(directory)) {
            int tid = atoi(entry->d_name);
            if (tid <= 0 || threads.count(tid)) continue;
            if (ptrace(PTRACE_SEIZE, tid, nullptr, reinterpret_cast<void*>(PTRACE_O_TRACECLONE)) == 0) {
                threads[tid] = Thread{};
                found = true;
            } else if (errno != ESRCH) {
                error = errno;
            }
        }
        closedir(directory);
    }
    return error;
}

static void detach_all() {
    stop_all(0);
    for (auto& [address, breakpoint] : breakpoints) {
        int tid = any_stopped(0);
        if (breakpoint.slot < 0 && tid) patch_instruction(tid, address, breakpoint.original, nullptr);
    }
    std::fill(break_slots.begin(), break_slots.end(), 0);
    for (WatchSlot& slot : watch_slots) slot = WatchSlot{};
    for (auto& [tid, thread] : threads) {
        if (!thread.stopped) continue;
        apply_thread(tid, -1, -1);
        int signal = thread.pending && !(thread.status >> 16) ? WSTOPSIG(thread.status) : 0;
        if (signal == SIGTRAP) signal = 0;
        ptrace(PTRACE_DETACH, tid, nullptr, reinterpret_cast<void*>(static_cast<intptr_t>(signal)));
    }
    threads.clear();
}

static void report_waiting_names() {
    std::set<std::string> names;
    for (const Mapping& mapping : target.maps) {
        if (!mapping.path.empty()) names.insert(mapping_name(mapping.path));
    }
    std::string list;
    for (const std::string& name : names) {
        if (list.size() > 6000) break;
        list += list.empty() ? name : ", " + name;
    }
    for (const Rule& rule : rules) {
        if (!rule.resolved) info("rule #" + std::to_string(rule.id) + " still waiting for " + location_text(rule));
    }
    info("mapping names: " + list);
}

static void tick() {
    static auto last_maps = std::chrono::steady_clock::time_point{};
    static auto last_counts = std::chrono::steady_clock::now();
    static auto last_alive = std::chrono::steady_clock::now();
    static int waiting_reports = 0;
    auto now = std::chrono::steady_clock::now();
    pollfd input{STDIN_FILENO, POLLIN, 0};
    if (poll(&input, 1, 0) > 0) {
        char buffer[64];
        if ((input.revents & (POLLHUP | POLLERR)) || read(STDIN_FILENO, buffer, sizeof(buffer)) <= 0) quit = 1;
    }
    bool waiting = unresolved();
    if (now - last_maps >= std::chrono::milliseconds(waiting ? 200 : 2000)) {
        last_maps = now;
        target.maps = read_maps(target.pid);
        if (waiting) resolve_rules();
    }
    if (now - last_counts >= std::chrono::seconds(2)) {
        last_counts = now;
        report_counts(false);
    }
    if (now - last_alive >= std::chrono::seconds(10)) {
        last_alive = now;
        info("alive, " + std::to_string(threads.size()) + " threads traced");
        if (unresolved() && waiting_reports < 3) {
            waiting_reports++;
            report_waiting_names();
        }
    }
}

static void on_signal(int signal) {
    if (signal == SIGALRM)
        tick_due = 1;
    else
        quit = 1;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s PID < rules\n", argv[0]);
        return 2;
    }
    target.pid = atoi(argv[1]);
    for (std::string line; std::getline(std::cin, line) && line != "end";) {
        Rule rule;
        if (parse_rule(line, &rule))
            rules.push_back(rule);
        else if (!line.empty())
            info("ignored malformed rule: " + line);
    }
    struct sigaction action {};
    action.sa_handler = on_signal;
    sigaction(SIGALRM, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGHUP, &action, nullptr);
    signal(SIGPIPE, SIG_IGN);
    target.memory = open(("/proc/" + std::to_string(target.pid) + "/mem").c_str(), O_RDONLY | O_CLOEXEC);
    int attach_error = 0;
    for (int attempt = 0; attempt < 50 && threads.empty(); attempt++) {
        attach_error = seize_threads();
        if (threads.empty()) usleep(100000);
    }
    if (threads.empty()) {
        info("Tracer could not attach to PID " + std::to_string(target.pid) + ": " + strerror(attach_error) +
             (attach_error == EPERM ? " (the system blocks ptrace for this app user; root is needed on this device)"
                                    : ""));
        return 1;
    }
    stop_all(0);
    int first = any_stopped(0);
    bool compat = false;
    Registers registers{};
    if (!first || !read_registers(first, &registers, &compat) || compat) {
        info(compat ? "PID " + std::to_string(target.pid) + " is a 32-bit process; Tracer supports 64-bit guests only"
                    : "could not read registers of PID " + std::to_string(target.pid));
        detach_all();
        return 1;
    }
    uint32_t break_info = 0, watch_info = 0;
    int break_count = std::max(0, hw_slot_count(first, false, &break_info));
    int watch_count = std::max(0, hw_slot_count(first, true, &watch_info));
    break_slots.assign(break_count, 0);
    watch_slots.assign(watch_count, WatchSlot{});
    info("hw slots: breakpoints=" + std::to_string(break_count) + " watchpoints=" + std::to_string(watch_count) +
         " debug_arch=" + hex((watch_info >> 8) & 0xff));
    info("attached to PID " + std::to_string(target.pid) + " with " + std::to_string(threads.size()) + " threads, " +
         std::to_string(rules.size()) + " rules");
    resume_all(0);
    target.maps = read_maps(target.pid);
    resolve_rules();
    sigset_t blocked;
    sigemptyset(&blocked);
    for (int blocked_signal : {SIGALRM, SIGTERM, SIGINT, SIGHUP}) sigaddset(&blocked, blocked_signal);
    sigprocmask(SIG_BLOCK, &blocked, nullptr);
    itimerval timer{{0, 200000}, {0, 200000}};
    setitimer(ITIMER_REAL, &timer, nullptr);
    auto last_tick = std::chrono::steady_clock::now();
    while (!threads.empty() && !quit) {
        int tid = 0, status = 0;
        for (auto& [id, thread] : threads) {
            if (thread.pending) {
                tid = id;
                status = thread.status;
                thread.pending = false;
                break;
            }
        }
        if (!tid) {
            sigprocmask(SIG_UNBLOCK, &blocked, nullptr);
            tid = waitpid(-1, &status, __WALL);
            int error = errno;
            sigprocmask(SIG_BLOCK, &blocked, nullptr);
            if (tid < 0 && error == ECHILD) break;
        }
        if (tid > 0) handle(tid, status);
        auto now = std::chrono::steady_clock::now();
        if (tick_due || now - last_tick >= std::chrono::milliseconds(200)) {
            tick_due = 0;
            last_tick = now;
            tick();
        }
    }
    report_counts(true);
    if (!threads.empty()) {
        detach_all();
        info("detached from PID " + std::to_string(target.pid));
    } else {
        info("PID " + std::to_string(target.pid) + " exited");
    }
    return 0;
}
