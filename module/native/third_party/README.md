Vendored build dependencies (no network access required to compile):

- `dobby/`: https://github.com/jmpews/Dobby at
  `85ed4c2df9dddc4a46fac64a1b42f9e644d584b2`, Apache-2.0 (`dobby/LICENSE`).
  Local NDK r29 compatibility fix: include `android/log.h` at file scope in
  `external/logging/logging.c`; current NDK headers define inline functions.
  Local hook safety fix: function-inline routing reports preparation failures;
  with `DOBBY_REQUIRE_SHORT_ARM64_PATCH`, it rejects entry patches wider than
  four bytes before relocating or writing target code. The app module enables
  the near-branch plugin explicitly; CMake's `NearBranch` does not activate it.
- `../zygisk.hpp`: public Zygisk API v4 from
  https://github.com/topjohnwu/zygisk-module-sample at
  `7bb941ac8edfcffd1d23761e401c45ca95409dc1` (`module/jni/zygisk.hpp`).
  Its license notice is preserved in the header. API v4 is used for compatibility
  with existing Magisk and Zygisk Next installations.
- `lsplant/`: https://github.com/LSPosed/LSPlant v6.4 at
  `7217ac6f41e2bda549e4acb54e632abb03e5ccaf`, LGPL-3.0 (`lsplant/LICENSE`).
  Built statically for the SurfaceView Java method hook.
  - Its DexBuilder submodule: https://github.com/LSPosed/DexBuilder at
    `9d57844a301077abf4c29e061b2458c56a363c8f` (Apache-2.0).
  - DexBuilder's parallel-hashmap submodule: https://github.com/greg7mdp/parallel-hashmap
    at `65775fa09fecaa65d0b0022ab6bf091c0e509445` (Apache-2.0).
