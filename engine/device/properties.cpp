// The prop> overrides, read through libc as Android and native code read them.
#include "device.h"
#include "overrides.h"
#include "../hook.h"
#include <android/log.h>
#include <dlfcn.h>
#include <atomic>
#include <cstring>
#include <mutex>
#include <sys/system_properties.h>

namespace robian::device {
namespace {
using Callback = void (*)(void*, const char*, const char*, uint32_t);
using ReadCallback = void (*)(const prop_info*, Callback, void*);
std::atomic<decltype(&__system_property_get)> originalGet{nullptr};
std::atomic<int (*)(const prop_info*, char*, char*)> originalRead{nullptr};
std::atomic<ReadCallback> originalReadCallback{nullptr};
std::atomic<uint64_t> logged{0};
const Rule* property(const char* name) {
    auto* rule = find(Kind::Property, name);
    if (rule) {
        auto index = size_t(rule - config().data());
        uint64_t bit = uint64_t(1) << index;
        if (!(logged.fetch_or(bit) & bit))
            __android_log_print(ANDROID_LOG_INFO, "VirtualDevice", "Property %s read", name);
    }
    return rule;
}
int get(const char* name, char* value) {
    if (value)
        if (auto* rule = property(name)) {
            std::memcpy(value, rule->value.c_str(), rule->value.size() + 1);
            return int(rule->value.size());
        }
    auto original = originalGet.load();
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
    auto original = originalReadCallback.load();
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
    auto original = originalRead.load();
    if (!original) return 0;
    int result = original(info, name, value);
    if (info && value)
        if (auto readReal = originalReadCallback.load()) {
            Lookup selected{value, result};
            readReal(info, lookup, &selected);
            return selected.length;
        }
    return result;
}
template <class Fn>
void hookLibc(void* libc, const char* symbol, Fn replacement, std::atomic<Fn>& original) {
    void* target = libc ? dlsym(libc, symbol) : nullptr;
    void* backup = nullptr;
    if (!target || engine::hookFunction(target, reinterpret_cast<void*>(replacement), &backup, "device") != 0) {
        __android_log_print(ANDROID_LOG_WARN, "VirtualDevice", "Cannot hook %s; that read keeps the real value",
                            symbol);
        return;
    }
    original.store(reinterpret_cast<Fn>(backup));
}
}  // namespace

void hookProperties() {
    static std::once_flag once;
    std::call_once(once, [] {
        const size_t size = count(Kind::Property);
        if (!size) return;
        __android_log_print(ANDROID_LOG_INFO, "VirtualDevice", "Property overrides: %zu", size);
        void* libc = dlopen("libc.so", RTLD_NOW | RTLD_LOCAL);
        hookLibc(libc, "__system_property_get", get, originalGet);
        hookLibc(libc, "__system_property_read", read, originalRead);
        hookLibc(libc, "__system_property_read_callback", readCallback, originalReadCallback);
    });
}
}  // namespace robian::device
