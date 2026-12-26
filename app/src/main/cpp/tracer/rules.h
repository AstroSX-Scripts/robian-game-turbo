// Trace rules sent by the app, one encoded rule per line
#pragma once

#include <cstdint>
#include <string>

enum class RuleKind { Break, Watch, On };
enum class Action { Log, Dump, Snapshot, Count };

constexpr int REG_SP = 31;
constexpr int REG_PC = 32;
constexpr int ACCESS_WRITE = 2;
constexpr int ACCESS_READ_WRITE = 3;

struct Rule {
    int id = 0;
    RuleKind kind = RuleKind::Break;
    std::string module;
    uint64_t offset = 0;
    bool deref = false;
    int64_t target_offset = 0;
    int reg = -1;
    int access = ACCESS_WRITE;
    int length = 8;
    Action action = Action::Log;
    uint64_t cap = 100;
    bool resolved = false;
    uint64_t address = 0;
    uint64_t watch_address = 0;
    uint64_t arms = 0;
    uint64_t hits = 0;
    uint64_t reported_hits = 0;
};

bool parse_rule(const std::string& line, Rule* rule);
std::string location_text(const Rule& rule);
const char* action_name(Action action);
