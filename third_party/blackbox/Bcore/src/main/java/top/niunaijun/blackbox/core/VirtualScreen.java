package top.niunaijun.blackbox.core;

import android.app.Activity;
import android.content.Context;
import android.content.res.Configuration;
import android.content.res.Resources;
import android.graphics.Point;
import android.graphics.Rect;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.Display;
import android.view.WindowManager;
import android.view.View;
import java.lang.ref.WeakReference;
import java.util.WeakHashMap;
import com.yassernull.rootgameturbo.screen.WindowRaster;
import java.lang.reflect.Array;
import java.lang.reflect.Constructor;
import java.util.ArrayList;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Display information and resource overrides scoped to one guest process. */
public final class VirtualScreen {
    private static final Pattern RESOLUTION = Pattern.compile("(\\d+)\\s*[xX]\\s*(\\d+)");
    private static final Pattern MODE = Pattern.compile("(\\d+)\\s*[xX]\\s*(\\d+)\\s+([\\d.]+)\\s*(?:Hz)?", Pattern.CASE_INSENSITIVE);
    private static int width, height, density;
    private static float refreshRate;
    private static final List<Mode> configuredModes = new ArrayList<>();
    private static boolean loggedDisplay;
    private static boolean loggedQueries;
    private static final WeakHashMap<View, Boolean> rasterViews = new WeakHashMap<>();
    private static boolean loggedRaster, warnedRaster;

    public static boolean isEnabled() {
        return width > 0 || density > 0 || refreshRate > 0;
    }

    public static void configureRenderer() {
        NativeCore.setVirtualScreen(width, height, refreshRate);
    }

    private static class Mode {
        final int width, height;
        final float hz;
        Mode(int width, int height, float hz) { this.width = width; this.height = height; this.hz = hz; }
    }

    private static int dimension(String value) {
        try {
            int parsed = Integer.parseInt(value);
            return parsed > 0 && parsed <= 16384 ? parsed : 0;
        } catch (Exception ignored) { return 0; }
    }

    private static float rate(String value) {
        try {
            float parsed = Float.parseFloat(value);
            return Float.isFinite(parsed) && parsed > 0 && parsed <= 1000 ? parsed : 0;
        } catch (Exception ignored) { return 0; }
    }

    public static void configure(String resolution, String fps, String dpi, String modes) {
        width = height = density = 0;
        boolean unlimitedFps = fps.trim().equalsIgnoreCase("Max");
        refreshRate = rate(fps);
        configuredModes.clear();
        Matcher size = RESOLUTION.matcher(resolution.trim());
        if (size.matches()) {
            int w = dimension(size.group(1)), h = dimension(size.group(2));
            if (w > 0 && h > 0) { width = w; height = h; }
        }
        int requestedDensity = dimension(dpi);
        if (requestedDensity >= 32 && requestedDensity <= 2000) density = requestedDensity;
        for (String row : modes.split("[,\\n]")) {
            Matcher match = MODE.matcher(row.trim());
            if (!match.matches()) continue;
            int w = dimension(match.group(1)), h = dimension(match.group(2));
            float hz = rate(match.group(3));
            if (w > 0 && h > 0 && hz > 0) configuredModes.add(new Mode(w, h, hz));
        }
        if (!configuredModes.isEmpty()) {
            Mode first = configuredModes.get(0);
            if (width == 0) { width = first.width; height = first.height; }
            if (refreshRate == 0 && !unlimitedFps) refreshRate = first.hz;
        }
        if (width > 0 || density > 0 || refreshRate > 0) {
            try {
                Class<?> globalClass = Class.forName("android.hardware.display.DisplayManagerGlobal");
                Object global = globalClass.getMethod("getInstance").invoke(null);
                java.lang.reflect.Method disableCache = globalClass.getDeclaredMethod("disableLocalDisplayInfoCaches");
                disableCache.setAccessible(true);
                disableCache.invoke(global);
            } catch (Exception e) {
                Log.d("VirtualScreen", "Display cache bypass unavailable: " + e.getMessage());
            }
        }
        Log.d("VirtualScreen", "Configured resolution=" + width + "x" + height + " dpi=" + density + " fps=" + refreshRate);
    }

    private static Object get(Object info, String name) throws Exception {
        return info.getClass().getField(name).get(info);
    }
    private static void set(Object info, String name, Object value) {
        try { info.getClass().getField(name).set(info, value); }
        catch (Exception ignored) { /* Optional fields differ across Android versions. */ }
    }
    private static int[] logicalSize(int currentWidth, int currentHeight) {
        if (width == 0) return new int[]{currentWidth, currentHeight};
        return currentWidth > currentHeight
                ? new int[]{Math.max(width, height), Math.min(width, height)}
                : new int[]{Math.min(width, height), Math.max(width, height)};
    }

    private static Object createMode(int id, int w, int h, float hz) throws Exception {
        for (Constructor<?> constructor : Display.Mode.class.getDeclaredConstructors()) {
            Class<?>[] types = constructor.getParameterTypes();
            if (types.length < 4 || types[0] != int.class || types[1] != int.class
                    || types[2] != int.class || types[3] != float.class) continue;
            Object[] args = new Object[types.length];
            args[0] = id; args[1] = w; args[2] = h; args[3] = hz;
            boolean compatible = true;
            for (int i = 4; i < types.length; ++i) {
                if (types[i] == float[].class) args[i] = new float[0];
                else if (types[i] == int[].class) args[i] = new int[0];
                else if (types[i] == boolean.class) args[i] = false;
                else compatible = false;
            }
            if (compatible) {
                constructor.setAccessible(true);
                return constructor.newInstance(args);
            }
        }
        throw new IllegalStateException("Display mode constructor unavailable");
    }

    public static Object displayInfo(Object original) {
        if (original == null || (width == 0 && density == 0 && refreshRate == 0)) return original;
        try {
            Class<?> type = original.getClass();
            Object info = type.getDeclaredConstructor().newInstance();
            type.getMethod("copyFrom", type).invoke(info, original);
            int oldWidth = (int) get(info, "logicalWidth"), oldHeight = (int) get(info, "logicalHeight");
            int[] size = logicalSize(oldWidth, oldHeight);
            set(info, "logicalWidth", size[0]); set(info, "logicalHeight", size[1]);
            if (width > 0) {
                set(info, "appWidth", size[0]); set(info, "appHeight", size[1]);
                set(info, "smallestNominalAppWidth", Math.min(size[0], size[1]));
                set(info, "smallestNominalAppHeight", Math.min(size[0], size[1]));
                set(info, "largestNominalAppWidth", Math.max(size[0], size[1]));
                set(info, "largestNominalAppHeight", Math.max(size[0], size[1]));
            }
            if (density > 0) set(info, "logicalDensityDpi", density);
            if (width > 0 || refreshRate > 0) {
                int currentId = (int) get(info, "modeId");
                Display.Mode[] realModes = (Display.Mode[]) get(info, "supportedModes");
                int count = configuredModes.isEmpty() ? realModes.length : configuredModes.size();
                Object modes = Array.newInstance(Display.Mode.class, count);
                for (int i = 0; i < count; ++i) {
                    int id, w, h; float hz;
                    if (configuredModes.isEmpty()) {
                        Display.Mode mode = realModes[i];
                        id = mode.getModeId();
                        w = width > 0 ? width : mode.getPhysicalWidth();
                        h = height > 0 ? height : mode.getPhysicalHeight();
                        hz = refreshRate > 0 ? refreshRate : mode.getRefreshRate();
                    } else {
                        Mode mode = configuredModes.get(i);
                        id = currentId + i; w = mode.width; h = mode.height; hz = mode.hz;
                        if (i == 0) { w = width; h = height; hz = refreshRate; }
                    }
                    Array.set(modes, i, createMode(id, w, h, hz));
                }
                set(info, "supportedModes", modes);
                set(info, "appsSupportedModes", modes);
                java.util.LinkedHashSet<Float> rates = new java.util.LinkedHashSet<>();
                for (int i = 0; i < count; ++i) rates.add(((Display.Mode) Array.get(modes, i)).getRefreshRate());
                float[] rateArray = new float[rates.size()];
                int rateIndex = 0;
                for (float hz : rates) rateArray[rateIndex++] = hz;
                set(info, "supportedRefreshRates", rateArray);
                if (!configuredModes.isEmpty()) set(info, "defaultModeId", currentId);
                if (refreshRate > 0) {
                    set(info, "renderFrameRate", refreshRate);
                    set(info, "refreshRateOverride", refreshRate);
                }
            }
            if (!loggedDisplay) { Log.i("VirtualScreen", "Guest display override applied"); loggedDisplay = true; }
            return info;
        } catch (Exception e) {
            if (!loggedDisplay) { Log.w("VirtualScreen", "Cannot override display information", e); loggedDisplay = true; }
            return original;
        }
    }

    @SuppressWarnings("deprecation")
    public static void applyResources(Context context) {
        if (width == 0 && density == 0) return;
        Resources resources = context.getResources();
        DisplayMetrics metrics = new DisplayMetrics();
        metrics.setTo(resources.getDisplayMetrics());
        int[] size = logicalSize(metrics.widthPixels, metrics.heightPixels);
        metrics.widthPixels = size[0]; metrics.heightPixels = size[1];
        if (density > 0) {
            float fontScale = metrics.density > 0 ? metrics.scaledDensity / metrics.density : 1;
            metrics.densityDpi = density;
            metrics.density = density / 160f;
            metrics.scaledDensity = metrics.density * fontScale;
        }
        Configuration config = new Configuration(resources.getConfiguration());
        if (width > 0) {
            // Android 12+ Display.getRealSize() reads Resources' max window bounds.
            // DisplayInfo alone does not cover this API path.
            try {
                Object window = Configuration.class.getField("windowConfiguration").get(config);
                Rect bounds = new Rect(0, 0, size[0], size[1]);
                window.getClass().getMethod("setBounds", Rect.class).invoke(window, bounds);
                window.getClass().getMethod("setAppBounds", Rect.class).invoke(window, bounds);
                window.getClass().getMethod("setMaxBounds", Rect.class).invoke(window, bounds);
            } catch (Exception e) {
                Log.w("VirtualScreen", "Cannot override window bounds", e);
            }
            set(metrics, "noncompatWidthPixels", size[0]);
            set(metrics, "noncompatHeightPixels", size[1]);
        }
        if (density > 0) {
            set(metrics, "noncompatDensityDpi", density);
            set(metrics, "noncompatDensity", metrics.density);
            set(metrics, "noncompatScaledDensity", metrics.scaledDensity);
        }
        config.densityDpi = metrics.densityDpi;
        config.screenWidthDp = Math.max(1, Math.round(metrics.widthPixels / metrics.density));
        config.screenHeightDp = Math.max(1, Math.round(metrics.heightPixels / metrics.density));
        config.smallestScreenWidthDp = Math.min(config.screenWidthDp, config.screenHeightDp);
        resources.updateConfiguration(config, metrics);
    }

    public static void applyWindow(Activity activity) {
        if (width > 0) {
            View decor = activity.getWindow().getDecorView();
            if (!rasterViews.containsKey(decor)) {
                rasterViews.put(decor, true);
                WeakReference<View> weak = new WeakReference<>(decor);
                decor.getViewTreeObserver().addOnPreDrawListener(() -> {
                    View view = weak.get();
                    if (view == null) return true;
                    try {
                        if (WindowRaster.applyView(view, width, height) && !loggedRaster) {
                            loggedRaster = true;
                            Log.i("VirtualScreen", "HWUI root drawing scaled to render buffer");
                        }
                    } catch (ReflectiveOperationException | RuntimeException error) {
                        if (!warnedRaster) { warnedRaster = true; Log.w("VirtualScreen", "Cannot scale HWUI root", error); }
                    }
                    return true;
                });
            }
        }
        if (refreshRate > 0) {
            WindowManager.LayoutParams attributes = activity.getWindow().getAttributes();
            attributes.preferredDisplayModeId = 0;
            attributes.preferredRefreshRate = refreshRate;
            activity.getWindow().setAttributes(attributes);
        }
        if (!loggedQueries && (width > 0 || refreshRate > 0 || density > 0)) {
            Point size = new Point();
            Display display = activity.getWindowManager().getDefaultDisplay();
            display.getRealSize(size);
            Log.i("VirtualScreen", "Guest Display queries: " + size.x + "x" + size.y + " @ " + display.getRefreshRate() + " Hz");
            loggedQueries = true;
        }
    }
}
