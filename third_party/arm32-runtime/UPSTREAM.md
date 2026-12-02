ARM32 translation runtime from https://github.com/Chucny/translator at ba5b8fa6a1d3e3e66dd246ae70bd26b65b7d9020.

Native bridge and guest runtime inputs are pinned upstream binaries. Their corresponding source is available at that revision. The Java JNI surface retains its upstream package because the native library exports those JNI names.

The runtime is embedded in the main APK. ARM32 native libraries are translated inside the existing 64-bit virtual guest process. No companion app or firmware changes are used.

SHA-256 libzbridge.so: 3bc4ca5e709cc17476fde1f879f8c570bc2ae5117a9024a95abc89ef900dbb5b
The guest `libandroid.so` was rebuilt from the pinned generated source at
`translator/guest/stubs/gen/libandroid.S` with a local `ANativeActivity_finish`
shim. The source is in `libandroid.S`. The shim lets the guest linker resolve
the symbol; the host Java activity still owns the exit lifecycle.

SHA-256 arm32-runtime.zip: e3a18ff113869c418764f64ca0148af1ba6d9dffd3599cec0268220b7bded8a4


Local NativeActivity proxy fix (`zbproxy.c`, derived from the pinned
`translator/core/android/zbproxy.c`): always resolve ZBridge through the
Activity's class loader, including when JNI_OnLoad has already run. The previous
branch left the Activity object null and attempted boot-loader FindClass from
the framework's native callback. This reproduced the reported Minecraft
`NoClassDefFoundError`. The local source and fake-JNI tests are included under
the existing upstream license in this directory.

Rebuild with `python3 third_party/arm32-runtime/build_proxy.py --ndk <NDK path>`
(NDK 29.0.14206865 used here). It updates only `host/libzbproxy.so` in the runtime
archive. Bump Arm32Bridge.VERSION when changing the runtime so existing package
proxies are refreshed before guest code runs. Runtime and proxy files are
replaced atomically, preserving inodes mapped by other live guest processes.

The fake-JNI test is `tests/zbproxy_fake_jni.c`. Compile it with NDK
`aarch64-linux-android29-clang -O2 -Wall -Wextra -Werror -ldl`, push it and the
proxy to a device, then run `<test> <absolute proxy path>`. It forces boot lookup
to fail after JNI_OnLoad and verifies Activity loader delegation, alongside the
existing pre-OnLoad, JNI error and reference-cleanup cases.

Validation: fake-JNI tests and the proxy ELF dependency/export audit pass.
The installed `com.mojang.minecraftpf` integration now reaches guest
`native-activity: ... running` without the prior Java crash. The integration
check requires native activity startup explicitly and checks recent virtual
process exits; the previous `proxy-loaded`-only assertion passed even when the
guest subsequently crashed. The basic translated 32-bit JNI pointer-width
probe also passes. This verifies this startup path, not universal game/API
compatibility or sustained gameplay performance.

SHA-256 patched libzbproxy.so: 4d29f01a91e4b0938269cba94a52ec4e0f42d98929f59405d5082cd38fbf828f
