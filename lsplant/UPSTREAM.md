# LSPlant

Vendored for the Magisk module build (no network access required to compile).

https://github.com/LSPosed/LSPlant v6.4 at
`7217ac6f41e2bda549e4acb54e632abb03e5ccaf`, LGPL-3.0 (`LICENSE`).
Built statically for the SurfaceView Java method hook.
- Its DexBuilder submodule: https://github.com/LSPosed/DexBuilder at
  `9d57844a301077abf4c29e061b2458c56a363c8f` (Apache-2.0).
- DexBuilder's parallel-hashmap submodule: https://github.com/greg7mdp/parallel-hashmap
  at `65775fa09fecaa65d0b0022ab6bf091c0e509445` (Apache-2.0).
- Changed here for newer ART, as later upstream versions do: `JitCodeCache::DoCollection` is hooked where
  `GarbageCollectCache` is gone, and `Instrumentation::ReinitializeMethodsCode` in debuggable apps.
- Left out here, as nothing builds them: `docs`, `test` and `.github`, and parallel-hashmap's `html`, `css`, `doc`,
  `benchmark`, `examples` and `tests`.
