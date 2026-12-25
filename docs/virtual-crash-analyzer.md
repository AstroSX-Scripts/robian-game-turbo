# Virtual crash analyzer (phase 1)

This branch adds PID-to-guest identity at BlackBox bind time, a bounded persistent
journal of lifecycle and BlackBox warnings/errors, original uncaught Java
exceptions, native Runtime.nativeLoad failure evidence, and per-PID native
capture / Android tombstone export. The host polls exit records while any guest
is active, identifies target vs other guest/service by recorded identity, and
logs abnormal exit summaries with GuestCrash. No root required.

## Testing

- Build the app and install a debug build. Start a fresh virtual game.
- Capture `adb logcat -b main -b system -b crash -v threadtime` externally and
  `adb logcat -s GuestCrash GuestCrashEvidence` for concise evidence.
- Export diagnostics after a crash and inspect processes/<pid>.identity,
  .events, .java, .native and .tombstone.pb when present.
- Test a synthetic guest Java exception (including nested causes), a missing
  System.loadLibrary, native abort/segfault, and a separate guest service crash.
  Confirm the latter does not replace the target game's crash dialog.
- Test startup crashes and two successive launches, and verify normal launch
  and rendering without new errors. Compare cold-start time and frame pacing.

## Limits

This is not a universal root-cause detector. Journal evidence is context, not
proof; missing files and recoverable errors are common. Native tombstones are
exported, not yet decoded; libc-wide hooks, full JNI/Binder tracing, a shared
memory recorder and Shizuku system log collection are not implemented here.
Existing native signal interception is retained; Android debuggerd/tombstone
behavior must be validated. An exit before identity registration or a reused
PID can lack reliable attribution, and old service processes predating a session
are not attributed. Android 11+ is required for historical exit records.
Logs are local and may include sensitive paths/error messages; review before
sharing. No device/build validation was performed by the remote editor.
