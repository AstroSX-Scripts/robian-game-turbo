#include "../src/hooks.cpp"
#include <cassert>
#include <cstdio>
#include <thread>
extern "C" int DobbyHook(void *, dobby_dummy_func_t, dobby_dummy_func_t *) { assert(false); return -1; }
extern "C" void dobby_enable_near_branch_trampoline() { assert(false); }
using Fn = void (*)(int);
void realFunction(int) {}
void replacement(int) {}
void anotherFunction(int) {}
int main() {
    rtx::Original<Fn> original;
    auto spec = rtx::hook("test", "vkCreateSampler", replacement, original);
    rtx::addHook(spec);
    rtx::addHook(spec);
    assert(rtx::hook_detail::specs.size() == 1);
    assert(!rtx::routeProc("vkCreateSampler", nullptr));
    auto real = reinterpret_cast<void *>(realFunction);
    auto hook = reinterpret_cast<void *>(replacement);
    auto lookup = [&] {
        for (unsigned i = 0; i < 1000; ++i)
            assert(rtx::routeProc("vkCreateSampler", real) == hook);
    };
    std::thread a(lookup), b(lookup);
    a.join(); b.join();
    assert(original.get() == realFunction);
    assert(rtx::routeProc("vkCreateSampler", reinterpret_cast<void *>(anotherFunction)) == hook);
    assert(original.get() == realFunction);
    assert(rtx::routeProc("vkCreateSampler", hook) == hook && original.get() == realFunction);
    assert(rtx::routeProc("unknown", real) == real);
    rtx::hook_detail::blocked.insert(real);
    assert(rtx::routeProc("vkCreateSampler", real) == real);
    puts("PASS: shared proc routers, duplicate guards, concurrent lookup, trampoline ownership and blocked alias fallback");
}
