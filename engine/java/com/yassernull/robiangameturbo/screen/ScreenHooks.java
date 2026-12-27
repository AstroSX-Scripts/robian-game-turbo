package com.yassernull.robiangameturbo.screen;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.res.Resources;
import android.graphics.Point;
import android.graphics.Rect;
import android.os.Build;
import android.os.Bundle;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.Display;
import android.view.SurfaceHolder;
import android.view.SurfaceView;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.concurrent.atomic.AtomicBoolean;

public final class ScreenHooks {
    private static final ArrayList<Callback> callbacks = new ArrayList<>();
    private static ScreenProfile profile;
    private static ScreenMetrics metrics;
    private static ScreenModes modes;
    private static SurfaceResolution surface;
    private static UiFrameLimiter frameLimiter;
    private static volatile boolean rotated;

    private static native Method hook(Method target, Object owner, Method callback);

    private static native boolean deoptimize(Method method);

    // Tells the shared graphics engine the real display, as the virtual environment does.
    private static native void reportDisplay(int width, int height, float maxRefreshRate);

    /** Whether the game's activity is a NativeActivity (GameActivities.drawsIntoWindow). */
    private static native void nativeActivity(boolean value);

    /** Nanoseconds between the game's frames under its cap, as set right now; 0 without one. */
    static native long frameInterval();

    /** The density native code reads from the game's configuration; 0: the display's own. */
    private static native void displayDensity(int dpi, boolean follows);

    /** Whether the game maps its touches from window pixels itself (engine::mapsWindowTouches). */
    static native boolean mapsWindowTouches();

    /** {x, y}: from window pixels to the size the game draws at (the engine's touch scale). */
    static native void touchScale(float[] out);

    /** The low latency setting as it is now. */
    static native boolean lowLatency();

    /** The swipe adjustment (TouchSensitivity) as it is now: -5 to 10. */
    static native int touchSensitivity();

    private static volatile boolean touches = true;

    /** Whether Java touches are mapped and given low latency (JavaTouches); on by default. */
    public static void setTouches(boolean on) {
        touches = on;
    }

    private static final AtomicBoolean displayReported = new AtomicBoolean();

    /** {@link #install} from the screen keys of a game's profile text. */
    public static int installFromProfile(String profileText) {
        ScreenSettings settings = ScreenSettings.parse(profileText);
        return install(
                settings.width,
                settings.height,
                settings.fps,
                settings.dpi,
                settings.frameInterval);
    }

    public static int install(int width, int height, float fps, int dpi, long frameInterval) {
        profile = new ScreenProfile(width, height, fps, dpi);
        metrics = new ScreenMetrics(profile);
        surface = new SurfaceResolution(profile);
        if (profile.modes()) {
            try {
                modes = new ScreenModes(profile);
            } catch (ReflectiveOperationException | RuntimeException failure) {
                ScreenProfile.failed("mode constructor unavailable", failure);
            }
        }
        // Always observe the display: the graphics engine needs its size and refresh rate.
        {
            try {
                add(
                        Class.forName("android.hardware.display.DisplayManagerGlobal"),
                        "getDisplayInfo",
                        0,
                        int.class);
            } catch (ClassNotFoundException failure) {
                ScreenProfile.failed("DisplayManagerGlobal unavailable", failure);
            }
        }
        if (profile.resolution() || dpi > 0) {
            add(Display.class, "getMetrics", 1, DisplayMetrics.class);
            add(Display.class, "getRealMetrics", 1, DisplayMetrics.class);
            add(Resources.class, "getDisplayMetrics", 2);
        }
        if (profile.resolution()) {
            try {
                for (Method method :
                        Class.forName("android.view.ThreadedRenderer").getDeclaredMethods()) {
                    if (method.getName().equals("updateRootDisplayList")) add(method, 15);
                    if (method.getName().equals("draw")) deoptimize(method);
                }
            } catch (ClassNotFoundException failure) {
                ScreenProfile.failed("HWUI renderer unavailable", failure);
            }
            add(SurfaceView.class, "getHolder", 14);
            add(Display.class, "getSize", 3, Point.class);
            add(Display.class, "getRealSize", 3, Point.class);
            add(Display.class, "getWidth", 4);
            add(Display.class, "getHeight", 5);
            add(Display.class, "getRectSize", 6, Rect.class);
            add(Display.class, "getCurrentSizeRange", 7, Point.class, Point.class);
        }
        if (profile.resolution() || fps > 0) add(SurfaceView.class, "updateSurface", 9);
        // Each activity is told the display its kind is given (GameActivities), and a game
        // window's title bar is hidden.
        add(Instrumentation.class, "callActivityOnCreate", 16, Activity.class, Bundle.class);
        add(Instrumentation.class, "callActivityOnResume", 17, Activity.class);
        if (profile.resolution()) disableDisplayInfoCache();
        if (fps > 0) {
            add(Display.class, "getRefreshRate", 8);
            add(Activity.class, "onPostResume", 12);
        }
        if (profile.resolution() || dpi > 0) {
            try {
                Class<?> window = Class.forName("android.view.WindowMetrics");
                if (profile.resolution()) add(window, "getBounds", 10);
                if (Build.VERSION.SDK_INT >= 34) add(window, "getDensity", 11);
            } catch (ClassNotFoundException ignored) {
            }
        }
        // A cap set later is kept by the engine alone, as it shows the frames.
        if (frameInterval > 0) installUiLimiter();
        if (profile.resolution() || fps > 0 || dpi > 0) deoptimizeDisplayCallers();
        Log.i(
                ScreenProfile.TAG,
                "[Screen] Java hooks="
                        + callbacks.size()
                        + " resolution="
                        + width
                        + "x"
                        + height
                        + " reportedHz="
                        + fps
                        + " dpi="
                        + dpi
                        + " cap="
                        + (frameInterval > 0 ? 1e9 / frameInterval : 0)
                        + "; surface refresh requests depend on hardware and system policy");
        return callbacks.size();
    }

    private static void add(Class<?> type, String name, int kind, Class<?>... parameters) {
        try {
            Method target = type.getDeclaredMethod(name, parameters);
            add(target, kind);
        } catch (ReflectiveOperationException | RuntimeException failure) {
            ScreenProfile.failed(type.getSimpleName() + "." + name, failure);
        }
    }

    private static void add(Method target, int kind) {
        try {
            target.setAccessible(true);
            Callback owner =
                    new Callback(
                            kind,
                            target.getDeclaringClass().getSimpleName() + "." + target.getName());
            Method callback = Callback.class.getDeclaredMethod("callback", Object[].class);
            Method backup = hook(target, owner, callback);
            if (backup == null) throw new IllegalStateException("ART hook rejected");
            backup.setAccessible(true);
            owner.original = backup;
            callbacks.add(owner);
            Log.i(ScreenProfile.TAG, "[Screen] hooked " + owner.name);
        } catch (ReflectiveOperationException | RuntimeException failure) {
            ScreenProfile.failed(target.getName(), failure);
        }
    }

    private static void installUiLimiter() {
        try {
            Class<?> type = Class.forName("android.view.Choreographer");
            frameLimiter = new UiFrameLimiter(type);
            int before = callbacks.size();
            Method selected = null;
            for (Method method : type.getDeclaredMethods()) {
                Class<?>[] parameters = method.getParameterTypes();
                if (method.getName().equals("doFrame")
                        && method.getReturnType() == void.class
                        && (parameters.length == 2
                                || (parameters.length == 3
                                        && parameters[2]
                                                .getName()
                                                .equals(
                                                        "android.view.DisplayEventReceiver$VsyncEventData")))
                        && parameters[0] == long.class
                        && parameters[1] == int.class
                        && (selected == null
                                || parameters.length > selected.getParameterTypes().length))
                    selected = method;
            }
            if (selected != null) add(selected, 13);
            if (callbacks.size() == before)
                throw new NoSuchMethodException("supported Choreographer.doFrame");
            for (String name :
                    new String[] {
                        "android.view.Choreographer$FrameDisplayEventReceiver",
                        "android.view.Choreographer$FrameHandler"
                    }) {
                try {
                    for (Method method : Class.forName(name).getDeclaredMethods())
                        if (method.getName().equals("run")
                                || method.getName().equals("handleMessage")) deoptimize(method);
                } catch (ReflectiveOperationException | RuntimeException failure) {
                    ScreenProfile.failed("deoptimize " + name, failure);
                }
            }
        } catch (ReflectiveOperationException | RuntimeException failure) {
            ScreenProfile.failed("UI frame limiter setup", failure);
        }
    }

    private static void observeDisplay(Object info) {
        if (displayReported.get()) return;
        try {
            int width = ScreenProfile.integer(info, "logicalWidth", 0),
                    height = ScreenProfile.integer(info, "logicalHeight", 0);
            float maxRate = 0;
            Object modes = ScreenProfile.get(info, "supportedModes");
            if (modes instanceof Display.Mode[])
                for (Display.Mode mode : (Display.Mode[]) modes)
                    maxRate = Math.max(maxRate, mode.getRefreshRate());
            if (width > 0 && height > 0 && displayReported.compareAndSet(false, true)) {
                Object x = ScreenProfile.get(info, "physicalXDpi"),
                        y = ScreenProfile.get(info, "physicalYDpi");
                profile.observed(
                        Math.max(width, height),
                        ScreenProfile.integer(info, "logicalDensityDpi", 0),
                        x instanceof Float ? (Float) x : 0,
                        y instanceof Float ? (Float) y : 0);
                reportDisplay(width, height, maxRate);
            }
        } catch (IllegalAccessException | RuntimeException | UnsatisfiedLinkError failure) {
            ScreenProfile.failed("display report", failure);
        }
    }

    /** Display information is read again each time, as the display told an activity can change. */
    private static void disableDisplayInfoCache() {
        try {
            Class<?> type = Class.forName("android.hardware.display.DisplayManagerGlobal");
            Object global = type.getMethod("getInstance").invoke(null);
            Method disable = type.getDeclaredMethod("disableLocalDisplayInfoCaches");
            disable.setAccessible(true);
            disable.invoke(global);
        } catch (ReflectiveOperationException | RuntimeException failure) {
            ScreenProfile.failed("display information cache", failure);
        }
    }

    private static boolean loggedDisplayChoice;

    /** The display this activity is told: reduced for a game engine, real for a Java app. */
    private static void chooseDisplay(Activity activity) {
        if (!profile.resolution()) {
            displayDensity(profile.density(), profile.follows());
            return;
        }
        String kind = GameActivities.kind(activity);
        boolean reduce = GameActivities.reducesDisplay(kind);
        String game =
                reduce || !kind.equals(GameActivities.JAVA)
                        ? null
                        : GameActivities.engineGameOf(activity);
        if (game != null) reduce = true;
        if (reduce != profile.reduceDisplay || !loggedDisplayChoice) {
            loggedDisplayChoice = true;
            Log.i(
                    GameActivities.TAG,
                    "Display "
                            + (reduce
                                    ? "reduced to " + profile.width + "x" + profile.height
                                    : "kept at the real size")
                            + " for "
                            + activity.getClass().getName()
                            + " kind="
                            + kind
                            + (game != null ? ": the launcher of " + game : ""));
        }
        profile.reduceDisplay = reduce;
        nativeActivity(GameActivities.drawsIntoWindow(kind));
        // A launcher's interface is drawn and touched in window pixels.
        profile.densityFollows = game == null;
        // The density follows the real display's, which Android may not have been asked for yet.
        activity.getWindowManager().getDefaultDisplay().getRealMetrics(new DisplayMetrics());
        displayDensity(profile.density(), profile.follows());
    }

    private static void resumed(Activity activity) {
        chooseDisplay(activity);
        if (touches) JavaTouches.install(activity);
        android.view.Window window = activity.getWindow();
        final android.view.View decor = window == null ? null : window.peekDecorView();
        if (decor != null) decor.post(() -> GameActivities.hideTitle(activity, decor));
    }

    private static void deoptimizeDisplayCallers() {
        int count = 0;
        try {
            for (Method method : Display.class.getDeclaredMethods()) {
                if (!Modifier.isNative(method.getModifiers())
                        && !Modifier.isAbstract(method.getModifiers())
                        && (method.getName().startsWith("get")
                                || method.getName().equals("updateDisplayInfoLocked"))) {
                    if (deoptimize(method)) ++count;
                }
            }
        } catch (RuntimeException failure) {
            ScreenProfile.failed("deoptimize display callers", failure);
        }
        Log.i(ScreenProfile.TAG, "[Screen] deoptimized display callers=" + count);
    }

    public static final class Callback {
        private final int kind;
        final String name;
        volatile Method original;
        private final AtomicBoolean warned = new AtomicBoolean();
        private final AtomicBoolean observed = new AtomicBoolean();

        Callback(int kind, String name) {
            this.kind = kind;
            this.name = name;
        }

        Object invokeOriginal(Object[] args) throws Throwable {
            try {
                return original.invoke(args[0], Arrays.copyOfRange(args, 1, args.length));
            } catch (InvocationTargetException failure) {
                throw failure.getCause();
            }
        }

        void warn(Throwable failure) {
            if (!warned.getAndSet(true))
                ScreenProfile.failed(name + " screen operation failed", failure);
        }

        public Object callback(Object[] args) throws Throwable {
            if (kind == 9) return surface.update(this, args);
            if (kind == 16 || kind == 17) {
                Activity activity = (Activity) args[1];
                try {
                    // Before onCreate, which may read the display.
                    if (kind == 16) chooseDisplay(activity);
                } catch (RuntimeException failure) {
                    warn(failure);
                }
                Object created = invokeOriginal(args);
                try {
                    if (kind == 17) resumed(activity);
                } catch (RuntimeException failure) {
                    warn(failure);
                }
                return created;
            }
            if (kind == 13) {
                if (frameLimiter != null && frameLimiter.defer(args[0], (Long) args[1]))
                    return null;
                return invokeOriginal(args);
            }
            Object result = invokeOriginal(args);
            if (kind == 14)
                return surface.prepare((SurfaceView) args[0], (SurfaceHolder) result, this);
            if (args[0] instanceof Display
                    && ((Display) args[0]).getDisplayId() != Display.DEFAULT_DISPLAY) return result;
            // Sizes are left as they are for an activity told the real display.
            if (!profile.reduces() && (kind >= 3 && kind <= 7 || kind == 10)) return result;
            try {
                switch (kind) {
                    case 0:
                        if (result != null && ((Integer) args[1]) == Display.DEFAULT_DISPLAY) {
                            rotated = profile.turned(result);
                            observeDisplay(result);
                            Object copy = metrics.displayInfo(result);
                            if (modes != null) modes.apply(copy);
                            result = copy;
                        } else return result;
                        break;
                    case 1:
                        DisplayMetrics target = (DisplayMetrics) args[1];
                        target.setTo(metrics.copy(target, rotated));
                        break;
                    case 2:
                        if (result != null) result = metrics.copy((DisplayMetrics) result, rotated);
                        break;
                    case 3:
                        int[] size = profile.size(rotated);
                        ((Point) args[1]).set(size[0], size[1]);
                        break;
                    case 4:
                        result = profile.size(rotated)[0];
                        break;
                    case 5:
                        result = profile.size(rotated)[1];
                        break;
                    case 6:
                        int[] rectSize = profile.size(rotated);
                        ((Rect) args[1]).set(0, 0, rectSize[0], rectSize[1]);
                        break;
                    case 7:
                        int small = Math.min(profile.width, profile.height),
                                large = Math.max(profile.width, profile.height);
                        ((Point) args[1]).set(small, small);
                        ((Point) args[2]).set(large, large);
                        break;
                    case 8:
                        result = profile.fps;
                        break;
                    case 10:
                        Rect old = (Rect) result;
                        if (old != null) {
                            int[] bounds = profile.size(rotated);
                            result =
                                    new Rect(
                                            old.left,
                                            old.top,
                                            old.left + bounds[0],
                                            old.top + bounds[1]);
                        }
                        break;
                    case 11:
                        if (profile.density() > 0) result = profile.density() / 160f;
                        break;
                    case 12:
                        WindowFrameRate.request((Activity) args[0], profile.fps);
                        break;
                    case 15:
                        WindowRaster.applyRenderer(args[0], profile.width, profile.height);
                        break;
                    default:
                        break;
                }
                if (!observed.getAndSet(true))
                    Log.i(ScreenProfile.TAG, "[Screen] first override " + name);
            } catch (ReflectiveOperationException | RuntimeException failure) {
                warn(failure);
            }
            return result;
        }
    }
}
