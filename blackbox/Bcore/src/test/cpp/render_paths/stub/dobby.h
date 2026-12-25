#pragma once
// Nothing is hooked on the host: the test calls the engine's functions itself.
#if ENGINE_TARGET_MAGISK
typedef void* dobby_dummy_func_t;
inline int DobbyHook(void*, dobby_dummy_func_t, dobby_dummy_func_t*) { return -1; }
#else
inline int DobbyHook(void*, void*, void**) { return -1; }
#endif
