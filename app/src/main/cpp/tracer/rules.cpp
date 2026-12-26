// Trace rules sent by the app, one encoded rule per line
#include "rules.h"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <vector>

static bool parse_action(const std::string& text, Action* action) {
    if (text == "log")
        *action = Action::Log;
    else if (text == "dump")
        *action = Action::Dump;
    else if (text == "snapshot")
        *action = Action::Snapshot;
    else if (text == "count")
        *action = Action::Count;
    else
        return false;
    return true;
}

static bool parse_number(const std::string& text, uint64_t* value) {
    if (text.empty()) return false;
    char* end = nullptr;
    *value = strtoull(text.c_str(), &end, 0);
    return *end == '\0';
}

static bool parse_signed(const std::string& text, int64_t* value) {
    if (text.empty()) return false;
    bool negative = text[0] == '-';
    uint64_t magnitude;
    if (!parse_number(negative ? text.substr(1) : text, &magnitude)) return false;
    *value = negative ? -static_cast<int64_t>(magnitude) : static_cast<int64_t>(magnitude);
    return true;
}

bool parse_rule(const std::string& line, Rule* rule) {
    std::istringstream input(line);
    std::vector<std::string> fields;
    for (std::string field; input >> field;) fields.push_back(field);
    if (fields.empty()) return false;
    Rule parsed;
    uint64_t number;
    auto read_common = [&](size_t index) {
        uint64_t access, length, cap;
        if (!parse_number(fields[index], &access) || (access != ACCESS_WRITE && access != ACCESS_READ_WRITE))
            return false;
        if (!parse_number(fields[index + 1], &length) || (length != 1 && length != 2 && length != 4 && length != 8))
            return false;
        if (!parse_action(fields[index + 2], &parsed.action)) return false;
        if (!parse_number(fields[index + 3], &cap) || cap == 0) return false;
        parsed.access = static_cast<int>(access);
        parsed.length = static_cast<int>(length);
        parsed.cap = cap;
        return true;
    };
    if (fields.size() < 2 || !parse_number(fields[1], &number)) return false;
    parsed.id = static_cast<int>(number);
    if (fields[0] == "B" && fields.size() == 6) {
        parsed.kind = RuleKind::Break;
        if (!parse_action(fields[4], &parsed.action) || !parse_number(fields[5], &parsed.cap) || parsed.cap == 0)
            return false;
    } else if (fields[0] == "W" && fields.size() == 10) {
        parsed.kind = RuleKind::Watch;
        uint64_t deref;
        if (!parse_number(fields[2], &deref) || deref > 1) return false;
        parsed.deref = deref == 1;
        if (!parse_signed(fields[5], &parsed.target_offset) || !read_common(6)) return false;
        fields.erase(fields.begin() + 2);
    } else if (fields[0] == "O" && fields.size() == 10) {
        parsed.kind = RuleKind::On;
        uint64_t reg;
        if (!parse_number(fields[4], &reg) || reg > REG_PC) return false;
        parsed.reg = static_cast<int>(reg);
        if (!parse_signed(fields[5], &parsed.target_offset) || !read_common(6)) return false;
    } else {
        return false;
    }
    parsed.module = fields[2] == "-" ? "" : fields[2];
    if (!parse_number(fields[3], &parsed.offset)) return false;
    *rule = parsed;
    return true;
}

std::string location_text(const Rule& rule) {
    char text[512];
    if (rule.module.empty())
        snprintf(text, sizeof(text), "0x%" PRIx64, rule.offset);
    else
        snprintf(text, sizeof(text), "%s+0x%" PRIx64, rule.module.c_str(), rule.offset);
    return text;
}

const char* action_name(Action action) {
    switch (action) {
        case Action::Log:
            return "log";
        case Action::Dump:
            return "dump";
        case Action::Snapshot:
            return "snapshot";
        case Action::Count:
            return "count";
    }
    return "log";
}
