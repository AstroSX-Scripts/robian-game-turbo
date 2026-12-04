package top.niunaijun.blackbox.utils;

/** Retained for source compatibility; never strip frames from an exception. */
public final class StackTraceFilter {
    private StackTraceFilter() {}
    public static void install() {
        // No handler replacement or Throwable mutation.
    }
}
