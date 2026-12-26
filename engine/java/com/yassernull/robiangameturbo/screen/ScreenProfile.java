package com.yassernull.robiangameturbo.screen;

import android.util.Log;

import java.lang.reflect.Field;
import java.util.concurrent.ConcurrentHashMap;

final class ScreenProfile {
    static final String TAG = "RobianModule";
    final int width, height, dpi;
    final float fps;
    private static final ConcurrentHashMap<String, Field> fields = new ConcurrentHashMap<>();
    private static final ConcurrentHashMap<String, Boolean> absent = new ConcurrentHashMap<>();

    ScreenProfile(int width, int height, float fps, int dpi) {
        this.width = width;
        this.height = height;
        this.fps = fps;
        this.dpi = dpi;
    }

    /**
     * Whether the current activity is told the reduced display (GameActivities.reducesDisplay): set
     * by ScreenHooks as each activity is created or resumed.
     */
    volatile boolean reduceDisplay = true;

    boolean resolution() {
        return width > 0 && height > 0;
    }

    /** A reduced resolution that the current activity is told. */
    boolean reduces() {
        return resolution() && reduceDisplay;
    }

    boolean modes() {
        return fps > 0 || resolution();
    }

    int[] size(boolean rotated) {
        return rotated ? new int[] {height, width} : new int[] {width, height};
    }

    static Field field(Class<?> type, String name) {
        String key = type.getName() + "." + name;
        Field found = fields.get(key);
        if (found != null || absent.containsKey(key)) return found;
        try {
            found = type.getDeclaredField(name);
            found.setAccessible(true);
            fields.put(key, found);
            return found;
        } catch (ReflectiveOperationException | RuntimeException failure) {
            absent.put(key, Boolean.TRUE);
            return null;
        }
    }

    static Object get(Object object, String name) throws IllegalAccessException {
        Field field = field(object.getClass(), name);
        return field == null ? null : field.get(object);
    }

    static int integer(Object object, String name, int fallback) throws IllegalAccessException {
        Object value = get(object, name);
        return value instanceof Integer ? (Integer) value : fallback;
    }

    static void set(Object object, String name, Object value) throws IllegalAccessException {
        Field field = field(object.getClass(), name);
        if (field != null) field.set(object, value);
    }

    static void failed(String stage, Throwable failure) {
        Log.w(TAG, "[Screen] " + stage + ": " + failure);
    }
}
