package com.yassernull.robiangameturbo.screen;

import android.util.Log;

import java.lang.reflect.Field;
import java.util.concurrent.ConcurrentHashMap;

final class ScreenProfile {
    static final String TAG = "RobianModule";
    final int width, height;
    private final int dpi;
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

    /**
     * Whether the current activity's density follows a reduced resolution: not a Java launcher's.
     */
    volatile boolean densityFollows;

    private volatile int realDpi;
    private volatile float realXDpi, realYDpi, scale;

    /** The real display, as Android reports it before any override. */
    void observed(int longerSide, int densityDpi, float xDpi, float yDpi) {
        if (!resolution() || longerSide <= 0) return;
        realDpi = densityDpi;
        realXDpi = xDpi;
        realYDpi = yDpi;
        scale = (float) Math.max(width, height) / longerSide;
    }

    /**
     * Whether the density is the display's, reduced. A game that maps its touches from window
     * pixels keeps the display's own, as its controls are laid out in those.
     */
    boolean follows() {
        return dpi <= 0
                && reduces()
                && densityFollows
                && realDpi > 0
                && scale > 0
                && scale < 1
                && !ScreenHooks.mapsWindowTouches();
    }

    /**
     * The density the game is told, or 0 for the display's own: the chosen DPI, or without one the
     * display's reduced as its resolution is, so that the interface keeps its size on the screen.
     */
    int density() {
        return dpi > 0 ? dpi : follows() ? Math.max(1, Math.round(realDpi * scale)) : 0;
    }

    /**
     * The physical DPI the game is told, or 0 for the display's own. A reduced display keeps the
     * screen's size in inches, whatever its density: a game may size its interface by those.
     */
    float xDpi() {
        return physicalDpi(realXDpi);
    }

    float yDpi() {
        return physicalDpi(realYDpi);
    }

    private float physicalDpi(float real) {
        if (dpi > 0) return dpi;
        return reduces() && real > 0 && scale > 0 && scale < 1 ? real * scale : 0;
    }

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

    /** Whether the display {@code info} tells lies the other way than the chosen resolution. */
    boolean turned(Object info) throws IllegalAccessException {
        return (integer(info, "logicalWidth", 0) > integer(info, "logicalHeight", 0))
                != (width > height);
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
