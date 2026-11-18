#pragma once
#include <atomic>
#include <cstddef>

namespace rtx {
template<class Fn> class Original {
public:
    Fn get() const { return value_.load(std::memory_order_acquire); }
    void set(Fn value) { value_.store(value, std::memory_order_release); }
    Original &operator=(Fn value) { set(value); return *this; }
private:
    std::atomic<Fn> value_{nullptr};
};
struct HookSpec {
    const char *library;
    const char *symbol;
    void *replacement;
    void *slot;
    void (*save)(void *, void *);
    void *(*load)(void *);
};
template<class Fn> HookSpec hook(const char *library, const char *symbol,
                               Fn replacement, Original<Fn> &original) {
    return {library, symbol, reinterpret_cast<void *>(replacement), &original,
        [](void *slot, void *value) { static_cast<Original<Fn> *>(slot)->set(reinterpret_cast<Fn>(value)); },
        [](void *slot) { return reinterpret_cast<void *>(static_cast<Original<Fn> *>(slot)->get()); }};
}
void addHook(HookSpec spec);
void initializeDobby();
size_t installHooks();
void *findSymbol(const char *library, const char *symbol);
void *findOriginalSymbol(const char *library, const char *symbol);
// Preserve nullptr/unsupported queries and never store a replacement as its own original.
void *routeProc(const char *symbol, void *real);
}
