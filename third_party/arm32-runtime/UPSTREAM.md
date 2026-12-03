# ARM32 translation runtime

The runtime is based on [Chucny/translator](https://github.com/Chucny/translator) at revision `ba5b8fa6a1d3e3e66dd246ae70bd26b65b7d9020`. Local source changes are carried as `looper-ident.patch`, `assets.patch`, `input-stall.patch`, and `gles1.patch`; `build_engine.py` applies them and builds the bridge and host tests.

The native bridge and guest runtime inputs are pinned upstream binaries. The Java JNI surface retains its upstream package because the native library exports those JNI names. The runtime is embedded in the main APK and ARM32 libraries are translated inside the existing 64-bit virtual guest process.

SHA-256 `libzbridge.so`: `95f79cb614715bea0abd7f38bf2473d4c130a7b695f18093934f258adc2364c3`

The guest `libandroid.so` was rebuilt from pinned generated source `translator/guest/stubs/gen/libandroid.S` with a local `ANativeActivity_finish` shim. The shim lets the guest linker resolve the symbol; the host Java activity still owns the exit lifecycle.

SHA-256 `arm32-runtime.zip`: `e3a18ff113869c418764f64ca0148af1ba6d9dffd3599cec0268220b7bded8a4`

## Local compatibility fixes

- `looper-ident.patch` preserves positive-ident, null-callback NDK looper registrations when a guest looper is promoted to the real Android looper. The old adapter passed these registrations through a null callback, causing the guest to branch to address zero.
- `assets.patch` implements missing NDK asset directory and 64-bit APIs, fixes the configuration manager resolver initialization order, and synchronizes cached `AAsset_getBuffer` copies with asset close.
- `input-stall.patch` keeps looper readiness probes non-destructive so the guest receives the original event through `AInputQueue_getEvent`, reads the fifth `AInputQueue_attachLooper` argument (`data`) from the AAPCS32 stack slot, bounds invalid-input logging, and converts vendor get-event success with a null event to the documented negative result. It tracks queued and guest-owned events so an abandoned dispatch can be recovered before Android's input ANR timeout; diagnostics record attach metadata, readiness, event delivery, and recovery counts.
- `gles1.patch` routes the legacy fixed-function calls used by GLES 1.1 games to the device GLESv1_CM implementation while keeping stable GLES2/3 host-call indices unchanged.
- The local NativeActivity proxy fix in `zbproxy.c` resolves ZBridge through the Activity class loader even after `JNI_OnLoad`, avoiding boot-class-loader lookup from the framework callback.

Rebuild the native bridge with:

```sh
python3 third_party/arm32-runtime/build_engine.py \
  --source <translator checkout> \
  --ndk <NDK path> \
  --boost-include <Boost-only include directory> \
  --stage
```

NDK 29.0.14206865 was used for this build. The script builds `zbridge`, `host_looper_test`, `asset_chain_test`, and `input_queue_test`, then stages the bridge. Bump `Arm32Bridge.VERSION` when changing the runtime so existing package proxies refresh before guest code runs. Runtime and proxy files are replaced atomically, preserving inodes mapped by other live guest processes.

## Validation and limits

On the connected OnePlus 12, `host_looper_test`, `asset_chain_test`, and `input_queue_test` pass. The input test verifies that looper readiness leaves the Android event queued for the guest, `hasEvents/getEvent` transfer it normally, the fifth `attachLooper` argument comes from the guest stack rather than `r4`, and a new touch gets its full processing grace period after long idle. The Android guest launch test also passed with `guest-exit: (none)` and 760 EGL swaps over its 15-second observation. That test does not inject a physical touch, so interactive input still needs a user run after this change.

The reported ExplorationLite failure was an Android input-dispatch ANR during a touch. The session contained four event-accessor calls rejected for handle 0; it does not prove a frame-generation failure. The Android queue regression now covers the readiness/dequeue handoff that can leave such a touch stranded, but this build has not yet been verified through a sustained interactive game session.
