# Virtual compatibility fixes

Independent fixes inspired by documented upstream failures, not imported commercial code.
References: https://github.com/asLody/VirtualApp and https://github.com/FBlackBox/BlackBox/issues/182.

- Bound ART calibration to verified candidate strides; require two method probes to agree, release JNI references and strings, skip unsafe registrations and preserve pending exceptions. ART layouts remain device-dependent; calibration failure disables JNI hooks rather than guessing.
- Correct native path replacement's uninitialized-memory read and length calculation, JNI filesystem argument/return types, and O_TMPFILE mode handling.
- Locate JobInfo and job IDs by signature, not positional assumptions (Android namespace overloads); do not fabricate jobs or retry scheduling with unvirtualized components. Full namespace-aware job storage/cancellation is not implemented.
- Preserve reflection target exceptions; deduplicate providers in a bind and record failures.
- Use direct syscalls for crash map reads; avoid unsafe frame-pointer walking in a signal handler. No new signal interception or security-check bypass.

## Verification required

Build both Java and native code, then test Android 14–16 cold launches and repeated relaunches,
JobScheduler schedule/enqueue with null and non-null namespace, multi-process providers,
file replacement with longer/shorter paths, JNI missing-method probes, and native crashes.
Compare baseline with graphics overrides disabled. Check that ART calibration succeeds
and the app remains functional. No hardware/build verification by remote editor.
Unimplemented: process-wide safe inline-hook installation/quiescence, updating Dobby,
split APK parser fixes, complete job namespaces and provider lifecycle handling,
tombstone decode, full Binder/JNI tracing. Closed-source commercial changes cannot be copied.
No claim that these fix Brawl Stars or Free Fire until reproduced.
