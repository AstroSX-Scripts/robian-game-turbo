package com.yassernull.robiangameturbo.overrides;

import android.util.Log;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ConcurrentHashMap;

public final class OverrideHooks {
    static final String TAG = "VirtualDevice";
    private static final ArrayList<Callback> callbacks = new ArrayList<>();
    private static final Set<Method> installed = new HashSet<>();
    private static final Set<String> observed = ConcurrentHashMap.newKeySet();

    private static native Method hook(Method target, Object owner, Method callback);

    private static native boolean deoptimize(Method method);

    static native boolean setStaticString(Class<?> type, String name, String value);

    public static int install(byte[] payload) {
        Map<String, String>[] rules = decode(payload);
        if (!rules[0].isEmpty()) PropertyOverrides.install(rules[0]);
        SettingsOverrides.install(rules);
        if (!rules[4].isEmpty()) MemoryOverrides.install(rules[4]);
        Log.i(
                TAG,
                "[Overrides] Java hooks="
                        + callbacks.size()
                        + " prop="
                        + rules[0].size()
                        + " system="
                        + rules[1].size()
                        + " global="
                        + rules[2].size()
                        + " secure="
                        + rules[3].size()
                        + " ram="
                        + rules[4].size());
        return callbacks.size();
    }

    /**
     * The overrides the engine encodes (robian::device::encode), by kind: properties, then
     * settings.system, settings.global, settings.secure and the RAM.
     */
    @SuppressWarnings("unchecked")
    public static Map<String, String>[] decode(byte[] payload) {
        Map<String, String>[] rules = new Map[5];
        for (int i = 0; i < rules.length; ++i) rules[i] = new HashMap<>();
        ByteBuffer bytes = ByteBuffer.wrap(payload).order(ByteOrder.LITTLE_ENDIAN);
        while (bytes.hasRemaining()) {
            if (bytes.remaining() < 12) throw new IllegalArgumentException("short override record");
            int kind = bytes.getInt(), keyLength = bytes.getInt(), valueLength = bytes.getInt();
            if (kind < 0
                    || kind >= rules.length
                    || keyLength < 1
                    || keyLength > 127
                    || valueLength < 0
                    || valueLength > (kind == 0 ? 91 : 1024)
                    || keyLength + valueLength > bytes.remaining())
                throw new IllegalArgumentException("invalid override record");
            byte[] key = new byte[keyLength], value = new byte[valueLength];
            bytes.get(key);
            bytes.get(value);
            rules[kind].put(
                    new String(key, StandardCharsets.UTF_8),
                    new String(value, StandardCharsets.UTF_8));
        }
        return rules;
    }

    static void add(Method target, Callback owner) {
        try {
            target.setAccessible(true);
            Method callback = Callback.class.getDeclaredMethod("callback", Object[].class);
            Method backup = hook(target, owner, callback);
            if (backup == null) throw new IllegalStateException("ART hook rejected");
            backup.setAccessible(true);
            owner.original = backup;
            callbacks.add(owner);
            installed.add(target);
            Log.i(
                    TAG,
                    "[Overrides] hooked "
                            + target.getDeclaringClass().getSimpleName()
                            + "."
                            + target.getName());
        } catch (ReflectiveOperationException | RuntimeException failure) {
            failed(target.toString(), failure);
        }
    }

    static void deoptimizeGetters(Class<?> type) {
        for (Method method : type.getDeclaredMethods()) {
            if (!installed.contains(method)
                    && !Modifier.isNative(method.getModifiers())
                    && (method.getName().startsWith("get")
                            || method.getName().startsWith("native_get"))) {
                try {
                    deoptimize(method);
                } catch (RuntimeException failure) {
                    failed("deoptimize " + method.getName(), failure);
                }
            }
        }
    }

    static void observed(String category, String key) {
        if (observed.add(category + ":" + key)) Log.i(TAG, "[" + category + "] read key=" + key);
    }

    static void failed(String stage, Throwable failure) {
        Log.w(TAG, "[Overrides] " + stage, failure);
    }

    public abstract static class Callback {
        volatile Method original;
        private final boolean isStatic;

        Callback(Method method) {
            isStatic = Modifier.isStatic(method.getModifiers());
        }

        final Object invokeOriginal(Object[] args) throws Throwable {
            try {
                return original.invoke(
                        isStatic ? null : args[0],
                        isStatic ? args : Arrays.copyOfRange(args, 1, args.length));
            } catch (InvocationTargetException failure) {
                throw failure.getCause();
            }
        }

        public final Object callback(Object[] args) throws Throwable {
            return read(args);
        }

        abstract Object read(Object[] args) throws Throwable;
    }
}
