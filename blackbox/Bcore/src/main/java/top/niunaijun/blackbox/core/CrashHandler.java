package top.niunaijun.blackbox.core;

import android.util.Log;
import top.niunaijun.blackbox.BlackBoxCore;
import java.util.concurrent.atomic.AtomicBoolean;

/** Record uncaught Java failures without swallowing or changing their original stack. */
public final class CrashHandler implements Thread.UncaughtExceptionHandler {
    private final Thread.UncaughtExceptionHandler previous;
    private final AtomicBoolean reporting = new AtomicBoolean();

    public static synchronized void create() {
        if (!(Thread.getDefaultUncaughtExceptionHandler() instanceof CrashHandler)) {
            new CrashHandler();
        }
    }

    public CrashHandler() {
        previous = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler(this);
    }

    @Override
    public void uncaughtException(Thread thread, Throwable error) {
        if (reporting.compareAndSet(false, true)) {
            try {
                GuestDiagnostics.fatal(thread, error);
            } catch (Throwable ignored) {
            }
            try {
                Thread.UncaughtExceptionHandler callback = BlackBoxCore.get().getExceptionHandler();
                if (callback != null && callback != this && callback != previous) {
                    callback.uncaughtException(thread, error);
                }
            } catch (Throwable ignored) {
            }
        }
        try {
            if (previous != null && previous != this) {
                previous.uncaughtException(thread, error);
                return;
            }
        } catch (Throwable failure) {
            Log.e("GuestCrash", "Previous uncaught exception handler failed", failure);
        }
        // Only a last resort when the platform handler is missing or itself failed.
        android.os.Process.killProcess(android.os.Process.myPid());
    }
}
