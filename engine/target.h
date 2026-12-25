#pragma once
// Build target selection. Exactly one of ENGINE_TARGET_VIRTUAL (the BlackBox
// virtual environment inside the app) or ENGINE_TARGET_MAGISK (the Zygisk module)
// is defined by the build; see module/build.py and Bcore's Android.mk.
//
// Shared code must not test the target names directly. It tests a capability
// below, so each difference between the two environments is named once here.
#if defined(ENGINE_TARGET_VIRTUAL) == defined(ENGINE_TARGET_MAGISK)
#error "Define exactly one of ENGINE_TARGET_VIRTUAL or ENGINE_TARGET_MAGISK"
#endif

#ifdef ENGINE_TARGET_VIRTUAL
#define ENGINE_TARGET_NAME "virtual"
// The guest process can open the app's profile file and re-read it while the
// game runs, so settings changed in the app apply immediately.
#define ENGINE_HAS_LIVE_CONFIG_FILE 1
// Frame counters are published by writing a file beside the profile.
#define ENGINE_HAS_FPS_FILE 1
// Bcore links a prebuilt Dobby whose DobbyHook takes plain void pointers.
#define ENGINE_DOBBY_TYPED_HOOK 0
// "Disable all hooks" is in its DobbyHook (Utils/HookGate.h).
#define ENGINE_HAS_HOOK_GATE 1
// EGL/GLES linked directly (the guest app process loads them anyway).
#define ENGINE_RUNTIME_GL 0
#endif

#ifdef ENGINE_TARGET_MAGISK
#define ENGINE_TARGET_NAME "magisk"
// The game runs as its own app and cannot read the profile directly. The Zygisk
// companion (root) reads it and hands the text to the process at start-up.
#define ENGINE_HAS_LIVE_CONFIG_FILE 0
#define ENGINE_HAS_FPS_FILE 0
// The module builds Dobby from source; its DobbyHook takes dobby_dummy_func_t.
#define ENGINE_DOBBY_TYPED_HOOK 1
#define ENGINE_HAS_HOOK_GATE 0
// EGL/GLES/libandroid resolved at engine start (gl_runtime.h): the Zygisk companion loads
// this library too and must not need libEGL, libGLESv3 or libandroid.
#define ENGINE_RUNTIME_GL 1
#endif
