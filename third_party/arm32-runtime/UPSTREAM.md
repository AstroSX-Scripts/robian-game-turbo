ARM32 translation runtime from https://github.com/Chucny/translator at ba5b8fa6a1d3e3e66dd246ae70bd26b65b7d9020.

Native bridge and guest runtime inputs are pinned upstream binaries. Their corresponding source is available at that revision. The Java JNI surface retains its upstream package because the native library exports those JNI names.

The runtime is embedded in the main APK. ARM32 native libraries are translated inside the existing 64-bit virtual guest process. No companion app or firmware changes are used.

SHA-256 libzbridge.so: 3bc4ca5e709cc17476fde1f879f8c570bc2ae5117a9024a95abc89ef900dbb5b
The guest `libandroid.so` was rebuilt from the pinned generated source at
`translator/guest/stubs/gen/libandroid.S` with a local `ANativeActivity_finish`
shim. The source is in `libandroid.S`. The shim lets the guest linker resolve
the symbol; the host Java activity still owns the exit lifecycle.

SHA-256 arm32-runtime.zip: 326389445d60ccde579ba86bb08b730c405bcc5f7e89cceb331670daa82a1f6d
