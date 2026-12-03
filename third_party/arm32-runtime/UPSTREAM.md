# ARM32 translation runtime

The runtime is based on [Chucny/translator](https://github.com/Chucny/translator) at revision `ba5b8fa6a1d3e3e66dd246ae70bd26b65b7d9020`. Local source changes are carried as `looper-ident.patch`, `assets.patch`, and `input-stall.patch`; `build_engine.py` applies them and builds the bridge and host tests.

The native bridge and guest runtime inputs are pinned upstream binaries. The Java JNI surface retains its upstream package because the native library exports those JNI names. The runtime is embedded in the main APK and ARM32 libraries are translated inside the existing 64-bit virtual guest process.

SHA-256 `libzbridge.so`: `53046a556afb5106fda6eea8345be6eefeea1a3f0bacdfc589a5c7c67b2e0ffc`

The guest `libandroid.so` was rebuilt from pinned generated source `translator/guest/stubs/gen/libandroid.S` with a local `ANativeActivity_finish` shim. The shim lets the guest linker resolve the symbol; the host Java activity still owns the exit lifecycle.

SHA-256 `arm32-runtime.zip`: `e3a18ff113869c418764f64ca0148af1ba6d9dffd3599cec0268220b7bded8a4`

## Local compatibility fixes

- `looper-ident.patch` preserves positive-ident, null-callback NDK looper registrations when a guest looper is promoted to the real Android looper. The old adapter passed these registrations through a null callback, causing the guest to branch to address zero.
- `assets.patch` implements missing NDK asset directory and 64-bit APIs, fixes the configuration manager resolver initialization order, and synchronizes cached `AAsset_getBuffer` copies with asset close.
- `input-stall.patch` bounds invalid-input logging and reaps acquired guest input events left unfinished past 2.5 seconds, even while the guest continues polling. It also gives the input queue keeper an owned thread with deterministic shutdown.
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

On OnePlus 12, `host_looper_test`, `asset_chain_test`, and `input_queue_test` pass. The input test keeps polling while an acquired event is unfinished, then verifies the keeper completes it and invalidates its guest handle. The latest Android integration test reported `guest-exit: (none)`, NativeActivity running, and 93 EGL swaps during a 15-second observation; the strengthened check also rejects ANR exits and requires continued EGL swaps.

A separate user run still reached an Android input-dispatch ANR after a touch before the input-keeper fix. The new host regression test covers the missing event lifecycle deterministically, but the Android game-input path still needs another on-device play test. These checks do not establish universal game/API compatibility or sustained gameplay performance.
