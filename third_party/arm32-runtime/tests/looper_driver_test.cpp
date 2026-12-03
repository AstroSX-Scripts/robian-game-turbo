// Regression for ident-only native_app_glue command pipes on a real Android looper.
// Built against the patched pinned translator's looper_driver_backend.cpp.
#include <android/looper.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "looper_driver_backend.h"

#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition); return 1; \
} } while (0)

int callback(int fd, int, void* data) {
    std::uint64_t value = 0;
    if (read(fd, &value, sizeof value) != sizeof value) std::abort();
    ++*static_cast<int*>(data);
    return 1;
}

int main() {
    zb::AndroidLooperDriverBackend backend;
    const auto looper = backend.prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);
    CHECK(looper != 0);
    const int fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    CHECK(fd >= 0);
    void* source = reinterpret_cast<void*>(std::uintptr_t{0xfd58b734});
    CHECK(backend.add_fd(looper, fd, 1, ALOOPER_EVENT_INPUT, nullptr, source) == 1);
    const std::uint64_t one = 1;
    CHECK(write(fd, &one, sizeof one) == sizeof one);
    int ready_fd = -1, events = 0;
    void* data = nullptr;
    CHECK(backend.poll_once(100, &ready_fd, &events, &data) == 1);
    CHECK(ready_fd == fd && events == ALOOPER_EVENT_INPUT && data == source);
    std::uint64_t value = 0;
    CHECK(read(fd, &value, sizeof value) == sizeof value);

    // Replacing an ident with a callback, and then back, must preserve both modes.
    int calls = 0;
    CHECK(backend.add_fd(looper, fd, 9, ALOOPER_EVENT_INPUT, callback, &calls) == 1);
    CHECK(write(fd, &one, sizeof one) == sizeof one);
    CHECK(backend.poll_once(100, nullptr, nullptr, nullptr) == ALOOPER_POLL_CALLBACK);
    CHECK(calls == 1);
    CHECK(backend.add_fd(looper, fd, 7, ALOOPER_EVENT_INPUT, nullptr, source) == 1);
    CHECK(write(fd, &one, sizeof one) == sizeof one);
    CHECK(backend.poll_once(100, &ready_fd, &events, &data) == 7);
    CHECK(ready_fd == fd && data == source && calls == 1);
    CHECK(backend.remove_fd(looper, fd) == 1);
    CHECK(close(fd) == 0);
    std::puts("looper_driver_test PASS");
    return 0;
}
