# Dobby

Vendored for the Magisk module build (no network access required to compile).

https://github.com/jmpews/Dobby at
`85ed4c2df9dddc4a46fac64a1b42f9e644d584b2`, Apache-2.0 (`LICENSE`).
Local NDK r29 compatibility fix: include `android/log.h` at file scope in
`external/logging/logging.c`; current NDK headers define inline functions.
Local hook safety fix: function-inline routing reports preparation failures;
with `DOBBY_REQUIRE_SHORT_ARM64_PATCH`, it rejects entry patches wider than
four bytes before relocating or writing target code. The app module enables
the near-branch plugin explicitly; CMake's `NearBranch` does not activate it.
Left out here, as nothing builds them: `tests`, `examples`, `docs`, `scripts`,
`.vscode` and `.github`.
