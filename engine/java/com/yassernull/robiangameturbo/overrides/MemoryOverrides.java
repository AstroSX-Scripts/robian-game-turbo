// The profile's RAM (ram>total and ram>free, in GiB) in Android's memory information.
package com.yassernull.robiangameturbo.overrides;

import android.app.ActivityManager;
import android.os.Build;

import java.lang.reflect.Method;
import java.util.Map;

public final class MemoryOverrides {
    public static void apply(ActivityManager.MemoryInfo info, Map<String, String> ram) {
        if (info == null || ram.isEmpty()) return;
        long total = bytes(ram.get("total")), free = bytes(ram.get("free"));
        if (total > 0) {
            info.totalMem = total;
            if (Build.VERSION.SDK_INT >= 34) info.advertisedMem = total;
        }
        // Without ram>free the free RAM stays the real one.
        long available = Math.min(free > 0 ? free : info.availMem, info.totalMem);
        if (available != info.availMem) {
            info.availMem = available;
            info.lowMemory = available < info.threshold;
        }
    }

    private static long bytes(String gibibytes) {
        return gibibytes == null ? 0 : Long.parseLong(gibibytes) << 30;
    }

    static void install(Map<String, String> ram) {
        try {
            Method getter =
                    ActivityManager.class.getDeclaredMethod(
                            "getMemoryInfo", ActivityManager.MemoryInfo.class);
            OverrideHooks.add(
                    getter,
                    new OverrideHooks.Callback(getter) {
                        @Override
                        Object read(Object[] args) throws Throwable {
                            Object result = invokeOriginal(args);
                            apply((ActivityManager.MemoryInfo) args[1], ram);
                            return result;
                        }
                    });
        } catch (ReflectiveOperationException failure) {
            OverrideHooks.failed("ActivityManager.getMemoryInfo", failure);
        }
    }
}
