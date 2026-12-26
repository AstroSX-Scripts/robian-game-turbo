#include "config.h"
#include "../hooks.h"
#include "../log.h"
#include <atomic>
#include <cstring>
#include <sys/system_properties.h>

namespace game_module::overrides {
namespace {
using Callback = void (*)(void*, const char*, const char*, uint32_t);
using ReadCallback = void (*)(const prop_info*, Callback, void*);
Original<decltype(&__system_property_get)> originalGet;
Original<int (*)(const prop_info*, char*, char*)> originalRead;
Original<ReadCallback> originalReadCallback;
std::atomic<uint64_t> logged{0};
const Rule* property(const char* name) {
    auto* rule = find(Kind::Property, name);
    if (rule) {
        auto index = size_t(rule - config().data());
        uint64_t bit = uint64_t(1) << index;
        if (!(logged.fetch_or(bit) & bit)) MODULE_INFO("[PropSpoof] read key=%s", name);
    }
    return rule;
}
int get(const char* name, char* value) {
    if (value)
        if (auto* rule = property(name)) {
            std::memcpy(value, rule->value.c_str(), rule->value.size() + 1);
            return int(rule->value.size());
        }
    auto original = originalGet.get();
    return original ? original(name, value) : 0;
}
struct Context {
    Callback callback;
    void* cookie;
};
void callback(void* cookie, const char* name, const char* value, uint32_t serial) {
    auto* context = static_cast<Context*>(cookie);
    auto* rule = property(name);
    context->callback(context->cookie, name, rule ? rule->value.c_str() : value, serial);
}
void readCallback(const prop_info* info, Callback target, void* cookie) {
    auto original = originalReadCallback.get();
    if (!original) return;
    if (!target) {
        original(info, target, cookie);
        return;
    }
    Context context{target, cookie};
    original(info, callback, &context);
}
struct Lookup {
    char* value;
    int length;
};
void lookup(void* cookie, const char* name, const char*, uint32_t) {
    if (auto* rule = property(name)) {
        auto* result = static_cast<Lookup*>(cookie);
        std::memcpy(result->value, rule->value.c_str(), rule->value.size() + 1);
        result->length = int(rule->value.size());
    }
}
int read(const prop_info* info, char* name, char* value) {
    auto original = originalRead.get();
    if (!original) return 0;
    int result = original(info, name, value);
    if (info && value)
        if (auto readReal = originalReadCallback.get()) {
            Lookup selected{value, result};
            readReal(info, lookup, &selected);
            return selected.length;
        }
    return result;
}
}  // namespace
void registerPropertyHooks() {
    auto size = count(Kind::Property);
    if (!size) return;
    MODULE_INFO("[PropSpoof] configured properties=%zu", size);
    addHook(hook("libc.so", "__system_property_get", get, originalGet));
    addHook(hook("libc.so", "__system_property_read", read, originalRead));
    addHook(hook("libc.so", "__system_property_read_callback", readCallback, originalReadCallback));
}
}  // namespace game_module::overrides
