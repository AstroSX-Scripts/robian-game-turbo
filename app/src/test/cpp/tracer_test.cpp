// Host tests for Tracer maps resolution and rule decoding
#include "maps.h"
#include "rules.h"

#include <cstdio>
#include <cstdlib>

static int failures = 0;

#define CHECK(condition)                                                                  \
    do {                                                                                  \
        if (!(condition)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

static const char* MAPS =
    "5f0000000-5f0010000 r--p 00000000 00:00 0 [anon:img]\n"
    "5f0010000-5f1000000 r-xp 00000000 00:00 0 [anon:img]\n"
    "7a00000000-7a00040000 r--p 00000000 fd:05 123 /apex/com.android.runtime/lib64/bionic/libc.so\n"
    "7a00040000-7a00100000 r-xp 0003f000 fd:05 123 /apex/com.android.runtime/lib64/bionic/libc.so\n"
    "7a00200000-7a00300000 rw-p 00000000 00:01 77 /memfd:jit-cache (deleted)\n"
    "7a00400000-7a00500000 rw-p 00000000 00:00 0 \n"
    "7a00600000-7a00700000 r-xp 00010000 fd:05 9 /data/app/game/lib/arm64/libgame.so\n"
    "7a00500000-7a00600000 r--p 00000000 fd:05 9 /data/app/game/lib/arm64/libgame.so\n"
    "7ffff00000-7ffff21000 rw-p 00000000 00:00 0 [stack]\n";

static void test_parse_maps() {
    auto maps = parse_maps(MAPS);
    CHECK(maps.size() == 9);
    CHECK(maps[0].start == 0x5f0000000ull && maps[0].end == 0x5f0010000ull);
    CHECK(maps[0].readable);
    CHECK(maps[0].path == "[anon:img]");
    CHECK(maps[3].offset == 0x3f000);
    CHECK(maps[5].path.empty());
}

static void test_mapping_name() {
    CHECK(mapping_name("/apex/com.android.runtime/lib64/bionic/libc.so") == "libc.so");
    CHECK(mapping_name("[anon:img]") == "img");
    CHECK(mapping_name("/memfd:jit-cache (deleted)") == "jit-cache");
    CHECK(mapping_name("[stack]") == "[stack]");
}

static void test_resolve() {
    auto maps = parse_maps(MAPS);
    uint64_t address = 0;
    CHECK(resolve_location(maps, "libc.so", 0x4fe20, &address) && address == 0x7a0004fe20ull);
    CHECK(resolve_location(maps, "img", 0xda92ac, &address) && address == 0x5f0da92acull);
    CHECK(resolve_location(maps, "jit-cache", 0x10, &address) && address == 0x7a00200010ull);
    CHECK(resolve_location(maps, "libgame.so", 0x10123, &address) && address == 0x7a00510123ull);
    CHECK(resolve_location(maps, "/apex/com.android.runtime/lib64/bionic/libc.so", 4, &address) &&
          address == 0x7a00000004ull);
    CHECK(resolve_location(maps, "", 0x1234, &address) && address == 0x1234);
    CHECK(!resolve_location(maps, "libmissing.so", 0, &address));
    CHECK(!resolve_location(maps, "libc", 0, &address));
}

static void test_resolve_after_load() {
    auto before = parse_maps("7a00000000-7a00040000 r--p 00000000 fd:05 123 /system/lib64/libc.so\n");
    uint64_t address = 0;
    CHECK(!resolve_location(before, "img", 0xda92ac, &address));
    auto after = parse_maps(std::string(MAPS));
    CHECK(resolve_location(after, "img", 0xda92ac, &address));
}

static void test_describe() {
    auto maps = parse_maps(MAPS);
    CHECK(describe_address(maps, 0x7a0004fe20ull) == "libc.so+0x4fe20");
    CHECK(describe_address(maps, 0x5f0da92acull) == "img+0xda92ac");
    CHECK(describe_address(maps, 0x7a00400010ull) == "0x7a00400010");
    CHECK(describe_address(maps, 0x10ull) == "0x10");
}

static void test_parse_rules() {
    Rule rule;
    CHECK(parse_rule("B 1 img 0xda92ac log 100", &rule));
    CHECK(rule.kind == RuleKind::Break && rule.id == 1 && rule.module == "img" && rule.offset == 0xda92ac);
    CHECK(rule.action == Action::Log && rule.cap == 100);
    CHECK(parse_rule("B 2 - 0x7a0004fe20 count 5", &rule));
    CHECK(rule.module.empty() && rule.offset == 0x7a0004fe20ull && rule.action == Action::Count && rule.cap == 5);
    CHECK(parse_rule("W 3 1 libgame.so 0x1000 0x18 3 4 dump 7", &rule));
    CHECK(rule.kind == RuleKind::Watch && rule.deref && rule.target_offset == 0x18);
    CHECK(rule.access == ACCESS_READ_WRITE && rule.length == 4 && rule.action == Action::Dump && rule.cap == 7);
    CHECK(parse_rule("O 4 img 0xda92ac 0 0x400 2 8 snapshot 100", &rule));
    CHECK(rule.kind == RuleKind::On && rule.reg == 0 && rule.target_offset == 0x400);
    CHECK(rule.access == ACCESS_WRITE && rule.length == 8 && rule.action == Action::Snapshot);
    CHECK(parse_rule("O 5 img 0x10 31 -16 2 8 log 1", &rule) && rule.reg == REG_SP && rule.target_offset == -16);
    CHECK(location_text(rule) == "img+0x10");
    CHECK(!parse_rule("B 1 img 0x10 jump 1", &rule));
    CHECK(!parse_rule("B 1 img 0x10 log 0", &rule));
    CHECK(!parse_rule("W 1 0 img 0x10 0 2 3 log 1", &rule));
    CHECK(!parse_rule("W 1 0 img 0x10 0 1 8 log 1", &rule));
    CHECK(!parse_rule("O 1 img 0x10 33 0 2 8 log 1", &rule));
    CHECK(!parse_rule("X 1", &rule));
    CHECK(!parse_rule("", &rule));
}

int main() {
    test_parse_maps();
    test_mapping_name();
    test_resolve();
    test_resolve_after_load();
    test_describe();
    test_parse_rules();
    if (failures) {
        fprintf(stderr, "%d checks failed\n", failures);
        return EXIT_FAILURE;
    }
    printf("tracer_test: all checks passed\n");
    return EXIT_SUCCESS;
}
