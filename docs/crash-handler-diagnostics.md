# Preserve original crash evidence

Observed on the reported Brawl Stars run: the old CrashMonitor falsely claimed Java
recovery, and Android crash_dump64 could not attach to the already-traced thread.
These explain incomplete reports, not necessarily the game failure.

Changes:
- CrashMonitor is a passive observer with bounded history, no fake recovery.
- SimpleCrashFix, StackTraceFilter and NativeCrashPrevention no longer install
  handlers that swallow exceptions or mutate stack traces.
- CrashHandler records the original throwable and delegates to the preceding handler.
- During the first 60 seconds of a tracked guest, read its own TracerPid every
  500 ms and log changes. This is read-only, not an attempt to stop tracing.
  A zero value is a sample, not proof no other thread was traced.
- Attribute visible crash_dump attach failures using the exact leader TID.

Test: launch a synthetic guest with an uncaught background-thread exception.
Confirm the original stack and AndroidRuntime report appear and no "recovered"
message is emitted. Verify host startup, normal guest launch and repeated launch.
Check logcat -s GuestCrash GuestCrashEvidence AndroidRuntime CrashMonitor.
Compare Brawl Stars and Free Fire against an unmodified run; earlier termination
after an uncaught exception is expected if the old handler swallowed it.
No build or device validation performed. Native signal capture, JNI warnings,
BroadcastReceiver and GMS identity errors still require separate investigation.
No changes to ptrace behavior, game integrity checks, or external tracer.
